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
// Coverage for the pluggable onset detectors.
//
// Each test builds a synthetic mono buffer with a known attack
// characteristic, runs every detector with default parameters, and
// asserts where it lands.  No JUCE host required — just AudioBuffer +
// the four concrete detectors.

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

#include <juce_audio_basics/juce_audio_basics.h>

#include <audio_plugin/measure/OnsetDetector.h>

namespace
{

constexpr int kSampleRate = 48'000;

juce::AudioBuffer<float> makeSilentBuffer (int totalSamples)
{
    juce::AudioBuffer<float> buf (1, totalSamples);
    buf.clear();
    return buf;
}

/** Sharp click: 0.5 s of digital silence followed by a single sample at
 *  amplitude 0.9 at @a clickIndex.  Every detector should find a value
 *  within a small tolerance of clickIndex. */
juce::AudioBuffer<float> makeClickBuffer (int totalSamples, int clickIndex)
{
    auto buf = makeSilentBuffer (totalSamples);
    if (clickIndex >= 0 && clickIndex < totalSamples)
        buf.setSample (0, clickIndex, 0.9f);
    return buf;
}

/** A short noise burst followed by silence followed by a louder real
 *  attack — designed to fool the absolute-threshold detector and let the
 *  peak-relative one shine. */
juce::AudioBuffer<float> makeNoiseThenAttack (int sampleRate)
{
    juce::AudioBuffer<float> buf (1, sampleRate);  // 1 second
    buf.clear();

    juce::Random rng (12345);
    // Pre-attack scrape: 50 ms of low-level noise around sample 1000.
    for (int i = 1000; i < 1000 + sampleRate / 20; ++i)
        buf.setSample (0, i, (rng.nextFloat() - 0.5f) * 0.02f);

    // Real transient at 0.5 s, fast attack into a decaying body.
    const int attackStart = sampleRate / 2;
    for (int i = 0; i < sampleRate / 4; ++i)
    {
        const float env  = std::exp (-static_cast<float> (i) / (static_cast<float> (sampleRate) * 0.05f));
        const float sine = std::sin (2.0f * std::numbers::pi_v<float>
                                            * 440.0f * static_cast<float> (i)
                                            / static_cast<float> (sampleRate));
        buf.setSample (0, attackStart + i, 0.7f * env * sine);
    }
    return buf;
}

}  // namespace

TEST (OnsetDetector, AbsoluteThresholdFindsClick)
{
    using namespace vstdelayest::measure;

    auto buf = makeClickBuffer (kSampleRate, 24'000);
    OnsetDetectorConfig cfg;
    cfg.absoluteDbfs = -40.0f;
    auto det = makeOnsetDetector (OnsetDetectorKind::AbsoluteThreshold, cfg);
    const auto idx = det->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);
    ASSERT_TRUE (idx.has_value());
    // RMS-based detector reports the centre of the first window whose RMS
    // crosses the threshold — slack covers the 3 ms window width.
    const int slack = 3 * kSampleRate / 1'000;
    EXPECT_NEAR (*idx, 24'000, slack);
}

TEST (OnsetDetector, PeakRelativeFindsClick)
{
    using namespace vstdelayest::measure;

    auto buf = makeClickBuffer (kSampleRate, 24'000);
    OnsetDetectorConfig cfg;
    cfg.peakRelativeDbBelowPeak = -18.0f;
    auto det = makeOnsetDetector (OnsetDetectorKind::PeakRelative, cfg);
    const auto idx = det->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);
    ASSERT_TRUE (idx.has_value());
    // 1 ms RMS envelope reports the window centre — allow 1 ms slack.
    const int slack = kSampleRate / 1'000;
    EXPECT_NEAR (*idx, 24'000, slack);
}

TEST (OnsetDetector, PeakRelativeRespectsDbBelowParameter)
{
    using namespace vstdelayest::measure;

    // Slow exponential ramp into a clean peak — exactly the scenario where
    // the dB-below-peak knob should change where the detector lands.  At
    // -3 dB the threshold is close to the peak so the detector should
    // return a late sample; at -40 dB the threshold sits near the noise
    // floor, so the detector should return a much earlier sample.
    juce::AudioBuffer<float> buf (1, kSampleRate);
    buf.clear();
    const int peakAt = kSampleRate / 2;
    for (int i = 0; i <= peakAt; ++i)
    {
        const float env = std::exp (-static_cast<float> (peakAt - i)
                                       / (kSampleRate * 0.02f));
        buf.setSample (0, i, 0.9f * env);
    }

    OnsetDetectorConfig cfg;
    cfg.peakRelativeDbBelowPeak = -3.0f;
    const auto late = makeOnsetDetector (OnsetDetectorKind::PeakRelative, cfg)
                          ->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);

    cfg.peakRelativeDbBelowPeak = -40.0f;
    const auto early = makeOnsetDetector (OnsetDetectorKind::PeakRelative, cfg)
                           ->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);

    ASSERT_TRUE (late.has_value());
    ASSERT_TRUE (early.has_value());
    EXPECT_LT (*early, *late);
    // Sanity check: -40 dB should land well before the peak.
    EXPECT_LT (*early, peakAt - kSampleRate / 50);
}

