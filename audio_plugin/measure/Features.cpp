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
#include "Features.h"

#include <algorithm>
#include <cmath>

namespace vstdelayest::measure::features
{

namespace
{

/** Clamp a [start, len) window to fit within [0, totalSamples).  Returns
 *  the (possibly shrunk) [adjustedStart, adjustedLen) pair, or {0, 0} if
 *  the window is empty or out of range. */
struct ClampedWindow
{
    int start { 0 };
    int length { 0 };
};

ClampedWindow clampWindow (int start, int length, int totalSamples) noexcept
{
    if (totalSamples <= 0 || length <= 0 || start >= totalSamples)
        return {};
    if (start < 0)
    {
        length += start;
        start   = 0;
    }
    if (start + length > totalSamples)
        length = totalSamples - start;
    if (length <= 0)
        return {};
    return { start, length };
}

}  // namespace

float dbfsToLinear (float dbfs) noexcept
{
    return std::pow (10.0f, dbfs / 20.0f);
}

float linearToDbfs (float amplitude) noexcept
{
    if (amplitude <= 0.0f)
        return -200.0f;
    return 20.0f * std::log10 (amplitude);
}

float rms (const juce::AudioBuffer<float>& buf, int startSample, int numSamples)
{
    const auto w = clampWindow (startSample, numSamples, buf.getNumSamples());
    if (w.length == 0)
        return 0.0f;

    const int channels = buf.getNumChannels();
    if (channels == 0)
        return 0.0f;

    double sumSq = 0.0;
    for (int ch = 0; ch < channels; ++ch)
    {
        const auto* d = buf.getReadPointer (ch);
        for (int i = 0; i < w.length; ++i)
        {
            const double s = d[w.start + i];
            sumSq += s * s;
        }
    }

    const auto count = static_cast<double> (w.length) * channels;
    return static_cast<float> (std::sqrt (sumSq / count));
}

float peak (const juce::AudioBuffer<float>& buf, int startSample, int numSamples)
{
    const auto w = clampWindow (startSample, numSamples, buf.getNumSamples());
    if (w.length == 0)
        return 0.0f;

    float maxAbs = 0.0f;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
    {
        const auto* d = buf.getReadPointer (ch);
        for (int i = 0; i < w.length; ++i)
            maxAbs = std::max (maxAbs, std::abs (d[w.start + i]));
    }
    return maxAbs;
}

std::optional<int> timeToPeak (const juce::AudioBuffer<float>& buf,
                                int startSample,
                                int searchLength)
{
    const auto w = clampWindow (startSample, searchLength, buf.getNumSamples());
    if (w.length == 0)
        return std::nullopt;

    int   bestIdx = w.start;
    float bestAbs = -1.0f;

    for (int i = 0; i < w.length; ++i)
    {
        float maxCh = 0.0f;
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
            maxCh = std::max (maxCh, std::abs (buf.getReadPointer (ch)[w.start + i]));
        if (maxCh > bestAbs)
        {
            bestAbs = maxCh;
            bestIdx = w.start + i;
        }
    }
    return bestIdx;
}

std::optional<int> firstSampleAbove (const juce::AudioBuffer<float>& buf,
                                      float dbfsThreshold,
                                      int startSample,
                                      int searchLength)
{
    const auto w = clampWindow (startSample, searchLength, buf.getNumSamples());
    if (w.length == 0)
        return std::nullopt;

    const float linearThreshold = dbfsToLinear (dbfsThreshold);

    for (int i = 0; i < w.length; ++i)
    {
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        {
            if (std::abs (buf.getReadPointer (ch)[w.start + i]) > linearThreshold)
                return w.start + i;
        }
    }
    return std::nullopt;
}

float sustainLevel (const juce::AudioBuffer<float>& buf,
                     int startSample,
                     int numSamples)
{
    return rms (buf, startSample, numSamples);
}

std::optional<int> timeToNinetyPctSustain (const juce::AudioBuffer<float>& buf,
                                            int startSample,
                                            int searchLength,
                                            float sustainLevelLinear,
                                            int rmsWindowSamples)
{
    if (rmsWindowSamples <= 0 || sustainLevelLinear <= 0.0f)
        return std::nullopt;

    const auto w = clampWindow (startSample, searchLength, buf.getNumSamples());
    if (w.length < rmsWindowSamples)
        return std::nullopt;

    const float threshold = 0.9f * sustainLevelLinear;

    // Slide an RMS window of size rmsWindowSamples one sample at a time.  We
    // keep the rolling sum-of-squares incrementally for efficiency: removing
    // the oldest sample's square and adding the newest's at each step.
    double sumSq = 0.0;
    const int channels = buf.getNumChannels();
    if (channels == 0)
        return std::nullopt;

    for (int i = 0; i < rmsWindowSamples; ++i)
        for (int ch = 0; ch < channels; ++ch)
        {
            const double s = buf.getReadPointer (ch)[w.start + i];
            sumSq += s * s;
        }

    const auto sampleCount = static_cast<double> (rmsWindowSamples) * channels;

    auto windowRms = [&] () { return static_cast<float> (std::sqrt (sumSq / sampleCount)); };

    if (windowRms() >= threshold)
        return w.start + rmsWindowSamples - 1;

    for (int i = rmsWindowSamples; i < w.length; ++i)
    {
        for (int ch = 0; ch < channels; ++ch)
        {
            const double newS = buf.getReadPointer (ch)[w.start + i];
            const double oldS = buf.getReadPointer (ch)[w.start + i - rmsWindowSamples];
            sumSq += newS * newS - oldS * oldS;
        }
        if (windowRms() >= threshold)
            return w.start + i;
    }
    return std::nullopt;
}

float sustainDriftSlope (const juce::AudioBuffer<float>& buf,
                          int startSample,
                          int numSamples,
                          int rmsWindowSamples)
{
    if (rmsWindowSamples <= 0)
        return 0.0f;

    const auto w = clampWindow (startSample, numSamples, buf.getNumSamples());
    if (w.length < rmsWindowSamples)
        return 0.0f;

    const int numHops = w.length / rmsWindowSamples;
    if (numHops < 2)
        return 0.0f;

    // Compute one RMS value per non-overlapping hop.  Linear-fit slope vs
    // sample index of each hop's centre.
    double sumX = 0.0, sumY = 0.0, sumXY = 0.0, sumXX = 0.0;
    for (int h = 0; h < numHops; ++h)
    {
        const int hopStart = w.start + h * rmsWindowSamples;
        const float hopRms = rms (buf, hopStart, rmsWindowSamples);
        const double x = hopStart + 0.5 * rmsWindowSamples;  // hop centre
        const double y = hopRms;
        sumX  += x;
        sumY  += y;
        sumXY += x * y;
        sumXX += x * x;
    }

    const double n         = numHops;
    const double denom     = n * sumXX - sumX * sumX;
    if (denom == 0.0)
        return 0.0f;
    return static_cast<float> ((n * sumXY - sumX * sumY) / denom);
}

std::optional<int> timeToSilence (const juce::AudioBuffer<float>& buf,
                                   int noteOffSample,
                                   float dbfsThreshold,
                                   int minSilenceSamples,
                                   int rmsWindowSamples)
{
    if (rmsWindowSamples <= 0 || minSilenceSamples <= 0)
        return std::nullopt;

    const int total = buf.getNumSamples();
    if (noteOffSample < 0 || noteOffSample >= total)
        return std::nullopt;

    const float thresholdLinear = dbfsToLinear (dbfsThreshold);
    const int   channels        = buf.getNumChannels();
    if (channels == 0)
        return std::nullopt;

    // Walk forward from noteOffSample using a sliding RMS window.  Whenever
    // the window's RMS first dips below threshold we record the candidate
    // start; we then keep walking and verify the window stays below for the
    // requested duration before committing.
    int candidate = -1;

    for (int start = noteOffSample;
         start + rmsWindowSamples <= total;
         ++start)
    {
        const float r = rms (buf, start, rmsWindowSamples);
        if (r < thresholdLinear)
        {
            if (candidate < 0)
                candidate = start;

            if (start - candidate + 1 >= minSilenceSamples)
                return candidate;
        }
        else
        {
            candidate = -1;
        }
    }
    return std::nullopt;
}

}  // namespace vstdelayest::measure::features
