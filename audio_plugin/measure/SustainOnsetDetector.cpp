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
#include "SustainOnsetDetector.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include <juce_dsp/juce_dsp.h>

#include "Features.h"
#include "SampleConv.h"
#include "../analysis/ArrivalDetector.h"
#include "../app/Utf8.h"

namespace vstdelayest::measure
{

// Named inner namespace to avoid collision with the anonymous `foldToMono`
// already defined in LegatoOnsetDetector.cpp (unity-build semantics).
namespace sustain_detector_detail
{

/** Same mono fold the inspector + other detectors use, so RMS readings
 *  are unit-consistent across the system. */
static juce::AudioBuffer<float> foldToMono (const juce::AudioBuffer<float>& buf)
{
    const int n = buf.getNumSamples();
    juce::AudioBuffer<float> out (1, n);
    out.clear();
    if (n <= 0) return out;
    const int channels = std::max (1, buf.getNumChannels());
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        out.addFrom (0, 0, buf, ch, 0, n, 1.0f / static_cast<float> (channels));
    return out;
}

/** Half-width (in RMS frames) of a symmetric moving-average smoother
 *  spanning ~25 ms, clamped to an odd total width >= 3 (radius >= 1). */
[[nodiscard]] static int smoothingRadiusFrames (int hopSamples, int sampleRate) noexcept
{
    const int targetSamples = std::max (1, msToSamples (25, sampleRate));
    const int safeHop       = std::max (1, hopSamples);
    int width = std::max (3, static_cast<int> (
        std::lround (static_cast<double> (targetSamples) / static_cast<double> (safeHop))));
    if ((width % 2) == 0)
        ++width;
    return width / 2;
}

/** Zero-phase 3-pass symmetric boxcar smoother (cubic B-spline / Gaussian
 *  approximation) of @a values.  Three passes give ~−40 dB sidelobe rejection
 *  (vs −13 dB for a single boxcar), eliminating pitch-cycle ripple that would
 *  otherwise cause half-wave derivatives to comb down to 0 every period. */
[[nodiscard]] static std::vector<float> smoothMovingAverage (
    const std::vector<float>& values, int radius)
{
    const std::size_t n = values.size();
    if (n <= 1 || radius <= 0)
        return values;

    const auto r = static_cast<std::size_t> (std::max (1, radius / 2));
    std::vector<float> cur = values;
    std::vector<float> nxt (n, 0.0f);
    for (int pass = 0; pass < 3; ++pass)
    {
        for (std::size_t i = 0; i < n; ++i)
        {
            const std::size_t lo = (i > r) ? (i - r) : 0;
            const std::size_t hi = std::min (n - 1, i + r);
            float sum = 0.0f;
            for (std::size_t j = lo; j <= hi; ++j)
                sum += cur[j];
            nxt[i] = sum / static_cast<float> (hi - lo + 1);
        }
        cur.swap (nxt);
    }
    return cur;
}

// ── PercentOfSustainDetector ────────────────────────────────────────────────

class PercentOfSustainDetector final : public SustainOnsetDetector
{
public:
    PercentOfSustainDetector (float percent, int windowMs)
        : pct (percent), winMs (windowMs) {}

    std::optional<int> findOnset (
        const juce::AudioBuffer<float>& audio,
        const std::vector<analysis::PitchFrame>& /*pitchFrames*/,
        int /*midiNote*/,
        int searchStart, int searchLen, int sampleRate,
        float sustainLevelDbfs) const override
    {
        if (sampleRate <= 0 || searchLen <= 0)
            return std::nullopt;
        const float sustainLin = features::dbfsToLinear (sustainLevelDbfs);
        if (sustainLin <= 0.0f)
            return std::nullopt;

        const int windowSamples = std::max (1, msToSamples (winMs, sampleRate));
        // The legacy `time_to_90pct_sustain_ms` field is computed by
        // `features::timeToNinetyPctSustain` against `0.9 * sustainLin`;
        // that's exactly this detector at the default percent.  Fold to
        // mono first so RMS values match the rest of the pipeline.
        const auto mono = foldToMono (audio);
        const auto found = features::timeToNinetyPctSustain (
            mono, searchStart, searchLen,
            sustainLin * std::clamp (pct, 0.0f, 1.0f) / 0.9f,  // pre-divide so the helper's *0.9 cancels
            windowSamples);
        // The helper hard-codes the 0.9 factor internally, so we
        // pre-multiply the level to equivalently target `pct × sustain`.
        // `features::timeToNinetyPctSustain` returns the right edge (end)
        // of the matched window `[end - windowSamples + 1, end]`, so bias
        // back to the window centre to stay aligned with the inspector.
        if (! found.has_value())
            return std::nullopt;
        return std::max (0, *found - windowSamples / 2);
    }

