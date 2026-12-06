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

#include "PitchDetector.h"

namespace vstdelayest::analysis
{

/** YIN pitch detector (de Cheveigné & Kawahara, 2002).
 *
 *  Implementation sketch:
 *    1. Difference function d(τ) = Σ_{j=1..W} (x[j] − x[j+τ])² for τ in
 *       [0, τ_max), with τ_max = windowSize/2.
 *    2. Cumulative-mean-normalised difference d'(τ) = d(τ) / ((1/τ) Σ d(j)).
 *    3. Absolute-threshold step: smallest τ where d'(τ) < threshold AND
 *       d'(τ) is a local minimum.  If no τ qualifies, take the global min.
 *    4. Parabolic interpolation around that τ for sub-sample accuracy.
 *    5. f0 = sampleRate / τ; confidence = 1 − d'(τ_chosen) clamped to [0,1].
 *
 *  Defaults: window = 2048, threshold = 0.1.  At 48 kHz that gives a 10 ms
 *  hop (override via analyse()'s hopSamples parameter) and pitch resolution
 *  down to ~47 Hz (sampleRate / windowSize/2). */
class YinPitchDetector final : public PitchDetector
{
public:
    explicit YinPitchDetector (int windowSize = 2048,
                               float threshold = 0.1f) noexcept;

    [[nodiscard]] std::vector<PitchFrame> analyse (
        const juce::AudioBuffer<float>& mono,
        double                          sampleRate,
        int                             hopSamples) const override;

    [[nodiscard]] int   getWindowSize() const noexcept { return windowSize; }
    [[nodiscard]] float getThreshold()  const noexcept { return threshold;  }

private:
    int   windowSize;
    float threshold;
};

}  // namespace vstdelayest::analysis
