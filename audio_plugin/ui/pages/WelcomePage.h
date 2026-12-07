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

/** Pre-project welcome screen.  Shows the app name + two big buttons
 *  (New Project… / Open Project…) and a recents list below.
 *
 *  All file-chooser interactions are async (macOS sandbox requirement).
 *  Callbacks fire on the message thread once the user picks a directory.
 *
 *  AppShell wires the callbacks: New Project → ProjectScaffold::create,
 *  Open Project → ProjectIO::load. */
class WelcomePage final : public juce::Component,
                           public juce::ListBoxModel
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

    void paint   (juce::Graphics& g) override;
    void resized() override;

    // ── ListBoxModel ─────────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintListBoxItem (int rowNumber, juce::Graphics& g,
                             int width, int height, bool rowIsSelected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;

private:
    void launchNewProjectChooser();
    void launchOpenProjectChooser();
    void launchDuplicateFlow();
    void launchBatchDialog();

    app::Recents&                       recents;
    hosting::HostedPluginManager*       manager { nullptr };
    std::vector<juce::File>             cachedRecents;

    juce::TextButton                    newButton       { app::utf8 (u8"New Project…")             };
    juce::TextButton                    openButton      { app::utf8 (u8"Open Project…")            };
    juce::TextButton                    duplicateButton { app::utf8 (u8"Duplicate Project…")       };
    juce::TextButton                    batchButton     { app::utf8 (u8"Batch Measure & Analyze…") };
    juce::ToggleButton                  includeRunsToggle { "Include runs and checks" };
    juce::Label                         titleLabel { "title", "VST Delay Estimator" };
    juce::Label                         subtitle   { "subtitle", "Measure, recommend, audition." };
    juce::Label                         recentsHeader { "recentsHeader", "Recent projects" };
    juce::ListBox                       recentsList  { "recentsList", this };

    std::unique_ptr<juce::FileChooser>  fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WelcomePage)
};

}  // namespace vstdelayest::ui::pages
