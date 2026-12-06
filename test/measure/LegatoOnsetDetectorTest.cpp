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
// Coverage for the pluggable legato-onset detectors.
//
// Each test builds a synthetic mono buffer with a known legato
// characteristic (pitch slide, pitch wobble, crossfaded transition) and
// the corresponding pitch frames, runs each detector with default
// parameters, and asserts where it lands.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <juce_audio_basics/juce_audio_basics.h>

#include <audio_plugin/analysis/ArrivalDetector.h>
#include <audio_plugin/analysis/PitchDetector.h>
#include <audio_plugin/measure/LegatoOnsetDetector.h>

namespace
{

using vstdelayest::analysis::PitchFrame;
using namespace vstdelayest::measure;

constexpr int    kSampleRate = 48'000;
constexpr int    kNote1      = 60;
constexpr int    kNote2      = 62;   // +2 semitones up

/** Build synthetic pitch frames for a linear slide between two notes.
 *
 *  @param slideStartMs  time at which the slide begins (relative to
 *                       buffer start, ms).
 *  @param slideDurMs    duration of the slide in ms.
 *  @param hopMs         frame hop. */
std::vector<PitchFrame> makeSlideFrames (double slideStartMs,
                                            double slideDurMs,
                                            double bufferDurMs,
                                            int    hopMs)
{
    std::vector<PitchFrame> frames;
    const double hz1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (kNote1);
    const double hz2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (kNote2);

    for (double t = 0.0; t <= bufferDurMs; t += hopMs)
    {
        PitchFrame f;
        f.timeSeconds = t / 1000.0;
        f.confidence  = 0.9f;
        if (t < slideStartMs)
            f.frequencyHz = static_cast<float> (hz1);
        else if (t >= slideStartMs + slideDurMs)
            f.frequencyHz = static_cast<float> (hz2);
        else
        {
            // Linear in cents (= log-frequency).
            const double a = (t - slideStartMs) / slideDurMs;
            const double cents = a * 200.0;   // 2 semitones = 200 cents
            f.frequencyHz = static_cast<float> (hz1 * std::pow (2.0, cents / 1200.0));
        }
        frames.push_back (f);
    }
    return frames;
}

juce::AudioBuffer<float> makeSilentBuffer (int totalSamples)
{
    juce::AudioBuffer<float> buf (1, totalSamples);
    buf.clear();
    return buf;
}

/** Synthesize a harmonic-rich legato crossfade between @p note1 and @p note2.
 *  Note 1 plays from 0 to fadeEndMs (ramping down linearly over [fadeStartMs, fadeEndMs]);
 *  Note 2 fades in linearly over [fadeStartMs, fadeEndMs] and sustains to bufferDurMs. */
juce::AudioBuffer<float> makeHarmonicCrossfadeBuffer (int    note1,
                                                      int    note2,
                                                      double fadeStartMs,
                                                      double fadeEndMs,
                                                      double bufferDurMs,
                                                      int    numHarmonics = 5)
{
    const int totalSamples = static_cast<int> (std::round (bufferDurMs * kSampleRate / 1000.0));
    juce::AudioBuffer<float> buf (1, totalSamples);
    auto* dst = buf.getWritePointer (0);

    const double f1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (note1);
    const double f2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (note2);
    const double twoPi = juce::MathConstants<double>::twoPi;

    for (int i = 0; i < totalSamples; ++i)
    {
        const double tSec = static_cast<double> (i) / static_cast<double> (kSampleRate);
        const double tMs  = tSec * 1000.0;

        double g1 = 1.0;
        double g2 = 0.0;
        if (tMs >= fadeEndMs)
        {
            g1 = 0.0;
            g2 = 1.0;
        }
        else if (tMs > fadeStartMs && fadeEndMs > fadeStartMs)
        {
            const double alpha = (tMs - fadeStartMs) / (fadeEndMs - fadeStartMs);
            g1 = 1.0 - alpha;
            g2 = alpha;
        }

        double s1 = 0.0;
        double s2 = 0.0;
        for (int h = 1; h <= numHarmonics; ++h)
        {
            const double amp = 0.3 / static_cast<double> (h);
            s1 += amp * std::sin (twoPi * f1 * static_cast<double> (h) * tSec);
            s2 += amp * std::sin (twoPi * f2 * static_cast<double> (h) * tSec);
        }
        dst[i] = static_cast<float> (g1 * s1 + g2 * s2);
    }
    return buf;
}

std::vector<PitchFrame> makeIntervalSlideFrames (int    note1,
                                                 int    note2,
                                                 double slideStartMs,
                                                 double slideDurMs,
                                                 double bufferDurMs,
                                                 int    hopMs)
{
    std::vector<PitchFrame> frames;
    const double hz1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (note1);
    const double hz2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (note2);
    const double totalCents = 100.0 * static_cast<double> (note2 - note1);

    for (double t = 0.0; t <= bufferDurMs; t += static_cast<double> (hopMs))
    {
        PitchFrame f;
        f.timeSeconds = t / 1000.0;
        f.confidence  = 0.9f;
        if (t < slideStartMs)
            f.frequencyHz = static_cast<float> (hz1);
        else if (t >= slideStartMs + slideDurMs)
            f.frequencyHz = static_cast<float> (hz2);
        else
        {
            const double a = (t - slideStartMs) / slideDurMs;
            f.frequencyHz = static_cast<float> (hz1 * std::pow (2.0, (a * totalCents) / 1200.0));
        }
        frames.push_back (f);
    }
    return frames;
}

}  // namespace

