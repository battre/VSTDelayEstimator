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

// ── Proposal 3.1: Vibrato rejection, bin-level exclusion, adaptive FFT,
//    octave handling & preserved time resolution ──────────────────────────────

namespace
{

/** Synthesize a harmonic crossfade where Note 1 carries sinusoidal pitch
 *  vibrato of ±@p vibratoCents at @p vibratoHz (exact phase integration). */
juce::AudioBuffer<float> makeVibratoHarmonicCrossfadeBuffer (
    int    note1,
    int    note2,
    double fadeStartMs,
    double fadeEndMs,
    double bufferDurMs,
    double vibratoCents,
    double vibratoHz,
    int    numHarmonics = 5,
    double note2Gain    = 1.0,
    double evenHarmonicBoost = 1.0)
{
    const int totalSamples = static_cast<int> (std::round (bufferDurMs * kSampleRate / 1000.0));
    juce::AudioBuffer<float> buf (1, totalSamples);
    auto* dst = buf.getWritePointer (0);

    const double f1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (note1);
    const double f2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (note2);
    const double twoPi = juce::MathConstants<double>::twoPi;
    const double dt    = 1.0 / static_cast<double> (kSampleRate);

    double phase1 = 0.0;
    for (int i = 0; i < totalSamples; ++i)
    {
        const double tSec = static_cast<double> (i) * dt;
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

        const double vibCents = vibratoCents * std::sin (twoPi * vibratoHz * tSec);
        const double instF1   = f1 * std::pow (2.0, vibCents / 1200.0);
        phase1 += twoPi * instF1 * dt;

        double s1 = 0.0;
        double s2 = 0.0;
        for (int h = 1; h <= numHarmonics; ++h)
        {
            const double amp1 = 0.3 / static_cast<double> (h);
            const double evenMult = (h % 2 == 0) ? evenHarmonicBoost : 1.0;
            const double amp2 = (0.3 * note2Gain * evenMult) / static_cast<double> (h);
            s1 += amp1 * std::sin (phase1 * static_cast<double> (h));
            s2 += amp2 * std::sin (twoPi * f2 * static_cast<double> (h) * tSec);
        }
        dst[i] = static_cast<float> (g1 * s1 + g2 * s2);
    }
    return buf;
}

/** Synthesize pitch frames with Note-1 vibrato before a linear or sigmoid slur. */
std::vector<PitchFrame> makeVibratoThenSlurFrames (int    note1,
                                                   int    note2,
                                                   double slurStartMs,
                                                   double slurDurMs,
                                                   double bufferDurMs,
                                                   double vibratoCents,
                                                   double vibratoHz,
                                                   int    hopMs,
                                                   bool   sigmoid = false)
{
    std::vector<PitchFrame> frames;
    const double hz1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (note1);
    const double totalCents = 100.0 * static_cast<double> (note2 - note1);
    const double twoPi = juce::MathConstants<double>::twoPi;

    for (double t = 0.0; t <= bufferDurMs; t += static_cast<double> (hopMs))
    {
        PitchFrame f;
        f.timeSeconds = t / 1000.0;
        f.confidence  = 0.9f;

        double centsFromN1 = 0.0;
        if (t < slurStartMs)
        {
            centsFromN1 = vibratoCents * std::sin (twoPi * vibratoHz * f.timeSeconds);
        }
        else if (t >= slurStartMs + slurDurMs)
        {
            centsFromN1 = totalCents;
        }
        else
        {
            const double a = (t - slurStartMs) / slurDurMs;
            const double u = sigmoid
                ? (0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * a))
                : a;
            // Smoothly fade vibrato out across the first half of the slur.
            const double vibFade = std::max (0.0, 1.0 - 2.0 * a);
            const double vib = vibFade * vibratoCents * std::sin (twoPi * vibratoHz * f.timeSeconds);
            centsFromN1 = vib + u * totalCents;
        }

        f.frequencyHz = static_cast<float> (hz1 * std::pow (2.0, centsFromN1 / 1200.0));
        frames.push_back (f);
    }
    return frames;
}

}  // namespace

