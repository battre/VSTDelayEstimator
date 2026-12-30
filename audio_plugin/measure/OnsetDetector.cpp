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
#include "OnsetDetector.h"
#include "SustainOnsetDetector.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <juce_dsp/juce_dsp.h>

#include "Features.h"
#include "SampleConv.h"
#include "../app/Utf8.h"

namespace vstdelayest::measure
{

namespace
{

/** Clamp a `[start, start+length)` search window to `[0, totalSamples)`.
 *  Returns `{0, 0}` when the window is empty or entirely out of range. */
struct ClampedRange
{
    int start  { 0 };
    int length { 0 };
};

ClampedRange clampSearchRange (int start, int length, int totalSamples) noexcept
{
    if (totalSamples <= 0 || length <= 0 || start >= totalSamples)
        return {};
    if (start < 0)
    {
        length += start;
        start   = 0;
    }
    if (length <= 0)
        return {};
    length = std::min (length, totalSamples - start);
    return { start, length };
}

/** Fold a multi-channel buffer's `[start, start+length)` window into a
 *  fresh mono buffer with 1/N averaging.  Returns an empty buffer if the
 *  window is out of range. */
juce::AudioBuffer<float> foldToMono (const juce::AudioBuffer<float>& buf,
                                      int start, int length)
{
    juce::AudioBuffer<float> out;
    if (buf.getNumChannels() <= 0)
        return out;
    const auto range = clampSearchRange (start, length, buf.getNumSamples());
    if (range.length <= 0)
        return out;
    out.setSize (1, range.length);
    out.clear();
    const float gain = 1.0f / static_cast<float> (buf.getNumChannels());
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        out.addFrom (0, 0, buf, ch, range.start, range.length, gain);
    return out;
}

/** Peak absolute amplitude in a mono buffer, or 0 when empty. */
float peakAbsMono (const juce::AudioBuffer<float>& mono) noexcept
{
    if (mono.getNumChannels() <= 0 || mono.getNumSamples() <= 0)
        return 0.0f;
    const auto* x = mono.getReadPointer (0);
    const int n = mono.getNumSamples();
    float peak = 0.0f;
    for (int i = 0; i < n; ++i)
        peak = std::max (peak, std::abs (x[i]));
    return peak;
}

/** Map a legacy rise-factor knob (range [1.1, 10.0], default ~2.0–2.5) to a
 *  peak-fraction threshold in [0.05, 0.95].  Higher factor → higher threshold
 *  (stricter, fires closer to the novelty peak), preserving the UI slider's
 *  "lower for soft transients, raise for noisy materials" semantics. */
float riseFactorToPeakFraction (double riseFactor) noexcept
{
    const double clamped = std::max (1.05, riseFactor);
    const double frac    = std::clamp (1.0 - 1.0 / clamped, 0.05, 0.95);
    return static_cast<float> (frac);
}

// ── AbsoluteThresholdOnsetDetector ──────────────────────────────────────────

class AbsoluteThresholdOnsetDetector final : public OnsetDetector
{
public:
    explicit AbsoluteThresholdOnsetDetector (float dbfs) : threshold (dbfs) {}

    std::optional<int> findOnset (const juce::AudioBuffer<float>& buf,
                                    int searchStart, int searchLength,
                                    int sampleRate) const override
    {
        const auto range = clampSearchRange (searchStart, searchLength, buf.getNumSamples());
        if (range.length <= 0 || sampleRate < 4)
            return std::nullopt;
        // Compare a 3 ms RMS window (1 ms hop) against the threshold instead
        // of individual sample magnitudes.  Same window the inspector's
        // hover box uses for its "RMS: -X dBFS" readout, so the user's
        // threshold value matches what they see on the plot — and a single
        // noise spike won't trip the detector by itself.
        constexpr int kWindowMs = 3;
        constexpr int kHopMs    = 1;
        const int windowSamples = std::max (1, msToSamples (kWindowMs, sampleRate));
        const int hopSamples    = std::max (1, msToSamples (kHopMs,    sampleRate));
        const int lastStart     = range.start + range.length - windowSamples;
        if (lastStart < range.start)
            return std::nullopt;

        // Fold to mono with the same recipe the inspector's RMS envelope
        // uses (`computeRmsEnvelope`): average the channels per sample then
        // RMS on the result.  features::rms uses a different averaging
        // formula (mean-of-squares across all channels), which for stereo
        // signals leaning toward one side can disagree with the hover-box
        // reading by several dB.  Folding inline keeps the two views in
        // sync without changing features::rms's behaviour for callers that
        // depend on it.
        const int n = buf.getNumSamples();
        juce::AudioBuffer<float> mono (1, n);
        mono.clear();
        const int channels = std::max (1, buf.getNumChannels());
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
            mono.addFrom (0, 0, buf, ch, 0, n, 1.0f / static_cast<float> (channels));

        const float thresholdLin = features::dbfsToLinear (threshold);
        for (int s = range.start; s <= lastStart; s += hopSamples)
            if (features::rms (mono, s, windowSamples) >= thresholdLin)
                return s + windowSamples / 2;   // centre of window
        return std::nullopt;
    }
    const char* name() const noexcept override { return toString (OnsetDetectorKind::AbsoluteThreshold); }
private:
    float threshold;
};

// ── PeakRelativeOnsetDetector ───────────────────────────────────────────────

class PeakRelativeOnsetDetector final : public OnsetDetector
{
public:
    explicit PeakRelativeOnsetDetector (float dbBelowPeak)
        : dbBelow (dbBelowPeak) {}

