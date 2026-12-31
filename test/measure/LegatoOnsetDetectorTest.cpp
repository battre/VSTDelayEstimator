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
#include <array>
#include <atomic>
#include <cmath>
#include <fstream>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <audio_plugin/analysis/Aggregate.h>
#include <audio_plugin/analysis/ArrivalDetector.h>
#include <audio_plugin/analysis/PitchDetector.h>
#include <audio_plugin/analysis/YinPitchDetector.h>
#include <audio_plugin/measure/Cell.h>
#include <audio_plugin/measure/Features.h>
#include <audio_plugin/measure/LegatoOnsetDetector.h>
#include <audio_plugin/measure/SampleConv.h>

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

TEST (LegatoOnsetDetector, TargetedSpectralFluxTemplateProgressGateRescuesLateSwell)
{
    // Low-register gradual crossfade (E2=40 -> A2=45) starting at searchStart + 100 ms
    // (600 ms absolute, with 500 ms pre-roll) over 80 ms, where Note 2 enters gently
    // at 0.35x amplitude and then swells sharply to 1.0x at searchStart + 420 ms
    // (920 ms absolute).  Raw harmonic flux can latch onto the much larger +420 ms
    // swell, while broadband spectral template progress sees the spectrum switch
    // from Note 1 to Note 2 around +100..+180 ms and the plausibility gate (>100 ms
    // lag) rescues the onset back to the actual transition.
    constexpr int    n1 = 40;   // E2 (~82.4 Hz)
    constexpr int    n2 = 45;   // A2 (~110.0 Hz)
    constexpr double kSearchStartMs = 500.0;
    constexpr double kTransStartMs  = 600.0;  // +100 ms
    constexpr double kTransEndMs    = 680.0;  // +180 ms
    constexpr double kSwellStartMs  = 920.0;  // +420 ms
    constexpr double kBufferDurMs   = 1800.0;
    const int totalSamples = static_cast<int> (std::round (kBufferDurMs * kSampleRate / 1000.0));
    const int searchStart  = static_cast<int> (std::round (kSearchStartMs * kSampleRate / 1000.0));

    juce::AudioBuffer<float> buf (1, totalSamples);
    auto* dst = buf.getWritePointer (0);
    const double f1    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double f2    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    const double twoPi = juce::MathConstants<double>::twoPi;
    const double dt    = 1.0 / static_cast<double> (kSampleRate);

    for (int i = 0; i < totalSamples; ++i)
    {
        const double tSec = static_cast<double> (i) * dt;
        const double tMs  = tSec * 1000.0;

        double g1 = 1.0;
        double g2 = 0.0;
        if (tMs >= kTransEndMs)
        {
            g1 = 0.0;
            g2 = 0.35;
        }
        else if (tMs > kTransStartMs)
        {
            const double alpha = (tMs - kTransStartMs) / (kTransEndMs - kTransStartMs);
            g1 = 1.0 - alpha;
            g2 = 0.35 * alpha;
        }

        if (tMs >= kSwellStartMs)
        {
            const double ramp = std::min (1.0, (tMs - kSwellStartMs) / 30.0);
            g2 = 0.35 + 0.65 * ramp;
        }

        double s1 = 0.0;
        double s2 = 0.0;
        for (int h = 1; h <= 6; ++h)
        {
            const double amp = 0.25 / static_cast<double> (h);
            s1 += amp * std::sin (twoPi * f1 * static_cast<double> (h) * tSec);
            s2 += amp * std::sin (twoPi * f2 * static_cast<double> (h) * tSec);
        }
        dst[i] = static_cast<float> (g1 * s1 + g2 * s2);
    }

    LegatoOnsetDetectorConfig cfg;
    const auto idx = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
            ->findOnset ({}, buf, n1, n2, searchStart, kSampleRate);
    ASSERT_TRUE (idx.has_value());
    const double onsetRelMs = (static_cast<double> (*idx - searchStart) * 1000.0)
                              / static_cast<double> (kSampleRate);
    EXPECT_GE (onsetRelMs, 60.0);
    EXPECT_LE (onsetRelMs, 220.0) << "Template-progress gate should prevent jumping to the +420 ms swell";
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

TEST (LegatoOnsetDetector, TargetedSpectralFluxRejectsHighHarmonicSustainVibratoAndLateBowChange)
{
    // High-register violin transition (G5 -> A5, MIDI 79 -> 81; harmonics up to
    // 5 * 880 Hz = 4.4 kHz where ±35c vibrato swings ±7 bins!) with:
    //  - clean crossfade at 160..220 ms (relative to searchStart = 40 ms -> +120..+180 ms)
    //  - continuous ±35 cents, 5.8 Hz vibrato on Note 2 during sustain
    //  - a loud +1200 ms sustain bow-change / swell transient (2.5x amplitude jump)
    // Per-harmonic band energy + bounded peak search must keep onset locked to
    // the 160..220 ms transition and never jump to sustain vibrato or +1200 ms.
    constexpr int    n1 = 79;   // G5
    constexpr int    n2 = 81;   // A5
    constexpr double kTransStartMs = 160.0;
    constexpr double kTransEndMs   = 220.0;
    constexpr double kBowChangeMs  = 1240.0;  // +1200 ms after searchStart (40 ms)
    constexpr double kBufferDurMs  = 1800.0;
    const int totalSamples = static_cast<int> (std::round (kBufferDurMs * kSampleRate / 1000.0));
    const int searchStart  = (kSampleRate * 40) / 1'000;

    juce::AudioBuffer<float> buf (1, totalSamples);
    auto* dst = buf.getWritePointer (0);
    const double f1    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double f2    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    const double twoPi = juce::MathConstants<double>::twoPi;
    const double dt    = 1.0 / static_cast<double> (kSampleRate);

    double phase2 = 0.0;
    for (int i = 0; i < totalSamples; ++i)
    {
        const double tSec = static_cast<double> (i) * dt;
        const double tMs  = tSec * 1000.0;

        double g1 = 1.0;
        double g2 = 0.0;
        if (tMs >= kTransEndMs)
        {
            g1 = 0.0;
            g2 = 1.0;
        }
        else if (tMs > kTransStartMs)
        {
            const double alpha = (tMs - kTransStartMs) / (kTransEndMs - kTransStartMs);
            g1 = 1.0 - alpha;
            g2 = alpha;
        }

        // Loud bow-change swell at +1200 ms after searchStart.
        if (tMs >= kBowChangeMs)
        {
            const double ramp = std::min (1.0, (tMs - kBowChangeMs) / 25.0);
            g2 *= (1.0 + 1.5 * ramp);
        }

        const double vibCents = 35.0 * std::sin (twoPi * 5.8 * tSec);
        const double instF2   = f2 * std::pow (2.0, vibCents / 1200.0);
        phase2 += twoPi * instF2 * dt;

        double s1 = 0.0;
        double s2 = 0.0;
        for (int h = 1; h <= 5; ++h)
        {
            const double amp = 0.25 / static_cast<double> (h);
            s1 += amp * std::sin (twoPi * f1 * static_cast<double> (h) * tSec);
            s2 += amp * std::sin (phase2 * static_cast<double> (h));
        }
        dst[i] = static_cast<float> (g1 * s1 + g2 * s2);
    }

    LegatoOnsetDetectorConfig cfg;
    const auto flux = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
            ->findOnset ({}, buf, n1, n2, searchStart, kSampleRate);
    ASSERT_TRUE (flux.has_value());
    const double fluxMs = static_cast<double> (*flux) * 1000.0 / static_cast<double> (kSampleRate);
    EXPECT_GE (fluxMs, 140.0);
    EXPECT_LE (fluxMs, 230.0);

    // HarmonicEnergyBalance should also resist the late +1200 ms swell and cross
    // near the 190 ms midpoint.
    const auto bal = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
            ->findOnset ({}, buf, n1, n2, searchStart, kSampleRate);
    ASSERT_TRUE (bal.has_value());
    const double balMs = static_cast<double> (*bal) * 1000.0 / static_cast<double> (kSampleRate);
    EXPECT_NEAR (balMs, 190.0, 25.0);
}

TEST (LegatoOnsetDetector, PitchDepartureIgnoresSingleFrameOctaveGlitchAndOppositeVibrato)
{
    // Ascending whole-tone slur (C4=60 -> D4=62) starting at 250 ms (searchStart = 50 ms).
    // Before 250 ms, Note 1 has:
    //  - a 1-frame subharmonic octave glitch at 100 ms
    //  - a 1-frame confidence dropout at 130 ms
    //  - 40 ms of opposite-direction vibrato (-35 cents flat, exceeding ±20c tol!) at 160..200 ms
    constexpr double kSlideStartMs = 250.0;
    constexpr double kSlideDurMs   = 50.0;
    constexpr double kBufferDurMs  = 450.0;
    const int searchStart = (kSampleRate * 50) / 1'000;
    auto frames = makeSlideFrames (kSlideStartMs, kSlideDurMs, kBufferDurMs, /*hop*/ 5);
    auto buf = makeSilentBuffer (static_cast<int> (kBufferDurMs * kSampleRate / 1000.0));

    const float hz1 = static_cast<float> (vstdelayest::analysis::ArrivalDetector::midiNoteToHz (kNote1));
    const float oppVibHz = static_cast<float> (hz1 * std::pow (2.0, -35.0 / 1200.0));

    for (auto& f : frames)
    {
        const double tMs = f.timeSeconds * 1000.0;
        if (std::abs (tMs - 100.0) < 1.0)
            f.frequencyHz = hz1 * 0.5f;         // 1-frame octave glitch
        else if (std::abs (tMs - 130.0) < 1.0)
            f.confidence = 0.2f;                // 1-frame confidence dropout
        else if (tMs >= 160.0 && tMs <= 200.0)
            f.frequencyHz = oppVibHz;           // sustained opposite-direction vibrato (-35c)
    }

    LegatoOnsetDetectorConfig cfg;
    cfg.pitchConfidence         = 0.8f;
    cfg.departureCentsTolerance = 20.0f;
    const auto dep = makeLegatoOnsetDetector (
        LegatoOnsetDetectorKind::PitchDeparture, cfg)
            ->findOnset (frames, buf, kNote1, kNote2, searchStart, kSampleRate);
    ASSERT_TRUE (dep.has_value());
    const double depMs = static_cast<double> (*dep) * 1000.0 / static_cast<double> (kSampleRate);
    // Must ignore the glitches and opposite-direction vibrato, firing at the
    // actual slide departure (~255..265 ms).
    EXPECT_GE (depMs, 245.0);
    EXPECT_LE (depMs, 275.0);
}

TEST (LegatoOnsetDetector, OutOfRangeSilentNote2ReturnsNullopt)
{
    // Simulates an out-of-range Note-2 cell: Note 1 (G4 = 67) plays cleanly
    // for 1.1 s, then fades out into silence (< -70 dBFS) because Note 2
    // (A4 = 69) is unmapped.  All detectors must return std::nullopt cleanly
    // rather than firing on noise or late decay.
    constexpr int n1 = 67;
    constexpr int n2 = 69;
    constexpr double kNote2OnMs   = 1100.0;
    constexpr double kBufferDurMs = 2600.0;
    const int totalSamples = static_cast<int> (std::round (kBufferDurMs * kSampleRate / 1000.0));
    const int searchStart  = static_cast<int> (std::round (kNote2OnMs * kSampleRate / 1000.0));

    juce::AudioBuffer<float> buf (1, totalSamples);
    auto* dst = buf.getWritePointer (0);
    const double f1    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double twoPi = juce::MathConstants<double>::twoPi;

    for (int i = 0; i < totalSamples; ++i)
    {
        const double tSec = static_cast<double> (i) / static_cast<double> (kSampleRate);
        const double tMs  = tSec * 1000.0;
        double gain = 1.0;
        if (tMs > kNote2OnMs)
        {
            const double decayMs = tMs - kNote2OnMs;
            gain = (decayMs < 150.0) ? (1.0 - decayMs / 150.0) : 0.0;
        }
        double s1 = 0.0;
        for (int h = 1; h <= 4; ++h)
            s1 += (0.25 / static_cast<double> (h)) * std::sin (twoPi * f1 * static_cast<double> (h) * tSec);
        dst[i] = static_cast<float> (gain * s1);
    }

    vstdelayest::analysis::YinPitchDetector yin (2048);
    const auto frames = yin.analyse (buf, kSampleRate, (kSampleRate * 10) / 1'000);

    LegatoOnsetDetectorConfig cfg;
    for (const auto kind : allLegatoOnsetDetectorKinds())
    {
        const auto onset = makeLegatoOnsetDetector (kind, cfg)->findOnset (
            frames, buf, n1, n2, searchStart, kSampleRate);
        EXPECT_FALSE (onset.has_value()) << "Expected nullopt for silent Note 2 on " << toString (kind);
    }
}

TEST (LegatoOnsetDetector, QuietPianissimoTransitionAroundMinus60DbfsStillDetects)
{
    // Regression test for quiet pp/p libraries (e.g. Spitfire Chamber Strings
    // at CC1=40) where Note 1 sits around -58 dBFS RMS and Note 2 dips just
    // below -60 dBFS RMS (-61.5 dBFS).  isNote2Silent must NOT reject this as
    // out-of-range since Note 2 only dropped ~3.5 dB relative to Note 1.
    constexpr int n1 = 62;  // D4
    constexpr int n2 = 64;  // E4
    constexpr double kNote2OnMs      = 1100.0;
    constexpr double kTransitionMs   = 1280.0;  // +180 ms after Note 2 on
    constexpr double kCrossfadeMs    = 60.0;
    constexpr double kBufferDurMs    = 2600.0;
    const int totalSamples = static_cast<int> (std::round (kBufferDurMs * kSampleRate / 1000.0));
    const int searchStart  = static_cast<int> (std::round (kNote2OnMs * kSampleRate / 1000.0));

    juce::AudioBuffer<float> buf (1, totalSamples);
    auto* dst = buf.getWritePointer (0);
    const double f1    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double f2    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    const double twoPi = juce::MathConstants<double>::twoPi;

    // Amp 0.0018 gives ~-58 dBFS RMS; amp 0.0012 gives ~-61.5 dBFS RMS.
    constexpr double kAmp1 = 0.0018;
    constexpr double kAmp2 = 0.0012;

    for (int i = 0; i < totalSamples; ++i)
    {
        const double tSec = static_cast<double> (i) / static_cast<double> (kSampleRate);
        const double tMs  = tSec * 1000.0;
        const double blend = std::clamp ((tMs - kTransitionMs) / kCrossfadeMs, 0.0, 1.0);

        double s1 = 0.0, s2 = 0.0;
        for (int h = 1; h <= 4; ++h)
        {
            const double w = 1.0 / static_cast<double> (h);
            s1 += w * std::sin (twoPi * f1 * static_cast<double> (h) * tSec);
            s2 += w * std::sin (twoPi * f2 * static_cast<double> (h) * tSec);
        }
        dst[i] = static_cast<float> ((1.0 - blend) * kAmp1 * s1 + blend * kAmp2 * s2);
    }

    vstdelayest::analysis::YinPitchDetector yin (2048);
    const auto frames = yin.analyse (buf, kSampleRate, (kSampleRate * 10) / 1'000);

    LegatoOnsetDetectorConfig cfg;
    const auto fluxOnset = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
                               ->findOnset (frames, buf, n1, n2, searchStart, kSampleRate);
    ASSERT_TRUE (fluxOnset.has_value());
    const double fluxMs = static_cast<double> (*fluxOnset - searchStart) * 1000.0 / kSampleRate;
    EXPECT_GE (fluxMs, 140.0);
    EXPECT_LE (fluxMs, 240.0);

    const auto balOnset = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::HarmonicEnergyBalance, cfg)
                              ->findOnset (frames, buf, n1, n2, searchStart, kSampleRate);
    ASSERT_TRUE (balOnset.has_value());
}

TEST (LegatoOnsetDetector, TargetedSpectralFluxRejectsPreTransitionBreathBlip)
{
    // Synthetic slow woodwind expressive legato:
    //   Note 1 (D4 = 62) held from 0 ms; Note 2 MIDI at 1000 ms (C4 = 60).
    //   At +90 ms (1090 ms), a brief 20 ms pre-transition breath/chiff blip
    //   injects small energy at f2 (-12 dB below f1) and immediately subsides.
    //   The real smooth crossfade to C4 occurs at +210..+290 ms (1210..1290 ms).
    //   TargetedSpectralFlux must ignore the +90 ms breath blip and detect the
    //   real transition near ~210 ms.
    constexpr int    n1            = 62;
    constexpr int    n2            = 60;
    constexpr double kNote2OnMs    = 1000.0;
    constexpr double kBlipCenterMs = 1090.0;
    constexpr double kTransitionMs = 1210.0;
    constexpr double kCrossfadeMs  = 80.0;
    constexpr double kBufferDurMs  = 2200.0;

    const int totalSamples = static_cast<int> (std::round (kBufferDurMs * kSampleRate / 1000.0));
    const int searchStart  = static_cast<int> (std::round (kNote2OnMs * kSampleRate / 1000.0));

    juce::AudioBuffer<float> buf (1, totalSamples);
    auto* dst = buf.getWritePointer (0);
    const double f1    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double f2    = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    const double twoPi = juce::MathConstants<double>::twoPi;

    for (int i = 0; i < totalSamples; ++i)
    {
        const double tSec  = static_cast<double> (i) / static_cast<double> (kSampleRate);
        const double tMs   = tSec * 1000.0;
        const double blend = std::clamp ((tMs - kTransitionMs) / kCrossfadeMs, 0.0, 1.0);

        // Brief pre-transition breath blip at +90 ms (amplitude 0.18 of note1 ->
        // bal ~ 0.03, well below 0.25, but sharp enough to create an early flux lobe).
        const double dBlip = (tMs - kBlipCenterMs) / 6.0;
        const double blip  = 0.18 * std::exp (-0.5 * dBlip * dBlip);

        double s1 = 0.0, s2 = 0.0;
        for (int h = 1; h <= 4; ++h)
        {
            const double w = 1.0 / static_cast<double> (h);
            s1 += w * std::sin (twoPi * f1 * static_cast<double> (h) * tSec);
            s2 += w * std::sin (twoPi * f2 * static_cast<double> (h) * tSec);
        }
        dst[i] = static_cast<float> (0.25 * ((1.0 - blend) * s1 + (blend + blip) * s2));
    }

    LegatoOnsetDetectorConfig cfg;
    const auto fluxOnset = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg)
                               ->findOnset ({}, buf, n1, n2, searchStart, kSampleRate);
    ASSERT_TRUE (fluxOnset.has_value());
    const double fluxMs = static_cast<double> (*fluxOnset - searchStart) * 1000.0 / kSampleRate;
    // Must reject the +90 ms blip and land near the real +210 ms transition:
    EXPECT_GE (fluxMs, 170.0);
    EXPECT_LE (fluxMs, 260.0);
}

// ── Env-var-gated real-library benchmark (VSTDELAYEST_EXAMPLES_DIR) ─────────

namespace
{

std::optional<double> expectedDelayMsFor (const std::string& lib, int velocity)
{
    if (lib == "Audio_Imperia_Dolce_7_1st_Violins_Legato")         return 180.0;
    if (lib == "Audio_Imperia_Dolce_7_1st_Violins_Melodic_Legato") return 180.0;
    if (lib == "Audio_Imperia_Solo_Violin")                        return 125.0;
    if (lib == "CSB_4Horns_Legato" || lib == "CSB_4Horns_Mercato" || lib == "CSB_Solo_Trumpet")
    {
        if (velocity == 50)  return 230.0;
        if (velocity == 100) return 100.0;
    }
    if (lib == "CSS_1st_Violins_Expressive_Legato")
    {
        if (velocity == 30)  return 333.0;
        if (velocity == 70)  return 250.0;
        if (velocity == 127) return 100.0;
    }
    if (lib == "Spitfire_Chamber_Strings_Violins_1_Legato")
    {
        if (velocity == 50)  return 90.0;
    }
    return std::nullopt;
}

double computeMedian (std::vector<double> v)
{
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort (v.begin(), v.end());
    const std::size_t n = v.size();
    return (n % 2u == 1u) ? v[n / 2u] : 0.5 * (v[n / 2u - 1u] + v[n / 2u]);
}

std::optional<double> benchMedianPitchConfidence (
    const std::vector<PitchFrame>& frames, double startSec, double endSec)
{
    std::vector<double> confs;
    for (const auto& f : frames)
    {
        if (f.timeSeconds < startSec) continue;
        if (endSec > 0.0 && f.timeSeconds > endSec) continue;
        if (std::isfinite (f.confidence))
            confs.push_back (static_cast<double> (f.confidence));
    }
    if (confs.empty()) return std::nullopt;
    return computeMedian (std::move (confs));
}

struct BenchCellTask
{
    std::string libName;
    std::string cellId;
    std::filesystem::path wavPath;
    ParsedCellId parsed;
};

struct BenchCellResult
{
    std::string libName;
    std::string cellId;
    ParsedCellId parsed;
    bool valid { false };
    float peakDbfs { -200.0f };
    double durationSec { 0.0 };
    std::optional<double> postAttackPitchConf;
    std::array<std::optional<double>, 6> onsetMs;
};

}  // namespace

TEST (LegatoBenchmark, EvaluateExamplesDir)
{
    const char* envDir = std::getenv ("VSTDELAYEST_EXAMPLES_DIR");
    if (envDir == nullptr || envDir[0] == '\0')
        GTEST_SKIP() << "Set VSTDELAYEST_EXAMPLES_DIR to run the real-library legato benchmark.";

    namespace fs = std::filesystem;
    const fs::path root (envDir);
    ASSERT_TRUE (fs::is_directory (root)) << "Not a directory: " << root;

    std::vector<fs::path> libDirs;
    for (const auto& entry : fs::directory_iterator (root))
    {
        if (entry.is_directory() && fs::is_directory (entry.path() / "audio"))
            libDirs.push_back (entry.path());
    }
    std::sort (libDirs.begin(), libDirs.end());

    std::vector<BenchCellTask> tasks;
    for (const auto& libDir : libDirs)
    {
        const std::string libName = libDir.filename().string();
        std::vector<fs::path> wavs;
        for (const auto& f : fs::directory_iterator (libDir / "audio"))
        {
            if (f.is_regular_file() && f.path().extension() == ".wav")
                wavs.push_back (f.path());
        }
        std::sort (wavs.begin(), wavs.end());

        for (const auto& wav : wavs)
        {
            const std::string id = wav.stem().string();
            const auto parsed = parseCellId (id);
            if (! parsed.has_value() || parsed->warmup || ! parsed->startNote.has_value())
                continue;
            tasks.push_back ({ libName, id, wav, *parsed });
        }
    }

    std::cout << "\n[LegatoBenchmark] Found " << libDirs.size() << " libraries, "
              << tasks.size() << " non-warmup legato WAV cells.\n";

    std::vector<BenchCellResult> results (tasks.size());
    std::atomic<std::size_t> nextIdx { 0 };
    const unsigned int numThreads = std::max (1u, std::min (8u, std::thread::hardware_concurrency()));

    const auto kinds = allLegatoOnsetDetectorKinds();
    const LegatoOnsetDetectorConfig defaultCfg;

    auto worker = [&]()
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();

        std::array<std::unique_ptr<LegatoOnsetDetector>, 6> detectors;
        for (std::size_t k = 0; k < kinds.size(); ++k)
            detectors[k] = makeLegatoOnsetDetector (kinds[k], defaultCfg);

        while (true)
        {
            const std::size_t idx = nextIdx.fetch_add (1, std::memory_order_relaxed);
            if (idx >= tasks.size()) break;

            const auto& t = tasks[idx];
            BenchCellResult r;
            r.libName = t.libName;
            r.cellId  = t.cellId;
            r.parsed  = t.parsed;

            std::unique_ptr<juce::AudioFormatReader> reader (
                fm.createReaderFor (juce::File (t.wavPath.string())));
            if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
            {
                results[idx] = std::move (r);
                continue;
            }

            const int sr = static_cast<int> (std::llround (reader->sampleRate));
            const int numSamples = static_cast<int> (reader->lengthInSamples);
            const int numCh = static_cast<int> (reader->numChannels);
            juce::AudioBuffer<float> audio (numCh, numSamples);
            reader->read (&audio, 0, numSamples, 0, true, true);

            r.durationSec = static_cast<double> (numSamples) / static_cast<double> (sr);
            r.peakDbfs = features::linearToDbfs (features::peak (audio, 0, numSamples));
            if (r.peakDbfs < -60.0f)
            {
                results[idx] = std::move (r);
                continue;
            }

            r.valid = true;
            const int note1 = *t.parsed.startNote;
            const int note2 = t.parsed.note;
            const int note2OnSample = msToSamples (1'100, sr);
            const int noteOffSample = msToSamples (3'100, sr);

            juce::AudioBuffer<float> mono (1, numSamples);
            mono.clear();
            for (int ch = 0; ch < numCh; ++ch)
                mono.addFrom (0, 0, audio, ch, 0, numSamples, 1.0f / static_cast<float> (numCh));

            const int minMidi = std::min (note1, note2);
            const int yinWindow = vstdelayest::analysis::YinPitchDetector::recommendedWindowSizeForMidiNote (
                minMidi, sr);
            vstdelayest::analysis::YinPitchDetector yin (yinWindow);
            const auto frames = yin.analyse (mono, sr, msToSamples (10, sr));

            const double noteOnTimeS = static_cast<double> (note2OnSample) / static_cast<double> (sr);
            const double noteOffTimeS = static_cast<double> (noteOffSample) / static_cast<double> (sr);
            r.postAttackPitchConf = benchMedianPitchConfidence (frames, noteOnTimeS + 0.150, noteOffTimeS);

            for (std::size_t k = 0; k < kinds.size(); ++k)
            {
                if (const auto sampleIdx = detectors[k]->findOnset (
                        frames, audio, note1, note2, note2OnSample, sr);
                    sampleIdx.has_value())
                {
                    r.onsetMs[k] = (static_cast<double> (*sampleIdx - note2OnSample) * 1'000.0)
                                   / static_cast<double> (sr);
                }
            }

            results[idx] = std::move (r);
        }
    };

    std::vector<std::thread> threads;
    threads.reserve (numThreads);
    for (unsigned int i = 0; i < numThreads; ++i)
        threads.emplace_back (worker);
    for (auto& th : threads)
        th.join();

    // Check WAV durations
    double minDur = 1e9, maxDur = 0.0;
    int validTotal = 0, silentTotal = 0;
    for (const auto& r : results)
    {
        if (r.durationSec > 0.0)
        {
            minDur = std::min (minDur, r.durationSec);
            maxDur = std::max (maxDur, r.durationSec);
        }
        if (r.valid) ++validTotal; else ++silentTotal;
    }
    std::cout << "[LegatoBenchmark] Valid cells: " << validTotal
              << ", Silent/skipped: " << silentTotal
              << ", WAV duration range: [" << std::fixed << std::setprecision (3)
              << minDur << "s, " << maxDur << "s]\n";

    // Group by (libName, velocity)
    struct BucketKey
    {
        std::string lib;
        int velocity { 0 };
        bool operator< (const BucketKey& o) const
        {
            return (lib != o.lib) ? (lib < o.lib) : (velocity < o.velocity);
        }
    };
    std::map<BucketKey, std::vector<const BenchCellResult*>> buckets;
    for (const auto& r : results)
        if (r.valid)
            buckets[{ r.libName, r.parsed.velocity }].push_back (&r);

    const std::array<const char*, 6> shortNames {
        "PitchArr", "PitchDep", "PitchMid", "PitchSlp", "SpecFlux", "HarmBal"
    };

    std::cout << "\n================ SUMMARY BY (LIBRARY, VELOCITY) ================\n";
    for (const auto& [key, cells] : buckets)
    {
        int nUp = 0, nDown = 0;
        std::vector<double> confs;
        for (const auto* c : cells)
        {
            const bool isUp = c->parsed.note > *c->parsed.startNote;
            if (isUp) ++nUp; else ++nDown;
            if (c->postAttackPitchConf.has_value())
                confs.push_back (*c->postAttackPitchConf);
        }
        const double medConf = computeMedian (confs);
        const auto expected = expectedDelayMsFor (key.lib, key.velocity);

        std::cout << "\n" << key.lib << " | vel=" << key.velocity
                  << " | n=" << cells.size() << " (up=" << nUp << ", dn=" << nDown << ")"
                  << " | medConf=" << std::fixed << std::setprecision (3) << medConf
                  << " | expected=";
        if (expected.has_value())
            std::cout << std::setprecision (0) << *expected << " ms\n";
        else
            std::cout << "N/A\n";

        std::cout << std::left << std::setw (10) << "Detector"
                  << std::right << std::setw (8) << "n_det"
                  << std::setw (10) << "med(ms)"
                  << std::setw (9) << "IQR"
                  << std::setw (9) << "outl"
                  << std::setw (10) << "up_med"
                  << std::setw (10) << "dn_med"
                  << std::setw (9) << "|u-d|"
                  << std::setw (11) << "err_vs_exp"
                  << "\n";

        for (std::size_t k = 0; k < kinds.size(); ++k)
        {
            std::vector<vstdelayest::analysis::ArticulationSample> allS, upS, dnS;
            for (const auto* c : cells)
            {
                if (! c->onsetMs[k].has_value()) continue;
                vstdelayest::analysis::ArticulationSample s;
                s.velocity = c->parsed.velocity;
                s.ms = *c->onsetMs[k];
                s.midiNote = c->parsed.note;
                s.startMidiNote = *c->parsed.startNote;
                allS.push_back (s);
                if (c->parsed.note > *c->parsed.startNote) upS.push_back (s);
                else dnS.push_back (s);
            }
            const auto aggAll = vstdelayest::analysis::aggregateArticulationSamples (allS);
            const auto aggUp  = vstdelayest::analysis::aggregateArticulationSamples (upS);
            const auto aggDn  = vstdelayest::analysis::aggregateArticulationSamples (dnS);

            std::cout << std::left << std::setw (10) << shortNames[k]
                      << std::right << std::setw (8) << allS.size();
            if (allS.empty())
            {
                std::cout << "       (no detections)\n";
                continue;
            }
            const double upMed = upS.empty() ? std::numeric_limits<double>::quiet_NaN() : aggUp.overallMedianMs;
            const double dnMed = dnS.empty() ? std::numeric_limits<double>::quiet_NaN() : aggDn.overallMedianMs;
            const double asym  = (upS.empty() || dnS.empty())
                                     ? std::numeric_limits<double>::quiet_NaN()
                                     : std::abs (upMed - dnMed);

            std::cout << std::fixed << std::setprecision (1)
                      << std::setw (10) << aggAll.overallMedianMs
                      << std::setw (9) << aggAll.overallIqrMs()
                      << std::setw (9) << aggAll.overallOutlierCount
                      << std::setw (10) << upMed
                      << std::setw (10) << dnMed
                      << std::setw (9) << asym;
            if (expected.has_value())
                std::cout << std::showpos << std::setw (11) << (aggAll.overallMedianMs - *expected) << std::noshowpos;
            else
                std::cout << std::setw (11) << "N/A";
            std::cout << "\n";
        }
    }

    // Aggregate across all libraries with ground-truth expected delays
    std::cout << "\n================ OVERALL ACCURACY ACROSS GROUND-TRUTH BUCKETS ================\n";
    std::cout << std::left << std::setw (10) << "Detector"
              << std::right << std::setw (9) << "detRate%"
              << std::setw (10) << "MAE(ms)"
              << std::setw (11) << "MedBias"
              << std::setw (10) << "MedIQR"
              << std::setw (11) << "Med|u-d|"
              << std::setw (10) << "Max|err|"
              << "\n";
    for (std::size_t k = 0; k < kinds.size(); ++k)
    {
        std::vector<double> absErrs, signedErrs, iqrs, asyms;
        int totalDet = 0, totalCells = 0;
        for (const auto& [key, cells] : buckets)
        {
            const auto expected = expectedDelayMsFor (key.lib, key.velocity);
            if (! expected.has_value()) continue;
            std::vector<vstdelayest::analysis::ArticulationSample> allS, upS, dnS;
            for (const auto* c : cells)
            {
                ++totalCells;
                if (! c->onsetMs[k].has_value()) continue;
                ++totalDet;
                vstdelayest::analysis::ArticulationSample s;
                s.velocity = c->parsed.velocity;
                s.ms = *c->onsetMs[k];
                allS.push_back (s);
                if (c->parsed.note > *c->parsed.startNote) upS.push_back (s);
                else dnS.push_back (s);
            }
            if (allS.empty()) continue;
            const auto aggAll = vstdelayest::analysis::aggregateArticulationSamples (allS);
            const auto aggUp  = vstdelayest::analysis::aggregateArticulationSamples (upS);
            const auto aggDn  = vstdelayest::analysis::aggregateArticulationSamples (dnS);
            const double err = aggAll.overallMedianMs - *expected;
            signedErrs.push_back (err);
            absErrs.push_back (std::abs (err));
            iqrs.push_back (aggAll.overallIqrMs());
            if (! upS.empty() && ! dnS.empty())
                asyms.push_back (std::abs (aggUp.overallMedianMs - aggDn.overallMedianMs));
        }
        double mae = 0.0, maxAbs = 0.0;
        for (double e : absErrs) { mae += e; maxAbs = std::max (maxAbs, e); }
        if (! absErrs.empty()) mae /= static_cast<double> (absErrs.size());
        const double detRate = totalCells > 0 ? (100.0 * totalDet / totalCells) : 0.0;
        std::cout << std::left << std::setw (10) << shortNames[k]
                  << std::right << std::fixed << std::setprecision (1)
                  << std::setw (9) << detRate
                  << std::setw (10) << mae
                  << std::showpos << std::setw (11) << computeMedian (signedErrs) << std::noshowpos
                  << std::setw (10) << computeMedian (iqrs)
                  << std::setw (11) << computeMedian (asyms)
                  << std::setw (10) << maxAbs
                  << "\n";
    }

    // Interval-size error breakdown (error vs expected across all GT buckets)
    std::cout << "\n================ ERROR VS EXPECTED BY INTERVAL SIZE (SEMITONES) ================\n";
    std::map<int, std::vector<const BenchCellResult*>> byAbsInterval;
    for (const auto& r : results)
    {
        if (! r.valid) continue;
        if (! expectedDelayMsFor (r.libName, r.parsed.velocity).has_value()) continue;
        const int iv = std::abs (r.parsed.note - *r.parsed.startNote);
        byAbsInterval[iv].push_back (&r);
    }
    for (const auto& [iv, cells] : byAbsInterval)
    {
        std::cout << "\nInterval |" << iv << "| semitones (n=" << cells.size() << "):\n";
        for (std::size_t k = 0; k < kinds.size(); ++k)
        {
            std::vector<double> errs, upErrs, dnErrs;
            int negCount = 0, early50 = 0, late150 = 0;
            for (const auto* c : cells)
            {
                if (! c->onsetMs[k].has_value()) continue;
                const double expMs = *expectedDelayMsFor (c->libName, c->parsed.velocity);
                const double err = *c->onsetMs[k] - expMs;
                errs.push_back (err);
                if (c->parsed.note > *c->parsed.startNote) upErrs.push_back (err);
                else dnErrs.push_back (err);
                if (*c->onsetMs[k] < 0.0) ++negCount;
                if (*c->onsetMs[k] < 20.0) ++early50;
                if (err > 150.0) ++late150;
            }
            std::cout << "  " << std::left << std::setw (10) << shortNames[k]
                      << " n=" << std::setw (4) << errs.size()
                      << " medErr=" << std::showpos << std::setw (6) << std::fixed << std::setprecision (1) << computeMedian (errs)
                      << " upErr=" << std::setw (6) << computeMedian (upErrs)
                      << " dnErr=" << std::setw (6) << computeMedian (dnErrs) << std::noshowpos
                      << " (<0ms:" << negCount << ", <20ms:" << early50 << ", >+150ms:" << late150 << ")\n";
        }
    }

    // Print worst cells per detector (both largest error and largest UP vs DOWN asymmetry)
    std::cout << "\n================ WORST CELLS PER DETECTOR (TOP 8 BY |ERR|) ================\n";
    for (std::size_t k = 0; k < kinds.size(); ++k)
    {
        struct BadCell { double absErr; double err; double val; double exp; const BenchCellResult* c; };
        std::vector<BadCell> bad;
        for (const auto& r : results)
        {
            if (! r.valid || ! r.onsetMs[k].has_value()) continue;
            const auto exp = expectedDelayMsFor (r.libName, r.parsed.velocity);
            if (! exp.has_value()) continue;
            const double err = *r.onsetMs[k] - *exp;
            bad.push_back ({ std::abs (err), err, *r.onsetMs[k], *exp, &r });
        }
        std::sort (bad.begin(), bad.end(), [] (const auto& a, const auto& b) { return a.absErr > b.absErr; });
        std::cout << "\n[" << shortNames[k] << "] worst |err|:\n";
        for (std::size_t i = 0; i < std::min<std::size_t> (8, bad.size()); ++i)
        {
            const auto& b = bad[i];
            std::cout << "  " << b.c->libName << " / " << b.c->cellId
                      << " -> " << std::fixed << std::setprecision (1) << b.val
                      << " ms (exp " << b.exp << ", err " << std::showpos << b.err << std::noshowpos
                      << ", conf=" << std::setprecision (2) << b.c->postAttackPitchConf.value_or (-1.0) << ")\n";
        }
    }

    // Print worst UP vs DOWN matched pairs (same lib, same unordered pitch pair, same vel, cc1, rep)
    std::cout << "\n================ WORST UP vs DOWN MATCHED PAIRS ================\n";
    struct PairKey
    {
        std::string lib;
        int loNote, hiNote, vel, cc1;
        bool operator< (const PairKey& o) const
        {
            return std::tie (lib, loNote, hiNote, vel, cc1) < std::tie (o.lib, o.loNote, o.hiNote, o.vel, o.cc1);
        }
    };
    struct PairVals
    {
        std::array<std::vector<double>, 6> up, dn;
    };
    std::map<PairKey, PairVals> pairs;
    for (const auto& r : results)
    {
        if (! r.valid) continue;
        const int n1 = *r.parsed.startNote;
        const int n2 = r.parsed.note;
        PairKey pk { r.libName, std::min (n1, n2), std::max (n1, n2),
                     r.parsed.velocity, r.parsed.cc1.value_or (-1) };
        for (std::size_t k = 0; k < kinds.size(); ++k)
        {
            if (! r.onsetMs[k].has_value()) continue;
            if (n2 > n1) pairs[pk].up[k].push_back (*r.onsetMs[k]);
            else         pairs[pk].dn[k].push_back (*r.onsetMs[k]);
        }
    }
    for (std::size_t k = 0; k < kinds.size(); ++k)
    {
        struct BadPair { double diff; double upM; double dnM; PairKey pk; };
        std::vector<BadPair> bp;
        for (const auto& [pk, pv] : pairs)
        {
            if (pv.up[k].empty() || pv.dn[k].empty()) continue;
            const double u = computeMedian (pv.up[k]);
            const double d = computeMedian (pv.dn[k]);
            bp.push_back ({ std::abs (u - d), u, d, pk });
        }
        std::sort (bp.begin(), bp.end(), [] (const auto& a, const auto& b) { return a.diff > b.diff; });
        std::cout << "\n[" << shortNames[k] << "] worst |UP - DOWN|:\n";
        for (std::size_t i = 0; i < std::min<std::size_t> (6, bp.size()); ++i)
        {
            const auto& x = bp[i];
            std::cout << "  " << x.pk.lib << " n" << x.pk.loNote << "<->n" << x.pk.hiNote
                      << " (iv=" << (x.pk.hiNote - x.pk.loNote) << ") v=" << x.pk.vel
                      << " cc1=" << x.pk.cc1 << " -> UP=" << std::fixed << std::setprecision (1)
                      << x.upM << " ms, DN=" << x.dnM << " ms (diff=" << x.diff << " ms)\n";
        }
    }
}

TEST (LegatoOnsetDetector, TargetedSpectralFluxDecouplesLobeSelectionFromAnchorFraction)
{
    // Regression test: raising fluxDtPeakFraction to 1.0 (lobe peak) must NOT
    // raise the lobe-acceptance threshold and skip a genuine balance-confirmed
    // transition lobe in favour of a louder late sustain swell.
    constexpr int sr = 48'000;
    constexpr int n1 = 69;  // A4 (440 Hz)
    constexpr int n2 = 74;  // D5 (587.33 Hz)
    const double f1  = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double f2  = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);

    const int searchStart = sr;                       // 1.0 s
    const int transStart  = searchStart + sr / 5;     // +200 ms
    const int transLen    = sr / 10;                  // 100 ms crossfade
    const int swellStart  = searchStart + (sr * 6) / 10;  // +600 ms
    const int swellLen    = sr / 20;                  // 50 ms rapid swell (bigger flux peak!)
    const int total       = searchStart + sr * 2;

    juce::AudioBuffer<float> buf (1, total);
    auto* x = buf.getWritePointer (0);
    double ph1 = 0.0, ph2 = 0.0;
    const double dph1 = 2.0 * juce::MathConstants<double>::pi * f1 / sr;
    const double dph2 = 2.0 * juce::MathConstants<double>::pi * f2 / sr;

    for (int i = 0; i < total; ++i)
    {
        float e1 = 0.0f, e2 = 0.0f;
        if (i < transStart)
        {
            e1 = 0.35f;
        }
        else if (i < transStart + transLen)
        {
            const float u = static_cast<float> (i - transStart) / static_cast<float> (transLen);
            e1 = 0.35f * (1.0f - u);
            e2 = 0.35f * u;
        }
        else if (i < swellStart)
        {
            e2 = 0.35f;
        }
        else if (i < swellStart + swellLen)
        {
            const float u = static_cast<float> (i - swellStart) / static_cast<float> (swellLen);
            e2 = 0.35f + 0.55f * u;
        }
        else
        {
            e2 = 0.90f;
        }
        x[i] = e1 * std::sin (static_cast<float> (ph1))
             + e2 * std::sin (static_cast<float> (ph2));
        ph1 += dph1;
        ph2 += dph2;
    }

    LegatoOnsetDetectorConfig cfg;
    cfg.fluxDtPeakFraction = 1.0f;
    auto det = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg);
    const std::vector<vstdelayest::analysis::PitchFrame> emptyPitch;
    const auto onset = det->findOnset (emptyPitch, buf, n1, n2, searchStart, sr);
    ASSERT_TRUE (onset.has_value());

    const double onsetMs = static_cast<double> (*onset - searchStart) * 1000.0 / sr;
    // Must land inside the +200..+300 ms transition lobe (around its peak), NOT
    // jump to the +600 ms sustain swell.
    EXPECT_GT (onsetMs, 180.0);
    EXPECT_LT (onsetMs, 330.0);
}

TEST (LegatoOnsetDetector, TargetedSpectralFluxLobePeakAlignsLowAndHighRegisters)
{
    // Regression test: anchoring at the flux lobe peak (default 1.0) stays
    // symmetric under adaptive FFT window widening (8192 on low 2-semi vs 2048
    // on high 2-semi), keeping low- and high-register onset times aligned.
    constexpr int sr = 48'000;
    const int searchStart = sr;
    const int transStart  = searchStart + sr / 5;   // +200 ms
    const int transLen    = sr / 10;                // 100 ms crossfade
    const int total       = searchStart + sr * 2;

    auto makeCrossfade = [&] (int n1, int n2)
    {
        const double f1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
        const double f2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
        juce::AudioBuffer<float> buf (1, total);
        auto* x = buf.getWritePointer (0);
        double ph1 = 0.0, ph2 = 0.0;
        const double dph1 = 2.0 * juce::MathConstants<double>::pi * f1 / sr;
        const double dph2 = 2.0 * juce::MathConstants<double>::pi * f2 / sr;
        for (int i = 0; i < total; ++i)
        {
            float e1 = 0.0f, e2 = 0.0f;
            if (i < transStart)
                e1 = 0.5f;
            else if (i < transStart + transLen)
            {
                const float u = static_cast<float> (i - transStart) / static_cast<float> (transLen);
                e1 = 0.5f * (1.0f - u);
                e2 = 0.5f * u;
            }
            else
                e2 = 0.5f;
            x[i] = e1 * (std::sin (static_cast<float> (ph1)) + 0.5f * std::sin (static_cast<float> (2.0 * ph1)))
                 + e2 * (std::sin (static_cast<float> (ph2)) + 0.5f * std::sin (static_cast<float> (2.0 * ph2)));
            ph1 += dph1;
            ph2 += dph2;
        }
        return buf;
    };

    const auto lowBuf  = makeCrossfade (40, 42);  // E2 -> F#2 (triggers 8192 FFT)
    const auto highBuf = makeCrossfade (76, 78);  // E5 -> F#5 (uses 2048 FFT)

    LegatoOnsetDetectorConfig cfg;  // default fluxDtPeakFraction = 1.0f
    auto det = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg);
    const std::vector<vstdelayest::analysis::PitchFrame> emptyPitch;

    const auto lowOnset  = det->findOnset (emptyPitch, lowBuf,  40, 42, searchStart, sr);
    const auto highOnset = det->findOnset (emptyPitch, highBuf, 76, 78, searchStart, sr);
    ASSERT_TRUE (lowOnset.has_value());
    ASSERT_TRUE (highOnset.has_value());

    const double lowMs  = static_cast<double> (*lowOnset  - searchStart) * 1000.0 / sr;
    const double highMs = static_cast<double> (*highOnset - searchStart) * 1000.0 / sr;
    EXPECT_LT (std::abs (lowMs - highMs), 15.0)
        << "lowMs=" << lowMs << ", highMs=" << highMs;
}