TEST (LegatoOnsetDetector, PitchSlopePeakRejectsVibratoOnSemitoneAndWholeToneSlurs)
{
    // Strong Note-1 vibrato (±35 cents at 5.5 Hz -> peak slope ~1.21 cents/ms)
    // before 1- and 2-semitone slurs (ascending & descending), including a slow
    // 1-semitone slur (90 ms -> 1.11 cents/ms) whose slope is smaller than the
    // vibrato's instantaneous slope.
    struct Case { int n1; int n2; double durMs; int hopMs; };
    const std::vector<Case> cases {
        { 60, 61, 50.0, 5  },   // +1 semitone, 5 ms hop
        { 60, 61, 90.0, 10 },   // +1 semitone slow slur, 10 ms hop
        { 61, 60, 50.0, 5  },   // -1 semitone descending
        { 60, 62, 60.0, 10 },   // +2 semitones
        { 62, 60, 60.0, 10 },   // -2 semitones descending
    };

    constexpr double kSlurStartMs = 240.0;
    constexpr double kBufferDurMs = 450.0;
    const int searchStart = (kSampleRate * 100) / 1'000;  // 100 ms (140 ms of vibrato after searchStart)
    auto buf = makeSilentBuffer (static_cast<int> (kBufferDurMs * kSampleRate / 1000.0));

    LegatoOnsetDetectorConfig cfg;
    cfg.slopeDtPeakFraction = 0.3f;

    for (const auto& c : cases)
    {
        const auto frames = makeVibratoThenSlurFrames (
            c.n1, c.n2, kSlurStartMs, c.durMs, kBufferDurMs,
            /*vibratoCents*/ 35.0, /*vibratoHz*/ 5.5, c.hopMs, /*sigmoid*/ true);

        const auto idx = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::PitchSlopePeak, cfg)
                ->findOnset (frames, buf, c.n1, c.n2, searchStart, kSampleRate);
        ASSERT_TRUE (idx.has_value()) << "n1=" << c.n1 << " n2=" << c.n2;

        const double tMs = static_cast<double> (*idx) * 1000.0 / static_cast<double> (kSampleRate);
        // Must NOT fire early during Note-1 vibrato (100..180 ms); must land
        // near the actual slur starting at 240 ms.
        EXPECT_GE (tMs, 200.0) << "False early vibrato trigger for n1=" << c.n1 << " n2=" << c.n2;
        EXPECT_LE (tMs, kSlurStartMs + c.durMs) << "n1=" << c.n1 << " n2=" << c.n2;
    }
}

TEST (LegatoOnsetDetector, PitchSlopePeakZeroBiasAndSymmetryOnCleanTransitions)
{
    constexpr double kBufferDurMs = 400.0;
    const int searchStart = (kSampleRate * 30) / 1'000;
    auto buf = makeSilentBuffer (static_cast<int> (kBufferDurMs * kSampleRate / 1000.0));

    LegatoOnsetDetectorConfig cfg;
    cfg.slopeDtPeakFraction = 0.3f;

    auto runMs = [&] (const std::vector<PitchFrame>& f, int n1, int n2) -> double
    {
        const auto idx = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::PitchSlopePeak, cfg)
                ->findOnset (f, buf, n1, n2, searchStart, kSampleRate);
        EXPECT_TRUE (idx.has_value());
        return idx.has_value()
            ? (static_cast<double> (*idx) * 1000.0 / static_cast<double> (kSampleRate))
            : -1.0;
    };

    // Ascending vs descending sigmoid slurs must yield identical onset times
    // (zero directional bias).
    for (double startMs : { 80.0, 150.0, 250.0 })
    {
        const auto asc = makeVibratoThenSlurFrames (60, 62, startMs, 50.0, kBufferDurMs, 0.0, 0.0, 5, true);
        const auto dsc = makeVibratoThenSlurFrames (62, 60, startMs, 50.0, kBufferDurMs, 0.0, 0.0, 5, true);
        const double tAsc = runMs (asc, 60, 62);
        const double tDsc = runMs (dsc, 62, 60);
        EXPECT_NEAR (tAsc, tDsc, 0.5) << "startMs=" << startMs;
        EXPECT_GE (tAsc, startMs - 5.0);
        EXPECT_LE (tAsc, startMs + 25.0);
    }

    // Preserved time resolution: two slurs shifted by exactly 10 ms must report
    // onsets separated by 10 ms.
    const auto f150 = makeVibratoThenSlurFrames (60, 62, 150.0, 50.0, kBufferDurMs, 0.0, 0.0, 5, true);
    const auto f160 = makeVibratoThenSlurFrames (60, 62, 160.0, 50.0, kBufferDurMs, 0.0, 0.0, 5, true);
    EXPECT_NEAR (runMs (f160, 60, 62) - runMs (f150, 60, 62), 10.0, 1.0);
}

