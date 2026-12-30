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

#include <juce_core/juce_core.h>

#include "../io/YamlInclude.h"
#include "Articulation.h"
#include "BatchPlan.h"

namespace vstdelayest::schemas
{

/** Per-velocity-layer stats for velocity-tiered / multi-velocity legato rows. */
struct VelocityLayerSummary
{
    int    velocity                { 0 };
    int    minVelocity             { 0 };  ///< Optional detected zone lower bound (1..127); 0 if unknown.
    int    maxVelocity             { 0 };  ///< Optional detected zone upper bound (1..127); 0 if unknown.
    int    recommendedTrackDelayMs { 0 };
    double medianMs                { 0.0 };
    double ciLowMs                 { 0.0 };
    double ciHighMs                { 0.0 };
    double      iqrMs                   { 0.0 };
    int         nValid                  { 0 };
    std::string distinctness;           ///< "" | "none" | "differs" | "distinct"
    bool        isPrimary               { false };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const VelocityLayerSummary&, const VelocityLayerSummary&) = default;
#pragma clang diagnostic pop
};

/** Per-CC1-layer stats for CC1-dependent / CC1-tiered rows. */
struct Cc1LayerSummary
{
    int    cc1                     { 0 };
    int    minCc1                  { -1 }; ///< Optional detected zone lower bound (0..127); -1 if unknown.
    int    maxCc1                  { -1 }; ///< Optional detected zone upper bound (0..127); -1 if unknown.
    int    recommendedTrackDelayMs { 0 };
    double medianMs                { 0.0 };
    double ciLowMs                 { 0.0 };
    double ciHighMs                { 0.0 };
    double      iqrMs                   { 0.0 };
    int         nValid                  { 0 };

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const Cc1LayerSummary&, const Cc1LayerSummary&) = default;
#pragma clang diagnostic pop
};

/** Plain serialisable mirror of `analysis::Suggestion` for `summary.yaml`
 *  so the schemas layer does not depend on the analysis layer. */
struct SuggestionSummary
{
    std::string                        id;
    std::string                        severity;       ///< "info" | "suggest" | "warn"
    std::string                        confidence;     ///< "low" | "medium" | "high"
    bool                               autoApplicable { false };
    std::string                        title;
    std::string                        detail;
    std::map<std::string, std::string> evidence;
    std::map<std::string, std::string> action;
    std::vector<std::string>           cells;

    friend bool operator== (const SuggestionSummary&, const SuggestionSummary&) = default;
};

/** Summary of in-run adaptive repetition decisions (WP C), persisted in
 *  `summary.yaml` under `adaptive_repetitions:` (omitted when disabled). */
struct AdaptiveRepetitionsSummary
{
    std::string           decision;            ///< "reduced" | "kept" | "reverted" | "pilot" | "disabled"
    int                   pilotBursts        { 0 };
    int                   pilotIdentical     { 0 };
    int                   spotChecks         { 0 };
    int                   spotCheckFailures  { 0 };
    int                   prunedCells        { 0 };
    std::optional<double> attackSpreadMedianMs;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const AdaptiveRepetitionsSummary&, const AdaptiveRepetitionsSummary&) = default;
#pragma clang diagnostic pop
};

/** Per-articulation machine-readable summary emitted at the end of `run-one`
 *  inside `summary.yaml` for downstream consumption by MasterReport (Phase 5). */
struct ArticulationSummary
{
    std::string                       name;
    ArticulationType                  type { ArticulationType::Sustain };
    std::string                       typeLabel;  ///< Optional display override (e.g. "Legato Attack", "Legato Transition").
    std::string                       detector;
    double                            medianMs                { 0.0 };
    int                               recommendedTrackDelayMs { 0 };
    double                            ciLowMs                 { 0.0 };
    double                            ciHighMs                { 0.0 };
    double                            iqrMs                   { 0.0 };
    bool                              velocityTiered          { false };
    double                            withinVelocityIqrMs     { 0.0 };
    std::map<int, int>                velocityTrackDelaysMs;
    std::vector<VelocityLayerSummary> velocityLayers;
    std::vector<Cc1LayerSummary>      cc1Layers;
    int                               nValid                  { 0 };
    int                               nTotal                  { 0 };
    std::optional<double>             upDownSpreadMs;
    std::optional<double>             meanYinConfidence;
    int                               rrCount                 { 0 };
    std::vector<std::string>          warnings;

    // WP A: stratified statistics, dedup, and primary-zone headline metadata
    double                            pooledMedianMs                 { 0.0 };
    int                               pooledTrackDelayMs             { 0 };
    double                            pooledCiLowMs                  { 0.0 };
    double                            pooledCiHighMs                 { 0.0 };
    std::string                       headlineBasis;  ///< "" | "pooled" | "velocity_zone"
    int                               headlineZoneMin                { 0 };
    int                               headlineZoneMax                { 0 };
    int                               uniqueN                        { 0 };
    int                               repetitionGroups               { 0 };
    int                               identicalRepetitionGroups      { 0 };
    std::string                       stratification;
    int                               pooledOutlierCountForReference { 0 };

    // WP B: actionable per-articulation suggestions
    std::vector<SuggestionSummary>    suggestions;

    // WP C: in-run adaptive repetitions summary (omitted when disabled)
    std::optional<AdaptiveRepetitionsSummary> adaptiveRepetitions;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const ArticulationSummary&, const ArticulationSummary&) = default;
#pragma clang diagnostic pop
};

/** Machine-readable per-instrument summary (`summary.yaml` / `latest_summary.yaml`). */
struct InstrumentSummary
{
    int                              schemaVersion { 1 };
    std::string                      id;
    std::string                      library;
    std::string                      instrument;
    BatchItemStatus                  status      { BatchItemStatus::Done };
    std::string                      runDir;
    std::string                      reportHtml;
    double                           durationSec { 0.0 };
    std::string                      pluginName;
    std::string                      completedUtc;
    std::string                      error;
    std::vector<ArticulationSummary> articulations;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const InstrumentSummary&, const InstrumentSummary&) = default;
#pragma clang diagnostic pop
};

[[nodiscard]] std::string instrumentSummaryToYaml (const InstrumentSummary& summary);
[[nodiscard]] InstrumentSummary instrumentSummaryFromYaml (const std::string& yamlText);
[[nodiscard]] InstrumentSummary loadInstrumentSummary (const juce::File& file);
void saveInstrumentSummary (const juce::File& file, const InstrumentSummary& summary);

}  // namespace vstdelayest::schemas

namespace YAML
{
template<>
struct convert<vstdelayest::schemas::ArticulationSummary>
{
    static Node encode (const vstdelayest::schemas::ArticulationSummary& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::ArticulationSummary& rhs);
};

template<>
struct convert<vstdelayest::schemas::InstrumentSummary>
{
    static Node encode (const vstdelayest::schemas::InstrumentSummary& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::InstrumentSummary& rhs);
};
}  // namespace YAML
