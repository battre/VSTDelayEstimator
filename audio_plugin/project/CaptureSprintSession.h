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

#include <cstddef>
#include <string>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

#include "../schemas/BatchPlan.h"

namespace vstdelayest::project
{

/** Headless controller for the One-Window "Capture Sprint" workflow.
 *
 *  Owns the active `BatchPlan`, visible-item filtering (`NeedsPrep` vs all),
 *  active cursor, atomic disk persistence (`project.yaml`, `plugin.yaml`,
 *  `patches/<name>.yaml`, `patches/state/<name>.bin`, and `batch_plan.yaml`),
 *  and expression-map folder scanning to bootstrap a new sprint plan.
 *
 *  Completely decoupled from JUCE UI components and live VST3 plugin editors
 *  so every state transition and disk write is 100% unit-testable. */
class CaptureSprintSession
{
public:
    CaptureSprintSession() = default;

    // ── Plan lifecycle ───────────────────────────────────────────────────────

    /** Load an existing `batch_plan.yaml` from disk and initialize the sprint
     *  checklist.  Returns false and populates @a outError on failure. */
    bool loadPlan (const juce::File& batchPlanFile, std::string& outError);

    /** Scan @a exprMapFolder for `.expressionmap` and `.plist` files (sorted
     *  alphabetically), create a new `BatchPlan` with one `NeedsPrep` /
     *  `NeedsManualPrep` instrument per map, write it atomically to
     *  @a planOutputFile, and make it the active session plan.
     *  Returns false and populates @a outError if no maps are found or I/O fails. */
    bool createFromExpressionMapsFolder (const juce::File& exprMapFolder,
                                         const juce::File& outputRoot,
                                         const std::string& libraryName,
                                         const juce::File& planOutputFile,
                                         std::string&       outError);

    /** Scan @a exprMapFolder for `.expressionmap` and `.plist` files, sorted
     *  alphabetically (case-insensitive) by filename. */
    [[nodiscard]] static std::vector<juce::File> findExpressionMapFiles (const juce::File& exprMapFolder);

    // ── Filtering & navigation ───────────────────────────────────────────────

    /** Toggle whether all instruments (including Pending/Done/Skipped/Failed)
     *  are shown in the checklist, or only items needing manual prep. */
    void setShowAll (bool showAllInstruments);

    /** Jump directly to @a visibleIdx in `visibleIndices()`. */
    bool selectIndex (int visibleIdx);

    /** Step back one item in `visibleIndices()`. */
    bool previous();

    /** Advance to the next item in `visibleIndices()` without modifying the
     *  current instrument's status (keeps `NeedsPrep`). */
    bool skipCurrent();

    /** Mark the current instrument `Skipped`, atomically save `batch_plan.yaml`,
     *  and advance to the next uncaptured item. */
    bool markSkipped (std::string& outError);

    /** Update the current instrument's `setupNotes` in memory (persisted on
     *  the next capture or explicit plan save). */
    void setCurrentSetupNotes (const std::string& notes);

    // ── Capture ──────────────────────────────────────────────────────────────

    /** Capture @a state for the current instrument:
     *  - Scaffolds or loads `<project_dir>` (`project.yaml`),
     *  - Writes `<project_dir>/plugin.yaml`,
     *  - Writes `<project_dir>/patches/<sanitized_name>.yaml` and its binary
     *    sidecar `<project_dir>/patches/state/<sanitized_name>.bin`,
     *  - Updates the `BatchInstrument` (`loader = SavedPatch`,
     *    `patch_path = patches/<sanitized_name>.yaml`, `status = Pending`,
     *    `plugin_name`, `plugin_format`, `plugin_path`, `last_error = ""`),
     *  - Atomically saves `batch_plan.yaml`,
     *  - Advances cursor automatically to the next uncaptured item. */
    bool captureCurrent (const juce::PluginDescription& pluginDesc,
                         const juce::MemoryBlock&       state,
                         int                            sampleRate,
                         int                            blockSize,
                         std::string&                   outError);

    // ── Queries ──────────────────────────────────────────────────────────────

    [[nodiscard]] bool isLoaded() const noexcept { return loaded; }
    [[nodiscard]] const juce::File& getPlanFile() const noexcept { return planFile; }
    [[nodiscard]] const schemas::BatchPlan& getPlan() const noexcept { return plan; }
    [[nodiscard]] bool getShowAll() const noexcept { return showAll; }

    [[nodiscard]] const std::vector<std::size_t>& visibleIndices() const noexcept { return visible; }
    [[nodiscard]] int currentVisibleIndex() const noexcept { return currentVisibleIdx; }

    [[nodiscard]] const schemas::BatchInstrument* currentInstrument() const noexcept;
    [[nodiscard]] schemas::BatchInstrument*       currentInstrument() noexcept;

    /** True when @a inst still needs manual patch preparation. */
    [[nodiscard]] static bool needsPrep (const schemas::BatchInstrument& inst) noexcept;

    /** Number of instruments in the plan that have been captured / are ready
     *  (`Pending` or `Done` with `SavedPatch`). */
    [[nodiscard]] int capturedCount() const noexcept;

    /** Number of instruments in the plan still needing prep. */
    [[nodiscard]] int needsPrepCount() const noexcept;

    /** Total number of instruments in the plan. */
    [[nodiscard]] int totalCount() const noexcept
    {
        return static_cast<int> (plan.instruments.size());
    }

    /** Resolve @a inst.projectDir relative to `plan.outputRoot` / `planFile`. */
    [[nodiscard]] juce::File resolveInstrumentProjectDir (const schemas::BatchInstrument& inst) const;

    /** Collect resolved project directories for instruments that are ready to
     *  run (`Pending` or `Done` with `SavedPatch` and an existing `project.yaml`). */
    [[nodiscard]] std::vector<juce::File> readyProjectDirs() const;

    /** Ready-to-paste CLI command for running the active plan. */
    [[nodiscard]] std::string cliCommand() const;

    /** Sanitise an instrument/patch name into a safe lowercase filename stem. */
    [[nodiscard]] static std::string sanitiseStem (const std::string& raw,
                                                   const std::string& fallback = "patch");

private:
    void rebuildVisibleIndices (std::size_t preferredPlanIdx, bool preferNextAfterPlanIdx);

    schemas::BatchPlan       plan;
    juce::File               planFile;
    bool                     loaded            { false };
    bool                     showAll           { false };
    std::vector<std::size_t> visible;
    int                      currentVisibleIdx { -1 };
};

}  // namespace vstdelayest::project
