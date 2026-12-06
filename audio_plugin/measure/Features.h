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

#include <optional>

#include <juce_audio_basics/juce_audio_basics.h>

namespace vstdelayest::measure::features
{

// ── Conversions ──────────────────────────────────────────────────────────────

/** Convert a dBFS value to its linear amplitude equivalent (1.0 == 0 dBFS). */
[[nodiscard]] float dbfsToLinear (float dbfs) noexcept;

/** Convert a linear amplitude to dBFS.  Returns -200 for non-positive input. */
[[nodiscard]] float linearToDbfs (float amplitude) noexcept;

// ── Window functions ─────────────────────────────────────────────────────────
//
// Every function here treats multi-channel buffers as a single signal:
//   - rms / RMS-based functions sum squares across channels then divide by
//     (channels * samples), so a stereo unity-amplitude buffer reads 1.0,
//     not 0.707, and the result is comparable across mono / stereo plugins.
//   - peak / threshold / peak-time functions use the per-sample channel maximum
//     of |sample|.
// All time outputs are sample indices; callers divide by sample rate.

/** RMS of a [startSample, startSample + numSamples) window across all
 *  channels.  Returns 0 if the window is empty / out of range. */
[[nodiscard]] float rms (const juce::AudioBuffer<float>& buf,
                          int startSample,
                          int numSamples);

/** Peak absolute amplitude of a window across all channels.  Returns 0 on
 *  empty window. */
[[nodiscard]] float peak (const juce::AudioBuffer<float>& buf,
                           int startSample,
                           int numSamples);

/** Sample index of the maximum |sample| in [startSample, startSample +
 *  searchLength).  Returns nullopt on empty window.  Index is absolute (NOT
 *  relative to startSample). */
[[nodiscard]] std::optional<int> timeToPeak (const juce::AudioBuffer<float>& buf,
                                              int startSample,
                                              int searchLength);

/** First sample inside [startSample, startSample + searchLength) whose
 *  per-channel-max |amplitude| exceeds @a dbfsThreshold.  Single-sample
 *  threshold (no smoothing).  Returns nullopt if nothing crosses. */
[[nodiscard]] std::optional<int> firstSampleAbove (const juce::AudioBuffer<float>& buf,
                                                    float dbfsThreshold,
                                                    int startSample,
                                                    int searchLength);

/** Sustain level: RMS over a window taken to be far enough into the note
 *  to be steady-state.  Equivalent to `rms()`; named separately so call
 *  sites read self-documenting and to give us a place to add weighting
 *  later if needed. */
[[nodiscard]] float sustainLevel (const juce::AudioBuffer<float>& buf,
                                   int startSample,
                                   int numSamples);

/** First sample inside [startSample, startSample + searchLength) where the
 *  running RMS over a sliding window of @a rmsWindowSamples reaches at
 *  least 90 % of @a sustainLevelLinear.  Returns nullopt if the threshold
 *  is never reached. */
[[nodiscard]] std::optional<int> timeToNinetyPctSustain (
    const juce::AudioBuffer<float>& buf,
    int startSample,
    int searchLength,
    float sustainLevelLinear,
    int rmsWindowSamples);

/** Linear-regression slope of running RMS over [startSample, startSample +
 *  numSamples), partitioned into hops of @a rmsWindowSamples.  Output is in
 *  RMS-units per sample.  Used to flag non-stationary sustains: a value
 *  noticeably different from zero means the patch is still ramping or
 *  decaying through the measurement window.  Returns 0 if there are fewer
 *  than 2 hops to fit. */
[[nodiscard]] float sustainDriftSlope (const juce::AudioBuffer<float>& buf,
                                        int startSample,
                                        int numSamples,
                                        int rmsWindowSamples);

/** Release-time / time-to-silence.  Walks forward from @a noteOffSample
 *  and returns the first sample where the
 *  running RMS over @a rmsWindowSamples drops below @a dbfsThreshold *and*
 *  stays below for at least @a minSilenceSamples.  Returns nullopt if the
 *  buffer ends before silence is reached. */
[[nodiscard]] std::optional<int> timeToSilence (const juce::AudioBuffer<float>& buf,
                                                 int noteOffSample,
                                                 float dbfsThreshold,
                                                 int minSilenceSamples,
                                                 int rmsWindowSamples);

}  // namespace vstdelayest::measure::features
