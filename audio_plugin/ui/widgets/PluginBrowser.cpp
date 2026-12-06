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
#include "PluginBrowser.h"

#include "../../app/Theme.h"
#include "../../app/Utf8.h"

namespace vstdelayest::ui::widgets
{

PluginBrowser::PluginBrowser (hosting::HostedPluginManager& m)
    : manager (m)
{
    header.setText ("Available plugins", juce::dontSendNotification);
    header.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    header.setColour (juce::Label::textColourId, theme::text());
    addAndMakeVisible (header);

    hintLabel.setText (app::utf8 (u8"Double-click an entry to load a fresh instance →"),
                        juce::dontSendNotification);
    hintLabel.setFont (juce::FontOptions (12.0f, juce::Font::italic));
    hintLabel.setColour (juce::Label::textColourId, theme::accent());
    addAndMakeVisible (hintLabel);

    scanButton.onClick = [this] { startScan(); };
    addAndMakeVisible (scanButton);

    addSingleButton.onClick = [this] { launchAddSinglePlugin(); };
    addAndMakeVisible (addSingleButton);

    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setFont (juce::FontOptions (12.0f));
    addAndMakeVisible (statusLabel);

    list.setColour (juce::ListBox::backgroundColourId, theme::surface());
    list.setRowHeight (32);
    addAndMakeVisible (list);

    manager.addChangeListener (this);

    // Pre-populate from the on-disk scan cache so previously discovered
    // plugins appear without requiring a fresh scan on every app launch.
    hosting::PluginScanner::loadCacheFromDiskInto (manager.getKnownPluginList());

    refreshFromKnownList();
}

PluginBrowser::~PluginBrowser()
{
    manager.removeChangeListener (this);
    if (scanner != nullptr)
    {
        scanner->onProgress = nullptr;
        scanner->onComplete = nullptr;
        scanner->stopScan();
        scanner.reset();
    }
}

void PluginBrowser::refreshFromKnownList()
{
    cached.clear();
    auto& kpl = manager.getKnownPluginList();
    for (int i = 0; i < kpl.getNumTypes(); ++i)
        cached.push_back (kpl.getTypes()[i]);

    // Sort alphabetically by display name, case-insensitive.  Manufacturer
    // is the secondary key for stability when two libraries ship plugins
    // with the same product name (e.g. "Bass" or "Strings" presets).
    std::sort (cached.begin(), cached.end(),
                [] (const juce::PluginDescription& a, const juce::PluginDescription& b)
                {
                    const auto an = a.name.toLowerCase();
                    const auto bn = b.name.toLowerCase();
                    if (an != bn) return an < bn;
                    return a.manufacturerName.toLowerCase()
                            < b.manufacturerName.toLowerCase();
                });

    list.updateContent();
    list.repaint();

    statusLabel.setText (juce::String (cached.size()) + " plugin"
                            + (cached.size() == 1 ? "" : "s")
                            + " in cache",
                          juce::dontSendNotification);
}

void PluginBrowser::startScan()
{
    if (scanner != nullptr && scanner->isScanning())
        return;

    scanner = std::make_unique<hosting::PluginScanner> (
        manager.getKnownPluginList(), manager.getFormatManager());

    scanner->loadCacheFromDisk();   // pre-populate so we don't drop existing entries

    juce::Component::SafePointer<PluginBrowser> safeThis (this);
    scanner->onProgress = [safeThis] (float p)
    {
        if (safeThis == nullptr)
            return;
        safeThis->statusLabel.setText (app::utf8 (u8"Scanning… ")
                                           + juce::String (juce::roundToInt (p * 100.0f)) + "%",
                                       juce::dontSendNotification);
    };
    scanner->onComplete = [safeThis]
    {
        if (safeThis == nullptr)
            return;
        safeThis->refreshFromKnownList();
        safeThis->scanButton.setEnabled (true);
    };
    scanButton.setEnabled (false);
    scanner->startScan();
    statusLabel.setText (app::utf8 (u8"Scanning…"), juce::dontSendNotification);
}

void PluginBrowser::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // HostedPluginManager broadcasts changes when load/unload happens; the
    // KnownPluginList may also have changed (the same scanner that populates
    // it doesn't broadcast through this channel, but we can still refresh).
    refreshFromKnownList();
    if (scanner != nullptr && ! scanner->isScanning())
        scanButton.setEnabled (true);
}

