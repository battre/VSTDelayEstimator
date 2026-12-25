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
#include "Articulation.h"

#include <cstring>

namespace vstdelayest::schemas
{

const char* toString (ArticulationType t) noexcept
{
    switch (t)
    {
        case ArticulationType::Short:      return "short";
        case ArticulationType::Sustain:    return "sustain";
        case ArticulationType::Legato:     return "legato";
        case ArticulationType::Trill:      return "trill";
        case ArticulationType::FromPrefix: return "from-prefix";
    }
    return "sustain";
}

std::optional<ArticulationType> articulationTypeFromString (const std::string& s) noexcept
{
    if (s == "short")       return ArticulationType::Short;
    if (s == "sustain")     return ArticulationType::Sustain;
    if (s == "legato")      return ArticulationType::Legato;
    if (s == "trill")       return ArticulationType::Trill;
    if (s == "from-prefix") return ArticulationType::FromPrefix;
    return std::nullopt;
}

const char* toString (LegatoDirection d) noexcept
{
    return d == LegatoDirection::Up ? "up" : "down";
}

std::optional<LegatoDirection> legatoDirectionFromString (const std::string& s) noexcept
{
    if (s == "up")   return LegatoDirection::Up;
    if (s == "down") return LegatoDirection::Down;
    return std::nullopt;
}

}  // namespace vstdelayest::schemas

namespace YAML
{

using namespace vstdelayest::schemas;

// ── MidiPrefixEvent (variant) ────────────────────────────────────────────────

Node convert<MidiPrefixEvent>::encode (const MidiPrefixEvent& rhs)
{
    Node node;
    std::visit ([&] (const auto& ev)
    {
        using T = std::decay_t<decltype (ev)>;
        if constexpr (std::is_same_v<T, CcEvent>)
        {
            node["kind"]       = "cc";
            node["channel"]    = ev.channel;
            node["controller"] = ev.controller;
            node["value"]      = ev.value;
            if (! ev.comment.empty())
                node["comment"] = ev.comment;
        }
        else if constexpr (std::is_same_v<T, NoteEvent>)
        {
            node["kind"]        = "note";
            node["channel"]     = ev.channel;
            node["note"]        = ev.note;
            node["velocity"]    = ev.velocity;
            node["duration_ms"] = ev.durationMs;
            if (! ev.comment.empty())
                node["comment"] = ev.comment;
        }
        else if constexpr (std::is_same_v<T, ProgramChangeEvent>)
        {
            node["kind"]    = "program_change";
            node["channel"] = ev.channel;
            node["program"] = ev.program;
            if (! ev.comment.empty())
                node["comment"] = ev.comment;
        }
    }, rhs);
    return node;
}

bool convert<MidiPrefixEvent>::decode (const Node& node, MidiPrefixEvent& rhs)
{
    if (! node.IsMap() || ! node["kind"])
        return false;

    const auto kind = node["kind"].as<std::string>();

    if (kind == "cc")
    {
        CcEvent ev;
        if (node["channel"])    ev.channel    = node["channel"].as<int>();
        if (node["controller"]) ev.controller = node["controller"].as<int>();
        if (node["value"])      ev.value      = node["value"].as<int>();
        if (node["comment"])    ev.comment    = node["comment"].as<std::string>();
        rhs = ev;
        return true;
    }
    if (kind == "note")
    {
        NoteEvent ev;
        if (node["channel"])     ev.channel    = node["channel"].as<int>();
        if (node["note"])        ev.note       = node["note"].as<int>();
        if (node["velocity"])    ev.velocity   = node["velocity"].as<int>();
        if (node["duration_ms"]) ev.durationMs = node["duration_ms"].as<int>();
        if (node["comment"])     ev.comment    = node["comment"].as<std::string>();
        rhs = ev;
        return true;
    }
    if (kind == "program_change")
    {
        ProgramChangeEvent ev;
        if (node["channel"]) ev.channel = node["channel"].as<int>();
        if (node["program"]) ev.program = node["program"].as<int>();
        if (node["comment"]) ev.comment = node["comment"].as<std::string>();
        rhs = ev;
        return true;
    }
    return false;
}

// ── Prefix ───────────────────────────────────────────────────────────────────

Node convert<Prefix>::encode (const Prefix& rhs)
{
    Node node;
    Node events (NodeType::Sequence);
    for (const auto& ev : rhs.events)
        events.push_back (ev);
    node["events"]    = events;
    node["settle_ms"] = rhs.settleMs;
    return node;
}

bool convert<Prefix>::decode (const Node& node, Prefix& rhs)
{
    if (! node.IsMap())
        return false;

    if (const auto evs = node["events"]; evs && evs.IsSequence())
    {
        rhs.events.clear();
        rhs.events.reserve (evs.size());
        for (const auto& ev : evs)
            rhs.events.push_back (ev.as<MidiPrefixEvent>());
    }
    if (node["settle_ms"]) rhs.settleMs = node["settle_ms"].as<int>();
    return true;
}

// ── ResetCc ──────────────────────────────────────────────────────────────────

Node convert<ResetCc>::encode (const ResetCc& rhs)
{
    Node node;
    node["controller"] = rhs.controller;
    node["value"]      = rhs.value;
    if (! rhs.comment.empty())
        node["comment"] = rhs.comment;
    return node;
}

bool convert<ResetCc>::decode (const Node& node, ResetCc& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["controller"]) rhs.controller = node["controller"].as<int>();
    if (node["value"])      rhs.value      = node["value"].as<int>();
    if (node["comment"])    rhs.comment    = node["comment"].as<std::string>();
    return true;
}

