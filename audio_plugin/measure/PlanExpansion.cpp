/*
 *  Copyright (C) 2026 Dominic Battré
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "PlanExpansion.h"

#include <algorithm>
#include <cmath>
#include <variant>

#include <juce_core/juce_core.h>

namespace vstdelayest::measure
{

namespace
{

constexpr double kEstPanicAndCcMs       = 10.0;    // kPanicSettleMs (5) + kCcSettleMs (5)
constexpr double kEstPreRollMs          = 100.0;
constexpr double kEstShortTailMs        = 1'000.0;
constexpr double kEstSustainHoldMs      = 3'000.0;
constexpr double kEstSustainReleaseMs   = 600.0;
constexpr double kEstLegatoSecondHoldMs = 2'000.0;
constexpr double kEstLegatoTailMs       = 500.0;
constexpr double kEstPerCellOverheadSec = 0.015;   // WAV/YAML I/O + feature extraction (measurement cells)

double estimatePrefixMs (const schemas::Articulation& art)
{
    int maxNoteMs = 0;
    for (const auto& ev : art.prefix.events)
    {
        if (const auto* note = std::get_if<schemas::NoteEvent> (&ev))
            maxNoteMs = std::max (maxNoteMs, std::max (0, note->durationMs));
    }
    return static_cast<double> (maxNoteMs + std::max (0, art.prefix.settleMs));
}

double estimateCellAudioSec (const schemas::Articulation& art)
{
    double strategyMs = 0.0;
    switch (art.type)
    {
        case schemas::ArticulationType::Short:
            strategyMs = kEstPreRollMs + kEstShortTailMs;
            break;
        case schemas::ArticulationType::Sustain:
        case schemas::ArticulationType::Trill:
        case schemas::ArticulationType::FromPrefix:
            strategyMs = kEstPreRollMs + kEstSustainHoldMs + kEstSustainReleaseMs;
            break;
        case schemas::ArticulationType::Legato:
        {
            const double holdFirstMs  = art.legato.has_value()
                                            ? static_cast<double> (std::max (0, art.legato->holdFirstMs))
                                            : 1'000.0;
            const double holdSecondMs = art.legato.has_value()
                                            ? static_cast<double> (std::clamp (art.legato->holdSecondMs, 500, 10'000))
                                            : kEstLegatoSecondHoldMs;
            strategyMs = kEstPreRollMs + holdFirstMs + holdSecondMs + kEstLegatoTailMs;
            break;
        }
    }

    return (kEstPanicAndCcMs + estimatePrefixMs (art) + strategyMs) / 1'000.0;
}

/** Note grid as half-open ints in [low, high] stepping by `step`.  Always
 *  includes `low`; includes `high` only if it lands exactly on the grid. */
std::vector<int> noteGrid (const schemas::PlayableRange& r)
{
    std::vector<int> out;
    const int low  = std::max (0, r.low);
    const int high = std::min (127, r.high);
    if (low > high || r.step <= 0)
        return out;
    for (int n = low; n <= high; n += r.step)
        out.push_back (n);
    return out;
}

/** Append @a count cells (warmup + measurement reps) for one (note, velocity)
 *  combination of a non-legato articulation. */
void emitNonLegatoBurst (std::vector<Cell>& out,
                          const std::string& articName,
                          int note, int velocity, int cc1, int cc11,
                          int warmupReps, int reps)
{
    for (int w = 0; w < warmupReps; ++w)
    {
        Cell c;
        c.articulationName = articName;
        c.midiNote         = note;
        c.velocity         = velocity;
        c.cc1              = cc1;
        c.cc11             = cc11;
        c.repetitionIndex  = w;
        c.isWarmup         = true;
        out.push_back (std::move (c));
    }
    for (int r = 0; r < reps; ++r)
    {
        Cell c;
        c.articulationName = articName;
        c.midiNote         = note;
        c.velocity         = velocity;
        c.cc1              = cc1;
        c.cc11             = cc11;
        c.repetitionIndex  = r;
        out.push_back (std::move (c));
    }
}

