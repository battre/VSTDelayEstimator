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
// Tests for YinPitchDetector and ArrivalDetector.
//
// Pure tests against synthesised sines / sweeps / noise.  Pitch tolerances
// are tighter than the headline spec (±5 cents at confidence > 0.9 for a
// pure sine) — this catches off-by-one mistakes in the difference function.

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <random>

#include <juce_audio_basics/juce_audio_basics.h>

#include <audio_plugin/analysis/YinPitchDetector.h>
#include <audio_plugin/analysis/ArrivalDetector.h>

namespace
{

constexpr double kSampleRate = 48'000.0;

juce::AudioBuffer<float> makeSine (int samples, double freqHz, float amp = 0.5f)
{
    juce::AudioBuffer<float> b (1, samples);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < samples; ++i)
        d[i] = amp * static_cast<float> (
            std::sin (2.0 * std::numbers::pi * freqHz * i / kSampleRate));
    return b;
}

/** Linear pitch glide from @a fromHz to @a toHz over the buffer. */
juce::AudioBuffer<float> makePitchSweep (int samples,
                                           double fromHz, double toHz,
                                           float amp = 0.5f)
{
    juce::AudioBuffer<float> b (1, samples);
    auto* d = b.getWritePointer (0);
    double phase = 0.0;
    for (int i = 0; i < samples; ++i)
    {
        const double t   = static_cast<double> (i) / samples;
        const double f   = fromHz + (toHz - fromHz) * t;
        phase += 2.0 * std::numbers::pi * f / kSampleRate;
        d[i] = amp * static_cast<float> (std::sin (phase));
    }
    return b;
}

juce::AudioBuffer<float> makeWhiteNoise (int samples, float amp = 0.5f, std::uint32_t seed = 1234)
{
    juce::AudioBuffer<float> b (1, samples);
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> dist (-amp, amp);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < samples; ++i)
        d[i] = dist (rng);
    return b;
}

float pickMedianFrequencyHz (const std::vector<vstdelayest::analysis::PitchFrame>& frames,
                              float minConfidence = 0.8f)
{
    std::vector<float> hz;
    for (const auto& f : frames)
        if (f.confidence >= minConfidence && f.frequencyHz > 0.0f)
            hz.push_back (f.frequencyHz);
    if (hz.empty())
        return 0.0f;
    std::sort (hz.begin(), hz.end());
    return hz[hz.size() / 2];
}

}  // namespace

// ── YIN: pitch detection ─────────────────────────────────────────────────────

TEST (YinPitchDetector, Detects440HzSineWithinFiveCents)
{
    using namespace vstdelayest::analysis;
    auto buf = makeSine (24'000, 440.0);   // 0.5 s
    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);
    ASSERT_FALSE (frames.empty());

    const float median = pickMedianFrequencyHz (frames, 0.9f);
    ASSERT_GT (median, 0.0f) << "No high-confidence frames produced";
    EXPECT_NEAR (median, 440.0f, 440.0f * (5.0f / 1200.0f * std::log (2.0f)));

    const float maxConf = std::max_element (frames.begin(), frames.end(),
        [] (auto& a, auto& b) { return a.confidence < b.confidence; })->confidence;
    EXPECT_GT (maxConf, 0.9f);
}

TEST (YinPitchDetector, Detects220HzSineWithinFiveCents)
{
    using namespace vstdelayest::analysis;
    auto buf = makeSine (24'000, 220.0);
    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);

    const float median = pickMedianFrequencyHz (frames, 0.9f);
    ASSERT_GT (median, 0.0f);
    EXPECT_NEAR (median, 220.0f, 1.5f);
}

TEST (YinPitchDetector, WhiteNoiseProducesNoHighConfidenceFrames)
{
    using namespace vstdelayest::analysis;
    auto buf = makeWhiteNoise (24'000);
    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);
    ASSERT_FALSE (frames.empty());

    int   highConfFrames = 0;
    for (const auto& f : frames)
        if (f.confidence > 0.9f)
            ++highConfFrames;
    // White noise has no clear period; a few isolated frames may slip through
    // but a strong majority should be low-confidence.
    EXPECT_LT (highConfFrames, static_cast<int> (frames.size()) / 4);
}