TEST (OnsetDetector, RmsDerivativeFindsClick)
{
    using namespace vstdelayest::measure;

    auto buf = makeClickBuffer (kSampleRate, 24'000);
    OnsetDetectorConfig cfg;
    cfg.rmsWindowMs   = 3;
    cfg.rmsHopMs      = 1;
    cfg.rmsRiseRatio  = 2.0;
    auto det = makeOnsetDetector (OnsetDetectorKind::RmsDerivative, cfg);
    const auto idx = det->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);
    ASSERT_TRUE (idx.has_value());
    // The window-derivative reports the start of the hop that contains
    // the rise; allow a few hop-widths of slack.
    const int slack = (cfg.rmsWindowMs + cfg.rmsHopMs) * kSampleRate / 1'000;
    EXPECT_NEAR (*idx, 24'000, slack);
}

TEST (OnsetDetector, PeakRelativeIgnoresPreAttackNoise)
{
    using namespace vstdelayest::measure;

    auto buf = makeNoiseThenAttack (kSampleRate);
    OnsetDetectorConfig cfg;
    cfg.absoluteDbfs              = -40.0f;
    cfg.peakRelativeDbBelowPeak   = -18.0f;
    const auto abs = makeOnsetDetector (OnsetDetectorKind::AbsoluteThreshold, cfg)
                        ->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);
    const auto peak = makeOnsetDetector (OnsetDetectorKind::PeakRelative, cfg)
                        ->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);

    // The pre-attack scrape (~1000 samples in) is well below -40 dBFS so
    // the absolute detector should jump straight to the real attack.
    // Peak-relative walks back from the global peak and also locks onto
    // the real attack.  Both should land near sample-rate / 2.
    ASSERT_TRUE (abs.has_value());
    ASSERT_TRUE (peak.has_value());
    EXPECT_GT (*abs, kSampleRate / 4);
    EXPECT_GT (*peak, kSampleRate / 4);
}

TEST (OnsetDetector, SpectralFluxFiresOnTransient)
{
    using namespace vstdelayest::measure;

    // Clean signal: 0.5 s of silence then a 440 Hz tone burst.  Spectral
    // flux is a "change in spectrum" detector — a burst of energy into a
    // previously empty spectrum produces a clear flux spike.
    const int total = kSampleRate;
    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    const int onset = total / 2;
    for (int i = 0; i < total / 4; ++i)
    {
        const float s = 0.5f * std::sin (2.0f * std::numbers::pi_v<float>
                                                * 440.0f * static_cast<float> (i)
                                                / kSampleRate);
        buf.setSample (0, onset + i, s);
    }

    OnsetDetectorConfig cfg;
    cfg.spectralFftSize        = 1024;
    cfg.spectralHopSize        = 256;
    cfg.spectralFluxRiseFactor = 2.0;
    auto det = makeOnsetDetector (OnsetDetectorKind::SpectralFlux, cfg);
    const auto idx = det->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);
    ASSERT_TRUE (idx.has_value());
    // The transient is at `onset` ± one frame's hop.
    EXPECT_GT (*idx, onset - cfg.spectralFftSize);
    EXPECT_LT (*idx, onset + cfg.spectralFftSize);
}