TEST (LegatoOnsetDetector, TargetedSpectralFluxRejectsVibratoOnSemitoneSlur)
{
    // Both mid-register (C4 -> C#4) and low-register (C3 -> C#3) semitones
    // with ±35 cents, 5.5 Hz vibrato on Note 1 before a crossfade at 240..280 ms.
    struct Case { int n1; int n2; };
    const std::vector<Case> cases { { 60, 61 }, { 48, 49 } };
    constexpr double kFadeStartMs = 240.0;
    constexpr double kFadeEndMs   = 280.0;
    constexpr double kBufferDurMs = 500.0;
    const int searchStart = (kSampleRate * 100) / 1'000;
    const std::vector<PitchFrame> noPitch;
    LegatoOnsetDetectorConfig cfg;

    for (const auto& c : cases)
    {
        auto buf = makeVibratoHarmonicCrossfadeBuffer (
            c.n1, c.n2, kFadeStartMs, kFadeEndMs, kBufferDurMs,
            /*vibratoCents*/ 35.0, /*vibratoHz*/ 5.5);

        const auto flux = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
                ->findOnset (noPitch, buf, c.n1, c.n2, searchStart, kSampleRate);
        const auto bal = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
                ->findOnset (noPitch, buf, c.n1, c.n2, searchStart, kSampleRate);

        ASSERT_TRUE (flux.has_value()) << "n1=" << c.n1 << " n2=" << c.n2;
        ASSERT_TRUE (bal .has_value()) << "n1=" << c.n1 << " n2=" << c.n2;

        const double fluxMs = static_cast<double> (*flux) * 1000.0 / static_cast<double> (kSampleRate);
        const double balMs  = static_cast<double> (*bal)  * 1000.0 / static_cast<double> (kSampleRate);

        // Must not fire early during Note-1 vibrato (100..185 ms).
        EXPECT_GE (fluxMs, 190.0) << "n1=" << c.n1 << " n2=" << c.n2;
        EXPECT_LE (fluxMs, 285.0) << "n1=" << c.n1 << " n2=" << c.n2;
        // HarmonicEnergyBalance must reject Note-1 vibrato and cross 50 % at
        // the transition (240..280 ms, midpoint 260 ms).  On low-register
        // semitones with ±35c vibrato and an 8192-sample window, an upward
        // vibrato swing right as the window overlaps fadeStart can shift the
        // crossing ~10-15 ms before fadeStart, still far clear of 100..200 ms.
        EXPECT_GE (balMs, 220.0) << "n1=" << c.n1 << " n2=" << c.n2;
        EXPECT_LE (balMs, 280.0) << "n1=" << c.n1 << " n2=" << c.n2;
    }
}

TEST (LegatoOnsetDetector, LowRegisterSemitoneAccuracyAndResolution)
{
    // Verify adaptive FFT size (up to 8192) on low-register semitones
    // (C2->C#2 and C3->C#3) preserves hop-size time resolution and has no
    // large systematic timing bias across multiple transition times.
    struct Case { int n1; int n2; };
    const std::vector<Case> cases { { 36, 37 }, { 48, 49 } };
    constexpr double kFadeDurMs   = 40.0;
    constexpr double kBufferDurMs = 500.0;
    const int searchStart = (kSampleRate * 40) / 1'000;
    const std::vector<PitchFrame> noPitch;
    LegatoOnsetDetectorConfig cfg;

    auto runPair = [&] (int n1, int n2, double fadeStartMs) -> std::pair<double, double>
    {
        auto buf = makeHarmonicCrossfadeBuffer (
            n1, n2, fadeStartMs, fadeStartMs + kFadeDurMs, kBufferDurMs);
        const auto flux = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
                ->findOnset (noPitch, buf, n1, n2, searchStart, kSampleRate);
        const auto bal = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
                ->findOnset (noPitch, buf, n1, n2, searchStart, kSampleRate);
        EXPECT_TRUE (flux.has_value());
        EXPECT_TRUE (bal .has_value());
        auto toMs = [] (const std::optional<int>& s)
        {
            return s.has_value() ? (static_cast<double> (*s) * 1000.0 / static_cast<double> (kSampleRate)) : -1.0;
        };
        return { toMs (flux), toMs (bal) };
    };

    for (const auto& c : cases)
    {
        const auto [f150, b150] = runPair (c.n1, c.n2, 150.0);
        const auto [f250, b250] = runPair (c.n1, c.n2, 250.0);
        const auto [f260, b260] = runPair (c.n1, c.n2, 260.0);

        // HarmonicEnergyBalance must hit the exact midpoint (fadeStart + 20 ms).
        EXPECT_NEAR (b150, 170.0, 12.0) << "n1=" << c.n1;
        EXPECT_NEAR (b250, 270.0, 12.0) << "n1=" << c.n1;
        EXPECT_NEAR (b260, 280.0, 12.0) << "n1=" << c.n1;

        // 10 ms shift resolution preserved (hopSize = 256 samples = 5.33 ms).
        EXPECT_NEAR (b260 - b250, 10.0, 6.0) << "n1=" << c.n1;
        EXPECT_NEAR (f260 - f250, 10.0, 6.0) << "n1=" << c.n1;
        EXPECT_NEAR (f250 - f150, 100.0, 8.0) << "n1=" << c.n1;
    }
}