TEST (LegatoOnsetDetector, DetectSoundingOctaveOffsetSemitonesHandlesConcertDownAndUp)
{
    constexpr int sr = 48'000;
    constexpr int n  = 16'384;
    auto makeTone = [&] (int soundingMidi)
    {
        const double f = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (soundingMidi);
        juce::AudioBuffer<float> buf (1, n);
        auto* x = buf.getWritePointer (0);
        const double w = 2.0 * juce::MathConstants<double>::pi * f / sr;
        for (int i = 0; i < n; ++i)
        {
            x[i] = 0.50f * std::sin (static_cast<float> (w * i))
                 + 0.30f * std::sin (static_cast<float> (2.0 * w * i))
                 + 0.20f * std::sin (static_cast<float> (3.0 * w * i))
                 + 0.10f * std::sin (static_cast<float> (4.0 * w * i));
        }
        return buf;
    };

    // Concert pitch: written 60, sounding 60
    EXPECT_EQ (detectSoundingOctaveOffsetSemitones (makeTone (60), 60, 0, n, sr), 0);
    // Double bass / contrabassoon: written 48, sounding 36 (-12 st)
    EXPECT_EQ (detectSoundingOctaveOffsetSemitones (makeTone (36), 48, 0, n, sr), -12);
    // Piccolo / celesta: written 69, sounding 81 (+12 st)
    EXPECT_EQ (detectSoundingOctaveOffsetSemitones (makeTone (81), 69, 0, n, sr), 12);
    // Glockenspiel: written 64, sounding 88 (+24 st)
    EXPECT_EQ (detectSoundingOctaveOffsetSemitones (makeTone (88), 64, 0, n, sr), 24);
}

