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

/** Pluggable detector for the moment of a legato transition.
 *
 *  Legato detection is inherently a pitch-dynamics problem, not an
 *  amplitude problem: smooth slurs maintain a flat loudness envelope,
 *  so the existing time-to-90 %-RMS marker fires near note 1's onset
 *  instead of at the transition.  Each detector below looks at a
 *  different facet of the transition (pitch arrival, pitch departure,
 *  midpoint crossing, slope peak, targeted spectral flux) so the user
 *  can pick the one that works best per articulation / patch.
 *
 *  Like @ref OnsetDetector, every implementation returns the absolute
 *  sample index inside @p buf where the transition is anchored.  The
 *  caller converts to ms relative to the PDC-compensated note-2 on-time
 *  itself — the detector is signal-only and doesn't know about MIDI
 *  timing. */
class LegatoOnsetDetector
{
public:
    virtual ~LegatoOnsetDetector() = default;

    [[nodiscard]] virtual std::optional<int> findOnset (
        const std::vector<analysis::PitchFrame>& pitchFrames,
        const juce::AudioBuffer<float>&          buf,
        int                                      note1MidiNote,
        int                                      note2MidiNote,
        int                                      searchStart,
        int                                      sampleRate) const = 0;

    /** Human-readable identifier used as the YAML key under
     *  `metrics.legato_onset_ms` and in UI dropdowns. */
    [[nodiscard]] virtual const char* name() const noexcept = 0;
};

enum class LegatoOnsetDetectorKind
{
    PitchArrival,           ///< first frame stably in note 2's tolerance band
    PitchDeparture,         ///< first frame leaving note 1's tolerance band
    PitchMidpointCrossing,  ///< first frame closer to note 2 than note 1
    PitchSlopePeak,         ///< peak of directional Δcents/Δt across the slide
    TargetedSpectralFlux,   ///< STFT flux concentrated in note 2's non-overlapping bins
    HarmonicEnergyBalance,  ///< normalised STFT harmonic energy balance E2 / (E1 + E2)
};

[[nodiscard]] const char* toString (LegatoOnsetDetectorKind k) noexcept;
[[nodiscard]] std::optional<LegatoOnsetDetectorKind> legatoOnsetDetectorKindFromString (
    const std::string& s) noexcept;

/** All knobs for every legato detector — one struct so YAML and the UI
 *  can round-trip a single block and switch detectors post-hoc without
 *  re-rendering. */
struct LegatoOnsetDetectorConfig
{
    LegatoOnsetDetectorKind kind { LegatoOnsetDetectorKind::TargetedSpectralFlux };

    /** Confidence threshold every pitch-based detector applies before
     *  consulting a frame.  YIN-style detectors return `1 − d_min`. */
    float pitchConfidence       { 0.8f };

    // PitchArrival
    float arrivalCentsTolerance { 20.0f };
    int   arrivalSustainMs      { 50 };

    // PitchDeparture
    float departureCentsTolerance { 20.0f };

    // PitchSlopePeak — fraction of the slide's peak |Δcents/Δt| at which
    // the detector fires.  Mirrors the new RMS d/dt detector: threshold
    // scales with the slide's prominence rather than absolute units.
    float slopeDtPeakFraction   { 0.3f };

    // TargetedSpectralFlux
    int   spectralFftSize       { 2048 };
    int   spectralHopSize       { 256 };
    /** Number of harmonics per note (fundamental + N − 1 partials) over
     *  which to accumulate flux.  5 catches the bulk of musical energy
     *  for most instruments without diluting into noise. */
    int   numHarmonics          { 5 };
    /** Half-width of the harmonic capture band around each partial. */
    float bandwidthCents        { 50.0f };
    /** Anchor placement inside the confirmed transition flux lobe, expressed as
     *  a fraction of that lobe's peak in [0.01, 1.0].  Lobe selection itself
     *  uses fixed prominence thresholds (0.30 / 0.40 of the transition-window
     *  global peak + HarmonicEnergyBalance confirmation) so raising this knob
     *  never skips the real transition lobe.  Default 1.0 anchors at the lobe
     *  peak, which is symmetric under adaptive FFT window widening (2048–8192)
     *  and aligns with perceptual beat placement across low and high registers. */
    float fluxDtPeakFraction    { 1.0f };

    // HarmonicEnergyBalance — crossing threshold on R(t) = E2 / (E1 + E2),
    // clamped to [0.1, 0.9].  Default 0.5 = equal energy between notes.
    float balanceThreshold      { 0.5f };

    /** Explicit sounding transposition offset in semitones (e.g. -12 for
     *  double basses / contrabassoon, +12 for piccolo / celesta, +24 for
     *  glockenspiel).  When 0, spectral legato detectors also auto-detect
     *  ±12 / +24 octave transpositions from the held Note-1 spectrum. */
    int   soundingOffsetSemitones { 0 };
};

/** Inspect a steady audio segment `[windowStartSample, windowStartSample + windowLengthSamples)`
 *  for an octave transposition relative to @p writtenMidiNote.
 *  Returns `-12`, `0`, `+12`, or `+24` semitones using odd-partial harmonic
 *  comb ratios with conservative margins so concert-pitch instruments never
 *  false-trigger. */
[[nodiscard]] int detectSoundingOctaveOffsetSemitones (
    const juce::AudioBuffer<float>& buf,
    int                             writtenMidiNote,
    int                             windowStartSample,
    int                             windowLengthSamples,
    int                             sampleRate);

[[nodiscard]] std::unique_ptr<LegatoOnsetDetector> makeLegatoOnsetDetector (
    LegatoOnsetDetectorKind kind, const LegatoOnsetDetectorConfig& cfg);