    std::optional<int> findOnset (const juce::AudioBuffer<float>& buf,
                                    int searchStart, int searchLength,
                                    int sampleRate) const override
    {
        if (buf.getNumChannels() <= 0)
            return std::nullopt;
        const auto range = clampSearchRange (searchStart, searchLength, buf.getNumSamples());
        if (range.length <= 0)
            return std::nullopt;

        const auto mono = foldToMono (buf, range.start, range.length);
        const int n = mono.getNumSamples();
        if (n <= 0)
            return std::nullopt;

        // Compute peak and -N dB crossing on a short 1 ms RMS envelope
        // (window-centre aligned, mono-folded) instead of raw |x| so
        // phase and round-robin waveform jitter are eliminated.  Fall back
        // to a 1-sample window if sampleRate <= 0.
        const int rawWindow     = sampleRate > 0 ? std::max (1, msToSamples (1, sampleRate)) : 1;
        const int windowSamples = std::min (rawWindow, n);
        const int numWindows    = n - windowSamples + 1;
        if (numWindows <= 0)
            return std::nullopt;

        const auto* x = mono.getReadPointer (0);
        std::vector<float> env (static_cast<std::size_t> (numWindows), 0.0f);
        double sumSq = 0.0;
        for (int i = 0; i < windowSamples; ++i)
        {
            const double v = static_cast<double> (x[i]);
            sumSq += v * v;
        }
        const double invW = 1.0 / static_cast<double> (windowSamples);
        env[0] = static_cast<float> (std::sqrt (std::max (0.0, sumSq * invW)));
        for (int s = 1; s < numWindows; ++s)
        {
            const double leaving  = static_cast<double> (x[s - 1]);
            const double entering = static_cast<double> (x[s + windowSamples - 1]);
            sumSq += entering * entering - leaving * leaving;
            env[static_cast<std::size_t> (s)] =
                static_cast<float> (std::sqrt (std::max (0.0, sumSq * invW)));
        }

        std::size_t peakWin = 0;
        float peakRms = 0.0f;
        for (std::size_t s = 0; s < env.size(); ++s)
        {
            if (env[s] > peakRms)
            {
                peakRms = env[s];
                peakWin = s;
            }
        }
        if (peakRms <= 0.0f)
            return std::nullopt;

        const float threshold = peakRms * features::dbfsToLinear (dbBelow);
        // Scan forward from the start of the search window up to the peak
        // window and return the centre of the first 1 ms RMS window that
        // reaches `threshold`.
        for (std::size_t s = 0; s <= peakWin; ++s)
            if (env[s] >= threshold)
                return range.start + static_cast<int> (s) + windowSamples / 2;
        return range.start + static_cast<int> (peakWin) + windowSamples / 2;
    }
    const char* name() const noexcept override { return toString (OnsetDetectorKind::PeakRelative); }
private:
    float dbBelow;
};

// ── RmsDerivativeOnsetDetector ──────────────────────────────────────────────

class RmsDerivativeOnsetDetector final : public OnsetDetector
{
public:
    RmsDerivativeOnsetDetector (int windowMs, int hopMs, double dtPeakFraction,
                                  double peakFloorDb)
        : windowMsParam (windowMs), hopMsParam (hopMs),
          dtPeakFrac (dtPeakFraction),
          peakFloorDbParam (peakFloorDb) {}

