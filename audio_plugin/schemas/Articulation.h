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

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "../io/YamlInclude.h"

#include "MidiEvent.h"

namespace vstdelayest::schemas
{

enum class ArticulationType
{
    Short,
    Sustain,
    Legato,
    Trill,
    FromPrefix
};

const char* toString (ArticulationType t) noexcept;
std::optional<ArticulationType> articulationTypeFromString (const std::string& s) noexcept;

/** Direction of a legato interval. */
enum class LegatoDirection
{
    Up,
    Down
};

const char* toString (LegatoDirection d) noexcept;
std::optional<LegatoDirection> legatoDirectionFromString (const std::string& s) noexcept;

struct Prefix
{
    std::vector<MidiPrefixEvent> events;
    int settleMs { 250 };

    friend bool operator== (const Prefix&, const Prefix&) = default;
};

struct ResetCc
{
    int         controller { 0 };
    int         value      { 0 };
    std::string comment;       ///< optional UTF-8 note, persisted when non-empty

    friend bool operator== (const ResetCc&, const ResetCc&) = default;
};

struct PlayableRange
{
    int low  { 36 };  ///< inclusive
    int high { 96 };  ///< inclusive
    int step { 3 };   ///< semitones

    friend bool operator== (const PlayableRange&, const PlayableRange&) = default;
};

struct LegatoConfig
{
    int                          holdFirstMs  { 1000 };
    std::vector<int>             intervals    { 2, 5, 7 };
    std::vector<LegatoDirection> directions   { LegatoDirection::Up, LegatoDirection::Down };
    int                          holdSecondMs { 2000 };

    friend bool operator== (const LegatoConfig&, const LegatoConfig&) = default;
};

/** Optional dynamic CC1/CC11 hairpin ramp for Sustain measurements.
 *  When present on an articulation, SustainStrategy::prepare emits smooth
 *  linear CC ramp events starting at note-on from @c startValue up to
 *  @c peakValue over @c rampUpMs (and optionally back down to @c startValue
 *  over @c rampDownMs when > 0).  Omitted from YAML when absent so existing
 *  articulation YAMLs remain unchanged. */
struct CcRampConfig
{
    int ccNumber   { 1 };     ///< MIDI CC number (typically 1 = Mod Wheel or 11 = Expression)
    int startValue { 20 };    ///< starting CC value (0..127)
    int peakValue  { 127 };   ///< peak CC value (0..127)
    int rampUpMs   { 1000 };  ///< upward ramp duration in ms (> 0)
    int rampDownMs { 0 };     ///< optional hairpin-down ramp duration in ms (>= 0)

    friend bool operator== (const CcRampConfig&, const CcRampConfig&) = default;
};

/** Shared default onset-detector YAML keys so the schema, Analyze tab,
 *  HTML report generator, Cell Viewer, and BatchRunner never drift out
 *  of sync when an articulation omits an explicit detector block. */
inline constexpr const char* kDefaultShortOnsetDetector   = "early_peak_threshold";
inline constexpr const char* kDefaultSustainOnsetDetector = "early_peak_threshold";
inline constexpr const char* kDefaultLegatoOnsetDetector  = "targeted_spectral_flux";

/** Peak amplitude floor (dBFS) below which a recorded cell is treated as
 *  silent / out-of-range and excluded from medians, recommendations, HTML
 *  reports, and the Cell Viewer. */
inline constexpr double kSilentCellFloorDbfs = -60.0;

/** Short-articulation onset-detector preferences.  Stored on the
 *  articulation so the analyze tab knows which detector's value to use as
 *  the headline recommendation, and so the cell inspector can render the
 *  detector's marker prominently.  All knobs are present so we can
 *  round-trip a single YAML block regardless of which detector kind is
 *  active. */
struct ShortOnsetConfig
{
    /** Detector kind expressed as the string used in the YAML / by
     *  `measure::onsetDetectorKindFromString`.  Default = kDefaultShortOnsetDetector. */
    std::string kind            { kDefaultShortOnsetDetector };

    float  absoluteDbfs              { -40.0f };
    float  peakRelativeDbBelowPeak   { -18.0f };
    int    rmsWindowMs               { 3 };
    int    rmsHopMs                  { 1 };
    double rmsRiseRatio              { 2.0 };
    /** Fraction of the cell's peak RMS d/dt at which the detector treats
     *  the attack as begun.  Mirrors `measure::OnsetDetectorConfig`. */
    double rmsDtPeakFraction         { 0.3 };
    /** Suppresses ratio firings whose absolute level is too far below the
     *  cell's peak.  See `measure::OnsetDetectorConfig::rmsPeakFloorDb`. */
    double rmsPeakFloorDb            { -20.0 };
    int    spectralFftSize           { 1024 };
    int    spectralHopSize           { 256 };
    double spectralFluxRiseFactor    { 2.0 };
    double hfcRiseFactor             { 2.5 };
    /** Cutoff for the high-pass-filtered RMS-derivative variant. */
    double highPassCutoffHz          { 200.0 };
    /** Early-peak threshold parameters (shared defaults with SustainOnsetConfig). */
    float  earlyPeakDbBelow          { -12.0f };
    int    earlyPeakWindowMs         { 150 };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const ShortOnsetConfig&, const ShortOnsetConfig&) = default;
#pragma clang diagnostic pop
};

