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
#include "LegatoOnsetDetector.h"

#include <algorithm>
#include <cmath>

#include <juce_dsp/juce_dsp.h>

#include "../analysis/ArrivalDetector.h"
#include "../app/Utf8.h"

namespace vstdelayest::measure
{

namespace
{

/** Fold a multi-channel buffer to mono with 1/N averaging.  Same recipe
 *  used elsewhere (CellInspectorWindow / OnsetDetector) so detectors and
 *  visualisations remain unit-consistent. */
juce::AudioBuffer<float> foldToMono (const juce::AudioBuffer<float>& buf)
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

/** Compute mono-averaged RMS over [startSample, endSample) without allocating. */
float computeRmsInRange (const juce::AudioBuffer<float>& buf,
                         int                             startSample,
                         int                             endSample) noexcept
{
    const int n  = buf.getNumSamples();
    const int ch = buf.getNumChannels();
    const int lo = std::clamp (startSample, 0, n);
    const int hi = std::clamp (endSample, lo, n);
    if (ch <= 0 || hi <= lo)
        return 0.0f;

    const float invCh = 1.0f / static_cast<float> (ch);
    double sumSq = 0.0;
    for (int i = lo; i < hi; ++i)
    {
        float s = 0.0f;
        for (int c = 0; c < ch; ++c)
            s += buf.getSample (c, i);
        s *= invCh;
        sumSq += static_cast<double> (s) * static_cast<double> (s);
    }
    return static_cast<float> (std::sqrt (sumSq / static_cast<double> (hi - lo)));
}

/** Return true when @p buf had audible Note-1 signal before @p searchStart
 *  (RMS >= -60 dBFS) but drops to silence in the post-transition steady-state
 *  region — characteristic of out-of-range / unmapped Note-2 cells.
 *  Requires BOTH an absolute floor (< -60 dBFS) AND a large relative drop from
 *  Note 1 (>= 26 dB below Note 1, or true digital silence < -80 dBFS), so
 *  quiet pp/p passages (e.g. Spitfire Chamber Strings at CC1=40 hovering
 *  around -58 to -61 dBFS) are not falsely rejected as silent.
 *  Synthetic pitch-only buffers (all-zero audio) return false so unit tests
 *  with silent dummy buffers are unaffected. */
bool isNote2Silent (const juce::AudioBuffer<float>& buf,
                    int                             searchStart,
                    int                             sampleRate) noexcept
{
    const int n = buf.getNumSamples();
    if (n <= 0 || sampleRate <= 0 || searchStart <= 0 || searchStart >= n)
        return false;

    constexpr float kSilenceRms        = 1.0e-3f;  // -60 dBFS
    constexpr float kDigitalSilenceRms = 1.0e-4f;  // -80 dBFS
    constexpr float kMaxRelativeRatio  = 0.05f;    // -26 dB drop from Note 1
    const int preStart = std::max (0, searchStart - (sampleRate * 500) / 1000);
    const float preRms = computeRmsInRange (buf, preStart, searchStart);
    if (preRms < kSilenceRms)
        return false;

    const int remaining = n - searchStart;
    const int postStart = searchStart + std::min ((sampleRate * 400) / 1000, remaining / 2);
    const int postEnd   = std::min (n, searchStart + (sampleRate * 1500) / 1000);
    if (postEnd <= postStart)
        return false;

    const float postRms = computeRmsInRange (buf, postStart, postEnd);
    return postRms < kDigitalSilenceRms
           || (postRms < kSilenceRms && postRms < preRms * kMaxRelativeRatio);
}

/** Return true when at least two valid pitch frames at or after @p startSec
 *  move meaningfully toward @p note2 (>= min(50c, 50% of interval) in the
 *  direction of note2 - note1).  Returns true unconditionally on unison. */
bool hasPitchMovedTowardNote2 (const std::vector<analysis::PitchFrame>& cleaned,
                               int                                      note1,
                               int                                      note2,
                               double                                   startSec) noexcept
{
    if (note1 == note2)
        return true;
    const double dir = (note2 > note1) ? 1.0 : -1.0;
    const double minMoveCents = std::min (
        50.0, 0.5 * std::abs (100.0 * static_cast<double> (note2 - note1)));
    int movedCount = 0;
    for (const auto& f : cleaned)
    {
        if (f.timeSeconds < startSec || f.frequencyHz <= 0.0f)
            continue;
        const double cents = analysis::ArrivalDetector::centsFromTarget (f.frequencyHz, note1);
        if (dir * cents >= minMoveCents)
        {
            if (++movedCount >= 2)
                return true;
        }
    }
    return false;
}

int frameTimeToSample (double timeSec, int sampleRate) noexcept
{
    return static_cast<int> (std::round (timeSec * sampleRate));
}

std::vector<float> makeHannWindow (int fftSize)
{
    std::vector<float> w (static_cast<std::size_t> (fftSize), 0.0f);
    if (fftSize <= 1)
    {
        if (fftSize == 1) w[0] = 1.0f;
        return w;
    }
    const float denom = static_cast<float> (fftSize - 1);
    for (int i = 0; i < fftSize; ++i)
    {
        w[static_cast<std::size_t> (i)] =
            0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi
                                     * static_cast<float> (i) / denom);
    }
    return w;
}

std::pair<int, int> harmonicBinRange (double centreHz,
                                      double centsBandFactor,
                                      int    fftSize,
                                      int    sampleRate)
{
    if (centreHz <= 0.0 || centreHz >= static_cast<double> (sampleRate) * 0.5)
        return { 1, 0 };
    const double lo = centreHz / centsBandFactor;
    const double hi = centreHz * centsBandFactor;
    const int loBin = std::max (1, static_cast<int> (std::floor (
        lo * static_cast<double> (fftSize) / static_cast<double> (sampleRate))));
    const int hiBin = std::min (fftSize / 2 - 1, static_cast<int> (std::ceil (
        hi * static_cast<double> (fftSize) / static_cast<double> (sampleRate))));
    return { loBin, hiBin };
}

/** Adapt the FFT order upward (up to 8192 samples) only when Note 1 and
 *  Note 2 fundamentals are closer than two FFT bins, while keeping the
 *  caller's hop size unchanged so time resolution is preserved. */
int chooseAdaptiveLegatoFftOrder (int    baseFftSize,
                                  double note1Hz,
                                  double note2Hz,
                                  int    sampleRate,
                                  int    numSamples) noexcept
{
    int order = juce::roundToInt (std::log2 (std::max (16, baseFftSize)));
    constexpr int kMaxAdaptiveOrder = 13;  // 8192 samples
    const double deltaHz = std::abs (note2Hz - note1Hz);
    if (deltaHz <= 0.0 || sampleRate <= 0)
        return order;

    while (order < kMaxAdaptiveOrder)
    {
        const int fftSize = 1 << order;
        const double twoBinsHz = 2.0 * static_cast<double> (sampleRate)
                                 / static_cast<double> (fftSize);
        if (deltaHz >= twoBinsHz)
            break;
        // Require the buffer to hold at least two full windows at the
        // candidate size so frame centres still span the transition region.
        if ((fftSize << 1) * 2 > numSamples)
            break;
        ++order;
    }
    return order;
}

/** Collect sorted, unique FFT bin indices around @p targetHz's first
 *  @p harmonics partials, excluding at the FFT bin level any bin within
 *  ±@p bandCents + ±1 bin margin of @p otherHz's harmonics `1..harmonics*2`.
 *  When all target bins are excluded (e.g. an ascending octave or unison),
 *  @p allOverlapped is set to true and all target bins are returned so the
 *  caller can apply pre-transition template subtraction or odd-harmonic
 *  fallback. */
std::vector<int> collectHarmonicBins (double targetHz,
                                      double otherHz,
                                      int    harmonics,
                                      float  bandCents,
                                      int    fftSize,
                                      int    sampleRate,
                                      bool&  allOverlapped)
{
    const int numBins = fftSize / 2;
    const double centsBandFactor = std::pow (2.0, static_cast<double> (bandCents) / 1200.0);

    std::vector<bool> excluded (static_cast<std::size_t> (numBins), false);
    if (otherHz > 0.0)
    {
        for (int hOther = 1; hOther <= harmonics * 2; ++hOther)
        {
            const double otherFreq = otherHz * static_cast<double> (hOther);
            const auto rg = harmonicBinRange (otherFreq, centsBandFactor, fftSize, sampleRate);
            if (rg.first > rg.second)
                continue;
            const int lo = std::max (1, rg.first - 1);
            const int hi = std::min (numBins - 1, rg.second + 1);
            for (int k = lo; k <= hi; ++k)
                excluded[static_cast<std::size_t> (k)] = true;
        }
    }

    std::vector<int> allBins;
    std::vector<int> nonOverlappingBins;
    for (int h = 1; h <= harmonics; ++h)
    {
        const double freq = targetHz * static_cast<double> (h);
        const auto rg = harmonicBinRange (freq, centsBandFactor, fftSize, sampleRate);
        if (rg.first > rg.second)
            continue;
        for (int k = rg.first; k <= rg.second; ++k)
        {
            allBins.push_back (k);
            if (! excluded[static_cast<std::size_t> (k)])
                nonOverlappingBins.push_back (k);
        }
    }

    auto dedup = [] (std::vector<int>& v)
    {
        std::sort (v.begin(), v.end());
        v.erase (std::unique (v.begin(), v.end()), v.end());
    };
    dedup (allBins);
    dedup (nonOverlappingBins);

    allOverlapped = nonOverlappingBins.empty() && ! allBins.empty();
    return nonOverlappingBins.empty() ? allBins : nonOverlappingBins;
}

/** Collect per-harmonic FFT bin lists around @p targetHz's first @p harmonics
 *  partials, excluding at the FFT bin level any bin within ±@p bandCents +
 *  ±1 bin margin of @p otherHz's harmonics `1..harmonics*2`.  Summing energy
 *  within each harmonic band makes the resulting trace invariant to in-band
 *  vibrato oscillations (even on high harmonics where ±35c spans many bins).
 *  When every target bin is excluded (e.g. an ascending octave or unison),
 *  @p allOverlapped is set to true and all target harmonic bands are returned
 *  so the caller can apply pre-transition template subtraction. */
std::vector<std::vector<int>> collectHarmonicBands (double targetHz,
                                                    double otherHz,
                                                    int    harmonics,
                                                    float  bandCents,
                                                    int    fftSize,
                                                    int    sampleRate,
                                                    bool&  allOverlapped)
{
    const int numBins = fftSize / 2;
    const double centsBandFactor = std::pow (2.0, static_cast<double> (bandCents) / 1200.0);

    std::vector<bool> excluded (static_cast<std::size_t> (numBins), false);
    if (otherHz > 0.0)
    {
        for (int hOther = 1; hOther <= harmonics * 2; ++hOther)
        {
            const double otherFreq = otherHz * static_cast<double> (hOther);
            const auto rg = harmonicBinRange (otherFreq, centsBandFactor, fftSize, sampleRate);
            if (rg.first > rg.second)
                continue;
            const int lo = std::max (1, rg.first - 1);
            const int hi = std::min (numBins - 1, rg.second + 1);
            for (int k = lo; k <= hi; ++k)
                excluded[static_cast<std::size_t> (k)] = true;
        }
    }

    std::vector<std::vector<int>> allBands;
    std::vector<std::vector<int>> cleanBands;
    for (int h = 1; h <= harmonics; ++h)
    {
        const double freq = targetHz * static_cast<double> (h);
        const auto rg = harmonicBinRange (freq, centsBandFactor, fftSize, sampleRate);
        if (rg.first > rg.second)
            continue;
        std::vector<int> allBand;
        std::vector<int> cleanBand;
        for (int k = rg.first; k <= rg.second; ++k)
        {
            allBand.push_back (k);
            if (! excluded[static_cast<std::size_t> (k)])
                cleanBand.push_back (k);
        }
        if (! allBand.empty())
            allBands.push_back (std::move (allBand));
        if (! cleanBand.empty())
            cleanBands.push_back (std::move (cleanBand));
    }

    allOverlapped = cleanBands.empty() && ! allBands.empty();
    return cleanBands.empty() ? allBands : cleanBands;
}

float computeBinMagnitude (const std::vector<float>& work, int k) noexcept
{
    const float re = work[static_cast<std::size_t> (2 * k)];
    const float im = work[static_cast<std::size_t> (2 * k + 1)];
    return std::sqrt (re * re + im * im);
}

float logCompressMagnitude (float mag, int fftSize) noexcept
{
    // Normalise by the Hann window coherent gain (fftSize / 4) so
    // adaptive FFT sizes (2048 -> 4096 -> 8192) don't push log-compression
    // into early saturation and bias flux onset timing.  Combined with
    // search-window peak normalisation of the input audio, log1p(6 * normMag)
    // stays velocity-invariant even on quiet (-40 dBFS) patches without
    // saturating long adaptive Hann windows.
    const float normMag = mag / std::max (1.0f, static_cast<float> (fftSize) * 0.25f);
    return std::log1p (6.0f * normMag);
}

float legatoPercentileValue (std::vector<float> vals, int pct)
{
    if (vals.empty()) return 0.0f;
    const std::size_t idx = std::min (
        vals.size() - 1u,
        (vals.size() * static_cast<std::size_t> (std::clamp (pct, 0, 100))) / 100u);
    std::nth_element (vals.begin(), vals.begin() + static_cast<std::ptrdiff_t> (idx), vals.end());
    return vals[idx];
}

struct BridgedPitchContour
{
    std::vector<double> cents;
    std::vector<bool>   ok;
};

/** Filter octave errors, apply a zero-phase 3-point median filter over
 *  valid frames, and linearly bridge interior unvoiced/low-confidence gaps
 *  so downstream derivative and transition-anchor logic see a clean,
 *  zero-lag contour on the original frame time grid. */
BridgedPitchContour buildBridgedSmoothedCents (
    const std::vector<analysis::PitchFrame>& rawFrames,
    int                                      note2MidiNote,
    std::optional<int>                       note1MidiNote)
{
    const auto frames = note1MidiNote.has_value()
        ? filterPitchOctaveErrors (rawFrames, *note1MidiNote, note2MidiNote)
        : filterPitchOctaveErrors (rawFrames);

    BridgedPitchContour out;
    out.cents.assign (frames.size(), 0.0);
    out.ok.assign (frames.size(), false);
    if (frames.empty())
        return out;

    std::vector<double> rawCents (frames.size(), 0.0);
    std::vector<std::size_t> validIdx;
    validIdx.reserve (frames.size());
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        if (frames[i].frequencyHz > 0.0f)
        {
            rawCents[i] = analysis::ArrivalDetector::centsFromTarget (
                frames[i].frequencyHz, note2MidiNote);
            validIdx.push_back (i);
        }
    }