// ── PlayableRange ────────────────────────────────────────────────────────────

Node convert<PlayableRange>::encode (const PlayableRange& rhs)
{
    Node node;
    node["low"]  = rhs.low;
    node["high"] = rhs.high;
    node["step"] = rhs.step;
    return node;
}

bool convert<PlayableRange>::decode (const Node& node, PlayableRange& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["low"])  rhs.low  = node["low"].as<int>();
    if (node["high"]) rhs.high = node["high"].as<int>();
    if (node["step"]) rhs.step = node["step"].as<int>();
    return true;
}

// ── LegatoConfig ─────────────────────────────────────────────────────────────

// ── ShortOnsetConfig ─────────────────────────────────────────────────────────

Node convert<ShortOnsetConfig>::encode (const ShortOnsetConfig& rhs)
{
    Node node;
    node["kind"]                       = rhs.kind;
    node["absolute_dbfs"]              = rhs.absoluteDbfs;
    node["peak_relative_db_below_peak"] = rhs.peakRelativeDbBelowPeak;
    node["rms_window_ms"]              = rhs.rmsWindowMs;
    node["rms_hop_ms"]                 = rhs.rmsHopMs;
    node["rms_rise_ratio"]             = rhs.rmsRiseRatio;
    node["rms_dt_peak_fraction"]       = rhs.rmsDtPeakFraction;
    node["rms_peak_floor_db"]          = rhs.rmsPeakFloorDb;
    node["spectral_fft_size"]          = rhs.spectralFftSize;
    node["spectral_hop_size"]          = rhs.spectralHopSize;
    node["spectral_flux_rise_factor"]  = rhs.spectralFluxRiseFactor;
    node["hfc_rise_factor"]            = rhs.hfcRiseFactor;
    node["high_pass_cutoff_hz"]        = rhs.highPassCutoffHz;
    if (rhs.earlyPeakDbBelow != -12.0f)
        node["early_peak_db_below"]    = rhs.earlyPeakDbBelow;
    if (rhs.earlyPeakWindowMs != 150)
        node["early_peak_window_ms"]   = rhs.earlyPeakWindowMs;
    return node;
}

