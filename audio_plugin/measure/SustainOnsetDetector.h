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
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../analysis/PitchDetector.h"

namespace vstdelayest::measure
{

/** Pluggable detector for the moment a sustain note begins.
 *
 *  Sustains come in two broad shapes — sharp ADSR attacks and slow
 *  swells — and the right "moment of onset" depends on the patch.  The
 *  legacy `time_to_90pct_sustain_ms` metric (still computed and stored
 *  by SustainStrategy) anchors on the 90 %-of-sustain RMS crossing,
 *  which lands at the wrong place for both fast attacks (too late) and
 *  slow swells (much too late).  The detectors below capture different
 *  facets of the sustain attack so the user can pick the one that
 *  matches the patch.
 *
 *  Each implementation returns the absolute sample index inside @c audio
 *  where the onset falls, or nullopt when the detector can't find one.
 *  Callers convert to ms relative to PDC-compensated note-on with the
 *  same `sampleToMsAfterNoteOn` helper SustainStrategy already uses. */
class SustainOnsetDetector
{
public:
    virtual ~SustainOnsetDetector() = default;

    /** @param audio              full cell render
     *  @param pitchFrames        YIN pitch frames; required only by the
     *                            PitchArrival detector — pass {} for
     *                            the others
     *  @param midiNote           the sustained MIDI note
     *  @param searchStart        note-on plus PDC; first sample to
     *                            consider
     *  @param searchLen          how far past @p searchStart to search
     *  @param sampleRate         render sample rate
     *  @param sustainLevelDbfs   the cell's measured sustain level
     *                            (already computed by SustainStrategy);
     *                            consumed only by PercentOfSustain. */
    [[nodiscard]] virtual std::optional<int> findOnset (
        const juce::AudioBuffer<float>&          audio,
        const std::vector<analysis::PitchFrame>& pitchFrames,
        int                                      midiNote,
        int                                      searchStart,
        int                                      searchLen,
        int                                      sampleRate,
        float                                    sustainLevelDbfs) const = 0;

    /** Human-readable identifier used as the YAML key under
     *  `metrics.sustain_onset_ms` and in UI dropdowns. */
    [[nodiscard]] virtual const char* name() const noexcept = 0;
};

enum class SustainOnsetDetectorKind
{
    PercentOfSustain,      ///< first sample whose RMS reaches N% of sustain level
    RmsDerivativePeak,     ///< first frame reaching `frac × peak |dRMS/dt|`
    PitchArrival,          ///< first frame stably inside the sustained note's tolerance band
    SpectralFluxPeak,      ///< first frame reaching `frac × peak STFT SuperFlux`
    PerceptualAttackTime,  ///< Gordon (1987) loudness-slope centroid across the attack
    EarlyPeakThreshold,    ///< Emergence + local early-peak threshold (immune to late swells)
};

[[nodiscard]] const char* toString (SustainOnsetDetectorKind k) noexcept;
[[nodiscard]] std::optional<SustainOnsetDetectorKind> sustainOnsetDetectorKindFromString (
    const std::string& s) noexcept;

/** All knobs for every sustain detector — one struct so YAML and the
 *  UI can round-trip a single block and switch detectors post-hoc
 *  without re-rendering. */
struct SustainOnsetDetectorConfig
{
    SustainOnsetDetectorKind kind { SustainOnsetDetectorKind::PerceptualAttackTime };

    /** Length of the sliding RMS window used by every amplitude-based
     *  detector. */
    int   rmsWindowMs           { 10 };

    // PercentOfSustain
    /** N where the detector fires at the first frame whose RMS reaches
     *  N × sustainLevel (linear).  0.9 reproduces the legacy
     *  `time_to_90pct_sustain_ms` metric exactly. */
    float sustainPercent        { 0.90f };

    // RmsDerivativePeak
    /** Fraction of the cell's peak |dRMS/dt| at which the detector
     *  fires.  Mirrors the short-note RMS-derivative knob — threshold
     *  scales with the attack's prominence rather than absolute
     *  units. */
    float rmsDtPeakFraction     { 0.30f };
    /** Adaptive noise floor in dB below the cell's peak.  Suppresses
     *  d/dt firings whose absolute level is too far below where the
     *  note actually settles. */
    float rmsPeakFloorDb        { -40.0f };

    // PitchArrival (YIN reuse)
    float pitchConfidence       { 0.80f };
    /** Half-width of the cents window around the sustained note.
     *  Wider than the legato default (50 vs 20 ¢) because long sustains
     *  can have stronger vibrato. */
    float arrivalCentsTolerance { 50.0f };
    int   arrivalSustainMs      { 100 };

    // SpectralFluxPeak
    int   spectralFftSize       { 2048 };
    int   spectralHopSize       { 256 };
    /** Fraction of the search window's peak STFT flux at which the
     *  detector fires.  Same shape as the slope / d/dt detectors. */
    float fluxDtPeakFraction    { 0.30f };

    // EarlyPeakThreshold
    /** Threshold in dB below the local early peak P (e.g. -12 dB). */
    float earlyPeakDbBelow      { -12.0f };
    /** Window (ms) after emergence t0 over which the local early peak P is taken. */
    int   earlyPeakWindowMs     { 150 };
};

[[nodiscard]] std::unique_ptr<SustainOnsetDetector> makeSustainOnsetDetector (
    SustainOnsetDetectorKind kind, const SustainOnsetDetectorConfig& cfg);

[[nodiscard]] inline constexpr std::array<SustainOnsetDetectorKind, 6>
allSustainOnsetDetectorKinds() noexcept
{
    return { SustainOnsetDetectorKind::PercentOfSustain,
              SustainOnsetDetectorKind::RmsDerivativePeak,
              SustainOnsetDetectorKind::PitchArrival,
              SustainOnsetDetectorKind::SpectralFluxPeak,
              SustainOnsetDetectorKind::PerceptualAttackTime,
              SustainOnsetDetectorKind::EarlyPeakThreshold };
}

[[nodiscard]] juce::String describeSustainOnsetDetectorKind (SustainOnsetDetectorKind k);

}  // namespace vstdelayest::measure
