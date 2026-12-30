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
// Coverage for the pluggable sustain onset detectors.
//
// Each test builds a synthetic mono buffer with a known sustain attack
// shape (fast ADSR, slow linear/exponential swell, low-frequency cello/bass
// sustain, vibrato swell), runs the detectors with default parameters, and
// asserts where they land.

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include <audio_plugin/measure/Features.h>
#include <audio_plugin/measure/SustainOnsetDetector.h>

namespace
{

constexpr int kSampleRate = 48'000;

int ms (int milliseconds) noexcept
{
    return (milliseconds * kSampleRate) / 1'000;
}

juce::AudioBuffer<float> makeSilentBuffer (int totalSamples)
{
    juce::AudioBuffer<float> buf (1, totalSamples);
    buf.clear();
    return buf;
}

/** Silence before @a onsetSample, linear ramp from 0 to @a sustainAmp over
 *  @a attackSamples, then steady sustain at @a sustainAmp. */
juce::AudioBuffer<float> makeLinearSustain (int totalSamples,
                                            int onsetSample,
                                            int attackSamples,
                                            float freqHz,
                                            float sustainAmp = 0.5f)
{
    auto buf = makeSilentBuffer (totalSamples);
    const double twoPiF = 2.0 * std::numbers::pi * static_cast<double> (freqHz)
                          / static_cast<double> (kSampleRate);
    for (int i = onsetSample; i < totalSamples; ++i)
    {
        const int rel = i - onsetSample;
        const float env = (attackSamples > 0 && rel < attackSamples)
                              ? (static_cast<float> (rel) / static_cast<float> (attackSamples))
                              : 1.0f;
        const float tone = static_cast<float> (std::sin (twoPiF * static_cast<double> (rel)));
        buf.setSample (0, i, sustainAmp * env * tone);
    }
    return buf;
}

/** Silence before @a onsetSample, then an exponential swell
 *  `1 - exp(-t / tauSec)` asymptotically approaching @a sustainAmp. */
juce::AudioBuffer<float> makeExponentialSwell (int totalSamples,
                                               int onsetSample,
                                               double tauSec,
                                               float freqHz,
                                               float sustainAmp = 0.5f)
{
    auto buf = makeSilentBuffer (totalSamples);
    const double twoPiF = 2.0 * std::numbers::pi * static_cast<double> (freqHz)
                          / static_cast<double> (kSampleRate);
    for (int i = onsetSample; i < totalSamples; ++i)
    {
        const int rel = i - onsetSample;
        const double tSec = static_cast<double> (rel) / static_cast<double> (kSampleRate);
        const float env = static_cast<float> (1.0 - std::exp (-tSec / tauSec));
        const float tone = static_cast<float> (std::sin (twoPiF * static_cast<double> (rel)));
        buf.setSample (0, i, sustainAmp * env * tone);
    }
    return buf;
}

/** Linear-attack sustain with continuous sinusoidal pitch vibrato across both
 *  the attack and the steady sustain plateau. */
juce::AudioBuffer<float> makeVibratoSwell (int totalSamples,
                                           int onsetSample,
                                           int attackSamples,
                                           float baseFreqHz,
                                           float vibRateHz,
                                           float vibDepthCents,
                                           float sustainAmp = 0.5f)
{
    auto buf = makeSilentBuffer (totalSamples);
    double phase = 0.0;
    for (int i = onsetSample; i < totalSamples; ++i)
    {
        const int rel = i - onsetSample;
        const double tSec = static_cast<double> (rel) / static_cast<double> (kSampleRate);
        const float env = (attackSamples > 0 && rel < attackSamples)
                              ? (static_cast<float> (rel) / static_cast<float> (attackSamples))
                              : 1.0f;
        const double cents = static_cast<double> (vibDepthCents)
                             * std::sin (2.0 * std::numbers::pi
                                         * static_cast<double> (vibRateHz) * tSec);
        const double instFreq = static_cast<double> (baseFreqHz)
                                * std::pow (2.0, cents / 1200.0);
        phase += 2.0 * std::numbers::pi * instFreq / static_cast<double> (kSampleRate);
        buf.setSample (0, i, sustainAmp * env * static_cast<float> (std::sin (phase)));
    }
    return buf;
}

/** Synthetic YIN-style pitch track: unvoiced before @a arrivalSample, then
 *  confidently locked onto @a freqHz afterwards. */
std::vector<vstdelayest::analysis::PitchFrame> makePitchFrames (int totalSamples,
                                                                int arrivalSample,
                                                                float freqHz,
                                                                int hopSamples = 256)
{
    std::vector<vstdelayest::analysis::PitchFrame> frames;
    for (int s = hopSamples / 2; s < totalSamples; s += hopSamples)
    {
        vstdelayest::analysis::PitchFrame f;
        f.timeSeconds = static_cast<double> (s) / static_cast<double> (kSampleRate);
        if (s >= arrivalSample)
        {
            f.frequencyHz = freqHz;
            f.confidence  = 0.95f;
        }
        frames.push_back (f);
    }
    return frames;
}

float measureSustainDbfs (const juce::AudioBuffer<float>& buf, int start, int len)
{
    using namespace vstdelayest::measure;
    return features::linearToDbfs (features::sustainLevel (buf, start, len));
}

}  // namespace