bool convert<ShortOnsetConfig>::decode (const Node& node, ShortOnsetConfig& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["kind"])                       rhs.kind                   = node["kind"].as<std::string>();
    if (node["absolute_dbfs"])              rhs.absoluteDbfs           = node["absolute_dbfs"].as<float>();
    if (node["peak_relative_db_below_peak"]) rhs.peakRelativeDbBelowPeak = node["peak_relative_db_below_peak"].as<float>();
    if (node["rms_window_ms"])              rhs.rmsWindowMs            = node["rms_window_ms"].as<int>();
    if (node["rms_hop_ms"])                 rhs.rmsHopMs               = node["rms_hop_ms"].as<int>();
    if (node["rms_rise_ratio"])             rhs.rmsRiseRatio           = node["rms_rise_ratio"].as<double>();
    if (node["rms_dt_peak_fraction"])       rhs.rmsDtPeakFraction      = node["rms_dt_peak_fraction"].as<double>();
    if (node["rms_peak_floor_db"])          rhs.rmsPeakFloorDb         = node["rms_peak_floor_db"].as<double>();
    if (node["spectral_fft_size"])          rhs.spectralFftSize        = node["spectral_fft_size"].as<int>();
    if (node["spectral_hop_size"])          rhs.spectralHopSize        = node["spectral_hop_size"].as<int>();
    if (node["spectral_flux_rise_factor"])  rhs.spectralFluxRiseFactor = node["spectral_flux_rise_factor"].as<double>();
    if (node["hfc_rise_factor"])            rhs.hfcRiseFactor          = node["hfc_rise_factor"].as<double>();
    if (node["high_pass_cutoff_hz"])        rhs.highPassCutoffHz       = node["high_pass_cutoff_hz"].as<double>();
    if (node["early_peak_db_below"])        rhs.earlyPeakDbBelow       = node["early_peak_db_below"].as<float>();
    if (node["early_peak_window_ms"])       rhs.earlyPeakWindowMs      = node["early_peak_window_ms"].as<int>();
    return true;
}

// ── LegatoOnsetConfig ────────────────────────────────────────────────────────

Node convert<LegatoOnsetConfig>::encode (const LegatoOnsetConfig& rhs)
{
    Node node;
    node["kind"]                       = rhs.kind;
    node["pitch_confidence"]           = rhs.pitchConfidence;
    node["arrival_cents_tolerance"]    = rhs.arrivalCentsTolerance;
    node["arrival_sustain_ms"]         = rhs.arrivalSustainMs;
    node["departure_cents_tolerance"]  = rhs.departureCentsTolerance;
    node["slope_dt_peak_fraction"]     = rhs.slopeDtPeakFraction;
    node["spectral_fft_size"]          = rhs.spectralFftSize;
    node["spectral_hop_size"]          = rhs.spectralHopSize;
    node["num_harmonics"]              = rhs.numHarmonics;
    node["bandwidth_cents"]            = rhs.bandwidthCents;
    node["flux_dt_peak_fraction"]      = rhs.fluxDtPeakFraction;
    node["balance_threshold"]          = rhs.balanceThreshold;
    return node;
}

bool convert<LegatoOnsetConfig>::decode (const Node& node, LegatoOnsetConfig& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["kind"])                       rhs.kind                    = node["kind"].as<std::string>();
    if (node["pitch_confidence"])           rhs.pitchConfidence         = node["pitch_confidence"].as<float>();
    if (node["arrival_cents_tolerance"])    rhs.arrivalCentsTolerance   = node["arrival_cents_tolerance"].as<float>();
    if (node["arrival_sustain_ms"])         rhs.arrivalSustainMs        = node["arrival_sustain_ms"].as<int>();
    if (node["departure_cents_tolerance"])  rhs.departureCentsTolerance = node["departure_cents_tolerance"].as<float>();
    if (node["slope_dt_peak_fraction"])     rhs.slopeDtPeakFraction     = node["slope_dt_peak_fraction"].as<float>();
    if (node["spectral_fft_size"])          rhs.spectralFftSize         = node["spectral_fft_size"].as<int>();
    if (node["spectral_hop_size"])          rhs.spectralHopSize         = node["spectral_hop_size"].as<int>();
    if (node["num_harmonics"])              rhs.numHarmonics            = node["num_harmonics"].as<int>();
    if (node["bandwidth_cents"])            rhs.bandwidthCents          = node["bandwidth_cents"].as<float>();
    if (node["flux_dt_peak_fraction"])      rhs.fluxDtPeakFraction      = node["flux_dt_peak_fraction"].as<float>();
    if (node["balance_threshold"])          rhs.balanceThreshold        = node["balance_threshold"].as<float>();
    return true;
}