// ── Linear slide ────────────────────────────────────────────────────────────

TEST (LegatoOnsetDetector, OrderingOnLinearSlide)
{
    constexpr double kSlideStartMs = 50.0;
    constexpr double kSlideDurMs   = 60.0;
    auto frames = makeSlideFrames (kSlideStartMs, kSlideDurMs, /*buffer*/ 200.0, /*hop*/ 5);
    auto buf = makeSilentBuffer (kSampleRate / 5);  // 200 ms

    LegatoOnsetDetectorConfig cfg;
    cfg.pitchConfidence       = 0.5f;
    cfg.arrivalCentsTolerance = 20.0f;
    cfg.arrivalSustainMs      = 20;
    cfg.departureCentsTolerance = 20.0f;
    cfg.slopeDtPeakFraction   = 0.3f;

    const int searchStart = (kSampleRate * 40) / 1'000;   // 40 ms

    auto run = [&] (LegatoOnsetDetectorKind k) -> std::optional<int>
    {
        return makeLegatoOnsetDetector (k, cfg)->findOnset (
            frames, buf, kNote1, kNote2, searchStart, kSampleRate);
    };

    const auto departure = run (LegatoOnsetDetectorKind::PitchDeparture);
    const auto midpoint  = run (LegatoOnsetDetectorKind::PitchMidpointCrossing);
    const auto slope     = run (LegatoOnsetDetectorKind::PitchSlopePeak);
    const auto arrival   = run (LegatoOnsetDetectorKind::PitchArrival);

    ASSERT_TRUE (departure.has_value());
    ASSERT_TRUE (midpoint .has_value());
    ASSERT_TRUE (slope    .has_value());
    ASSERT_TRUE (arrival  .has_value());

    // Departure must come before midpoint, which is before arrival.
    // Slope-peak should be near the midpoint of the slide.
    EXPECT_LE (*departure, *midpoint);
    EXPECT_LE (*midpoint,  *arrival);

    // Midpoint should land near slideStartMs + slideDurMs/2 in samples
    // (within a few hops slack — the slide is sampled at 5 ms hop).
    const int expectedMid = ((static_cast<int> (kSlideStartMs + kSlideDurMs / 2)) * kSampleRate) / 1'000;
    const int slackSamples = (10 * kSampleRate) / 1'000;
    EXPECT_NEAR (*midpoint, expectedMid, slackSamples);
}

// ── Direction: descending slide ────────────────────────────────────────────

TEST (LegatoOnsetDetector, MidpointCrossingDescending)
{
    // Slide from note2 (62) DOWN to note1 (60).  We pass note1=62 as the
    // "previous note" and note2=60 as the destination, so the geometry
    // is symmetric with the ascending case.
    constexpr int n1 = 62;   // held note (higher)
    constexpr int n2 = 60;   // destination (lower)
    constexpr double kSlideStartMs = 30.0;
    constexpr double kSlideDurMs   = 40.0;

    std::vector<PitchFrame> frames;
    const double hz1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double hz2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    for (double t = 0.0; t <= 150.0; t += 5.0)
    {
        PitchFrame f;
        f.timeSeconds = t / 1000.0;
        f.confidence  = 0.9f;
        if (t < kSlideStartMs)                 f.frequencyHz = static_cast<float> (hz1);
        else if (t >= kSlideStartMs + kSlideDurMs) f.frequencyHz = static_cast<float> (hz2);
        else
        {
            const double a = (t - kSlideStartMs) / kSlideDurMs;
            const double cents = -a * 200.0;   // descending
            f.frequencyHz = static_cast<float> (hz1 * std::pow (2.0, cents / 1200.0));
        }
        frames.push_back (f);
    }
    auto buf = makeSilentBuffer ((kSampleRate * 150) / 1'000);

    LegatoOnsetDetectorConfig cfg;
    const int searchStart = (kSampleRate * 20) / 1'000;
    const auto idx = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::PitchMidpointCrossing, cfg)
            ->findOnset (frames, buf, n1, n2, searchStart, kSampleRate);
    ASSERT_TRUE (idx.has_value());

    const int expectedMid = (static_cast<int> (kSlideStartMs + kSlideDurMs / 2) * kSampleRate) / 1'000;
    const int slackSamples = (10 * kSampleRate) / 1'000;
    EXPECT_NEAR (*idx, expectedMid, slackSamples);
}