    std::optional<int> findOnset (const juce::AudioBuffer<float>& buf,
                                    int searchStart, int searchLength,
                                    int sampleRate) const override
    {
        const auto range = clampSearchRange (searchStart, searchLength, buf.getNumSamples());
        if (range.length <= 0 || sampleRate < 4)
            return std::nullopt;
        const int windowSamples = std::max (1, msToSamples (windowMsParam, sampleRate));
        const int hopSamples    = std::max (1, msToSamples (hopMsParam,    sampleRate));
        const int lastStart     = range.start + range.length - windowSamples;
        if (lastStart < range.start)
            return std::nullopt;

        // Fold to mono with the same recipe the inspector's RMS envelope
        // uses so the detector and the hover-box RMS readout always agree
        // (features::rms's mean-of-squares-across-channels disagrees for
        // off-centre stereo signals).  Also report the WINDOW CENTRE
        // instead of its start so the returned time matches where the
        // plot draws each RMS value.
        const int n = buf.getNumSamples();
        juce::AudioBuffer<float> mono (1, n);
        mono.clear();
        const int channels = std::max (1, buf.getNumChannels());
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
            mono.addFrom (0, 0, buf, ch, 0, n, 1.0f / static_cast<float> (channels));

        // The detector needs two pieces of context:
        //  - `kRatioFloor` keeps the ratio test well-defined when the
        //    previous hop is silent — otherwise "nothing → anything"
        //    yields infinite ratio.
        //  - `noiseFloor` is an *adaptive* gate that scales with the
        //    cell's actual level.  Static dBFS gates don't work: low
        //    velocities on a piano patch can peak at −60 dBFS, while
        //    velocity 127 peaks at 0 dBFS.  The same threshold can't
        //    serve both.
        //
        // VST samplers produce true digital silence before note-on, so
        // there's no "room noise" to measure pre-attack.  The cell's
        // levels have to come from the audio itself.  Compute the
        // baseline two ways:
        //   (a) `peakFloor` = 1 % of the cell's peak RMS.  Always
        //       available, scales naturally with velocity.
        //   (b) `calibMin`  = the smallest RMS over the first few hops
        //       post-note-on.  Patches that schedule a brief silence
        //       before the actual sample fires give a true zero here;
        //       patches with audible pre-attack ambience (breath noise,
        //       sustained body resonance baked into the sample) give a
        //       low but non-zero value.
        //
        // Combine: take the max of `peakFloor` and `calibMin * 4` so
        // ambient material above peakFloor lifts the gate accordingly,
        // but a quiet calibration window can't pull it below 1 % of
        // peak.  We discard the calibration entirely if it looks like
        // it captured the attack itself — the user explicitly warned
        // some patches start immediately — by checking whether
        // `calibMin` is already a substantial fraction of the peak.
        constexpr float kRatioFloor      = 1.0e-6f;
        constexpr int   kCalibHops       = 3;       // ~3 ms window
        constexpr float kCalibMaxFrac    = 0.05f;   // calibration is meaningful only below this
        constexpr float kCalibHeadroom   = 4.0f;    // +12 dB above calibration
        // dB-below-peak → linear fraction.
        const float peakFloorFrac = features::dbfsToLinear (
            static_cast<float> (peakFloorDbParam));

        // Pre-compute the RMS envelope across the search region, scoping both
        // `peakRms` and `calibMin` strictly to `[range.start, lastStart]` so
        // any loud pre-roll click or prefix artifact before `searchStart`
        // cannot inflate `peakRms` and suppress detection.
        std::vector<std::pair<int, float>> rmsHist;
        rmsHist.reserve (static_cast<std::size_t> ((lastStart - range.start) / hopSamples + 2));
        float peakRms = 0.0f;
        for (int s = range.start; s <= lastStart; s += hopSamples)
        {
            const float r = features::rms (mono, s, windowSamples);
            peakRms = std::max (peakRms, r);
            rmsHist.emplace_back (s, r);
        }

        if (rmsHist.size() < 2)
            return std::nullopt;

        float calibMin = rmsHist[0].second;
        const std::size_t calibEnd = std::min (static_cast<std::size_t> (kCalibHops), rmsHist.size());
        for (std::size_t h = 1; h < calibEnd; ++h)
            calibMin = std::min (calibMin, rmsHist[h].second);

        const float peakFloor = peakRms * peakFloorFrac;
        const bool  calibOk   = calibMin < peakRms * kCalibMaxFrac;
        const float noiseFloor = std::max ({
            kRatioFloor,
            peakFloor,
            calibOk ? calibMin * kCalibHeadroom : 0.0f
        });

        // Compute the half-wave rectified d/dt.  The old adjacent-hop ratio
        // test was a binary cliff: once we got a hair above the noise floor,
        // ANY rise produced ratio > 2 and the detector fired on the first
        // non-silent hop.  Looking at the d/dt across the whole region instead
        // lets us set the threshold as a fraction of its peak — which scales
        // with the attack's prominence rather than with where the noise floor
        // happens to sit.  Bello/Dixon-style peak-picking on an onset
        // detection function.

        std::vector<float> dt (rmsHist.size(), 0.0f);
        float peakDt = 0.0f;
        for (std::size_t i = 1; i < rmsHist.size(); ++i)
        {
            dt[i]  = std::max (0.0f, rmsHist[i].second - rmsHist[i - 1].second);
            peakDt = std::max (peakDt, dt[i]);
        }
        if (peakDt <= 0.0f)
            return std::nullopt;

        const float dtThreshold = peakDt * static_cast<float> (std::clamp (dtPeakFrac, 0.01, 1.0));

        for (std::size_t i = 1; i < rmsHist.size(); ++i)
            if (dt[i] >= dtThreshold && rmsHist[i].second > noiseFloor)
                return rmsHist[i].first + windowSamples / 2;
        return std::nullopt;
    }
    const char* name() const noexcept override { return toString (OnsetDetectorKind::RmsDerivative); }
private:
    int    windowMsParam;
    int    hopMsParam;
    double dtPeakFrac;
    double peakFloorDbParam;
};

// ── HighPassRmsDerivativeOnsetDetector ──────────────────────────────────────
//
// Same algorithm as RmsDerivative but on a high-pass-filtered copy of
// the signal.  Low-pitched short articulations (kick, bass pizz, low
// piano) have first-cycle periods long enough that amplitude-based
// detection lags significantly.  Pre-filtering past ~200 Hz strips that
// low energy so the derivative locks onto the actual attack noise /
// onset partials, which arrive earlier in time.

class HighPassRmsDerivativeOnsetDetector final : public OnsetDetector
{
public:
    HighPassRmsDerivativeOnsetDetector (double cutoffHz,
                                          int windowMs,
                                          int hopMs,
                                          double dtPeakFraction,
                                          double peakFloorDb)
        : cutoff (cutoffHz),
          windowMsParam (windowMs),
          hopMsParam (hopMs),
          dtPeakFrac (dtPeakFraction),
          peakFloorDbParam (peakFloorDb) {}

