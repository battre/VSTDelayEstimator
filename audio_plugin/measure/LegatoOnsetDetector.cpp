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

/** Collect sorted, unique FFT bin indices around @p targetHz's first
 *  @p harmonics partials, excluding any partial within ±@p bandCents of
 *  @p otherHz's harmonics `1..harmonics*2`.  When all target partials
 *  overlap (e.g. an ascending octave), @p allOverlapped is set to true
 *  and all target partials are kept so the caller can apply
 *  pre-transition template subtraction. */
std::vector<int> collectHarmonicBins (double targetHz,
                                      double otherHz,
                                      int    harmonics,
                                      float  bandCents,
                                      int    fftSize,
                                      int    sampleRate,
                                      bool&  allOverlapped)
{
    const double centsBandFactor = std::pow (2.0, static_cast<double> (bandCents) / 1200.0);
    std::vector<std::pair<int, int>> allBands;
    std::vector<std::pair<int, int>> nonOverlappingBands;
    for (int h = 1; h <= harmonics; ++h)
    {
        const double freq = targetHz * static_cast<double> (h);
        const auto rg = harmonicBinRange (freq, centsBandFactor, fftSize, sampleRate);
        if (rg.first > rg.second)
            continue;
        allBands.push_back (rg);

        bool overlaps = false;
        if (otherHz > 0.0)
        {
            for (int hOther = 1; hOther <= harmonics * 2; ++hOther)
            {
                const double otherFreq = otherHz * static_cast<double> (hOther);
                const double ratio = (freq >= otherFreq) ? (freq / otherFreq)
                                                         : (otherFreq / freq);
                if (ratio <= centsBandFactor)
                {
                    overlaps = true;
                    break;
                }
            }
        }
        if (! overlaps)
            nonOverlappingBands.push_back (rg);
    }

    const auto& chosen = nonOverlappingBands.empty() ? allBands : nonOverlappingBands;
    allOverlapped = nonOverlappingBands.empty() && ! allBands.empty();

    std::vector<int> bins;
    for (const auto& [lo, hi] : chosen)
        for (int k = lo; k <= hi; ++k)
            bins.push_back (k);
    std::sort (bins.begin(), bins.end());
    bins.erase (std::unique (bins.begin(), bins.end()), bins.end());
    return bins;
}

std::vector<int> expandWithNeighbors (const std::vector<int>& bins, int numBins)
{
    std::vector<int> out;
    out.reserve (bins.size() * 3u);
    for (int k : bins)
    {
        if (k > 0) out.push_back (k - 1);
        out.push_back (k);
        if (k + 1 < numBins) out.push_back (k + 1);
    }
    std::sort (out.begin(), out.end());
    out.erase (std::unique (out.begin(), out.end()), out.end());
    return out;
}

float computeBinMagnitude (const std::vector<float>& work, int k) noexcept
{
    const float re = work[static_cast<std::size_t> (2 * k)];
    const float im = work[static_cast<std::size_t> (2 * k + 1)];
    return std::sqrt (re * re + im * im);
}