[[nodiscard]] inline constexpr std::array<LegatoOnsetDetectorKind, 6>
allLegatoOnsetDetectorKinds() noexcept
{
    return { LegatoOnsetDetectorKind::PitchArrival,
              LegatoOnsetDetectorKind::PitchDeparture,
              LegatoOnsetDetectorKind::PitchMidpointCrossing,
              LegatoOnsetDetectorKind::PitchSlopePeak,
              LegatoOnsetDetectorKind::TargetedSpectralFlux,
              LegatoOnsetDetectorKind::HarmonicEnergyBalance };
}

[[nodiscard]] juce::String describeLegatoOnsetDetectorKind (LegatoOnsetDetectorKind k);

/** Pitch-slope envelope for the analysis-lane trace + the SlopePeak
 *  detector.  Returns one value per pitch frame in cents per millisecond,
 *  computed from the zero-phase 3-point median-filtered pitch contour via
 *  a symmetric 5-point Savitzky-Golay first derivative (3-point central
 *  difference at boundaries).  When @p note1MidiNote is provided, uses the
 *  interval-aware octave-error filter so large legato leaps (> 7 semitones)
 *  are preserved without clipping, and takes the signed slope in the
 *  direction of `note2 - note1` (`max(0, dir * Δcents/Δt)`), falling back
 *  to `|Δcents/Δt|` only for unison or when @p note1MidiNote is omitted. */
[[nodiscard]] std::vector<float> computePitchSlope (
    const std::vector<analysis::PitchFrame>& frames,
    int                                      note2MidiNote,
    float                                    confidenceThreshold,
    std::optional<int>                       note1MidiNote = std::nullopt);

/** Return a copy of @p frames with octave-error glitches removed.  YIN
 *  is prone to locking onto subharmonics during pitch transitions (the
 *  difference function bottoms out at 2× or 4× the true period), and
 *  the resulting frame can be 1200–2400 cents away from the surrounding
 *  pitch trend.  Those frames pollute slope + midpoint calculations.
 *
 *  Heuristic: any frame whose frequency differs from the anchor (last
 *  accepted frame's frequency) by more than a 1.5× factor (≈ 700 cents)
 *  is treated as a glitch — its frequencyHz / confidence are zeroed in
 *  the returned vector.  The anchor advances on each accepted frame, so
 *  real legato slides (≤ ~100 cents per 10 ms step) glide through
 *  cleanly. */
[[nodiscard]] std::vector<analysis::PitchFrame> filterPitchOctaveErrors (
    const std::vector<analysis::PitchFrame>& frames);

/** Interval-aware octave-error filter for legato transitions between
 *  @p note1MidiNote and @p note2MidiNote.  Zeroes frames with
 *  `confidence < 0.3f` or whose frequency falls outside
 *  `[min(f1, f2) / 1.15, max(f1, f2) * 1.15]` (~±240 cents around the
 *  expected interval span), rejecting subharmonic / octave / Nyquist
 *  glitches without wiping out large real leaps (octaves, 10ths, etc.). */
[[nodiscard]] std::vector<analysis::PitchFrame> filterPitchOctaveErrors (
    const std::vector<analysis::PitchFrame>& frames,
    int                                      note1MidiNote,
    int                                      note2MidiNote);

/** One timestamped sample on a legato spectral trace (Targeted Spectral Flux
 *  or Harmonic Energy Balance), shared between the detectors and the
 *  inspector's Lane 3 visualiser so curves and markers never drift. */
struct LegatoTraceFrame
{
    double timeSeconds { 0.0 };
    int    sampleIndex { 0 };
    float  value       { 0.0f };
};

/** Per-frame Note-2 targeted harmonic-band spectral flux curve (normalised
 *  log-compressed per-harmonic band energy summed across non-overlapping
 *  FFT bins of each partial, invariant to in-band vibrato even on high
 *  harmonics, with adaptive FFT size for narrow intervals and pre-transition
 *  template subtraction fallback on octaves/unison). */
[[nodiscard]] std::vector<LegatoTraceFrame> computeTargetedSpectralFlux (
    const juce::AudioBuffer<float>&   buf,
    int                               note1,
    int                               note2,
    int                               searchStart,
    int                               sampleRate,
    const LegatoOnsetDetectorConfig&  cfg);

/** Per-frame 3-frame-smoothed harmonic energy balance in `[0, 1]` across
 *  Note 1 vs Note 2's non-overlapping harmonic bins (steady-state
 *  normalised, with adaptive FFT size for narrow intervals and dedicated
 *  odd-harmonic handling for ascending and descending octaves). */
[[nodiscard]] std::vector<LegatoTraceFrame> computeHarmonicEnergyBalance (
    const juce::AudioBuffer<float>&   buf,
    int                               note1,
    int                               note2,
    int                               searchStart,
    int                               sampleRate,
    const LegatoOnsetDetectorConfig&  cfg);

/** Result of `analyzeHeldNotePolyphony`: detects whether a patch classified as
 *  `type: legato` is actually polyphonic (Note 1 stays sustained at full volume
 *  500–750 ms after Note 2 begins while MIDI Note 1 is held continuously). */
struct HeldNotePolyphonyResult
{
    bool  audible        { false };
    bool  isPolyphonic   { false };
    float note1Retention { 0.0f };  ///< RMS amplitude ratio e1_held / e1_pre
    float note2Ratio     { 0.0f };  ///< RMS amplitude ratio e2_held / e1_pre
    float note2RiseRatio { 0.0f };  ///< RMS amplitude ratio e2_held / e2_pre
};

[[nodiscard]] HeldNotePolyphonyResult analyzeHeldNotePolyphony (
    const juce::AudioBuffer<float>& buf,
    int                             note1,
    int                             note2,
    int                             note1OnSample,
    int                             note2OnSample,
    int                             sampleRate);

}  // namespace vstdelayest::measure
