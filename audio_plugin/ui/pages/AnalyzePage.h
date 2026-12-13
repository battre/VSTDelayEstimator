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
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../../analysis/PitchDetector.h"
#include "../../analysis/AnalyzeSession.h"
#include "../../analysis/Recommend.h"
#include "../../measure/LegatoOnsetDetector.h"
#include "../../measure/OnsetDetector.h"
#include "../../project/Project.h"
#include "../../schemas/Articulation.h"
#include "../widgets/CellInspectorWindow.h"
#include "../widgets/LegatoOnsetDetectorPicker.h"
#include "../widgets/LogView.h"
#include "../widgets/OnsetDetectorPicker.h"
#include "../widgets/SustainOnsetDetectorPicker.h"

namespace vstdelayest::ui::pages
{

/** Workflow step 6 — read a finished run, aggregate per articulation,
 *  and write recommended track-delay values back into the articulation
 *  YAMLs.
 *
 *  Results-first layout: run-dir picker, split toggles, primary action
 *  buttons, status/progress row, and the aggregate Summary Table live at
 *  the top.  Below the table sits a collapsible "Advanced: Onset Detector
 *  Tuning" panel (collapsed by default) for temporary in-memory preview
 *  overrides and explicit write-back to matching articulation YAMLs,
 *  followed by the log view at the bottom. */
class AnalyzePage final : public juce::Component,
                            private juce::TableListBoxModel,
                            private juce::Timer
{
public:
    explicit AnalyzePage (project::Project&            project,
                          hosting::PreviewAudioPlayer* previewPlayer = nullptr);
    ~AnalyzePage() override;

    /** Fired after writeBack so the sidebar can re-evaluate `hasReport()`. */
    std::function<void()> onProjectMutated;

    void paint            (juce::Graphics& g) override;
    void resized          () override;
    void visibilityChanged() override;

    /** Switch the run-dir editor to the project's latest `last_run_dir`
     *  (if valid) and trigger a fresh reload.  Used by both the "Use latest
     *  run" banner button and AppShell's "View Results →" navigation from
     *  MeasurePage. */
    void loadLatestRun();

    /** A row groups N samples into one (articulation × optional split keys)
     *  bucket.  The split-key optionals are populated only when their
     *  corresponding toggle is on, so the table can stay compact when the
     *  user asks for an articulation-only summary. */
    struct Row
    {
        juce::File              articulationFile;
        juce::String            displayName;
        schemas::ArticulationType type { schemas::ArticulationType::Sustain };
        /** Legato-only: true for the phrase-start Note-1 attack row, false for
         *  the Note-2 transition row (and for all non-legato articulations). */
        bool                    isLegatoAttack { false };
        std::optional<int>      velocity;     ///< present iff splitByVelocity
        std::optional<int>      cc1;          ///< present iff splitByCc1
        std::optional<int>      cc11;         ///< present iff splitByCc11
        std::optional<int>      note;         ///< destination MIDI note when splitByPitch
        std::optional<int>      noteStart;    ///< held (previous) note for legato pairs
        std::optional<std::string> direction; ///< present iff splitByDirection
        int                     totalN          { 0 };
        double                  medianMs        { 0.0 };
        double                  iqrMs           { 0.0 };
        double                  ci95LowMs       { 0.0 };
        double                  ci95HighMs      { 0.0 };
        int                     recommendedDelayMs { 0 };
        bool                    velocityTiered     { false };
        double                  withinVelocityIqrMs { 0.0 };
        std::map<int, int>      velocityTrackDelaysMs;
        /** Mean of the per-cell manual anchors in this group, in ms
         *  relative to the cell anchor (note 2 for legato, note 1
         *  otherwise).  Empty when no cell in the group has a manual
         *  anchor set. */
        std::optional<double>   manualAvgMs;
        int                     manualN          { 0 };
        /** Joined diagnostic warnings (low n, wide CI, filtered outliers,
         *  low YIN pitch confidence, multi-axis spread > 10 ms) and
         *  informational metrics (median release tail duration). */
        juce::String            notes;
        bool                    hasWarnings      { false };
    };

    [[nodiscard]] const std::vector<Row>& getRows() const noexcept { return rows; }
    void setRowsForTesting (std::vector<Row> testRows)
    {
        rows = std::move (testRows);
        sortRows();
        table.updateContent();
        refreshTuningVisibility();
        layoutContent();
    }
    void sortByColumn (int columnId, bool isForwards)
    {
        table.getHeader().setSortColumnId (columnId, isForwards);
        sortOrderChanged (columnId, isForwards);
    }

    [[nodiscard]] bool isTuningExpanded() const noexcept { return tuningExpanded; }
    void setTuningExpanded (bool expanded);

    /** Persist the active explicit detector overrides (kind + tuned slider
     *  parameters, preserving unexposed config fields) to all matching
     *  articulation YAMLs in the project via `ArticulationFormIo::save`.
     *  Returns the number of articulation files updated. */
    int applyDetectorSettingsToArticulations();

    /** Reset all three detector pickers back to Articulation default (Auto). */
    void resetOverridesToDefaults();

    [[nodiscard]] bool isShortPickerVisible()   const noexcept { return onsetPicker.isVisible(); }
    [[nodiscard]] bool isSustainPickerVisible() const noexcept { return sustainPicker.isVisible(); }
    [[nodiscard]] bool isLegatoPickerVisible()  const noexcept { return legatoPicker.isVisible(); }
    [[nodiscard]] widgets::OnsetDetectorPicker&        shortPickerForTesting()   noexcept { return onsetPicker; }
    [[nodiscard]] widgets::SustainOnsetDetectorPicker& sustainPickerForTesting() noexcept { return sustainPicker; }
    [[nodiscard]] widgets::LegatoOnsetDetectorPicker&  legatoPickerForTesting()  noexcept { return legatoPicker; }
    [[nodiscard]] juce::Rectangle<int> getTableBoundsForTesting()        const noexcept { return table.getBounds(); }
    [[nodiscard]] juce::Rectangle<int> getTuningHeaderBoundsForTesting() const noexcept { return tuningToggleButton.getBounds(); }
    [[nodiscard]] const juce::Component& getContentHolderForTesting()    const noexcept { return contentHolder; }

private:
    void timerCallback() override;  // polls reload progress + repaints the bar

    // ── TableListBoxModel ────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintRowBackground (juce::Graphics&, int row, int w, int h, bool selected) override;
    void paintCell (juce::Graphics&, int row, int columnId,
                    int width, int height, bool selected) override;
    juce::String getCellTooltip (int rowNumber, int columnId) override;
    void cellDoubleClicked (int rowNumber, int columnId,
                              const juce::MouseEvent& e) override;
    void sortOrderChanged (int newSortColumnId, bool isForwards) override;

    void sortRows();

    void browseRunDir();
    void reload();
    void runAnalysis();
    void exportHtmlReport();
    /** Persist per-articulation recommendations back to each articulation's
     *  YAML without mutating detector configs (detector persistence is owned
     *  explicitly by `applyDetectorSettingsToArticulations()`).  Called by
     *  `applyReloadOutput` once the staleness-aware reload triggered by
     *  `runAnalysis()` has populated `perArticulationArticle`. */
    void writeRecommendations();
    void openInspectorForSelectedRow();
    void refreshTuningVisibility();
    void schedulePreviewReload();
    [[nodiscard]] bool hasActiveOverrides() const noexcept;

    void refreshState();
    [[nodiscard]] juce::File currentRunDir() const;

    project::Project& project;

    // Everything on the Analyze tab lives inside `contentHolder` which
    // sits inside `scrollViewport`.  AnalyzePage::resized just gives
    // the viewport the page's bounds; the layout body (in
    // layoutContent()) sizes contentHolder to fit all its children
    // vertically so one large outer scrollbar handles the whole tab —
    // detectors at top + table at bottom — instead of leaving the
    // detector block to squeeze the table to nothing.
    /** Forwards vertical mouse-wheel gestures over the wide table to the outer
     *  `scrollViewport` instead of letting the table's internal viewport turn
     *  vertical wheel events into horizontal scrolling. */
    struct TableWheelForwarder final : public juce::MouseListener
    {
        juce::Viewport& target;
        explicit TableWheelForwarder (juce::Viewport& vp) : target (vp) {}
        void mouseWheelMove (const juce::MouseEvent& e,
                             const juce::MouseWheelDetails& wheel) override
        {
            if (std::abs (wheel.deltaY) > 0.0f && ! e.mods.isShiftDown())
            {
                auto vertOnly   = wheel;
                vertOnly.deltaX = 0.0f;
                target.mouseWheelMove (e.getEventRelativeTo (&target), vertOnly);
            }
        }
    };

    juce::Viewport        scrollViewport;
    juce::Component       contentHolder;
    TableWheelForwarder   tableWheelForwarder { scrollViewport };
    void layoutContent();

    juce::Label      runDirLabel;
    juce::TextEditor runDirEditor;
    juce::TextButton browseButton;
    juce::TextButton latestButton  { "Latest" };
    juce::TextButton reloadButton  { "Reload" };
    juce::TextButton runAnalysisButton { "Run analysis" };
    juce::TextButton exportReportButton;
    juce::TextButton inspectButton { "View cells" };
    juce::Label      statusLabel;

    juce::TextButton tuningToggleButton;
    juce::TextButton applyDetectorSettingsButton { "Apply Detector Settings to Articulations" };
    juce::TextButton resetOverridesButton        { "Reset Overrides to Articulation Defaults" };
    bool             tuningExpanded { false };
    bool             previewDebouncePending { false };
    juce::uint32     previewDebounceDeadlineMs { 0 };

    /** "A newer measurement exists" banner — visible only when the
     *  project's recorded last_run_dir differs from the current editor
     *  text and that path looks like a real run.  Click the button to
     *  swap the editor over and reload. */
    juce::Label      newerRunLabel;
    juce::TextButton useLatestRunButton { "Use latest run" };

    /** Status hint that tracks whether the Analyze tab's detector
     *  pickers are currently overriding the article defaults.  When
     *  they are, the hint reminds the user that page overrides are
     *  not written back — only the Articulations tab's settings flow
     *  into per-cell YAML on Run analysis. */
    juce::Label      overrideStatusLabel;
    void refreshOverrideStatus();

    juce::Label      splitLabel;
    juce::ToggleButton splitByVelocityToggle  { "Velocity" };
    juce::ToggleButton splitByPitchToggle     { "Note" };
    juce::ToggleButton splitByDirectionToggle { "Direction" };
    juce::ToggleButton splitByCc1Toggle       { "CC1" };
    juce::ToggleButton splitByCc11Toggle      { "CC11" };

    juce::Label                        onsetDetectorLabel;
    widgets::OnsetDetectorPicker       onsetPicker { /*includeAuto*/ true };
    juce::Label                        legatoDetectorLabel;
    widgets::LegatoOnsetDetectorPicker legatoPicker { /*includeAuto*/ true };
    juce::Label                         sustainDetectorLabel;
    widgets::SustainOnsetDetectorPicker sustainPicker { /*includeAuto*/ true };

    using CachedCell = analysis::CachedCellAudio;
    struct AudioCacheState
    {
        /** Guards inserts / lookups / clears on @ref entries when the
         *  parallel per-cell pool is running.  Values are shared_ptr so
         *  in-flight workers keep any fetched CachedCell alive even if
         *  the map rehashes. */
        std::mutex mutex;
        std::unordered_map<std::string, std::shared_ptr<CachedCell>> entries;  ///< keyed by absolute WAV path
    };
    std::shared_ptr<AudioCacheState> audioCacheState { std::make_shared<AudioCacheState>() };

    void refreshOnsetGuideLabel();
    void refreshParamVisibility();
    measure::OnsetDetectorConfig currentDetectorConfig() const;
    measure::LegatoOnsetDetectorConfig currentLegatoDetectorConfig() const;
    measure::SustainOnsetDetectorConfig currentSustainDetectorConfig() const;
    std::optional<measure::OnsetDetectorKind> currentDetectorKind() const;
    std::optional<measure::LegatoOnsetDetectorKind> currentLegatoDetectorKind() const;
    std::optional<measure::SustainOnsetDetectorKind> currentSustainDetectorKind() const;
    static std::optional<double> recomputeOnsetMs (const CachedCell& cell,
                                                   measure::OnsetDetectorKind kind,
                                                   const measure::OnsetDetectorConfig& cfg);
    static std::optional<double> recomputeLegatoOnsetMs (
        const CachedCell& cell,
        measure::LegatoOnsetDetectorKind kind,
        const measure::LegatoOnsetDetectorConfig& cfg,
        int note1MidiNote, int note2MidiNote);
    static std::optional<double> recomputeSustainOnsetMs (
        const CachedCell& cell,
        measure::SustainOnsetDetectorKind kind,
        const measure::SustainOnsetDetectorConfig& cfg,
        int midiNote, float sustainLevelDbfs);
    static std::optional<double> recomputeLegatoAttackOnsetMs (
        const CachedCell& cell,
        measure::SustainOnsetDetectorKind kind,
        const measure::SustainOnsetDetectorConfig& cfg,
        int note1MidiNote, int holdFirstMs);

    juce::TableListBox table { "analyze", this };
    widgets::LogView   log;

    /** Surfaces `setTooltip()` strings on the picker sliders / labels.
     *  Owned by the page so its lifetime matches the page's components. */
    juce::TooltipWindow tooltipWindow { this, /*delayMs*/ 400 };

    std::vector<Row> rows;
    int              sortColumnId { 1 };
    bool             sortForwards { true };

    /** Per-articulation aggregation that ignores the UI split toggles —
     *  used for write-back so the persisted recommendation is always the
     *  full-population overall median + per-velocity table. */
    struct ArticulationResult
    {
        juce::File              file;
        juce::String            displayName;
        analysis::Recommendation rec;
        int                     totalN { 0 };
        /** Legato-only: Note-1 attack recommendation, written to
         *  `recommended_attack_delay_ms` alongside the transition delay. */
        std::optional<analysis::Recommendation> attackRec;
        int                     attackTotalN { 0 };
    };
    std::vector<ArticulationResult> perArticulation;
    /** Recommendation computed strictly from each cell's stored
     *  article-config detector results.  This is what gets written
     *  back to the article YAML (matches `metrics.*_onset_ms` on
     *  disk); `perArticulation` reflects whatever the page-level
     *  picker overrides produced and may differ. */
    std::vector<ArticulationResult> perArticulationArticle;

    // ── Async reload ─────────────────────────────────────────────────────
    // The reload sweep runs YIN + every selected detector on every cell.
    // That can be several seconds with an explicit legato detector picked,
    // which would freeze the UI if done on the message thread.  Run it on
    // a worker instead and post results back; a progress bar in the status
    // row shows progress and a generation counter discards stale results
    // from cancelled workers.
    struct ReloadSnapshot
    {
        juce::File runDir;
        std::vector<juce::File> articulationFiles;
        std::string shortDetectorName;
        std::string legatoDetectorName;
        std::string sustainDetectorName;
        std::optional<measure::OnsetDetectorKind>        shortKind;
        std::optional<measure::LegatoOnsetDetectorKind>  legatoKind;
        std::optional<measure::SustainOnsetDetectorKind> sustainKind;
        measure::OnsetDetectorConfig                     shortCfg;
        measure::LegatoOnsetDetectorConfig               legatoCfg;
        measure::SustainOnsetDetectorConfig              sustainCfg;
        bool byVel { false };
        bool byPit { false };
        bool byDir { false };
        bool byCc1  { false };
        bool byCc11 { false };
        /** When true, the per-cell worker compares each cell's stored
         *  detector-config snapshot against its articulation's current
         *  YAML config; if they differ, re-runs the matching detector
         *  set with the article's config and writes the fresh
         *  `*_onset_ms` map + snapshot back to the per-cell features
         *  YAML.  Set by `runAnalysis()` only — plain `reload()` leaves
         *  the disk YAML alone. */
        bool persistStaleConfigs { false };
    };
    struct ReloadOutput
    {
        std::vector<Row> rows;
    int              sortColumnId { 1 };
    bool             sortForwards { true };
        /** Per-article recommendation computed from the page-override
         *  values (or = perArticulationArticle when no overrides are
         *  active).  These are what the table on screen reflects, and
         *  what gets logged as "page-override". */
        std::vector<ArticulationResult> perArticulation;
        /** Per-article recommendation computed strictly from the
         *  article-config detector results stored in each cell's
         *  `metrics.*_onset_ms` map after the staleness re-run.  This
         *  is what gets written back to each article's YAML and what's
         *  logged as "articulation config". */
        std::vector<ArticulationResult> perArticulationArticle;
        int considered { 0 };
        int missing { 0 };
        int droppedWarmup { 0 };
        bool ok { true };
        juce::String errorMessage;
    };
    class ReloadJob;
    /** Stored via the juce::Thread base so the unique_ptr's deleter only
     *  needs the complete base class — the AnalyzePage constructor /
     *  destructor would otherwise force ReloadJob to be complete here,
     *  which would defeat the whole point of hiding it in the .cpp. */
    std::unique_ptr<juce::Thread>     reloadJob;
    int                                reloadGeneration { 0 };
    /** Set by `runAnalysis()` so `applyReloadOutput` knows to chain the
     *  recommendation write-back after the staleness-aware reload
     *  finishes.  Cleared as soon as the chained step runs. */
    bool                              runAnalysisPending { false };
    struct ReloadProgress
    {
        std::atomic<int> done  { 0 };
        std::atomic<int> total { 0 };
    };
    std::shared_ptr<ReloadProgress>   reloadProgress { std::make_shared<ReloadProgress>() };
    double                             progressFraction { 0.0 };
    std::unique_ptr<juce::ProgressBar> progressBar;
    juce::Label                       progressLabel;
    /** Drives the progress bar's caption (cell counter).  Polled by a
     *  Timer on the message thread; reset to 0/0 when no worker is alive. */
    void                              pollReloadProgress();
    /** Cancel and join any in-flight ReloadJob. */
    void                              stopReloadJob();
    /** Stop any in-flight ReloadJob and clear the audio cache under lock. */
    void                              clearAudioCache();
    /** Cancel any in-flight worker and start a new one.  Called by reload(). */
    void                              spawnReloadJob (ReloadSnapshot snap, int generation);
    void                              applyReloadOutput (ReloadOutput out, int generation);

    std::unique_ptr<juce::FileChooser>             runDirChooser;
    std::unique_ptr<juce::FileChooser>             reportChooser;
    std::unique_ptr<widgets::CellInspectorWindow>  inspectorWindow;
    hosting::PreviewAudioPlayer*                   previewPlayer { nullptr };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AnalyzePage)
};

}  // namespace vstdelayest::ui::pages