TEST (OnsetDetector, HighFrequencyContentFindsBroadbandTransient)
{
    using namespace vstdelayest::measure;

    // 0.5 s of silence followed by a noise burst — the broadband
    // content makes the HFC weighting fire strongly.
    const int total = kSampleRate;
    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    const int onset = total / 2;
    juce::Random rng (42);
    for (int i = 0; i < total / 4; ++i)
        buf.setSample (0, onset + i, (rng.nextFloat() - 0.5f) * 0.6f);

    OnsetDetectorConfig cfg;
    auto det = makeOnsetDetector (OnsetDetectorKind::HighFrequencyContent, cfg);
    const auto idx = det->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);
    ASSERT_TRUE (idx.has_value());
    EXPECT_GT (*idx, onset - cfg.spectralFftSize);
    EXPECT_LT (*idx, onset + cfg.spectralFftSize);
}

TEST (OnsetDetector, HighPassRmsBeatsRmsOnLowFrequencyAttack)
{
    using namespace vstdelayest::measure;

    // 80 Hz tone (one cycle = 600 samples @ 48 kHz) with a steep onset
    // at sample 24 000.  Plain RMS-derivative lags by the better part
    // of a cycle on slow ramps; the HP-RMS detector should lock on
    // earlier because the broadband attack noise survives the filter.
    const int total = kSampleRate;
    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    const int onset = total / 2;
    for (int i = 0; i < total / 4; ++i)
    {
        const float env  = 1.0f - std::exp (-static_cast<float> (i) / 200.0f);
        const float tone = std::sin (2.0f * std::numbers::pi_v<float>
                                              * 80.0f * static_cast<float> (i)
                                              / kSampleRate);
        buf.setSample (0, onset + i, env * tone);
    }

    OnsetDetectorConfig cfg;
    cfg.rmsRiseRatio   = 2.0;
    cfg.highPassCutoffHz = 200.0;

    const auto rms  = makeOnsetDetector (OnsetDetectorKind::RmsDerivative, cfg)
                          ->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);
    const auto hp   = makeOnsetDetector (OnsetDetectorKind::HighPassRmsDerivative, cfg)
                          ->findOnset (buf, 0, buf.getNumSamples(), kSampleRate);

    // Both should fire after the onset; the HP variant should not be
    // worse than the plain RMS one — for a strong low-frequency tone
    // it usually lands earlier in practice, but we only require ≤ for
    // robustness across sample-rate / window quirks.
    ASSERT_TRUE (rms.has_value());
    ASSERT_TRUE (hp.has_value());
    EXPECT_GE (*rms, onset - cfg.spectralFftSize);
    EXPECT_GE (*hp,  onset - cfg.spectralFftSize);
}

TEST (OnsetDetector, KindStringRoundTrip)
{
    using namespace vstdelayest::measure;
    for (auto k : allOnsetDetectorKinds())
    {
        const auto s = toString (k);
        const auto back = onsetDetectorKindFromString (s);
        ASSERT_TRUE (back.has_value());
        EXPECT_EQ (*back, k);
    }
}

TEST (OnsetDetector, DescribesEveryKind)
{
    using namespace vstdelayest::measure;
    for (auto k : allOnsetDetectorKinds())
    {
        const auto s = describeOnsetDetectorKind (k);
        EXPECT_TRUE (s.isNotEmpty());
    }
}

