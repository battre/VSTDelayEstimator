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

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/HostedPluginManager.h"
#include "../../project/CaptureSprintSession.h"
#include "PluginEditorWindow.h"

namespace vstdelayest::ui::widgets
{

/** Modal content component for the One-Window "Capture Sprint" workflow.
 *
 *  Keeps a single live plugin editor window open (e.g., Albion Colossus,
 *  SINE Player, Opus, or Kontakt) while the user steps through a checklist of
 *  `batch_plan.yaml` instruments, tweaking presets and hitting Capture & Next
 *  (⌘S / Ctrl+S) to snapshot each instrument's project + patch state to disk. */
class CaptureSprintDialog final : public juce::Component,
                                  public juce::KeyListener,
                                  private juce::ListBoxModel
{
public:
    using RunBatchQueueCallback = std::function<void (const std::vector<juce::File>& readyProjectDirs)>;

    /** Optional state-capture override for unit tests without a live VST3 plugin. */
    using StateProvider = std::function<juce::MemoryBlock()>;

    explicit CaptureSprintDialog (hosting::HostedPluginManager& manager,
                                  RunBatchQueueCallback         onRunBatchQueue = {});
    ~CaptureSprintDialog() override;

    /** Optional callback invoked when the user closes a modeless Capture Sprint window. */
    std::function<void()> onRequestClose;

    /** Programmatically load a `batch_plan.yaml` (used by tests & file chooser). */
    bool loadPlanFile (const juce::File& planFile);

    /** Inject a synthetic state provider + plugin description for headless testing. */
    void setTestStateProvider (juce::PluginDescription desc, StateProvider provider);

    /** Read-only access to the underlying headless sprint session. */
    [[nodiscard]] const project::CaptureSprintSession& getSession() const noexcept { return session; }

    void paint   (juce::Graphics& g) override;
    void resized () override;
    bool keyPressed (const juce::KeyPress& key) override;
    bool keyPressed (const juce::KeyPress& key, juce::Component* originatingComponent) override;

private:
    // ── ListBoxModel ─────────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintListBoxItem (int rowNumber, juce::Graphics& g,
                           int width, int height, bool rowIsSelected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void selectedRowsChanged (int lastRowSelected) override;

    // ── Actions ──────────────────────────────────────────────────────────────
    void populatePluginList();
    void browseLoadPlan();
    void launchCreateFromMapsDialog();
    void loadSelectedPluginAndOpenWindow();
    void openOrFocusEditorWindow();
    void closeEditorWindow();
    void unloadHostedPlugin (bool updateUi = true);

    void handleShowAllToggled();
    void handlePriorityChanged();
    void handleSamplingProfileChanged();
    void launchManageProfilesDialog();
    void refreshProfileCombo();
    void handleCc1OffForShortsToggled();
    void handleArticulationRowsChanged (const std::vector<project::SprintArticulationRow>& rows);
    void refreshArticulationTable();
    void handlePreviousClicked();
    void handleSkipClicked();
    void handleMarkSkippedClicked();
    void handleResetPendingClicked();
    void handleCaptureAndNext();
    void handleCopyCliCommand();
    void handleRunReadyInBatchQueue();
    void closeModal();

    void syncUIFromSession();
    void setFeedback (const juce::String& message, bool isError = false);

    hosting::HostedPluginManager&           manager;
    RunBatchQueueCallback                   onRunBatchQueue;
    project::CaptureSprintSession           session;

    std::vector<juce::PluginDescription>    knownPlugins;
    std::uint32_t                           loadedPluginId { 0 };
    std::optional<juce::PluginDescription>  loadedDesc;
    std::unique_ptr<PluginEditorWindow>     editorWindow;
    StateProvider                           testStateProvider;

    bool                                    syncingListSelection      { false };
    bool                                    syncingNotesEditor        { false };
    bool                                    syncingInstrumentControls { false };

    // ── Top plan bar ─────────────────────────────────────────────────────────
    juce::TextButton                        loadPlanButton;
    juce::TextButton                        createFromMapsButton;
    juce::Label                             planPathLabel;
    juce::ToggleButton                      showAllToggle { "Show all instruments" };

    // ── Plugin hosting bar ───────────────────────────────────────────────────
    juce::Label                             pluginLabel;
    juce::ComboBox                          pluginCombo;
    juce::TextButton                        loadPluginButton   { "Load & Open Window" };
    juce::TextButton                        showWindowButton   { "Show Window" };
    juce::TextButton                        unloadPluginButton { "Unload" };

    // ── Progress row ─────────────────────────────────────────────────────────
    double                                  progressValue { 0.0 };
    juce::ProgressBar                       progressBar   { progressValue };
    juce::Label                             progressLabel;

    // ── Left checklist ───────────────────────────────────────────────────────
    juce::ListBox                           instrumentList { "sprint-checklist", this };

    // ── Right active-instrument detail panel ─────────────────────────────────
    juce::Label                             stepCounterLabel;
    juce::Label                             instrumentTitleLabel;
    juce::Label                             libraryDetailLabel;
    juce::Label                             projectDirLabel;

    juce::Label                             priorityLabel;
    juce::ComboBox                          priorityCombo;
    juce::Label                             profileLabel;
    juce::ComboBox                          profileCombo;
    juce::TextButton                        editProfilesButton;
    juce::ToggleButton                      cc1OffShortsToggle { "Disable CC1 on Shorts" };
    std::vector<std::string>                profileComboNames;

    juce::Label                             setupNotesHeaderLabel;
    juce::TextEditor                        setupNotesEditor;

    class ArticulationTableModel;
    std::unique_ptr<ArticulationTableModel> articulationTableModel;
    juce::Label                             articulationsHeaderLabel;
    juce::TableListBox                      articulationTable { "sprint-articulations", nullptr };

    juce::TextButton                        previousButton    { "Previous" };
    juce::TextButton                        skipButton        { "Skip" };
    juce::TextButton                        markSkippedButton  { "Mark Skipped" };
    juce::TextButton                        resetPendingButton { "Re-queue" };
    juce::TextButton                        captureNextButton;

    juce::Label                             feedbackLabel;

    // ── Footer actions ───────────────────────────────────────────────────────
    juce::TextButton                        copyCliButton { "Copy CLI Command" };
    juce::TextButton                        runBatchQueueButton;
    juce::TextButton                        closeButton   { "Close" };

    std::unique_ptr<juce::FileChooser>      fileChooser;
    juce::TooltipWindow                     tooltipWindow { this, 400 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CaptureSprintDialog)
};

}  // namespace vstdelayest::ui::widgets
