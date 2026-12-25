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

namespace vstdelayest::measure
{

/** Single probed (velocity, onset delay) measurement point. */
struct VelocityZonePoint
{
    int                 velocity     { 0 };
    double              delayMs      { 0.0 };
    bool                valid        { false };
    std::vector<double> pairDelaysMs;  ///< Optional per-pair delays (WP E 3-pair legato probe)

    VelocityZonePoint() = default;
    VelocityZonePoint (int v, double d, bool ok, std::vector<double> pd = {})
        : velocity (v), delayMs (d), valid (ok), pairDelaysMs (std::move (pd))
    {}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const VelocityZonePoint&, const VelocityZonePoint&) = default;
#pragma clang diagnostic pop
};

/** A contiguous MIDI velocity zone with a consistent median onset delay. */
struct VelocityZoneBand
{
    int    minVelocity   { 1 };
    int    maxVelocity   { 127 };
    double medianDelayMs { 0.0 };
    int    sampleCount   { 0 };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const VelocityZoneBand&, const VelocityZoneBand&) = default;
#pragma clang diagnostic pop
};

/** Complete velocity-zone discovery profile for one articulation, persisted to
 *  `<run_dir>/velocity_zones.yaml` and rendered as a step-chart in `report.html`. */
struct VelocityZoneProfile
{
    std::string                    articulationKey;
    std::string                    articulationName;
    int                            probeNote { 60 };
    int                            startNote { 58 };
    std::vector<VelocityZonePoint> points;
    std::vector<VelocityZoneBand>  zones;
    std::vector<VelocityZonePoint> attackPoints;  ///< Optional Note-1 attack points (Legato only)
    std::vector<VelocityZoneBand>  attackZones;   ///< Optional Note-1 attack zones (Legato only)

    friend bool operator== (const VelocityZoneProfile&, const VelocityZoneProfile&) = default;
};

/** Detect discrete velocity-switched zones from probed `(velocity, delayMs)` points.
 *  Invalid or non-finite points are ignored.  Valid points are sorted by velocity
 *  and split whenever adjacent points or the running zone median shift by at least
 *  @a stepThresholdMs.  Boundaries between adjacent zones are placed at the
 *  integer midpoint between their neighbouring probed velocities, with outer
 *  bounds extended to `1` and `127`. */
[[nodiscard]] std::vector<VelocityZoneBand> detectVelocityZones (
    const std::vector<VelocityZonePoint>& points,
    double                                stepThresholdMs = 30.0);

/** Refine detected velocity-zone boundaries to exact integer MIDI velocities
 *  via binary search using @a probeFn (which measures a single MIDI velocity
 *  and returns a @c VelocityZonePoint).  When fewer than 2 zones are present,
 *  no extra probes are issued.  Newly probed points are appended to @a points
 *  (kept sorted by velocity) and the re-detected zones are returned. */
[[nodiscard]] std::vector<VelocityZoneBand> refineVelocityZoneBoundaries (
    std::vector<VelocityZonePoint>&                   points,
    const std::function<VelocityZonePoint (int vel)>& probeFn,
    double                                            stepThresholdMs = 30.0,
    std::atomic<bool>*                                cancelFlag      = nullptr);

/** Pick one representative midpoint MIDI velocity per detected zone (clamped
 *  to [1, 127], strictly ascending and deduplicated).  Returns an empty vector
 *  when @a zones is empty or exceeds @a maxZones (guard against noisy probes). */
[[nodiscard]] std::vector<int> representativeVelocitiesForZones (
    const std::vector<VelocityZoneBand>& zones,
    std::size_t                          maxZones = 5);

/** Atomically persist velocity-zone profiles to @a file via `io::YamlIO::saveAtomic`. */
void saveVelocityZonesFile (const juce::File&                       file,
                            const std::vector<VelocityZoneProfile>& profiles);

/** Load velocity-zone profiles from @a file.  Returns an empty vector if the file
 *  does not exist or cannot be parsed. */
[[nodiscard]] std::vector<VelocityZoneProfile> loadVelocityZonesFile (const juce::File& file);

