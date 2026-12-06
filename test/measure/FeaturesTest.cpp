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
// Tests for Features.{h,cpp}.
//
// Pure / no-plugin tests against synthetic buffers with known expected
// values.  Each test names the signal it constructs in a comment so future
// readers can predict the expected outputs without running the test.

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

#include <juce_audio_basics/juce_audio_basics.h>

#include <audio_plugin/measure/Features.h>

namespace
{

// ── Synthetic-signal helpers ─────────────────────────────────────────────────

juce::AudioBuffer<float> makeSilent (int channels, int samples)
{
    juce::AudioBuffer<float> b (channels, samples);
    b.clear();
    return b;
}

juce::AudioBuffer<float> makeConstant (int channels, int samples, float value)
{
    juce::AudioBuffer<float> b (channels, samples);
    for (int ch = 0; ch < channels; ++ch)
    {
        auto* d = b.getWritePointer (ch);
        for (int i = 0; i < samples; ++i)
            d[i] = value;
    }
    return b;
}

juce::AudioBuffer<float> makeSine (int channels, int samples,
                                     double frequencyHz, double sampleRate,
                                     float amplitude = 1.0f)
{
    juce::AudioBuffer<float> b (channels, samples);
    for (int ch = 0; ch < channels; ++ch)
    {
        auto* d = b.getWritePointer (ch);
        for (int i = 0; i < samples; ++i)
            d[i] = amplitude * static_cast<float> (
                std::sin (2.0 * std::numbers::pi * frequencyHz * i / sampleRate));
    }
    return b;
}

/** Linear ramp up to a peak at @a peakSample, then linear decay to zero. */
juce::AudioBuffer<float> makeRampToPeak (int samples, int peakSample, float peakValue)
{
    juce::AudioBuffer<float> b (1, samples);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < samples; ++i)
    {
        if (i <= peakSample && peakSample > 0)
            d[i] = peakValue * (static_cast<float> (i) / static_cast<float> (peakSample));
        else if (i > peakSample && samples - peakSample > 1)
            d[i] = peakValue * (1.0f - static_cast<float> (i - peakSample)
                                          / static_cast<float> (samples - peakSample - 1));
        else
            d[i] = peakValue;
    }
    return b;
}

/** Step function: zero before @a stepSample, @a level afterwards. */
juce::AudioBuffer<float> makeStep (int samples, int stepSample, float level)
{
    juce::AudioBuffer<float> b (1, samples);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < samples; ++i)
        d[i] = (i < stepSample) ? 0.0f : level;
    return b;
}

}  // namespace

// ── dB conversions ───────────────────────────────────────────────────────────

TEST (Features, DbfsToLinearRoundTrip)
{
    using namespace vstdelayest::measure::features;
    EXPECT_NEAR (dbfsToLinear (0.0f),    1.0f, 1e-6f);
    EXPECT_NEAR (dbfsToLinear (-6.0f),   0.5012f, 1e-3f);
    EXPECT_NEAR (dbfsToLinear (-20.0f),  0.1f, 1e-6f);
    EXPECT_NEAR (linearToDbfs (1.0f),    0.0f, 1e-3f);
    EXPECT_NEAR (linearToDbfs (0.5f),   -6.0206f, 1e-2f);
    EXPECT_LT  (linearToDbfs (0.0f),   -100.0f);
}

// ── rms ──────────────────────────────────────────────────────────────────────

TEST (Features, RmsOfSilenceIsZero)
{
    auto b = makeSilent (2, 256);
    EXPECT_FLOAT_EQ (vstdelayest::measure::features::rms (b, 0, 256), 0.0f);
}

TEST (Features, RmsOfConstantUnityIsUnity)
{
    auto b = makeConstant (1, 100, 1.0f);
    EXPECT_NEAR (vstdelayest::measure::features::rms (b, 0, 100), 1.0f, 1e-6f);
}