    // Zero-phase 3-point median filter over consecutive valid frames.
    for (std::size_t k = 0; k < validIdx.size(); ++k)
    {
        const std::size_t idx = validIdx[k];
        if (k > 0 && k + 1 < validIdx.size())
        {
            double a = rawCents[validIdx[k - 1]];
            double b = rawCents[idx];
            double c = rawCents[validIdx[k + 1]];
            if (a > b) std::swap (a, b);
            if (b > c) std::swap (b, c);
            if (a > b) std::swap (a, b);
            out.cents[idx] = b;
        }
        else
        {
            out.cents[idx] = rawCents[idx];
        }
        out.ok[idx] = true;
    }

    // Linearly bridge interior gaps between consecutive valid frames.
    for (std::size_t k = 0; k + 1 < validIdx.size(); ++k)
    {
        const std::size_t a = validIdx[k];
        const std::size_t b = validIdx[k + 1];
        if (b <= a + 1) continue;
        const double ta = frames[a].timeSeconds;
        const double tb = frames[b].timeSeconds;
        const double dt = tb - ta;
        if (dt <= 0.0) continue;
        for (std::size_t i = a + 1; i < b; ++i)
        {
            const double alpha = (frames[i].timeSeconds - ta) / dt;
            out.cents[i] = out.cents[a] + alpha * (out.cents[b] - out.cents[a]);
            out.ok[i]    = true;
        }
    }
    return out;
}

// ── PitchArrivalLegatoDetector ──────────────────────────────────────────────

class PitchArrivalLegatoDetector final : public LegatoOnsetDetector
{
public:
    PitchArrivalLegatoDetector (float centsTolerance, int sustainMs, float confidence)
        : tol (centsTolerance), sustainMsParam (sustainMs), conf (confidence) {}

    std::optional<int> findOnset (
        const std::vector<analysis::PitchFrame>& pitchFrames,
        const juce::AudioBuffer<float>& /*buf*/,
        int /*note1*/, int note2,
        int searchStart, int sampleRate) const override
    {
        if (pitchFrames.empty() || sampleRate <= 0)
            return std::nullopt;

        analysis::ArrivalDetector::Options opts;
        opts.confidenceThreshold = conf;
        opts.centsTolerance      = tol;
        opts.minSustainedSeconds = sustainMsParam / 1000.0;

        const double startSec = static_cast<double> (searchStart) / sampleRate;
        const auto arrival = analysis::ArrivalDetector::firstArrivalTime (
            pitchFrames, note2, startSec, opts);
        if (! arrival.has_value())
            return std::nullopt;
        return searchStart + frameTimeToSample (*arrival, sampleRate);
    }
    const char* name() const noexcept override
    {
        return toString (LegatoOnsetDetectorKind::PitchArrival);
    }
private:
    float tol;
    int   sustainMsParam;
    float conf;
};

// ── PitchDepartureLegatoDetector ────────────────────────────────────────────

class PitchDepartureLegatoDetector final : public LegatoOnsetDetector
{
public:
    PitchDepartureLegatoDetector (float centsTolerance, float confidence)
        : tol (centsTolerance), conf (confidence) {}

    std::optional<int> findOnset (
        const std::vector<analysis::PitchFrame>& pitchFrames,
        const juce::AudioBuffer<float>& buf,
        int note1, int note2,
        int searchStart, int sampleRate) const override
    {
        if (pitchFrames.empty() || sampleRate <= 0)
            return std::nullopt;
        const double startSec = static_cast<double> (searchStart) / sampleRate;

        if (note1 != note2 && isNote2Silent (buf, searchStart, sampleRate))
            return std::nullopt;

        // Filter octave/subharmonic glitches first so a single bad YIN frame
        // cannot masquerade as a departure.
        const auto cleaned = filterPitchOctaveErrors (pitchFrames, note1, note2);
        if (note1 != note2 && ! hasPitchMovedTowardNote2 (cleaned, note1, note2, startSec))
            return std::nullopt;

        const bool   directed = (note1 != note2);
        const double dir      = (note2 > note1) ? 1.0 : -1.0;

        auto onNote1 = [this, note1] (const analysis::PitchFrame& f)
        {
            if (f.confidence < conf || f.frequencyHz <= 0.0f) return false;
            const double cents = analysis::ArrivalDetector::centsFromTarget (
                f.frequencyHz, note1);
            return std::abs (cents) <= tol;
        };

        // A frame counts as "departed" if pitch tracking loses lock during the
        // slide OR confidently moves past ±tol in the direction of note2 (when
        // note1 != note2; unsigned fallback on unison).  Confident vibrato in
        // the opposite direction of note2 is ignored.
        auto isDeparted = [this, note1, directed, dir, &onNote1] (const analysis::PitchFrame& f)
        {
            if (! directed)
                return ! onNote1 (f);
            if (f.confidence < conf || f.frequencyHz <= 0.0f)
                return true;
            const double cents = analysis::ArrivalDetector::centsFromTarget (
                f.frequencyHz, note1);
            return (dir * cents) > tol;
        };

        // Require at least 2 consecutive departed frames (returning the FIRST
        // frame of the sustained departure so zero latency bias is added).
        bool sawNote1 = false;
        for (std::size_t i = 0; i < cleaned.size(); ++i)
        {
            if (onNote1 (cleaned[i]))
            {
                sawNote1 = true;
            }
            else if (sawNote1
                     && cleaned[i].timeSeconds >= startSec
                     && isDeparted (cleaned[i])
                     && i + 1 < cleaned.size()
                     && isDeparted (cleaned[i + 1]))
            {
                return frameTimeToSample (cleaned[i].timeSeconds, sampleRate);
            }
        }
        return std::nullopt;
    }
    const char* name() const noexcept override
    {
        return toString (LegatoOnsetDetectorKind::PitchDeparture);
    }
private:
    float tol;
    float conf;
};

