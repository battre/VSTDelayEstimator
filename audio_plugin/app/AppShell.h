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

#include <array>
#include <functional>
#include <memory>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Recents.h"
#include "Workflow.h"
#include "../audition/AuditionEngine.h"
#include "../hosting/HostedPluginManager.h"
#include "../project/Project.h"
#include "../ui/shell/SidebarComponent.h"
#include "../ui/widgets/PluginEditorWindow.h"

namespace vstdelayest::app
{

/** Top-level UI shell.  Owns the open project + the sidebar; switches
 *  between the welcome screen (no project) and the seven-step workflow
 *  view (project open).
 *
 *  AppShell is the integration point between the engine layer
 *  (HostedPluginManager, Project, Recents) and the UI components (pages,
 *  sidebar).  The host PluginEditor — and tests — construct AppShell with
 *  a HostedPluginManager reference; the manager is the only piece AppShell
 *  cannot construct itself, since its lifetime is tied to the audio plugin
 *  instance, not the UI.
 *
 *  Threading: message thread only. */
class AppShell final : public juce::Component,
                       private juce::ChangeListener
{
public:
    AppShell (hosting::HostedPluginManager& manager,
                audition::AuditionEngine*    auditionEngine = nullptr);
    ~AppShell() override;

    // ── Project lifecycle ────────────────────────────────────────────────────

    /** Try to open the project at @a dir.  On success: pulls it through
     *  ProjectIO, refreshes (re-scans articulations / plans on disk), adds
     *  it to recents, and swaps the UI to the workflow view at the first
     *  incomplete required step (`initialStepForProject`).  Returns true on
     *  success.  On failure: shows an alert and returns false. */
    bool openProject (const juce::File& dir);

    /** First incomplete required step for @a proj:
     *  - Configure if plugin or patch is missing,
     *  - Articulations if no articulations are defined yet,
     *  - Measure if no measurement run exists yet,
     *  - Analyze otherwise. */
    [[nodiscard]] static Step initialStepForProject (const project::Project& proj);

    /** Scaffold + open in one step.  Wraps ProjectScaffold::create + openProject.
     *  Returns true on success. */
    bool createProject (const juce::File& dir, const juce::String& name = {});

    /** Clone the currently open project into @a destination for measuring a
     *  new patch (copies `project.yaml`, `plugin.yaml`, and `articulations/`
     *  while excluding `runs/`, `checks/`, and `patches/` and clearing patch-
     *  specific state), then switch to the cloned project on the Configure
     *  step.
     *
     *  When a plugin is already loaded in `manager` and matches the cloned
     *  project's plugin (or the cloned project has no `plugin.yaml` yet), the
     *  live plugin instance is kept loaded across the switch instead of being
     *  unloaded and re-instantiated.  Otherwise falls back to `openProject`.
     *
     *  Returns true on success; on failure shows a warning alert and preserves
     *  the current project. */
    bool cloneProjectForNextPatch (const juce::File&   destination,
                                   const juce::String& newName = {});

    /** Close the current project (if any) and return to the welcome view. */
    void closeProject();

    [[nodiscard]] const project::Project*       getProject()    const noexcept { return project.has_value() ? &*project : nullptr; }
    [[nodiscard]] project::Project*             getProject()    noexcept       { return project.has_value() ? &*project : nullptr; }
    [[nodiscard]] hosting::HostedPluginManager& getManager()    noexcept       { return manager; }
    [[nodiscard]] Recents&                       getRecents()    noexcept       { return recents; }
    [[nodiscard]] Step                           getCurrentStep() const noexcept { return currentStep; }
    [[nodiscard]] bool                           hasProject()    const noexcept { return project.has_value(); }

    // ── Plugin editor window ─────────────────────────────────────────────────

    /** Ensure the project's configured plugin & patch are loaded in `manager`
     *  (showing the loading overlay while restoring).  Returns true when a
     *  plugin instance is loaded and ready to play; false if no plugin is
     *  configured, a restore is already in flight, or restoration failed. */
    bool ensurePluginLoaded();

    /** Open the floating editor window for the currently loaded plugin, or
     *  raise and focus the existing window if it is already open.  Lazy-loads
     *  the configured plugin & patch first if not yet loaded. */
    void openPluginEditor();

    /** Close and destroy the floating plugin editor window (if open).  Must
     *  be called before unloading the hosted AudioPluginInstance. */
    void closePluginEditor();

    /** Toggle the floating plugin editor window open/closed. */
    void togglePluginEditor();

    /** True when the floating plugin editor window is currently open. */
    [[nodiscard]] bool isPluginEditorOpen() const noexcept;

    // ── Navigation ───────────────────────────────────────────────────────────

    /** Switch to @a step.  No-op if no project is open. */
    void navigateTo (Step step);

    /** Replace the cached page for @a step. */
    void setStepPage (Step step, std::unique_ptr<juce::Component> page);

    /** True when the crash-isolation warning banner is currently shown. */
    [[nodiscard]] bool         isCrashBannerVisible()  const noexcept;
    [[nodiscard]] juce::String getCrashBannerMessage() const;

    /** Re-sync the crash banner from `manager` (called automatically on
     *  `HostedPluginManager` change notifications). */
    void refreshCrashBanner();

    void resized() override;
    void paint   (juce::Graphics& g) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster* source) override;
    void reloadCrashedPlugins();
    void confirmLeaveCurrentPage (std::function<void()> onProceed);
    void handleCloneForNextPatchClicked();
    void handleSwitchProjectClicked (const juce::File& dir);
    void handleCloseProjectClicked();
    void showCloneForNextPatchDialog();
    void refreshSidebar();
    void rebuildPagesForOpenProject();
    void clearPages();
    void showPage (juce::Component* page);

    hosting::HostedPluginManager& manager;
    audition::AuditionEngine*     auditionEngine { nullptr };
    Recents                       recents;

    std::optional<project::Project> project;
    Step                            currentStep { Step::Configure };

    std::unique_ptr<ui::widgets::PluginEditorWindow> pluginEditorWindow;
    std::unique_ptr<juce::Component>                 welcomePage;
    std::array<std::unique_ptr<juce::Component>, 7>  stepPages;

    class LoadingOverlay;
    class CrashBanner;

    ui::shell::SidebarComponent     sidebar;
    juce::Component*                visiblePage     { nullptr };
    std::unique_ptr<LoadingOverlay> loadingOverlay;
    std::unique_ptr<CrashBanner>    crashBanner;
    bool                            restoringPlugin { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AppShell)
};

}  // namespace vstdelayest::app