TEST (LegatoOnsetDetector, TargetedSpectralFluxDetectsPiccoloFifthAndBassTransition)
{
    constexpr int sr          = 48'000;
    const int     searchStart = sr;
    const int     transStart  = searchStart + sr / 10;  // +100 ms
    const int     transLen    = sr / 20;                // 50 ms crossfade
    const int     total       = searchStart + sr * 2;

    auto makeTransposedLegato = [&] (int soundN1, int soundN2)
    {
        const double f1 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (soundN1);
        const double f2 = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (soundN2);
        juce::AudioBuffer<float> buf (1, total);
        auto* x = buf.getWritePointer (0);
        double ph1 = 0.0, ph2 = 0.0;
        const double d1 = 2.0 * juce::MathConstants<double>::pi * f1 / sr;
        const double d2 = 2.0 * juce::MathConstants<double>::pi * f2 / sr;
        for (int i = 0; i < total; ++i)
        {
            float e1 = 0.0f, e2 = 0.0f;
            if (i < transStart) e1 = 0.5f;
            else if (i < transStart + transLen)
            {
                const float u = static_cast<float> (i - transStart) / static_cast<float> (transLen);
                e1 = 0.5f * (1.0f - u);
                e2 = 0.5f * u;
            }
            else e2 = 0.5f;
            x[i] = e1 * (std::sin (static_cast<float> (ph1)) + 0.4f * std::sin (static_cast<float> (2.0 * ph1))
                         + 0.2f * std::sin (static_cast<float> (3.0 * ph1)))
                 + e2 * (std::sin (static_cast<float> (ph2)) + 0.4f * std::sin (static_cast<float> (2.0 * ph2))
                         + 0.2f * std::sin (static_cast<float> (3.0 * ph2)));
            ph1 += d1;
            ph2 += d2;
        }
        return buf;
    };

    const std::vector<vstdelayest::analysis::PitchFrame> emptyPitch;
    const LegatoOnsetDetectorConfig cfg;  // soundingOffsetSemitones = 0 (auto-detect)
    auto det = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg);

    // Piccolo ascending fifth: written D4->A4 (62->69), sounding D5->A5 (74->81)
    const auto piccBuf = makeTransposedLegato (74, 81);
    const auto piccOn  = det->findOnset (emptyPitch, piccBuf, 62, 69, searchStart, sr);
    ASSERT_TRUE (piccOn.has_value());
    const double piccMs = static_cast<double> (*piccOn - searchStart) * 1000.0 / sr;
    EXPECT_GT (piccMs, 80.0);
    EXPECT_LT (piccMs, 175.0);

    // Double bass transition: written C3->D3 (48->50), sounding C2->D2 (36->38)
    const auto bassBuf = makeTransposedLegato (36, 38);
    const auto bassOn  = det->findOnset (emptyPitch, bassBuf, 48, 50, searchStart, sr);
    ASSERT_TRUE (bassOn.has_value());
    const double bassMs = static_cast<double> (*bassOn - searchStart) * 1000.0 / sr;
    EXPECT_GT (bassMs, 80.0);
    EXPECT_LT (bassMs, 175.0);
}