    std::optional<int> findOnset (const juce::AudioBuffer<float>& buf,
                                    int searchStart, int searchLength,
                                    int sampleRate) const override
    {
        const auto range = clampSearchRange (searchStart, searchLength, buf.getNumSamples());
        if (range.length <= 0 || sampleRate < 4)
            return std::nullopt;

        // Zero-phase (forward + backward) 2nd-order Butterworth high-pass
        // filter per channel: 24 dB/oct rolloff with exact zero group delay
        // so the filter itself never shifts the detected onset in time.
        const int totalSamples = buf.getNumSamples();
        if (totalSamples <= 0 || buf.getNumChannels() <= 0)
            return std::nullopt;

        const double fs    = static_cast<double> (sampleRate);
        const double fc    = std::clamp (cutoff, 1.0, 0.49 * fs);
        const double omega = juce::MathConstants<double>::twoPi * fc / fs;
        const double cosW  = std::cos (omega);
        const double sinW  = std::sin (omega);
        const double q     = std::numbers::sqrt2 * 0.5;   // 2nd-order Butterworth
        const double alpha = sinW / (2.0 * q);
        const double a0    = 1.0 + alpha;
        const double b0    =  ((1.0 + cosW) * 0.5) / a0;
        const double b1    = -(1.0 + cosW)         / a0;
        const double b2    =  ((1.0 + cosW) * 0.5) / a0;
        const double a1    = (-2.0 * cosW)         / a0;
        const double a2    = (1.0 - alpha)         / a0;

        juce::AudioBuffer<float> filtered (buf.getNumChannels(), totalSamples);
        std::vector<double> forward (static_cast<std::size_t> (totalSamples), 0.0);
        for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        {
            const auto* in  = buf.getReadPointer (ch);
            auto*       out = filtered.getWritePointer (ch);

            // Forward pass (Direct Form II Transposed)
            double z1 = 0.0;
            double z2 = 0.0;
            for (int i = 0; i < totalSamples; ++i)
            {
                const double x = static_cast<double> (in[i]);
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                forward[static_cast<std::size_t> (i)] = y;
            }

            // Backward pass (cancels phase distortion & group delay)
            z1 = 0.0;
            z2 = 0.0;
            for (int i = totalSamples - 1; i >= 0; --i)
            {
                const double x = forward[static_cast<std::size_t> (i)];
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                out[i] = static_cast<float> (y);
            }
        }

        // Reuse the RMS-derivative detector on the filtered buffer.
        const OnsetDetectorConfig inner {
            OnsetDetectorKind::RmsDerivative,
            /*absoluteDbfs*/ 0.0f, /*peakRelativeDbBelowPeak*/ 0.0f,
            windowMsParam, hopMsParam,
            /*rmsRiseRatio*/ 2.0,
            peakFloorDbParam,
            dtPeakFrac,
            /*spectralFftSize*/ 0, /*spectralHopSize*/ 0,
            /*spectralFluxRiseFactor*/ 0.0,
            /*hfcRiseFactor*/ 0.0,
            /*highPassCutoffHz*/ 0.0
        };
        const auto rms = makeOnsetDetector (OnsetDetectorKind::RmsDerivative, inner);
        return rms->findOnset (filtered, searchStart, searchLength, sampleRate);
    }
    const char* name() const noexcept override { return toString (OnsetDetectorKind::HighPassRmsDerivative); }
private:
    double cutoff;
    int    windowMsParam;
    int    hopMsParam;
    double dtPeakFrac;
    double peakFloorDbParam;
};

// ── HighFrequencyContentOnsetDetector ───────────────────────────────────────
//
// Bello/Masri-style HFC = Σ k·|X[k,n]|² over an STFT frame, weighting
// upper bins more heavily.  Onsets in percussive / plucked / brass
// "p" sounds have a burst of high-frequency energy ahead of the
// fundamental settling — HFC catches that earlier than spectral flux
// for transient-heavy sounds.

class HighFrequencyContentOnsetDetector final : public OnsetDetector
{
public:
    HighFrequencyContentOnsetDetector (int fftSize, int hopSize, double riseFactor)
        : fftOrder (juce::roundToInt (std::log2 (std::max (16, fftSize)))),
          hop      (std::max (1, hopSize)),
          factor   (riseFactor) {}

    std::optional<int> findOnset (const juce::AudioBuffer<float>& buf,
                                    int searchStart, int searchLength,
                                    int /*sampleRate*/) const override
    {
        const int fftSize = 1 << fftOrder;
        const auto range = clampSearchRange (searchStart, searchLength, buf.getNumSamples());
        if (range.length < fftSize)
            return std::nullopt;

        const auto mono = foldToMono (buf, range.start, range.length);
        if (mono.getNumSamples() < fftSize)
            return std::nullopt;
        if (peakAbsMono (mono) < 1.0e-6f)
            return std::nullopt;

        juce::dsp::FFT fft (fftOrder);
        std::vector<float> work (static_cast<std::size_t> (fftSize) * 2u, 0.0f);
        std::vector<float> hfc;
        hfc.reserve (static_cast<std::size_t> ((mono.getNumSamples() - fftSize) / hop + 1));

        const auto* x = mono.getReadPointer (0);
        for (int start = 0; start + fftSize <= mono.getNumSamples(); start += hop)
        {
            for (int n = 0; n < fftSize; ++n)
            {
                const float w = 0.5f
                    - 0.5f * std::cos (juce::MathConstants<float>::twoPi
                                              * static_cast<float> (n)
                                              / static_cast<float> (fftSize - 1));
                work[static_cast<std::size_t> (n)] = x[start + n] * w;
            }
            std::fill (work.begin() + fftSize, work.end(), 0.0f);
            fft.performRealOnlyForwardTransform (work.data());

            double sum = 0.0;
            for (int k = 1; k < fftSize / 2; ++k)
            {
                const float re = work[static_cast<std::size_t> (2 * k)];
                const float im = work[static_cast<std::size_t> (2 * k + 1)];
                sum += static_cast<double> (k) * (static_cast<double> (re) * re
                                                  + static_cast<double> (im) * im);
            }
            hfc.push_back (static_cast<float> (sum));
        }

        if (hfc.empty())
            return std::nullopt;

        const float peakHfc = *std::max_element (hfc.begin(), hfc.end());
        constexpr float kMinPeakHfc = 1.0e-9f;
        if (peakHfc < kMinPeakHfc)
            return std::nullopt;

        // Peak-fraction thresholding across the search region: works cleanly
        // after true digital silence (where a running mean is 0) and ignores
        // tiny pre-attack noise because HFC scales quadratically with level.
        const float frac      = riseFactorToPeakFraction (factor);
        const float threshold = std::max (kMinPeakHfc, peakHfc * frac);
        for (std::size_t i = 0; i < hfc.size(); ++i)
        {
            // Report the centre of the firing FFT frame: the inspector
            // draws each STFT value at start + fftSize/2, and the user
            // expects the detector marker to land where the rise is
            // visually — not half a window earlier.
            if (hfc[i] >= threshold)
                return range.start + static_cast<int> (i) * hop + fftSize / 2;
        }
        return std::nullopt;
    }
    const char* name() const noexcept override { return toString (OnsetDetectorKind::HighFrequencyContent); }
private:
    int    fftOrder;
    int    hop;
    double factor;
};

// ── SpectralFluxOnsetDetector ───────────────────────────────────────────────

class SpectralFluxOnsetDetector final : public OnsetDetector
{
public:
    SpectralFluxOnsetDetector (int fftSize, int hopSize, double riseFactor)
        : fftOrder (juce::roundToInt (std::log2 (std::max (16, fftSize)))),
          hop      (std::max (1, hopSize)),
          factor   (riseFactor) {}