void emitLegatoBurst (std::vector<Cell>& out,
                       const std::string& articName,
                       int destNote, int prevNote,
                       schemas::LegatoDirection dir,
                       int velocity, int cc1, int cc11,
                       int warmupReps, int reps)
{
    auto make = [&] (int rep, bool warmup)
    {
        Cell c;
        c.articulationName = articName;
        c.midiNote         = destNote;
        c.velocity         = velocity;
        c.cc1              = cc1;
        c.cc11             = cc11;
        c.previousNote     = prevNote;
        c.direction        = dir;
        c.repetitionIndex  = rep;
        c.isWarmup         = warmup;
        return c;
    };
    for (int w = 0; w < warmupReps; ++w)
        out.push_back (make (w, true));
    for (int r = 0; r < reps; ++r)
        out.push_back (make (r, false));
}

}  // namespace

std::vector<Cell> expandArticulations (
    const std::vector<schemas::Articulation>& articulations,
    const schemas::MeasurementDefaults&       defaults)
{
    std::vector<Cell> cells;

    for (const auto& art : articulations)
    {
        // Resolve per-articulation overrides against project defaults.
        const auto& velocities = art.velocitiesOverride.has_value()
                                     ? *art.velocitiesOverride
                                     : defaults.velocities;
        const auto& cc1Values  = art.cc1Override.has_value()
                                     ? *art.cc1Override
                                     : defaults.cc1Values;
        const auto& cc11Values = art.cc11Override.has_value()
                                     ? *art.cc11Override
                                     : defaults.cc11Values;
        const int reps       = std::max (0, art.repetitionsOverride.value_or (defaults.repetitions));
        const int warmupReps = std::max (0, art.warmupRepetitionsOverride.value_or (defaults.warmupRepetitions));
        if (reps + warmupReps == 0)
            continue;
        if (velocities.empty() || cc1Values.empty() || cc11Values.empty())
            continue;  // an empty axis would silently drop every cell

        const int clampedRangeHigh = std::min (127, art.range.high);
        const auto notes = noteGrid (art.range);

        for (const int note : notes)
        {
            for (const int rawVelocity : velocities)
            for (const int rawCc1      : cc1Values)
            for (const int rawCc11     : cc11Values)
            {
                const int velocity = juce::jlimit (1, 127, rawVelocity);
                const int cc1Val   = (rawCc1  < 0) ? -1 : juce::jlimit (0, 127, rawCc1);
                const int cc11Val  = (rawCc11 < 0) ? -1 : juce::jlimit (0, 127, rawCc11);

                if ((art.type == schemas::ArticulationType::Legato
                     || art.type == schemas::ArticulationType::Trill)
                    && art.legato.has_value())
                {
                    for (const int interval : art.legato->intervals)
                    {
                        if (interval <= 0)
                            continue;
                        // The note grid produced by noteGrid (steps of
                        // range.step starting at range.low) defines the
                        // *lower* note of each slur pair, regardless of
                        // direction.  The higher note sits `interval`
                        // semitones above.  Up plays lower → higher, Down
                        // plays higher → lower.  Skip when the upper note
                        // would fall off the top of the playable range.
                        const int lowerNote  = note;
                        const int higherNote = note + interval;
                        if (higherNote > clampedRangeHigh)
                        {
                            juce::Logger::writeToLog (
                                juce::String ("expandArticulations: skipping legato pair lower=")
                                    + juce::String (lowerNote)
                                    + " interval=" + juce::String (interval)
                                    + " — upper " + juce::String (higherNote)
                                    + " is above range.high "
                                    + juce::String (clampedRangeHigh));
                            continue;
                        }
                        for (const auto dir : art.legato->directions)
                        {
                            const int destNote = (dir == schemas::LegatoDirection::Up)
                                                     ? higherNote : lowerNote;
                            const int startNote = (dir == schemas::LegatoDirection::Up)
                                                      ? lowerNote  : higherNote;
                            emitLegatoBurst (cells, art.name, destNote,
                                              /*prevNote*/ startNote, dir,
                                              velocity, cc1Val, cc11Val,
                                              warmupReps, reps);
                        }
                    }
                }
                else
                {
                    emitNonLegatoBurst (cells, art.name, note, velocity,
                                          cc1Val, cc11Val,
                                          warmupReps, reps);
                }
            }
        }
    }
    return cells;
}