    const char* name() const noexcept override
    {
        return toString (SustainOnsetDetectorKind::PercentOfSustain);
    }

private:
    float pct;
    int   winMs;
};

// ── RmsDerivativePeakDetector ───────────────────────────────────────────────

class RmsDerivativePeakDetector final : public SustainOnsetDetector
{
public:
    RmsDerivativePeakDetector (float dtFrac, float floorDbIn, int windowMs)
        : dtPeakFrac (dtFrac), floorDb (floorDbIn), winMs (windowMs) {}

    std::optional<int> findOnset (
        const juce::AudioBuffer<float>& audio,
        const std::vector<analysis::PitchFrame>& /*pitchFrames*/,
        int /*midiNote*/,
        int searchStart, int searchLen, int sampleRate,
        float /*sustainLevelDbfs*/) const override
    {
        if (sampleRate <= 0 || searchLen <= 0)
            return std::nullopt;
        searchStart = std::max (0, searchStart);
        const int windowSamples = std::max (1, msToSamples (winMs, sampleRate));
        const int hopSamples    = std::max (1, windowSamples / 3);
        const int lastStart     = std::min (searchStart + searchLen,
                                              audio.getNumSamples()) - windowSamples;
        if (lastStart < searchStart)
            return std::nullopt;

        const auto mono = foldToMono (audio);

        // Peak RMS across the search region — used both as the floor
        // reference and (indirectly) by the d/dt threshold.
        float peakRms = 0.0f;
        for (int s = searchStart; s <= lastStart; s += hopSamples)
            peakRms = std::max (peakRms, features::rms (mono, s, windowSamples));
        if (peakRms <= 1.0e-6f)
            return std::nullopt;
        const float floorLin = peakRms * features::dbfsToLinear (floorDb);

        // RMS envelope across the search window, smoothed with a ~25 ms
        // symmetric moving average so low-frequency fundamental period
        // ripple (e.g. 65 Hz cello/bass with 15 ms period) and bow-scrape
        // jitter don't dominate peakDt, then half-wave d/dt.
        // Fire at the first frame whose d/dt clears `dtPeakFrac × peak`
        // AND whose smoothed RMS sits above the adaptive floor.
        std::vector<int>   frameStarts;
        std::vector<float> rawRms;
        const auto estFrames = static_cast<std::size_t> ((lastStart - searchStart) / hopSamples + 2);
        frameStarts.reserve (estFrames);
        rawRms.reserve (estFrames);
        for (int s = searchStart; s <= lastStart; s += hopSamples)
        {
            frameStarts.push_back (s);
            rawRms.push_back (features::rms (mono, s, windowSamples));
        }
        if (rawRms.size() < 2)
            return std::nullopt;

        const auto smoothRms = smoothMovingAverage (
            rawRms, smoothingRadiusFrames (hopSamples, sampleRate));

        std::vector<float> dt (smoothRms.size(), 0.0f);
        float peakDt = 0.0f;
        for (std::size_t i = 1; i < smoothRms.size(); ++i)
        {
            dt[i]  = std::max (0.0f, smoothRms[i] - smoothRms[i - 1]);
            peakDt = std::max (peakDt, dt[i]);
        }
        if (peakDt <= 0.0f)
            return std::nullopt;

        const float dtThreshold = peakDt * std::clamp (dtPeakFrac, 0.01f, 1.0f);

        for (std::size_t i = 1; i < smoothRms.size(); ++i)
            if (dt[i] >= dtThreshold && smoothRms[i] > floorLin)
                return frameStarts[i] + windowSamples / 2;
        return std::nullopt;
    }

    const char* name() const noexcept override
    {
        return toString (SustainOnsetDetectorKind::RmsDerivativePeak);
    }

private:
    float dtPeakFrac;
    float floorDb;
    int   winMs;
};

// ── PitchArrivalDetector ────────────────────────────────────────────────────

class PitchArrivalSustainDetector final : public SustainOnsetDetector
{
public:
    PitchArrivalSustainDetector (float centsTolerance, int sustainMs, float confidence)
        : tol (centsTolerance), sustainMsParam (sustainMs), conf (confidence) {}

