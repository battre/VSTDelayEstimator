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
#include "ConfigurePage.h"

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../io/YamlIO.h"
#include "../../project/PatchIO.h"
#include "../../project/ProjectIO.h"
#include "../../schemas/Plugin.h"
#include "../PageCommon.h"

namespace vstdelayest::ui::pages
{

namespace
{

/** Build the plugin.yaml schema from a juce::PluginDescription. */
schemas::Plugin makePluginSchema (const juce::PluginDescription& desc, int sampleRate, int blockSize)
{
    schemas::Plugin p;
    p.name = desc.name.toStdString();
    p.path = desc.fileOrIdentifier.toStdString();
    p.host = schemas::HostSettings { sampleRate, blockSize };
    if (auto xml = desc.createXml())
        p.descriptionXml = xml->toString().toStdString();
    return p;
}

}  // namespace

ConfigurePage::ConfigurePage (hosting::HostedPluginManager& m,
                                project::Project&             p)
    : manager (m), project (p),
      browser (m)
{
    browser.onPluginChosen = [this] (juce::PluginDescription d) { handlePluginChosen (std::move (d)); };
    addAndMakeVisible (browser);

    openEditorButton.onClick = [this] { openEditor(); };
    openEditorButton.setEnabled (false);
    addAndMakeVisible (openEditorButton);

    savePatchButton.onClick = [this] { saveCurrentPatch(); };
    savePatchButton.setEnabled (false);
    addAndMakeVisible (savePatchButton);

    unloadButton.onClick = [this] { unloadCurrentPlugin(); };
    unloadButton.setEnabled (false);
    addAndMakeVisible (unloadButton);

    loadedHeaderLabel.setColour (juce::Label::textColourId, theme::textDim());
    loadedHeaderLabel.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    loadedHeaderLabel.setText ("LOADED PLUGIN", juce::dontSendNotification);
    addAndMakeVisible (loadedHeaderLabel);

    loadedNameLabel.setColour (juce::Label::textColourId, theme::text());
    loadedNameLabel.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    loadedNameLabel.setMinimumHorizontalScale (0.6f);
    addAndMakeVisible (loadedNameLabel);

    loadedDetailLabel.setColour (juce::Label::textColourId, theme::textDim());
    loadedDetailLabel.setFont (juce::FontOptions (12.0f));
    addAndMakeVisible (loadedDetailLabel);

    hintLabel.setColour (juce::Label::textColourId, theme::accent());
    hintLabel.setFont (juce::FontOptions (12.0f, juce::Font::italic));
    hintLabel.setJustificationType (juce::Justification::topLeft);
    addAndMakeVisible (hintLabel);

    // ── Measurement defaults block ──────────────────────────────────────
    common::styleHeader (defaultsHeaderLabel, "Measurement defaults");
    addAndMakeVisible (defaultsHeaderLabel);
    common::styleField (velocitiesLabel,  "Velocities (CSV)");
    common::styleField (cc1Label,         "CC1 (CSV)");
    common::styleField (cc11Label,        "CC11 (CSV)");
    common::styleField (repetitionsLabel, "Repetitions");
    common::styleField (warmupLabel,      "Warmup repetitions");
    addAndMakeVisible (velocitiesLabel);
    addAndMakeVisible (cc1Label);
    addAndMakeVisible (cc11Label);
    addAndMakeVisible (repetitionsLabel);
    addAndMakeVisible (warmupLabel);

    auto styleCsvEditor = [] (juce::TextEditor& e, const juce::String& tip)
    {
        e.setColour (juce::TextEditor::backgroundColourId, theme::surface());
        e.setColour (juce::TextEditor::textColourId,       theme::text());
        e.setColour (juce::TextEditor::outlineColourId,    theme::border());
        e.setTooltip (tip);
    };
    styleCsvEditor (velocitiesEditor, app::utf8 (
        u8"Comma-separated MIDI velocities measured for every articulation by default.  "
        u8"Each articulation can override these in its own form (Articulations tab)."));
    styleCsvEditor (cc1Editor, app::utf8 (
        u8"Comma-separated CC1 (mod wheel) values (0-127, or -1 to leave CC1 untouched).  "
        u8"Each value spawns a parallel set of cells — the total run grows multiplicatively "
        u8"across velocities × cc1 × cc11.  Default 80.  Per-articulation override on the Articulations tab."));
    styleCsvEditor (cc11Editor, app::utf8 (
        u8"Comma-separated CC11 (expression) values (0-127, or -1 to leave CC11 untouched).  "
        u8"Same multiplicative behaviour as velocities and CC1.  Default 127.  "
        u8"Per-articulation override on the Articulations tab."));
    addAndMakeVisible (velocitiesEditor);
    addAndMakeVisible (cc1Editor);
    addAndMakeVisible (cc11Editor);

    auto styleSpinner = [] (juce::Slider& s, double lo, double hi)
    {
        s.setSliderStyle (juce::Slider::IncDecButtons);
        s.setRange (lo, hi, 1.0);
        s.setColour (juce::Slider::textBoxTextColourId,       theme::text());
        s.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
        s.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    };
    styleSpinner (repetitionsSlider, 1.0, 64.0);
    styleSpinner (warmupSlider,      0.0, 16.0);
    repetitionsSlider.setTooltip (app::utf8 (
        u8"How many measurement passes per (note × velocity) combination.  More passes give "
        u8"tighter medians but lengthen the run linearly.  Articulations can override."));
    warmupSlider.setTooltip (app::utf8 (
        u8"How many discarded warm-up notes precede each measurement burst — useful for "
        u8"libraries whose first hit is louder / longer than subsequent ones.  "
        u8"Articulations can override."));
    addAndMakeVisible (repetitionsSlider);
    addAndMakeVisible (warmupSlider);

    velocitiesEditor .onTextChange  = [this] { writeDefaultsToProject(); };
    cc1Editor        .onTextChange  = [this] { writeDefaultsToProject(); };
    cc11Editor       .onTextChange  = [this] { writeDefaultsToProject(); };
    repetitionsSlider.onValueChange = [this] { writeDefaultsToProject(); };
    warmupSlider     .onValueChange = [this] { writeDefaultsToProject(); };

    readDefaultsFromProject();

    syncFromManager();
}

ConfigurePage::~ConfigurePage()
{
    if (loadedPluginId != 0)
    {
        if (onBeforePluginUnload)
            onBeforePluginUnload();
        manager.unloadPlugin (loadedPluginId);
    }
}

void ConfigurePage::detachPlugin()
{
    loadedPluginId = 0;
    currentDesc.reset();
}

void ConfigurePage::syncFromManager()
{
    if (const auto ids = manager.getPluginIds(); ! ids.empty())
    {
        loadedPluginId = ids.front();
        if (const auto* data = manager.getPluginData (loadedPluginId))
            currentDesc = data->description;
        else
            currentDesc.reset();
        openEditorButton.setEnabled (true);
        savePatchButton .setEnabled (true);
        unloadButton    .setEnabled (true);
    }
    else
    {
        loadedPluginId = 0;
        currentDesc.reset();
        openEditorButton.setEnabled (project.hasPlugin());
        savePatchButton .setEnabled (false);
        unloadButton    .setEnabled (false);
    }
    updateStatus();
}

void ConfigurePage::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void ConfigurePage::resized()
{
    auto bounds = getLocalBounds();
    auto right  = bounds.removeFromRight (320);

    browser.setBounds (bounds.reduced (8));

    auto rightInner = right.reduced (16);
    loadedHeaderLabel.setBounds (rightInner.removeFromTop (16));
    rightInner.removeFromTop (2);
    loadedNameLabel  .setBounds (rightInner.removeFromTop (28));
    loadedDetailLabel.setBounds (rightInner.removeFromTop (18));
    rightInner.removeFromTop (8);
    hintLabel        .setBounds (rightInner.removeFromTop (36));
    rightInner.removeFromTop (8);
    openEditorButton  .setBounds (rightInner.removeFromTop (40));
    rightInner.removeFromTop (8);
    savePatchButton   .setBounds (rightInner.removeFromTop (40));
    rightInner.removeFromTop (8);
    unloadButton      .setBounds (rightInner.removeFromTop (40));

    rightInner.removeFromTop (16);
    defaultsHeaderLabel.setBounds (rightInner.removeFromTop (24));
    rightInner.removeFromTop (4);

    auto layoutPair = [&] (juce::Component& label, juce::Component& value, int h)
    {
        auto row = rightInner.removeFromTop (h);
        label.setBounds (row.removeFromLeft (130));
        value.setBounds (row);
        rightInner.removeFromTop (6);
    };
    layoutPair (velocitiesLabel,  velocitiesEditor,  28);
    layoutPair (cc1Label,         cc1Editor,         28);
    layoutPair (cc11Label,        cc11Editor,        28);
    layoutPair (repetitionsLabel, repetitionsSlider, 30);
    layoutPair (warmupLabel,      warmupSlider,      30);
}

void ConfigurePage::readDefaultsFromProject()
{
    const auto& d = project.data().measurementDefaults;
    velocitiesEditor .setText (common::intsToCsv (d.velocities), juce::dontSendNotification);
    cc1Editor        .setText (common::intsToCsv (d.cc1Values),  juce::dontSendNotification);
    cc11Editor       .setText (common::intsToCsv (d.cc11Values), juce::dontSendNotification);
    repetitionsSlider.setValue (d.repetitions,                   juce::dontSendNotification);
    warmupSlider     .setValue (d.warmupRepetitions,             juce::dontSendNotification);
}

void ConfigurePage::writeDefaultsToProject()
{
    auto& d = project.data().measurementDefaults;
    if (auto v = common::csvToClampedInts (velocitiesEditor.getText(), 1, 127); ! v.empty())
        d.velocities = std::move (v);
    if (auto v = common::csvToClampedInts (cc1Editor.getText(), -1, 127); ! v.empty())
        d.cc1Values = std::move (v);
    if (auto v = common::csvToClampedInts (cc11Editor.getText(), -1, 127); ! v.empty())
        d.cc11Values = std::move (v);
    d.repetitions       = std::max (1, juce::roundToInt (repetitionsSlider.getValue()));
    d.warmupRepetitions = std::max (0, juce::roundToInt (warmupSlider     .getValue()));
    try
    {
        project::ProjectIO::save (project);
    }
    catch (const std::exception& e)
    {
        juce::Logger::writeToLog (juce::String ("ConfigurePage::writeDefaultsToProject failed: ")
                                    + e.what());
        return;
    }
    if (onProjectMutated)
        onProjectMutated();
}

// ── Plugin lifecycle ─────────────────────────────────────────────────────────

void ConfigurePage::handlePluginChosen (juce::PluginDescription desc)
{
    unloadCurrentPlugin();   // make sure we don't leak the previous instance

    const auto id = manager.loadPlugin (desc);
    if (id == 0)
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions{}
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle    ("Could not load plugin")
                .withMessage  (juce::String ("Failed to instantiate ") + desc.name)
                .withButton   ("OK", 1),
            nullptr);
        return;
    }
    currentDesc    = desc;
    loadedPluginId = id;
    openEditorButton.setEnabled (true);
    savePatchButton .setEnabled (true);
    unloadButton    .setEnabled (true);
    updateStatus();
    if (onPluginChanged)
        onPluginChanged();
}

