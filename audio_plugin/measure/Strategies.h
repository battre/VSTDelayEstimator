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
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Cell.h"
#include "../analysis/PitchDetector.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::measure
{

/** All sample-time outputs are reported in milliseconds relative to the
 *  PDC-compensated measurement note-on.  Anything not applicable to the
 *  articulation type stays nullopt (e.g. pitch arrival on a short cell).
 *  Persisted as the per-cell features YAML by the pipeline. */
struct CellMetrics
{
    std::optional<double> timeToThresholdMs;
    std::optional<double> timeToPeakMs;
    std::optional<double> timeToNinetyPctSustainMs;
    std::optional<double> timeToPitchArrivalMs;
    std::optional<float>  sustainDriftSlope;
    std::optional<double> timeToSilenceMs;
    std::optional<float>  sustainLevelDbfs;

    /** Peak amplitude across the entire rendered cell, in dBFS.  Used by
     *  the Analyze tab to drop empty / out-of-range cells from medians and
     *  recommendations: if the plugin returned silence (e.g. the requested
     *  note was out of the patch's playable range), this stays well below
     *  the noise floor and the cell is excluded. */
    std::optional<float>  peakDbfs;

    /** Median YIN pitch confidence in [0, 1] over the post-attack sustain
     *  window (note-on + 150 ms to note-off for Sustain, note-2-on + 150 ms
     *  to note-2-off for Legato).  Used by Aggregate / Recommend to warn on
     *  detuned ensemble patches (e.g. section strings, choirs) where YIN
     *  pitch trackers struggle (< 0.65). */
    std::optional<double> postAttackPitchConfidence;

    /** Short-articulation onset estimates from every registered detector,
     *  keyed by `measure::toString(OnsetDetectorKind)` so the analyze
     *  page can swap the headline metric without re-rendering. */
    std::map<std::string, double> onsetMsByDetector;

    /** Legato-transition onset estimates from every registered legato
     *  detector, keyed by `measure::toString(LegatoOnsetDetectorKind)`.
     *  Same post-hoc switching story as `onsetMsByDetector`, but for the
     *  pitch-dynamics axis instead of the amplitude one. */
    std::map<std::string, double> legatoOnsetMsByDetector;

    /** Sustain-onset estimates from every registered sustain detector,
     *  keyed by `measure::toString(SustainOnsetDetectorKind)`.  Same
     *  post-hoc switching story — Sustain rows on the Analyze tab pick
     *  one of these instead of the legacy `timeToNinetyPctSustainMs`. */
    std::map<std::string, double> sustainOnsetMsByDetector;
};

/** Inputs the pipeline supplies to every strategy method. */
struct StrategyConfig
{
    schemas::Articulation articulation;
    int                   sampleRate { 48'000 };

    /** Plugin's reported processing latency (`AudioPluginInstance::
     *  getLatencySamples()`).  Subtracted from every reported sample
     *  index before the strategy converts it to milliseconds. */
    int                   pdcSamples { 0 };
};

/** Output of `Strategy::prepare()`: tells the pipeline what MIDI to send,
 *  how many samples to render, and (for legato) what target pitch the
 *  arrival detector should look for. */
struct StrategyOutput
{
    /** MIDI events with sample positions relative to the start of the
     *  measurement render (i.e. sample 0 == the first sample handed to
     *  OfflineRenderer; the prefix has already been rendered + discarded). */
    juce::MidiBuffer midi;

    /** Sample index in @ref midi at which the *measurement* note-on falls.
     *  For short / sustain this is the only note-on; for legato it is the
     *  transitioning note (the second note). */
    int measurementNoteOnSample { 0 };

    /** Legato-only: sample index in @ref midi at which Note 1 (the held
     *  phrase-start note) turns on.  Used by LegatoStrategy::extract to
     *  measure Note 1's initial attack separately from Note 2's transition. */
    int note1OnSample { 0 };

    /** Sample index of the corresponding note-off, or 0 if the strategy
     *  doesn't compute a release-time metric. */
    int measurementNoteOffSample { 0 };

    /** Total number of samples to render for this measurement.  Includes
     *  pre-roll for the first note-on and a post-note-off tail. */
    int totalSamples { 0 };

    /** Target MIDI note for pitch-arrival detection (legato only).  Equal to
     *  cell.midiNote for legato; meaningless for short / sustain. */
    int targetMidiNote { 60 };

    /** Source MIDI note for legato — the held note the transition departs
     *  from.  Meaningless for short / sustain. */
    int note1MidiNote { 60 };
};

/** Per-articulation-type measurement strategy.
 *  Implementations:
 *    - ShortStrategy   — single note, time-to-peak metric.
 *    - SustainStrategy — held note, time-to-90 %-sustain + drift + release.
 *    - LegatoStrategy  — first note → second note transition, attack + pitch
 *                          arrival on the second note. */
class Strategy
{
public:
    virtual ~Strategy() = default;

    /** Build the MIDI sequence + render parameters for @a cell. */
    [[nodiscard]] virtual StrategyOutput prepare (const Cell&            cell,
                                                    const StrategyConfig&  cfg) const = 0;

    /** Extract metrics from rendered @a audio.  @a audio is the raw output
     *  of `OfflineRenderer::render()`; sample 0 corresponds to
     *  StrategyOutput::midi sample 0.  PDC subtraction is performed
     *  internally per `cfg.pdcSamples`. */
    [[nodiscard]] virtual CellMetrics extract (const juce::AudioBuffer<float>& audio,
                                                  const StrategyOutput&        prepared,
                                                  const StrategyConfig&        cfg) const = 0;
};

/** Construct the strategy for an articulation type.  `FromPrefix` falls back
 *  to Sustain when no `resolved_type` is present on the articulation. */
[[nodiscard]] std::unique_ptr<Strategy> makeStrategy (schemas::ArticulationType type);

/** Result of plateau-based dynamic sustain windowing. */
struct SustainPlateau
{
    int   startSample { 0 };
    int   numSamples  { 0 };
    float levelDbfs   { -200.0f };
};

/** Dynamically locate a steady 500 ms sustain plateau inside
 *  [@a searchStart, @a noteOffSample) of @a buf.
 *
 *  Slides a 500 ms window over overlapping short RMS frames (100 ms window,
 *  50 ms hop) gated within 18 dB of the sustain peak, picking the window with
 *  the lowest absolute dB slope (`|d(dB)/dt|`).  When no genuinely flat
 *  plateau exists (e.g. a naturally decaying piano or harp note), falls back
 *  to the highest-energy post-attack 500 ms window so `PercentOfSustain`
 *  measures against the true post-attack level rather than a late decayed tail.
 *  Short buffers (< 500 ms available) return the RMS of the available body. */
[[nodiscard]] SustainPlateau findSustainPlateau (
    const juce::AudioBuffer<float>& buf,
    int                             searchStart,
    int                             noteOffSample,
    int                             sampleRate);

/** Convenience wrapper returning only the discovered plateau level in dBFS. */
[[nodiscard]] float findSustainPlateauDbfs (
    const juce::AudioBuffer<float>& buf,
    int                             searchStart,
    int                             noteOffSample,
    int                             sampleRate);

/** Compute the median YIN pitch confidence across frames whose centre time
 *  falls in [@a startTimeSec, @a endTimeSec] (or `>= startTimeSec` when
 *  @a endTimeSec <= 0).  Returns std::nullopt if no finite frames fall in
 *  the window. */
[[nodiscard]] std::optional<double> medianPitchConfidenceInWindow (
    const std::vector<analysis::PitchFrame>& frames,
    double                                   startTimeSec,
    double                                   endTimeSec = -1.0);

}  // namespace vstdelayest::measure
