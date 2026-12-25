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
#include <string_view>
#include <vector>

#include <juce_core/juce_core.h>

#include "Aggregate.h"
#include "Thresholds.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::analysis
{

/** Headline output of analysis: the negative track delay (in milliseconds)
 *  the user should dial into their DAW for one articulation, plus an
 *  optional per-velocity table when the per-velocity spread is large
 *  enough to matter, and diagnostic quality flags / warnings.
 *  Always integer-millisecond — that's the resolution at which DAWs let
 *  users dial track delays. */
enum class HeadlineBasis { Pooled, PrimaryVelocityZone };

struct Recommendation
{
    int                recommendedTrackDelayMs { 0 };
    std::map<int, int> recommendedTrackDelayMsByVelocity;

    HeadlineBasis      headlineBasis { HeadlineBasis::Pooled };
    std::optional<int> headlineZoneMinVelocity;
    std::optional<int> headlineZoneMaxVelocity;
    int                pooledTrackDelayMs { 0 };
    std::vector<int>   excludedDistinctVelocities;

    /** Distribution-free 95% confidence interval for the headline median (ms). */
    double                   ci95LowMs              { 0.0 };
    double                   ci95HighMs             { 0.0 };
    int                      outlierCount           { 0 };
    bool                     lowSampleCount         { false };
    bool                     wideConfidenceInterval { false };
    std::optional<double>    medianPitchConfidence;
    bool                     lowPitchConfidence       { false };
    std::optional<double>    medianTimeToSilenceMs;
    bool                     velocityTiered           { false };
    double                   withinVelocityIqrMs      { 0.0 };
    bool                     octaveDivergenceDetected { false };
    std::optional<double>    nonOctaveMedianMs;

    /** Concise human-readable diagnostic warnings (low n, wide CI, outliers
     *  filtered, multi-axis spread > 10 ms).  Purely informational — not
     *  written to articulation YAML. */
    std::vector<std::string> warnings;

    [[nodiscard]] double ci95WidthMs() const noexcept { return ci95HighMs - ci95LowMs; }
};

/** Derive a Recommendation from an articulation's aggregate.
 *
 *  Policy: take the negative of the overall median (rounded to the nearest
 *  millisecond) as the headline number.  If `agg.velocitySpreadMs()` exceeds
 *  `t.velocitySpreadThresholdMs` (default 10 ms), also emit one entry per
 *  velocity bucket using the same negate-and-round transform.
 *
 *  An empty aggregate (zero cells) returns a Recommendation with zero
 *  delay and no per-velocity table — the caller is expected to skip
 *  write-back in that case. */
/** Returns true when @a detectorId uses YIN pitch tracking (`pitch_transition`,
 *  `pitch_lock`, or empty/unspecified for backwards compatibility).  Non-YIN
 *  detectors (`perceptual_attack_time`, `targeted_spectral_flux`,
 *  `rms_derivative`, etc.) return false so they don't emit spurious "Low YIN
 *  pitch confidence — try PerceptualAttackTime" warnings. */
[[nodiscard]] bool detectorUsesYin (std::string_view detectorId) noexcept;

[[nodiscard]] Recommendation computeRecommendation (
    const ArticulationAggregate&             agg,
    const Thresholds&                        t = {},
    std::optional<schemas::ArticulationType> articulationType = std::nullopt,
    std::string_view                         activeDetector   = {});

/** Write @a rec back into the articulation YAML at @a path.
 *
 *  Touches only `recommended_track_delay_ms` and (optionally)
 *  `recommended_track_delay_ms_by_velocity`.  All other keys — including
 *  `chosen_track_delay_ms`, `name`, `prefix`, etc. — are preserved as-is
 *  via `io::YamlIO::mutate`.  An empty per-velocity map removes any
 *  pre-existing one to avoid stale entries lingering after the spread
 *  drops below the threshold on a re-analysis run.
 *  @throws io::YamlIOError on I/O failure. */
void writeBackRecommendation (const juce::File&     articulationPath,
                                const Recommendation& rec);

/** Write @a rec back as the Legato Note-1 attack recommendation
 *  (`recommended_attack_delay_ms` and optional
 *  `recommended_attack_delay_ms_by_velocity`).  Leaves
 *  `recommended_track_delay_ms` and all other keys untouched. */
void writeBackAttackRecommendation (const juce::File&     articulationPath,
                                    const Recommendation& rec);

}  // namespace vstdelayest::analysis