/** Per-articulation sustain-onset detection parameters.  Parallel to
 *  @ref ShortOnsetConfig but for the amplitude / pitch / spectral
 *  detectors used on Sustain cells.  Lets each sustain articulation
 *  pick its own preferred detector + tuning while the project default
 *  is "perceptual_attack_time" via this struct's defaults. */
struct SustainOnsetConfig
{
    /** Detector kind expressed as the string used in the YAML / by
     *  `measure::sustainOnsetDetectorKindFromString`.  Default =
     *  kDefaultSustainOnsetDetector. */
    std::string kind                  { kDefaultSustainOnsetDetector };

    int    rmsWindowMs                { 10 };
    float  sustainPercent             { 0.90f };
    float  rmsDtPeakFraction          { 0.30f };
    float  rmsPeakFloorDb             { -40.0f };
    float  pitchConfidence            { 0.80f };
    float  arrivalCentsTolerance      { 50.0f };
    int    arrivalSustainMs           { 100 };
    int    spectralFftSize            { 2048 };
    int    spectralHopSize            { 256 };
    float  fluxDtPeakFraction         { 0.30f };
    float  earlyPeakDbBelow           { -12.0f };
    int    earlyPeakWindowMs          { 150 };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const SustainOnsetConfig&, const SustainOnsetConfig&) = default;
#pragma clang diagnostic pop
};

/** Per-articulation legato-transition-onset detection parameters.
 *  Parallel to @ref ShortOnsetConfig but for the pitch-dynamics detectors
 *  used on Legato cells. */
struct LegatoOnsetConfig
{
    /** Detector kind expressed as the string used in the YAML / by
     *  `measure::legatoOnsetDetectorKindFromString`.  Default =
     *  kDefaultLegatoOnsetDetector (works on crossfaded, glided, and ensemble legatos). */
    std::string kind                  { kDefaultLegatoOnsetDetector };

    float pitchConfidence             { 0.8f };
    float arrivalCentsTolerance       { 20.0f };
    int   arrivalSustainMs            { 50 };
    float departureCentsTolerance     { 20.0f };
    float slopeDtPeakFraction         { 0.3f };
    int   spectralFftSize             { 2048 };
    int   spectralHopSize             { 256 };
    int   numHarmonics                { 5 };
    float bandwidthCents              { 50.0f };
    float fluxDtPeakFraction          { 1.0f };
    float balanceThreshold            { 0.5f };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const LegatoOnsetConfig&, const LegatoOnsetConfig&) = default;
#pragma clang diagnostic pop
};

/** Persistable RR-probe result.  Written by the Sanity Checks page
 *  (`Run RR Probe`) and round-tripped through the articulation YAML so
 *  the rest of the system can read it without re-running the probe. */
struct RoundRobinReport
{
    /** Distinct round-robin variants observed during probing. */
    int         count                { 0 };
    /** "cyclic" / "random" / "inconclusive" — see
     *  `check::RoundRobinCheck::orderingToString`. */
    std::string ordering             { "inconclusive" };
    int         hitsProbed           { 0 };
    int         strikes              { 0 };
    /** True when the probe ran to its hit cap without any duplicate;
     *  @c count is then a *lower bound*. */
    bool        hitMaxWithoutStrike  { false };
    /** ISO-8601 UTC timestamp of when this probe ran. */
    std::string lastProbedAt;

    friend bool operator== (const RoundRobinReport&, const RoundRobinReport&) = default;
};

/** Schema: vstdelay/articulation/v1 */
struct Articulation
{
    static constexpr const char* kSchema = "vstdelay/articulation/v1";

    std::string             schema     { kSchema };
    std::string             patch;                      ///< relative path to patch.yaml
    std::string             name;
    ArticulationType        type       { ArticulationType::Sustain };

    Prefix                  prefix     {};
    std::vector<ResetCc>    resetCcs   {};
    PlayableRange           range      {};
    std::optional<LegatoConfig> legato {};
    /** Short-articulation only.  When absent, defaults are used. */
    std::optional<ShortOnsetConfig> shortOnset {};
    /** Legato-articulation only.  When absent, defaults are used. */
    std::optional<LegatoOnsetConfig> legatoOnset {};
    /** Sustain-articulation only.  When absent, defaults are used. */
    std::optional<SustainOnsetConfig> sustainOnset {};
    /** Optional dynamic CC1/CC11 hairpin ramp for Sustain measurements.
     *  When absent, static per-cell CC1/CC11 values are used. */
    std::optional<CcRampConfig> ccRamp {};

