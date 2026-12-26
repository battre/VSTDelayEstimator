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
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

namespace vstdelayest::analysis
{

/** Configurable thresholds controlling "Needs Attention" exception triage. */
struct TriageThresholds
{
    double maxCiWidthMs      { 15.0 };
    double maxIqrMs          { 35.0 };
    double maxUpDownSpreadMs { 20.0 };
    double minYinConfidence  { 0.70 };
    bool   flagSingleRrShort { true };
};

/** Single exception, warning, or informational note raised during triage. */
struct TriageFlag
{
    std::string severity;  ///< "error" | "warning" | "info"
    std::string code;
    std::string message;
};

/** Per-velocity-layer stats for multi-velocity legato / velocity-tiered rows. */
struct MasterVelocityLayer
{
    int    velocity                { 0 };
    int    minVelocity             { 0 };
    int    maxVelocity             { 0 };
    int    recommendedTrackDelayMs { 0 };
    double medianMs                { 0.0 };
    double ciLowMs                 { 0.0 };
    double      ciHighMs                { 0.0 };
    double      iqrMs                   { 0.0 };
    int         nValid                  { 0 };
    std::string distinctness;           ///< "none" | "differs" | "distinct"
    bool        isPrimary               { false };
};

/** Per-CC1-layer stats for CC1-dependent / CC1-tiered rows. */
struct MasterCc1Layer
{
    int    cc1                     { 0 };
    int    minCc1                  { -1 };
    int    maxCc1                  { -1 };
    int    recommendedTrackDelayMs { 0 };
    double medianMs                { 0.0 };
    double ciLowMs                 { 0.0 };
    double ciHighMs                { 0.0 };
    double iqrMs                   { 0.0 };
    int    nValid                  { 0 };
};

/** Per-suggestion summary carried on a MasterArticulationRow. */
struct MasterSuggestion
{
    std::string id;
    std::string severity;    ///< "info" | "suggest" | "warn"
    std::string confidence;  ///< "low" | "medium" | "high"
    bool        autoApplicable { false };
    std::string title;
    std::string detail;
};

/** Per-articulation row in the Master Studio Dashboard. */
struct MasterArticulationRow
{
    std::string                      name;
    std::string                      type;  ///< "short" | "sustain" | "legato" | "Legato Attack" | "Legato Transition" | "trill" | "from_prefix"
    std::string                      detector;
    double                           medianMs                { 0.0 };
    int                              recommendedTrackDelayMs { 0 };
    double                           ciLowMs                 { 0.0 };
    double                           ciHighMs                { 0.0 };
    double                           iqrMs                   { 0.0 };
    bool                             velocityTiered          { false };
    double                           withinVelocityIqrMs     { 0.0 };
    std::map<int, int>               velocityTrackDelaysMs;
    std::vector<MasterVelocityLayer> velocityLayers;
    std::vector<MasterCc1Layer>      cc1Layers;
    int                              nValid                  { 0 };
    int                              nTotal                  { 0 };
    double                   upDownSpreadMs          { 0.0 };
    double                   meanYinConfidence       { 0.0 };
    int                           rrCount                 { 0 };
    std::vector<std::string>      warnings;
    std::vector<MasterSuggestion> suggestions;
    std::vector<TriageFlag>       flags;

    [[nodiscard]] bool hasFlags() const noexcept
    {
        for (const auto& f : flags)
            if (f.severity == "error" || f.severity == "warning")
                return true;
        return false;
    }
    [[nodiscard]] bool hasAnyFlags() const noexcept { return ! flags.empty(); }
    [[nodiscard]] bool hasErrors() const noexcept
    {
        for (const auto& f : flags)
            if (f.severity == "error")
                return true;
        return false;
    }
};

/** Per-instrument row in the Master Studio Dashboard. */
struct MasterInstrumentRow
{
    std::string                        id;
    std::string                        library;
    std::string                        instrument;
    std::string                        pluginName;
    std::string                        status;  ///< "pending" | "needs_prep" | "running" | "done" | "failed" | "skipped"
    std::string                        projectDir;
    std::string                        runDir;
    std::string                        reportHtmlPath;
    double                             durationSec { 0.0 };
    std::string                        error;
    std::string                        setupNotes;
    std::vector<TriageFlag>            instrumentFlags;
    std::vector<MasterArticulationRow> articulations;

    [[nodiscard]] bool hasFlags() const noexcept
    {
        for (const auto& f : instrumentFlags)
            if (f.severity == "error" || f.severity == "warning")
                return true;
        for (const auto& a : articulations)
            if (a.hasFlags())
                return true;
        return false;
    }

    [[nodiscard]] bool hasErrors() const noexcept
    {
        for (const auto& f : instrumentFlags)
            if (f.severity == "error")
                return true;
        for (const auto& a : articulations)
            if (a.hasErrors())
                return true;
        return false;
    }
};

/** Full evaluated dataset for the Master Studio Dashboard (`master_report.html`). */
struct MasterReportData
{
    std::string                      title;
    std::string                      generatedUtc;
    std::string                      planPath;
    std::vector<MasterInstrumentRow> instruments;

    int totalInstruments     { 0 };
    int doneCount            { 0 };
    int failedCount          { 0 };
    int needsPrepCount       { 0 };
    int skippedCount         { 0 };
    int flaggedInstruments   { 0 };
    int flaggedArticulations { 0 };
    int totalArticulations   { 0 };
};

/** Outcome of writing `master_report.html` to disk. */
struct MasterReportResult
{
    bool         ok { false };
    juce::File   outputFile;
    juce::String errorMessage;
};

/** Evaluate triage flags and recompute all aggregate counters on @a data in-place. */
void evaluateMasterReport (MasterReportData&       data,
                           const TriageThresholds& thresholds = {});

/** Load a `batch_plan.yaml` and its per-instrument summaries into an evaluated
 *  `MasterReportData`.
 *  @throws io::YamlIOError on missing/invalid `batch_plan.yaml`. */
[[nodiscard]] MasterReportData loadMasterReportFromBatchPlan (
    const juce::File&       planFile,
    const TriageThresholds& thresholds = {});

/** Load per-instrument summaries from a list of project directories (used by
 *  GUI `BatchQueueDialog`) into an evaluated `MasterReportData`. */
[[nodiscard]] MasterReportData loadMasterReportFromProjectDirs (
    const std::vector<juce::File>& projectDirs,
    const std::string&             title      = "Batch Measurement Report",
    const TriageThresholds&        thresholds = {});

/** Render a completely self-contained HTML dashboard (zero external assets,
 *  offline `file://` compatible) with Needs Attention triage and searchable
 *  All Measurements overview. */
[[nodiscard]] juce::String generateMasterReportHtml (
    const MasterReportData& data,
    const juce::File&       outputHtmlFile = {});

/** Generate and atomically write `master_report.html` to @a outputHtmlFile. */
[[nodiscard]] MasterReportResult writeMasterReport (
    const MasterReportData& data,
    const juce::File&       outputHtmlFile);

}  // namespace vstdelayest::analysis