// ── Pitch slope envelope ───────────────────────────────────────────────────

TEST (LegatoOnsetDetector, SlopeEnvelopePeaksDuringSlide)
{
    constexpr double kSlideStartMs = 40.0;
    constexpr double kSlideDurMs   = 30.0;
    auto frames = makeSlideFrames (kSlideStartMs, kSlideDurMs, /*buffer*/ 150.0, /*hop*/ 5);

    const auto slope = computePitchSlope (frames, kNote2, /*conf*/ 0.5f);
    ASSERT_EQ (slope.size(), frames.size());

    // Find the frame with peak slope, expect it inside the slide window.
    std::size_t peakIdx = 0;
    float peak = 0.0f;
    for (std::size_t i = 0; i < slope.size(); ++i)
        if (slope[i] > peak) { peak = slope[i]; peakIdx = i; }
    ASSERT_GT (peak, 0.0f);
    const double peakTimeMs = frames[peakIdx].timeSeconds * 1000.0;
    EXPECT_GE (peakTimeMs, kSlideStartMs - 1.0);
    EXPECT_LE (peakTimeMs, kSlideStartMs + kSlideDurMs + 1.0);

    // Outside the slide the slope must be near zero (constant pitch).
    EXPECT_NEAR (slope.front(), 0.0f, 1e-3f);
    EXPECT_NEAR (slope.back(),  0.0f, 1e-3f);
}

// ── Toggle round-trip ─────────────────────────────────────────────────────

TEST (LegatoOnsetDetector, SlopeBridgesLowConfidenceGap)
{
    // Simulates the real failure mode: pitch is confidently on note 1
    // until +30 ms, then YIN loses confidence during the slide (50 ms
    // long), then confidence returns at +80 ms on note 2.  The slope
    // curve must show a NON-ZERO slope across the gap so the slope-peak
    // detector can fire inside the slide.
    std::vector<PitchFrame> frames;
    const double hz1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (kNote1);
    const double hz2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (kNote2);
    for (double t = 0.0; t <= 150.0; t += 5.0)
    {
        PitchFrame f;
        f.timeSeconds = t / 1000.0;
        if (t <= 30.0)        { f.frequencyHz = static_cast<float> (hz1); f.confidence = 0.9f; }
        else if (t >= 80.0)   { f.frequencyHz = static_cast<float> (hz2); f.confidence = 0.9f; }
        else /* gap */        { f.frequencyHz = static_cast<float> (hz1
                                                                          + (hz2 - hz1) * (t - 30.0) / 50.0);
                                  f.confidence = 0.4f; }
        frames.push_back (f);
    }

    const auto slope = computePitchSlope (frames, kNote2, /*conf*/ 0.8f);
    ASSERT_EQ (slope.size(), frames.size());

    // Every frame inside the gap (30..80 ms) must have non-zero slope.
    int zeroInGap = 0, totalInGap = 0;
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        const double t = frames[i].timeSeconds * 1000.0;
        if (t > 30.0 && t < 80.0)
        {
            ++totalInGap;
            if (slope[i] <= 0.0f) ++zeroInGap;
        }
    }
    EXPECT_GT (totalInGap, 0);
    EXPECT_EQ (zeroInGap, 0);

    // The slope-peak detector should fire somewhere inside (or just
    // before) the gap, not outside it.
    auto buf = makeSilentBuffer ((kSampleRate * 150) / 1'000);
    LegatoOnsetDetectorConfig cfg;
    cfg.slopeDtPeakFraction = 0.3f;
    cfg.pitchConfidence     = 0.8f;
    const int searchStart = 0;
    const auto idx = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::PitchSlopePeak, cfg)
            ->findOnset (frames, buf, kNote1, kNote2, searchStart, kSampleRate);
    ASSERT_TRUE (idx.has_value());
    const double tMs = (*idx * 1000.0) / kSampleRate;
    EXPECT_GE (tMs, 20.0);
    EXPECT_LE (tMs, 90.0);
}

