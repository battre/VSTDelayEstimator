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

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/HostedPluginManager.h"
#include "../../project/Project.h"
#include "../widgets/PluginBrowser.h"

namespace vstdelayest::ui::pages
{

/** First step of the workflow.  The user picks a plugin from the browser,
 *  loads it, opens its editor (in a separate floating window so the
 *  workflow page stays usable), tweaks the patch, and saves the result.
 *
 *  On *Save Patch*, the page captures the live plugin's state, writes it
 *  to `<project>/patches/state/<name>.bin`, and writes
 *  `<project>/patches/<name>.yaml` referencing the sidecar.  The project
 *  schema's `patch_yaml` and `plugin_yaml` get updated so the workflow's
 *  "Configure" step ticks over to done.
 *
 *  Threading: message thread only.  The page never blocks on plugin
 *  operations; failures pop an alert and return. */
class ConfigurePage final : public juce::Component
{
public:
    ConfigurePage (hosting::HostedPluginManager& manager,
                    project::Project&             project);
    ~ConfigurePage() override;

    /** Fired after a successful *Save Patch* so AppShell can refresh the
     *  sidebar's status icons and persist the project. */
    std::function<void()> onProjectMutated;

    /** Fired when the user clicks *Open Plugin Editor*.  AppShell owns the
     *  single PluginEditorWindow so it stays accessible across all tabs. */
    std::function<void()> onOpenEditorRequested;

    /** Fired immediately BEFORE unloading the currently loaded plugin from
     *  HostedPluginManager so AppShell can close any open PluginEditorWindow
     *  before the AudioPluginInstance is destroyed. */
    std::function<void()> onBeforePluginUnload;

    /** Fired after a plugin is loaded or unloaded so AppShell can refresh
     *  the sidebar's plugin badge and Plugin Editor button enabled state. */
    std::function<void()> onPluginChanged;

    /** Release ownership of the currently loaded plugin without unloading it
     *  from `HostedPluginManager`.  Clears `loadedPluginId` so
     *  `~ConfigurePage()` leaves the live instance running across a project
     *  switch (e.g. "Clone for Next Patch…"). */
    void detachPlugin();

    /** Re-read the currently loaded plugin (if any) from `HostedPluginManager`
     *  and refresh button enabled states and status labels. */
    void syncFromManager();

    void paint   (juce::Graphics& g) override;
    void resized() override;

private:
    void handlePluginChosen (juce::PluginDescription desc);
    void openEditor();
    void saveCurrentPatch();
    void unloadCurrentPlugin();
    void updateStatus();
    void readDefaultsFromProject();
    void writeDefaultsToProject();

    hosting::HostedPluginManager& manager;
    project::Project&             project;

    widgets::PluginBrowser                       browser;
    juce::TextButton                              openEditorButton  { "Open Plugin Editor" };
    juce::TextButton                              savePatchButton   { "Save Patch"        };
    juce::TextButton                              unloadButton      { "Unload Plugin"     };
    juce::Label                                   loadedHeaderLabel;   ///< small "Loaded plugin" caption
    juce::Label                                   loadedNameLabel;     ///< prominent plugin name
    juce::Label                                   loadedDetailLabel;   ///< manufacturer · format
    juce::Label                                   hintLabel;           ///< "Double-click an entry…" instruction

    // ── Measurement defaults block ───────────────────────────────────────
    /** Project-level defaults for the three measurement parameters
     *  (velocities, repetitions, warmup-repetitions).  Each articulation
     *  can override these in its own YAML; absent on an articulation
     *  means "inherit from these". */
    juce::Label      defaultsHeaderLabel;
    juce::Label      velocitiesLabel;
    juce::TextEditor velocitiesEditor;
    juce::Label      cc1Label;
    juce::TextEditor cc1Editor;
    juce::Label      cc11Label;
    juce::TextEditor cc11Editor;
    juce::Label      repetitionsLabel;
    juce::Slider     repetitionsSlider;
    juce::Label      warmupLabel;
    juce::Slider     warmupSlider;
    juce::TooltipWindow tooltipWindow { this, /*delayMs*/ 400 };

    std::optional<juce::PluginDescription>        currentDesc;
    std::uint32_t                                 loadedPluginId { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ConfigurePage)
};

}  // namespace vstdelayest::ui::pages