    std::optional<int> findOnset (
        const juce::AudioBuffer<float>& /*audio*/,
        const std::vector<analysis::PitchFrame>& pitchFrames,
        int midiNote,
        int searchStart, int /*searchLen*/, int sampleRate,
        float /*sustainLevelDbfs*/) const override
    {
        if (pitchFrames.empty() || sampleRate <= 0)
            return std::nullopt;

        analysis::ArrivalDetector::Options opts;
        opts.confidenceThreshold = conf;
        opts.centsTolerance      = tol;
        opts.minSustainedSeconds = sustainMsParam / 1000.0;

        const double startSec = static_cast<double> (searchStart) / sampleRate;
        const auto arrival = analysis::ArrivalDetector::firstArrivalTime (
            pitchFrames, midiNote, startSec, opts);
        if (! arrival.has_value())
            return std::nullopt;
        return searchStart + static_cast<int> (std::round (*arrival * sampleRate));
    }

    const char* name() const noexcept override
    {
        return toString (SustainOnsetDetectorKind::PitchArrival);
    }

private:
    float tol;
    int   sustainMsParam;
    float conf;
};

// ── SpectralFluxPeakDetector ────────────────────────────────────────────────

class SpectralFluxPeakDetector final : public SustainOnsetDetector
{
public:
    SpectralFluxPeakDetector (int fftSize, int hopSize, float fracOfPeak)
        : fft (fftSize), hop (hopSize), frac (fracOfPeak) {}

    std::optional<int> findOnset (
        const juce::AudioBuffer<float>& audio,
        const std::vector<analysis::PitchFrame>& /*pitchFrames*/,
        int /*midiNote*/,
        int searchStart, int searchLen, int sampleRate,
        float /*sustainLevelDbfs*/) const override
    {
        if (sampleRate <= 0 || searchLen <= 0 || fft < 16 || hop <= 0)
            return std::nullopt;
        searchStart = std::max (0, searchStart);
        const int order = static_cast<int> (std::round (std::log2 (static_cast<double> (fft))));
        if ((1 << order) != fft)
            return std::nullopt;

        const auto mono = foldToMono (audio);
        const int n = mono.getNumSamples();
        const int searchEnd = std::min (n, searchStart + searchLen);
        if (searchStart >= searchEnd || searchEnd - searchStart < fft)
            return std::nullopt;

        // Normalise by peak absolute amplitude inside [searchStart, searchEnd)
        // before FFT + log1p compression so quiet velocities (e.g. -26 dB) and
        // loud velocities (0 dB) produce identical onset timing, and pre-roll
        // artifacts before searchStart cannot skew normalisation.
        const auto* x = mono.getReadPointer (0);
        float peakAmp = 0.0f;
        for (int i = searchStart; i < searchEnd; ++i)
            peakAmp = std::max (peakAmp, std::abs (x[i]));
        if (peakAmp < 1.0e-6f)
            return std::nullopt;
        const float invPeak = 1.0f / peakAmp;

        juce::dsp::FFT engine (order);
        juce::dsp::WindowingFunction<float> win (
            static_cast<std::size_t> (fft),
            juce::dsp::WindowingFunction<float>::hann);

        const auto numBins = static_cast<std::size_t> (fft / 2);
        std::vector<float> work (static_cast<std::size_t> (2 * fft), 0.0f);
        std::vector<float> prevLogMag (numBins, 0.0f);
        std::vector<float> currLogMag (numBins, 0.0f);
        std::vector<std::pair<int, float>> fluxHist;   // (frame-start sample, SuperFlux)
        fluxHist.reserve (static_cast<std::size_t> ((searchEnd - searchStart) / hop + 2));
        bool first = true;

        for (int s = searchStart; s + fft <= searchEnd; s += hop)
        {
            for (int i = 0; i < fft; ++i)
                work[static_cast<std::size_t> (i)] = x[s + i] * invPeak;
            std::fill (work.begin() + fft, work.end(), 0.0f);
            win.multiplyWithWindowingTable (work.data(), static_cast<std::size_t> (fft));
            engine.performFrequencyOnlyForwardTransform (work.data());

            // SuperFlux: coherent-gain-normalised, log-compressed magnitudes
            // and vibrato suppression by diffing each bin against the 3-bin
            // frequency maximum of the previous frame.
            const float invCoherentGain = 4.0f / static_cast<float> (fft);
            for (std::size_t k = 0; k < numBins; ++k)
                currLogMag[k] = std::log1p (100.0f * std::max (0.0f, work[k]) * invCoherentGain);

            if (! first)
            {
                float flux = 0.0f;
                for (std::size_t k = 0; k < numBins; ++k)
                {
                    float prevMax = prevLogMag[k];
                    if (k > 0)
                        prevMax = std::max (prevMax, prevLogMag[k - 1]);
                    if (k + 1 < numBins)
                        prevMax = std::max (prevMax, prevLogMag[k + 1]);
                    const float diff = currLogMag[k] - prevMax;
                    if (diff > 0.0f)
                        flux += diff;
                }
                fluxHist.emplace_back (s, flux);
            }
            std::swap (prevLogMag, currLogMag);
            first = false;
        }

        if (fluxHist.size() < 2)
            return std::nullopt;
        float peakFlux = 0.0f;
        std::vector<float> sortedFlux;
        sortedFlux.reserve (fluxHist.size());
        for (const auto& [_, f] : fluxHist)
        {
            peakFlux = std::max (peakFlux, f);
            sortedFlux.push_back (f);
        }
        constexpr float kMinPeakFlux = 1.0e-3f;
        if (peakFlux < kMinPeakFlux)
            return std::nullopt;

        // Median flux across the search window acts as an adaptive floor so
        // steady broadband noise (where peakFlux ≈ medianFlux) does not
        // falsely trigger, while genuine attacks fire cleanly.
        const auto mid = sortedFlux.begin()
                         + static_cast<std::ptrdiff_t> (sortedFlux.size() / 2);
        std::nth_element (sortedFlux.begin(), mid, sortedFlux.end());
        const float medianFlux = *mid;

        const float threshold = std::max ({
            kMinPeakFlux,
            peakFlux * std::clamp (frac, 0.01f, 1.0f),
            medianFlux * 2.0f
        });
        for (const auto& [s, f] : fluxHist)
            if (f >= threshold)
                return s + fft / 2;
        return std::nullopt;
    }

