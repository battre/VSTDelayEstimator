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
#include "YinPitchDetector.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace vstdelayest::analysis
{

namespace
{

/** Compute YIN's difference function d[τ] = Σ_{j=0..W-1} (x[j] − x[j+τ])²
 *  for τ in [0, τ_max) in O(W log W) using double-precision energy prefix sums
 *  and zero-padded FFT cross-correlation:
 *      d[τ] = Σ_{j=0..W-1} x[j]² + Σ_{j=0..W-1} x[j+τ]² − 2 Σ_{j=0..W-1} x[j] x[j+τ].
 *  @a x must point to (windowSize + τ_max) samples; @a fftSize must be a power
 *  of two >= (windowSize + τ_max) so there is zero circular wrap-around. */
void yinDifferenceFunctionFft (const float*          x,
                               int                   windowSize,
                               int                   tauMax,
                               const juce::dsp::FFT& fft,
                               int                   fftSize,
                               std::vector<double>&  prefixSq,
                               std::vector<float>&   fftA,
                               std::vector<float>&   fftB,
                               std::vector<double>&  d)
{
    const int frameSpan = windowSize + tauMax;

    // 1. Per-frame double-precision prefix sums of x[n]^2.  Keeping this
    //    per-frame avoids cross-buffer catastrophic cancellation when a quiet
    //    tail follows a loud attack.
    prefixSq[0] = 0.0;
    for (int n = 0; n < frameSpan; ++n)
    {
        const double v = static_cast<double> (x[n]);
        prefixSq[static_cast<std::size_t> (n + 1)] =
            prefixSq[static_cast<std::size_t> (n)] + v * v;
    }
    const double energy0 = prefixSq[static_cast<std::size_t> (windowSize)];

    // 2. Zero-padded real FFT cross-correlation:
    //    a = x[0..W-1], b = x[0..frameSpan-1], both zero-padded to fftSize.
    //    IFFT(conj(FFT(a)) * FFT(b))[τ] = Σ_{j=0..W-1} x[j] x[j+τ] for all
    //    τ in [0, τ_max) because (W - 1) + (τ_max - 1) = frameSpan - 2 < fftSize.
    std::fill (fftA.begin(), fftA.end(), 0.0f);
    std::fill (fftB.begin(), fftB.end(), 0.0f);
    std::copy (x, x + windowSize, fftA.begin());
    std::copy (x, x + frameSpan,  fftB.begin());

    fft.performRealOnlyForwardTransform (fftA.data(), true);
    fft.performRealOnlyForwardTransform (fftB.data(), true);

    const int numBins = fftSize / 2 + 1;
    for (int k = 0; k < numBins; ++k)
    {
        const auto idx = static_cast<std::size_t> (2 * k);
        const float aRe = fftA[idx];
        const float aIm = fftA[idx + 1];
        const float bRe = fftB[idx];
        const float bIm = fftB[idx + 1];
        // conj(A) * B = (aRe - i aIm)(bRe + i bIm)
        fftB[idx]     = aRe * bRe + aIm * bIm;
        fftB[idx + 1] = aRe * bIm - aIm * bRe;
    }

    fft.performRealOnlyInverseTransform (fftB.data());

    // 3. Combine terms and clamp tiny floating-point rounding residuals to >= 0.
    d.assign (static_cast<std::size_t> (tauMax), 0.0);
    for (int tau = 1; tau < tauMax; ++tau)
    {
        const auto t = static_cast<std::size_t> (tau);
        const double energyTau =
            prefixSq[t + static_cast<std::size_t> (windowSize)] - prefixSq[t];
        const double cross = static_cast<double> (fftB[t]);
        d[t] = std::max (0.0, energy0 + energyTau - 2.0 * cross);
    }
}

/** Cumulative-mean-normalised difference: dPrime[τ] = d[τ] / ((1/τ) Σ_{j=1..τ} d[j]).
 *  dPrime[0] is set to 1 by convention. */
void cumulativeMeanNormalisedDifference (std::vector<double>& d)
{
    if (d.empty())
        return;
    d[0] = 1.0;
    double runningSum = 0.0;
    for (std::size_t tau = 1; tau < d.size(); ++tau)
    {
        runningSum += d[tau];
        if (runningSum > 0.0)
            d[tau] = d[tau] * static_cast<double> (tau) / runningSum;
        else
            d[tau] = 1.0;
    }
}

/** Absolute-threshold step: return the smallest τ with dPrime[τ] < threshold
 *  and dPrime[τ] a local minimum.  If no such τ exists, return the index of
 *  the global minimum. */
int absoluteThreshold (const std::vector<double>& dPrime, float threshold)
{
    int tau = 2;
    const int last = static_cast<int> (dPrime.size()) - 1;
    while (tau < last)
    {
        if (dPrime[static_cast<std::size_t> (tau)] < threshold)
        {
            // Walk forward as long as dPrime keeps decreasing (find local min).
            while (tau + 1 < last
                   && dPrime[static_cast<std::size_t> (tau + 1)]
                         < dPrime[static_cast<std::size_t> (tau)])
                ++tau;
            return tau;
        }
        ++tau;
    }

    // Fallback: argmin over [2, last].
    int   bestTau = -1;
    double bestVal = std::numeric_limits<double>::infinity();
    for (int t = 2; t <= last; ++t)
    {
        if (dPrime[static_cast<std::size_t> (t)] < bestVal)
        {
            bestVal = dPrime[static_cast<std::size_t> (t)];
            bestTau = t;
        }
    }
    return bestTau;  // -1 if dPrime had < 3 entries
}

/** Parabolic interpolation around @a tau using neighbouring dPrime values.
 *  Returns refined τ as a double; callers divide sampleRate by this. */
double parabolicInterpolation (const std::vector<double>& dPrime, int tau)
{
    const int last = static_cast<int> (dPrime.size()) - 1;
    if (tau <= 0 || tau >= last)
        return static_cast<double> (tau);

    const double s0 = dPrime[static_cast<std::size_t> (tau - 1)];
    const double s1 = dPrime[static_cast<std::size_t> (tau)];
    const double s2 = dPrime[static_cast<std::size_t> (tau + 1)];
    const double denom = (s0 + s2) - 2.0 * s1;
    if (denom == 0.0)
        return static_cast<double> (tau);
    const double offset = 0.5 * (s0 - s2) / denom;
    return static_cast<double> (tau) + offset;
}

}  // namespace

YinPitchDetector::YinPitchDetector (int ws, float th) noexcept
    : windowSize (ws), threshold (th)
{
}

int YinPitchDetector::recommendedWindowSizeForFreq (double minFreqHz,
                                                    double sampleRate,
                                                    int    minWindowSize) noexcept
{
    const int floorWin = std::max (8, minWindowSize);
    if (minFreqHz <= 0.0 || sampleRate <= 0.0)
        return floorWin;

    // 10 % headroom (~1.65 semitones) below minFreqHz so flat tuning,
    // vibrato dips, or low slides remain comfortably inside [2, tauMax - 1].
    constexpr double kFreqHeadroomFactor = 0.90;
    constexpr int    kMaxWindowSize      = 16384;

    const double requiredTauMax =
        std::ceil (sampleRate / (minFreqHz * kFreqHeadroomFactor)) + 2.0;
    const double requiredWin = 2.0 * requiredTauMax;

    int win = 8;
    while (win < floorWin && win < kMaxWindowSize)
        win <<= 1;
    while (static_cast<double> (win) < requiredWin && win < kMaxWindowSize)
        win <<= 1;
    return win;
}

int YinPitchDetector::recommendedWindowSizeForMidiNote (int    minMidiNote,
                                                        double sampleRate,
                                                        int    minWindowSize) noexcept
{
    const int clamped = std::clamp (minMidiNote, 0, 127);
    const double freqHz = 440.0 * std::pow (2.0, (clamped - 69) / 12.0);
    return recommendedWindowSizeForFreq (freqHz, sampleRate, minWindowSize);
}

std::vector<PitchFrame> YinPitchDetector::analyse (const juce::AudioBuffer<float>& mono,
                                                     double                          sampleRate,
                                                     int                             hopSamples) const
{
    std::vector<PitchFrame> out;

    if (mono.getNumChannels() == 0
        || mono.getNumSamples() < windowSize + windowSize / 2
        || hopSamples <= 0
        || sampleRate <= 0.0
        || windowSize < 8)
        return out;

    const int tauMax    = windowSize / 2;
    const int total     = mono.getNumSamples();
    const int frameSpan = windowSize + tauMax;  // samples needed per frame

    // Smallest power-of-two FFT >= frameSpan for exact linear cross-correlation.
    int fftOrder = 1;
    int fftSize  = 2;
    while (fftSize < frameSpan)
    {
        fftSize <<= 1;
        ++fftOrder;
    }
    juce::dsp::FFT fft (fftOrder);

    const auto* data = mono.getReadPointer (0);

    std::vector<double> prefixSq (static_cast<std::size_t> (frameSpan + 1), 0.0);
    std::vector<float>  fftA     (static_cast<std::size_t> (2 * fftSize),   0.0f);
    std::vector<float>  fftB     (static_cast<std::size_t> (2 * fftSize),   0.0f);
    std::vector<double> d;
    d.reserve (static_cast<std::size_t> (tauMax));

    out.reserve (static_cast<std::size_t> ((total - frameSpan) / hopSamples + 1));

    double prevCenterSample = -std::numeric_limits<double>::infinity();

    for (int frameStart = 0; frameStart + frameSpan <= total; frameStart += hopSamples)
    {
        yinDifferenceFunctionFft (data + frameStart, windowSize, tauMax,
                                  fft, fftSize, prefixSq, fftA, fftB, d);
        cumulativeMeanNormalisedDifference (d);

        const int tau = absoluteThreshold (d, threshold);

        PitchFrame frame;
        double centerSample = frameStart + windowSize * 0.5;

        if (tau < 2)
        {
            frame.frequencyHz = 0.0f;
            frame.confidence  = 0.0f;
        }
        else
        {
            const double refinedTau = parabolicInterpolation (d, tau);
            frame.frequencyHz = refinedTau > 0.0
                                  ? static_cast<float> (sampleRate / refinedTau)
                                  : 0.0f;
            const double dValAtTau = d[static_cast<std::size_t> (tau)];
            frame.confidence  = static_cast<float> (
                std::clamp (1.0 - dValAtTau, 0.0, 1.0));

            // Lag-compensated frame centre: the difference function compares
            // x[frameStart .. frameStart + W - 1] against
            // x[frameStart + τ .. frameStart + W - 1 + τ], whose combined
            // midpoint is frameStart + (W + τ) / 2.  Apply only for genuinely
            // periodic frames (confidence >= 0.5) so unvoiced/noisy frames do
            // not inject random lag jitter into the timestamp.
            if (frame.confidence >= 0.5f && refinedTau > 0.0)
            {
                const double clampedTau = std::clamp (
                    refinedTau, 0.0, static_cast<double> (tauMax));
                centerSample = frameStart + 0.5 * (windowSize + clampedTau);
            }
        }

        // Preserve strict monotonicity even on large upward pitch jumps where
        // 0.5 * Δτ < -hopSamples, so downstream slope regression and gap
        // bridging never see non-positive Δt.
        if (centerSample <= prevCenterSample)
            centerSample = prevCenterSample + 1.0;
        prevCenterSample = centerSample;

        frame.timeSeconds = centerSample / sampleRate;
        out.push_back (frame);
    }
    return out;
}

}  // namespace vstdelayest::analysis
