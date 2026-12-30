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
#include <utility>
#include <vector>

namespace vstdelayest::analysis
{

/** One measured cell sample with optional axis metadata for multi-axis
 *  spread diagnostics (pitch register, legato interval/direction, CC1, CC11). */
struct ArticulationSample
{
    int                velocity { 0 };
    double             ms       { 0.0 };
    std::optional<int> midiNote;        ///< destination MIDI note (0..127)
    std::optional<int> startMidiNote;   ///< held (previous) note for legato transitions
    std::optional<int> legatoInterval;  ///< signed semitone delta (dest - start); inferred from midiNote - startMidiNote if unset
    std::optional<int> cc1;             ///< mod wheel (0..127)
    std::optional<int> cc11;            ///< expression (0..127)
    std::optional<double> postAttackPitchConfidence; ///< median post-attack YIN pitch confidence in [0, 1]
    std::optional<double> timeToSilenceMs;           ///< post-note-off release duration in ms
    std::optional<int>            repetition;        ///< __r index; nullopt if unknown
    std::string                   cellId;            ///< for diagnostics / report lists
    std::map<std::string, double> detectorMs;        ///< all detector values of this row's family
};

/** Diagnostic emitted when a non-velocity axis shows > threshold ms spread
 *  between group medians. */
struct AxisSpreadWarning
{
    std::string axis;              ///< "pitch_register", "legato_direction", "legato_interval", "cc1", or "cc11"
    double      spreadMs         { 0.0 };
    std::string minGroupLabel;
    double      minGroupMedianMs { 0.0 };
    std::string maxGroupLabel;
    double      maxGroupMedianMs { 0.0 };
    std::string description;       ///< e.g. "Pitch register spread: 18 ms (Low 92 ms vs High 74 ms)"
};

/** Aggregate statistics for one (articulation × velocity) bucket.
 *
 *  Summary statistics (`medianMs`, `q1Ms`, `q3Ms`, `ci95LowMs`, `ci95HighMs`)
 *  are computed from the inliers after MAD Modified Z-score / Tukey IQR
 *  outlier filtering (only applied when `n >= 4` and deviation exceeds 15 ms).
 *  `n` is the total valid sample count (`inlierCount + outlierCount`). */
struct VelocityBucket
{
    int                 velocity               { 0 };
    int                 n                      { 0 };
    int                 inlierCount            { 0 };
    int                 outlierCount           { 0 };
    std::vector<double> outlierValues;
    double              medianMs               { 0.0 };
    double              q1Ms                   { 0.0 };
    double              q3Ms                   { 0.0 };
    double              ci95LowMs              { 0.0 };
    double              ci95HighMs             { 0.0 };
    bool                lowSampleCount         { false };
    bool                wideConfidenceInterval { false };

    [[nodiscard]] double iqrMs()       const noexcept { return q3Ms - q1Ms; }
    [[nodiscard]] double ci95WidthMs() const noexcept { return ci95HighMs - ci95LowMs; }
};

/** Robust summary for one stratification cell (e.g. velocity × |interval|). */
struct StratumStats
{
    std::string        label;          ///< e.g. "v29 · 7 st" or "v83 · CC1=64" or "v40"
    int                velocity { 0 };
    std::optional<int> absInterval;    ///< legato only
    std::optional<int> cc1;            ///< non-legato only
    int                n            { 0 };
    int                inlierCount  { 0 };
    int                outlierCount { 0 };
    double             medianMs     { 0.0 };
    double             madnMs       { 0.0 };
    double             ci95LowMs    { 0.0 };
    double             ci95HighMs   { 0.0 };
};

enum class ZoneDistinctness { None, Differs, Distinct };

[[nodiscard]] const char* toString (ZoneDistinctness d) noexcept;

/** Comparison of one velocity bucket against the primary velocity zone. */
struct VelocityZoneComparison
{
    int              velocity       { 0 };
    std::vector<int> sampledVelocities;     ///< All sampled MIDI velocities merged into this zone (ascending)
    int              minVelocity    { 0 }; ///< zone bounds if known, else == velocity
    int              maxVelocity    { 0 };
    double           medianMs       { 0.0 };
    double           madnMs         { 0.0 };
    double           ci95LowMs      { 0.0 };
    double           ci95HighMs     { 0.0 };
    int              uniqueN        { 0 };
    int              distinctNotes  { 0 };
    double           gapToPrimaryMs { 0.0 };
    ZoneDistinctness distinctness   { ZoneDistinctness::None };
    bool             isPrimary      { false };
};

struct VelocityZoneBound
{
    int minVelocity { 1 };
    int maxVelocity { 127 };
};

/** Aggregate over all cells of one articulation.
 *
 *  Overall summary statistics are computed from the union of stratum inliers.
 *  `totalN` is the total valid sample count before repetition deduplication. */
struct ArticulationAggregate
{
    /** One entry per distinct velocity, sorted ascending. */
    std::vector<VelocityBucket> perVelocity;