TEST (LegatoOnsetDetector, HarmonicEnergyBalanceOctavesAndUnequalLoudness)
{
    constexpr double kFadeStartMs = 160.0;
    constexpr double kFadeEndMs   = 200.0;
    constexpr double kBufferDurMs = 400.0;
    const int searchStart = (kSampleRate * 120) / 1'000;
    const std::vector<PitchFrame> noPitch;
    LegatoOnsetDetectorConfig cfg;

    auto toMs = [] (int s) { return static_cast<double> (s) * 1000.0 / static_cast<double> (kSampleRate); };

    // 1. Descending octave (C4 -> C3) where Note 2 has strong even harmonics
    //    (3x boost) — previously E1 stayed high during Note 2 so R(t) never
    //    reached 0.5.
    {
        auto buf = makeVibratoHarmonicCrossfadeBuffer (
            60, 48, kFadeStartMs, kFadeEndMs, kBufferDurMs,
            0.0, 0.0, 5, /*note2Gain*/ 1.0, /*evenHarmonicBoost*/ 3.0);
        const auto trace = computeHarmonicEnergyBalance (buf, 60, 48, searchStart, kSampleRate, cfg);
        ASSERT_FALSE (trace.empty());
        EXPECT_GT (trace.back().value, 0.9f);

        const auto bal = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
                ->findOnset (noPitch, buf, 60, 48, searchStart, kSampleRate);
        ASSERT_TRUE (bal.has_value());
        EXPECT_NEAR (toMs (*bal), 180.0, 15.0);
    }

    // 2. Ascending octave (C3 -> C4) where Note 2 is 6 dB quieter than Note 1 —
    //    previously template subtraction could zero out Note 2 completely.
    {
        auto buf = makeVibratoHarmonicCrossfadeBuffer (
            48, 60, kFadeStartMs, kFadeEndMs, kBufferDurMs,
            0.0, 0.0, 5, /*note2Gain*/ 0.5, /*evenHarmonicBoost*/ 1.0);
        const auto trace = computeHarmonicEnergyBalance (buf, 48, 60, searchStart, kSampleRate, cfg);
        ASSERT_FALSE (trace.empty());
        EXPECT_GT (trace.back().value, 0.9f);

        const auto bal = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
                ->findOnset (noPitch, buf, 48, 60, searchStart, kSampleRate);
        ASSERT_TRUE (bal.has_value());
        EXPECT_NEAR (toMs (*bal), 180.0, 15.0);
    }

    // 3. Wide interval with unequal bin counts AND 6 dB quieter Note 2 (C3 -> G4).
    {
        auto buf = makeVibratoHarmonicCrossfadeBuffer (
            48, 67, kFadeStartMs, kFadeEndMs, kBufferDurMs,
            0.0, 0.0, 5, /*note2Gain*/ 0.5, /*evenHarmonicBoost*/ 1.0);
        const auto bal = makeLegatoOnsetDetector (
            LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
                ->findOnset (noPitch, buf, 48, 67, searchStart, kSampleRate);
        ASSERT_TRUE (bal.has_value());
        EXPECT_NEAR (toMs (*bal), 180.0, 12.0);
    }
}

TEST (LegatoOnsetDetector, DelayResolutionPreservedAcrossAllDetectors)
{
    // Clean C4 -> E4 transitions at exact ground-truth starts (50, 120, 130, 230 ms;
    // 40 ms duration) verifying accuracy and 10 ms differential resolution across
    // PitchSlopePeak, TargetedSpectralFlux, and HarmonicEnergyBalance.
    constexpr int    n1 = 60;  // C4
    constexpr int    n2 = 64;  // E4
    constexpr double kDurMs       = 40.0;
    constexpr double kBufferDurMs = 400.0;
    const int searchStart = (kSampleRate * 25) / 1'000;
    LegatoOnsetDetectorConfig cfg;

    auto measure = [&] (double startMs)
    {
        const auto frames = makeVibratoThenSlurFrames (
            n1, n2, startMs, kDurMs, kBufferDurMs, 0.0, 0.0, /*hopMs*/ 5, /*sigmoid*/ true);
        const auto buf = makeHarmonicCrossfadeBuffer (
            n1, n2, startMs, startMs + kDurMs, kBufferDurMs);

        auto runMs = [&] (LegatoOnsetDetectorKind k) -> double
        {
            const auto idx = makeLegatoOnsetDetector (k, cfg)->findOnset (
                frames, buf, n1, n2, searchStart, kSampleRate);
            EXPECT_TRUE (idx.has_value()) << "startMs=" << startMs << " det=" << toString (k);
            return idx.has_value()
                ? (static_cast<double> (*idx) * 1000.0 / static_cast<double> (kSampleRate))
                : -1.0;
        };

        return std::tuple<double, double, double> {
            runMs (LegatoOnsetDetectorKind::PitchSlopePeak),
            runMs (LegatoOnsetDetectorKind::TargetedSpectralFlux),
            runMs (LegatoOnsetDetectorKind::HarmonicEnergyBalance)
        };
    };

    const auto [s50,  f50,  b50 ] = measure (50.0);
    const auto [s120, f120, b120] = measure (120.0);
    const auto [s130, f130, b130] = measure (130.0);
    const auto [s230, f230, b230] = measure (230.0);

    // 10 ms shift (120 -> 130 ms) must be resolved within ~1 hop (~5.3 ms).
    EXPECT_NEAR (s130 - s120, 10.0, 2.0);
    EXPECT_NEAR (f130 - f120, 10.0, 6.0);
    EXPECT_NEAR (b130 - b120, 10.0, 6.0);

    // Larger shifts (50 -> 120 = 70 ms, 120 -> 230 = 110 ms) must remain unbiased.
    EXPECT_NEAR (s120 - s50,  70.0,  2.0);
    EXPECT_NEAR (f120 - f50,  70.0,  6.0);
    EXPECT_NEAR (b120 - b50,  70.0,  6.0);
    EXPECT_NEAR (s230 - s120, 110.0, 2.0);
    EXPECT_NEAR (f230 - f120, 110.0, 6.0);
    EXPECT_NEAR (b230 - b120, 110.0, 6.0);

    // HarmonicEnergyBalance must hit the exact midpoint (startMs + 20 ms).
    EXPECT_NEAR (b50,  70.0,  8.0);
    EXPECT_NEAR (b120, 140.0, 8.0);
    EXPECT_NEAR (b230, 250.0, 8.0);
}

TEST (LegatoOnsetDetector, PitchSlopePeakIgnoresEarlyVibratoCrestCrossingMidpoint)
{
    // 1-semitone ascending slur (C4 -> C#4, midpoint = -50 cents relative to
    // C#4 = +50 cents relative to C4).  Note 1 sits +15 cents sharp with ±40 c
    // vibrato so early crests briefly poke to +55 cents (past the +50 c
    // midpoint) before dropping back to Note 1's side.  The actual slur starts
    // at 250 ms; detector must anchor to the final transition, not an early
    // vibrato crest.
    constexpr double kSlurStartMs = 250.0;
    constexpr double kSlurDurMs   = 50.0;
    constexpr double kBufferDurMs = 450.0;
    const int searchStart = (kSampleRate * 80) / 1'000;
    auto buf = makeSilentBuffer (static_cast<int> (kBufferDurMs * kSampleRate / 1000.0));

    auto frames = makeVibratoThenSlurFrames (
        60, 61, kSlurStartMs, kSlurDurMs, kBufferDurMs,
        /*vibratoCents*/ 40.0, /*vibratoHz*/ 6.0, /*hopMs*/ 5, /*sigmoid*/ true);
    // Shift Note-1 pre-slur baseline +15 cents sharp so crests poke to +55 c.
    const double sharpFactor = std::pow (2.0, 15.0 / 1200.0);
    for (auto& f : frames)
    {
        if (f.timeSeconds * 1000.0 < kSlurStartMs)
            f.frequencyHz = static_cast<float> (f.frequencyHz * sharpFactor);
    }

    LegatoOnsetDetectorConfig cfg;
    cfg.slopeDtPeakFraction = 0.3f;
    const auto idx = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::PitchSlopePeak, cfg)
            ->findOnset (frames, buf, 60, 61, searchStart, kSampleRate);
    ASSERT_TRUE (idx.has_value());
    const double tMs = static_cast<double> (*idx) * 1000.0 / static_cast<double> (kSampleRate);
    EXPECT_GE (tMs, 210.0) << "Early vibrato crest hijacked midpoint crossing";
    EXPECT_LE (tMs, kSlurStartMs + kSlurDurMs);
}