// ── PitchMidpointCrossingLegatoDetector ─────────────────────────────────────

class PitchMidpointCrossingLegatoDetector final : public LegatoOnsetDetector
{
public:
    explicit PitchMidpointCrossingLegatoDetector (float confidence) : conf (confidence) {}

    std::optional<int> findOnset (
        const std::vector<analysis::PitchFrame>& pitchFrames,
        const juce::AudioBuffer<float>& /*buf*/,
        int note1, int note2,
        int searchStart, int sampleRate) const override
    {
        if (pitchFrames.empty() || sampleRate <= 0 || note1 == note2)
            return std::nullopt;
        // Midpoint in cents relative to note 2: half the interval, with
        // the sign of (note1 → note2).  E.g. note1=60, note2=62 → midpoint
        // = note 61, which is −100 ¢ from note 2.  Frames whose cents
        // relative to note 2 are on note-2's side of the midpoint count
        // as crossings.
        const double midpointCentsFromNote2 = -50.0 * (note2 - note1);
        const bool   ascending              = note2 > note1;
        const double startSec               = static_cast<double> (searchStart) / sampleRate;
        // Confidence isn't gated — YIN drops confidence during a slide
        // but the pitch values themselves are usable.  However YIN also
        // emits occasional octave-error glitches (subharmonic lock-in),
        // and those WOULD lie on note-2's side numerically (e.g. a
        // +1400-cents glitch passes any "above midpoint" test).  Run
        // the data through the octave-error filter first so glitches
        // can't fire the detector prematurely.
        juce::ignoreUnused (conf);
        const auto cleaned = filterPitchOctaveErrors (pitchFrames, note1, note2);
        for (const auto& f : cleaned)
        {
            if (f.timeSeconds < startSec) continue;
            if (f.frequencyHz <= 0.0f) continue;
            const double cents = analysis::ArrivalDetector::centsFromTarget (
                f.frequencyHz, note2);
            // On note-2's side: cents is closer to 0 than midpoint.
            // Ascending: midpoint negative; on-side means cents > midpoint.
            // Descending: midpoint positive; on-side means cents < midpoint.
            const bool crossed = ascending ? (cents >= midpointCentsFromNote2)
                                              : (cents <= midpointCentsFromNote2);
            if (crossed)
                return frameTimeToSample (f.timeSeconds, sampleRate);
        }
        return std::nullopt;
    }
    const char* name() const noexcept override
    {
        return toString (LegatoOnsetDetectorKind::PitchMidpointCrossing);
    }
private:
    float conf;
};

// ── PitchSlopePeakLegatoDetector ────────────────────────────────────────────

class PitchSlopePeakLegatoDetector final : public LegatoOnsetDetector
{
public:
    PitchSlopePeakLegatoDetector (float dtPeakFraction, float confidence)
        : frac (std::clamp (dtPeakFraction, 0.01f, 1.0f)), conf (confidence) {}

    std::optional<int> findOnset (
        const std::vector<analysis::PitchFrame>& pitchFrames,
        const juce::AudioBuffer<float>& buf,
        int note1, int note2,
        int searchStart, int sampleRate) const override
    {
        if (pitchFrames.empty() || sampleRate <= 0)
            return std::nullopt;
        if (note1 != note2 && isNote2Silent (buf, searchStart, sampleRate))
            return std::nullopt;
        const auto slope = computePitchSlope (pitchFrames, note2, conf, note1);
        if (slope.size() != pitchFrames.size())
            return std::nullopt;
        const double startSec = static_cast<double> (searchStart) / sampleRate;
        std::size_t startIdx = pitchFrames.size();
        for (std::size_t i = 0; i < pitchFrames.size(); ++i)
        {
            if (pitchFrames[i].timeSeconds >= startSec)
            {
                startIdx = i;
                break;
            }
        }
        if (startIdx >= pitchFrames.size())
            return std::nullopt;

        // Anchor peak selection to the positive-slope lobe containing the
        // smoothed midpoint crossing (when note1 != note2 and a crossing
        // exists).  That rejects earlier Note-1 vibrato cycles even when a
        // slow 1-semitone slur has a smaller instantaneous slope than the
        // vibrato.
        std::optional<std::size_t> peakIdx;
        float peak = 0.0f;

        if (note1 != note2)
        {
            const auto contour = buildBridgedSmoothedCents (pitchFrames, note2, note1);
            const double midpointCents = -50.0 * static_cast<double> (note2 - note1);
            const bool ascending = note2 > note1;
            bool seenNote1Side = false;
            bool onNote1Side   = false;
            std::optional<std::size_t> firstCrossedIdx;
            std::optional<std::size_t> lastTransitionIdx;
            for (std::size_t i = startIdx; i < pitchFrames.size(); ++i)
            {
                if (! contour.ok[i]) continue;
                const bool crossed = ascending ? (contour.cents[i] >= midpointCents)
                                               : (contour.cents[i] <= midpointCents);
                if (! crossed)
                {
                    seenNote1Side = true;
                    onNote1Side   = true;
                }
                else
                {
                    if (! firstCrossedIdx.has_value())
                        firstCrossedIdx = i;
                    if (onNote1Side)
                    {
                        lastTransitionIdx = i;
                        onNote1Side       = false;
                    }
                }
            }
            const auto midIdx = lastTransitionIdx.has_value()
                                    ? lastTransitionIdx
                                    : (seenNote1Side ? std::optional<std::size_t> {} : firstCrossedIdx);
            if (midIdx.has_value())
            {
                std::size_t seed = *midIdx;
                if (slope[seed] <= 0.0f && seed > startIdx && slope[seed - 1] > 0.0f)
                    --seed;
                if (slope[seed] > 0.0f)
                {
                    std::size_t lobeStart = seed;
                    while (lobeStart > startIdx && slope[lobeStart - 1] > 0.0f)
                        --lobeStart;
                    std::size_t lobeEnd = seed;
                    while (lobeEnd + 1 < pitchFrames.size() && slope[lobeEnd + 1] > 0.0f)
                        ++lobeEnd;
                    for (std::size_t i = lobeStart; i <= lobeEnd; ++i)
                    {
                        if (slope[i] > peak)
                        {
                            peak    = slope[i];
                            peakIdx = i;
                        }
                    }
                }
            }
        }

        // Fallback when unison or no midpoint crossing was observed: global
        // post-searchStart peak.  For non-unison intervals, require that pitch
        // actually moved meaningfully toward note2 so silent/unmapped Note-2
        // cells don't fire on Note-1 vibrato slope peaks.
        if (! peakIdx.has_value())
        {
            if (note1 != note2)
            {
                const auto cleaned = filterPitchOctaveErrors (pitchFrames, note1, note2);
                if (! hasPitchMovedTowardNote2 (cleaned, note1, note2, startSec))
                    return std::nullopt;
            }
            for (std::size_t i = startIdx; i < pitchFrames.size(); ++i)
            {
                if (slope[i] > peak)
                {
                    peak    = slope[i];
                    peakIdx = i;
                }
            }
        }

        if (! peakIdx.has_value() || peak <= 0.0f)
            return std::nullopt;

        // Walk backward from the transition peak to the leading edge of its
        // threshold crossing so earlier vibrato lobes cannot hijack onset.
        const float threshold = peak * frac;
        std::size_t onsetIdx = *peakIdx;
        while (onsetIdx > startIdx && slope[onsetIdx - 1] >= threshold)
            --onsetIdx;
        return frameTimeToSample (pitchFrames[onsetIdx].timeSeconds, sampleRate);
    }
    const char* name() const noexcept override
    {
        return toString (LegatoOnsetDetectorKind::PitchSlopePeak);
    }
private:
    float frac;
    float conf;
};

// ── Template-progress plausibility gate for TargetedSpectralFlux ────────────

/** Estimate the legato transition point from the broadband log-magnitude
 *  spectrum progress between a Note-1 steady-state template T1 and a Note-2
 *  steady-state template T2 (40–6000 Hz, 4096-pt Hann STFT, 5 ms hop).
 *
 *  For each frame, p(t) = ||L(t) - T1|| / (||L(t) - T1|| + ||L(t) - T2||)
 *  moves monotonically from ~0 on Note 1 to ~1 on Note 2.  Normalised by its
 *  pre-transition and post-transition medians, the first 0.35 upward crossing
 *  confirmed to reach >= 0.70 within 700 ms gives a swell-invariant transition
 *  estimate.  Used by TargetedSpectralFlux as a plausibility gate: if raw TSF
 *  fires > 100 ms later than template progress (e.g. a low-register or wet-hall
 *  gradual crossfade where flux latches onto a late bow swell), we fall back
 *  to this estimate. */
