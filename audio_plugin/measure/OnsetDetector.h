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
#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>

#include <juce_audio_basics/juce_audio_basics.h>

namespace vstdelayest::measure
{

/** Pluggable onset detector for short / percussive articulations.
 *
 *  Each implementation returns the **absolute** sample index inside the
 *  supplied buffer where the perceptual attack lives (not relative to
 *  `searchStart`).  Callers convert to ms relative to the PDC-compensated
 *  note-on themselves — the detector itself is signal-only and doesn't
 *  know about MIDI timing.
 *
 *  Multi-channel buffers are folded to mono via simple averaging where it
 *  matters; mono buffers pass through. */
class OnsetDetector
{
public:
    virtual ~OnsetDetector() = default;

    [[nodiscard]] virtual std::optional<int> findOnset (
        const juce::AudioBuffer<float>& buf,
        int searchStart,
        int searchLength,
        int sampleRate) const = 0;

    /** Human-readable identifier used as the YAML key under
     *  `metrics.onset_ms` and in UI dropdowns. */
    [[nodiscard]] virtual const char* name() const noexcept = 0;
};

/** Detector kind, persisted on the articulation and used as the
 *  selector for which value in `onset_ms` drives the recommendation. */
enum class OnsetDetectorKind
{
    AbsoluteThreshold,        ///< first sample crossing a fixed dBFS gate
    PeakRelative,             ///< walk back from peak to N dB below peak
    RmsDerivative,            ///< first hop where short-window RMS jumps
    SpectralFlux,             ///< STFT SuperFlux (log-compressed, vibrato-suppressed)
    HighFrequencyContent,     ///< STFT magnitude weighted by bin index
    HighPassRmsDerivative,    ///< RMS derivative on a zero-phase HP-filtered signal
    PerceptualAttackTime,     ///< Gordon (1987) loudness-slope-weighted time centroid
    EarlyPeakThreshold,       ///< Emergence + local early-peak threshold (−10 dB within 150 ms)
};

[[nodiscard]] const char* toString (OnsetDetectorKind k) noexcept;
[[nodiscard]] std::optional<OnsetDetectorKind> onsetDetectorKindFromString (
    const std::string& s) noexcept;

/** Configuration packet that controls every detector at once.  Keeping
 *  all knobs in one struct (rather than per-kind structs) lets us
 *  round-trip a single YAML block and switch detectors at view-time
 *  without re-rendering the audio. */
struct OnsetDetectorConfig
{
    OnsetDetectorKind kind { OnsetDetectorKind::EarlyPeakThreshold };

    // AbsoluteThreshold
    float absoluteDbfs                { -40.0f };

    // PeakRelative
    float peakRelativeDbBelowPeak     { -18.0f };

    // RmsDerivative
    int    rmsWindowMs                { 3 };
    int    rmsHopMs                   { 1 };
    double rmsRiseRatio               { 2.0 };
    /** Suppresses ratio firings whose absolute level is too far below
     *  the cell's eventual peak.  −20 dB below peak (= 10 %) is roughly
     *  the audible-onset threshold for typical sampled instruments;
     *  drop to −30..−40 for very impulsive attacks (where the rise is
     *  steeper and the floor matters less), raise to −10..−15 for slow
     *  swells where the perceptual onset sits closer to the peak. */
    double rmsPeakFloorDb             { -20.0 };
    /** Fraction of the peak RMS d/dt (rate of rise) that the detector
     *  treats as "the attack has begun".  Solves the binary-cliff that
     *  the old adjacent-hop rise-ratio test had — once we're a hair above
     *  the noise floor, two consecutive hops easily produce ratio > 2 and
     *  the detector fires on the first non-silent hop, not on the actual
     *  attack.  Looking at the d/dt across the whole search region and
     *  triggering at e.g. 30 % of its peak makes the threshold scale with
     *  the attack's prominence rather than where the noise floor sits.
     *  Lower values fire earlier in the rise; higher values fire closer
     *  to the steepest moment. */
    double rmsDtPeakFraction          { 0.3 };

    // SpectralFlux + HighFrequencyContent share the FFT settings.
    int    spectralFftSize            { 1024 };
    int    spectralHopSize            { 256 };
    double spectralFluxRiseFactor     { 2.0 };
    double hfcRiseFactor              { 2.5 };

    // HighPassRmsDerivative — pre-filter the signal so low-frequency
    // content that lags in time doesn't drag the RMS derivative late.
    // 200 Hz is a sensible default for piano-bass / kick / bass-pizz.
    double highPassCutoffHz           { 200.0 };

    // EarlyPeakThreshold — emergence + local early-peak threshold.
    float  earlyPeakDbBelow           { -10.0f };
    int    earlyPeakWindowMs          { 150 };
};

[[nodiscard]] std::unique_ptr<OnsetDetector> makeOnsetDetector (
    OnsetDetectorKind kind, const OnsetDetectorConfig& cfg);

/** The full set of detector kinds we ship; useful when running every
 *  detector during measurement (analyse-time switching) or populating a
 *  combo box. */
[[nodiscard]] inline constexpr std::array<OnsetDetectorKind, 8>
allOnsetDetectorKinds() noexcept
{
    return { OnsetDetectorKind::AbsoluteThreshold,
              OnsetDetectorKind::PeakRelative,
              OnsetDetectorKind::RmsDerivative,
              OnsetDetectorKind::SpectralFlux,
              OnsetDetectorKind::HighFrequencyContent,
              OnsetDetectorKind::HighPassRmsDerivative,
              OnsetDetectorKind::PerceptualAttackTime,
              OnsetDetectorKind::EarlyPeakThreshold };
}

/** Short human-facing description of where each detector shines, drawn
 *  from the onset-detection literature (Bello et al. 2005, Polfreman
 *  2013, the user's perceptual-onset notes).  Surface this in tooltips
 *  or help text so users have a reason to pick one over another. */
[[nodiscard]] juce::String describeOnsetDetectorKind (OnsetDetectorKind k);

/** Compute the RMS-Derivative detector's adaptive noise floor (the
 *  absolute level below which the detector refuses to fire) for the
 *  given audio buffer and config.  Exposed so the inspector can draw a
 *  horizontal reference line on the RMS lane — visualising where the
 *  detector is gated lets the user understand at a glance why an onset
 *  did or didn't fire.  Returns linear RMS (not dB). */
[[nodiscard]] float rmsDerivativeNoiseFloor (const juce::AudioBuffer<float>& buf,
                                                int searchStart, int searchLength,
                                                int sampleRate,
                                                const OnsetDetectorConfig& cfg);

}  // namespace vstdelayest::measure