TEST (LegatoOnsetDetector, KindStringRoundTrip)
{
    for (const auto k : allLegatoOnsetDetectorKinds())
    {
        const auto str = std::string (toString (k));
        const auto k2  = legatoOnsetDetectorKindFromString (str);
        ASSERT_TRUE (k2.has_value());
        EXPECT_EQ (*k2, k);
    }
}

TEST (LegatoOnsetDetector, DescribesEveryKind)
{
    for (const auto k : allLegatoOnsetDetectorKinds())
    {
        const auto s = describeLegatoOnsetDetectorKind (k);
        EXPECT_TRUE (s.isNotEmpty());
    }
}

// ── Interval-aware octave-error filtering ───────────────────────────────────

TEST (LegatoOnsetDetector, FilterPitchOctaveErrorsPreservesLargeLeaps)
{
    constexpr int n1 = 48;  // C3 (~130.81 Hz)
    constexpr int n2 = 60;  // C4 (~261.63 Hz)
    const float f1 = static_cast<float> (vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1));
    const float f2 = static_cast<float> (vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2));

    std::vector<PitchFrame> frames {
        { 0.01, f1,         0.9f },   // valid note 1
        { 0.02, f1 * 0.5f,  0.9f },   // subharmonic glitch -> must be zeroed
        { 0.03, 22050.0f,   0.9f },   // Nyquist glitch -> must be zeroed
        { 0.04, f2,         0.2f },   // low confidence (< 0.3) -> must be zeroed
        { 0.05, f2,         0.9f },   // valid octave leap to note 2 -> must survive
        { 0.06, f2 * 2.0f,  0.9f },   // octave-above glitch -> must be zeroed
    };

    const auto cleaned = filterPitchOctaveErrors (frames, n1, n2);
    ASSERT_EQ (cleaned.size(), frames.size());
    EXPECT_GT (cleaned[0].frequencyHz, 0.0f);
    EXPECT_EQ (cleaned[1].frequencyHz, 0.0f);
    EXPECT_EQ (cleaned[2].frequencyHz, 0.0f);
    EXPECT_EQ (cleaned[3].frequencyHz, 0.0f);
    EXPECT_NEAR (cleaned[4].frequencyHz, f2, 0.1f);
    EXPECT_EQ (cleaned[5].frequencyHz, 0.0f);
}

// ── Octave legato leap (12 semitones: C3 -> C4) ─────────────────────────────

TEST (LegatoOnsetDetector, OctaveLegatoLeapDetectedByAllDetectors)
{
    constexpr int    n1 = 48;  // C3
    constexpr int    n2 = 60;  // C4 (+12 semitones)
    constexpr double kTransStartMs = 160.0;
    constexpr double kTransDurMs   = 40.0;
    constexpr double kBufferDurMs  = 400.0;
    const int        searchStart   = (kSampleRate * 120) / 1'000;  // 120 ms (leaves >100 ms pre-window)

    auto frames = makeIntervalSlideFrames (n1, n2, kTransStartMs, kTransDurMs, kBufferDurMs, /*hop*/ 5);
    // Inject a subharmonic octave-error glitch before the transition; interval-aware
    // filtering must reject it while preserving the real +12 semitone leap.
    const float f1 = static_cast<float> (vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1));
    for (auto& f : frames)
    {
        if (std::abs (f.timeSeconds * 1000.0 - 135.0) < 1.0)
            f.frequencyHz = f1 * 0.5f;
    }

    auto buf = makeHarmonicCrossfadeBuffer (
        n1, n2, kTransStartMs, kTransStartMs + kTransDurMs, kBufferDurMs);

    LegatoOnsetDetectorConfig cfg;
    cfg.pitchConfidence     = 0.5f;
    cfg.slopeDtPeakFraction = 0.3f;
    cfg.fluxDtPeakFraction  = 0.3f;
    cfg.balanceThreshold    = 0.5f;

    auto runMs = [&] (LegatoOnsetDetectorKind k) -> std::optional<double>
    {
        const auto s = makeLegatoOnsetDetector (k, cfg)->findOnset (
            frames, buf, n1, n2, searchStart, kSampleRate);
        if (! s.has_value()) return std::nullopt;
        return static_cast<double> (*s) * 1000.0 / static_cast<double> (kSampleRate);
    };

    const auto midpoint = runMs (LegatoOnsetDetectorKind::PitchMidpointCrossing);
    const auto slope    = runMs (LegatoOnsetDetectorKind::PitchSlopePeak);
    const auto flux     = runMs (LegatoOnsetDetectorKind::TargetedSpectralFlux);
    const auto balance  = runMs (LegatoOnsetDetectorKind::HarmonicEnergyBalance);

    ASSERT_TRUE (midpoint.has_value());
    ASSERT_TRUE (slope   .has_value());
    ASSERT_TRUE (flux    .has_value());
    ASSERT_TRUE (balance .has_value());

    // Midpoint of 160..200 ms is 180 ms.
    EXPECT_NEAR (*midpoint, 180.0, 10.0);
    EXPECT_GE   (*slope,    145.0);
    EXPECT_LE   (*slope,    210.0);
    EXPECT_GE   (*flux,     140.0);
    EXPECT_LE   (*flux,     215.0);
    EXPECT_GE   (*balance,  150.0);
    EXPECT_LE   (*balance,  220.0);
}