std::optional<int> computeTemplateProgressEstimate (
    const juce::AudioBuffer<float>& buf,
    int                             searchStart,
    int                             sampleRate)
{
    const int n = buf.getNumSamples();
    if (n <= 0 || sampleRate <= 0 || searchStart <= 0 || searchStart >= n)
        return std::nullopt;

    const double sr          = static_cast<double> (sampleRate);
    const double availPreMs  = (static_cast<double> (searchStart) * 1000.0) / sr;
    const double availPostMs = (static_cast<double> (n - searchStart) * 1000.0) / sr;
    if (availPreMs < 200.0 || availPostMs < 500.0)
        return std::nullopt;

    constexpr int    kFftOrder = 12;
    constexpr int    kFftSize  = 1 << kFftOrder;  // 4096
    constexpr int    kHalfFft  = kFftSize / 2;
    const int        hop       = std::max (1, sampleRate / 200);  // 5 ms
    const double     halfFftMs = (static_cast<double> (kHalfFft) * 1000.0) / sr;

    constexpr double kPreMs    = 400.0;
    const double     postToMs  = std::min (900.0, std::max (500.0, availPostMs - 150.0));
    const double     postFromMs = std::max (200.0, postToMs - 400.0);

    const int r0 = std::max (0, searchStart - static_cast<int> (std::llround ((kPreMs + 100.0) * sr / 1000.0)));
    const int r1 = std::min (n, searchStart + static_cast<int> (std::llround ((postToMs + 100.0) * sr / 1000.0)));
    if (r1 - r0 < kFftSize)
        return std::nullopt;

    const int kLo = std::max (1, static_cast<int> (std::ceil (40.0 * static_cast<double> (kFftSize) / sr)));
    const int kHi = std::min (kHalfFft, static_cast<int> (std::floor (6000.0 * static_cast<double> (kFftSize) / sr)));
    if (kHi < kLo)
        return std::nullopt;
    const std::size_t numBins = static_cast<std::size_t> (kHi - kLo + 1);

    const auto mono   = foldToMono (buf);
    const auto* x     = mono.getReadPointer (0);
    const auto window = makeHannWindow (kFftSize);
    juce::dsp::FFT fft (kFftOrder);
    std::vector<float> work (static_cast<std::size_t> (kFftSize) * 2u, 0.0f);

    const int numFrames = (r1 - r0 - kFftSize) / hop + 1;
    if (numFrames < 4)
        return std::nullopt;

    std::vector<double> timesMs;
    timesMs.reserve (static_cast<std::size_t> (numFrames));
    std::vector<float> mags (static_cast<std::size_t> (numFrames) * numBins, 0.0f);
    float magPeak = 0.0f;

    for (int f = 0; f < numFrames; ++f)
    {
        const int s = r0 + f * hop;
        for (int i = 0; i < kFftSize; ++i)
            work[static_cast<std::size_t> (i)] =
                x[s + i] * window[static_cast<std::size_t> (i)];
        std::fill (work.begin() + kFftSize, work.end(), 0.0f);
        fft.performRealOnlyForwardTransform (work.data());

        const double tMs = (static_cast<double> ((s + kHalfFft) - searchStart) * 1000.0) / sr;
        timesMs.push_back (tMs);

        float* row = mags.data() + static_cast<std::size_t> (f) * numBins;
        for (int k = kLo; k <= kHi; ++k)
        {
            const float re = work[static_cast<std::size_t> (2 * k)];
            const float im = work[static_cast<std::size_t> (2 * k + 1)];
            const float m  = std::hypot (re, im);
            row[static_cast<std::size_t> (k - kLo)] = m;
            if (m > magPeak) magPeak = m;
        }
    }

    if (magPeak < 1.0e-12f)
        return std::nullopt;

    const float scale = 100.0f / magPeak;
    for (float& m : mags)
        m = std::log1p (m * scale);

    std::vector<double> t1 (numBins, 0.0);
    std::vector<double> t2 (numBins, 0.0);
    int c1 = 0;
    int c2 = 0;
    for (int f = 0; f < numFrames; ++f)
    {
        const double tMs = timesMs[static_cast<std::size_t> (f)];
        const float* row = mags.data() + static_cast<std::size_t> (f) * numBins;
        if (tMs >= -kPreMs && tMs <= -halfFftMs)
        {
            for (std::size_t b = 0; b < numBins; ++b)
                t1[b] += static_cast<double> (row[b]);
            ++c1;
        }
        else if (tMs >= postFromMs && tMs <= postToMs)
        {
            for (std::size_t b = 0; b < numBins; ++b)
                t2[b] += static_cast<double> (row[b]);
            ++c2;
        }
    }
    if (c1 < 2 || c2 < 2)
        return std::nullopt;

    const double invC1 = 1.0 / static_cast<double> (c1);
    const double invC2 = 1.0 / static_cast<double> (c2);
    for (std::size_t b = 0; b < numBins; ++b)
    {
        t1[b] *= invC1;
        t2[b] *= invC2;
    }

    std::vector<double> progress (static_cast<std::size_t> (numFrames), 0.0);
    for (int f = 0; f < numFrames; ++f)
    {
        const float* row = mags.data() + static_cast<std::size_t> (f) * numBins;
        double s1 = 0.0;
        double s2 = 0.0;
        for (std::size_t b = 0; b < numBins; ++b)
        {
            const double v  = static_cast<double> (row[b]);
            const double d1 = v - t1[b];
            const double d2 = v - t2[b];
            s1 += d1 * d1;
            s2 += d2 * d2;
        }
        const double dist1 = std::sqrt (s1);
        const double dist2 = std::sqrt (s2);
        progress[static_cast<std::size_t> (f)] = dist1 / (dist1 + dist2 + 1.0e-12);
    }

    auto medianOf = [] (std::vector<double>& v) -> double
    {
        const std::size_t mid = v.size() / 2u;
        std::nth_element (v.begin(), v.begin() + static_cast<std::ptrdiff_t> (mid), v.end());
        if (v.size() % 2u == 1u)
            return v[mid];
        const double hi = v[mid];
        const double lo = *std::max_element (v.begin(), v.begin() + static_cast<std::ptrdiff_t> (mid));
        return 0.5 * (lo + hi);
    };

    const double tLast = timesMs.back();
    std::vector<double> preVals;
    std::vector<double> postVals;
    for (int f = 0; f < numFrames; ++f)
    {
        const double tMs = timesMs[static_cast<std::size_t> (f)];
        if (tMs >= -300.0 && tMs <= -40.0)
            preVals.push_back (progress[static_cast<std::size_t> (f)]);
        if (tMs >= tLast - 400.0)
            postVals.push_back (progress[static_cast<std::size_t> (f)]);
    }
    if (preVals.empty() || postVals.empty())
        return std::nullopt;

    const double lo = medianOf (preVals);
    const double hi = medianOf (postVals);
    if (hi - lo < 1.0e-4)
        return std::nullopt;

    const double invSpan = 1.0 / (hi - lo);
    std::vector<double> q (static_cast<std::size_t> (numFrames), 0.0);
    for (int f = 0; f < numFrames; ++f)
        q[static_cast<std::size_t> (f)] = (progress[static_cast<std::size_t> (f)] - lo) * invSpan;

    constexpr double kCrossThresh   = 0.35;
    constexpr double kConfirmThresh = 0.70;
    constexpr double kMaxSearchMs   = 700.0;

    for (int f = 0; f < numFrames; ++f)
    {
        const double tMs = timesMs[static_cast<std::size_t> (f)];
        if (tMs < 0.0) continue;
        if (tMs > kMaxSearchMs) break;
        if (q[static_cast<std::size_t> (f)] < kCrossThresh) continue;

        bool confirmed = false;
        for (int g = f; g < numFrames && timesMs[static_cast<std::size_t> (g)] <= kMaxSearchMs; ++g)
        {
            if (q[static_cast<std::size_t> (g)] >= kConfirmThresh)
            {
                confirmed = true;
                break;
            }
        }
        if (! confirmed)
            return std::nullopt;

        double crossMs = tMs;
        if (f > 0 && q[static_cast<std::size_t> (f - 1)] < kCrossThresh)
        {
            const double q0 = q[static_cast<std::size_t> (f - 1)];
            const double q1 = q[static_cast<std::size_t> (f)];
            const double t0 = timesMs[static_cast<std::size_t> (f - 1)];
            const double alpha = (q1 > q0) ? ((kCrossThresh - q0) / (q1 - q0)) : 0.0;
            crossMs = std::max (0.0, t0 + std::clamp (alpha, 0.0, 1.0) * (tMs - t0));
        }
        return searchStart + static_cast<int> (std::llround (crossMs * sr / 1000.0));
    }

    return std::nullopt;
}

// ── TargetedSpectralFluxLegatoDetector ──────────────────────────────────────

class TargetedSpectralFluxLegatoDetector final : public LegatoOnsetDetector
{
public:
    TargetedSpectralFluxLegatoDetector (const LegatoOnsetDetectorConfig& cfgIn)
        : cfg (cfgIn), frac (std::clamp (cfgIn.fluxDtPeakFraction, 0.01f, 1.0f)) {}