// ── SustainOnsetConfig ──────────────────────────────────────────────────────

Node convert<SustainOnsetConfig>::encode (const SustainOnsetConfig& rhs)
{
    Node node;
    node["kind"]                       = rhs.kind;
    node["rms_window_ms"]              = rhs.rmsWindowMs;
    node["sustain_percent"]            = rhs.sustainPercent;
    node["rms_dt_peak_fraction"]       = rhs.rmsDtPeakFraction;
    node["rms_peak_floor_db"]          = rhs.rmsPeakFloorDb;
    node["pitch_confidence"]           = rhs.pitchConfidence;
    node["arrival_cents_tolerance"]    = rhs.arrivalCentsTolerance;
    node["arrival_sustain_ms"]         = rhs.arrivalSustainMs;
    node["spectral_fft_size"]          = rhs.spectralFftSize;
    node["spectral_hop_size"]          = rhs.spectralHopSize;
    node["flux_dt_peak_fraction"]      = rhs.fluxDtPeakFraction;
    if (rhs.earlyPeakDbBelow != -12.0f)
        node["early_peak_db_below"]    = rhs.earlyPeakDbBelow;
    if (rhs.earlyPeakWindowMs != 150)
        node["early_peak_window_ms"]   = rhs.earlyPeakWindowMs;
    return node;
}

bool convert<SustainOnsetConfig>::decode (const Node& node, SustainOnsetConfig& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["kind"])                    rhs.kind                  = node["kind"].as<std::string>();
    if (node["rms_window_ms"])           rhs.rmsWindowMs           = node["rms_window_ms"].as<int>();
    if (node["sustain_percent"])         rhs.sustainPercent        = node["sustain_percent"].as<float>();
    if (node["rms_dt_peak_fraction"])    rhs.rmsDtPeakFraction     = node["rms_dt_peak_fraction"].as<float>();
    if (node["rms_peak_floor_db"])       rhs.rmsPeakFloorDb        = node["rms_peak_floor_db"].as<float>();
    if (node["pitch_confidence"])        rhs.pitchConfidence       = node["pitch_confidence"].as<float>();
    if (node["arrival_cents_tolerance"]) rhs.arrivalCentsTolerance = node["arrival_cents_tolerance"].as<float>();
    if (node["arrival_sustain_ms"])      rhs.arrivalSustainMs      = node["arrival_sustain_ms"].as<int>();
    if (node["spectral_fft_size"])       rhs.spectralFftSize       = node["spectral_fft_size"].as<int>();
    if (node["spectral_hop_size"])       rhs.spectralHopSize       = node["spectral_hop_size"].as<int>();
    if (node["flux_dt_peak_fraction"])   rhs.fluxDtPeakFraction    = node["flux_dt_peak_fraction"].as<float>();
    if (node["early_peak_db_below"])     rhs.earlyPeakDbBelow      = node["early_peak_db_below"].as<float>();
    if (node["early_peak_window_ms"])    rhs.earlyPeakWindowMs     = node["early_peak_window_ms"].as<int>();
    return true;
}

// ── LegatoConfig ─────────────────────────────────────────────────────────────

Node convert<LegatoConfig>::encode (const LegatoConfig& rhs)
{
    Node node;
    node["hold_first_ms"] = rhs.holdFirstMs;
    if (rhs.holdSecondMs != 2000)
        node["hold_second_ms"] = rhs.holdSecondMs;

    Node intervals (NodeType::Sequence);
    intervals.SetStyle (EmitterStyle::Flow);
    for (const auto i : rhs.intervals)
        intervals.push_back (i);
    node["intervals"] = intervals;

    Node directions (NodeType::Sequence);
    directions.SetStyle (EmitterStyle::Flow);
    for (const auto d : rhs.directions)
        directions.push_back (std::string (vstdelayest::schemas::toString (d)));
    node["directions"] = directions;

    return node;
}