TEST (Features, RmsOfFullScaleSineIsSqrtHalf)
{
    auto b = makeSine (1, 48'000, 1000.0, 48'000.0, 1.0f);
    EXPECT_NEAR (vstdelayest::measure::features::rms (b, 0, 48'000),
                  std::sqrt (0.5f), 1e-3f);
}

TEST (Features, RmsClampsOutOfRangeWindowGracefully)
{
    auto b = makeConstant (1, 100, 1.0f);
    using namespace vstdelayest::measure::features;
    EXPECT_FLOAT_EQ (rms (b,  -50, 200), 1.0f);  // shrinks to [0, 100)
    EXPECT_FLOAT_EQ (rms (b,  200,  10), 0.0f);  // entirely past end
    EXPECT_FLOAT_EQ (rms (b,    0,   0), 0.0f);  // zero-length
}

// ── peak ─────────────────────────────────────────────────────────────────────

TEST (Features, PeakOfSineEqualsAmplitude)
{
    auto b = makeSine (1, 4800, 1000.0, 48'000.0, 0.7f);
    EXPECT_NEAR (vstdelayest::measure::features::peak (b, 0, 4800), 0.7f, 1e-3f);
}

TEST (Features, PeakOfSilenceIsZero)
{
    auto b = makeSilent (1, 100);
    EXPECT_FLOAT_EQ (vstdelayest::measure::features::peak (b, 0, 100), 0.0f);
}

// ── timeToPeak ───────────────────────────────────────────────────────────────

TEST (Features, TimeToPeakOnRampLandsAtPeakSample)
{
    auto b = makeRampToPeak (1000, 234, 0.8f);
    auto p = vstdelayest::measure::features::timeToPeak (b, 0, 1000);
    ASSERT_TRUE (p.has_value());
    EXPECT_EQ (*p, 234);
}

TEST (Features, TimeToPeakOnEmptyWindowReturnsNullopt)
{
    auto b = makeRampToPeak (1000, 234, 0.8f);
    EXPECT_FALSE (vstdelayest::measure::features::timeToPeak (b, 1000, 100).has_value());
}

// ── firstSampleAbove ─────────────────────────────────────────────────────────

TEST (Features, FirstSampleAboveOnRampReturnsCrossingSample)
{
    using namespace vstdelayest::measure::features;
    auto b = makeRampToPeak (1000, 999, 1.0f);  // monotonic ramp 0 → 1
    // Threshold of 0.5 (= -6.0206 dBFS).  The ramp value at sample i is
    // i/999, so i = 500 -> 0.5005 just exceeds 0.5.
    const auto idx = firstSampleAbove (b, -6.0f, 0, 1000);
    ASSERT_TRUE (idx.has_value());
    EXPECT_GE (*idx, 499);
    EXPECT_LE (*idx, 502);
}

TEST (Features, FirstSampleAboveBelowFloorReturnsNullopt)
{
    auto b = makeConstant (1, 1000, 0.001f);
    EXPECT_FALSE (vstdelayest::measure::features::firstSampleAbove (
                       b, -20.0f /* = 0.1 linear */, 0, 1000)
                    .has_value());
}

// ── timeToNinetyPctSustain ───────────────────────────────────────────────────

TEST (Features, TimeToNinetyPctSustainOnStepLandsNearStep)
{
    using namespace vstdelayest::measure::features;
    constexpr int stepAt = 500;
    auto b = makeStep (4'800, stepAt, 1.0f);  // unity step
    const float sustain = sustainLevel (b, 1'000, 3'000);
    EXPECT_NEAR (sustain, 1.0f, 1e-3f);

    constexpr int rmsWin = 64;
    const auto idx = timeToNinetyPctSustain (b, 0, 4'800, sustain, rmsWin);
    ASSERT_TRUE (idx.has_value());
    // Once the window is fully past the step its RMS is exactly 1.0 (== 90%
    // of 1.0 trivially).  That happens at stepAt + rmsWin - 1.
    EXPECT_GE (*idx, stepAt);
    EXPECT_LE (*idx, stepAt + rmsWin);
}

TEST (Features, TimeToNinetyPctSustainOnSilenceReturnsNullopt)
{
    using namespace vstdelayest::measure::features;
    auto b = makeSilent (1, 4'800);
    EXPECT_FALSE (timeToNinetyPctSustain (b, 0, 4'800, 1.0f, 64).has_value());
}

TEST (Features, TimeToNinetyPctSustainRejectsBadArgs)
{
    using namespace vstdelayest::measure::features;
    auto b = makeConstant (1, 1'000, 1.0f);
    EXPECT_FALSE (timeToNinetyPctSustain (b, 0, 1'000, 1.0f,  0).has_value());
    EXPECT_FALSE (timeToNinetyPctSustain (b, 0, 1'000, 0.0f, 64).has_value());
}

// ── sustainDriftSlope ────────────────────────────────────────────────────────

TEST (Features, SustainDriftSlopeOfConstantIsZero)
{
    using namespace vstdelayest::measure::features;
    auto b = makeConstant (1, 4'800, 0.5f);
    EXPECT_NEAR (sustainDriftSlope (b, 0, 4'800, 480), 0.0f, 1e-6f);
}

TEST (Features, SustainDriftSlopeOfRampIsPositive)
{
    using namespace vstdelayest::measure::features;
    // Linear ramp 0 → 1 over 4800 samples; per-hop RMS rises monotonically,
    // so the fitted slope is strictly positive.
    juce::AudioBuffer<float> b (1, 4'800);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < 4'800; ++i)
        d[i] = static_cast<float> (i) / 4'800.0f;

    const auto slope = sustainDriftSlope (b, 0, 4'800, 480);
    EXPECT_GT (slope, 0.0f);
    EXPECT_LT (slope, 1.0f);  // sanity bound
}

TEST (Features, SustainDriftSlopeNeedsAtLeastTwoHops)
{
    using namespace vstdelayest::measure::features;
    auto b = makeConstant (1, 100, 0.5f);
    // Window of 100 samples with a 200-sample hop yields zero hops.
    EXPECT_FLOAT_EQ (sustainDriftSlope (b, 0, 100, 200), 0.0f);
}

// ── timeToSilence ────────────────────────────────────────────────────────────

TEST (Features, TimeToSilenceFiresAtGateOff)
{
    using namespace vstdelayest::measure::features;
    // Constant 0.5 from samples 0..1999; silence from 2000..end.
    juce::AudioBuffer<float> b (1, 4'800);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < 4'800; ++i)
        d[i] = (i < 2'000) ? 0.5f : 0.0f;

    constexpr int rmsWin     = 64;
    constexpr int minSilence = 480;
    const auto idx = timeToSilence (b, 1'500 /* note-off */,
                                     -60.0f /* threshold */,
                                     minSilence, rmsWin);
    ASSERT_TRUE (idx.has_value());
    // Once the window is entirely past sample 2000, RMS is exactly zero.
    // The first such start is sample 2000 (window [2000, 2064)).
    EXPECT_GE (*idx, 2'000 - rmsWin);
    EXPECT_LE (*idx, 2'000 + 8);
}

TEST (Features, TimeToSilenceReturnsNullOnEternalTone)
{
    using namespace vstdelayest::measure::features;
    auto b = makeConstant (1, 4'800, 0.5f);
    EXPECT_FALSE (timeToSilence (b, 0, -60.0f, 480, 64).has_value());
}