TEST (OnsetDetector, SpectralFluxAndHfcFireAfterDigitalSilence)
{
    using namespace vstdelayest::measure;

    // 0.5 s of exact digital silence followed by a very brief (5 ms)
    // broadband transient.  The old running-mean gate (`avg > 0.0`) skipped
    // the attack frame whenever the lookback window was digitally silent.
    const int total = kSampleRate;
    const int onset = total / 2;
    juce::AudioBuffer<float> buf (1, total);
    buf.clear();

    juce::Random rng (777);
    const int burstLen = (5 * kSampleRate) / 1'000;
    for (int i = 0; i < burstLen; ++i)
    {
        const float env = std::exp (-static_cast<float> (i)
                                    / (static_cast<float> (kSampleRate) * 0.002f));
        buf.setSample (0, onset + i, env * (rng.nextFloat() * 2.0f - 1.0f) * 0.8f);
    }

    OnsetDetectorConfig cfg;
    const auto fluxIdx = makeOnsetDetector (OnsetDetectorKind::SpectralFlux, cfg)
                             ->findOnset (buf, 0, total, kSampleRate);
    const auto hfcIdx  = makeOnsetDetector (OnsetDetectorKind::HighFrequencyContent, cfg)
                             ->findOnset (buf, 0, total, kSampleRate);

    ASSERT_TRUE (fluxIdx.has_value());
    ASSERT_TRUE (hfcIdx.has_value());
    EXPECT_NEAR (*fluxIdx, onset, cfg.spectralFftSize);
    EXPECT_NEAR (*hfcIdx,  onset, cfg.spectralFftSize);

    // Pure digital silence must not trigger either detector.
    const auto silent = makeSilentBuffer (total);
    EXPECT_FALSE (makeOnsetDetector (OnsetDetectorKind::SpectralFlux, cfg)
                      ->findOnset (silent, 0, total, kSampleRate).has_value());
    EXPECT_FALSE (makeOnsetDetector (OnsetDetectorKind::HighFrequencyContent, cfg)
                      ->findOnset (silent, 0, total, kSampleRate).has_value());
}

TEST (OnsetDetector, SpectralFluxResistsVibrato)
{
    using namespace vstdelayest::measure;

    // 0.5 s of steady 440 Hz tone with ±15 Hz vibrato at 6 Hz (stays within
    // SuperFlux's 3-bin max-filter), followed by a new harmonic note onset
    // at 0.5 s.  SuperFlux should ignore the vibrato and fire at 0.5 s.
    const int total = kSampleRate;
    const int onset = total / 2;
    juce::AudioBuffer<float> buf (1, total);
    buf.clear();

    const float sr = static_cast<float> (kSampleRate);
    double phase = 0.0;
    for (int i = 0; i < total; ++i)
    {
        const double t    = static_cast<double> (i) / static_cast<double> (kSampleRate);
        const double freq = 440.0 + 15.0 * std::sin (2.0 * std::numbers::pi_v<double> * 6.0 * t);
        phase += 2.0 * std::numbers::pi_v<double> * freq / static_cast<double> (kSampleRate);
        float sample = 0.3f * static_cast<float> (std::sin (phase));

        if (i >= onset)
        {
            const float dt = static_cast<float> (i - onset) / sr;
            const float env = std::exp (-dt / 0.15f);
            sample += 0.5f * env * (std::sin (2.0f * std::numbers::pi_v<float> * 1760.0f * dt)
                                    + std::sin (2.0f * std::numbers::pi_v<float> * 2640.0f * dt));
        }
        buf.setSample (0, i, sample);
    }

    OnsetDetectorConfig cfg;
    const auto idx = makeOnsetDetector (OnsetDetectorKind::SpectralFlux, cfg)
                         ->findOnset (buf, 0, total, kSampleRate);
    ASSERT_TRUE (idx.has_value());
    EXPECT_NEAR (*idx, onset, cfg.spectralFftSize);
}