TEST (LegatoOnsetDetector, TargetedSpectralFluxTwoStageBalanceAcceptsSlowWetCrossfade)
{
    // Note 2 enters at +100 ms while Note 1's hall tail rings for ~250 ms, so
    // HarmonicEnergyBalance is ~0.18 at +180 ms (within 80 ms of lobe peak)
    // and crosses 0.25 around +220 ms (within 200 ms).  The detector must keep
    // the +100 ms transition lobe rather than jumping to a late swell.
    constexpr int sr          = 48'000;
    constexpr int n1          = 64;
    constexpr int n2          = 71;
    const double  f1          = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double  f2          = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    const int     searchStart = sr;
    const int     n2Start     = searchStart + sr / 10;       // +100 ms
    const int     n2Rise      = sr / 20;                     // 50 ms initial emergence
    const int     swellStart  = searchStart + (sr * 4) / 10; // +400 ms late sustain swell
    const int     total       = searchStart + sr * 2;

    juce::AudioBuffer<float> buf (1, total);
    auto* x = buf.getWritePointer (0);
    double ph1 = 0.0, ph2 = 0.0;
    const double d1 = 2.0 * juce::MathConstants<double>::pi * f1 / sr;
    const double d2 = 2.0 * juce::MathConstants<double>::pi * f2 / sr;
    for (int i = 0; i < total; ++i)
    {
        float e1 = 0.6f;
        if (i >= n2Start)
        {
            const double tSec = static_cast<double> (i - n2Start) / sr;
            e1 = 0.6f * static_cast<float> (std::exp (-tSec / 0.14));  // slow hall decay
        }
        float e2 = 0.0f;
        if (i >= n2Start && i < n2Start + n2Rise)
            e2 = 0.20f * static_cast<float> (i - n2Start) / static_cast<float> (n2Rise);
        else if (i >= n2Start + n2Rise && i < swellStart)
            e2 = 0.20f;
        else if (i >= swellStart && i < swellStart + sr / 15)
            e2 = 0.20f + 0.35f * static_cast<float> (i - swellStart) / static_cast<float> (sr / 15);
        else if (i >= swellStart + sr / 15)
            e2 = 0.55f;

        x[i] = e1 * (std::sin (static_cast<float> (ph1)) + 0.4f * std::sin (static_cast<float> (2.0 * ph1)))
             + e2 * (std::sin (static_cast<float> (ph2)) + 0.4f * std::sin (static_cast<float> (2.0 * ph2)));
        ph1 += d1;
        ph2 += d2;
    }

    const std::vector<vstdelayest::analysis::PitchFrame> emptyPitch;
    const LegatoOnsetDetectorConfig cfg;
    auto det = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg);
    const auto onset = det->findOnset (emptyPitch, buf, n1, n2, searchStart, sr);
    ASSERT_TRUE (onset.has_value());
    const double ms = static_cast<double> (*onset - searchStart) * 1000.0 / sr;
    EXPECT_GT (ms, 80.0);
    EXPECT_LT (ms, 200.0);
}

