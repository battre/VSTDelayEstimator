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

#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

namespace vstdelayest::analysis
{

/** One frame of pitch analysis output. */
struct PitchFrame
{
    /** Frame centre time in seconds, relative to the start of the input
     *  buffer. */
    double timeSeconds { 0.0 };

    /** Detected fundamental frequency in Hz.  0 indicates an unvoiced /
     *  no-period frame. */
    float frequencyHz { 0.0f };

    /** Algorithm-defined confidence in [0, 1].  YIN reports `1 − d_min`
     *  clamped to [0, 1]; aubio reports a similar quantity.  Callers
     *  typically gate downstream decisions at confidence ≥ 0.8. */
    float confidence { 0.0f };
};

/** Pluggable pitch-detection interface. */
class PitchDetector
{
public:
    virtual ~PitchDetector() = default;

    /** Analyse @a mono (channel 0 used; multi-channel inputs are ignored
     *  beyond the first channel) and return one PitchFrame per @a hopSamples
     *  step.  The first frame's centre is at `windowSize/2` samples in,
     *  the last fits entirely inside the buffer. */
    [[nodiscard]] virtual std::vector<PitchFrame> analyse (
        const juce::AudioBuffer<float>& mono,
        double                          sampleRate,
        int                             hopSamples) const = 0;
};

}  // namespace vstdelayest::analysis