TEST (SustainOnsetDetector, KindStringRoundTrip)
{
    using namespace vstdelayest::measure;
    const auto kinds = allSustainOnsetDetectorKinds();
    EXPECT_EQ (kinds.size(), 6u);
    for (auto k : kinds)
    {
        const auto s = toString (k);
        const auto back = sustainOnsetDetectorKindFromString (s);
        ASSERT_TRUE (back.has_value());
        EXPECT_EQ (*back, k);
    }
    EXPECT_EQ (sustainOnsetDetectorKindFromString ("perceptual_attack_time"),
               SustainOnsetDetectorKind::PerceptualAttackTime);
    EXPECT_FALSE (sustainOnsetDetectorKindFromString ("nonexistent_detector").has_value());
}

TEST (SustainOnsetDetector, DescribesEveryKindAndMatchesName)
{
    using namespace vstdelayest::measure;
    SustainOnsetDetectorConfig cfg;
    for (auto k : allSustainOnsetDetectorKinds())
    {
        EXPECT_TRUE (describeSustainOnsetDetectorKind (k).isNotEmpty());
        auto det = makeSustainOnsetDetector (k, cfg);
        ASSERT_NE (det, nullptr);
        EXPECT_STREQ (det->name(), toString (k));
    }
}

TEST (SustainOnsetDetector, SilentBufferReturnsNullopt)
{
    using namespace vstdelayest::measure;
    const auto buf = makeSilentBuffer (kSampleRate);
    SustainOnsetDetectorConfig cfg;
    for (auto k : allSustainOnsetDetectorKinds())
    {
        auto det = makeSustainOnsetDetector (k, cfg);
        const auto res = det->findOnset (buf, {}, 69, 0, buf.getNumSamples(), kSampleRate, -200.0f);
        EXPECT_FALSE (res.has_value()) << "Detector " << toString (k) << " fired on silence";
    }
}