TEST (LegatoOnsetDetector, TemplatePlausibilityGateRejectsPreTransitionNote1Swell)
{
    // Models CSS Violas / Basses & Spitfire Basses: Note 1 undergoes a
    // pre-transition dynamic/timbral drop starting at +15 ms (moving broadband
    // spectral distance away from T1 and tripping template progress q >= 0.35
    // long before Note 2 enters), while Note 2 actually enters at +260 ms.
    // Because Note 2's HarmonicEnergyBalance is still ~0 around +15..120 ms,
    // the plausibility gate must NOT override the true +260 ms TSF onset.
    constexpr int sr          = 48'000;
    constexpr int n1          = 50;  // D3
    constexpr int n2          = 55;  // G3
    const double  f1          = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double  f2          = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    const int     searchStart = sr;
    const int     swellStart  = searchStart + (sr * 15) / 1'000;   // +15 ms
    const int     n2Start     = searchStart + (sr * 260) / 1'000;  // +260 ms
    const int     n2Rise      = (sr * 60) / 1'000;
    const int     total       = searchStart + (sr * 15) / 10;

    juce::AudioBuffer<float> buf (1, total);
    auto* x = buf.getWritePointer (0);
    double ph1 = 0.0, ph2 = 0.0;
    const double d1 = 2.0 * juce::MathConstants<double>::pi * f1 / sr;
    const double d2 = 2.0 * juce::MathConstants<double>::pi * f2 / sr;
    for (int i = 0; i < total; ++i)
    {
        float e1 = 0.55f;
        float h3Mult = 0.35f;
        if (i >= swellStart && i < n2Start)
        {
            // Pre-transition bow-lift / timbral shift on Note 1 only.
            const float a = std::min (1.0f, static_cast<float> (i - swellStart) / static_cast<float> ((sr * 40) / 1'000));
            e1     = 0.55f * (1.0f - 0.55f * a);
            h3Mult = 0.35f * (1.0f - 0.90f * a);
        }
        else if (i >= n2Start)
        {
            const double tSec = static_cast<double> (i - n2Start) / sr;
            e1     = 0.25f * static_cast<float> (std::exp (-tSec / 0.06));
            h3Mult = 0.05f;
        }
        float e2 = 0.0f;
        if (i >= n2Start && i < n2Start + n2Rise)
            e2 = 0.50f * static_cast<float> (i - n2Start) / static_cast<float> (n2Rise);
        else if (i >= n2Start + n2Rise)
            e2 = 0.50f;

        x[i] = e1 * (std::sin (static_cast<float> (ph1))
                     + 0.45f * std::sin (static_cast<float> (2.0 * ph1))
                     + h3Mult * std::sin (static_cast<float> (3.0 * ph1)))
             + e2 * (std::sin (static_cast<float> (ph2))
                     + 0.40f * std::sin (static_cast<float> (2.0 * ph2))
                     + 0.20f * std::sin (static_cast<float> (3.0 * ph2)));
        ph1 += d1;
        ph2 += d2;
    }

    const std::vector<vstdelayest::analysis::PitchFrame> emptyPitch;
    const LegatoOnsetDetectorConfig cfg;
    auto det = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg);
    const auto onset = det->findOnset (emptyPitch, buf, n1, n2, searchStart, sr);
    ASSERT_TRUE (onset.has_value());
    const double ms = static_cast<double> (*onset - searchStart) * 1000.0 / sr;
    EXPECT_GE (ms, 220.0);
    EXPECT_LE (ms, 320.0);
}

TEST (LegatoOnsetDetector, WholeToneAboveG4PreservesFundamentalForPureToneFlute)
{
    // A#4 (466.16 Hz) -> C5 (523.25 Hz), pure fundamental only (flute-like).
    // At fftSize=2048 (23.44 Hz/bin), Note 1's +-50c +-1 bin exclusion spans
    // bins 18..22 and wipes out Note 2's fundamental at bin 22.  Adaptive FFT
    // must scale up to 4096 so h=1 survives and TSF detects the +120 ms transition.
    constexpr int sr          = 48'000;
    constexpr int n1          = 70;  // A#4
    constexpr int n2          = 72;  // C5 (+2 st)
    const double  f1          = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double  f2          = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    const int     searchStart = sr;
    const int     n2Start     = searchStart + (sr * 120) / 1'000;
    const int     n2Rise      = (sr * 40) / 1'000;
    const int     total       = searchStart + sr;

    juce::AudioBuffer<float> buf (1, total);
    auto* x = buf.getWritePointer (0);
    double ph1 = 0.0, ph2 = 0.0;
    const double d1 = 2.0 * juce::MathConstants<double>::pi * f1 / sr;
    const double d2 = 2.0 * juce::MathConstants<double>::pi * f2 / sr;
    for (int i = 0; i < total; ++i)
    {
        float e1 = (i < n2Start) ? 0.5f
                 : (i < n2Start + n2Rise) ? 0.5f * (1.0f - static_cast<float> (i - n2Start) / static_cast<float> (n2Rise))
                 : 0.0f;
        float e2 = (i < n2Start) ? 0.0f
                 : (i < n2Start + n2Rise) ? 0.5f * static_cast<float> (i - n2Start) / static_cast<float> (n2Rise)
                 : 0.5f;
        x[i] = e1 * std::sin (static_cast<float> (ph1))
             + e2 * std::sin (static_cast<float> (ph2));
        ph1 += d1;
        ph2 += d2;
    }

    const std::vector<vstdelayest::analysis::PitchFrame> emptyPitch;
    const LegatoOnsetDetectorConfig cfg;
    auto det = makeLegatoOnsetDetector (LegatoOnsetDetectorKind::TargetedSpectralFlux, cfg);
    const auto onset = det->findOnset (emptyPitch, buf, n1, n2, searchStart, sr);
    ASSERT_TRUE (onset.has_value());
    const double ms = static_cast<double> (*onset - searchStart) * 1000.0 / sr;
    EXPECT_GE (ms, 95.0);
    EXPECT_LE (ms, 160.0);
}

TEST (LegatoBenchmark, EvaluateManualAnnotations)
{
    const char* envRuns = std::getenv ("VSTDELAYEST_ANNOTATED_RUNS");
    if (envRuns == nullptr || envRuns[0] == '\0')
        GTEST_SKIP() << "Set VSTDELAYEST_ANNOTATED_RUNS (colon-separated run dirs) to benchmark manual annotations.";

    namespace fs = std::filesystem;
    std::vector<fs::path> runDirs;
    {
        std::stringstream ss (envRuns);
        std::string item;
        while (std::getline (ss, item, ':'))
            if (! item.empty())
                runDirs.emplace_back (item);
    }

    struct AnnotatedCell
    {
        std::string instName;
        std::string cellId;
        fs::path    wavPath;
        ParsedCellId parsed;
        double      manualMs { 0.0 };
        int         pdcSamples { 0 };
    };

    std::vector<AnnotatedCell> cells;
    for (const auto& runDir : runDirs)
    {
        const auto featDir = runDir / "features";
        const auto audDir  = runDir / "audio";
        if (! fs::is_directory (featDir) || ! fs::is_directory (audDir))
            continue;
        const std::string instName = runDir.parent_path().parent_path().filename().string();

        for (const auto& entry : fs::directory_iterator (featDir))
        {
            if (! entry.is_regular_file() || entry.path().extension() != ".yaml")
                continue;
            const std::string id = entry.path().stem().string();
            const auto parsed = parseCellId (id);
            if (! parsed.has_value() || parsed->warmup || ! parsed->startNote.has_value())
                continue;

            std::ifstream in (entry.path());
            std::string line;
            std::optional<double> manualMs;
            int pdcSamples = 0;
            bool hasLegato = false;
            while (std::getline (in, line))
            {
                if (line.rfind ("manual_anchor_ms:", 0) == 0)
                    manualMs = std::stod (line.substr (17));
                else if (line.rfind ("pdc_samples:", 0) == 0)
                    pdcSamples = std::stoi (line.substr (12));
                else if (line.find ("legato_onset_ms:") != std::string::npos)
                    hasLegato = true;
            }
            if (! manualMs.has_value() || ! hasLegato)
                continue;

            const auto wav = audDir / (id + ".wav");
            if (! fs::is_regular_file (wav))
                continue;
            cells.push_back ({ instName, id, wav, *parsed, *manualMs, pdcSamples });
        }
    }

    std::cout << "\n[ManualAnnotationBenchmark] Loaded " << cells.size()
              << " annotated legato cells from " << runDirs.size() << " run(s).\n";
    ASSERT_FALSE (cells.empty());

    struct Candidate
    {
        std::string               label;
        LegatoOnsetDetectorKind   kind;
        LegatoOnsetDetectorConfig cfg;
    };

    std::vector<Candidate> candidates;
    for (float f : { 0.30f, 0.50f, 0.65f, 0.80f, 0.90f, 1.00f })
    {
        LegatoOnsetDetectorConfig c;
        c.fluxDtPeakFraction = f;
        std::ostringstream os;
        os << "TSF(frac=" << std::fixed << std::setprecision (2) << f << ")";
        candidates.push_back ({ os.str(), LegatoOnsetDetectorKind::TargetedSpectralFlux, c });
    }
    for (float b : { 0.20f, 0.25f, 0.30f, 0.35f, 0.40f, 0.50f })
    {
        LegatoOnsetDetectorConfig c;
        c.balanceThreshold = b;
        std::ostringstream os;
        os << "HEB(thr=" << std::fixed << std::setprecision (2) << b << ")";
        candidates.push_back ({ os.str(), LegatoOnsetDetectorKind::HarmonicEnergyBalance, c });
    }

    // Also test decoupled lobe-selection (fixed 0.30/0.40*globalPeak + balance confirm)
    // with anchor picked INSIDE the selected lobe at various fractions of lobePeak
    // (0.50, 0.65, 0.75, 0.85, 1.00=lobePeak) and flux-weighted lobe centroid.
    struct LobeAnchors
    {
        std::array<std::optional<double>, 6> ms;  // 0.50, 0.65, 0.75, 0.85, 1.00 (peak), centroid
    };
    const std::array<const char*, 6> lobeLabels = {
        "Lobe(0.50*pk)", "Lobe(0.65*pk)", "Lobe(0.75*pk)",
        "Lobe(0.85*pk)", "Lobe(Peak)",    "Lobe(Centroid)"
    };
    const std::array<float, 5> lobeFracs = { 0.50f, 0.65f, 0.75f, 0.85f, 1.00f };
    std::vector<LobeAnchors> lobePreds (cells.size());

    const std::size_t nCand = candidates.size();
    std::vector<std::vector<std::optional<double>>> preds (
        cells.size(), std::vector<std::optional<double>> (nCand));

    std::atomic<std::size_t> nextIdx { 0 };
    const unsigned int numThreads = std::max (1u, std::min (8u, std::thread::hardware_concurrency()));

    auto worker = [&]()
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::vector<std::unique_ptr<LegatoOnsetDetector>> dets;
        dets.reserve (nCand);
        for (const auto& c : candidates)
            dets.push_back (makeLegatoOnsetDetector (c.kind, c.cfg));

        const LegatoOnsetDetectorConfig baseCfg;
        const std::vector<vstdelayest::analysis::PitchFrame> emptyPitch;
        while (true)
        {
            const std::size_t idx = nextIdx.fetch_add (1, std::memory_order_relaxed);
            if (idx >= cells.size()) break;
            const auto& cell = cells[idx];

            juce::File f (cell.wavPath.string());
            std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (f));
            if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
                continue;

            const int sr = static_cast<int> (std::lround (reader->sampleRate));
            juce::AudioBuffer<float> buf (static_cast<int> (reader->numChannels),
                                          static_cast<int> (reader->lengthInSamples));
            reader->read (&buf, 0, buf.getNumSamples(), 0, true, true);

            const int note2OnSample = (sr * 1100) / 1000 + cell.pdcSamples;  // 100ms pre-roll + 1000ms hold_first_ms
            const int n1 = *cell.parsed.startNote;
            const int n2 = cell.parsed.note;

            for (std::size_t k = 0; k < nCand; ++k)
            {
                const auto onset = dets[k]->findOnset (emptyPitch, buf, n1, n2, note2OnSample, sr);
                if (onset.has_value())
                    preds[idx][k] = static_cast<double> (*onset - note2OnSample) * 1000.0 / sr;
            }

            // Decoupled lobe selection + internal anchor
            const auto fluxFrames = computeTargetedSpectralFlux (buf, n1, n2, note2OnSample, sr, baseCfg);
            const auto balFrames  = computeHarmonicEnergyBalance (buf, n1, n2, note2OnSample, sr, baseCfg);
            if (fluxFrames.size() >= 2)
            {
                const int minEnd = note2OnSample + (sr * 350) / 1000;
                const int maxEnd = note2OnSample + (sr * 1000) / 1000;
                int searchEnd = maxEnd;
                std::optional<double> highStartSec;
                for (const auto& bf : balFrames)
                {
                    if (bf.sampleIndex < note2OnSample) continue;
                    if (bf.value >= 0.85f)
                    {
                        if (! highStartSec.has_value()) highStartSec = bf.timeSeconds;
                        if (bf.timeSeconds - *highStartSec >= 0.150)
                        {
                            searchEnd = std::clamp (static_cast<int> (std::lround (bf.timeSeconds * sr)), minEnd, maxEnd);
                            break;
                        }
                    }
                    else highStartSec.reset();
                }

                std::size_t firstValid = fluxFrames.size(), lastValid = 0, globalPeakIdx = 0;
                float globalPeak = 0.0f;
                for (std::size_t i = 0; i < fluxFrames.size(); ++i)
                {
                    if (fluxFrames[i].sampleIndex < note2OnSample) continue;
                    if (fluxFrames[i].sampleIndex > searchEnd) break;
                    if (firstValid == fluxFrames.size()) firstValid = i;
                    lastValid = i;
                    if (fluxFrames[i].value > globalPeak)
                    {
                        globalPeak = fluxFrames[i].value;
                        globalPeakIdx = i;
                    }
                }
                if (firstValid < fluxFrames.size() && globalPeak >= 0.015f)
                {
                    const float selThresh  = globalPeak * 0.30f;
                    const float lobeMinPk  = globalPeak * 0.40f;
                    auto confirmed = [&] (double pkSec) -> bool
                    {
                        if (balFrames.empty()) return true;
                        bool saw = false;
                        for (const auto& bf : balFrames)
                        {
                            if (bf.timeSeconds < pkSec) continue;
                            if (bf.timeSeconds > pkSec + 0.080) break;
                            saw = true;
                            if (bf.value >= 0.25f) return true;
                        }
                        return ! saw;
                    };

                    std::size_t selStart = globalPeakIdx, selEnd = globalPeakIdx, selPeakIdx = globalPeakIdx;
                    float selPeak = globalPeak;
                    bool foundLobe = false;
                    std::size_t i = firstValid;
                    while (i <= lastValid)
                    {
                        if (fluxFrames[i].value < selThresh) { ++i; continue; }
                        const std::size_t lStart = i;
                        std::size_t lPkIdx = i;
                        float lPk = fluxFrames[i].value;
                        while (i + 1 <= lastValid && fluxFrames[i + 1].value >= selThresh)
                        {
                            ++i;
                            if (fluxFrames[i].value > lPk) { lPk = fluxFrames[i].value; lPkIdx = i; }
                        }
                        if (lPk >= lobeMinPk && confirmed (fluxFrames[lPkIdx].timeSeconds))
                        {
                            selStart = lStart; selEnd = i; selPeakIdx = lPkIdx; selPeak = lPk;
                            foundLobe = true;
                            break;
                        }
                        ++i;
                    }
                    if (! foundLobe)
                    {
                        while (selStart > firstValid && fluxFrames[selStart - 1].value >= selThresh) --selStart;
                        while (selEnd + 1 <= lastValid && fluxFrames[selEnd + 1].value >= selThresh) ++selEnd;
                    }

                    // 5 rising-edge fractions of selPeak (1.00 == selPeakIdx)
                    for (std::size_t fi = 0; fi < lobeFracs.size(); ++fi)
                    {
                        const float thr = selPeak * lobeFracs[fi];
                        std::size_t idxA = selPeakIdx;
                        while (idxA > selStart && fluxFrames[idxA - 1].value >= thr)
                            --idxA;
                        lobePreds[idx].ms[fi] = static_cast<double> (fluxFrames[idxA].sampleIndex - note2OnSample) * 1000.0 / sr;
                    }
                    // Flux-weighted centroid of the lobe
                    double wSum = 0.0, tSum = 0.0;
                    for (std::size_t j = selStart; j <= selEnd; ++j)
                    {
                        const double w = static_cast<double> (fluxFrames[j].value);
                        wSum += w;
                        tSum += w * static_cast<double> (fluxFrames[j].sampleIndex);
                    }
                    if (wSum > 0.0)
                        lobePreds[idx].ms[5] = ((tSum / wSum) - note2OnSample) * 1000.0 / sr;
                }
            }
        }
    };

    std::vector<std::thread> pool;
    for (unsigned int t = 0; t < numThreads; ++t) pool.emplace_back (worker);
    for (auto& th : pool) th.join();

    auto pctile = [] (std::vector<double> v, double p) -> double
    {
        if (v.empty()) return 0.0;
        std::sort (v.begin(), v.end());
        const double pos = p * static_cast<double> (v.size() - 1);
        const auto lo = static_cast<std::size_t> (pos);
        const auto hi = std::min (v.size() - 1, lo + 1);
        const double frac = pos - static_cast<double> (lo);
        return v[lo] * (1.0 - frac) + v[hi] * frac;
    };

    std::cout << "\n=== OVERALL ACROSS ALL " << cells.size() << " CELLS (err = det - manual) ===\n";
    std::cout << std::left << std::setw (18) << "Candidate"
              << std::right << std::setw (5) << "N"
              << std::setw (9) << "MedErr"
              << std::setw (9) << "MeanErr"
              << std::setw (8) << "MAE"
              << std::setw (8) << "ErrIQR"
              << std::setw (9) << "<=15ms"
              << std::setw (9) << "<=25ms"
              << std::setw (9) << "<=40ms" << "\n";
    for (std::size_t k = 0; k < nCand; ++k)
    {
        std::vector<double> errs;
        double sumErr = 0.0, sumAbs = 0.0;
        int w15 = 0, w25 = 0, w40 = 0;
        for (std::size_t i = 0; i < cells.size(); ++i)
        {
            if (! preds[i][k].has_value()) continue;
            const double e = *preds[i][k] - cells[i].manualMs;
            errs.push_back (e);
            sumErr += e;
            sumAbs += std::abs (e);
            if (std::abs (e) <= 15.0) ++w15;
            if (std::abs (e) <= 25.0) ++w25;
            if (std::abs (e) <= 40.0) ++w40;
        }
        const double n = static_cast<double> (errs.size());
        const double med = pctile (errs, 0.5);
        const double iqr = pctile (errs, 0.75) - pctile (errs, 0.25);
        std::cout << std::left << std::setw (18) << candidates[k].label
                  << std::right << std::setw (5) << errs.size()
                  << std::fixed << std::setprecision (1)
                  << std::showpos << std::setw (9) << med
                  << std::setw (9) << (sumErr / n) << std::noshowpos
                  << std::setw (8) << (sumAbs / n)
                  << std::setw (8) << iqr
                  << std::setw (8) << (100.0 * w15 / n) << "%"
                  << std::setw (8) << (100.0 * w25 / n) << "%"
                  << std::setw (8) << (100.0 * w40 / n) << "%\n";
    }

    // Per-instrument median error for top candidates
    std::vector<std::string> insts;
    for (const auto& c : cells)
        if (std::find (insts.begin(), insts.end(), c.instName) == insts.end())
            insts.push_back (c.instName);

    std::cout << "\n=== PER-INSTRUMENT MEDIAN ERROR (ms) ===\n";
    std::cout << std::left << std::setw (22) << "Instrument" << std::right << std::setw (4) << "N";
    const std::vector<std::size_t> showCols = { 0, 1, 2, 3, 4, 5, 7, 9, 11 };
    for (std::size_t k : showCols)
        std::cout << std::setw (12) << candidates[k].label;
    std::cout << "\n";
    for (const auto& inst : insts)
    {
        int cnt = 0;
        for (const auto& c : cells) if (c.instName == inst) ++cnt;
        std::cout << std::left << std::setw (22) << inst << std::right << std::setw (4) << cnt;
        for (std::size_t k : showCols)
        {
            std::vector<double> errs;
            for (std::size_t i = 0; i < cells.size(); ++i)
                if (cells[i].instName == inst && preds[i][k].has_value())
                    errs.push_back (*preds[i][k] - cells[i].manualMs);
            if (errs.empty())
                std::cout << std::setw (12) << "n/a";
            else
                std::cout << std::fixed << std::setprecision (1) << std::showpos
                          << std::setw (12) << pctile (errs, 0.5) << std::noshowpos;
        }
        std::cout << "\n";
    }

    // Register breakdown on CSB 2 Trombones (or overall low/mid/high)
    std::cout << "\n=== BY TARGET PITCH REGISTER (ALL INSTRUMENTS) ===\n";
    struct Reg { const char* name; int lo; int hi; };
    for (const auto& rg : std::vector<Reg> { {"Low (<52)", 0, 51}, {"Mid (52-67)", 52, 67}, {"High (>=68)", 68, 127} })
    {
        int cnt = 0;
        for (const auto& c : cells) if (c.parsed.note >= rg.lo && c.parsed.note <= rg.hi) ++cnt;
        std::cout << std::left << std::setw (16) << rg.name << std::right << std::setw (4) << cnt;
        for (std::size_t k : showCols)
        {
            std::vector<double> errs;
            for (std::size_t i = 0; i < cells.size(); ++i)
                if (cells[i].parsed.note >= rg.lo && cells[i].parsed.note <= rg.hi && preds[i][k].has_value())
                    errs.push_back (*preds[i][k] - cells[i].manualMs);
            std::cout << std::fixed << std::setprecision (1) << std::showpos
                      << std::setw (12) << pctile (errs, 0.5) << std::noshowpos;
        }
        std::cout << "\n";
    }

    std::cout << "\n=== DECOUPLED LOBE ANCHORS (fixed 0.30/0.40 selection) ===\n";
    std::cout << std::left << std::setw (18) << "Candidate"
              << std::right << std::setw (5) << "N"
              << std::setw (9) << "MedErr"
              << std::setw (9) << "MeanErr"
              << std::setw (8) << "MAE"
              << std::setw (8) << "ErrIQR"
              << std::setw (9) << "<=15ms"
              << std::setw (9) << "<=25ms"
              << std::setw (9) << "<=40ms" << "\n";
    for (std::size_t k = 0; k < 6; ++k)
    {
        std::vector<double> errs;
        double sumErr = 0.0, sumAbs = 0.0;
        int w15 = 0, w25 = 0, w40 = 0;
        for (std::size_t i = 0; i < cells.size(); ++i)
        {
            if (! lobePreds[i].ms[k].has_value()) continue;
            const double e = *lobePreds[i].ms[k] - cells[i].manualMs;
            errs.push_back (e);
            sumErr += e;
            sumAbs += std::abs (e);
            if (std::abs (e) <= 15.0) ++w15;
            if (std::abs (e) <= 25.0) ++w25;
            if (std::abs (e) <= 40.0) ++w40;
        }
        const double n = static_cast<double> (errs.size());
        const double med = pctile (errs, 0.5);
        const double iqr = pctile (errs, 0.75) - pctile (errs, 0.25);
        std::cout << std::left << std::setw (18) << lobeLabels[k]
                  << std::right << std::setw (5) << errs.size()
                  << std::fixed << std::setprecision (1)
                  << std::showpos << std::setw (9) << med
                  << std::setw (9) << (sumErr / n) << std::noshowpos
                  << std::setw (8) << (sumAbs / n)
                  << std::setw (8) << iqr
                  << std::setw (8) << (100.0 * w15 / n) << "%"
                  << std::setw (8) << (100.0 * w25 / n) << "%"
                  << std::setw (8) << (100.0 * w40 / n) << "%\n";
    }

    std::cout << "\n=== DECOUPLED LOBE PER-INSTRUMENT MEDIAN ERROR (ms) ===\n";
    std::cout << std::left << std::setw (22) << "Instrument" << std::right << std::setw (4) << "N";
    for (std::size_t k = 0; k < 6; ++k) std::cout << std::setw (15) << lobeLabels[k];
    std::cout << "\n";
    for (const auto& inst : insts)
    {
        int cnt = 0;
        for (const auto& c : cells) if (c.instName == inst) ++cnt;
        std::cout << std::left << std::setw (22) << inst << std::right << std::setw (4) << cnt;
        for (std::size_t k = 0; k < 6; ++k)
        {
            std::vector<double> errs;
            for (std::size_t i = 0; i < cells.size(); ++i)
                if (cells[i].instName == inst && lobePreds[i].ms[k].has_value())
                    errs.push_back (*lobePreds[i].ms[k] - cells[i].manualMs);
            std::cout << std::fixed << std::setprecision (1) << std::showpos
                      << std::setw (15) << pctile (errs, 0.5) << std::noshowpos;
        }
        std::cout << "\n";
    }

    std::cout << "\n=== DECOUPLED LOBE BY REGISTER ===\n";
    for (const auto& rg : std::vector<Reg> { {"Low (<52)", 0, 51}, {"Mid (52-67)", 52, 67}, {"High (>=68)", 68, 127} })
    {
        int cnt = 0;
        for (const auto& c : cells) if (c.parsed.note >= rg.lo && c.parsed.note <= rg.hi) ++cnt;
        std::cout << std::left << std::setw (16) << rg.name << std::right << std::setw (4) << cnt;
        for (std::size_t k = 0; k < 6; ++k)
        {
            std::vector<double> errs;
            for (std::size_t i = 0; i < cells.size(); ++i)
                if (cells[i].parsed.note >= rg.lo && cells[i].parsed.note <= rg.hi && lobePreds[i].ms[k].has_value())
                    errs.push_back (*lobePreds[i].ms[k] - cells[i].manualMs);
            std::cout << std::fixed << std::setprecision (1) << std::showpos
                      << std::setw (15) << pctile (errs, 0.5) << std::noshowpos;
        }
        std::cout << "\n";
    }
}