void PluginBrowser::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void PluginBrowser::resized()
{
    auto bounds = getLocalBounds().reduced (16);
    auto top = bounds.removeFromTop (32);
    // Right-aligned button row: [Add...] [Rescan].  Header gets the rest.
    addSingleButton.setBounds (top.removeFromRight (84).reduced (0, 4));
    top.removeFromRight (6);
    scanButton     .setBounds (top.removeFromRight (84).reduced (0, 4));
    top.removeFromRight (6);
    header         .setBounds (top);
    hintLabel  .setBounds (bounds.removeFromTop (18));
    bounds.removeFromTop (2);
    statusLabel.setBounds (bounds.removeFromTop (20));
    bounds.removeFromTop (4);
    list       .setBounds (bounds);
}

void PluginBrowser::launchAddSinglePlugin()
{
    if (scanner != nullptr && scanner->isScanning())
        return;

    // VST3 + AU bundles are *directories* on macOS; FileChooser needs both
    // canSelectFiles and canSelectDirectories to let the user click into a
    // .vst3 (some users navigate into them, some pick the bundle directly).
    singlePluginChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Add a plugin…"),
        juce::File ("/Library/Audio/Plug-Ins"),
        "*.vst3;*.component");

    juce::Component::SafePointer<PluginBrowser> safeThis (this);
    singlePluginChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis] (const juce::FileChooser& fc)
        {
            if (safeThis == nullptr)
                return;

            const auto file = fc.getResult();
            if (! file.exists())
                return;

            safeThis->scanner = std::make_unique<hosting::PluginScanner> (
                safeThis->manager.getKnownPluginList(), safeThis->manager.getFormatManager());
            safeThis->scanner->onComplete = [safeThis]
            {
                if (safeThis == nullptr)
                    return;
                safeThis->refreshFromKnownList();
                safeThis->scanButton     .setEnabled (true);
                safeThis->addSingleButton.setEnabled (true);
            };
            safeThis->scanButton     .setEnabled (false);
            safeThis->addSingleButton.setEnabled (false);
            safeThis->statusLabel.setText (app::utf8 (u8"Adding ") + file.getFileName()
                                               + app::utf8 (u8"…"),
                                           juce::dontSendNotification);
            safeThis->scanner->startSingleFileScan (file);
        });
}

// ── ListBoxModel ─────────────────────────────────────────────────────────────

int PluginBrowser::getNumRows()
{
    return static_cast<int> (cached.size());
}

void PluginBrowser::paintListBoxItem (int row, juce::Graphics& g,
                                         int width, int height, bool selected)
{
    if (row < 0 || row >= static_cast<int> (cached.size()))
        return;
    const auto& d = cached[static_cast<std::size_t> (row)];

    g.fillAll (selected ? theme::surfaceHi() : theme::surface());

    g.setColour (theme::text());
    g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
    g.drawText (d.name + "  " + d.pluginFormatName,
                 juce::Rectangle<int> (12, 4, width - 24, height / 2 - 4),
                 juce::Justification::bottomLeft);

    g.setColour (theme::textDim());
    g.setFont (juce::FontOptions (12.0f));
    g.drawText (d.manufacturerName + app::utf8 (u8" · ") + d.version,
                 juce::Rectangle<int> (12, height / 2, width - 24, height / 2 - 4),
                 juce::Justification::topLeft);
}

void PluginBrowser::listBoxItemClicked (int, const juce::MouseEvent&) {}

void PluginBrowser::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    if (row < 0 || row >= static_cast<int> (cached.size()))
        return;
    if (onPluginChosen)
        onPluginChosen (cached[static_cast<std::size_t> (row)]);
}

}  // namespace vstdelayest::ui::widgets