bool convert<LegatoConfig>::decode (const Node& node, LegatoConfig& rhs)
{
    if (! node.IsMap())
        return false;

    if (node["hold_first_ms"])  rhs.holdFirstMs  = node["hold_first_ms"].as<int>();
    if (node["hold_second_ms"]) rhs.holdSecondMs = node["hold_second_ms"].as<int>();

    if (const auto ivs = node["intervals"]; ivs && ivs.IsSequence())
    {
        rhs.intervals.clear();
        rhs.intervals.reserve (ivs.size());
        for (const auto& v : ivs)
            rhs.intervals.push_back (v.as<int>());
    }
    if (const auto dirs = node["directions"]; dirs && dirs.IsSequence())
    {
        rhs.directions.clear();
        rhs.directions.reserve (dirs.size());
        for (const auto& v : dirs)
            if (auto d = vstdelayest::schemas::legatoDirectionFromString (v.as<std::string>()))
                rhs.directions.push_back (*d);
    }
    return true;
}

// ── CcRampConfig ─────────────────────────────────────────────────────────────

Node convert<CcRampConfig>::encode (const CcRampConfig& rhs)
{
    Node node;
    node["cc_number"]    = rhs.ccNumber;
    node["start_value"]  = rhs.startValue;
    node["peak_value"]   = rhs.peakValue;
    node["ramp_up_ms"]   = rhs.rampUpMs;
    node["ramp_down_ms"] = rhs.rampDownMs;
    return node;
}

bool convert<CcRampConfig>::decode (const Node& node, CcRampConfig& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["cc_number"])    rhs.ccNumber   = node["cc_number"].as<int>();
    if (node["start_value"])  rhs.startValue = node["start_value"].as<int>();
    if (node["peak_value"])   rhs.peakValue  = node["peak_value"].as<int>();
    if (node["ramp_up_ms"])   rhs.rampUpMs   = node["ramp_up_ms"].as<int>();
    if (node["ramp_down_ms"]) rhs.rampDownMs = node["ramp_down_ms"].as<int>();
    return true;
}

// ── RoundRobinReport ────────────────────────────────────────────────────────

Node convert<RoundRobinReport>::encode (const RoundRobinReport& rhs)
{
    Node node;
    node["count"]                  = rhs.count;
    node["ordering"]               = rhs.ordering;
    node["hits_probed"]            = rhs.hitsProbed;
    node["strikes"]                = rhs.strikes;
    node["hit_max_without_strike"] = rhs.hitMaxWithoutStrike;
    if (! rhs.lastProbedAt.empty())
        node["last_probed_at"] = rhs.lastProbedAt;
    return node;
}

bool convert<RoundRobinReport>::decode (const Node& node, RoundRobinReport& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["count"])                  rhs.count               = node["count"].as<int>();
    if (node["ordering"])               rhs.ordering            = node["ordering"].as<std::string>();
    if (node["hits_probed"])            rhs.hitsProbed          = node["hits_probed"].as<int>();
    if (node["strikes"])                rhs.strikes             = node["strikes"].as<int>();
    if (node["hit_max_without_strike"]) rhs.hitMaxWithoutStrike = node["hit_max_without_strike"].as<bool>();
    if (node["last_probed_at"])         rhs.lastProbedAt        = node["last_probed_at"].as<std::string>();
    return true;
}

// ── Articulation ─────────────────────────────────────────────────────────────