    std::optional<int> findOnset (const juce::AudioBuffer<float>& buf,
                                    int searchStart, int searchLength,
                                    int /*sampleRate*/) const override
    {
        const int fftSize = 1 << fftOrder;
        const auto range = clampSearchRange (searchStart, searchLength, buf.getNumSamples());
        if (range.length < fftSize)
            return std::nullopt;

        const auto mono = foldToMono (buf, range.start, range.length);
        if (mono.getNumSamples() < fftSize)
            return std::nullopt;
        const float peakAmp = peakAbsMono (mono);
        if (peakAmp < 1.0e-6f)
            return std::nullopt;
        // Normalise by peak absolute amplitude in the search window before
        // log1p compression so quiet velocities (e.g. -26 dB) and loud ones
        // (0 dB) receive identical nonlinear compression and onset timing.
        const float invPeak = 1.0f / peakAmp;

        const int numBins = fftSize / 2;
        juce::dsp::FFT fft (fftOrder);
        std::vector<float> work (static_cast<std::size_t> (fftSize) * 2u, 0.0f);
        std::vector<float> prevLogMag (static_cast<std::size_t> (numBins), 0.0f);
        std::vector<float> curLogMag  (static_cast<std::size_t> (numBins), 0.0f);
        std::vector<float> flux;
        flux.reserve (static_cast<std::size_t> ((mono.getNumSamples() - fftSize) / hop + 1));

        const auto* x = mono.getReadPointer (0);
        bool firstFrame = true;
        for (int start = 0; start + fftSize <= mono.getNumSamples(); start += hop)
        {
            // Hann window into the real half of the work buffer; the imag
            // half stays zero for the real-input transform.
            for (int n = 0; n < fftSize; ++n)
            {
                const float w = 0.5f
                    - 0.5f * std::cos (juce::MathConstants<float>::twoPi
                                              * static_cast<float> (n)
                                              / static_cast<float> (fftSize - 1));
                work[static_cast<std::size_t> (n)] = (x[start + n] * invPeak) * w;
            }
            std::fill (work.begin() + fftSize, work.end(), 0.0f);
            fft.performRealOnlyForwardTransform (work.data());

            // SuperFlux: coherent-gain-normalised, log-compressed magnitudes
            // Y[k, n] = log(1 + 100 * |X[k, n]| / (N/4)) followed by a 3-bin
            // frequency max-filter on the previous frame to suppress
            // vibrato-induced false positives.
            const float invCoherentGain = 4.0f / static_cast<float> (fftSize);
            for (int k = 0; k < numBins; ++k)
            {
                const float re  = work[static_cast<std::size_t> (2 * k)];
                const float im  = work[static_cast<std::size_t> (2 * k + 1)];
                const float mag = std::sqrt (re * re + im * im) * invCoherentGain;
                curLogMag[static_cast<std::size_t> (k)] = std::log1p (100.0f * mag);
            }

            float frameFlux = 0.0f;
            if (! firstFrame)
            {
                for (int k = 0; k < numBins; ++k)
                {
                    const auto kLo = static_cast<std::size_t> (std::max (0, k - 1));
                    const auto kC  = static_cast<std::size_t> (k);
                    const auto kHi = static_cast<std::size_t> (std::min (numBins - 1, k + 1));
                    const float prevMax = std::max ({ prevLogMag[kLo], prevLogMag[kC], prevLogMag[kHi] });
                    const float diff    = curLogMag[kC] - prevMax;
                    if (diff > 0.0f)
                        frameFlux += diff;
                }
            }
            flux.push_back (frameFlux);
            prevLogMag.swap (curLogMag);
            firstFrame = false;
        }

        if (flux.size() < 2)
            return std::nullopt;

        const float peakFlux = *std::max_element (flux.begin(), flux.end());
        constexpr float kMinPeakFlux = 1.0e-3f;
        if (peakFlux < kMinPeakFlux)
            return std::nullopt;

        // Median flux across frames [1, N) acts as an adaptive floor so
        // steady broadband noise (where peakFlux ≈ medianFlux) does not
        // falsely trigger, while attacks preceded by digital silence
        // (medianFlux == 0) fire cleanly at peakFlux * frac.
        std::vector<float> sortedFlux (flux.begin() + 1, flux.end());
        const auto mid = sortedFlux.begin()
                         + static_cast<std::ptrdiff_t> (sortedFlux.size() / 2);
        std::nth_element (sortedFlux.begin(), mid, sortedFlux.end());
        const float medianFlux = *mid;

        const float frac      = riseFactorToPeakFraction (factor);
        const float threshold = std::max ({ kMinPeakFlux, peakFlux * frac, medianFlux * 2.0f });

        for (std::size_t i = 1; i < flux.size(); ++i)
        {
            // Report the centre of the firing FFT frame; see HFC comment
            // — the inspector plots flux at start + fftSize/2.
            if (flux[i] >= threshold)
                return range.start + static_cast<int> (i) * hop + fftSize / 2;
        }
        return std::nullopt;
    }
    const char* name() const noexcept override { return toString (OnsetDetectorKind::SpectralFlux); }
private:
    int    fftOrder;
    int    hop;
    double factor;
};

// ── PerceptualAttackTimeOnsetDetector ───────────────────────────────────────
//
// Gordon (1987) Perceptual Attack Time: computes a short RMS envelope,
// applies Stevens' sone loudness power law L(t) = (rms(t) / peakRms)^0.6,
// isolates the rising attack region up to the peak RMS (gated by
// rmsPeakFloorDb), weights each hop by its squared positive loudness slope
// w(t) = max(0, L(t) - L(t-1))^2, and returns the weighted time centroid
// sum(t * w(t)) / sum(w(t)) as a sample index.

class PerceptualAttackTimeOnsetDetector final : public OnsetDetector
{
public:
    PerceptualAttackTimeOnsetDetector (int windowMs, int hopMs, double peakFloorDb)
        : windowMsParam    (windowMs),
          hopMsParam       (hopMs),
          peakFloorDbParam (peakFloorDb) {}

