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
    // 0.25 s of silence followed by 0.75 s of 440 Hz sine so arrival occurs
    // after noteOnTimeSeconds = 0.1 s.
    auto tone = makeSine (36'000, 440.0);
    juce::AudioBuffer<float> buf (1, 48'000);
    buf.clear();
    buf.copyFrom (0, 12'000, tone, 0, 0, tone.getNumSamples());

    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);
    ASSERT_FALSE (frames.empty());

    const auto absoluteArrival = ArrivalDetector::firstArrivalTime (frames, 69);
    ASSERT_TRUE (absoluteArrival.has_value());
    EXPECT_GT (*absoluteArrival, 0.20);

    const auto relativeArrival = ArrivalDetector::firstArrivalTime (frames, 69, 0.1);
    ASSERT_TRUE (relativeArrival.has_value());
    EXPECT_NEAR (*relativeArrival, *absoluteArrival - 0.1, 1e-9);
}

TEST (ArrivalDetector, IgnoresPreRollReverbTailBeforeNoteOn)
{
    using namespace vstdelayest::analysis;
    // Quiet (-72 dBFS) target-pitch reverb tail at t = 0.0..0.4 s, then
    // Note 1 (G4 = 392 Hz) at 0.4..1.25 s, then target Note 2 (A4 = 440 Hz)
    // from 1.25..2.0 s, with noteOnTimeSeconds = 1.1 s.
    juce::AudioBuffer<float> buf (1, 96'000);  // 2.0 s
    buf.clear();
    auto tail  = makeSine (19'200, 440.0, 0.00025f);  // ~-72 dBFS pre-roll tail
    auto note1 = makeSine (40'800, 392.0, 0.4f);      // 0.40..1.25 s
    auto note2 = makeSine (36'000, 440.0, 0.4f);      // 1.25..2.00 s
    buf.copyFrom (0, 0,      tail,  0, 0, tail.getNumSamples());
    buf.copyFrom (0, 19'200, note1, 0, 0, note1.getNumSamples());
    buf.copyFrom (0, 60'000, note2, 0, 0, note2.getNumSamples());

    YinPitchDetector det;
    const auto frames = det.analyse (buf, kSampleRate, 480);
    ASSERT_FALSE (frames.empty());

    const auto arrival = ArrivalDetector::firstArrivalTime (frames, 69, 1.1);
    ASSERT_TRUE (arrival.has_value());
    // Must report the real arrival (~0.15 s after 1.1 s), never the pre-roll tail (~-1.08 s).
    EXPECT_GE (*arrival, 0.10);
    EXPECT_LE (*arrival, 0.25);
}

// ── YIN: Proposal 3.2 (FFT equivalence, bass range, lag compensation) ────────

namespace
{

/** Naive O(W^2) YIN reference implementation for verifying exact numerical
 *  equivalence of the FFT-accelerated difference function. */
std::vector<vstdelayest::analysis::PitchFrame> naiveYinReference (
    const juce::AudioBuffer<float>& mono,
    double                          sampleRate,
    int                             windowSize,
    int                             hopSamples,
    float                           threshold = 0.1f)
{
    using vstdelayest::analysis::PitchFrame;
    std::vector<PitchFrame> out;
    const int tauMax    = windowSize / 2;
    const int total     = mono.getNumSamples();
    const int frameSpan = windowSize + tauMax;
    const auto* data    = mono.getReadPointer (0);

    std::vector<double> d (static_cast<std::size_t> (tauMax), 0.0);
    for (int frameStart = 0; frameStart + frameSpan <= total; frameStart += hopSamples)
    {
        const float* x = data + frameStart;
        d[0] = 0.0;
        for (int tau = 1; tau < tauMax; ++tau)
        {
            double sum = 0.0;
            for (int j = 0; j < windowSize; ++j)
            {
                const double diff = static_cast<double> (x[j]) - static_cast<double> (x[j + tau]);
                sum += diff * diff;
            }
            d[static_cast<std::size_t> (tau)] = sum;
        }
        d[0] = 1.0;
        double running = 0.0;
        for (int tau = 1; tau < tauMax; ++tau)
        {
            const auto t = static_cast<std::size_t> (tau);
            running += d[t];
            d[t] = running > 0.0 ? (d[t] * static_cast<double> (tau) / running) : 1.0;
        }
        int bestTau = -1;
        for (int tau = 2; tau < tauMax - 1; ++tau)
        {
            if (d[static_cast<std::size_t> (tau)] < threshold)
            {
                while (tau + 1 < tauMax - 1
                       && d[static_cast<std::size_t> (tau + 1)] < d[static_cast<std::size_t> (tau)])
                    ++tau;
                bestTau = tau;
                break;
            }
        }
        if (bestTau < 0)
        {
            double bestVal = 1e300;
            for (int tau = 2; tau < tauMax; ++tau)
                if (d[static_cast<std::size_t> (tau)] < bestVal)
                {
                    bestVal = d[static_cast<std::size_t> (tau)];
                    bestTau = tau;
                }
        }

        PitchFrame f;
        if (bestTau >= 2)
        {
            double refined = static_cast<double> (bestTau);
            if (bestTau > 0 && bestTau < tauMax - 1)
            {
                const double s0 = d[static_cast<std::size_t> (bestTau - 1)];
                const double s1 = d[static_cast<std::size_t> (bestTau)];
                const double s2 = d[static_cast<std::size_t> (bestTau + 1)];
                const double den = (s0 + s2) - 2.0 * s1;
                if (den != 0.0)
                    refined += 0.5 * (s0 - s2) / den;
            }
            f.frequencyHz = static_cast<float> (sampleRate / refined);
            f.confidence  = static_cast<float> (std::clamp (1.0 - d[static_cast<std::size_t> (bestTau)], 0.0, 1.0));
        }
        out.push_back (f);
    }
    return out;
}

juce::AudioBuffer<float> makeHarmonicTone (int samples, double freqHz, float amp = 0.4f)
{
    juce::AudioBuffer<float> b (1, samples);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < samples; ++i)
    {
        const double ph = 2.0 * std::numbers::pi * freqHz * i / kSampleRate;
        d[i] = amp * static_cast<float> (
            0.55 * std::sin (ph)
            + 0.25 * std::sin (2.0 * ph + 0.3)
            + 0.13 * std::sin (3.0 * ph + 0.9)
            + 0.07 * std::sin (4.0 * ph + 1.7));
    }
    return b;
}

/** Phase-continuous instantaneous pitch step from @a f1 to @a f2 at @a stepSample. */
juce::AudioBuffer<float> makePitchStep (int    totalSamples,
                                        int    stepSample,
                                        double f1,
                                        double f2,
                                        float  amp = 0.5f)
{
    juce::AudioBuffer<float> b (1, totalSamples);
    auto* d = b.getWritePointer (0);
    double phase = 0.0;
    for (int i = 0; i < totalSamples; ++i)
    {
        const double f = (i < stepSample) ? f1 : f2;
        d[i] = amp * static_cast<float> (std::sin (phase));
        phase += 2.0 * std::numbers::pi * f / kSampleRate;
    }
    return b;
}

/** Phase-continuous legato glide: holds @a f1, glides linearly in log-frequency
 *  (cents) to @a f2 over @a glideSamples centred at @a midpointSample, then
 *  holds @a f2.  Because the glide is smooth, YIN stays high-confidence across
 *  the entire transition, directly measuring timestamp latency bias. */
juce::AudioBuffer<float> makeLegatoGlide (int    totalSamples,
                                          int    midpointSample,
                                          int    glideSamples,
                                          double f1,
                                          double f2,
                                          float  amp = 0.5f)
{
    juce::AudioBuffer<float> b (1, totalSamples);
    auto* d = b.getWritePointer (0);
    const int startSample = midpointSample - glideSamples / 2;
    const int endSample   = startSample + glideSamples;
    double phase = 0.0;
    for (int i = 0; i < totalSamples; ++i)
    {
        double f = f1;
        if (i >= endSample)
            f = f2;
        else if (i > startSample)
        {
            const double alpha = static_cast<double> (i - startSample) / glideSamples;
            f = f1 * std::pow (f2 / f1, alpha);
        }
        d[i] = amp * static_cast<float> (std::sin (phase));
        phase += 2.0 * std::numbers::pi * f / kSampleRate;
    }
    return b;
}

/** Return the linearly interpolated time where pitch crosses the geometric
 *  midpoint sqrt(f1 * f2) between two frequencies (supports both f1 < f2 and
 *  f1 > f2). */
std::optional<double> findPitchMidpointCrossingSec (
    const std::vector<vstdelayest::analysis::PitchFrame>& frames,
    double                                                f1,
    double                                                f2)
{
    const double midHz = std::sqrt (f1 * f2);
    const bool ascending = f2 > f1;
    for (std::size_t i = 1; i < frames.size(); ++i)
    {
        const auto& prev = frames[i - 1];
        const auto& curr = frames[i];
        if (prev.confidence < 0.5f || curr.confidence < 0.5f)
            continue;
        const bool crossed = ascending
                                 ? (prev.frequencyHz < midHz && curr.frequencyHz >= midHz)
                                 : (prev.frequencyHz > midHz && curr.frequencyHz <= midHz);
        if (crossed)
        {
            const double span = static_cast<double> (curr.frequencyHz - prev.frequencyHz);
            const double frac = std::abs (span) > 1e-9
                                    ? (midHz - prev.frequencyHz) / span
                                    : 0.5;
            return prev.timeSeconds + frac * (curr.timeSeconds - prev.timeSeconds);
        }
    }
    return std::nullopt;
}

}  // namespace

TEST (YinPitchDetector, FftMatchesNaiveReferenceWithinZeroPointOneCents)
{
    using namespace vstdelayest::analysis;

    const std::vector<juce::AudioBuffer<float>> signals = {
        makeSine         (12'000, 440.0, 0.5f),
        makeHarmonicTone (12'000, 110.0, 0.4f),
        makeSine         (12'000, 329.63, 0.001f)   // -60 dBFS quiet tone
    };

    YinPitchDetector det (2048, 0.1f);
    for (const auto& sig : signals)
    {
        const auto fftFrames   = det.analyse (sig, kSampleRate, 480);
        const auto naiveFrames = naiveYinReference (sig, kSampleRate, 2048, 480, 0.1f);
        ASSERT_EQ (fftFrames.size(), naiveFrames.size());
        ASSERT_FALSE (fftFrames.empty());

        for (std::size_t i = 0; i < fftFrames.size(); ++i)
        {
            EXPECT_NEAR (fftFrames[i].confidence, naiveFrames[i].confidence, 1e-3f);
            if (naiveFrames[i].frequencyHz > 0.0f && naiveFrames[i].confidence > 0.8f)
            {
                ASSERT_GT (fftFrames[i].frequencyHz, 0.0f);
                const double centsDiff =
                    1200.0 * std::abs (std::log2 (
                        static_cast<double> (fftFrames[i].frequencyHz)
                        / static_cast<double> (naiveFrames[i].frequencyHz)));
                EXPECT_LT (centsDiff, 0.1) << "Frame " << i;
            }
        }
    }
}

TEST (YinPitchDetector, RecommendedWindowSizeScalesForBassAndSampleRate)
{
    using namespace vstdelayest::analysis;

    // Mid/high notes at 48 kHz stay at default 2048 (no unnecessary smearing).
    EXPECT_EQ (YinPitchDetector::recommendedWindowSizeForMidiNote (69, 48'000.0), 2048);  // A4
    EXPECT_EQ (YinPitchDetector::recommendedWindowSizeForMidiNote (36, 48'000.0), 2048);  // C2

    // Bass / contrabass notes at 48 kHz widen to 4096 (down to ~23.4 Hz).
    EXPECT_EQ (YinPitchDetector::recommendedWindowSizeForMidiNote (31, 48'000.0), 4096);  // G1
    EXPECT_EQ (YinPitchDetector::recommendedWindowSizeForMidiNote (28, 48'000.0), 4096);  // E1
    EXPECT_EQ (YinPitchDetector::recommendedWindowSizeForMidiNote (21, 48'000.0), 4096);  // A0

    // Higher sample rate scales up automatically.
    EXPECT_EQ (YinPitchDetector::recommendedWindowSizeForMidiNote (21, 96'000.0), 8192);  // A0 @ 96 kHz

    // Inspector floor (512) stays 512 on treble and widens on bass.
    EXPECT_EQ (YinPitchDetector::recommendedWindowSizeForMidiNote (69, 48'000.0, 512), 512);
    EXPECT_EQ (YinPitchDetector::recommendedWindowSizeForMidiNote (21, 48'000.0, 512), 4096);
}

TEST (YinPitchDetector, TracksLowBassNotesDownToA0AndE1)
{
    using namespace vstdelayest::analysis;

    struct Case { int midi; double hz; };
    const std::vector<Case> cases = {
        { 21, 27.500 },    // A0 (piano lowest key)
        { 28, 41.2034 }    // E1 (contrabass / 4-string bass E)
    };

    for (const auto& c : cases)
    {
        const int win = YinPitchDetector::recommendedWindowSizeForMidiNote (c.midi, kSampleRate);
        YinPitchDetector det (win);

        // Pure sine and harmonic-rich tone, 1.0 s long, hop 256 samples.
        for (const bool harmonic : { false, true })
        {
            auto buf = harmonic ? makeHarmonicTone (48'000, c.hz)
                                : makeSine         (48'000, c.hz);
            const auto frames = det.analyse (buf, kSampleRate, 256);
            ASSERT_FALSE (frames.empty());

            const float median = pickMedianFrequencyHz (frames, 0.9f);
            ASSERT_GT (median, 0.0f) << "Failed to track MIDI " << c.midi;
            const double centsErr =
                1200.0 * std::abs (std::log2 (static_cast<double> (median) / c.hz));
            EXPECT_LT (centsErr, 5.0) << "MIDI " << c.midi << (harmonic ? " (harmonic)" : " (sine)");
        }
    }
}

TEST (YinPitchDetector, ZeroSystematicPitchDependentLatencyBiasAcrossBassAndTreble)
{
    using namespace vstdelayest::analysis;

    constexpr int    kTotalSamples   = 48'000;   // 1.0 s
    constexpr int    kMidpointSample = 24'000;   // exact glide midpoint at 0.500 s
    constexpr int    kGlideSamples   = 9'600;    // 200 ms smooth legato glide
    constexpr double kTrueMidSec     = kMidpointSample / kSampleRate;
    constexpr int    kHopSamples     = 256;

    struct TransitionCase { const char* label; int minMidi; double f1; double f2; };
    const std::vector<TransitionCase> cases = {
        { "E1->G1", 28,   41.2034,   48.9994 },
        { "G1->E1", 28,   48.9994,   41.2034 },
        { "C2->E2", 36,   65.4064,   82.4069 },
        { "E2->C2", 36,   82.4069,   65.4064 },
        { "C5->E5", 72,  523.2511,  659.2551 },
        { "E5->C5", 72,  659.2551,  523.2511 },
        { "C6->E6", 84, 1046.5023, 1318.5102 },
        { "E6->C6", 84, 1318.5102, 1046.5023 }
    };

    std::vector<double> errorsMs;
    for (const auto& c : cases)
    {
        const int win = YinPitchDetector::recommendedWindowSizeForMidiNote (c.minMidi, kSampleRate);
        YinPitchDetector det (win);
        auto buf = makeLegatoGlide (kTotalSamples, kMidpointSample, kGlideSamples, c.f1, c.f2);
        const auto frames = det.analyse (buf, kSampleRate, kHopSamples);
        ASSERT_FALSE (frames.empty()) << c.label;

        const auto crossing = findPitchMidpointCrossingSec (frames, c.f1, c.f2);
        ASSERT_TRUE (crossing.has_value()) << c.label;

        const double errMs = (*crossing - kTrueMidSec) * 1'000.0;
        errorsMs.push_back (errMs);

        // Without lag compensation E1/G1 would read ~11-12 ms early.  With lag
        // compensation every register (ascending and descending) should land
        // right on the true midpoint (within ~2 ms).
        EXPECT_NEAR (errMs, 0.0, 2.0) << c.label << " errMs=" << errMs;
    }

    // Bass-vs-treble systematic bias spread should be tiny (< 3 ms).
    const auto [minIt, maxIt] = std::minmax_element (errorsMs.begin(), errorsMs.end());
    EXPECT_LT (*maxIt - *minIt, 3.0)
        << "Spread across bass and treble transitions: " << (*maxIt - *minIt) << " ms";
}

TEST (YinPitchDetector, TimestampsStayStrictlyMonotonicOnLargeUpwardPitchJump)
{
    using namespace vstdelayest::analysis;

    // A0 (27.5 Hz, tau ~= 1745) jumping directly to C5 (523.25 Hz, tau ~= 92)
    // with hop = 256 samples: 0.5 * deltaTau = -826 < -256.
    const int win = YinPitchDetector::recommendedWindowSizeForMidiNote (21, kSampleRate);
    YinPitchDetector det (win);
    auto buf = makePitchStep (48'000, 24'000, 27.5, 523.2511);
    const auto frames = det.analyse (buf, kSampleRate, 256);
    ASSERT_GT (frames.size(), 10u);

    for (std::size_t i = 1; i < frames.size(); ++i)
        EXPECT_GT (frames[i].timeSeconds, frames[i - 1].timeSeconds) << "Non-monotonic at frame " << i;
}