RunEstimate estimateArticulationRun (
    const schemas::Articulation&        articulation,
    const schemas::MeasurementDefaults& defaults,
    double                              offlineSpeedFactor)
{
    RunEstimate est;
    const auto cells = expandArticulations ({ articulation }, defaults);
    est.totalCells   = static_cast<int> (cells.size());
    for (const auto& c : cells)
    {
        if (c.isWarmup)
            ++est.warmupCells;
        else
            ++est.measurementCells;
    }

    if (est.totalCells > 0)
    {
        const double perCellSec = estimateCellAudioSec (articulation);
        const double speed      = std::max (0.1, offlineSpeedFactor);
        est.renderedAudioSec    = static_cast<double> (est.totalCells) * perCellSec;
        // Warmup cells skip WAV/YAML writes and feature extraction, so only
        // measurement cells incur the per-cell I/O + analysis overhead.
        est.estimatedWallSec    = est.renderedAudioSec / speed
                                  + static_cast<double> (est.measurementCells) * kEstPerCellOverheadSec;
    }
    return est;
}

RunEstimate estimateRun (
    const std::vector<schemas::Articulation>& articulations,
    const schemas::MeasurementDefaults&       defaults,
    double                                    offlineSpeedFactor)
{
    RunEstimate total;
    for (const auto& art : articulations)
    {
        const auto part = estimateArticulationRun (art, defaults, offlineSpeedFactor);
        total.totalCells       += part.totalCells;
        total.warmupCells      += part.warmupCells;
        total.measurementCells += part.measurementCells;
        total.renderedAudioSec += part.renderedAudioSec;
        total.estimatedWallSec += part.estimatedWallSec;
    }
    return total;
}

std::string formatDurationEstimate (double seconds)
{
    if (! std::isfinite (seconds) || seconds <= 0.0)
        return "0s";
    if (seconds < 1.0)
        return "<1s";

    const auto totalSec = static_cast<long long> (std::llround (seconds));
    if (totalSec < 60)
        return std::to_string (totalSec) + "s";

    if (totalSec < 3600)
    {
        const auto mins = totalSec / 60;
        const auto secs = totalSec % 60;
        if (secs == 0)
            return std::to_string (mins) + "m";
        return std::to_string (mins) + "m " + std::to_string (secs) + "s";
    }

    const auto hours = totalSec / 3600;
    const auto mins  = (totalSec % 3600) / 60;
    if (mins == 0)
        return std::to_string (hours) + "h";
    return std::to_string (hours) + "h " + std::to_string (mins) + "m";
}

bool densifyRangeStepForMinSamples (schemas::Articulation&              articulation,
                                    const schemas::MeasurementDefaults& defaults,
                                    int                                 minTargetSamples)
{
    if (minTargetSamples <= 0 || articulation.range.step <= 1)
        return false;
    if (articulation.range.low >= articulation.range.high)
        return false;

    const int currentCells = estimateArticulationRun (articulation, defaults).measurementCells;
    if (currentCells >= minTargetSamples)
        return false;

    const int originalStep = articulation.range.step;
    int bestStep = 1;
    for (int candidate = originalStep - 1; candidate >= 1; --candidate)
    {
        articulation.range.step = candidate;
        const int cells = estimateArticulationRun (articulation, defaults).measurementCells;
        if (cells >= minTargetSamples)
        {
            bestStep = candidate;
            break;
        }
    }

    articulation.range.step = bestStep;
    return articulation.range.step < originalStep;
}

}  // namespace vstdelayest::measure