    std::optional<int> findOnset (
        const std::vector<analysis::PitchFrame>& /*pitchFrames*/,
        const juce::AudioBuffer<float>& buf,
        int note1, int note2,
        int searchStart, int sampleRate) const override
    {
        if (note1 != note2 && isNote2Silent (buf, searchStart, sampleRate))
            return std::nullopt;

        const auto frames = computeTargetedSpectralFlux (
            buf, note1, note2, searchStart, sampleRate, cfg);
        if (frames.size() < 2) return std::nullopt;

        // Bound the peak-search window to the actual transition region so late
        // sustain bow changes or swells (e.g. +1400 ms) cannot dwarf the real
        // legato transition.  Stop once HarmonicEnergyBalance has settled at
        // >= 0.65 for 100 ms, clamped to [searchStart+250ms, searchStart+1000ms].
        const int minEndSample = searchStart + (sampleRate * 250) / 1000;
        const int maxEndSample = searchStart + (sampleRate * 1000) / 1000;
        int searchEndSample = maxEndSample;

        std::vector<LegatoTraceFrame> balFrames;
        if (note1 != note2)
        {
            balFrames = computeHarmonicEnergyBalance (
                buf, note1, note2, searchStart, sampleRate, cfg);
            constexpr float  kSettledBalance    = 0.65f;
            constexpr double kSettledSustainSec = 0.100;
            std::optional<double> highStartSec;
            for (const auto& bf : balFrames)
            {
                if (bf.sampleIndex < searchStart)
                    continue;
                if (bf.value >= kSettledBalance)
                {
                    if (! highStartSec.has_value())
                        highStartSec = bf.timeSeconds;
                    if (bf.timeSeconds - *highStartSec >= kSettledSustainSec)
                    {
                        const int settledSample = frameTimeToSample (bf.timeSeconds, sampleRate);
                        searchEndSample = std::clamp (settledSample, minEndSample, maxEndSample);
                        break;
                    }
                }
                else
                {
                    highStartSec.reset();
                }
            }
        }

        // Restrict the peak search to [searchStart, searchEndSample] so neither
        // Note-1's earlier attack nor late Note-2 sustain events anchor the peak.
        // Then select the *earliest* prominent lobe (peak >= max(threshold,
        // 0.4 * globalPeak)) that is confirmed by a genuine rise in Note-2's
        // HarmonicEnergyBalance (rejecting isolated pre-transition breath/chiff
        // spikes that drop back down before the actual pitch transition).
        std::size_t firstValid    = frames.size();
        std::size_t lastValid     = 0;
        std::size_t globalPeakIdx = 0;
        float       globalPeak    = 0.0f;
        for (std::size_t i = 0; i < frames.size(); ++i)
        {
            if (frames[i].sampleIndex < searchStart) continue;
            if (frames[i].sampleIndex > searchEndSample) break;
            if (firstValid == frames.size()) firstValid = i;
            lastValid = i;
            if (frames[i].value > globalPeak)
            {
                globalPeak    = frames[i].value;
                globalPeakIdx = i;
            }
        }
        constexpr float kMinFluxPeak = 0.015f;
        if (firstValid == frames.size() || globalPeak < kMinFluxPeak)
            return std::nullopt;

        // Decouple lobe SELECTION from anchor PLACEMENT inside the chosen lobe:
        // lobe boundaries and prominence always use fixed fractions of
        // globalPeak (0.25 floor, 0.30 minimum peak) + HarmonicEnergyBalance
        // confirmation, so raising fluxDtPeakFraction up to 1.0 (lobe peak)
        // never skips a genuine transition lobe in favour of a later swell.
        constexpr float kLobeFloorFrac   = 0.25f;
        constexpr float kLobeMinPeakFrac = 0.30f;
        const float     lobeFloor        = globalPeak * kLobeFloorFrac;
        const float     lobeMinPeak      = globalPeak * kLobeMinPeakFrac;

        auto lobeConfirmedByBalance = [&] (double lobePeakSec) -> bool
        {
            if (balFrames.empty())
                return true;

            // Two-stage balance confirmation:
            //   1) Within 100 ms of the flux peak, HarmonicEnergyBalance must
            //      already be climbing (>= 0.10), rejecting isolated
            //      pre-transition breath/chiff blips that sit near 0.00.
            //   2) Within 250 ms of the flux peak, HarmonicEnergyBalance must
            //      reach >= 0.25, allowing slow/wet expressive transitions
            //      where Note 1's reverb tail delays the 25% crossover.
            constexpr double kEarlyWindowSec = 0.100;
            constexpr float  kEarlyMinBal    = 0.10f;
            constexpr double kLateWindowSec  = 0.250;
            constexpr float  kLateMinBal     = 0.25f;
            bool  sawWindowFrame = false;
            float maxEarlyBal    = 0.0f;
            float maxLateBal     = 0.0f;
            for (const auto& bf : balFrames)
            {
                if (bf.timeSeconds < lobePeakSec)
                    continue;
                if (bf.timeSeconds > lobePeakSec + kLateWindowSec)
                    break;
                sawWindowFrame = true;
                if (bf.timeSeconds <= lobePeakSec + kEarlyWindowSec)
                    maxEarlyBal = std::max (maxEarlyBal, bf.value);
                maxLateBal = std::max (maxLateBal, bf.value);
            }
            if (! sawWindowFrame)
                return true;
            return maxEarlyBal >= kEarlyMinBal && maxLateBal >= kLateMinBal;
        };

        auto anchorInsideLobe = [&] (std::size_t lobeStart,
                                     std::size_t lobePeakIdx,
                                     float       lobePeak) -> int
        {
            const float anchorThresh = lobePeak * frac;
            std::size_t onsetIdx     = lobePeakIdx;
            while (onsetIdx > lobeStart && frames[onsetIdx - 1].value >= anchorThresh)
                --onsetIdx;
            return frames[onsetIdx].sampleIndex;
        };

        auto applyTemplatePlausibilityGate = [&] (int tsfSample) -> int
        {
            if (note1 == note2)
                return tsfSample;
            if (const auto tmplSample = computeTemplateProgressEstimate (buf, searchStart, sampleRate);
                tmplSample.has_value())
            {
                const int maxLagSamples = (sampleRate * 100) / 1000;
                if (tsfSample - *tmplSample > maxLagSamples)
                    return *tmplSample;
            }
            return tsfSample;
        };

        std::size_t i = firstValid;
        while (i <= lastValid)
        {
            if (frames[i].value < lobeFloor)
            {
                ++i;
                continue;
            }
            const std::size_t lobeStart = i;
            std::size_t lobePeakIdx = i;
            float lobePeak = frames[i].value;
            while (i + 1 <= lastValid && frames[i + 1].value >= lobeFloor)
            {
                ++i;
                if (frames[i].value > lobePeak)
                {
                    lobePeak    = frames[i].value;
                    lobePeakIdx = i;
                }
            }
            if (lobePeak >= lobeMinPeak
                && lobeConfirmedByBalance (frames[lobePeakIdx].timeSeconds))
            {
                return applyTemplatePlausibilityGate (
                    anchorInsideLobe (lobeStart, lobePeakIdx, lobePeak));
            }
            ++i;
        }

        std::size_t fallbackStart = globalPeakIdx;
        while (fallbackStart > firstValid && frames[fallbackStart - 1].value >= lobeFloor)
            --fallbackStart;
        return applyTemplatePlausibilityGate (
            anchorInsideLobe (fallbackStart, globalPeakIdx, globalPeak));
    }
    const char* name() const noexcept override
    {
        return toString (LegatoOnsetDetectorKind::TargetedSpectralFlux);
    }
private:
    LegatoOnsetDetectorConfig cfg;
    float                     frac;
};

// ── HarmonicEnergyBalanceLegatoDetector ─────────────────────────────────────

class HarmonicEnergyBalanceLegatoDetector final : public LegatoOnsetDetector
{
public:
    explicit HarmonicEnergyBalanceLegatoDetector (const LegatoOnsetDetectorConfig& cfgIn)
        : cfg (cfgIn),
          balanceThresh (std::clamp (cfgIn.balanceThreshold, 0.1f, 0.9f)) {}

    std::optional<int> findOnset (
        const std::vector<analysis::PitchFrame>& /*pitchFrames*/,
        const juce::AudioBuffer<float>& buf,
        int note1, int note2,
        int searchStart, int sampleRate) const override
    {
        if (note1 != note2 && isNote2Silent (buf, searchStart, sampleRate))
            return std::nullopt;
        const auto frames = computeHarmonicEnergyBalance (
            buf, note1, note2, searchStart, sampleRate, cfg);
        for (const auto& f : frames)
            if (f.sampleIndex >= searchStart && f.value >= balanceThresh)
                return f.sampleIndex;
        return std::nullopt;
    }

    const char* name() const noexcept override
    {
        return toString (LegatoOnsetDetectorKind::HarmonicEnergyBalance);
    }

private:
    LegatoOnsetDetectorConfig cfg;
    float                     balanceThresh;
};

}  // namespace

const char* toString (LegatoOnsetDetectorKind k) noexcept
{
    switch (k)
    {
        case LegatoOnsetDetectorKind::PitchArrival:          return "pitch_arrival";
        case LegatoOnsetDetectorKind::PitchDeparture:        return "pitch_departure";
        case LegatoOnsetDetectorKind::PitchMidpointCrossing: return "pitch_midpoint_crossing";
        case LegatoOnsetDetectorKind::PitchSlopePeak:        return "pitch_slope_peak";
        case LegatoOnsetDetectorKind::TargetedSpectralFlux:  return "targeted_spectral_flux";
        case LegatoOnsetDetectorKind::HarmonicEnergyBalance: return "harmonic_energy_balance";
    }
    return "targeted_spectral_flux";
}

std::optional<LegatoOnsetDetectorKind> legatoOnsetDetectorKindFromString (const std::string& s) noexcept
{
    if (s == "pitch_arrival")           return LegatoOnsetDetectorKind::PitchArrival;
    if (s == "pitch_departure")         return LegatoOnsetDetectorKind::PitchDeparture;
    if (s == "pitch_midpoint_crossing") return LegatoOnsetDetectorKind::PitchMidpointCrossing;
    if (s == "pitch_slope_peak")        return LegatoOnsetDetectorKind::PitchSlopePeak;
    if (s == "targeted_spectral_flux")  return LegatoOnsetDetectorKind::TargetedSpectralFlux;
    if (s == "harmonic_energy_balance") return LegatoOnsetDetectorKind::HarmonicEnergyBalance;
    return std::nullopt;
}

std::unique_ptr<LegatoOnsetDetector> makeLegatoOnsetDetector (
    LegatoOnsetDetectorKind kind, const LegatoOnsetDetectorConfig& cfg)
{
    switch (kind)
    {
        case LegatoOnsetDetectorKind::PitchArrival:
            return std::make_unique<PitchArrivalLegatoDetector> (
                cfg.arrivalCentsTolerance, cfg.arrivalSustainMs, cfg.pitchConfidence);
        case LegatoOnsetDetectorKind::PitchDeparture:
            return std::make_unique<PitchDepartureLegatoDetector> (
                cfg.departureCentsTolerance, cfg.pitchConfidence);
        case LegatoOnsetDetectorKind::PitchMidpointCrossing:
            return std::make_unique<PitchMidpointCrossingLegatoDetector> (
                cfg.pitchConfidence);
        case LegatoOnsetDetectorKind::PitchSlopePeak:
            return std::make_unique<PitchSlopePeakLegatoDetector> (
                cfg.slopeDtPeakFraction, cfg.pitchConfidence);
        case LegatoOnsetDetectorKind::TargetedSpectralFlux:
            return std::make_unique<TargetedSpectralFluxLegatoDetector> (cfg);
        case LegatoOnsetDetectorKind::HarmonicEnergyBalance:
            return std::make_unique<HarmonicEnergyBalanceLegatoDetector> (cfg);
    }
    return std::make_unique<TargetedSpectralFluxLegatoDetector> (cfg);
}