Node convert<Articulation>::encode (const Articulation& rhs)
{
    Node node;
    node["schema"] = rhs.schema;
    node["patch"]  = rhs.patch;
    node["name"]   = rhs.name;
    node["type"]   = std::string (vstdelayest::schemas::toString (rhs.type));
    node["prefix"] = rhs.prefix;

    Node resetCcs (NodeType::Sequence);
    for (const auto& cc : rhs.resetCcs)
        resetCcs.push_back (cc);
    node["reset_ccs"] = resetCcs;

    node["range"] = rhs.range;
    if (rhs.legato.has_value())
        node["legato"] = *rhs.legato;
    if (rhs.shortOnset.has_value())
        node["short_onset"] = *rhs.shortOnset;
    if (rhs.legatoOnset.has_value())
        node["legato_onset"] = *rhs.legatoOnset;
    if (rhs.sustainOnset.has_value())
        node["sustain_onset"] = *rhs.sustainOnset;
    if (rhs.ccRamp.has_value())
        node["cc_ramp"] = *rhs.ccRamp;

    if (rhs.velocitiesOverride.has_value())
    {
        Node vels (NodeType::Sequence);
        vels.SetStyle (EmitterStyle::Flow);
        for (const auto v : *rhs.velocitiesOverride)
            vels.push_back (v);
        node["velocities"] = vels;
    }
    if (rhs.cc1Override.has_value())
    {
        Node cc1s (NodeType::Sequence);
        cc1s.SetStyle (EmitterStyle::Flow);
        for (const auto v : *rhs.cc1Override) cc1s.push_back (v);
        node["cc1"] = cc1s;
    }
    if (rhs.cc11Override.has_value())
    {
        Node cc11s (NodeType::Sequence);
        cc11s.SetStyle (EmitterStyle::Flow);
        for (const auto v : *rhs.cc11Override) cc11s.push_back (v);
        node["cc11"] = cc11s;
    }
    if (rhs.repetitionsOverride.has_value())
        node["repetitions"] = *rhs.repetitionsOverride;
    if (rhs.warmupRepetitionsOverride.has_value())
        node["warmup_repetitions"] = *rhs.warmupRepetitionsOverride;
    if (rhs.adaptiveRepetitions.has_value())
        node["adaptive_repetitions"] = *rhs.adaptiveRepetitions;

    if (rhs.roundRobin.has_value())
        node["round_robin"] = *rhs.roundRobin;
    if (rhs.roundRobinTransition.has_value())
        node["round_robin_transition"] = *rhs.roundRobinTransition;

    if (rhs.soundingOffsetSemitones != 0)
        node["sounding_offset_semitones"] = rhs.soundingOffsetSemitones;

    if (rhs.recommendedTrackDelayMs.has_value())
        node["recommended_track_delay_ms"] = *rhs.recommendedTrackDelayMs;

    if (! rhs.recommendedTrackDelayMsByVelocity.empty())
    {
        Node m (NodeType::Map);
        for (const auto& [vel, delay] : rhs.recommendedTrackDelayMsByVelocity)
            m[vel] = delay;
        node["recommended_track_delay_ms_by_velocity"] = m;
    }

    if (rhs.recommendedAttackDelayMs.has_value())
        node["recommended_attack_delay_ms"] = *rhs.recommendedAttackDelayMs;

    if (! rhs.recommendedAttackDelayMsByVelocity.empty())
    {
        Node m (NodeType::Map);
        for (const auto& [vel, delay] : rhs.recommendedAttackDelayMsByVelocity)
            m[vel] = delay;
        node["recommended_attack_delay_ms_by_velocity"] = m;
    }

    if (rhs.chosenTrackDelayMs.has_value())
        node["chosen_track_delay_ms"] = *rhs.chosenTrackDelayMs;

    if (rhs.chosenAttackDelayMs.has_value())
        node["chosen_attack_delay_ms"] = *rhs.chosenAttackDelayMs;

    return node;
}