float logCompressMagnitude (float mag) noexcept
{
    return std::log (1.0f + 100.0f * mag);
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
        const juce::AudioBuffer<float>& /*buf*/,
        int note1, int /*note2*/,
        int searchStart, int sampleRate) const override
    {
        if (pitchFrames.empty() || sampleRate <= 0)
            return std::nullopt;
        const double startSec = static_cast<double> (searchStart) / sampleRate;

        // "Departure" = the moment note 1 stops being confidently held.
        // Walk the WHOLE buffer (to confirm note 1 was held before
        // `searchStart`), flag the first frame that's confidently on note 1,
        // then return the first subsequent frame at-or-after `searchStart`
        // that ISN'T confidently on note 1.  Losing confidence counts as
        // departing — pitch detectors lose their grip during the slide, which
        // is exactly when note 1 is gone from the audio.
        auto onNote1 = [this, note1] (const analysis::PitchFrame& f)
        {
            if (f.confidence < conf || f.frequencyHz <= 0.0f) return false;
            const double cents = analysis::ArrivalDetector::centsFromTarget (
                f.frequencyHz, note1);
            return std::abs (cents) <= tol;
        };
        bool sawNote1 = false;
        for (const auto& f : pitchFrames)
        {
            if (onNote1 (f))
            {
                sawNote1 = true;
            }
            else if (sawNote1 && f.timeSeconds >= startSec)
            {
                return frameTimeToSample (f.timeSeconds, sampleRate);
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
        : frac (dtPeakFraction), conf (confidence) {}

    std::optional<int> findOnset (
        const std::vector<analysis::PitchFrame>& pitchFrames,
        const juce::AudioBuffer<float>& /*buf*/,
        int note1, int note2,
        int searchStart, int sampleRate) const override
    {
        if (pitchFrames.empty() || sampleRate <= 0)
            return std::nullopt;
        const auto slope = computePitchSlope (pitchFrames, note2, conf, note1);
        if (slope.size() != pitchFrames.size())
            return std::nullopt;
        const double startSec = static_cast<double> (searchStart) / sampleRate;

        // Peak slope across the (post-searchStart) part of the curve;
        // threshold = frac * peak.  Same logic as the RMS d/dt detector.
        float peak = 0.0f;
        for (std::size_t i = 0; i < pitchFrames.size(); ++i)
            if (pitchFrames[i].timeSeconds >= startSec)
                peak = std::max (peak, slope[i]);
        if (peak <= 0.0f) return std::nullopt;
        const float threshold = peak * frac;
        for (std::size_t i = 0; i < pitchFrames.size(); ++i)
        {
            if (pitchFrames[i].timeSeconds < startSec) continue;
            if (slope[i] >= threshold)
                return frameTimeToSample (pitchFrames[i].timeSeconds, sampleRate);
        }
        return std::nullopt;
    }
    const char* name() const noexcept override
    {
        return toString (LegatoOnsetDetectorKind::PitchSlopePeak);
    }
private:
    float frac;
    float conf;
};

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
        const auto frames = computeTargetedSpectralFlux (
            buf, note1, note2, searchStart, sampleRate, cfg);
        if (frames.size() < 2) return std::nullopt;

        // Restrict the peak search to the post-search-start region so a
        // note-1 attack earlier in the buffer doesn't anchor the peak.
        float peak = 0.0f;
        for (const auto& f : frames)
            if (f.sampleIndex >= searchStart)
                peak = std::max (peak, f.value);
        if (peak <= 0.0f) return std::nullopt;
        const float threshold = peak * frac;
        for (const auto& f : frames)
            if (f.sampleIndex >= searchStart && f.value >= threshold)
                return f.sampleIndex;
        return std::nullopt;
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
    return "pitch_slope_peak";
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
    return std::make_unique<PitchSlopePeakLegatoDetector> (
        cfg.slopeDtPeakFraction, cfg.pitchConfidence);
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
            return app::utf8 (u8"First confident pitch frame whose distance from note 1 exceeds "
                                 "the tolerance.  Defines the *start* of the slide.  Good for "
                                 "patches with crisp transitions; sensitive to vibrato or "
                                 "intonation drift on the held note.");
        case LegatoOnsetDetectorKind::PitchMidpointCrossing:
            return app::utf8 (u8"First confident frame whose pitch is closer to note 2 than to "
                                 "note 1 (cents-midpoint between the two MIDI numbers).  Robust "
                                 "geometric anchor — doesn't depend on stability or tolerance "
                                 "knobs.  Requires the pitch to actually slide between the notes.");
        case LegatoOnsetDetectorKind::PitchSlopePeak:
            return app::utf8 (u8"Finds the peak of |Δcents/Δt| across the slide and fires at the "
                                 "first frame reaching a configurable fraction of that peak "
                                 "(default 30 %).  Threshold scales with the slide's prominence "
                                 "rather than with absolute cents tolerances.  Recommended "
                                 "general default — robust against wobbles and intonation drift.");
        case LegatoOnsetDetectorKind::TargetedSpectralFlux:
            return app::utf8 (u8"STFT log-magnitude SuperFlux accumulated only in note 2's "
                                 "non-shared harmonic bands (with pre-transition template "
                                 "subtraction for octaves).  Catches sample-library crossfade "
                                 "transitions that don't slide in pitch and suppresses vibrato.");
        case LegatoOnsetDetectorKind::HarmonicEnergyBalance:
            return app::utf8 (u8"Compares STFT energy in note 1's and note 2's non-shared "
                                 "harmonics via R(t) = E2 / (E1 + E2) and fires when the "
                                 "smoothed balance crosses 50 %.  Ideal for crossfaded legato "
                                 "transitions and large intervals without relying on pitch tracking.");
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
    // Always filter octave errors before measuring slope — a 1200-cent
    // subharmonic jump would otherwise blow up the local slope and
    // create a phantom peak.  When note1MidiNote is known, use the
    // interval-aware filter so large leaps (octaves, 10ths) aren't wiped.
    const auto frames = note1MidiNote.has_value()
        ? filterPitchOctaveErrors (rawFrames, *note1MidiNote, note2MidiNote)
        : filterPitchOctaveErrors (rawFrames);
    std::vector<float> out (frames.size(), 0.0f);
    if (frames.size() < 2) return out;

    // Use every frame that YIN found *any* periodicity for — confidence
    // threshold doesn't apply here.  YIN's confidence drops during a
    // slide (the pitch is genuinely shifting), and gating on it would
    // delete the slide region from the slope curve.  The inspector's
    // pitch chart already shows these frames as dots; the slope must
    // reflect the same data.  `frequencyHz > 0` filters out silence /
    // unvoiced frames where YIN had nothing.
    std::vector<double> cents (frames.size(), 0.0);
    std::vector<bool>   ok (frames.size(), false);
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        const auto& f = frames[i];
        if (f.frequencyHz > 0.0f)
        {
            cents[i] = analysis::ArrivalDetector::centsFromTarget (
                f.frequencyHz, note2MidiNote);
            ok[i] = true;
        }
    }

    // For each frame, find the nearest CONFIDENT bracket on each side and
    // compute the slope across it.  A naïve centred difference forces the
    // slope to 0 whenever an adjacent frame is low-confidence — which is
    // exactly what happens during a legato slide (YIN loses grip on the
    // shifting pitch) and makes the slope-peak detector miss the real
    // transition completely.  Bridging across low-confidence gaps with
    // the surrounding confident pitch points exposes the slide as a
    // constant non-zero slope through the whole gap.
    std::vector<std::optional<std::size_t>> prevConf (frames.size());
    std::vector<std::optional<std::size_t>> nextConf (frames.size());
    {
        std::optional<std::size_t> last;
        for (std::size_t i = 0; i < frames.size(); ++i)
        {
            if (ok[i]) last = i;
            prevConf[i] = last;
        }
        last.reset();
        for (std::size_t i = frames.size(); i-- > 0; )
        {
            if (ok[i]) last = i;
            nextConf[i] = last;
        }
    }

    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        std::optional<std::size_t> leftIdx;
        if (i > 0) leftIdx = prevConf[i - 1];
        std::optional<std::size_t> rightIdx;
        if (i + 1 < frames.size()) rightIdx = nextConf[i + 1];

        std::optional<std::size_t> a, b;
        if (leftIdx.has_value() && rightIdx.has_value())
        {
            a = leftIdx; b = rightIdx;
        }
        else if (leftIdx.has_value() && ok[i])
        {
            a = leftIdx; b = i;
        }
        else if (rightIdx.has_value() && ok[i])
        {
            a = i; b = rightIdx;
        }
        else
        {
            continue;
        }

        const double dt = frames[*b].timeSeconds - frames[*a].timeSeconds;
        if (dt <= 0.0) continue;
        const double slopeCentsPerSec = (cents[*b] - cents[*a]) / dt;
        out[i] = static_cast<float> (std::abs (slopeCentsPerSec) / 1000.0);
    }
    return out;
}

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
    const int fftOrder  = juce::roundToInt (std::log2 (std::max (16, cfg.spectralFftSize)));
    const int fftSize   = 1 << fftOrder;
    const int numBins   = fftSize / 2;
    const int hopSize   = std::max (1, cfg.spectralHopSize);
    const int harmonics = std::max (1, cfg.numHarmonics);
    const auto mono     = foldToMono (buf);
    const int n         = mono.getNumSamples();
    if (n < fftSize) return out;

    const double note1Hz = analysis::ArrivalDetector::midiNoteToHz (note1);
    const double note2Hz = analysis::ArrivalDetector::midiNoteToHz (note2);

    bool allOverlapped = false;
    const auto activeBins = collectHarmonicBins (
        note2Hz, note1Hz, harmonics, cfg.bandwidthCents, fftSize, sampleRate, allOverlapped);
    if (activeBins.empty()) return out;
    const auto neededBins = expandWithNeighbors (activeBins, numBins);

    const auto window = makeHannWindow (fftSize);
    juce::dsp::FFT fft (fftOrder);
    std::vector<float> work (static_cast<std::size_t> (fftSize) * 2u, 0.0f);
    const auto* x = mono.getReadPointer (0);

    auto runFftAt = [&] (int start)
    {
        for (int i = 0; i < fftSize; ++i)
            work[static_cast<std::size_t> (i)] =
                x[start + i] * window[static_cast<std::size_t> (i)];
        std::fill (work.begin() + fftSize, work.end(), 0.0f);
        fft.performRealOnlyForwardTransform (work.data());
    };

    std::vector<float> templateY (static_cast<std::size_t> (numBins), 0.0f);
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
            for (int k : neededBins)
                templateY[static_cast<std::size_t> (k)] +=
                    logCompressMagnitude (computeBinMagnitude (work, k));
            ++preCount;
        }
        if (preCount > 0)
        {
            const float inv = 1.0f / static_cast<float> (preCount);
            for (int k : neededBins)
                templateY[static_cast<std::size_t> (k)] *= inv;
        }
    }

    std::vector<float> prevY (static_cast<std::size_t> (numBins), 0.0f);
    std::vector<float> currY (static_cast<std::size_t> (numBins), 0.0f);
    out.reserve (static_cast<std::size_t> ((n - fftSize) / hopSize + 1));

    bool firstFrame = true;
    for (int start = 0; start + fftSize <= n; start += hopSize)
    {
        runFftAt (start);
        for (int k : neededBins)
        {
            float y = logCompressMagnitude (computeBinMagnitude (work, k));
            if (allOverlapped)
                y = std::max (0.0f, y - templateY[static_cast<std::size_t> (k)]);
            currY[static_cast<std::size_t> (k)] = y;
        }

        float frameFlux = 0.0f;
        if (! firstFrame)
        {
            for (int k : activeBins)
            {
                const auto ku = static_cast<std::size_t> (k);
                const auto kl = static_cast<std::size_t> (std::max (0, k - 1));
                const auto kr = static_cast<std::size_t> (std::min (numBins - 1, k + 1));
                const float prevMax = std::max ({ prevY[kl], prevY[ku], prevY[kr] });
                const float diff = currY[ku] - prevMax;
                if (diff > 0.0f) frameFlux += diff;
            }
        }
        for (int k : neededBins)
            prevY[static_cast<std::size_t> (k)] = currY[static_cast<std::size_t> (k)];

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
    const int fftOrder  = juce::roundToInt (std::log2 (std::max (16, cfg.spectralFftSize)));
    const int fftSize   = 1 << fftOrder;
    const int numBins   = fftSize / 2;
    const int hopSize   = std::max (1, cfg.spectralHopSize);
    const int harmonics = std::max (1, cfg.numHarmonics);
    const auto mono     = foldToMono (buf);
    const int n         = mono.getNumSamples();
    if (n < fftSize) return out;

    const double note1Hz = analysis::ArrivalDetector::midiNoteToHz (note1);
    const double note2Hz = analysis::ArrivalDetector::midiNoteToHz (note2);

    bool note1AllOverlapped = false;
    bool note2AllOverlapped = false;
    const auto note1Bins = collectHarmonicBins (
        note1Hz, note2Hz, harmonics, cfg.bandwidthCents, fftSize, sampleRate, note1AllOverlapped);
    const auto note2Bins = collectHarmonicBins (
        note2Hz, note1Hz, harmonics, cfg.bandwidthCents, fftSize, sampleRate, note2AllOverlapped);
    juce::ignoreUnused (note1AllOverlapped);
    if (note1Bins.empty() || note2Bins.empty()) return out;

    const auto window = makeHannWindow (fftSize);
    juce::dsp::FFT fft (fftOrder);
    std::vector<float> work (static_cast<std::size_t> (fftSize) * 2u, 0.0f);
    const auto* x = mono.getReadPointer (0);

    auto runFftAt = [&] (int start)
    {
        for (int i = 0; i < fftSize; ++i)
            work[static_cast<std::size_t> (i)] =
                x[start + i] * window[static_cast<std::size_t> (i)];
        std::fill (work.begin() + fftSize, work.end(), 0.0f);
        fft.performRealOnlyForwardTransform (work.data());
    };

    std::vector<float> templateMag2 (static_cast<std::size_t> (numBins), 0.0f);
    if (note2AllOverlapped)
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

    struct RawFrame { int sample; float ratio; };
    std::vector<RawFrame> raw;
    raw.reserve (static_cast<std::size_t> ((n - fftSize) / hopSize + 1));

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
            if (note2AllOverlapped)
                mag = std::max (0.0f, mag - templateMag2[static_cast<std::size_t> (k)]);
            e2 += mag * mag;
        }
        const float denom = e1 + e2;
        const float ratio = (denom > 1e-12f) ? (e2 / denom) : 0.0f;
        raw.push_back ({ start + fftSize / 2, ratio });
    }

    out.reserve (raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i)
    {
        const std::size_t lo = (i > 0) ? (i - 1) : 0;
        const std::size_t hi = std::min (raw.size() - 1, i + 1);
        float sum = 0.0f;
        for (std::size_t j = lo; j <= hi; ++j)
            sum += raw[j].ratio;
        const float smoothed = sum / static_cast<float> (hi - lo + 1);
        out.push_back ({ static_cast<double> (raw[i].sample) / sampleRate,
                         raw[i].sample, smoothed });
    }
    return out;
}

}  // namespace vstdelayest::measure
