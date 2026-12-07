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

#include <juce_core/juce_core.h>

namespace vstdelayest::measure
{

namespace
{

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
                const int cc1Val   = juce::jlimit (0, 127, rawCc1);
                const int cc11Val  = juce::jlimit (0, 127, rawCc11);

                if (art.type == schemas::ArticulationType::Legato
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

}  // namespace vstdelayest::measure