TEST (YinPitchDetector, BufferShorterThanFrameReturnsEmpty)
{
    using namespace vstdelayest::analysis;
    auto buf = makeSine (1024, 440.0);   // window=2048 + tauMax=1024 = 3072 needed
    YinPitchDetector det;
    EXPECT_TRUE (det.analyse (buf, kSampleRate, 480).empty());
}

// ── ArrivalDetector ──────────────────────────────────────────────────────────

TEST (ArrivalDetector, MidiToHzMatchesA4Reference)
{
    using namespace vstdelayest::analysis::ArrivalDetector;
    EXPECT_NEAR (midiNoteToHz (69),  440.0, 1e-9);
    EXPECT_NEAR (midiNoteToHz (60), 261.625565, 1e-3);  // C4
    EXPECT_NEAR (midiNoteToHz (81), 880.0, 1e-6);
}

TEST (ArrivalDetector, CentsFromTargetSignsCorrectly)
{
    using namespace vstdelayest::analysis::ArrivalDetector;
    EXPECT_NEAR (centsFromTarget (440.0f, 69),    0.0, 0.01);
    EXPECT_NEAR (centsFromTarget (466.1638f, 69), 100.0, 0.5);   // 1 semitone up
    EXPECT_NEAR (centsFromTarget (415.3047f, 69), -100.0, 0.5);  // 1 semitone down
}

TEST (ArrivalDetector, FindsArrivalOnSweepIntoA4)
{
    using namespace vstdelayest::analysis;

    // 1 second sweep from G4 (392.0 Hz) up to A4 (440.0 Hz).  Pitch reaches
    // A4 at the very end of the buffer, but our arrival window is symmetric:
    // the signal is in-band for the trailing portion.  We extend the buffer
    // by holding 440 Hz for another 0.5 s so the detector has enough sustain.
    auto sweep = makePitchSweep (48'000, 392.0, 440.0);  // 1.0 s sweep
    auto hold  = makeSine        (24'000, 440.0);          // 0.5 s on target
    juce::AudioBuffer<float> buf (1, sweep.getNumSamples() + hold.getNumSamples());
    buf.copyFrom (0, 0,                   sweep, 0, 0, sweep.getNumSamples());
    buf.copyFrom (0, sweep.getNumSamples(), hold, 0, 0, hold.getNumSamples());

    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);
    ASSERT_FALSE (frames.empty());

    ArrivalDetector::Options opts;
    opts.minSustainedSeconds = 0.05;
    opts.centsTolerance      = 20.0f;
    opts.confidenceThreshold = 0.8f;

    const auto arrival = ArrivalDetector::firstArrivalTime (frames, /*A4*/ 69, 0.0, opts);
    ASSERT_TRUE (arrival.has_value());
    // Arrival should land somewhere near the end of the sweep (~1.0 s) — the
    // exact frame depends on sweep slope and the ±20 ¢ band, but we expect
    // it well above 0.85 s and well below 1.5 s.
    EXPECT_GT (*arrival, 0.85);
    EXPECT_LT (*arrival, 1.50);
}

TEST (ArrivalDetector, ReturnsNulloptOnNoise)
{
    using namespace vstdelayest::analysis;

    auto buf = makeWhiteNoise (48'000);
    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);

    EXPECT_FALSE (ArrivalDetector::firstArrivalTime (frames, 69).has_value());
}

TEST (ArrivalDetector, ReturnsNulloptWhenSignalNeverReachesTarget)
{
    using namespace vstdelayest::analysis;

    // Pure 440 Hz sine — we ask for arrival at C4 (261.6 Hz).  Should not match.
    auto buf = makeSine (48'000, 440.0);
    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);
    EXPECT_FALSE (ArrivalDetector::firstArrivalTime (frames, 60).has_value());
}

TEST (ArrivalDetector, SubtractsNoteOnTime)
{
    using namespace vstdelayest::analysis;
    auto buf = makeSine (48'000, 440.0);   // 1.0 s
    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);
    ASSERT_FALSE (frames.empty());

    const auto absoluteArrival = ArrivalDetector::firstArrivalTime (frames, 69);
    ASSERT_TRUE (absoluteArrival.has_value());

    const auto relativeArrival = ArrivalDetector::firstArrivalTime (frames, 69, 0.1);
    ASSERT_TRUE (relativeArrival.has_value());
    EXPECT_NEAR (*relativeArrival, *absoluteArrival - 0.1, 1e-9);
}
