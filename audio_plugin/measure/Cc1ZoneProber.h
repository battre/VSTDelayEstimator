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

#include <atomic>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "../hosting/HostedPluginManager.h"
#include "../io/YamlInclude.h"
#include "../schemas/Articulation.h"
#include "VelocityZoneProber.h"

namespace vstdelayest::measure
{

/** Single probed (CC1, onset delay) measurement point. */
struct Cc1ZonePoint
{
    int    cc1     { 0 };
    double delayMs { 0.0 };
    bool   valid   { false };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const Cc1ZonePoint&, const Cc1ZonePoint&) = default;
#pragma clang diagnostic pop
};

/** A contiguous MIDI CC1 zone with a consistent median onset delay. */
struct Cc1ZoneBand
{
    int    minCc1        { 0 };
    int    maxCc1        { 127 };
    double medianDelayMs { 0.0 };
    int    sampleCount   { 0 };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const Cc1ZoneBand&, const Cc1ZoneBand&) = default;
#pragma clang diagnostic pop
};

/** Complete CC1-zone discovery profile for one articulation, persisted to
 *  `<run_dir>/cc1_zones.yaml` and rendered in `report.html` / `master_report.html`. */
struct Cc1ZoneProfile
{
    std::string               articulationKey;
    std::string               articulationName;
    int                       probeNote { 60 };
    int                       startNote { 58 };
    std::vector<Cc1ZonePoint> points;
    std::vector<Cc1ZoneBand>  zones;
    /** Optional Legato Note-1 (attack) CC1 probe curve & zones extracted from
     *  the same legato probe renders (mirrors VelocityZoneProfile). */
    std::vector<Cc1ZonePoint> attackPoints;
    std::vector<Cc1ZoneBand>  attackZones;

    friend bool operator== (const Cc1ZoneProfile&, const Cc1ZoneProfile&) = default;
};

/** Pick one representative midpoint MIDI CC1 value per detected zone (clamped
 *  to [1, 127] so Niente patches at CC1=0 are avoided, strictly ascending and
 *  deduplicated).  Returns empty when @a zones is empty or exceeds @a maxZones. */
[[nodiscard]] std::vector<int> representativeCc1ValuesForZones (
    const std::vector<Cc1ZoneBand>& zones,
    std::size_t                     maxZones = 5);

/** Atomically persist CC1-zone profiles to @a file via `io::YamlIO::saveAtomic`. */
void saveCc1ZonesFile (const juce::File&                  file,
                       const std::vector<Cc1ZoneProfile>& profiles);

/** Load CC1-zone profiles from @a file.  Returns an empty vector if the file
 *  does not exist or cannot be parsed. */
[[nodiscard]] std::vector<Cc1ZoneProfile> loadCc1ZonesFile (const juce::File& file);

namespace Cc1ZoneProber
{

using Cc1ModelKind = VelocityZoneProber::VelocityModelKind;

struct AdaptiveCc1ModelResult
{
    Cc1ModelKind             kind                { Cc1ModelKind::Flat };
    std::vector<Cc1ZoneBand> zones;
    double                   linearSlopeMsPerCc1 { 0.0 };
    double                   linearInterceptMs   { 0.0 };
    double                   flatRmseMs          { 0.0 };
    double                   linearRmseMs        { 0.0 };
    double                   step2RmseMs         { 0.0 };
    double                   step3RmseMs         { 0.0 };
    double                   flatBic             { 0.0 };
    double                   linearBic           { 0.0 };
    double                   step2Bic            { 0.0 };
    double                   step3Bic            { 0.0 };
    double                   rSquared            { 0.0 };
};

/** Classify a coarse (CC1, delayMs) curve as Flat, LinearRamp, or discrete
 *  Zones (2 or 3 plateaus) via BIC model selection with a minimum step size. */
[[nodiscard]] AdaptiveCc1ModelResult classifyCc1Curve (
    const std::vector<Cc1ZonePoint>& points,
    double                           minStepMs = 10.0);

struct AdaptiveCc1ProbeResult
{
    bool                      gatePassed                { false };
    std::string               gateReason;
    int                       gatePitchesProbed         { 0 };
    int                       gateRepsPerCc1            { 1 };
    double                    gateMedianDeltaMs         { 0.0 };
    double                    gateSignConsistency       { 0.0 };
    double                    gateMinPeakDbfs           { -200.0 };
    std::vector<int>          sweepPitches;
    std::vector<Cc1ZonePoint> sweepPoints;
    AdaptiveCc1ModelResult    model;
    /** Legato Note-1 (attack) CC1 gate, sweep curve, and BIC model extracted
     *  from the exact same probe renders (empty / false for non-Legato). */
    bool                      attackGatePassed          { false };
    std::string               attackGateReason;
    double                    attackGateMedianDeltaMs   { 0.0 };
    double                    attackGateSignConsistency { 0.0 };
    std::vector<Cc1ZonePoint> attackSweepPoints;
    AdaptiveCc1ModelResult    attackModel;
    double                    elapsedSec                { 0.0 };
};

struct AdaptiveOptions
{
    int                sampleRate       { 48'000 };
    int                blockSize        { 512 };
    int                fixedVelocity    { 80 };
    int                fixedCc11        { 127 };
    /** Known round-robin count (0 = unknown -> defaults to 2).
     *  Probes up to `std::clamp(rr, 1, 5)` hits per CC1 point so cyclic RR
     *  phase rotation cancels out cleanly. */
    int                roundRobinCount  { 0 };
    double             minStepMs        { 10.0 };
    double             minPeakDbfs      { -62.0 };
    bool               refineBoundaries { true };
    bool               forceFullSweep   { false };
    std::set<int>      excludedNotes;
    std::atomic<bool>* cancelFlag       { nullptr };
};

/** Run the 3-stage adaptive CC1 probe (full-RR paired-pitch gate -> multi-pitch
 *  11-point CC1 sweep -> BIC model selection -> optional binary-search refinement). */
[[nodiscard]] AdaptiveCc1ProbeResult probeAdaptive (
    hosting::HostedPluginManager& manager,
    std::uint32_t                 pluginId,
    const schemas::Articulation&  art,
    const AdaptiveOptions&        opts = {});

}  // namespace Cc1ZoneProber

}  // namespace vstdelayest::measure

namespace YAML
{

template<>
struct convert<vstdelayest::measure::Cc1ZonePoint>
{
    static Node encode (const vstdelayest::measure::Cc1ZonePoint& rhs);
    static bool decode (const Node& node, vstdelayest::measure::Cc1ZonePoint& rhs);
};

template<>
struct convert<vstdelayest::measure::Cc1ZoneBand>
{
    static Node encode (const vstdelayest::measure::Cc1ZoneBand& rhs);
    static bool decode (const Node& node, vstdelayest::measure::Cc1ZoneBand& rhs);
};

template<>
struct convert<vstdelayest::measure::Cc1ZoneProfile>
{
    static Node encode (const vstdelayest::measure::Cc1ZoneProfile& rhs);
    static bool decode (const Node& node, vstdelayest::measure::Cc1ZoneProfile& rhs);
};

}  // namespace YAML
