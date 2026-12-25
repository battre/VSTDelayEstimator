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
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "Pipeline.h"
#include "../hosting/HostedPluginManager.h"
#include "../project/Project.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::measure
{

enum class BatchProjectStatus
{
    Pending,
    Loading,
    Measuring,
    Analyzing,
    Done,
    Failed,
    Cancelled
};

[[nodiscard]] const char* toString (BatchProjectStatus status) noexcept;

struct BatchArticulationResult
{
    std::string               name;
    schemas::ArticulationType type { schemas::ArticulationType::Sustain };
    int                       recommendedDelayMs { 0 };
    std::map<int, int>        recommendedByVelocity;
    int                       nCells { 0 };
};

struct BatchProjectResult
{
    juce::File                           projectDir;
    std::string                          projectName;
    juce::File                           runDir;
    BatchProjectStatus                   status { BatchProjectStatus::Pending };
    int                                  doneCells    { 0 };
    int                                  totalCells   { 0 };
    int                                  failedCells  { 0 };
    int                                  skippedCells { 0 };
    int                                  prunedCells  { 0 };
    std::string                          errorMessage;
    std::vector<BatchArticulationResult> articulations;
};

struct BatchOptions
{
    std::vector<juce::File> projectDirs;
    juce::File              exportDir;
    bool                    writeCombinedCsv      { true };
    bool                    writeCombinedMarkdown { true };
    bool                    muteLiveOutput        { true };
};

struct BatchSummary
{
    std::vector<BatchProjectResult> projects;
    juce::File                      csvFile;
    juce::File                      markdownFile;
    bool                            cancelled { false };
    std::string                     exportError;
};

struct BatchExportResult
{
    juce::File  csvFile;
    juce::File  markdownFile;
    bool        ok { true };
    std::string errorMessage;
};

/** Build a section-wide CSV table from batch results.
 *  Columns: project,articulation,type,recommended_delay_ms,
 *           recommended_by_velocity,n_cells,status,error */
[[nodiscard]] std::string buildCombinedCsv (
    const std::vector<BatchProjectResult>& results);

/** Build a clean Markdown delay sheet grouped by project, ready to copy
 *  recommended negative track delays into a DAW. */
[[nodiscard]] std::string buildCombinedMarkdown (
    const std::vector<BatchProjectResult>& results);

/** Atomically write `batch_delay_sheet.csv` and/or `batch_delay_sheet.md`
 *  into @a outDir using `juce::TemporaryFile`. */
[[nodiscard]] BatchExportResult exportCombinedDelaySheet (
    const std::vector<BatchProjectResult>& results,
    const juce::File&                      outDir,
    bool                                   writeCsv      = true,
    bool                                   writeMarkdown = true);

/** Analyze a completed measurement run directory for @a project, compute
 *  recommendations per articulation using each articulation's configured
 *  detector, write recommendations back to each articulation YAML, and
 *  return the per-articulation summary. */
[[nodiscard]] std::vector<BatchArticulationResult> analyzeRunForProject (
    project::Project& project,
    const juce::File& runDir);

/** Sequential unattended batch runner for multiple projects.
 *
 *  For each queued project:
 *    1. Loads `project.yaml` and resolves selected articulations.
 *    2. Restores the project's plugin + patch via `PluginLoader`.
 *    3. Runs `measure::Pipeline` cell-by-cell on the message thread via
 *       `juce::MessageManager::callAsync` (same safe contract as MeasurePage).
 *    4. Unloads the plugin cleanly, analyzes the run, writes recommendations
 *       back to articulation YAMLs, and updates `project.yaml`'s `last_run_dir`.
 *    5. Records failures gracefully and continues to the next project.
 *    6. Exports one combined section-wide CSV + Markdown delay sheet on finish.
 *
 *  All methods are message-thread only. */
class BatchRunner final
{
public:
    explicit BatchRunner (hosting::HostedPluginManager& manager);
    ~BatchRunner();

    /** Start running the batch asynchronously via `MessageManager::callAsync`.
     *  Returns false if already running or `options.projectDirs` is empty. */
    bool start (BatchOptions options);

    /** Prepare the batch without scheduling async ticks — used by tests that
     *  drive execution deterministically via `stepOnce()`. */
    bool startManual (BatchOptions options);

    /** Advance the state machine by one step (load one project, step one cell,
     *  or analyze one project).  Returns true while more steps remain. */
    bool stepOnce();

    /** Request graceful cancellation.  Stops any in-flight Pipeline, unloads
     *  any plugin loaded by the runner, restores `liveOutputMuted`, and marks
     *  remaining projects Cancelled.  Idempotent. */
    void cancel();

    [[nodiscard]] bool isRunning() const noexcept { return running; }

    [[nodiscard]] const std::vector<BatchProjectResult>& results() const noexcept
    {
        return summary.projects;
    }

    [[nodiscard]] const BatchSummary& lastSummary() const noexcept { return summary; }

    /** Fired whenever a project's status or cell progress changes. */
    std::function<void (std::size_t projectIndex, const BatchProjectResult&)> onProjectUpdated;

    /** Fired once when the entire batch finishes (or is cancelled). */
    std::function<void (const BatchSummary&)> onFinished;

    /** Fired for human-readable progress log lines. */
    std::function<void (const juce::String&)> onLog;

private:
    enum class Phase
    {
        Idle,
        LoadingProject,
        MeasuringProject,
        AnalyzingProject
    };

    bool prepareStart (BatchOptions opts);
    void scheduleNextStep();
    void stepLoadProject();
    void stepMeasureProject();
    void stepAnalyzeProject();
    void advanceToNextProject();
    void finishBatch();
    void unloadActivePlugin();
    void restoreLiveOutputMute();
    void emitLog (const juce::String& line);
    void notifyProject (std::size_t idx);

    hosting::HostedPluginManager&       manager;
    BatchOptions                        options;
    BatchSummary                        summary;

    Phase                               phase              { Phase::Idle };
    std::size_t                         currentIndex       { 0 };
    bool                                running            { false };
    bool                                cancelRequested    { false };
    bool                                autoSchedule       { true };
    bool                                mutedByRunner      { false };
    bool                                prevLiveMuted      { false };

    std::optional<project::Project>     currentProject;
    std::uint32_t                       activePluginId     { 0 };
    std::unique_ptr<Pipeline>           pipeline;

    std::shared_ptr<std::atomic<bool>>  alive { std::make_shared<std::atomic<bool>> (true) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BatchRunner)
};

}  // namespace vstdelayest::measure