    const char* name() const noexcept override
    {
        return toString (SustainOnsetDetectorKind::SpectralFluxPeak);
    }

private:
    int   fft;
    int   hop;
    float frac;
};

// ── PerceptualAttackTimeDetector ────────────────────────────────────────────

/** Gordon (1987) Perceptual Attack Time (PAT) adapted for sustained notes
 *  and swells.  Computes a ~25 ms smoothed RMS envelope, compresses it via
 *  Stevens' sone loudness power law `L(t) = (rms(t) / peakRms)^0.6`, locates
 *  the initial attack lobe up to 90 % of peak RMS, gates by the adaptive
 *  floor, and returns the centroid of frame centres weighted by squared
 *  positive loudness slope `max(0, L(t) - L(t-1))^2`. */
class PerceptualAttackTimeDetector final : public SustainOnsetDetector
{
public:
    PerceptualAttackTimeDetector (float floorDbIn, int windowMs)
        : floorDb (floorDbIn), winMs (windowMs) {}

    std::optional<int> findOnset (
        const juce::AudioBuffer<float>& audio,
        const std::vector<analysis::PitchFrame>& /*pitchFrames*/,
        int /*midiNote*/,
        int searchStart, int searchLen, int sampleRate,
        float /*sustainLevelDbfs*/) const override
    {
        if (sampleRate <= 0 || searchLen <= 0)
            return std::nullopt;
        searchStart = std::max (0, searchStart);
        const int windowSamples = std::max (1, msToSamples (winMs, sampleRate));
        const int hopSamples    = std::max (1, windowSamples / 3);
        const int lastStart     = std::min (searchStart + searchLen,
                                              audio.getNumSamples()) - windowSamples;
        if (lastStart < searchStart)
            return std::nullopt;

        const auto mono = foldToMono (audio);

        std::vector<int>   frameCenters;
        std::vector<float> rawRms;
        const auto estFrames = static_cast<std::size_t> ((lastStart - searchStart) / hopSamples + 2);
        frameCenters.reserve (estFrames);
        rawRms.reserve (estFrames);
        for (int s = searchStart; s <= lastStart; s += hopSamples)
        {
            frameCenters.push_back (s + windowSamples / 2);
            rawRms.push_back (features::rms (mono, s, windowSamples));
        }
        if (rawRms.size() < 2)
            return std::nullopt;

        const auto smoothRms = smoothMovingAverage (
            rawRms, smoothingRadiusFrames (hopSamples, sampleRate));

        float peakRms = 0.0f;
        std::size_t peakIdx = 0;
        for (std::size_t i = 0; i < smoothRms.size(); ++i)
        {
            if (smoothRms[i] > peakRms)
            {
                peakRms = smoothRms[i];
                peakIdx = i;
            }
        }
        constexpr float kMinRms = 1.0e-6f;
        if (peakRms < kMinRms)
            return std::nullopt;

        // Attack region: stop at the end of the FIRST significant attack lobe
        // rather than always integrating to global 90 % of peakRms.  Bowed
        // sustains frequently have a secondary crescendo well after the note
        // has already spoken; integrating past the initial attack peak drags
        // the centroid into the second swell and causes huge round-robin
        // variance.  A local peak counts as the end of the initial attack once
        // it reaches >= 25 % of peakRms (−12 dB) and is followed by a real
        // >= 5 % dip; monotonic swells without a dip stop at 90 % of peakRms.
        const float minFirstPeak = 0.25f * peakRms;
        const float ninetyPct    = 0.90f * peakRms;
        float       runningMax    = 0.0f;
        std::size_t runningMaxIdx = 0;
        std::size_t attackEndIdx  = peakIdx;
        for (std::size_t i = 0; i <= peakIdx; ++i)
        {
            if (smoothRms[i] > runningMax)
            {
                runningMax    = smoothRms[i];
                runningMaxIdx = i;
            }
            if (runningMax >= minFirstPeak && smoothRms[i] <= 0.95f * runningMax)
            {
                attackEndIdx = runningMaxIdx;
                break;
            }
            if (smoothRms[i] >= ninetyPct)
            {
                attackEndIdx = i;
                break;
            }
        }
        if (attackEndIdx == 0)
            return std::nullopt;

        const float floorLin = peakRms * features::dbfsToLinear (floorDb);

        // Normalise RMS by peakRms and apply Stevens' sone power law (r^0.6)
        // per Gordon (1987).  Unlike log1p(100 * r) — whose derivative weights
        // -40 dB noise emergence ~625x heavier than -6 dB — the sone curve is
        // scale-invariant across quiet/loud libraries while weighting the
        // perceptually audible body of the attack rather than the noise floor.
        const double invPeak = 1.0 / static_cast<double> (peakRms);
        double sumTW = 0.0;
        double sumW  = 0.0;
        for (std::size_t i = 1; i <= attackEndIdx; ++i)
        {
            if (smoothRms[i] <= floorLin)
                continue;
            const double lCurr = std::pow (std::max (0.0, static_cast<double> (smoothRms[i])     * invPeak), 0.6);
            const double lPrev = std::pow (std::max (0.0, static_cast<double> (smoothRms[i - 1]) * invPeak), 0.6);
            const double dl    = std::max (0.0, lCurr - lPrev);
            const double w     = dl * dl;
            if (w > 0.0)
            {
                sumTW += static_cast<double> (frameCenters[i]) * w;
                sumW  += w;
            }
        }
        if (sumW <= 0.0)
            return std::nullopt;

        return static_cast<int> (std::lround (sumTW / sumW));
    }

