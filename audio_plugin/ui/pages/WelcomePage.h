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

#include <functional>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../app/Recents.h"
#include "../../app/Utf8.h"
#include "../../hosting/HostedPluginManager.h"

namespace vstdelayest::ui::pages
{

struct DuplicateValidationResult
{
    bool         valid { false };
    juce::File   resolvedDestination;
    juce::String trimmedName;
    juce::String message;
};

/** Modal dialog for "Duplicate Project…": collects source project folder,
 *  destination parent folder, new project name, and whether to include runs
 *  & checks, with live inline validation and resolved destination preview. */
class DuplicateProjectDialog final : public juce::Component
{
public:
    using ConfirmCallback = std::function<void (juce::File source,
                                                juce::File destination,
                                                bool       includeRuns)>;

    explicit DuplicateProjectDialog (juce::File      initialSource = {},
                                     ConfirmCallback onConfirm     = {});
    ~DuplicateProjectDialog() override;

    /** Pure validation helper (also usable directly from unit tests). */
    [[nodiscard]] static DuplicateValidationResult validateRequest (
        const juce::File&   sourceDir,
        const juce::File&   parentDir,
        const juce::String& rawName);

    void setSourceDirectory      (const juce::File& dir);
    void setParentDirectory      (const juce::File& dir);
    void setProjectName          (const juce::String& name);
    void setIncludeRunsAndChecks (bool include);

    [[nodiscard]] DuplicateValidationResult currentValidation() const;
    [[nodiscard]] bool isDuplicateButtonEnabled() const noexcept { return duplicateButton.isEnabled(); }
    [[nodiscard]] juce::String statusMessage() const { return previewLabel.getText(); }
    [[nodiscard]] juce::File sourceDirectory() const { return sourceDir; }
    [[nodiscard]] juce::File parentDirectory() const { return parentDir; }
    [[nodiscard]] juce::String projectName() const { return nameEditor.getText(); }
    [[nodiscard]] bool includeRunsAndChecks() const noexcept { return includeRunsToggle.getToggleState(); }

    void paint   (juce::Graphics& g) override;
    void resized() override;

private:
    void browseSourceFolder();
    void browseParentFolder();
    void updateValidation();
    void tryConfirm();
    void closeModal (int result);

    juce::File      sourceDir;
    juce::File      parentDir;
    bool            parentManuallySet { false };
    bool            nameManuallySet   { false };
    ConfirmCallback onConfirm;

    juce::Label        introLabel;
    juce::Label        sourceHeaderLabel;
    juce::Label        sourcePathLabel;
    juce::TextButton   browseSourceButton;
    juce::Label        parentHeaderLabel;
    juce::Label        parentPathLabel;
    juce::TextButton   browseParentButton;
    juce::Label        nameHeaderLabel;
    juce::TextEditor   nameEditor;
    juce::ToggleButton includeRunsToggle { "Include runs & checks" };
    juce::Label        previewLabel;
    juce::TextButton   duplicateButton   { "Duplicate" };
    juce::TextButton   cancelButton      { "Cancel"    };
    std::unique_ptr<juce::FileChooser> folderChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DuplicateProjectDialog)
};

/** Pre-project welcome screen.  Shows the app name + action buttons
 *  (New / Open / Duplicate / Batch) and a recents list below with inline
 *  Duplicate and Remove actions.
 *
 *  All file-chooser interactions are async (macOS sandbox requirement).
 *  Callbacks fire on the message thread once the user picks a directory.
 *
 *  AppShell wires the callbacks: New Project → ProjectScaffold::create,
 *  Open Project → ProjectIO::load. */
class WelcomePage final : public juce::Component,
                           public juce::ListBoxModel,
                           private juce::AsyncUpdater
{
public:
    explicit WelcomePage (app::Recents&                  recents,
                          hosting::HostedPluginManager*  manager = nullptr);
    ~WelcomePage() override;

    /** Fired when the user picks a directory from "New Project…".  AppShell
     *  scaffolds the project and opens it. */
    std::function<void (juce::File)> onNewProjectChosen;

    /** Fired when the user picks a directory from "Open Project…" or clicks
     *  a recent. */
    std::function<void (juce::File)> onOpenProjectChosen;

    /** Fired when the user has completed the Duplicate dialog.
     *  AppShell wires this to `ProjectDuplicator::duplicate` and opens
     *  the new copy. */
    std::function<void (juce::File source, juce::File destination, bool includeRuns)>
        onDuplicateProjectChosen;

    /** Re-pull the recents list from `recents`.  Call after AppShell has
     *  added a project so the list updates. */
    void refreshRecents();

    /** Flush any queued asynchronous recent-item removals immediately.
     *  Primarily useful for headless tests without a running message loop. */
    void flushPendingRemovals() { handleUpdateNowIfNeeded(); }

    void paint   (juce::Graphics& g) override;
    void resized() override;

    // ── ListBoxModel ─────────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintListBoxItem (int rowNumber, juce::Graphics& g,
                             int width, int height, bool rowIsSelected) override;
    juce::Component* refreshComponentForRow (int rowNumber, bool isRowSelected,
                                             juce::Component* existingComponentToUpdate) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;

private:
    void launchNewProjectChooser();
    void launchOpenProjectChooser();
    [[nodiscard]] juce::File initialProjectBrowseDir() const;
    void launchDuplicateFlow (const juce::File& initialSource = {});
    void launchBatchDialog (const std::vector<juce::File>& initialQueue = {});
    void launchCaptureSprintDialog();
    void queueRemoveRecent (const juce::File& dir);
    void handleAsyncUpdate() override;

    app::Recents&                       recents;
    hosting::HostedPluginManager*       manager { nullptr };
    std::vector<juce::File>             cachedRecents;
    std::vector<juce::File>             pendingRemovals;

    juce::TextButton                    newButton       { app::utf8 (u8"New Project…")             };
    juce::TextButton                    openButton      { app::utf8 (u8"Open Project…")            };
    juce::TextButton                    duplicateButton     { app::utf8 (u8"Duplicate Project…")       };
    juce::TextButton                    batchButton         { app::utf8 (u8"Batch Measure & Analyze…") };
    juce::TextButton                    captureSprintButton { app::utf8 (u8"Capture Sprint…")          };
    juce::Label                         titleLabel { "title", "VST Delay Estimator" };
    juce::Label                         subtitle   { "subtitle", "Measure, recommend, audition." };
    juce::Label                         recentsHeader { "recentsHeader", "Recent projects" };
    juce::ListBox                       recentsList  { "recentsList", this };

    std::unique_ptr<juce::FileChooser>    fileChooser;
    juce::File                            lastBrowseDir;
    std::unique_ptr<juce::DocumentWindow> captureSprintWindow;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WelcomePage)
};

}  // namespace vstdelayest::ui::pages