TEST (LegatoOnsetDetector, TargetedSpectralFluxResistsLateNote2SwellOrTransient)
{
    // Clean C4 -> E4 legato crossfade at 120 ms, followed by a louder late
    // swell/re-bowing transient on E4 at 420 ms whose flux peak exceeds the
    // smooth legato transition by ~1.3x.  TargetedSpectralFlux must still
    // report the 120 ms transition, not jump to 420 ms.
    constexpr double kTransMs = 120.0;
    constexpr double kFadeMs  = 40.0;
    constexpr double kTotalMs = 650.0;
    const int nSamples    = static_cast<int> (kTotalMs * kSampleRate / 1000.0);
    const int searchStart = (kSampleRate * 40) / 1'000;
    auto buf = makeHarmonicCrossfadeBuffer (
        60, 64, kTransMs, kTransMs + kFadeMs, kTotalMs, 5);

    // Inject a late swell on Note 2 (E4) starting at 420 ms (+50% amplitude step).
    const double f2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (64);
    const int swellStart = (kSampleRate * 420) / 1'000;
    const int swellRamp  = (kSampleRate * 20)  / 1'000;
    float* dst = buf.getWritePointer (0);
    for (int i = swellStart; i < nSamples; ++i)
    {
        const double t = static_cast<double> (i) / kSampleRate;
        const float ramp = (i < swellStart + swellRamp)
            ? static_cast<float> (i - swellStart) / static_cast<float> (swellRamp)
            : 1.0f;
        double add = 0.0;
        for (int h = 1; h <= 4; ++h)
            add += (0.20 / static_cast<double> (h))
                   * std::sin (2.0 * juce::MathConstants<double>::pi * f2 * h * t);
        dst[i] += ramp * static_cast<float> (add);
    }

    LegatoOnsetDetectorConfig cfg;
    cfg.fluxDtPeakFraction = 0.3f;
    const auto idx = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
            ->findOnset ({}, buf, 60, 64, searchStart, kSampleRate);
    ASSERT_TRUE (idx.has_value());
    const double tMs = static_cast<double> (*idx) * 1000.0 / static_cast<double> (kSampleRate);
    EXPECT_NEAR (tMs, kTransMs, 25.0) << "Late Note-2 swell hijacked legato onset";
}

TEST (LegatoOnsetDetector, TargetedSpectralFluxIsVelocityInvariantAcrossLoudAndQuietBuffers)
{
    constexpr double kTransMs = 140.0;
    constexpr double kFadeMs  = 40.0;
    constexpr double kTotalMs = 500.0;
    const int searchStart = (kSampleRate * 40) / 1'000;

    const auto loud = makeHarmonicCrossfadeBuffer (
        55, 57, kTransMs, kTransMs + kFadeMs, kTotalMs, 5);
    auto quiet = loud;
    quiet.applyGain (0.02f);  // -34 dB (similar to quiet Kontakt v30 strings)

    LegatoOnsetDetectorConfig cfg;
    cfg.fluxDtPeakFraction = 0.3f;
    const auto det = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg);

    const auto loudIdx  = det->findOnset ({}, loud,  55, 57, searchStart, kSampleRate);
    const auto quietIdx = det->findOnset ({}, quiet, 55, 57, searchStart, kSampleRate);
    ASSERT_TRUE (loudIdx.has_value());
    ASSERT_TRUE (quietIdx.has_value());
    EXPECT_EQ (*loudIdx, *quietIdx);
}