    const char* name() const noexcept override
    {
        return toString (SustainOnsetDetectorKind::PerceptualAttackTime);
    }

private:
    float floorDb;
    int   winMs;
};

// ── EarlyPeakThresholdDetector ──────────────────────────────────────────────

/** Emergence + local early-peak threshold detector for sustained notes and
 *  legato note-1 attacks.
 *
 *  1. Smooth the 10 ms RMS envelope with the same ~25 ms moving average PAT
 *     uses, starting up to 90 ms before searchStart to measure pre-roll noise.
 *  2. Emergence t0: first frame at/after searchStart where the envelope rises
 *     above max(preRollMedian + 10 dB, peakFirst1s - 20 dB), ignoring faint
 *     bow-hair/rosin transients while still triggering on quiet initial attacks.
 *  3. Early peak P: max smoothed RMS in [t0, t0 + earlyPeakWindowMs] (default 150 ms).
 *  4. Onset: first crossing of P + earlyPeakDbBelow (default -10 dB) at/after
 *     searchStart, with sub-frame linear interpolation.
 *
 *  Because P is taken strictly in the first ~150 ms after emergence, later
 *  crescendos or overblown harmonic jumps cannot pull the onset late. */
class EarlyPeakThresholdDetector final : public SustainOnsetDetector
{
public:
    EarlyPeakThresholdDetector (float dbBelowIn, int earlyWinMsIn, int rmsWinMsIn)
        : dbBelow (dbBelowIn), earlyWinMs (earlyWinMsIn), winMs (rmsWinMsIn) {}