juce::String describeLegatoOnsetDetectorKind (LegatoOnsetDetectorKind k)
{
    switch (k)
    {
        case LegatoOnsetDetectorKind::PitchArrival:
            return app::utf8 (u8"YIN pitch arrives within ±N cents of note 2 and stays there "
                                 "for at least the sustain window.  Stable but late: reports "
                                 "*stabilisation*, not the moment of transition.  Wobbles inside "
                                 "the band can suppress it entirely.");
        case LegatoOnsetDetectorKind::PitchDeparture:
            return app::utf8 (u8"First frame of a sustained (2+ frames) directional pitch departure "
                                 "from note 1 toward note 2 (after octave-error filtering).  Ignores "
                                 "single-frame glitches and opposite-direction vibrato; defines the "
                                 "*start* of the slide.");
        case LegatoOnsetDetectorKind::PitchMidpointCrossing:
            return app::utf8 (u8"First confident frame whose pitch is closer to note 2 than to "
                                 "note 1 (cents-midpoint between the two MIDI numbers).  Robust "
                                 "geometric anchor — doesn't depend on stability or tolerance "
                                 "knobs.  Requires the pitch to actually slide between the notes.");
        case LegatoOnsetDetectorKind::PitchSlopePeak:
            return app::utf8 (u8"Computes the directional pitch slope (zero-phase 3-point median "
                                 "filter + symmetric 5-point Savitzky-Golay derivative in the "
                                 "direction of note 2), finds the transition peak, and fires at "
                                 "a configurable fraction of that peak (default 30 %).  Good for "
                                 "clean monophonic slurs — robust against vibrato, wobbles, and drift.");
        case LegatoOnsetDetectorKind::TargetedSpectralFlux:
            return app::utf8 (u8"STFT normalised log-compressed per-harmonic band energy flux "
                                 "accumulated in note 2's non-overlapping harmonic bands (invariant "
                                 "to in-band vibrato even on high harmonics, with adaptive FFT size "
                                 "up to 8192, transition-bounded peak search, balance-confirmed lobe "
                                 "selection, and template subtraction for octaves).  Anchors at the "
                                 "confirmed flux-lobe peak by default (flux_dt_peak_fraction = 1.0) "
                                 "so adaptive FFT widening stays unbiased across low and high "
                                 "registers.  Recommended default — catches both crossfaded and "
                                 "glided legato transitions (including ensemble patches).");
        case LegatoOnsetDetectorKind::HarmonicEnergyBalance:
            return app::utf8 (u8"Compares swell-resistant steady-state-normalised STFT energy in "
                                 "note 1's and note 2's non-overlapping harmonic bins via "
                                 "R(t) = E2 / (E1 + E2) (with adaptive FFT size and odd-harmonic "
                                 "handling for ascending and descending octaves), firing when the "
                                 "smoothed balance crosses 50 %.  Ideal for crossfaded legato "
                                 "transitions and large intervals.");
    }
    return {};
}

std::vector<analysis::PitchFrame> filterPitchOctaveErrors (
    const std::vector<analysis::PitchFrame>& frames)
{
    auto out = frames;

    // Step 1.  YIN reports `frequencyHz = sampleRate/2` (~22050 Hz) for
    // silent frames where it falls back to τ = 2.  Those are NOT real
    // pitch detections; wipe their frequency so they can't anchor the
    // filter to Nyquist.  0.3 is a low bar ("is there any meaningful
    // pitch here at all"), well below the per-detector pitchConfidence
    // (default 0.8) used by Arrival / Departure for stability checks.
    constexpr float kMinValidConfidence = 0.3f;
    for (auto& f : out)
        if (f.confidence < kMinValidConfidence)
            f.frequencyHz = 0.0f;

    // Step 2.  Bootstrap the anchor from a HIGH-confidence frame.  YIN
    // is unreliable during a note's attack transient — it can walk the
    // anchor across several frames (e.g. 174 → 259 → 334 Hz over the
    // first 50 ms of an attack) and end up far from the true held
    // pitch.  Skipping ahead to the first stable-confidence frame
    // anchors us on the real note instead.  Fall back to the first
    // valid frame if no high-confidence frame exists (test fixtures
    // sometimes feed in synthetic data with uniform confidence below
    // 0.9).
    constexpr float kAnchorMinConfidence = 0.9f;
    float anchor = -1.0f;
    for (const auto& f : out)
    {
        if (f.frequencyHz > 0.0f && f.confidence >= kAnchorMinConfidence)
        {
            anchor = f.frequencyHz;
            break;
        }
    }
    if (anchor <= 0.0f)
    {
        for (const auto& f : out)
            if (f.frequencyHz > 0.0f) { anchor = f.frequencyHz; break; }
    }

    // Step 3.  1.5× frequency jump from the anchor ≈ 700 cents — well
    // above the ~100 cents/step a real legato slide produces, well
    // below the 1200 / 2400 cents YIN jumps to when it locks onto a
    // subharmonic.  Frames within the jump tolerance pass the filter;
    // frames outside it are wiped (their freq goes to 0).  Only
    // *high-confidence* frames update the anchor itself — that prevents
    // a string of low-confidence transient pitches in an attack region
    // (e.g. 174 → 259 → 334 Hz, each within 1.5× of its predecessor)
    // from walking the anchor away from the held note's true pitch.
    constexpr float kMaxJumpRatio = 1.5f;
    constexpr float kAnchorUpdateConfidence = 0.8f;
    for (auto& f : out)
    {
        if (f.frequencyHz <= 0.0f) continue;
        if (anchor <= 0.0f) continue;
        const float hi = std::max (f.frequencyHz, anchor);
        const float lo = std::min (f.frequencyHz, anchor);
        if (lo <= 0.0f || hi / lo > kMaxJumpRatio)
        {
            f.frequencyHz = 0.0f;
            f.confidence  = 0.0f;
        }
        else if (f.confidence >= kAnchorUpdateConfidence)
        {
            anchor = f.frequencyHz;
        }
        // else: frame survives the filter but doesn't move the anchor.
    }
    return out;
}

std::vector<analysis::PitchFrame> filterPitchOctaveErrors (
    const std::vector<analysis::PitchFrame>& frames,
    int                                      note1MidiNote,
    int                                      note2MidiNote)
{
    auto out = frames;
    constexpr float kMinValidConfidence = 0.3f;
    constexpr float kSpanMarginFactor   = 1.15f;

    const float f1   = static_cast<float> (analysis::ArrivalDetector::midiNoteToHz (note1MidiNote));
    const float f2   = static_cast<float> (analysis::ArrivalDetector::midiNoteToHz (note2MidiNote));
    const float loHz = std::min (f1, f2) / kSpanMarginFactor;
    const float hiHz = std::max (f1, f2) * kSpanMarginFactor;

    for (auto& f : out)
    {
        if (f.confidence < kMinValidConfidence
            || f.frequencyHz <= 0.0f
            || f.frequencyHz < loHz
            || f.frequencyHz > hiHz)
        {
            f.frequencyHz = 0.0f;
            f.confidence  = 0.0f;
        }
    }
    return out;
}

std::vector<float> computePitchSlope (
    const std::vector<analysis::PitchFrame>& rawFrames,
    int                                      note2MidiNote,
    float                                    /*confidenceThreshold*/,
    std::optional<int>                       note1MidiNote)
{
    std::vector<float> out (rawFrames.size(), 0.0f);
    if (rawFrames.size() < 2) return out;

    const auto contour = buildBridgedSmoothedCents (rawFrames, note2MidiNote, note1MidiNote);
    const bool useSigned = note1MidiNote.has_value() && *note1MidiNote != note2MidiNote;
    const double dir = (useSigned && note2MidiNote < *note1MidiNote) ? -1.0 : 1.0;

    // Symmetric Savitzky-Golay first derivative (ordinary least-squares
    // linear slope over a symmetric window of up to 5 frames: exact
    // [-2, -1, 0, +1, +2] / (10 * dt) on uniform grids, falling back to
    // 3-point central difference when fewer points are available, and
    // 2-point difference at the endpoints).  Zero group delay and full
    // hopSize time resolution.
    const std::size_t n = rawFrames.size();
    for (std::size_t i = 0; i < n; ++i)
    {
        if (! contour.ok[i])
            continue;

        // Choose the widest symmetric radius r in {2, 1} around i where
        // all frames [i - r .. i + r] are valid.
        std::size_t lo = i;
        std::size_t hi = i;
        auto windowAllOk = [&] (std::size_t a, std::size_t b)
        {
            for (std::size_t j = a; j <= b; ++j)
                if (! contour.ok[j]) return false;
            return true;
        };

        if (i >= 2 && i + 2 < n && windowAllOk (i - 2, i + 2))
        {
            lo = i - 2;
            hi = i + 2;
        }
        else if (i >= 1 && i + 1 < n && windowAllOk (i - 1, i + 1))
        {
            lo = i - 1;
            hi = i + 1;
        }
        else if (i >= 1 && contour.ok[i - 1])
        {
            lo = i - 1;
            hi = i;
        }
        else if (i + 1 < n && contour.ok[i + 1])
        {
            lo = i;
            hi = i + 1;
        }
        else
        {
            continue;
        }

        const std::size_t count = hi - lo + 1;
        double meanT = 0.0;
        double meanC = 0.0;
        for (std::size_t j = lo; j <= hi; ++j)
        {
            meanT += rawFrames[j].timeSeconds;
            meanC += contour.cents[j];
        }
        meanT /= static_cast<double> (count);
        meanC /= static_cast<double> (count);

        double num = 0.0;
        double den = 0.0;
        for (std::size_t j = lo; j <= hi; ++j)
        {
            const double dt = rawFrames[j].timeSeconds - meanT;
            const double dc = contour.cents[j] - meanC;
            num += dt * dc;
            den += dt * dt;
        }
        if (den <= 1e-18) continue;

        const double slopeCentsPerSec = num / den;
        const double directed = useSigned ? std::max (0.0, dir * slopeCentsPerSec)
                                          : std::abs (slopeCentsPerSec);
        out[i] = static_cast<float> (directed / 1000.0);
    }
    return out;
}