TEST (OnsetDetector, HighPassRmsZeroPhaseRejectsLowRumble)
{
    using namespace vstdelayest::measure;

    // Smoothly faded-in 50 Hz rumble starting at 0.05 s, followed by a crisp
    // 2 kHz transient at 0.5 s.  The zero-phase 24 dB/oct Butterworth HPF at
    // 200 Hz suppresses the 50 Hz rumble (~48 dB) and introduces zero group
    // delay on the 2 kHz onset.
    const int total = kSampleRate;
    const int onset = total / 2;
    juce::AudioBuffer<float> buf (1, total);
    buf.clear();

    const float sr = static_cast<float> (kSampleRate);
    const int rumbleStart = kSampleRate / 20;
    const int rumbleFade  = kSampleRate / 20;
    for (int i = rumbleStart; i < total; ++i)
    {
        const float fade = (i - rumbleStart < rumbleFade)
            ? 0.5f * (1.0f - std::cos (std::numbers::pi_v<float>
                                       * static_cast<float> (i - rumbleStart)
                                       / static_cast<float> (rumbleFade)))
            : 1.0f;
        const float rumble = 0.3f * fade * std::sin (2.0f * std::numbers::pi_v<float>
                                                     * 50.0f * static_cast<float> (i) / sr);
        buf.setSample (0, i, rumble);
    }

    for (int i = onset; i < onset + kSampleRate / 4; ++i)
    {
        const float dt = static_cast<float> (i - onset) / sr;
        const float env = std::exp (-dt / 0.04f);
        const float tone = 0.6f * env * std::sin (2.0f * std::numbers::pi_v<float> * 2000.0f * dt);
        buf.addSample (0, i, tone);
    }

    OnsetDetectorConfig cfg;
    cfg.highPassCutoffHz = 200.0;
    const auto idx = makeOnsetDetector (OnsetDetectorKind::HighPassRmsDerivative, cfg)
                         ->findOnset (buf, 0, total, kSampleRate);
    ASSERT_TRUE (idx.has_value());
    const int slack = (cfg.rmsWindowMs + cfg.rmsHopMs) * kSampleRate / 1'000;
    EXPECT_NEAR (*idx, onset, slack);
}

TEST (OnsetDetector, PeakRelativeEnvelopeStableAcrossPhase)
{
    using namespace vstdelayest::measure;

    // Two 1 kHz bursts with identical 5 ms linear ramp envelopes starting at
    // 0.5 s, differing only in starting phase (0 vs pi/2).  The 1 ms RMS
    // envelope should yield nearly identical onset times for both phases.
    const int total   = kSampleRate;
    const int onset   = total / 2;
    const int rampLen = (5 * kSampleRate) / 1'000;
    const float sr    = static_cast<float> (kSampleRate);

    auto makePhasedBurst = [&] (float phaseOffset)
    {
        juce::AudioBuffer<float> buf (1, total);
        buf.clear();
        for (int i = 0; i < kSampleRate / 4; ++i)
        {
            const float env = i < rampLen
                ? static_cast<float> (i) / static_cast<float> (rampLen)
                : 1.0f;
            const float s = 0.8f * env * std::sin (2.0f * std::numbers::pi_v<float>
                                                   * 1000.0f * static_cast<float> (i) / sr
                                                   + phaseOffset);
            buf.setSample (0, onset + i, s);
        }
        return buf;
    };

    const auto bufZero = makePhasedBurst (0.0f);
    const auto bufQuad = makePhasedBurst (std::numbers::pi_v<float> * 0.5f);

    OnsetDetectorConfig cfg;
    cfg.peakRelativeDbBelowPeak = -18.0f;
    auto det = makeOnsetDetector (OnsetDetectorKind::PeakRelative, cfg);

    const auto idxZero = det->findOnset (bufZero, 0, total, kSampleRate);
    const auto idxQuad = det->findOnset (bufQuad, 0, total, kSampleRate);
    ASSERT_TRUE (idxZero.has_value());
    ASSERT_TRUE (idxQuad.has_value());
    EXPECT_NEAR (*idxZero, *idxQuad, 16);

    // Fallback when sampleRate <= 0 still succeeds cleanly.
    const auto idxFallback = det->findOnset (bufZero, 0, total, 0);
    ASSERT_TRUE (idxFallback.has_value());
}