    std::optional<int> findOnset (
        const juce::AudioBuffer<float>& audio,
        const std::vector<analysis::PitchFrame>& /*pitchFrames*/,
        int /*midiNote*/,
        int searchStart, int searchLen, int sampleRate,
        float /*sustainLevelDbfs*/) const override
    {
        if (sampleRate <= 0 || searchLen <= 0)
            return std::nullopt;
        searchStart = std::max (0, searchStart);
        const int windowSamples = std::max (1, msToSamples (winMs, sampleRate));
        const int hopSamples    = std::max (1, windowSamples / 3);
        const int searchEnd     = std::min (searchStart + searchLen, audio.getNumSamples());
        const int lastStart     = searchEnd - windowSamples;
        if (lastStart < searchStart)
            return std::nullopt;

        const int preSamples = msToSamples (90, sampleRate);
        const int envStart   = std::max (0, searchStart - preSamples);
        const auto mono      = foldToMono (audio);

        std::vector<int>   frameCenters;
        std::vector<float> rawRms;
        const auto estFrames = static_cast<std::size_t> ((lastStart - envStart) / hopSamples + 2);
        frameCenters.reserve (estFrames);
        rawRms.reserve (estFrames);
        for (int s = envStart; s <= lastStart; s += hopSamples)
        {
            frameCenters.push_back (s + windowSamples / 2);
            rawRms.push_back (features::rms (mono, s, windowSamples));
        }
        if (rawRms.size() < 2)
            return std::nullopt;

        const auto smoothRms = smoothMovingAverage (
            rawRms, smoothingRadiusFrames (hopSamples, sampleRate));

        const int preCutoffSample = searchStart - msToSamples (10, sampleRate);
        const int firstSecEnd     = std::min (searchEnd, searchStart + sampleRate);

        std::vector<float> preVals;
        float peakFirst1s = 0.0f;
        float peakGlobal  = 0.0f;
        std::size_t firstPostIdx = smoothRms.size();
        for (std::size_t i = 0; i < smoothRms.size(); ++i)
        {
            const int c = frameCenters[i];
            if (c < preCutoffSample)
                preVals.push_back (smoothRms[i]);
            if (c >= searchStart)
            {
                if (firstPostIdx == smoothRms.size())
                    firstPostIdx = i;
                peakGlobal = std::max (peakGlobal, smoothRms[i]);
                if (c <= firstSecEnd)
                    peakFirst1s = std::max (peakFirst1s, smoothRms[i]);
            }
        }

        constexpr float kMinRms = 1.0e-6f;
        // Normal sustains peak within (or within 12 dB of) their first 1 s;
        // ultra-slow multi-second crescendos can still be 15-25 dB below their
        // peak at t = 1 s.  A continuous +12 dB knee leaves all normal sustains
        // completely unchanged while raising the emergence floor on ultra-slow
        // crescendos so faint sample-start bow/room blips cannot false-trigger.
        const float refPeak = std::max (peakFirst1s, peakGlobal * features::dbfsToLinear (-12.0f));
        if (firstPostIdx == smoothRms.size() || refPeak < kMinRms)
            return std::nullopt;

        float preMedian = 0.0f;
        if (! preVals.empty())
        {
            const auto mid = preVals.begin() + static_cast<std::ptrdiff_t> (preVals.size() / 2);
            std::nth_element (preVals.begin(), mid, preVals.end());
            preMedian = *mid;
        }

        const float floorLin     = std::max (preMedian, refPeak * features::dbfsToLinear (-30.0f));
        const float emergeThresh = floorLin * features::dbfsToLinear (10.0f);

        std::size_t t0Idx = smoothRms.size();
        for (std::size_t i = firstPostIdx; i < smoothRms.size(); ++i)
        {
            if (smoothRms[i] >= emergeThresh)
            {
                t0Idx = i;
                break;
            }
        }
        if (t0Idx == smoothRms.size())
            return std::nullopt;

        const int earlyPeakEndSample = frameCenters[t0Idx]
                                       + msToSamples (std::max (10, earlyWinMs), sampleRate);
        float earlyPeak = 0.0f;
        for (std::size_t i = t0Idx; i < smoothRms.size(); ++i)
        {
            if (frameCenters[i] > earlyPeakEndSample)
                break;
            earlyPeak = std::max (earlyPeak, smoothRms[i]);
        }
        if (earlyPeak < kMinRms)
            return std::nullopt;

        // Clamp onsetThresh above pre-roll noise/reverb (+6 dB) so slow
        // crescendos whose earlyPeak is barely above emergeThresh cannot
        // dip onsetThresh back into a decaying pre-roll reverb tail.
        const float onsetThresh = std::max (
            earlyPeak * features::dbfsToLinear (dbBelow),
            preMedian * features::dbfsToLinear (6.0f));

        // Locate the onsetThresh crossing on the SAME rising edge that crossed
        // emergeThresh at t0Idx:
        // - Normal attacks have onsetThresh > emergeThresh, so the crossing is
        //   at or after t0Idx (scan forward from t0Idx; identical to scanning
        //   from firstPostIdx since everything before t0Idx is < emergeThresh).
        // - Ultra-slow crescendos can have onsetThresh <= smoothRms[t0Idx];
        //   walking backward from t0Idx follows the crescendo's own rising edge
        //   without jumping across a dip to an unrelated early blip.
        std::size_t hitIdx = smoothRms.size();
        if (smoothRms[t0Idx] >= onsetThresh)
        {
            hitIdx = t0Idx;
            while (hitIdx > firstPostIdx && smoothRms[hitIdx - 1] >= onsetThresh)
                --hitIdx;
        }
        else
        {
            for (std::size_t i = t0Idx; i < smoothRms.size(); ++i)
            {
                if (smoothRms[i] >= onsetThresh)
                {
                    hitIdx = i;
                    break;
                }
            }
        }

        if (hitIdx < smoothRms.size())
        {
            if (hitIdx > firstPostIdx && smoothRms[hitIdx - 1] < onsetThresh)
            {
                const double denom = static_cast<double> (smoothRms[hitIdx] - smoothRms[hitIdx - 1]) + 1.0e-12;
                const double frac  = static_cast<double> (onsetThresh - smoothRms[hitIdx - 1]) / denom;
                const double interp = static_cast<double> (frameCenters[hitIdx - 1])
                                      + frac * static_cast<double> (frameCenters[hitIdx] - frameCenters[hitIdx - 1]);
                return std::max (searchStart, static_cast<int> (std::lround (interp)));
            }
            return std::max (searchStart, frameCenters[hitIdx]);
        }
        return std::nullopt;
    }

