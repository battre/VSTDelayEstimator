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

#include <iosfwd>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "../audio_plugin/measure/Cell.h"
#include "../audio_plugin/project/Project.h"
#include "../audio_plugin/schemas/BatchPlan.h"
#include "../audio_plugin/schemas/InstrumentSummary.h"

namespace vstdelayest::cli
{

enum class CliCommand
{
    Help,
    Validate,
    RunOne,
    RunBatch,
    Report,
    Reanalyze,
    Sync,
    Suggest,
    ProbeVelocity,
    Error
};

struct CliArgs
{
    CliCommand               command      { CliCommand::Help };
    std::string              errorMessage;

    // validate / run-batch / optional run-one
    std::string              planPath;

    // run-one
    std::string              projectDir;
    std::string              instrumentId;
    bool                     dryRun       { false };
    bool                     noProbe      { false };
    bool                     sync         { false };
    bool                     reprobe      { false };

    // run-batch
    int                      maxPriority  { 4 };
    bool                     retryFailed  { false };
    bool                     force        { false };
    std::optional<int>       timeoutMin;
    std::optional<double>    timeoutSec;   ///< optional sub-minute timeout (useful for tests)
    std::vector<std::string> onlyIds;
    std::string              cliBin;

    // report
    std::string              outPath;

    // suggest
    bool                     applySafe    { false };
};

/** Parse argv-style tokens (excluding argv[0]). */
[[nodiscard]] CliArgs parseCliArgs (const std::vector<std::string>& args);

/** Print CLI usage help text. */
void printUsage (std::ostream& out);

/** Resolve a batch instrument's project directory relative to plan.outputRoot
 *  (if non-empty) or the plan file's parent directory. */
[[nodiscard]] juce::File resolveProjectDir (const schemas::BatchPlan&       plan,
                                            const schemas::BatchInstrument& inst,
                                            const juce::File&               planFile);

/** Analyze a completed run directory for @a project, write recommendations back
 *  to articulation YAMLs, and construct an `InstrumentSummary`. */
[[nodiscard]] schemas::InstrumentSummary analyzeAndSummarizeRun (
    project::Project&               project,
    const juce::File&               runDir,
    const schemas::BatchInstrument* batchInst,
    double                          durationSec,
    const juce::File&               reportHtml,
    const std::string&              pluginName);

/** `vstdelayest-cli validate <batch_plan.yaml>` */
[[nodiscard]] int runValidate (const juce::File& planFile,
                               std::ostream&     out,
                               std::ostream&     err);

/** `vstdelayest-cli run-one <project-dir> [--plan <plan> --id <id>] [--dry-run] [--no-probe]` */
[[nodiscard]] int runOne (const CliArgs& args,
                          std::ostream&  out,
                          std::ostream&  err);

/** `vstdelayest-cli run-batch <batch_plan.yaml> [options]` */
[[nodiscard]] int runBatch (const CliArgs& args,
                            std::ostream&  out,
                            std::ostream&  err);

/** `vstdelayest-cli report <batch_plan.yaml> [--out <path>]` */
[[nodiscard]] int runReport (const CliArgs& args,
                             std::ostream&  out,
                             std::ostream&  err);

/** `vstdelayest-cli reanalyze <batch_plan.yaml> [--only id1,id2] [--force] [--out <path>]`
 *  Recomputes drifted Legato cell features from existing WAV files without
 *  re-rendering, refreshes per-instrument HTML reports and summaries, and
 *  regenerates master_report.html. */
[[nodiscard]] int runReanalyze (const CliArgs& args,
                                std::ostream&  out,
                                std::ostream&  err);

/** `vstdelayest-cli suggest <batch_plan.yaml> [--only id1,id2] [--apply-safe]`
 *  Prints suggestions from each instrument's `latest_summary.yaml` and, when
 *  `--apply-safe` is passed, applies auto-applicable actions (e.g.
 *  `set.repetitions = 1`) to articulation YAMLs and prints a diff. */
[[nodiscard]] int runSuggest (const CliArgs& args,
                              std::ostream&  out,
                              std::ostream&  err);

/** Summary of diffing an existing run directory against a freshly expanded
 *  plan during `sync`. */
struct SyncPruneStats
{
    int                   keptCells            { 0 };
    int                   prunedManifestCells  { 0 };
    int                   prunedOrphanFiles    { 0 };
    int                   prunedManualAnchors  { 0 };
    int                   missingAudioDropped  { 0 };
    int                   missingCells         { 0 };
    int                   rearmedWarmups       { 0 };
    std::set<std::string> keptCellIds;
};

/** Diff @a plannedCells against an existing @a runDir (`manifest.yaml`,
 *  `audio/`, `features/`).  Removes obsolete cells and orphan files (unless
 *  @a dryRun is true), drops `Done` manifest entries whose WAV is missing,
 *  and re-arms warmup cells for any articulation that has missing cells. */
[[nodiscard]] SyncPruneStats pruneObsoleteCellsInRunDir (
    const juce::File&                 runDir,
    const std::vector<measure::Cell>& plannedCells,
    bool                              dryRun);

/** `vstdelayest-cli sync <batch_plan.yaml> [--only id1,id2] [--dry-run] [--reprobe] [--no-probe]`
 *  Brings each instrument's latest run up to the current measurement plan and
 *  detectors: updates missing/outdated probes, prunes obsolete cells, records
 *  only missing cells, recomputes features for kept cells, and refreshes
 *  reports and master_report.html. */
[[nodiscard]] int runSync (const CliArgs& args,
                           std::ostream&  out,
                           std::ostream&  err);

/** Top-level CLI dispatcher taking args excluding argv[0]. */
[[nodiscard]] int runCli (const std::vector<std::string>& args,
                          std::ostream&                   out,
                          std::ostream&                   err);

}  // namespace vstdelayest::cli