int detectSoundingOctaveOffsetSemitones (
    const juce::AudioBuffer<float>& buf,
    int                             writtenMidiNote,
    int                             windowStartSample,
    int                             windowLengthSamples,
    int                             sampleRate)
{
    if (sampleRate <= 0 || writtenMidiNote < 0 || writtenMidiNote > 127)
        return 0;

    const auto mono = foldToMono (buf);
    const int n = mono.getNumSamples();
    const int start = std::clamp (windowStartSample, 0, n);
    const int avail = std::min (std::max (0, windowLengthSamples), n - start);

    int fftOrder = 13;  // 8192 samples
    while (fftOrder > 11 && (1 << fftOrder) > avail)
        --fftOrder;
    const int fftSize = 1 << fftOrder;
    if (avail < fftSize)
        return 0;

    const int segStart = start + (avail - fftSize) / 2;
    const auto* x = mono.getReadPointer (0);
    const auto window = makeHannWindow (fftSize);
    juce::dsp::FFT fft (fftOrder);
    std::vector<float> work (static_cast<std::size_t> (fftSize) * 2u, 0.0f);
    double rmsSum = 0.0;
    for (int i = 0; i < fftSize; ++i)
    {
        const float s = x[segStart + i];
        rmsSum += static_cast<double> (s) * static_cast<double> (s);
        work[static_cast<std::size_t> (i)] = s * window[static_cast<std::size_t> (i)];
    }
    if (std::sqrt (rmsSum / static_cast<double> (fftSize)) < 1.0e-4)
        return 0;  // silent segment

    fft.performRealOnlyForwardTransform (work.data());

    const double f0 = analysis::ArrivalDetector::midiNoteToHz (writtenMidiNote);
    const double bandFactor = std::pow (2.0, 50.0 / 1200.0);  // ±50 cents
    const int numBins = fftSize / 2;
    auto bandEnergy = [&] (double freqHz) -> double
    {
        if (freqHz <= 20.0 || freqHz >= static_cast<double> (sampleRate) * 0.45)
            return 0.0;
        const auto rg = harmonicBinRange (freqHz, bandFactor, fftSize, sampleRate);
        if (rg.first > rg.second || rg.second >= numBins)
            return 0.0;
        double e = 0.0;
        for (int k = rg.first; k <= rg.second; ++k)
        {
            const float re = work[static_cast<std::size_t> (2 * k)];
            const float im = work[static_cast<std::size_t> (2 * k + 1)];
            e += static_cast<double> (re) * re + static_cast<double> (im) * im;
        }
        return e;
    };

    // Sub-octave odd partials (present ONLY if sounding -12 st): 0.5, 1.5, 2.5, 3.5 * f0
    const double eSubOdd = bandEnergy (0.5 * f0) + bandEnergy (1.5 * f0)
                         + bandEnergy (2.5 * f0) + bandEnergy (3.5 * f0);
    // Written-octave odd partials (present if sounding 0 st, absent if +12/+24 st): 1, 3, 5 * f0
    const double eWrOdd  = bandEnergy (1.0 * f0) + bandEnergy (3.0 * f0) + bandEnergy (5.0 * f0);
    // Octave-up odd partials (present if sounding +12 st, absent if +24 st): 2, 6, 10 * f0
    const double eUpOdd  = bandEnergy (2.0 * f0) + bandEnergy (6.0 * f0) + bandEnergy (10.0 * f0);
    // Two-octaves-up partials (present if sounding +24 st): 4, 8, 12 * f0
    const double eUp2    = bandEnergy (4.0 * f0) + bandEnergy (8.0 * f0) + bandEnergy (12.0 * f0);

    const double eWrAll = eWrOdd + eUpOdd;
    if (eSubOdd + eWrAll + eUp2 <= 1.0e-12)
        return 0;

    // -12 st (Double Bass, Contrabassoon, Bass Guitar): strong sub-octave odd partials
    if (writtenMidiNote >= 24 && eSubOdd > 0.35 * eWrAll)
        return -12;

    // +12 st / +24 st (Piccolo, Celesta, Glockenspiel): written odd partials essentially absent
    if (writtenMidiNote <= 115 && (eUpOdd + eUp2) > 25.0 * std::max (eWrOdd, 1.0e-15))
    {
        if (writtenMidiNote <= 103 && eUp2 > 25.0 * std::max (eUpOdd, 1.0e-15))
            return 24;
        return 12;
    }

    return 0;
}

namespace
{
std::pair<int, int> resolveSoundingLegatoNotes (
    const juce::AudioBuffer<float>&  buf,
    int                              note1,
    int                              note2,
    int                              searchStart,
    int                              sampleRate,
    const LegatoOnsetDetectorConfig& cfg)
{
    int offset = cfg.soundingOffsetSemitones;
    if (offset == 0 && searchStart > 0 && sampleRate > 0)
    {
        const int winLen   = (sampleRate * 300) / 1000;
        const int winStart = std::max (0, searchStart - winLen);
        offset = detectSoundingOctaveOffsetSemitones (buf, note1, winStart, searchStart - winStart, sampleRate);
    }
    const int eff1 = std::clamp (note1 + offset, 0, 127);
    const int eff2 = std::clamp (note2 + offset, 0, 127);
    return { eff1, eff2 };
}
}  // namespace

std::vector<LegatoTraceFrame> computeTargetedSpectralFlux (
    const juce::AudioBuffer<float>&   buf,
    int                               note1,
    int                               note2,
    int                               searchStart,
    int                               sampleRate,
    const LegatoOnsetDetectorConfig&  cfg)
{
    std::vector<LegatoTraceFrame> out;
    if (sampleRate <= 0) return out;
    const auto [effNote1, effNote2] = resolveSoundingLegatoNotes (
        buf, note1, note2, searchStart, sampleRate, cfg);
    const auto mono     = foldToMono (buf);
    const int n         = mono.getNumSamples();
    const double note1Hz = analysis::ArrivalDetector::midiNoteToHz (effNote1);
    const double note2Hz = analysis::ArrivalDetector::midiNoteToHz (effNote2);

    const int fftOrder  = chooseAdaptiveLegatoFftOrder (
        cfg.spectralFftSize, note1Hz, note2Hz, sampleRate, n);
    const int fftSize   = 1 << fftOrder;
    const int hopSize   = std::max (1, cfg.spectralHopSize);
    const int harmonics = std::max (1, cfg.numHarmonics);
    if (n < fftSize) return out;

    bool allOverlapped = false;
    const auto bands = collectHarmonicBands (
        note2Hz, note1Hz, harmonics, cfg.bandwidthCents, fftSize, sampleRate, allOverlapped);
    if (bands.empty()) return out;

    const auto window = makeHannWindow (fftSize);
    juce::dsp::FFT fft (fftOrder);
    std::vector<float> work (static_cast<std::size_t> (fftSize) * 2u, 0.0f);
    const auto* x = mono.getReadPointer (0);
    const int peakStart = std::clamp (searchStart, 0, n);
    float peakAmp = 0.0f;
    for (int i = peakStart; i < n; ++i)
        peakAmp = std::max (peakAmp, std::abs (x[i]));
    if (peakAmp < 1.0e-6f)
        return out;
    const float invPeak = 1.0f / peakAmp;

    auto runFftAt = [&] (int start)
    {
        for (int i = 0; i < fftSize; ++i)
            work[static_cast<std::size_t> (i)] =
                x[start + i] * invPeak * window[static_cast<std::size_t> (i)];
        std::fill (work.begin() + fftSize, work.end(), 0.0f);
        fft.performRealOnlyForwardTransform (work.data());
    };

    auto computeBandLogMag = [&] (const std::vector<int>& band) noexcept
    {
        float energy = 0.0f;
        for (int k : band)
        {
            const float re = work[static_cast<std::size_t> (2 * k)];
            const float im = work[static_cast<std::size_t> (2 * k + 1)];
            energy += re * re + im * im;
        }
        return logCompressMagnitude (std::sqrt (energy), fftSize);
    };

    const std::size_t numBands = bands.size();
    std::vector<float> templateY (numBands, 0.0f);
    if (allOverlapped)
    {
        const int preSamples = (sampleRate * 100) / 1000;
        const int preStart   = std::max (0, searchStart - preSamples);
        int preCount = 0;
        for (int start = 0; start + fftSize <= n; start += hopSize)
        {
            const int centre = start + fftSize / 2;
            if (centre < preStart) continue;
            if (centre >= searchStart) break;
            runFftAt (start);
            for (std::size_t b = 0; b < numBands; ++b)
                templateY[b] += computeBandLogMag (bands[b]);
            ++preCount;
        }
        if (preCount > 0)
        {
            const float inv = 1.0f / static_cast<float> (preCount);
            for (std::size_t b = 0; b < numBands; ++b)
                templateY[b] *= inv;
        }
    }

    std::vector<float> prevY (numBands, 0.0f);
    std::vector<float> currY (numBands, 0.0f);
    out.reserve (static_cast<std::size_t> ((n - fftSize) / hopSize + 1));

    bool firstFrame = true;
    for (int start = 0; start + fftSize <= n; start += hopSize)
    {
        runFftAt (start);
        for (std::size_t b = 0; b < numBands; ++b)
        {
            float y = computeBandLogMag (bands[b]);
            if (allOverlapped)
                y = std::max (0.0f, y - templateY[b]);
            currY[b] = y;
        }

        float frameFlux = 0.0f;
        if (! firstFrame)
        {
            for (std::size_t b = 0; b < numBands; ++b)
            {
                const float diff = currY[b] - prevY[b];
                if (diff > 0.0f) frameFlux += diff;
            }
        }
        prevY.swap (currY);

        const int centre = start + fftSize / 2;
        out.push_back ({ static_cast<double> (centre) / sampleRate, centre, frameFlux });
        firstFrame = false;
    }
    return out;
}