    int                 totalN                 { 0 };
    int                 overallInlierCount     { 0 };
    int                 overallOutlierCount    { 0 };
    std::vector<double> overallOutlierValues;
    std::vector<std::string> outlierCellIds;
    double              overallMedianMs        { 0.0 };
    double              overallQ1Ms            { 0.0 };
    double              overallQ3Ms            { 0.0 };
    double              overallCi95LowMs       { 0.0 };
    double              overallCi95HighMs      { 0.0 };
    bool                lowSampleCount         { false };
    bool                wideConfidenceInterval { false };

    // Repetition structure
    int                 repetitionGroupCount      { 0 };     ///< groups with >= 2 valid reps
    int                 identicalRepetitionGroups { 0 };     ///< of those, all reps identical (< 0.5 ms)
    bool                repetitionsDeduplicated   { false }; ///< stats computed on 1 sample per group
    int                 uniqueN                   { 0 };     ///< samples after dedup (== totalN when not deduped)

    // Stratified outlier filtering
    std::vector<StratumStats> strata;
    std::string               stratificationLabel;           ///< "velocity × interval" | "velocity × CC1" | "velocity" | "pooled"
    int                       pooledOutlierCountForReference { 0 };

    // Velocity zones
    std::vector<VelocityZoneComparison> zoneComparisons;     ///< empty when < 2 eligible buckets
    std::optional<int>                  primaryVelocity;
    bool                                hasDistinctZone        { false };
    bool                                hasDifferingZone       { false };
    double                              primaryZoneMedianMs    { 0.0 };
    double                              primaryZoneCi95LowMs   { 0.0 };
    double                              primaryZoneCi95HighMs  { 0.0 };
    double                              pooledMedianMs         { 0.0 };

    /** Warnings for non-velocity axes whose group medians differ by more than
     *  the axis spread threshold (default 10 ms). */
    std::vector<AxisSpreadWarning> axisSpreadWarnings;

    /** Median post-attack YIN pitch confidence across cells that reported it. */
    std::optional<double> medianPitchConfidence;
    /** True when `medianPitchConfidence` is present and < 0.65 (e.g. detuned
     *  ensemble patches where YIN struggles). */
    bool                  lowPitchConfidence { false };

    /** Robust median post-note-off release duration (ms) across cells that
     *  reported `timeToSilenceMs`.  Informational only. */
    std::optional<double> medianTimeToSilenceMs;

    /** True when >= 2 velocity buckets (each with n >= 2) have medians
     *  spanning > 30 ms — indicates intentional velocity-tiered delay
     *  behavior (e.g. slow/med/fast legato tiers) rather than jitter. */
    bool                  velocityTiered           { false };
    /** Median of per-velocity IQRs across valid velocity buckets (n >= 2)
     *  when >= 2 such buckets exist; measures precision *within* each tier. */
    double                withinVelocityIqrMs      { 0.0 };

    /** True when >= 2 CC1 groups (evaluated within each velocity tier when
     *  multiple velocities are measured) have disjoint 95% CIs, a median gap
     *  >= 15 ms, and non-overlapping IQR half-ranges.  Gates CC1-dependent
     *  badges and per-CC1 summary rows symmetrically with velocity zones. */
    bool                  hasDistinctCc1           { false };

    /** True when 12-semitone (octave) legato transitions diverge sharply from
     *  non-octave intervals (|median(12) - nonOctaveMedian| > 25 ms, or
     *  iqr(12) > 2 * nonOctaveIqr with iqr(12) > 30 ms). */
    bool                  octaveDivergenceDetected { false };
    std::optional<double> nonOctaveMedianMs;

    [[nodiscard]] double overallIqrMs()       const noexcept { return overallQ3Ms - overallQ1Ms; }
    [[nodiscard]] double overallCi95WidthMs() const noexcept { return overallCi95HighMs - overallCi95LowMs; }

    /** max(per-velocity median) − min(per-velocity median), in ms.
     *  0 if there's only one (or zero) velocity bucket. */
    [[nodiscard]] double velocitySpreadMs() const noexcept;
};

/** Compute aggregates from a flat list of `(velocity, metric_ms)` samples.
 *  Buckets samples by velocity, filters extreme outliers (when `n >= 4`),
 *  and computes per-bucket and overall median, IQR, and distribution-free
 *  95% median confidence intervals. */
[[nodiscard]] ArticulationAggregate aggregateArticulation (
    const std::vector<std::pair<int, double>>& velocityMsSamples);

/** Compute aggregates with optional per-cell metadata (pitch, legato
 *  interval/direction, CC1, CC11) and emit `axisSpreadWarnings` whenever any
 *  axis's group medians differ by more than @a axisSpreadThresholdMs. */
[[nodiscard]] ArticulationAggregate aggregateArticulationSamples (
    const std::vector<ArticulationSample>& samples,
    double                                 axisSpreadThresholdMs = 10.0,
    const std::vector<VelocityZoneBound>&  zoneBounds = {});

}  // namespace vstdelayest::analysis
