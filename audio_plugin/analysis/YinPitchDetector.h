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
 *    1. Difference function d(τ) = Σ_{j=0..W-1} (x[j] − x[j+τ])² for τ in
 *       [0, τ_max), with τ_max = windowSize/2, computed in O(W log W) via
 *       zero-padded FFT cross-correlation and double-precision energy prefix
 *       sums.
 *    2. Cumulative-mean-normalised difference d'(τ) = d(τ) / ((1/τ) Σ d(j)).
 *    3. Absolute-threshold step: smallest τ where d'(τ) < threshold AND
 *       d'(τ) is a local minimum.  If no τ qualifies, take the global min.
 *    4. Parabolic interpolation around that τ for sub-sample accuracy.
 *    5. f0 = sampleRate / τ; confidence = 1 − d'(τ_chosen) clamped to [0,1].
 *    6. Lag-compensated frame timestamp: for voiced frames, stamped at the
 *       midpoint of the two compared segments, frameStart + (W + τ) / 2,
 *       eliminating the pitch-dependent early latency bias on low notes while
 *       preserving strict monotonicity across consecutive frames.
 *
 *  Defaults: window = 2048, threshold = 0.1.  At 48 kHz that gives pitch
 *  resolution down to ~47 Hz (sampleRate / (windowSize / 2)).  For bass
 *  instruments (down to A0 = 27.5 Hz), use recommendedWindowSizeForMidiNote()
 *  or recommendedWindowSizeForFreq() to pick a power-of-two window (e.g.
 *  4096 at 48 kHz -> down to ~23.4 Hz). */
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

    /** Recommend a power-of-two window size large enough to track pitches
     *  down to @a minFreqHz at @a sampleRate (with ~10 % headroom below
     *  @a minFreqHz for flat tuning / vibrato dips), while staying at least
     *  @a minWindowSize (default 2048). */
    [[nodiscard]] static int recommendedWindowSizeForFreq (
        double minFreqHz,
        double sampleRate,
        int    minWindowSize = 2048) noexcept;

    /** Convenience wrapper taking a MIDI note number (e.g. 21 = A0 = 27.5 Hz). */
    [[nodiscard]] static int recommendedWindowSizeForMidiNote (
        int    minMidiNote,
        double sampleRate,
        int    minWindowSize = 2048) noexcept;

private:
    int   windowSize;
    float threshold;
};

}  // namespace vstdelayest::analysis