std::vector<LegatoTraceFrame> computeHarmonicEnergyBalance (
    const juce::AudioBuffer<float>&   buf,
    int                               note1,
    int                               note2,
    int                               searchStart,
    int                               sampleRate,
    const LegatoOnsetDetectorConfig&  cfg)
{
    std::vector<LegatoTraceFrame> out;
    if (sampleRate <= 0 || note1 == note2) return out;
    const auto [effNote1, effNote2] = resolveSoundingLegatoNotes (
        buf, note1, note2, searchStart, sampleRate, cfg);
    const auto mono     = foldToMono (buf);
    const int n         = mono.getNumSamples();
    const double note1Hz = analysis::ArrivalDetector::midiNoteToHz (effNote1);
    const double note2Hz = analysis::ArrivalDetector::midiNoteToHz (effNote2);

    const int fftOrder  = chooseAdaptiveLegatoFftOrder (
        cfg.spectralFftSize, note1Hz, note2Hz, sampleRate, n);
    const int fftSize   = 1 << fftOrder;
    const int numBins   = fftSize / 2;
    const int hopSize   = std::max (1, cfg.spectralHopSize);
    const int harmonics = std::max (1, cfg.numHarmonics);
    if (n < fftSize) return out;

    bool note1AllOverlapped = false;
    bool note2AllOverlapped = false;
    const auto note1Bins = collectHarmonicBins (
        note1Hz, note2Hz, harmonics, cfg.bandwidthCents, fftSize, sampleRate, note1AllOverlapped);
    const auto note2Bins = collectHarmonicBins (
        note2Hz, note1Hz, harmonics, cfg.bandwidthCents, fftSize, sampleRate, note2AllOverlapped);
    if (note1Bins.empty() || note2Bins.empty()) return out;

    const auto window = makeHannWindow (fftSize);
    juce::dsp::FFT fft (fftOrder);
    std::vector<float> work (static_cast<std::size_t> (fftSize) * 2u, 0.0f);
    const auto* x = mono.getReadPointer (0);
    const int peakStart = std::clamp (searchStart, 0, n);
    float peakAmp = 0.0f;
    for (int i = peakStart; i < n; ++i)
        peakAmp = std::max (peakAmp, std::abs (x[i]));
    if (peakAmp < 1.0e-6f)
        return out;
    const float invPeak = 1.0f / peakAmp;

    auto runFftAt = [&] (int start)
    {
        for (int i = 0; i < fftSize; ++i)
            work[static_cast<std::size_t> (i)] =
                x[start + i] * invPeak * window[static_cast<std::size_t> (i)];
        std::fill (work.begin() + fftSize, work.end(), 0.0f);
        fft.performRealOnlyForwardTransform (work.data());
    };

    const bool bothOverlapped = note1AllOverlapped && note2AllOverlapped;
    std::vector<float> templateMag2 (static_cast<std::size_t> (numBins), 0.0f);
    const int preSamples = (sampleRate * 100) / 1000;
    const int preStart   = std::max (0, searchStart - preSamples);
    if (bothOverlapped)
    {
        int preCount = 0;
        for (int start = 0; start + fftSize <= n; start += hopSize)
        {
            const int centre = start + fftSize / 2;
            if (centre < preStart) continue;
            if (centre >= searchStart) break;
            runFftAt (start);
            for (int k : note2Bins)
                templateMag2[static_cast<std::size_t> (k)] += computeBinMagnitude (work, k);
            ++preCount;
        }
        if (preCount > 0)
        {
            const float inv = 1.0f / static_cast<float> (preCount);
            for (int k : note2Bins)
                templateMag2[static_cast<std::size_t> (k)] *= inv;
        }
    }

    struct RawEnergy { int sample; float e1; float e2; };
    std::vector<RawEnergy> energies;
    energies.reserve (static_cast<std::size_t> ((n - fftSize) / hopSize + 1));

    for (int start = 0; start + fftSize <= n; start += hopSize)
    {
        runFftAt (start);
        float e1 = 0.0f;
        for (int k : note1Bins)
        {
            const float mag = computeBinMagnitude (work, k);
            e1 += mag * mag;
        }
        float e2 = 0.0f;
        for (int k : note2Bins)
        {
            float mag = computeBinMagnitude (work, k);
            if (bothOverlapped)
                mag = std::max (0.0f, mag - templateMag2[static_cast<std::size_t> (k)]);
            e2 += mag * mag;
        }
        energies.push_back ({ start + fftSize / 2, e1, e2 });
    }
    if (energies.empty()) return out;

    // Steady-state reference estimation so unequal bin counts, unequal
    // surviving harmonic counts, and Note-1 vs Note-2 loudness/timbre
    // differences do not distort the 50 % crossover point.
    float e1PreSum = 0.0f;
    float e2PreSum = 0.0f;
    int   preCount = 0;
    std::vector<float> allE1;
    allE1.reserve (energies.size());
    for (const auto& f : energies)
    {
        allE1.push_back (f.e1);
        if (f.sample >= preStart && f.sample < searchStart)
        {
            e1PreSum += f.e1;
            e2PreSum += f.e2;
            ++preCount;
        }
    }
    const float e1Ref = (preCount > 0 && e1PreSum > 1e-12f)
                            ? (e1PreSum / static_cast<float> (preCount))
                            : legatoPercentileValue (allE1, 95);
    const float e2Pre = (preCount > 0)
                            ? (e2PreSum / static_cast<float> (preCount))
                            : 0.0f;

    const int refStart = searchStart + (sampleRate * 250) / 1000;
    const int refEnd   = searchStart + (sampleRate * 1500) / 1000;
    std::vector<float> postE2;
    postE2.reserve (energies.size());
    for (const auto& f : energies)
        if (f.sample >= refStart && f.sample <= refEnd)
            postE2.push_back (std::max (0.0f, f.e2 - e2Pre));

    float e2Ref = 0.0f;
    if (postE2.size() >= 3u)
    {
        // Swell-resistant steady-state reference: median of active frames
        // (>= 25% of the 90th percentile) in [searchStart+250ms, searchStart+1500ms]
        // so late crescendos cannot inflate e2Ref and delay the 50% crossing.
        const float p90 = legatoPercentileValue (postE2, 90);
        std::vector<float> activeE2;
        activeE2.reserve (postE2.size());
        for (float v : postE2)
            if (v >= 0.25f * p90)
                activeE2.push_back (v);
        e2Ref = ! activeE2.empty() ? legatoPercentileValue (activeE2, 50)
                                   : legatoPercentileValue (postE2, 75);
    }
    else
    {
        // Short-buffer fallback: 75th percentile over [searchStart, refEnd].
        postE2.clear();
        for (const auto& f : energies)
            if (f.sample >= searchStart && f.sample <= refEnd)
                postE2.push_back (std::max (0.0f, f.e2 - e2Pre));
        e2Ref = legatoPercentileValue (postE2, 75);
    }

    std::vector<float> rawRatio (energies.size(), 0.0f);
    for (std::size_t i = 0; i < energies.size(); ++i)
    {
        const float e1      = energies[i].e1;
        const float e2Clean = std::max (0.0f, energies[i].e2 - e2Pre);
        float ratio = 0.0f;

        if (note1AllOverlapped && ! note2AllOverlapped)
        {
            // Descending octave (e.g. C4 -> C3): Note 1's harmonics are all
            // overlapped by Note 2's even harmonics, while Note 2's odd
            // harmonics are clean (~0 during Note 1, rising to e2Ref).
            if (e2Ref > 1e-12f)
                ratio = std::clamp (e2Clean / e2Ref, 0.0f, 1.0f);
        }
        else if (note2AllOverlapped && ! note1AllOverlapped)
        {
            // Ascending octave (e.g. C3 -> C4): Note 2's harmonics are all
            // overlapped by Note 1's even harmonics, while Note 1's odd
            // harmonics are clean (e1Ref during Note 1, falling to ~0).
            if (e1Ref > 1e-12f)
                ratio = std::clamp (1.0f - (e1 / e1Ref), 0.0f, 1.0f);
        }
        else if (! bothOverlapped)
        {
            const float e1Norm = (e1Ref > 1e-12f) ? (e1 / e1Ref) : 0.0f;
            const float e2Norm = (e2Ref > 1e-12f && e2Ref > 1e-6f * e1Ref)
                                     ? (e2Clean / e2Ref)
                                     : 0.0f;
            const float denom = e1Norm + e2Norm;
            ratio = (denom > 1e-12f) ? (e2Norm / denom) : 0.0f;
        }
        else
        {
            const float denom = e1 + energies[i].e2;
            ratio = (denom > 1e-12f) ? (energies[i].e2 / denom) : 0.0f;
        }

        rawRatio[i] = ratio;
    }

    out.reserve (energies.size());
    for (std::size_t i = 0; i < energies.size(); ++i)
    {
        const std::size_t lo = (i > 0) ? (i - 1) : 0;
        const std::size_t hi = std::min (energies.size() - 1, i + 1);
        float sum = 0.0f;
        for (std::size_t j = lo; j <= hi; ++j)
            sum += rawRatio[j];
        const float smoothed = sum / static_cast<float> (hi - lo + 1);
        out.push_back ({ static_cast<double> (energies[i].sample) / sampleRate,
                         energies[i].sample, smoothed });
    }
    return out;
}

}  // namespace vstdelayest::measure