    std::optional<int> findOnset (const juce::AudioBuffer<float>& buf,
                                    int searchStart, int searchLength,
                                    int sampleRate) const override
    {
        const auto range = clampSearchRange (searchStart, searchLength, buf.getNumSamples());
        if (range.length <= 0 || sampleRate < 4)
            return std::nullopt;

        const auto mono = foldToMono (buf, range.start, range.length);
        const int n = mono.getNumSamples();
        const int windowSamples = std::max (1, msToSamples (windowMsParam, sampleRate));
        const int hopSamples    = std::max (1, msToSamples (hopMsParam,    sampleRate));
        if (n < windowSamples)
            return std::nullopt;

        const int numHops = (n - windowSamples) / hopSamples + 1;
        if (numHops < 2)
            return std::nullopt;

        std::vector<int>   centres;
        std::vector<float> rmsVals;
        centres.reserve (static_cast<std::size_t> (numHops));
        rmsVals.reserve (static_cast<std::size_t> (numHops));

        float peakRms = 0.0f;
        std::size_t peakIdx = 0;
        for (int s = 0; s + windowSamples <= n; s += hopSamples)
        {
            const float r = features::rms (mono, s, windowSamples);
            if (r > peakRms)
            {
                peakRms = r;
                peakIdx = rmsVals.size();
            }
            centres.push_back (range.start + s + windowSamples / 2);
            rmsVals.push_back (r);
        }

        constexpr float kMinRms = 1.0e-6f;
        if (peakRms < kMinRms)
            return std::nullopt;

        // Stop integrating once the attack reaches 90% of peakRms so flat
        // sustain-plateau cycle ripple (on unsmoothed 3 ms RMS windows) never
        // pulls the PAT centroid past the physical attack peak.
        const float ninetyPct = 0.90f * peakRms;
        std::size_t attackEndIdx = peakIdx;
        for (std::size_t i = 0; i <= peakIdx; ++i)
        {
            if (rmsVals[i] >= ninetyPct)
            {
                attackEndIdx = i;
                break;
            }
        }
        if (attackEndIdx == 0)
            return std::nullopt;

        const float floorLin = peakRms * features::dbfsToLinear (static_cast<float> (peakFloorDbParam));

        // Normalise RMS by peakRms (scoped to the search window) and apply
        // Stevens' sone power law (r^0.6), matching Sustain PerceptualAttackTime.
        const double invPeak = 1.0 / static_cast<double> (peakRms);
        std::vector<double> loudness (attackEndIdx + 1, 0.0);
        for (std::size_t i = 0; i <= attackEndIdx; ++i)
            loudness[i] = std::pow (std::max (0.0, static_cast<double> (rmsVals[i]) * invPeak), 0.6);

        double weightedSum = 0.0;
        double weightTotal = 0.0;
        for (std::size_t i = 1; i <= attackEndIdx; ++i)
        {
            if (rmsVals[i] < floorLin)
                continue;
            const double dL = std::max (0.0, loudness[i] - loudness[i - 1]);
            const double w  = dL * dL;
            weightedSum += static_cast<double> (centres[i]) * w;
            weightTotal += w;
        }

        if (weightTotal <= 0.0)
            return centres[peakIdx];

        return static_cast<int> (std::lround (weightedSum / weightTotal));
    }
    const char* name() const noexcept override { return toString (OnsetDetectorKind::PerceptualAttackTime); }
private:
    int    windowMsParam;
    int    hopMsParam;
    double peakFloorDbParam;
};

// ── EarlyPeakThresholdOnsetDetector ─────────────────────────────────────────

class EarlyPeakThresholdOnsetDetector final : public OnsetDetector
{
public:
    EarlyPeakThresholdOnsetDetector (float dbBelowIn, int earlyWinMsIn)
        : dbBelow (dbBelowIn), earlyWinMs (earlyWinMsIn) {}