TEST (LegatoOnsetDetector, HeldNotePolyphonyDetectsPolyphonicSustainAndRejectsMonophonicLegato)
{
    using namespace vstdelayest::measure;

    constexpr int sr        = 48'000;
    constexpr int n1        = 60;  // C4
    constexpr int n2        = 66;  // F#4 (tritone)
    const double  f1        = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n1);
    const double  f2        = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (n2);
    const int     n1On      = (sr * 100) / 1'000;
    const int     n2On      = n1On + (sr * 400) / 1'000;
    const int     total     = n1On + (sr * 1'350) / 1'000;
    const double  d1        = 2.0 * juce::MathConstants<double>::pi * f1 / sr;
    const double  d2        = 2.0 * juce::MathConstants<double>::pi * f2 / sr;

    // 1. Polyphonic sustain: Note 1 stays at full volume while Note 2 plays.
    {
        juce::AudioBuffer<float> buf (1, total);
        buf.clear();
        auto* x = buf.getWritePointer (0);
        double ph1 = 0.0, ph2 = 0.0;
        for (int i = n1On; i < total; ++i)
        {
            const float s1 = 0.4f * (std::sin (static_cast<float> (ph1)) + 0.4f * std::sin (2.0f * static_cast<float> (ph1)));
            const float s2 = (i >= n2On)
                ? 0.4f * (std::sin (static_cast<float> (ph2)) + 0.4f * std::sin (2.0f * static_cast<float> (ph2)))
                : 0.0f;
            x[i] = s1 + s2;
            ph1 += d1;
            ph2 += d2;
        }
        const auto res = analyzeHeldNotePolyphony (buf, n1, n2, n1On, n2On, sr);
        EXPECT_TRUE (res.audible);
        EXPECT_TRUE (res.isPolyphonic);
        EXPECT_GT (res.note1Retention, 0.85f);
        EXPECT_GT (res.note2Ratio, 0.70f);
    }

    // 2. Monophonic legato (with slow 300 ms crossfade / decay): Note 1 fades
    //    out after Note 2 begins, so 500–750 ms later Note 1 is gone.
    {
        juce::AudioBuffer<float> buf (1, total);
        buf.clear();
        auto* x = buf.getWritePointer (0);
        const int xfadeLen = (sr * 300) / 1'000;
        double ph1 = 0.0, ph2 = 0.0;
        for (int i = n1On; i < total; ++i)
        {
            float e1 = 0.4f;
            float e2 = 0.0f;
            if (i >= n2On)
            {
                const float u = std::min (1.0f, static_cast<float> (i - n2On) / static_cast<float> (xfadeLen));
                e1 = 0.4f * (1.0f - u);
                e2 = 0.4f * u;
            }
            x[i] = e1 * (std::sin (static_cast<float> (ph1)) + 0.4f * std::sin (2.0f * static_cast<float> (ph1)))
                 + e2 * (std::sin (static_cast<float> (ph2)) + 0.4f * std::sin (2.0f * static_cast<float> (ph2)));
            ph1 += d1;
            ph2 += d2;
        }
        const auto res = analyzeHeldNotePolyphony (buf, n1, n2, n1On, n2On, sr);
        EXPECT_TRUE (res.audible);
        EXPECT_FALSE (res.isPolyphonic);
        EXPECT_LT (res.note1Retention, 0.15f);
    }

    // 3. Slow-attack (550 ms) monophonic legato with 900 ms hold and a much
    //    louder Note 2 leaving small bleed into Note 1's bins: must NOT flag.
    {
        const int slowN2On  = n1On + (sr * 900) / 1'000;
        const int slowTotal = slowN2On + (sr * 950) / 1'000;
        const int attackLen = (sr * 550) / 1'000;
        const int xfadeLen  = (sr * 250) / 1'000;
        juce::AudioBuffer<float> buf (1, slowTotal);
        buf.clear();
        auto* x = buf.getWritePointer (0);
        double ph1 = 0.0, ph2 = 0.0;
        for (int i = n1On; i < slowTotal; ++i)
        {
            const float atk = std::min (1.0f, static_cast<float> (i - n1On) / static_cast<float> (attackLen));
            float e1 = 0.25f * atk;
            float e2 = 0.0f;
            if (i >= slowN2On)
            {
                const float u = std::min (1.0f, static_cast<float> (i - slowN2On) / static_cast<float> (xfadeLen));
                e1 = 0.25f * (1.0f - 0.85f * u);  // 15% tail/bleed left over
                e2 = 0.80f * u;                    // Note 2 much louder than Note 1
            }
            x[i] = e1 * (std::sin (static_cast<float> (ph1)) + 0.4f * std::sin (2.0f * static_cast<float> (ph1)))
                 + e2 * (std::sin (static_cast<float> (ph2)) + 0.4f * std::sin (2.0f * static_cast<float> (ph2)));
            ph1 += d1;
            ph2 += d2;
        }
        const auto res = analyzeHeldNotePolyphony (buf, n1, n2, n1On, slowN2On, sr);
        EXPECT_TRUE (res.audible);
        EXPECT_FALSE (res.isPolyphonic);
        EXPECT_LT (res.note1Retention, 0.25f);
    }

    // 4. Slow exponential release tail (monophonic legato whose Note 1 takes
    //    ~1 s to fade out in a wet hall): still ~65 % at +625 ms, but decays
    //    clearly by +1,175 ms -> must NOT flag as polyphonic.
    {
        const int slowN2On  = n1On + (sr * 900) / 1'000;
        const int slowTotal = slowN2On + (sr * 1'450) / 1'000;
        juce::AudioBuffer<float> buf (1, slowTotal);
        buf.clear();
        auto* x = buf.getWritePointer (0);
        double ph1 = 0.0, ph2 = 0.0;
        for (int i = n1On; i < slowTotal; ++i)
        {
            float e1 = 0.4f;
            float e2 = 0.0f;
            if (i >= slowN2On)
            {
                const float dtSec = static_cast<float> (i - slowN2On) / static_cast<float> (sr);
                // ~70% at 0.625 s, ~38% at 1.175 s (decaying release/reverb tail)
                e1 = 0.4f * std::exp (-dtSec / 1.1f);
                e2 = 0.4f * std::min (1.0f, dtSec / 0.15f);
            }
            x[i] = e1 * (std::sin (static_cast<float> (ph1)) + 0.4f * std::sin (2.0f * static_cast<float> (ph1)))
                 + e2 * (std::sin (static_cast<float> (ph2)) + 0.4f * std::sin (2.0f * static_cast<float> (ph2)));
            ph1 += d1;
            ph2 += d2;
        }
        const auto res = analyzeHeldNotePolyphony (buf, n1, n2, n1On, slowN2On, sr);
        EXPECT_TRUE (res.audible);
        EXPECT_FALSE (res.isPolyphonic);
    }

    // 5. Low-pitched double-bass monophonic legato (sounding Eb2=39 -> A2=45,
    //    77.8 Hz -> 110.0 Hz) with rich harmonics up to 7th partial and louder
    //    Note 2: adaptive 8192-point FFT must separate Note 1 and Note 2 cleanly
    //    without false-flagging as polyphonic.
    {
        constexpr int bassN1   = 39;  // Eb2 (77.8 Hz)
        constexpr int bassN2   = 45;  // A2  (110.0 Hz)
        const double  bf1      = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (bassN1);
        const double  bf2      = vstdelayest::analysis::ArrivalDetector::midiNoteToHz (bassN2);
        const double  bd1      = 2.0 * juce::MathConstants<double>::pi * bf1 / sr;
        const double  bd2      = 2.0 * juce::MathConstants<double>::pi * bf2 / sr;
        const int     bN2On    = n1On + (sr * 900) / 1'000;
        const int     bTotal   = bN2On + (sr * 1'450) / 1'000;
        const int     xfadeLen = (sr * 200) / 1'000;
        juce::AudioBuffer<float> buf (1, bTotal);
        buf.clear();
        auto* x = buf.getWritePointer (0);
        double ph1 = 0.0, ph2 = 0.0;
        for (int i = n1On; i < bTotal; ++i)
        {
            float e1 = 0.25f;
            float e2 = 0.0f;
            if (i >= bN2On)
            {
                const float u = std::min (1.0f, static_cast<float> (i - bN2On) / static_cast<float> (xfadeLen));
                e1 = 0.25f * (1.0f - u);
                e2 = 0.55f * u;
            }
            float s1 = 0.0f, s2 = 0.0f;
            for (int h = 1; h <= 7; ++h)
            {
                const float w = 1.0f / static_cast<float> (h);
                s1 += w * std::sin (static_cast<float> (ph1 * h));
                s2 += w * std::sin (static_cast<float> (ph2 * h));
            }
            x[i] = e1 * s1 + e2 * s2;
            ph1 += bd1;
            ph2 += bd2;
        }
        const auto res = analyzeHeldNotePolyphony (buf, bassN1, bassN2, n1On, bN2On, sr);
        EXPECT_TRUE (res.audible);
        EXPECT_FALSE (res.isPolyphonic);
        EXPECT_LT (res.note1Retention, 0.15f);
    }
}