bool convert<Articulation>::decode (const Node& node, Articulation& rhs)
{
    if (! node.IsMap())
        return false;

    if (node["schema"]) rhs.schema = node["schema"].as<std::string>();
    if (node["patch"])  rhs.patch  = node["patch"].as<std::string>();
    if (node["name"])   rhs.name   = node["name"].as<std::string>();
    if (node["type"])
    {
        if (auto t = vstdelayest::schemas::articulationTypeFromString (node["type"].as<std::string>()))
            rhs.type = *t;
    }

    if (node["prefix"])    rhs.prefix = node["prefix"].as<Prefix>();
    if (const auto ccs = node["reset_ccs"]; ccs && ccs.IsSequence())
    {
        rhs.resetCcs.clear();
        rhs.resetCcs.reserve (ccs.size());
        for (const auto& cc : ccs)
            rhs.resetCcs.push_back (cc.as<ResetCc>());
    }
    if (node["range"])       rhs.range      = node["range"].as<PlayableRange>();
    if (node["legato"])      rhs.legato     = node["legato"].as<LegatoConfig>();
    if (node["short_onset"])   rhs.shortOnset   = node["short_onset"].as<ShortOnsetConfig>();
    if (node["legato_onset"])  rhs.legatoOnset  = node["legato_onset"].as<LegatoOnsetConfig>();
    if (node["sustain_onset"]) rhs.sustainOnset = node["sustain_onset"].as<SustainOnsetConfig>();
    if (node["cc_ramp"])       rhs.ccRamp       = node["cc_ramp"].as<CcRampConfig>();

    if (const auto vels = node["velocities"]; vels && vels.IsSequence())
    {
        std::vector<int> v;
        v.reserve (vels.size());
        for (const auto& x : vels)
            v.push_back (x.as<int>());
        rhs.velocitiesOverride = std::move (v);
    }
    if (const auto cc1s = node["cc1"]; cc1s && cc1s.IsSequence())
    {
        std::vector<int> v;
        v.reserve (cc1s.size());
        for (const auto& x : cc1s)
            v.push_back (x.as<int>());
        rhs.cc1Override = std::move (v);
    }
    if (const auto cc11s = node["cc11"]; cc11s && cc11s.IsSequence())
    {
        std::vector<int> v;
        v.reserve (cc11s.size());
        for (const auto& x : cc11s)
            v.push_back (x.as<int>());
        rhs.cc11Override = std::move (v);
    }
    if (node["repetitions"])
        rhs.repetitionsOverride = node["repetitions"].as<int>();
    if (node["warmup_repetitions"])
        rhs.warmupRepetitionsOverride = node["warmup_repetitions"].as<int>();
    if (node["adaptive_repetitions"])
        rhs.adaptiveRepetitions = node["adaptive_repetitions"].as<bool>();

    if (node["round_robin"]) rhs.roundRobin = node["round_robin"].as<RoundRobinReport>();
    if (node["round_robin_transition"])
        rhs.roundRobinTransition = node["round_robin_transition"].as<RoundRobinReport>();
    if (node["sounding_offset_semitones"])
        rhs.soundingOffsetSemitones = node["sounding_offset_semitones"].as<int>();

    if (node["recommended_track_delay_ms"])
        rhs.recommendedTrackDelayMs = node["recommended_track_delay_ms"].as<int>();

    if (const auto m = node["recommended_track_delay_ms_by_velocity"]; m && m.IsMap())
    {
        rhs.recommendedTrackDelayMsByVelocity.clear();
        for (auto it = m.begin(); it != m.end(); ++it)
            rhs.recommendedTrackDelayMsByVelocity.emplace (
                it->first.as<int>(), it->second.as<int>());
    }

    if (node["recommended_attack_delay_ms"])
        rhs.recommendedAttackDelayMs = node["recommended_attack_delay_ms"].as<int>();

    if (const auto m = node["recommended_attack_delay_ms_by_velocity"]; m && m.IsMap())
    {
        rhs.recommendedAttackDelayMsByVelocity.clear();
        for (auto it = m.begin(); it != m.end(); ++it)
            rhs.recommendedAttackDelayMsByVelocity.emplace (
                it->first.as<int>(), it->second.as<int>());
    }

    if (node["chosen_track_delay_ms"])
        rhs.chosenTrackDelayMs = node["chosen_track_delay_ms"].as<int>();

    if (node["chosen_attack_delay_ms"])
        rhs.chosenAttackDelayMs = node["chosen_attack_delay_ms"].as<int>();

    return true;
}

}  // namespace YAML