namespace VelocityZoneProber
{

struct Options
{
    int              sampleRate { 48'000 };
    int              blockSize  { 512 };
    std::vector<int> velocities { 3, 10, 20, 30, 45, 60, 65, 75, 85, 95, 101, 115, 127 };
    int              fixedCc1   { 80 };
    int              fixedCc11  { 127 };
    double           stepThresholdMs       { 30.0 };
    double           attackStepThresholdMs { 15.0 };  ///< Step threshold for Legato Note-1 attack zones
    /** Number of hits rendered per velocity (median taken) to average out
     *  cyclic round-robin onset differences (e.g. 2 for RR=2, up to 3). */
    int              repetitionsPerVelocity { 1 };
    /** When true and >= 2 zones are detected in the coarse scan, binary-search
     *  each boundary to find the exact integer MIDI velocity threshold. */
    bool             refineBoundaries       { true };

    /** MIDI notes to avoid (e.g. expression-map keyswitches). */
    std::set<int> excludedNotes;

    /** Optional cancellation flag polled between renders. */
    std::atomic<bool>* cancelFlag { nullptr };
};

/** Probe one safe mid-range note across `opts.velocities` on @a pluginId using
 *  the articulation's strategy and primary onset detector to discover discrete
 *  velocity-switched delay zones (e.g. Portamento / Slow / Medium / Fast legato). */
[[nodiscard]] VelocityZoneProfile probe (hosting::HostedPluginManager& manager,
                                         std::uint32_t                 pluginId,
                                         const schemas::Articulation&  art,
                                         const Options&                opts = {});

enum class VelocityModelKind
{
    Flat,
    Zones,
    LinearRamp,
};

struct AdaptiveVelocityModelResult
{
    VelocityModelKind             kind                { VelocityModelKind::Flat };
    std::vector<VelocityZoneBand> zones;
    double                        linearSlopeMsPerVel { 0.0 };
    double                        linearInterceptMs   { 0.0 };
    double                        flatRmseMs          { 0.0 };
    double                        linearRmseMs        { 0.0 };
    double                        step2RmseMs         { 0.0 };
    double                        step3RmseMs         { 0.0 };
    double                        flatBic             { 0.0 };
    double                        linearBic           { 0.0 };
    double                        step2Bic            { 0.0 };
    double                        step3Bic            { 0.0 };
    double                        rSquared            { 0.0 };
};

/** Classify a coarse (velocity, delayMs) curve as Flat, LinearRamp, or discrete
 *  Zones (2 or 3 plateaus) via BIC model selection with a minimum step size. */
[[nodiscard]] AdaptiveVelocityModelResult classifyVelocityCurve (
    const std::vector<VelocityZonePoint>& points,
    double                                minStepMs = 15.0);

/** When @c classifyVelocityCurve initially picks @c LinearRamp on a coarse sweep,
 *  binary-search the steepest adjacent velocity interval (up to 4 extra probes)
 *  and re-classify.  A genuine step cliff produces adjacent points on opposite
 *  plateaus (so @c Zones wins BIC), while a genuine continuous ramp produces
 *  points along the diagonal (so @c LinearRamp stays the winner). */
[[nodiscard]] AdaptiveVelocityModelResult disambiguateRampVsZones (
    std::vector<VelocityZonePoint>&                   points,
    const std::function<VelocityZonePoint (int vel)>& probeFn,
    double                                            minStepMs  = 15.0,
    std::atomic<bool>*                                cancelFlag = nullptr);

struct AdaptiveVelocityProbeResult
{
    bool                           gatePassed          { false };
    std::string                    gateReason;
    int                            gatePitchesProbed   { 0 };
    int                            gateRepsPerVel      { 1 };
    double                         gateMedianDeltaMs   { 0.0 };
    double                         gateSignConsistency { 0.0 };
    double                         gateMinPeakDbfs     { -200.0 };
    std::vector<int>               sweepPitches;
    std::vector<VelocityZonePoint> sweepPoints;
    AdaptiveVelocityModelResult    model;
    double                         elapsedSec          { 0.0 };
};

struct AdaptiveOptions
{
    int                sampleRate       { 48'000 };
    int                blockSize        { 512 };
    int                fixedCc1         { 80 };
    int                fixedCc11        { 127 };
    int                roundRobinCount  { 0 };
    double             minStepMs        { 15.0 };
    double             minPeakDbfs      { -62.0 };
    bool               refineBoundaries { true };
    bool               forceFullSweep   { false };  ///< Run Stage 1–3 even if Stage 0 gate rejects (for evaluation).
    std::set<int>      excludedNotes;
    std::atomic<bool>* cancelFlag       { nullptr };
};

/** Run the 3-stage adaptive velocity probe (paired-pitch gate -> multi-pitch
 *  10-point sweep -> BIC model selection -> optional binary-search refinement). */
[[nodiscard]] AdaptiveVelocityProbeResult probeAdaptive (
    hosting::HostedPluginManager& manager,
    std::uint32_t                 pluginId,
    const schemas::Articulation&  art,
    const AdaptiveOptions&        opts = {});

}  // namespace VelocityZoneProber

}  // namespace vstdelayest::measure

namespace YAML
{

template<>
struct convert<vstdelayest::measure::VelocityZonePoint>
{
    static Node encode (const vstdelayest::measure::VelocityZonePoint& rhs);
    static bool decode (const Node& node, vstdelayest::measure::VelocityZonePoint& rhs);
};

template<>
struct convert<vstdelayest::measure::VelocityZoneBand>
{
    static Node encode (const vstdelayest::measure::VelocityZoneBand& rhs);
    static bool decode (const Node& node, vstdelayest::measure::VelocityZoneBand& rhs);
};

template<>
struct convert<vstdelayest::measure::VelocityZoneProfile>
{
    static Node encode (const vstdelayest::measure::VelocityZoneProfile& rhs);
    static bool decode (const Node& node, vstdelayest::measure::VelocityZoneProfile& rhs);
};

}  // namespace YAML