    const char* name() const noexcept override
    {
        return toString (SustainOnsetDetectorKind::EarlyPeakThreshold);
    }

private:
    float dbBelow;
    int   earlyWinMs;
    int   winMs;
};

}  // namespace sustain_detector_detail

const char* toString (SustainOnsetDetectorKind k) noexcept
{
    switch (k)
    {
        case SustainOnsetDetectorKind::PercentOfSustain:      return "percent_of_sustain";
        case SustainOnsetDetectorKind::RmsDerivativePeak:     return "rms_derivative_peak";
        case SustainOnsetDetectorKind::PitchArrival:          return "pitch_arrival";
        case SustainOnsetDetectorKind::SpectralFluxPeak:      return "spectral_flux_peak";
        case SustainOnsetDetectorKind::PerceptualAttackTime:  return "perceptual_attack_time";
        case SustainOnsetDetectorKind::EarlyPeakThreshold:    return "early_peak_threshold";
    }
    return "perceptual_attack_time";
}

std::optional<SustainOnsetDetectorKind> sustainOnsetDetectorKindFromString (const std::string& s) noexcept
{
    if (s == "percent_of_sustain")     return SustainOnsetDetectorKind::PercentOfSustain;
    if (s == "rms_derivative_peak")    return SustainOnsetDetectorKind::RmsDerivativePeak;
    if (s == "pitch_arrival")          return SustainOnsetDetectorKind::PitchArrival;
    if (s == "spectral_flux_peak")     return SustainOnsetDetectorKind::SpectralFluxPeak;
    if (s == "perceptual_attack_time") return SustainOnsetDetectorKind::PerceptualAttackTime;
    if (s == "early_peak_threshold")   return SustainOnsetDetectorKind::EarlyPeakThreshold;
    return std::nullopt;
}

juce::String describeSustainOnsetDetectorKind (SustainOnsetDetectorKind k)
{
    switch (k)
    {
        case SustainOnsetDetectorKind::PercentOfSustain:
            return app::utf8 (u8"Fires the first sample whose RMS reaches N % of the cell's measured "
                                 u8"sustain level.  Default 90 % matches the legacy "
                                 u8"`time_to_90pct_sustain_ms` metric exactly.  Lower N (e.g. 0.5) "
                                 u8"fires earlier — handy for swells whose late-arriving plateau "
                                 u8"makes the 90 % crossing perceptually too late.");
        case SustainOnsetDetectorKind::RmsDerivativePeak:
            return app::utf8 (u8"Slides a short RMS window across the search region, smooths it over "
                                 u8"~25 ms to suppress low-frequency period ripple and bow jitter, "
                                 u8"half-wave-rectifies its rate of rise (d/dt), and fires at the first "
                                 u8"frame whose d/dt reaches a configurable fraction of the peak.  "
                                 u8"An adaptive floor (default −40 dB below peak) suppresses noise "
                                 u8"firings.  Good general-purpose default for both ADSR and swells.");
        case SustainOnsetDetectorKind::PitchArrival:
            return app::utf8 (u8"First confident YIN pitch frame inside ±N cents of the sustained note that "
                                 u8"stays in the band for at least M ms.  Earlier than the amplitude-based "
                                 u8"detectors for tonal swells where pitch settles before the note becomes "
                                 u8"loud.  Returns nothing on un-pitched material.");
        case SustainOnsetDetectorKind::SpectralFluxPeak:
            return app::utf8 (u8"SuperFlux: peak-normalised, log-compressed STFT magnitude flux with "
                                 u8"3-bin frequency max-filter vibrato suppression and an adaptive median "
                                 u8"floor, peak-picked the same way the slope / d/dt detectors are.  Catches "
                                 u8"tonal swells whose amplitude rises slowly but whose harmonic content "
                                 u8"moves abruptly (crossfaded layers, filter sweeps) without false-triggering "
                                 u8"on vibrato.");
        case SustainOnsetDetectorKind::PerceptualAttackTime:
            return app::utf8 (u8"Gordon (1987) Perceptual Attack Time: smooths the RMS envelope (~25 ms), "
                                 u8"applies log-loudness compression, and computes the centroid of the "
                                 u8"attack region (up to 90 % of peak) weighted by squared positive "
                                 u8"loudness slope, gated by the adaptive floor.  Naturally tracks the "
                                 u8"perceived rhythmic beat of both fast attacks and slow swells.");
        case SustainOnsetDetectorKind::EarlyPeakThreshold:
            return app::utf8 (u8"Emergence + local early-peak threshold: finds when the smoothed RMS "
                                 u8"first rises +10 dB above the pre-roll noise floor, measures the local "
                                 u8"peak P over the next 150 ms, and fires at P − 10 dB.  Immune to late "
                                 u8"crescendos and overblown harmonic surges on slow swells.");
    }
    return {};
}

std::unique_ptr<SustainOnsetDetector> makeSustainOnsetDetector (
    SustainOnsetDetectorKind kind, const SustainOnsetDetectorConfig& cfg)
{
    using namespace sustain_detector_detail;
    switch (kind)
    {
        case SustainOnsetDetectorKind::PercentOfSustain:
            return std::make_unique<PercentOfSustainDetector> (cfg.sustainPercent, cfg.rmsWindowMs);
        case SustainOnsetDetectorKind::RmsDerivativePeak:
            return std::make_unique<RmsDerivativePeakDetector> (
                cfg.rmsDtPeakFraction, cfg.rmsPeakFloorDb, cfg.rmsWindowMs);
        case SustainOnsetDetectorKind::PitchArrival:
            return std::make_unique<PitchArrivalSustainDetector> (
                cfg.arrivalCentsTolerance, cfg.arrivalSustainMs, cfg.pitchConfidence);
        case SustainOnsetDetectorKind::SpectralFluxPeak:
            return std::make_unique<SpectralFluxPeakDetector> (
                cfg.spectralFftSize, cfg.spectralHopSize, cfg.fluxDtPeakFraction);
        case SustainOnsetDetectorKind::PerceptualAttackTime:
            return std::make_unique<PerceptualAttackTimeDetector> (
                cfg.rmsPeakFloorDb, cfg.rmsWindowMs);
        case SustainOnsetDetectorKind::EarlyPeakThreshold:
            return std::make_unique<EarlyPeakThresholdDetector> (
                cfg.earlyPeakDbBelow, cfg.earlyPeakWindowMs, cfg.rmsWindowMs);
    }
    return std::make_unique<PerceptualAttackTimeDetector> (
        cfg.rmsPeakFloorDb, cfg.rmsWindowMs);
}

}  // namespace vstdelayest::measure