    std::optional<int> findOnset (const juce::AudioBuffer<float>& buf,
                                    int searchStart, int searchLength,
                                    int sampleRate) const override
    {
        SustainOnsetDetectorConfig scfg;
        scfg.kind              = SustainOnsetDetectorKind::EarlyPeakThreshold;
        scfg.earlyPeakDbBelow  = dbBelow;
        scfg.earlyPeakWindowMs = earlyWinMs;
        return makeSustainOnsetDetector (SustainOnsetDetectorKind::EarlyPeakThreshold, scfg)
            ->findOnset (buf, {}, 60, searchStart, searchLength, sampleRate, -20.0f);
    }

    const char* name() const noexcept override { return toString (OnsetDetectorKind::EarlyPeakThreshold); }

private:
    float dbBelow;
    int   earlyWinMs;
};

}  // namespace

const char* toString (OnsetDetectorKind k) noexcept
{
    switch (k)
    {
        case OnsetDetectorKind::AbsoluteThreshold:    return "absolute_threshold";
        case OnsetDetectorKind::PeakRelative:         return "peak_relative";
        case OnsetDetectorKind::RmsDerivative:        return "rms_derivative";
        case OnsetDetectorKind::SpectralFlux:         return "spectral_flux";
        case OnsetDetectorKind::HighFrequencyContent: return "hfc";
        case OnsetDetectorKind::HighPassRmsDerivative:return "hp_rms_derivative";
        case OnsetDetectorKind::PerceptualAttackTime: return "perceptual_attack_time";
        case OnsetDetectorKind::EarlyPeakThreshold:   return "early_peak_threshold";
    }
    return "early_peak_threshold";
}

std::optional<OnsetDetectorKind> onsetDetectorKindFromString (const std::string& s) noexcept
{
    if (s == "absolute_threshold")     return OnsetDetectorKind::AbsoluteThreshold;
    if (s == "peak_relative")          return OnsetDetectorKind::PeakRelative;
    if (s == "rms_derivative")         return OnsetDetectorKind::RmsDerivative;
    if (s == "spectral_flux")          return OnsetDetectorKind::SpectralFlux;
    if (s == "hfc")                    return OnsetDetectorKind::HighFrequencyContent;
    if (s == "hp_rms_derivative")      return OnsetDetectorKind::HighPassRmsDerivative;
    if (s == "perceptual_attack_time") return OnsetDetectorKind::PerceptualAttackTime;
    if (s == "early_peak_threshold")   return OnsetDetectorKind::EarlyPeakThreshold;
    return std::nullopt;
}

juce::String describeOnsetDetectorKind (OnsetDetectorKind k)
{
    switch (k)
    {
        case OnsetDetectorKind::AbsoluteThreshold:
            return app::utf8 (u8"Fixed dBFS gate on a 3 ms RMS window. Fires at the first window whose "
                                 "RMS reaches the threshold. The threshold value matches the inspector's "
                                 "hover RMS readout exactly, so you can read a number off the plot and "
                                 "dial it straight into the slider. Tune the threshold down for quiet "
                                 "patches, up if you trip on a noise floor.");
        case OnsetDetectorKind::PeakRelative:
            return app::utf8 (u8"Finds the peak of a 1 ms RMS envelope, then finds the first crossing "
                                 "N dB below it. Best for percussive and plucked / mallet sounds — locks "
                                 "onto contact moment without sample-level phase or round-robin jitter. "
                                 "Bello et al. note peak is often 2–3 ms late; dropping N dB recovers "
                                 "the perceptual contact.");
        case OnsetDetectorKind::RmsDerivative:
            return app::utf8 (u8"Slides a short RMS window and computes its rate-of-rise (d/dt) across the "
                                 u8"search region, then triggers at a configurable fraction of the peak d/dt "
                                 u8"(default 30 %).  Threshold scales with the attack's own prominence rather "
                                 u8"than with where the noise floor sits, gated by an adaptive floor at "
                                 u8"−20 dB below the cell's peak.  Solid general-purpose default — handles "
                                 u8"soft attacks (legato strings, flute) where peak-relative would "
                                 u8"underestimate the rise.");
        case OnsetDetectorKind::SpectralFlux:
            return app::utf8 (u8"SuperFlux: peak-normalised, log-compressed STFT spectral flux with 3-bin "
                                 "frequency max-filtering for vibrato suppression and peak-fraction thresholding. "
                                 "The MIR \"gold standard\" (Böck & Widmer 2013) for tonal sounds where "
                                 "amplitude doesn't change much but the spectrum does — pitched winds, "
                                 "soft bowed strings.");
        case OnsetDetectorKind::HighFrequencyContent:
            return app::utf8 (u8"Bello/Masri HFC: STFT power weighted by frequency with peak-fraction "
                                 "thresholding. Strongest for percussive / transient-heavy sounds with a "
                                 "burst of HF energy ahead of the body — drums, claves, marcato.");
        case OnsetDetectorKind::HighPassRmsDerivative:
            return app::utf8 (u8"RMS derivative on a zero-phase 24 dB/oct Butterworth high-pass-filtered "
                                 "copy of the signal. Use for low-pitched short articulations (kick, low "
                                 "piano, bass pizz) where the first cycle's period is long enough that "
                                 "broadband RMS lags — the zero-phase HP filter strips low energy without "
                                 "adding group delay so the derivative locks onto the actual attack.");
        case OnsetDetectorKind::PerceptualAttackTime:
            return app::utf8 (u8"Gordon (1987) Perceptual Attack Time: computes a peak-normalised, "
                                 "log-compressed loudness envelope up to the peak (gated by the floor) and "
                                 "returns the time centroid weighted by the squared rising loudness slope. "
                                 "Tracks the perceived beat centre across both fast percussive hits and "
                                 "slower ramped attacks.");
        case OnsetDetectorKind::EarlyPeakThreshold:
            return app::utf8 (u8"Recommended default.  Finds emergence (+10 dB above pre-roll floor), "
                                 u8"takes the local peak within the next 150 ms, and triggers at −10 dB "
                                 u8"below that early peak (sub-frame interpolated).  Immune to low-register "
                                 u8"cycle ripple, brass/string sforzando blooms, and slow one-shot swells "
                                 u8"while matching sharp percussive hits within 2–3 ms.");
    }
    return {};
}

std::unique_ptr<OnsetDetector> makeOnsetDetector (OnsetDetectorKind kind,
                                                    const OnsetDetectorConfig& cfg)
{
    switch (kind)
    {
        case OnsetDetectorKind::AbsoluteThreshold:
            return std::make_unique<AbsoluteThresholdOnsetDetector> (cfg.absoluteDbfs);
        case OnsetDetectorKind::PeakRelative:
            return std::make_unique<PeakRelativeOnsetDetector> (cfg.peakRelativeDbBelowPeak);
        case OnsetDetectorKind::RmsDerivative:
            return std::make_unique<RmsDerivativeOnsetDetector> (cfg.rmsWindowMs,
                                                                    cfg.rmsHopMs,
                                                                    cfg.rmsDtPeakFraction,
                                                                    cfg.rmsPeakFloorDb);
        case OnsetDetectorKind::SpectralFlux:
            return std::make_unique<SpectralFluxOnsetDetector> (cfg.spectralFftSize,
                                                                   cfg.spectralHopSize,
                                                                   cfg.spectralFluxRiseFactor);
        case OnsetDetectorKind::HighFrequencyContent:
            return std::make_unique<HighFrequencyContentOnsetDetector> (
                cfg.spectralFftSize, cfg.spectralHopSize, cfg.hfcRiseFactor);
        case OnsetDetectorKind::HighPassRmsDerivative:
            return std::make_unique<HighPassRmsDerivativeOnsetDetector> (
                cfg.highPassCutoffHz, cfg.rmsWindowMs, cfg.rmsHopMs,
                cfg.rmsDtPeakFraction, cfg.rmsPeakFloorDb);
        case OnsetDetectorKind::PerceptualAttackTime:
            return std::make_unique<PerceptualAttackTimeOnsetDetector> (
                cfg.rmsWindowMs, cfg.rmsHopMs, cfg.rmsPeakFloorDb);
        case OnsetDetectorKind::EarlyPeakThreshold:
            return std::make_unique<EarlyPeakThresholdOnsetDetector> (
                cfg.earlyPeakDbBelow, cfg.earlyPeakWindowMs);
    }
    return std::make_unique<EarlyPeakThresholdOnsetDetector> (
        cfg.earlyPeakDbBelow, cfg.earlyPeakWindowMs);
}

float rmsDerivativeNoiseFloor (const juce::AudioBuffer<float>& buf,
                                  int searchStart, int searchLength,
                                  int sampleRate,
                                  const OnsetDetectorConfig& cfg)
{
    constexpr float kRatioFloor    = 1.0e-6f;
    constexpr int   kCalibHops     = 3;
    constexpr float kCalibMaxFrac  = 0.05f;
    constexpr float kCalibHeadroom = 4.0f;

    const auto range = clampSearchRange (searchStart, searchLength, buf.getNumSamples());
    if (range.length <= 0 || sampleRate <= 0) return kRatioFloor;
    const int windowSamples = std::max (1, msToSamples (cfg.rmsWindowMs, sampleRate));
    const int hopSamples    = std::max (1, msToSamples (cfg.rmsHopMs,    sampleRate));
    const int n             = buf.getNumSamples();
    const int lastStart     = range.start + range.length - windowSamples;
    if (n < windowSamples || lastStart < range.start) return kRatioFloor;

    // Fold to mono using the same recipe the detector + inspector both
    // use, so the floor we report sits on the same vertical axis as the
    // RMS curve drawn in the analysis lane.
    juce::AudioBuffer<float> mono (1, n);
    mono.clear();
    const int channels = std::max (1, buf.getNumChannels());
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        mono.addFrom (0, 0, buf, ch, 0, n, 1.0f / static_cast<float> (channels));

    const float peakFloorFrac = features::dbfsToLinear (
        static_cast<float> (cfg.rmsPeakFloorDb));

    float peakRms = 0.0f;
    for (int s = range.start; s <= lastStart; s += hopSamples)
        peakRms = std::max (peakRms, features::rms (mono, s, windowSamples));

    float calibMin = features::rms (mono, range.start, windowSamples);
    for (int h = 1; h < kCalibHops; ++h)
    {
        const int sc = range.start + h * hopSamples;
        if (sc > lastStart) break;
        calibMin = std::min (calibMin, features::rms (mono, sc, windowSamples));
    }

    const float peakFloor = peakRms * peakFloorFrac;
    const bool  calibOk   = calibMin < peakRms * kCalibMaxFrac;
    return std::max ({
        kRatioFloor,
        peakFloor,
        calibOk ? calibMin * kCalibHeadroom : 0.0f
    });
}

}  // namespace vstdelayest::measure