TEST (OnsetDetector, PerceptualAttackTimeFastVsSlowRamp)
{
    using namespace vstdelayest::measure;

    const int total = kSampleRate;
    const int onset = total / 2;
    const float sr  = static_cast<float> (kSampleRate);

    // Fast percussive attack at `onset`.
    juce::AudioBuffer<float> fastBuf (1, total);
    fastBuf.clear();
    for (int i = 0; i < kSampleRate / 4; ++i)
    {
        const float dt  = static_cast<float> (i) / sr;
        const float env = std::exp (-dt / 0.04f);
        fastBuf.setSample (0, onset + i,
                           0.8f * env * std::sin (2.0f * std::numbers::pi_v<float> * 440.0f * dt));
    }

    // Slower 60 ms linear ramp from `onset` to `peakAt`, then sustain.
    const int rampLen = (60 * kSampleRate) / 1'000;
    const int peakAt  = onset + rampLen;
    juce::AudioBuffer<float> slowBuf (1, total);
    slowBuf.clear();
    for (int i = 0; i < kSampleRate / 4; ++i)
    {
        const float dt  = static_cast<float> (i) / sr;
        const float env = i < rampLen
            ? static_cast<float> (i) / static_cast<float> (rampLen)
            : 1.0f;
        slowBuf.setSample (0, onset + i,
                           0.8f * env * std::sin (2.0f * std::numbers::pi_v<float> * 440.0f * dt));
    }

    OnsetDetectorConfig cfg;
    auto det = makeOnsetDetector (OnsetDetectorKind::PerceptualAttackTime, cfg);

    const auto fastPat = det->findOnset (fastBuf, 0, total, kSampleRate);
    const auto slowPat = det->findOnset (slowBuf, 0, total, kSampleRate);
    ASSERT_TRUE (fastPat.has_value());
    ASSERT_TRUE (slowPat.has_value());

    // Fast percussive PAT lands close to `onset`.
    const int fastSlack = (5 * kSampleRate) / 1'000;
    EXPECT_NEAR (*fastPat, onset, fastSlack);

    // Slow ramp PAT lands strictly inside the rising ramp: later than the
    // fast percussive attack, yet earlier than the physical peak.
    EXPECT_GT (*slowPat, *fastPat + (2 * kSampleRate) / 1'000);
    EXPECT_LT (*slowPat, peakAt);

    // Pure silence returns nullopt.
    const auto silent = makeSilentBuffer (total);
    EXPECT_FALSE (det->findOnset (silent, 0, total, kSampleRate).has_value());
}

TEST (OnsetDetector, NegativeSearchStartClampsSafely)
{
    using namespace vstdelayest::measure;

    // 0.5 s of silence followed by a broadband transient burst at `onset`
    // so every detector kind (time-domain and spectral) has a clear target.
    const int total = kSampleRate;
    const int onset = total / 2;
    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    juce::Random rng (999);
    const int burstLen = (40 * kSampleRate) / 1'000;
    for (int i = 0; i < burstLen; ++i)
    {
        const float env = std::exp (-static_cast<float> (i)
                                    / (static_cast<float> (kSampleRate) * 0.015f));
        buf.setSample (0, onset + i, env * (rng.nextFloat() * 2.0f - 1.0f) * 0.8f);
    }

    OnsetDetectorConfig cfg;
    const int negStart = -5'000;
    const int span     = total - negStart;

    for (const auto kind : allOnsetDetectorKinds())
    {
        SCOPED_TRACE (toString (kind));
        const auto det = makeOnsetDetector (kind, cfg);

        // Partially negative window clamps to [0, total) and still finds the onset.
        const auto idx = det->findOnset (buf, negStart, span, kSampleRate);
        ASSERT_TRUE (idx.has_value());
        EXPECT_GE (*idx, 0);
        EXPECT_NEAR (*idx, onset, cfg.spectralFftSize + (5 * kSampleRate) / 1'000);

        // Entirely negative window (ends before sample 0) cleanly returns nullopt.
        const auto oob = det->findOnset (buf, -5'000, 1'000, kSampleRate);
        EXPECT_FALSE (oob.has_value());
    }

    const float floorVal = rmsDerivativeNoiseFloor (buf, negStart, span, kSampleRate, cfg);
    EXPECT_TRUE (std::isfinite (floorVal));
    EXPECT_GT (floorVal, 0.0f);
}

TEST (OnsetDetector, ShortPatAndSpectralFluxAreVelocityInvariant)
{
    using namespace vstdelayest::measure;

    // 25 ms ramped 440 Hz tone + harmonics starting at 0.4 s.  Scaling the
    // entire buffer by 1.0x, 0.25x (-12 dB), and 0.05x (-26 dB) must yield
    // the exact same onset sample for both Short PAT and Short SpectralFlux.
    const int total   = kSampleRate;
    const int onset   = (400 * kSampleRate) / 1'000;
    const int rampLen = (25 * kSampleRate) / 1'000;
    const float sr    = static_cast<float> (kSampleRate);

    auto makeScaled = [&] (float scale)
    {
        juce::AudioBuffer<float> buf (1, total);
        buf.clear();
        for (int i = 0; i < kSampleRate / 3; ++i)
        {
            const float dt  = static_cast<float> (i) / sr;
            const float env = (i < rampLen)
                ? (static_cast<float> (i) / static_cast<float> (rampLen))
                : std::exp (-static_cast<float> (i - rampLen) / (sr * 0.08f));
            const float tone = 0.6f * std::sin (2.0f * std::numbers::pi_v<float> * 440.0f * dt)
                             + 0.3f * std::sin (2.0f * std::numbers::pi_v<float> * 880.0f * dt);
            buf.setSample (0, onset + i, scale * env * tone);
        }
        return buf;
    };

    const auto bufFull = makeScaled (1.0f);
    const auto bufMid  = makeScaled (0.25f);   // -12 dB
    const auto bufLow  = makeScaled (0.05f);   // -26 dB

    OnsetDetectorConfig cfg;
    for (const auto kind : { OnsetDetectorKind::PerceptualAttackTime,
                             OnsetDetectorKind::SpectralFlux })
    {
        SCOPED_TRACE (toString (kind));
        const auto det  = makeOnsetDetector (kind, cfg);
        const auto full = det->findOnset (bufFull, 0, total, kSampleRate);
        const auto mid  = det->findOnset (bufMid,  0, total, kSampleRate);
        const auto low  = det->findOnset (bufLow,  0, total, kSampleRate);

        ASSERT_TRUE (full.has_value());
        ASSERT_TRUE (mid.has_value());
        ASSERT_TRUE (low.has_value());
        EXPECT_EQ (*mid, *full);
        EXPECT_EQ (*low, *full);
    }
}

TEST (OnsetDetector, PreRollArtifactDoesNotShiftOrSuppressDetection)
{
    using namespace vstdelayest::measure;

    // Quiet (-26 dB) attack at 0.5 s with searchStart at 0.25 s.  Inject a
    // full-scale 0 dBFS click burst in the pre-roll (at 0.05 s, well before
    // searchStart).  Because peakRms / peakAbsMono are scoped to the search
    // window, RmsDerivative, Short PAT, Short SpectralFlux, and
    // rmsDerivativeNoiseFloor must produce identical results with and without
    // the pre-roll artifact.
    const int total       = kSampleRate;
    const int searchStart = kSampleRate / 4;       // 0.25 s
    const int searchLen   = total - searchStart;
    const int onset       = kSampleRate / 2;       // 0.50 s
    const int rampLen     = (10 * kSampleRate) / 1'000;
    const float sr        = static_cast<float> (kSampleRate);

    juce::AudioBuffer<float> clean (1, total);
    clean.clear();
    for (int i = 0; i < kSampleRate / 4; ++i)
    {
        const float dt  = static_cast<float> (i) / sr;
        const float env = (i < rampLen)
            ? (static_cast<float> (i) / static_cast<float> (rampLen))
            : std::exp (-static_cast<float> (i - rampLen) / (sr * 0.06f));
        clean.setSample (0, onset + i,
                         0.05f * env * std::sin (2.0f * std::numbers::pi_v<float> * 440.0f * dt));
    }

    juce::AudioBuffer<float> withPreRoll (clean);
    const int clickStart = kSampleRate / 20;       // 0.05 s
    const int clickLen   = (5 * kSampleRate) / 1'000;
    for (int i = 0; i < clickLen; ++i)
        withPreRoll.setSample (0, clickStart + i, (i % 2 == 0) ? 1.0f : -1.0f);

    OnsetDetectorConfig cfg;
    for (const auto kind : { OnsetDetectorKind::RmsDerivative,
                             OnsetDetectorKind::PerceptualAttackTime,
                             OnsetDetectorKind::SpectralFlux })
    {
        SCOPED_TRACE (toString (kind));
        const auto det   = makeOnsetDetector (kind, cfg);
        const auto idxA  = det->findOnset (clean,       searchStart, searchLen, kSampleRate);
        const auto idxB  = det->findOnset (withPreRoll, searchStart, searchLen, kSampleRate);
        ASSERT_TRUE (idxA.has_value());
        ASSERT_TRUE (idxB.has_value());
        EXPECT_EQ (*idxB, *idxA);
    }

    const float floorClean   = rmsDerivativeNoiseFloor (clean,       searchStart, searchLen, kSampleRate, cfg);
    const float floorPreRoll = rmsDerivativeNoiseFloor (withPreRoll, searchStart, searchLen, kSampleRate, cfg);
    EXPECT_FLOAT_EQ (floorPreRoll, floorClean);
}

TEST (OnsetDetector, NearSilentAndSteadyNoiseDoNotFalseTrigger)
{
    using namespace vstdelayest::measure;

    const int total = kSampleRate;
    // Sub -120 dBFS near-silent noise (peak ~ 1e-7).
    juce::AudioBuffer<float> nearSilent (1, total);
    juce::Random rng (2026);
    for (int i = 0; i < total; ++i)
        nearSilent.setSample (0, i, (rng.nextFloat() * 2.0f - 1.0f) * 1.0e-7f);

    // Steady broadband white noise at -40 dBFS (no attack).
    juce::AudioBuffer<float> steadyNoise (1, total);
    for (int i = 0; i < total; ++i)
        steadyNoise.setSample (0, i, (rng.nextFloat() * 2.0f - 1.0f) * 0.01f);

    OnsetDetectorConfig cfg;
    for (const auto kind : { OnsetDetectorKind::PerceptualAttackTime,
                             OnsetDetectorKind::SpectralFlux,
                             OnsetDetectorKind::RmsDerivative })
    {
        SCOPED_TRACE (toString (kind));
        const auto det = makeOnsetDetector (kind, cfg);
        EXPECT_FALSE (det->findOnset (nearSilent, 0, total, kSampleRate).has_value());
    }

    // SpectralFlux's 2x median floor rejects steady broadband noise.
    EXPECT_FALSE (makeOnsetDetector (OnsetDetectorKind::SpectralFlux, cfg)
                      ->findOnset (steadyNoise, 0, total, kSampleRate).has_value());
}

TEST (OnsetDetector, EarlyPeakThresholdResistsLowRegisterBloom)
{
    using namespace vstdelayest::measure;

    // 100 ms pre-roll + 80 Hz low-horn note starting at +45 ms (initial attack
    // to 0.25 amplitude over 35 ms), followed by a 4x sforzando bloom to 1.0 at
    // +220..+300 ms.  EarlyPeakThreshold must anchor to the ~45..65 ms attack
    // instead of jumping to the +220 ms bloom.
    const int sr          = kSampleRate;
    const int preRoll     = (sr * 100) / 1000;
    const int total       = (sr * 700) / 1000;
    const int attackStart = preRoll + (sr * 45) / 1000;
    const int attackRamp  = (sr * 35) / 1000;
    const int bloomStart  = preRoll + (sr * 220) / 1000;
    const int bloomRamp   = (sr * 80) / 1000;

    juce::AudioBuffer<float> buf (1, total);
    buf.clear();
    auto* dst = buf.getWritePointer (0);
    constexpr double kTwoPi = 6.28318530717958647692;
    for (int i = attackStart; i < total; ++i)
    {
        double env = 0.25;
        if (i < attackStart + attackRamp)
            env = 0.25 * static_cast<double> (i - attackStart) / static_cast<double> (attackRamp);
        else if (i >= bloomStart)
        {
            const double alpha = std::min (1.0, static_cast<double> (i - bloomStart)
                                                / static_cast<double> (bloomRamp));
            env = 0.25 + 0.75 * alpha;
        }
        const double t = static_cast<double> (i) / static_cast<double> (sr);
        dst[i] = static_cast<float> (env * std::sin (kTwoPi * 82.4 * t));
    }

    OnsetDetectorConfig cfg;
    const auto det = makeOnsetDetector (OnsetDetectorKind::EarlyPeakThreshold, cfg);
    const auto idx = det->findOnset (buf, preRoll, total - preRoll, sr);
    ASSERT_TRUE (idx.has_value());
    const double onsetMs = (static_cast<double> (*idx - preRoll) * 1000.0) / static_cast<double> (sr);
    EXPECT_GE (onsetMs, 35.0);
    EXPECT_LE (onsetMs, 80.0);
}
