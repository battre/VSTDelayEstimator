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

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace vstdelayest::analysis
{

namespace
{

/** Compute YIN's difference function d[τ] = Σ_{j=0..W-1} (x[j] − x[j+τ])²
 *  for τ in [0, τ_max).  @a x must point to (windowSize + τ_max) samples. */
void differenceFunction (const float* x,
                         int          windowSize,
                         int          tauMax,
                         std::vector<double>& d)
{
    d.assign (static_cast<std::size_t> (tauMax), 0.0);
    // d[0] is not used (CMND sets it to 1 by convention) but compute for
    // completeness — it is always 0.
    for (int tau = 1; tau < tauMax; ++tau)
    {
        double sum = 0.0;
        for (int j = 0; j < windowSize; ++j)
        {
            const double diff = static_cast<double> (x[j])
                                - static_cast<double> (x[j + tau]);
            sum += diff * diff;
        }
        d[static_cast<std::size_t> (tau)] = sum;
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

    const int tauMax = windowSize / 2;
    const int total  = mono.getNumSamples();
    const int frameSpan = windowSize + tauMax;  // samples needed per frame

    const auto* data = mono.getReadPointer (0);

    std::vector<double> d;
    d.reserve (static_cast<std::size_t> (tauMax));

    out.reserve (static_cast<std::size_t> ((total - frameSpan) / hopSamples + 1));

    for (int frameStart = 0; frameStart + frameSpan <= total; frameStart += hopSamples)
    {
        differenceFunction (data + frameStart, windowSize, tauMax, d);
        cumulativeMeanNormalisedDifference (d);

        const int tau = absoluteThreshold (d, threshold);

        PitchFrame frame;
        frame.timeSeconds = (frameStart + windowSize * 0.5) / sampleRate;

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
        }
        out.push_back (frame);
    }
    return out;
}

}  // namespace vstdelayest::analysis