TEST (SustainOnsetDetector, AllFiveDetectorsFindFastAdsrSustain)
{
    using namespace vstdelayest::measure;

    const int total  = ms (2'000);
    const int onset  = ms (400);
    const int attack = ms (15);
    const auto buf   = makeLinearSustain (total, onset, attack, 440.0f, 0.5f);
    const auto pitch = makePitchFrames (total, onset + attack, 440.0f);
    const float sustainDbfs = measureSustainDbfs (buf, ms (1'000), ms (500));

    SustainOnsetDetectorConfig cfg;
    for (auto k : allSustainOnsetDetectorKinds())
    {
        auto det = makeSustainOnsetDetector (k, cfg);
        const auto idx = det->findOnset (buf, pitch, 69, 0, total, kSampleRate, sustainDbfs);
        ASSERT_TRUE (idx.has_value()) << "Detector " << toString (k) << " returned nullopt";
        EXPECT_GE (*idx, onset - ms (30)) << "Detector " << toString (k) << " fired too early";
        EXPECT_LE (*idx, onset + ms (45)) << "Detector " << toString (k) << " fired too late";
    }
}

TEST (SustainOnsetDetector, AllFiveDetectorsHandleSlowLinearSwell)
{
    using namespace vstdelayest::measure;

    const int total  = ms (2'500);
    const int onset  = ms (300);
    const int attack = ms (500);
    const auto buf   = makeLinearSustain (total, onset, attack, 440.0f, 0.5f);
    const auto pitch = makePitchFrames (total, onset + ms (100), 440.0f);
    const float sustainDbfs = measureSustainDbfs (buf, ms (1'400), ms (500));

    SustainOnsetDetectorConfig cfg;
    const auto pct90 = makeSustainOnsetDetector (SustainOnsetDetectorKind::PercentOfSustain, cfg)
                           ->findOnset (buf, pitch, 69, 0, total, kSampleRate, sustainDbfs);
    const auto rmsDt = makeSustainOnsetDetector (SustainOnsetDetectorKind::RmsDerivativePeak, cfg)
                           ->findOnset (buf, pitch, 69, 0, total, kSampleRate, sustainDbfs);
    const auto pArr  = makeSustainOnsetDetector (SustainOnsetDetectorKind::PitchArrival, cfg)
                           ->findOnset (buf, pitch, 69, 0, total, kSampleRate, sustainDbfs);
    const auto flux  = makeSustainOnsetDetector (SustainOnsetDetectorKind::SpectralFluxPeak, cfg)
                           ->findOnset (buf, pitch, 69, 0, total, kSampleRate, sustainDbfs);
    const auto pat   = makeSustainOnsetDetector (SustainOnsetDetectorKind::PerceptualAttackTime, cfg)
                           ->findOnset (buf, pitch, 69, 0, total, kSampleRate, sustainDbfs);

    ASSERT_TRUE (pct90.has_value());
    ASSERT_TRUE (rmsDt.has_value());
    ASSERT_TRUE (pArr.has_value());
    ASSERT_TRUE (flux.has_value());
    ASSERT_TRUE (pat.has_value());

    // 90 % of a 500 ms linear ramp lands near onset + 450 ms.
    EXPECT_NEAR (*pct90, onset + ms (450), ms (30));

    // All attack-tracking detectors land after onset (within window slack)
    // and strictly earlier than the 90 %-of-sustain crossing.
    for (int idx : { *rmsDt, *pArr, *flux, *pat })
    {
        EXPECT_GE (idx, onset - ms (30));
        EXPECT_LT (idx, *pct90);
    }
}

TEST (SustainOnsetDetector, SlowExponentialSwellDetectors)
{
    using namespace vstdelayest::measure;

    const int total = ms (2'500);
    const int onset = ms (300);
    const auto buf  = makeExponentialSwell (total, onset, 0.25, 440.0f, 0.5f);
    const float sustainDbfs = measureSustainDbfs (buf, ms (1'800), ms (500));

    SustainOnsetDetectorConfig cfg;
    const auto pct90 = makeSustainOnsetDetector (SustainOnsetDetectorKind::PercentOfSustain, cfg)
                           ->findOnset (buf, {}, 69, 0, total, kSampleRate, sustainDbfs);
    const auto rmsDt = makeSustainOnsetDetector (SustainOnsetDetectorKind::RmsDerivativePeak, cfg)
                           ->findOnset (buf, {}, 69, 0, total, kSampleRate, sustainDbfs);
    const auto flux  = makeSustainOnsetDetector (SustainOnsetDetectorKind::SpectralFluxPeak, cfg)
                           ->findOnset (buf, {}, 69, 0, total, kSampleRate, sustainDbfs);
    const auto pat   = makeSustainOnsetDetector (SustainOnsetDetectorKind::PerceptualAttackTime, cfg)
                           ->findOnset (buf, {}, 69, 0, total, kSampleRate, sustainDbfs);

    ASSERT_TRUE (pct90.has_value());
    ASSERT_TRUE (rmsDt.has_value());
    ASSERT_TRUE (flux.has_value());
    ASSERT_TRUE (pat.has_value());

    EXPECT_GE (*rmsDt, onset - ms (30));
    EXPECT_LT (*rmsDt, *pct90);
    EXPECT_GE (*flux,  onset - ms (30));
    EXPECT_LT (*flux,  *pct90);
    EXPECT_GE (*pat,   onset - ms (20));
    EXPECT_LT (*pat,   *pct90);
}

TEST (SustainOnsetDetector, LowFrequencySustainSmoothedRmsDerivativeIgnoresPeriodRipple)
{
    using namespace vstdelayest::measure;

    // 65.41 Hz (C2 cello/bass, period ~15.3 ms): an unsmoothed 10 ms RMS
    // window exhibits strong 130 Hz ripple throughout the steady sustain
    // plateau, which can dominate peakDt.  With the ~25 ms symmetric
    // moving-average smoother, RmsDerivativePeak should lock cleanly onto
    // the actual attack ramp rather than false-triggering on plateau ripple.
    const int total  = ms (2'500);
    const int onset  = ms (400);
    const int attack = ms (250);
    const auto buf   = makeLinearSustain (total, onset, attack, 65.41f, 0.5f);
    const float sustainDbfs = measureSustainDbfs (buf, ms (1'200), ms (800));

    SustainOnsetDetectorConfig cfg;
    const auto rmsDt = makeSustainOnsetDetector (SustainOnsetDetectorKind::RmsDerivativePeak, cfg)
                           ->findOnset (buf, {}, 36, 0, total, kSampleRate, sustainDbfs);
    const auto pct90 = makeSustainOnsetDetector (SustainOnsetDetectorKind::PercentOfSustain, cfg)
                           ->findOnset (buf, {}, 36, 0, total, kSampleRate, sustainDbfs);
    const auto pat   = makeSustainOnsetDetector (SustainOnsetDetectorKind::PerceptualAttackTime, cfg)
                           ->findOnset (buf, {}, 36, 0, total, kSampleRate, sustainDbfs);

    ASSERT_TRUE (rmsDt.has_value());
    ASSERT_TRUE (pct90.has_value());
    ASSERT_TRUE (pat.has_value());

    EXPECT_GE (*rmsDt, onset - ms (25));
    EXPECT_LT (*rmsDt, onset + attack);
    EXPECT_LT (*rmsDt, *pct90);

    EXPECT_GE (*pat, onset - ms (25));
    EXPECT_LT (*pat, *pct90);
}

TEST (SustainOnsetDetector, VibratoSwellSuperFluxLocksOnAttackNotVibrato)
{
    using namespace vstdelayest::measure;

    // 440 Hz sustain with pronounced 5.5 Hz, ±35-cent vibrato over a long
    // sustain plateau.  SuperFlux's log compression + 3-bin frequency
    // max-filter suppresses vibrato flux so the detector locks onto the
    // attack instead of firing late in the sustain.
    const int total  = ms (2'500);
    const int onset  = ms (400);
    const int attack = ms (80);
    const auto buf   = makeVibratoSwell (total, onset, attack, 440.0f, 5.5f, 35.0f, 0.5f);
    const float sustainDbfs = measureSustainDbfs (buf, ms (1'200), ms (800));

    SustainOnsetDetectorConfig cfg;
    const auto flux = makeSustainOnsetDetector (SustainOnsetDetectorKind::SpectralFluxPeak, cfg)
                          ->findOnset (buf, {}, 69, 0, total, kSampleRate, sustainDbfs);
    ASSERT_TRUE (flux.has_value());
    EXPECT_GE (*flux, onset - cfg.spectralFftSize);
    EXPECT_LE (*flux, onset + attack + cfg.spectralFftSize);
}

TEST (SustainOnsetDetector, PerceptualAttackTimeOrdersSlowerSwellsLaterAndBeforeNinetyPct)
{
    using namespace vstdelayest::measure;

    const int total = ms (2'500);
    const int onset = ms (300);

    const auto fastBuf = makeLinearSustain (total, onset, ms (30),  440.0f, 0.5f);
    const auto medBuf  = makeLinearSustain (total, onset, ms (200), 440.0f, 0.5f);
    const auto slowBuf = makeLinearSustain (total, onset, ms (600), 440.0f, 0.5f);

    SustainOnsetDetectorConfig cfg;
    auto patDet   = makeSustainOnsetDetector (SustainOnsetDetectorKind::PerceptualAttackTime, cfg);
    auto pct90Det = makeSustainOnsetDetector (SustainOnsetDetectorKind::PercentOfSustain, cfg);

    const float fastSust = measureSustainDbfs (fastBuf, ms (1'400), ms (500));
    const float medSust  = measureSustainDbfs (medBuf,  ms (1'400), ms (500));
    const float slowSust = measureSustainDbfs (slowBuf, ms (1'400), ms (500));

    const auto patFast = patDet->findOnset (fastBuf, {}, 69, 0, total, kSampleRate, fastSust);
    const auto patMed  = patDet->findOnset (medBuf,  {}, 69, 0, total, kSampleRate, medSust);
    const auto patSlow = patDet->findOnset (slowBuf, {}, 69, 0, total, kSampleRate, slowSust);

    const auto pct90Med  = pct90Det->findOnset (medBuf,  {}, 69, 0, total, kSampleRate, medSust);
    const auto pct90Slow = pct90Det->findOnset (slowBuf, {}, 69, 0, total, kSampleRate, slowSust);

    ASSERT_TRUE (patFast.has_value());
    ASSERT_TRUE (patMed.has_value());
    ASSERT_TRUE (patSlow.has_value());
    ASSERT_TRUE (pct90Med.has_value());
    ASSERT_TRUE (pct90Slow.has_value());

    EXPECT_LT (*patFast, *patMed);
    EXPECT_LT (*patMed,  *patSlow);
    EXPECT_LT (*patMed,  *pct90Med);
    EXPECT_LT (*patSlow, *pct90Slow);

    // Same ordering property on exponential swells.
    const auto fastExp = makeExponentialSwell (total, onset, 0.05, 440.0f, 0.5f);
    const auto slowExp = makeExponentialSwell (total, onset, 0.30, 440.0f, 0.5f);
    const float fastExpSust = measureSustainDbfs (fastExp, ms (1'800), ms (500));
    const float slowExpSust = measureSustainDbfs (slowExp, ms (1'800), ms (500));

    const auto patFastExp   = patDet->findOnset   (fastExp, {}, 69, 0, total, kSampleRate, fastExpSust);
    const auto patSlowExp   = patDet->findOnset   (slowExp, {}, 69, 0, total, kSampleRate, slowExpSust);
    const auto pct90SlowExp = pct90Det->findOnset (slowExp, {}, 69, 0, total, kSampleRate, slowExpSust);

    ASSERT_TRUE (patFastExp.has_value());
    ASSERT_TRUE (patSlowExp.has_value());
    ASSERT_TRUE (pct90SlowExp.has_value());

    EXPECT_LT (*patFastExp, *patSlowExp);
    EXPECT_LT (*patSlowExp, *pct90SlowExp);
}

TEST (SustainOnsetDetector, PerceptualAttackTimeIgnoresSecondaryBowSwell)
{
    using namespace vstdelayest::measure;

    // Two round robins with the same initial attack (onset at 200 ms, first
    // lobe peaking at 450 ms at 0.35 amplitude, dipping to 0.25 at 600 ms)
    // followed by different secondary bow crescendos (r0 peaks at 1.6 s,
    // r1 peaks at 0.9 s).  PAT must stop at the first attack lobe so both
    // round robins land on the initial attack and agree closely.
    auto makeTwoLobeSustain = [] (int secondSwellPeakMs)
    {
        const int total = ms (2'500);
        juce::AudioBuffer<float> buf (1, total);
        buf.clear();
        auto* dst = buf.getWritePointer (0);
        constexpr float freq = 92.5f;  // F#2
        for (int i = ms (200); i < total; ++i)
        {
            const float tMs = static_cast<float> (i) * 1000.0f / static_cast<float> (kSampleRate);
            float env = 0.0f;
            if (tMs < 450.0f)
                env = 0.35f * (tMs - 200.0f) / 250.0f;
            else if (tMs < 600.0f)
                env = 0.35f - 0.10f * (tMs - 450.0f) / 150.0f;
            else if (tMs < static_cast<float> (secondSwellPeakMs))
                env = 0.25f + 0.65f * (tMs - 600.0f) / static_cast<float> (secondSwellPeakMs - 600);
            else
                env = 0.90f;
            dst[i] = env * std::sin (2.0f * juce::MathConstants<float>::pi
                                     * freq * static_cast<float> (i) / static_cast<float> (kSampleRate));
        }
        return buf;
    };

    const auto r0 = makeTwoLobeSustain (1'600);
    const auto r1 = makeTwoLobeSustain (900);

    SustainOnsetDetectorConfig cfg;
    auto patDet = makeSustainOnsetDetector (SustainOnsetDetectorKind::PerceptualAttackTime, cfg);
    const auto pat0 = patDet->findOnset (r0, {}, 42, 0, r0.getNumSamples(), kSampleRate, -6.0f);
    const auto pat1 = patDet->findOnset (r1, {}, 42, 0, r1.getNumSamples(), kSampleRate, -6.0f);

    ASSERT_TRUE (pat0.has_value());
    ASSERT_TRUE (pat1.has_value());

    // Both must land inside the first attack lobe (200..450 ms), not dragged into
    // the secondary bow crescendo.
    EXPECT_GE (*pat0, ms (200));
    EXPECT_LE (*pat0, ms (450));
    EXPECT_GE (*pat1, ms (200));
    EXPECT_LE (*pat1, ms (450));

    // Round robins should agree within 25 ms despite a 700 ms difference in the
    // secondary crescendo peak.
    EXPECT_LE (std::abs (*pat0 - *pat1), ms (25));
}

TEST (SustainOnsetDetector, PatAndSpectralFluxPeakAreVelocityInvariant)
{
    using namespace vstdelayest::measure;

    const int total  = ms (2'000);
    const int onset  = ms (300);
    const int attack = ms (150);

    const auto bufFull = makeLinearSustain (total, onset, attack, 440.0f, 0.8f);
    const auto bufMid  = makeLinearSustain (total, onset, attack, 440.0f, 0.8f * 0.25f);  // -12 dB
    const auto bufLow  = makeLinearSustain (total, onset, attack, 440.0f, 0.8f * 0.05f);  // -26 dB

    const float sustFull = measureSustainDbfs (bufFull, ms (1'200), ms (500));
    const float sustMid  = measureSustainDbfs (bufMid,  ms (1'200), ms (500));
    const float sustLow  = measureSustainDbfs (bufLow,  ms (1'200), ms (500));

    SustainOnsetDetectorConfig cfg;
    for (const auto kind : { SustainOnsetDetectorKind::PerceptualAttackTime,
                             SustainOnsetDetectorKind::SpectralFluxPeak })
    {
        SCOPED_TRACE (toString (kind));
        const auto det  = makeSustainOnsetDetector (kind, cfg);
        const auto full = det->findOnset (bufFull, {}, 69, 0, total, kSampleRate, sustFull);
        const auto mid  = det->findOnset (bufMid,  {}, 69, 0, total, kSampleRate, sustMid);
        const auto low  = det->findOnset (bufLow,  {}, 69, 0, total, kSampleRate, sustLow);

        ASSERT_TRUE (full.has_value());
        ASSERT_TRUE (mid.has_value());
        ASSERT_TRUE (low.has_value());
        EXPECT_EQ (*mid, *full);
        EXPECT_EQ (*low, *full);
    }
}

TEST (SustainOnsetDetector, PreRollArtifactDoesNotShiftOrSuppressDetection)
{
    using namespace vstdelayest::measure;

    const int total       = ms (2'000);
    const int searchStart = ms (250);
    const int searchLen   = total - searchStart;
    const int onset       = ms (500);
    const int attack      = ms (120);

    const auto clean = makeLinearSustain (total, onset, attack, 440.0f, 0.04f);
    juce::AudioBuffer<float> withPreRoll (clean);
    const int clickStart = ms (50);
    const int clickLen   = ms (10);
    for (int i = 0; i < clickLen; ++i)
        withPreRoll.setSample (0, clickStart + i, (i % 2 == 0) ? 1.0f : -1.0f);

    const float sustDbfs = measureSustainDbfs (clean, ms (1'200), ms (500));

    SustainOnsetDetectorConfig cfg;
    for (const auto kind : { SustainOnsetDetectorKind::RmsDerivativePeak,
                             SustainOnsetDetectorKind::PerceptualAttackTime,
                             SustainOnsetDetectorKind::SpectralFluxPeak })
    {
        SCOPED_TRACE (toString (kind));
        const auto det  = makeSustainOnsetDetector (kind, cfg);
        const auto idxA = det->findOnset (clean,       {}, 69, searchStart, searchLen, kSampleRate, sustDbfs);
        const auto idxB = det->findOnset (withPreRoll, {}, 69, searchStart, searchLen, kSampleRate, sustDbfs);
        ASSERT_TRUE (idxA.has_value());
        ASSERT_TRUE (idxB.has_value());
        EXPECT_EQ (*idxB, *idxA);
    }
}

TEST (SustainOnsetDetector, SpectralFluxPeakRejectsSteadyNoiseAndNearSilenceButFindsNoisyQuietSustain)
{
    using namespace vstdelayest::measure;

    const int total = ms (2'000);
    juce::Random rng (3030);

    // Near-silent noise (< -120 dBFS).
    juce::AudioBuffer<float> nearSilent (1, total);
    for (int i = 0; i < total; ++i)
        nearSilent.setSample (0, i, (rng.nextFloat() * 2.0f - 1.0f) * 1.0e-7f);

    // Steady broadband noise (no attack).
    juce::AudioBuffer<float> steadyNoise (1, total);
    for (int i = 0; i < total; ++i)
        steadyNoise.setSample (0, i, (rng.nextFloat() * 2.0f - 1.0f) * 0.01f);

    SustainOnsetDetectorConfig cfg;
    auto fluxDet = makeSustainOnsetDetector (SustainOnsetDetectorKind::SpectralFluxPeak, cfg);
    auto patDet  = makeSustainOnsetDetector (SustainOnsetDetectorKind::PerceptualAttackTime, cfg);

    EXPECT_FALSE (fluxDet->findOnset (nearSilent,  {}, 69, 0, total, kSampleRate, -140.0f).has_value());
    EXPECT_FALSE (patDet->findOnset  (nearSilent,  {}, 69, 0, total, kSampleRate, -140.0f).has_value());
    EXPECT_FALSE (fluxDet->findOnset (steadyNoise, {}, 69, 0, total, kSampleRate, -40.0f).has_value());

    // Quiet sustain (-26 dB) sitting on top of low background noise (-66 dB):
    // medianFlux * 2 floor must NOT suppress a genuine sustain attack.
    const int onset  = ms (400);
    const int attack = ms (150);
    auto noisyQuiet  = makeLinearSustain (total, onset, attack, 440.0f, 0.05f);
    for (int i = 0; i < total; ++i)
        noisyQuiet.addSample (0, i, (rng.nextFloat() * 2.0f - 1.0f) * 0.0005f);

    const float sustDbfs = measureSustainDbfs (noisyQuiet, ms (1'200), ms (500));
    const auto idx = fluxDet->findOnset (noisyQuiet, {}, 69, 0, total, kSampleRate, sustDbfs);
    ASSERT_TRUE (idx.has_value());
    EXPECT_GE (*idx, onset - cfg.spectralFftSize);
    EXPECT_LE (*idx, onset + attack + cfg.spectralFftSize);
}

TEST (SustainOnsetDetector, EarlyPeakThresholdIgnoresLateCrescendoAndOverblow)
{
    using namespace vstdelayest::measure;

    // Note starts at 100 ms (searchStart = 100 ms), ramps to 0.15 over 80 ms,
    // holds at 0.15 until 600 ms, then swells 5x louder (0.75) from 600..1200 ms.
    // EarlyPeakThreshold must anchor on the initial attack (~100..180 ms) and
    // NOT be dragged late by the 600..1200 ms crescendo.
    const int total       = ms (2'000);
    const int searchStart = ms (100);
    const int attackStart = ms (140);
    const int attackLen   = ms (80);
    const int swellStart  = ms (600);
    const int swellLen    = ms (600);

    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    const double omega = 2.0 * juce::MathConstants<double>::pi * 440.0 / kSampleRate;
    for (int i = attackStart; i < total; ++i)
    {
        float env = 0.0f;
        if (i < attackStart + attackLen)
            env = 0.15f * static_cast<float> (i - attackStart) / static_cast<float> (attackLen);
        else if (i < swellStart)
            env = 0.15f;
        else if (i < swellStart + swellLen)
            env = 0.15f + 0.60f * static_cast<float> (i - swellStart) / static_cast<float> (swellLen);
        else
            env = 0.75f;
        buf.setSample (0, i, env * static_cast<float> (std::sin (omega * i)));
    }

    SustainOnsetDetectorConfig cfg;
    EXPECT_EQ (sustainOnsetDetectorKindFromString ("early_peak_threshold"),
               SustainOnsetDetectorKind::EarlyPeakThreshold);
    EXPECT_STREQ (toString (SustainOnsetDetectorKind::EarlyPeakThreshold),
                  "early_peak_threshold");

    auto det = makeSustainOnsetDetector (SustainOnsetDetectorKind::EarlyPeakThreshold, cfg);
    const auto idx = det->findOnset (buf, {}, 69, searchStart, total - searchStart, kSampleRate, -6.0f);
    ASSERT_TRUE (idx.has_value());
    const double onsetMs = (*idx - searchStart) * 1000.0 / kSampleRate;
    // Initial attack starts at +40 ms and reaches -12 dB (25% of 0.15) around +60 ms.
    EXPECT_GE (onsetMs, 35.0);
    EXPECT_LE (onsetMs, 110.0);
}

TEST (SustainOnsetDetector, EarlyPeakThresholdReturnsNulloptOnSilence)
{
    using namespace vstdelayest::measure;

    juce::AudioBuffer<float> silent (1, ms (1'000));
    silent.clear();
    SustainOnsetDetectorConfig cfg;
    auto det = makeSustainOnsetDetector (SustainOnsetDetectorKind::EarlyPeakThreshold, cfg);
    EXPECT_FALSE (det->findOnset (silent, {}, 69, ms (100), ms (900), kSampleRate, -140.0f).has_value());
}

TEST (SustainOnsetDetector, EarlyPeakThresholdIgnoresFaintBowContactBeforeSlowBloom)
{
    using namespace vstdelayest::measure;

    // Models CSS Harmonics: a faint -30 dB bow-hair whisper starts at +5 ms,
    // while the real harmonic body blooms from +180 ms to +360 ms (peak 0.5).
    // EarlyPeakThreshold must ignore the -30 dB whisper and anchor on the bloom.
    const int total       = ms (1'200);
    const int searchStart = ms (100);
    const int whisperOn   = searchStart + ms (5);
    const int bloomStart  = searchStart + ms (180);
    const int bloomLen    = ms (180);

    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    const double omega = 2.0 * juce::MathConstants<double>::pi * 880.0 / kSampleRate;
    for (int i = whisperOn; i < total; ++i)
    {
        float env = 0.015f;  // ~ -30 dB relative to 0.5 peak
        if (i >= bloomStart && i < bloomStart + bloomLen)
            env = 0.015f + 0.485f * static_cast<float> (i - bloomStart) / static_cast<float> (bloomLen);
        else if (i >= bloomStart + bloomLen)
            env = 0.5f;
        buf.setSample (0, i, env * static_cast<float> (std::sin (omega * i)));
    }

    SustainOnsetDetectorConfig cfg;
    auto det = makeSustainOnsetDetector (SustainOnsetDetectorKind::EarlyPeakThreshold, cfg);
    const auto idx = det->findOnset (buf, {}, 81, searchStart, total - searchStart, kSampleRate, -6.0f);
    ASSERT_TRUE (idx.has_value());
    const double onsetMs = (*idx - searchStart) * 1000.0 / kSampleRate;
    EXPECT_GE (onsetMs, 150.0);
    EXPECT_LE (onsetMs, 260.0);
}

TEST (SustainOnsetDetector, EarlyPeakThresholdDoesNotFireOnPreRollReverbTail)
{
    using namespace vstdelayest::measure;

    // Models a long hall reverb tail (-70 dBFS) during pre-roll followed by a
    // slow crescendo that rises only slightly above preMedian+10 dB within the
    // 150 ms earlyPeak window.  Without clamping onsetThresh above preMedian+6 dB,
    // earlyPeak - 10 dB dips below the pre-roll tail and fires at ~0 ms.
    const int total       = ms (3'000);
    const int searchStart = ms (100);
    const int swellStart  = searchStart + ms (200);
    const int swellEnd    = searchStart + ms (2'400);

    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    const double omega = 2.0 * juce::MathConstants<double>::pi * 220.0 / kSampleRate;
    const float  tailAmp = 0.0003f;  // ~ -70 dBFS
    const float  peakAmp = 0.05f;    // ~ -26 dBFS
    for (int i = 0; i < total; ++i)
    {
        float env = tailAmp;
        if (i >= swellStart)
        {
            const float u = std::min (1.0f,
                static_cast<float> (i - swellStart) / static_cast<float> (swellEnd - swellStart));
            // Slow exponential swell in dB from tailAmp to peakAmp.
            env = tailAmp * std::pow (peakAmp / tailAmp, u);
        }
        buf.setSample (0, i, env * static_cast<float> (std::sin (omega * i)));
    }

    SustainOnsetDetectorConfig cfg;
    auto det = makeSustainOnsetDetector (SustainOnsetDetectorKind::EarlyPeakThreshold, cfg);
    const auto idx = det->findOnset (buf, {}, 57, searchStart, total - searchStart, kSampleRate, -26.0f);
    ASSERT_TRUE (idx.has_value());
    const double onsetMs = (*idx - searchStart) * 1000.0 / kSampleRate;
    EXPECT_GT (onsetMs, 150.0);
}

TEST (SustainOnsetDetector, EarlyPeakThresholdIgnoresSampleStartBlipOnUltraSlowCrescendo)
{
    using namespace vstdelayest::measure;

    // Models a 2.5 s crescendo (-74 dBFS -> -26 dBFS) whose peak at t = 1 s is
    // still ~20 dB below its final peak, with a brief -64 dBFS bow-contact blip
    // at +10..+30 ms (+10 dB above pre-roll).  The +12 dB global-peak knee must
    // raise refPeak enough to ignore the +10 ms blip and anchor on the swell.
    const int total       = ms (3'000);
    const int searchStart = ms (100);
    const int blipStart   = searchStart + ms (10);
    const int blipEnd     = searchStart + ms (35);
    const int swellStart  = searchStart + ms (250);
    const int swellEnd    = searchStart + ms (2'500);

    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    const double omega = 2.0 * juce::MathConstants<double>::pi * 440.0 / kSampleRate;
    const float  baseAmp = 0.0002f;  // ~ -74 dBFS
    const float  blipAmp = 0.00065f; // ~ -64 dBFS (+10 dB above base)
    const float  peakAmp = 0.05f;    // ~ -26 dBFS
    for (int i = 0; i < total; ++i)
    {
        float env = baseAmp;
        if (i >= blipStart && i < blipEnd)
            env = blipAmp;
        else if (i >= swellStart)
        {
            const float u = std::min (1.0f,
                static_cast<float> (i - swellStart) / static_cast<float> (swellEnd - swellStart));
            env = baseAmp * std::pow (peakAmp / baseAmp, u);
        }
        buf.setSample (0, i, env * static_cast<float> (std::sin (omega * i)));
    }

    SustainOnsetDetectorConfig cfg;
    auto det = makeSustainOnsetDetector (SustainOnsetDetectorKind::EarlyPeakThreshold, cfg);
    const auto idx = det->findOnset (buf, {}, 69, searchStart, total - searchStart, kSampleRate, -26.0f);
    ASSERT_TRUE (idx.has_value());
    const double onsetMs = (*idx - searchStart) * 1000.0 / kSampleRate;
    EXPECT_GT (onsetMs, 200.0);
}

TEST (SustainOnsetDetector, PatSoneCurveTracksAttackBodyAndIsQuietLibraryInvariant)
{
    using namespace vstdelayest::measure;

    // Gentle linear ramp from +10 ms to +90 ms (models CSW normal-attack N1)
    // tested at both loud (-6 dBFS) and very quiet Spitfire-like (-52 dBFS).
    const int total       = ms (1'000);
    const int searchStart = ms (100);
    const int onset       = searchStart + ms (10);
    const int attack      = ms (80);

    const auto loudBuf  = makeLinearSustain (total, onset, attack, 440.0f, 0.5f);
    const auto quietBuf = makeLinearSustain (total, onset, attack, 440.0f, 0.0025f);  // -52 dBFS

    SustainOnsetDetectorConfig cfg;
    auto patDet = makeSustainOnsetDetector (SustainOnsetDetectorKind::PerceptualAttackTime, cfg);
    const auto loudIdx  = patDet->findOnset (loudBuf,  {}, 69, searchStart, total - searchStart, kSampleRate, -9.0f);
    const auto quietIdx = patDet->findOnset (quietBuf, {}, 69, searchStart, total - searchStart, kSampleRate, -55.0f);

    ASSERT_TRUE (loudIdx.has_value());
    ASSERT_TRUE (quietIdx.has_value());
    EXPECT_EQ (*quietIdx, *loudIdx);

    // With Stevens' sone curve (r^0.6), PAT sits inside the rising body rather
    // than collapsing near noise emergence (~15-25 ms as log1p(100*r) did).
    const double onsetMs = (*loudIdx - searchStart) * 1000.0 / kSampleRate;
    EXPECT_GE (onsetMs, 35.0);
    EXPECT_LE (onsetMs, 75.0);
}