    /** Per-articulation overrides for measurement parameters.  When absent
     *  the articulation inherits the project's @ref MeasurementDefaults.
     *  Each is optional independently — an articulation can override only
     *  its velocities and still inherit repetitions / warmup. */
    std::optional<std::vector<int>> velocitiesOverride        {};
    std::optional<std::vector<int>> cc1Override               {};
    std::optional<std::vector<int>> cc11Override              {};
    std::optional<int>              repetitionsOverride       {};
    std::optional<int>              warmupRepetitionsOverride {};
    std::optional<bool>             adaptiveRepetitions       {};

    /** Result of the most recent RR probe (Sanity Checks → Run RR Probe).
     *  Persisted so other tooling — and the user, between sessions — can
     *  see how many distinct round-robin variants the patch cycles
     *  through and whether the order is cyclic or random. */
    std::optional<RoundRobinReport> roundRobin {};

    /** Legato-only: result of the two-note legato-transition RR probe (WP D).
     *  Omitted from YAML when absent. */
    std::optional<RoundRobinReport> roundRobinTransition {};

    /** Detected or user-configured sounding octave transposition in semitones
     *  relative to MIDI note numbers (e.g. -12 for double basses / contrabassoon,
     *  +12 for piccolo / celesta, +24 for glockenspiel; 0 = concert pitch).
     *  Omitted from YAML when 0. */
    int                             soundingOffsetSemitones { 0 };

    /** Filled in by analyze; preserved across articulation form saves. */
    std::optional<int>           recommendedTrackDelayMs {};
    std::map<int, int>           recommendedTrackDelayMsByVelocity {};

    /** Legato-only: recommended delay for phrase-start Note 1 attacks
     *  (while `recommendedTrackDelayMs` holds the Note 2 transition delay).
     *  Omitted from YAML for non-legato articulations. */
    std::optional<int>           recommendedAttackDelayMs {};
    std::map<int, int>           recommendedAttackDelayMsByVelocity {};

    /** Optionally written by audition; the audition tool prefers this over the
     *  recommendation if present.  Read-only on form save. */
    std::optional<int>           chosenTrackDelayMs {};

    /** Legato-only: user-chosen Note 1 attack delay written by AuditionPage. */
    std::optional<int>           chosenAttackDelayMs {};

    friend bool operator== (const Articulation&, const Articulation&) = default;
};

}  // namespace vstdelayest::schemas

namespace YAML
{
template<>
struct convert<vstdelayest::schemas::MidiPrefixEvent>
{
    static Node encode (const vstdelayest::schemas::MidiPrefixEvent& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::MidiPrefixEvent& rhs);
};

template<>
struct convert<vstdelayest::schemas::Prefix>
{
    static Node encode (const vstdelayest::schemas::Prefix& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::Prefix& rhs);
};

template<>
struct convert<vstdelayest::schemas::ResetCc>
{
    static Node encode (const vstdelayest::schemas::ResetCc& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::ResetCc& rhs);
};

template<>
struct convert<vstdelayest::schemas::PlayableRange>
{
    static Node encode (const vstdelayest::schemas::PlayableRange& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::PlayableRange& rhs);
};

template<>
struct convert<vstdelayest::schemas::ShortOnsetConfig>
{
    static Node encode (const vstdelayest::schemas::ShortOnsetConfig& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::ShortOnsetConfig& rhs);
};

template<>
struct convert<vstdelayest::schemas::LegatoOnsetConfig>
{
    static Node encode (const vstdelayest::schemas::LegatoOnsetConfig& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::LegatoOnsetConfig& rhs);
};

template<>
struct convert<vstdelayest::schemas::SustainOnsetConfig>
{
    static Node encode (const vstdelayest::schemas::SustainOnsetConfig& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::SustainOnsetConfig& rhs);
};

template<>
struct convert<vstdelayest::schemas::LegatoConfig>
{
    static Node encode (const vstdelayest::schemas::LegatoConfig& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::LegatoConfig& rhs);
};

template<>
struct convert<vstdelayest::schemas::CcRampConfig>
{
    static Node encode (const vstdelayest::schemas::CcRampConfig& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::CcRampConfig& rhs);
};

template<>
struct convert<vstdelayest::schemas::RoundRobinReport>
{
    static Node encode (const vstdelayest::schemas::RoundRobinReport& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::RoundRobinReport& rhs);
};

template<>
struct convert<vstdelayest::schemas::Articulation>
{
    static Node encode (const vstdelayest::schemas::Articulation& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::Articulation& rhs);
};
}  // namespace YAML