void ConfigurePage::openEditor()
{
    if (loadedPluginId == 0 && ! project.hasPlugin())
        return;
    if (onOpenEditorRequested)
        onOpenEditorRequested();
}

void ConfigurePage::saveCurrentPatch()
{
    if (loadedPluginId == 0 || ! currentDesc.has_value())
        return;

    const auto state = manager.captureState (loadedPluginId);
    if (state.getSize() == 0)
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions{}
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle    ("Patch not saved")
                .withMessage  ("Plugin returned an empty state blob.")
                .withButton   ("OK", 1),
            nullptr);
        return;
    }

    try
    {
        auto safeName = juce::File::createLegalFileName (
            currentDesc->name.replaceCharacter (' ', '-')).trim().toLowerCase();
        while (safeName.startsWithChar ('.'))
            safeName = safeName.substring (1);
        if (safeName.isEmpty())
            safeName = "patch";
        const auto patchName = safeName.toStdString();
        const auto patchYamlPath = project.root().getChildFile ("patches")
                                                   .getChildFile (juce::String (patchName) + ".yaml");
        const auto stateBinPath  = project.root().getChildFile ("patches/state")
                                                   .getChildFile (juce::String (patchName) + ".bin");

        // Plugin metadata: write or refresh plugin.yaml in the project root.
        const auto pluginYamlPath = project.root().getChildFile ("plugin.yaml");
        const auto pluginSchema   = makePluginSchema (
            *currentDesc,
            static_cast<int> (manager.getCurrentSampleRate()),
            manager.getCurrentBlockSize());
        io::YamlIO::saveAtomic (pluginYamlPath,
                                  YAML::convert<schemas::Plugin>::encode (pluginSchema));

        project::PatchIO::writePatch (patchYamlPath, stateBinPath,
                                        *currentDesc, state, patchName);

        // Round-trip verification (PRD F1.4).  Best-effort: we surface a
        // warning but don't block the save.
        if (! project::PatchIO::verifyStateRoundTrip (*currentDesc, state))
        {
            juce::AlertWindow::showAsync (
                juce::MessageBoxOptions{}
                    .withIconType (juce::MessageBoxIconType::WarningIcon)
                    .withTitle    ("Patch round-trip failed")
                    .withMessage  ("This plugin's state may not restore cleanly. "
                                    "Try opening the editor again, re-saving, and "
                                    "verifying the sound is unchanged.")
                    .withButton   ("OK", 1),
                nullptr);
        }

        // Update the project schema to point at the new patch / plugin.
        project.data().pluginYaml = "plugin.yaml";
        project.data().patchYaml  = patchYamlPath.getRelativePathFrom (project.root()).toStdString();
        project::ProjectIO::save (project);

        if (onProjectMutated)
            onProjectMutated();
        updateStatus();
    }
    catch (const std::exception& e)
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions{}
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle    ("Could not save patch")
                .withMessage  (juce::String (e.what()))
                .withButton   ("OK", 1),
            nullptr);
    }
}

