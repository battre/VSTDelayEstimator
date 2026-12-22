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
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/HostedPluginManager.h"
#include "../../measure/Pipeline.h"
#include "../../measure/PlanExpansion.h"
#include "../../measure/VelocityZoneProber.h"
#include "../../project/Project.h"
#include "../widgets/LogView.h"

namespace vstdelayest::ui::pages
{

/** Workflow step — runs the project's measurement against the loaded plugin.
 *
 *  The user picks which articulations to include (multi-select list,
 *  defaults to all) and clicks Start.  Cells are expanded from each
 *  articulation's range + per-articulation overrides + project-level
 *  measurement defaults.  Selection persists in @c project.yaml. */
class MeasurePage final : public juce::Component,
                            private juce::ListBoxModel
{
public:
    MeasurePage (hosting::HostedPluginManager& manager,
                  project::Project&             project);
    ~MeasurePage() override;

    /** Result of resolving the output folder when Start is clicked. */
    struct OutputDirResolution
    {
        juce::File dir;
        bool       rotatedFromNonEmpty { false };
        bool       mergingIntoExisting { false };
    };

    /** Resolve the output directory for a new run when Start is clicked.
     *  - Empty @a requestedDir → fresh unique `<projectRoot>/runs/<timestamp>`.
     *  - Nonexistent path or empty directory → preserved as-is.
     *  - Existing non-empty directory (e.g. a completed run) or regular file:
     *    - when @a allowMergeIntoExisting is true and @a requestedDir is a
     *      directory (e.g. explicitly picked via Browse), keep it and set
     *      `mergingIntoExisting = true` so Pipeline appends/merges new cells;
     *    - otherwise rotate to a fresh unique `<projectRoot>/runs/<timestamp>`
     *      with `rotatedFromNonEmpty = true`, so completed runs are never
     *      silently overwritten. */
    [[nodiscard]] static OutputDirResolution resolveOutputDirForStart (
        const juce::File& requestedDir,
        const juce::File& projectRoot,
        bool              allowMergeIntoExisting = false);

    /** Fired after a successful run so AppShell can refresh the sidebar's
     *  done-step icons (last_run_dir / recommendations are now populated). */
    std::function<void()> onProjectMutated;

    /** Fired when the user clicks "View Results →" so AppShell can navigate
     *  straight to Step::Analyze and load the latest run. */
    std::function<void()> onViewResults;

    [[nodiscard]] bool         isAutoAnalyzeEnabled() const noexcept { return autoAnalyzeToggle.getToggleState(); }
    void                       setAutoAnalyzeEnabled (bool on)       { autoAnalyzeToggle.setToggleState (on, juce::dontSendNotification); }
    [[nodiscard]] bool         isProbeVelocityZonesEnabled() const noexcept { return probeVelocityZonesToggle.getToggleState(); }
    void                       setProbeVelocityZonesEnabled (bool on)       { probeVelocityZonesToggle.setToggleState (on, juce::dontSendNotification); }
    [[nodiscard]] bool         isViewResultsVisibleAndEnabled() const noexcept
    {
        return viewResultsButton.isVisible() && viewResultsButton.isEnabled();
    }
    [[nodiscard]] juce::String getEstimateText() const { return estimateLabel.getText(); }
    [[nodiscard]] int          getEstimatedTotalCells() const;
    [[nodiscard]] juce::String getOutDirText() const   { return outDirEditor.getText(); }

    void paint            (juce::Graphics& g) override;
    void resized          () override;
    void visibilityChanged() override;

    // ── ListBoxModel ────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics& g,
                              int width, int height, bool isSelected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;

private:
    void refreshArticulations();
    void updateSelectionSummary();
    void refreshState (bool preserveStatus = false);
    void chooseOutDir();
    void start();
    void cancel();
    void scheduleNextVelocityZoneProbe();
    void scheduleNextStep();
    void onRunFinished();
    void persistSelection();
    void selectAll (bool on);

    [[nodiscard]] juce::File defaultOutDir() const;
    [[nodiscard]] std::uint32_t firstLoadedPluginId() const;

    /** Resolve the selected articulation rows to loaded Articulation
     *  structs ready for the pipeline.  Failures during load are logged
     *  (not fatal). */
    [[nodiscard]] std::vector<schemas::Articulation> resolveSelectedArticulations();

    hosting::HostedPluginManager& manager;
    project::Project&             project;

    juce::Label    articulationsLabel, outDirLabel;
    juce::ListBox  articulationsList { "measure-articulations", this };
    juce::TextButton selectAllButton  { "Select all"  };
    juce::TextButton selectNoneButton { "Select none" };
    juce::Label    countLabel;
    juce::TextEditor outDirEditor;
    juce::TextButton browseButton  { "Browse\xe2\x80\xa6" };  // utf8 ellipsis fixed at use site
    juce::TextButton newPathButton { "New" };
    juce::TextButton startButton   { "Start" };
    juce::TextButton cancelButton  { "Cancel" };
    juce::Label      estimateLabel;
    juce::TextButton viewResultsButton;
    juce::ToggleButton muteToggle               { "Mute output" };
    juce::ToggleButton autoAnalyzeToggle        { "Auto-analyze when finished" };
    juce::ToggleButton probeVelocityZonesToggle { "Probe velocity zones (Legato)" };
    juce::ToggleButton overwriteCellsToggle     { "Overwrite existing cells" };
    juce::Label      progressLabel;
    juce::ProgressBar progressBar { progressValue };
    double           progressValue { 0.0 };
    juce::Label      statusLabel;
    widgets::LogView log;

    /** One row of the articulation picker — pairs the on-disk YAML with
     *  the human-readable name parsed from inside it, its pre-run cell
     *  estimate, and the user's inclusion flag.  Rebuilt on every
     *  refreshArticulations(). */
    struct Row
    {
        juce::File           file;
        juce::String         displayName;
        std::string          articName;
        measure::RunEstimate estimate;
        bool                 selected { true };
    };
    std::vector<Row> rows;

    std::unique_ptr<measure::Pipeline>          pipeline;
    juce::File                                  activeOutDir;
    std::uint32_t                               activePluginId { 0 };
    std::atomic<bool>                           vzCancelFlag   { false };
    std::vector<schemas::Articulation>          pendingVzArticulations;
    std::size_t                                 pendingVzCursor { 0 };
    std::vector<measure::VelocityZoneProfile>   collectedVzProfiles;
    bool                               mergeIntoBrowsedDir { false };
    double                             runStartTimeMs    { 0.0 };
    std::vector<double>                cellWorkWeights;
    std::vector<double>                remainingWorkAfter;
    double                             ewmaSecPerWeight  { 0.0 };
    int                                etaMeasuredCells  { 0 };
    int                                lastActiveCount   { 0 };
    std::unique_ptr<juce::FileChooser> outDirChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MeasurePage)
};

}  // namespace vstdelayest::ui::pages