TEST (LegatoOnsetDetector, DescendingOctaveLegatoDetected)
{
    constexpr int    n1 = 60;  // C4
    constexpr int    n2 = 48;  // C3 (-12 semitones)
    constexpr double kTransStartMs = 160.0;
    constexpr double kTransDurMs   = 40.0;
    constexpr double kBufferDurMs  = 400.0;
    const int        searchStart   = (kSampleRate * 120) / 1'000;

    auto frames = makeIntervalSlideFrames (n1, n2, kTransStartMs, kTransDurMs, kBufferDurMs, /*hop*/ 5);
    auto buf = makeHarmonicCrossfadeBuffer (
        n1, n2, kTransStartMs, kTransStartMs + kTransDurMs, kBufferDurMs);

    LegatoOnsetDetectorConfig cfg;
    const auto midpoint = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::PitchMidpointCrossing, cfg)
            ->findOnset (frames, buf, n1, n2, searchStart, kSampleRate);
    const auto flux = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
            ->findOnset (frames, buf, n1, n2, searchStart, kSampleRate);
    const auto balance = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
            ->findOnset (frames, buf, n1, n2, searchStart, kSampleRate);

    ASSERT_TRUE (midpoint.has_value());
    ASSERT_TRUE (flux    .has_value());
    ASSERT_TRUE (balance .has_value());

    auto toMs = [] (int s) { return static_cast<double> (s) * 1000.0 / static_cast<double> (kSampleRate); };
    EXPECT_NEAR (toMs (*midpoint), 180.0, 10.0);
    EXPECT_GE   (toMs (*flux),     140.0);
    EXPECT_LE   (toMs (*flux),     215.0);
    EXPECT_GE   (toMs (*balance),  150.0);
    EXPECT_LE   (toMs (*balance),  220.0);
}

// ── Crossfade-based legato (no pitch slide) ─────────────────────────────────

TEST (LegatoOnsetDetector, CrossfadeLegatoWithoutPitchSlide)
{
    constexpr int    n1 = 60;  // C4
    constexpr int    n2 = 67;  // G4 (+7 semitones — shares 3rd/2nd partials!)
    constexpr double kFadeStartMs = 140.0;
    constexpr double kFadeEndMs   = 200.0;
    constexpr double kBufferDurMs = 350.0;
    const int        searchStart  = (kSampleRate * 100) / 1'000;

    // Empty pitch frames: proves spectral detectors work with zero pitch tracking.
    const std::vector<PitchFrame> noPitch;
    auto buf = makeHarmonicCrossfadeBuffer (n1, n2, kFadeStartMs, kFadeEndMs, kBufferDurMs);

    LegatoOnsetDetectorConfig cfg;
    const auto flux = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
            ->findOnset (noPitch, buf, n1, n2, searchStart, kSampleRate);
    const auto balance = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
            ->findOnset (noPitch, buf, n1, n2, searchStart, kSampleRate);

    ASSERT_TRUE (flux   .has_value());
    ASSERT_TRUE (balance.has_value());

    auto toMs = [] (int s) { return static_cast<double> (s) * 1000.0 / static_cast<double> (kSampleRate); };
    // Flux should fire near the start/middle of the fade-in (140..200 ms).
    EXPECT_GE (toMs (*flux), 125.0);
    EXPECT_LE (toMs (*flux), 205.0);
    // HarmonicEnergyBalance should cross 50 % right near the 170 ms midpoint.
    EXPECT_NEAR (toMs (*balance), 170.0, 15.0);
}