void ConfigurePage::unloadCurrentPlugin()
{
    if (onBeforePluginUnload)
        onBeforePluginUnload();
    if (loadedPluginId != 0)
    {
        manager.unloadPlugin (loadedPluginId);
        loadedPluginId = 0;
    }
    currentDesc.reset();
    openEditorButton.setEnabled (false);
    savePatchButton .setEnabled (false);
    unloadButton    .setEnabled (false);
    updateStatus();
    if (onPluginChanged)
        onPluginChanged();
}

void ConfigurePage::updateStatus()
{
    if (! currentDesc.has_value())
    {
        loadedNameLabel.setColour (juce::Label::textColourId, theme::textDim());
        if (project.hasPlugin())
        {
            juce::String configuredName ("Configured plugin");
            try
            {
                const auto p = io::YamlIO::load (project.pluginYamlFile()).as<schemas::Plugin>();
                if (! p.name.empty())
                    configuredName = juce::String (p.name);
            }
            catch (...) {}

            loadedNameLabel.setText (configuredName + " (not loaded)", juce::dontSendNotification);
            loadedDetailLabel.setText (
                project.hasPatch()
                    ? app::utf8 (u8"Saved patch on disk — click Open Plugin Editor to load.")
                    : app::utf8 (u8"Configured in project — click Open Plugin Editor to initialize."),
                juce::dontSendNotification);
            hintLabel.setText (app::utf8 (u8"→ Click Open Plugin Editor below, or double-click a plugin on the left."),
                                juce::dontSendNotification);
        }
        else
        {
            loadedNameLabel.setText ("(none)", juce::dontSendNotification);
            loadedDetailLabel.setText (
                project.hasPatch()
                    ? app::utf8 (u8"Saved patch on disk — pick a plugin to load it.")
                    : juce::String(),
                juce::dontSendNotification);
            hintLabel.setText (app::utf8 (u8"→ Double-click an entry on the left to load a fresh instance."),
                                juce::dontSendNotification);
        }
    }
    else
    {
        loadedNameLabel.setColour (juce::Label::textColourId, theme::text());
        loadedNameLabel.setText (currentDesc->name, juce::dontSendNotification);
        loadedDetailLabel.setText (currentDesc->manufacturerName
                                       + app::utf8 (u8" · ") + currentDesc->pluginFormatName,
                                     juce::dontSendNotification);
        hintLabel.setText (app::utf8 (u8"Use Open Editor below — double-clicking on the left loads a fresh instance."),
                            juce::dontSendNotification);
    }
}

}  // namespace vstdelayest::ui::pages
