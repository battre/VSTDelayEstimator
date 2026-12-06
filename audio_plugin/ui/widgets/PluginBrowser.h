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
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/HostedPluginManager.h"
#include "../../hosting/PluginScanner.h"

namespace vstdelayest::ui::widgets
{

/** Lists the plugins JUCE has discovered (via `juce::KnownPluginList`) and
 *  exposes a *Rescan* button that drives `PluginScanner` on a background
 *  thread.  Used by the configure page's left rail.
 *
 *  Threading: message thread only.  PluginScanner posts progress + completion
 *  callbacks on the message thread for us. */
class PluginBrowser final : public juce::Component,
                              private juce::ListBoxModel,
                              private juce::ChangeListener
{
public:
    explicit PluginBrowser (hosting::HostedPluginManager& manager);
    ~PluginBrowser() override;

    /** Fired when the user double-clicks (or presses Enter on) a list row.
     *  ConfigurePage uses this to load the plugin into the host. */
    std::function<void (juce::PluginDescription)> onPluginChosen;

    /** Re-pull the contents of `KnownPluginList` and repaint.  Called
     *  automatically after a scan completes; can be called manually after
     *  the cache file is loaded from disk. */
    void refreshFromKnownList();

    /** Kicks off a background scan via PluginScanner.  Disabled while a
     *  scan is in progress. */
    void startScan();

    /** Open a file picker for a single `.vst3` / `.component` bundle and
     *  add its types to the cache via the OOP scan worker.  Lets the user
     *  register one specific plugin without paying for a full directory
     *  scan or the per-plugin TCC prompts that come with it. */
    void launchAddSinglePlugin();

    void paint   (juce::Graphics& g) override;
    void resized() override;

    // ── ListBoxModel ─────────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintListBoxItem (int rowNumber, juce::Graphics& g,
                             int width, int height, bool rowIsSelected) override;
    void listBoxItemClicked       (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;

    // ── ChangeListener ───────────────────────────────────────────────────────
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

private:
    hosting::HostedPluginManager&         manager;
    std::unique_ptr<hosting::PluginScanner> scanner;

    std::vector<juce::PluginDescription>  cached;

    juce::Label       header;
    juce::Label       hintLabel;
    juce::TextButton  scanButton      { "Rescan" };
    juce::TextButton  addSingleButton { "+ Add..." };
    juce::Label       statusLabel;
    juce::ListBox     list { "plugins", this };

    /** File chooser for the single-plugin add path; held as a member so
     *  the async chooser doesn't outlive its capture context. */
    std::unique_ptr<juce::FileChooser> singlePluginChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginBrowser)
};

}  // namespace vstdelayest::ui::widgets
