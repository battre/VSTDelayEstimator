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
#include "MeasurePage.h"

#include <map>

#include "ArticulationFormIo.h"

#include "../PageCommon.h"
#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../io/YamlIO.h"
#include "../../project/ProjectIO.h"

namespace vstdelayest::ui::pages
{

using common::styleField;

MeasurePage::MeasurePage (hosting::HostedPluginManager& m, project::Project& p)
    : manager (m), project (p)
{
    styleField (articulationsLabel, "Articulations");
    styleField (outDirLabel,        "Output");
    addAndMakeVisible (articulationsLabel);
    addAndMakeVisible (outDirLabel);

    articulationsList.setColour (juce::ListBox::backgroundColourId, theme::surface());
    articulationsList.setRowHeight (24);
    addAndMakeVisible (articulationsList);

    selectAllButton .onClick = [this] { selectAll (true);  };
    selectNoneButton.onClick = [this] { selectAll (false); };
    addAndMakeVisible (selectAllButton);
    addAndMakeVisible (selectNoneButton);

    countLabel.setColour (juce::Label::textColourId, theme::textDim());
    countLabel.setFont (juce::FontOptions (12.0f));
    countLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (countLabel);

    addAndMakeVisible (outDirEditor);

    browseButton.setButtonText (app::utf8 (u8"Browse…"));
    browseButton.onClick = [this] { chooseOutDir(); };
    addAndMakeVisible (browseButton);

    // "New" regenerates a fresh `runs/<current-timestamp>` so the user
    // can spawn a new run dir without typing.  Convenient when the
    // editor still points at the previous (now-finished) run.
    newPathButton.onClick = [this]
    {
        outDirEditor.setText (defaultOutDir().getFullPathName(),
                                juce::dontSendNotification);
    };
    addAndMakeVisible (newPathButton);

    startButton .onClick = [this] { start(); };
    cancelButton.onClick = [this] { cancel(); };
    cancelButton.setEnabled (false);
    addAndMakeVisible (startButton);
    addAndMakeVisible (cancelButton);

    // Mute toggle: when ticked, live output is muted for the duration of a
    // measurement run (and restored to unmuted as soon as the run finishes
    // or is cancelled).  Default ON so measurements run silently while
    // leaving live output unmuted outside of measurements.
    muteToggle.setColour (juce::ToggleButton::textColourId, theme::textDim());
    muteToggle.setToggleState (true, juce::dontSendNotification);
    muteToggle.onClick = [this]
    {
        if (pipeline != nullptr)
            manager.setLiveOutputMuted (muteToggle.getToggleState());
    };
    addAndMakeVisible (muteToggle);

    progressLabel.setColour (juce::Label::textColourId, theme::textDim());
    progressLabel.setFont (juce::FontOptions (12.0f));
    addAndMakeVisible (progressLabel);
    progressBar.setColour (juce::ProgressBar::backgroundColourId, theme::surface());
    progressBar.setColour (juce::ProgressBar::foregroundColourId, theme::accent());
    addAndMakeVisible (progressBar);

    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setFont (juce::FontOptions (12.0f));
    addAndMakeVisible (statusLabel);

    addAndMakeVisible (log);

    refreshArticulations();
    refreshState();
}

MeasurePage::~MeasurePage()
{
    if (pipeline != nullptr)
    {
        pipeline->cancel();
        manager.setLiveOutputMuted (false);
    }
}

void MeasurePage::paint (juce::Graphics& g) { g.fillAll (theme::bg()); }

void MeasurePage::resized()
{
    auto bounds = getLocalBounds().reduced (16);

    articulationsLabel.setBounds (bounds.removeFromTop (20));
    bounds.removeFromTop (4);

    // Reserve a fixed-height area for the list and the bulk-select
    // buttons.  The list takes most of it; the buttons sit to the right
    // on a single row above the list, with the count readout fitting in
    // the remaining horizontal space.
    auto listBlock = bounds.removeFromTop (160);
    auto buttonRow = listBlock.removeFromTop (28);
    selectAllButton .setBounds (buttonRow.removeFromLeft (90));
    buttonRow.removeFromLeft (6);
    selectNoneButton.setBounds (buttonRow.removeFromLeft (90));
    buttonRow.removeFromLeft (12);
    countLabel      .setBounds (buttonRow);
    articulationsList.setBounds (listBlock);
    bounds.removeFromTop (12);

    auto row2 = bounds.removeFromTop (32);
    outDirLabel  .setBounds (row2.removeFromLeft (60));
    browseButton .setBounds (row2.removeFromRight (110));
    row2.removeFromRight (8);
    newPathButton.setBounds (row2.removeFromRight (60));
    row2.removeFromRight (8);
    outDirEditor.setBounds (row2);
    bounds.removeFromTop (12);

    auto row3 = bounds.removeFromTop (40);
    startButton .setBounds (row3.removeFromLeft (100));
    row3.removeFromLeft (8);
    cancelButton.setBounds (row3.removeFromLeft (100));
    row3.removeFromLeft (16);
    muteToggle  .setBounds (row3.removeFromLeft (140));
    bounds.removeFromTop (12);

    progressLabel.setBounds (bounds.removeFromTop (20));
    progressBar  .setBounds (bounds.removeFromTop (20));
    bounds.removeFromTop (8);

    statusLabel.setBounds (bounds.removeFromTop (24));
    bounds.removeFromTop (8);

    log.setBounds (bounds);
}

void MeasurePage::visibilityChanged()
{
    if (isVisible())
        refreshArticulations();
}

void MeasurePage::refreshArticulations()
{
    project.refresh();

    rows.clear();
    const auto files = project.articulationFiles();
    for (const auto& f : files)
    {
        Row r;
        r.file        = f;
        r.displayName = f.getFileNameWithoutExtension();
        r.articName   = r.displayName.toStdString();
        // Parse the YAML so we can show the user-facing `name:` field.
        try
        {
            const auto art = ArticulationFormIo::load (f);
            if (! art.name.empty())
            {
                r.displayName = juce::String (art.name);
                r.articName   = art.name;
            }
        }
        catch (...) { /* keep filename fallback */ }
        rows.push_back (std::move (r));
    }

    // Apply persisted selection.  Empty selection in the project schema
    // is the "first time" case — default to everything checked.
    const auto& saved = project.data().measureSelection;
    if (saved.empty())
    {
        for (auto& r : rows) r.selected = true;
    }
    else
    {
        const std::set<std::string> savedSet (saved.begin(), saved.end());
        for (auto& r : rows) r.selected = savedSet.count (r.articName) > 0;
    }

    articulationsList.updateContent();
    articulationsList.repaint();

    const int selectedCount = static_cast<int> (std::count_if (
        rows.begin(), rows.end(), [] (const Row& r) { return r.selected; }));
    countLabel.setText (juce::String (selectedCount) + " of "
                            + juce::String (static_cast<int> (rows.size()))
                            + " selected",
                          juce::dontSendNotification);

    if (outDirEditor.getText().isEmpty())
        outDirEditor.setText (defaultOutDir().getFullPathName(), juce::dontSendNotification);

    refreshState();
}

int MeasurePage::getNumRows()
{
    return static_cast<int> (rows.size());
}

void MeasurePage::paintListBoxItem (int rowNumber, juce::Graphics& g,
                                      int width, int height, bool /*isSelected*/)
{
    if (rowNumber < 0 || rowNumber >= static_cast<int> (rows.size()))
        return;
    const auto& r = rows[static_cast<std::size_t> (rowNumber)];

    g.fillAll (theme::surface());

    // Tick box on the left, label to its right.
    const int boxSize = 14;
    const int boxX    = 8;
    const int boxY    = (height - boxSize) / 2;
    g.setColour (theme::border());
    g.drawRect (boxX, boxY, boxSize, boxSize, 1);
    if (r.selected)
    {
        g.setColour (theme::accent());
        g.fillRect (boxX + 3, boxY + 3, boxSize - 6, boxSize - 6);
    }

    g.setColour (theme::text());
    g.setFont (juce::FontOptions (13.0f));
    g.drawText (r.displayName,
                  juce::Rectangle<int> (boxX + boxSize + 10, 0,
                                          width - (boxX + boxSize + 10) - 8, height),
                  juce::Justification::centredLeft);
}

void MeasurePage::listBoxItemClicked (int rowNumber, const juce::MouseEvent&)
{
    if (rowNumber < 0 || rowNumber >= static_cast<int> (rows.size()))
        return;
    auto& r = rows[static_cast<std::size_t> (rowNumber)];
    r.selected = ! r.selected;
    articulationsList.repaintRow (rowNumber);
    persistSelection();

    const int selectedCount = static_cast<int> (std::count_if (
        rows.begin(), rows.end(), [] (const Row& x) { return x.selected; }));
    countLabel.setText (juce::String (selectedCount) + " of "
                            + juce::String (static_cast<int> (rows.size()))
                            + " selected",
                          juce::dontSendNotification);
    refreshState();
}

void MeasurePage::selectAll (bool on)
{
    for (auto& r : rows) r.selected = on;
    articulationsList.repaint();
    persistSelection();

    const int selectedCount = on ? static_cast<int> (rows.size()) : 0;
    countLabel.setText (juce::String (selectedCount) + " of "
                            + juce::String (static_cast<int> (rows.size()))
                            + " selected",
                          juce::dontSendNotification);
    refreshState();
}

void MeasurePage::persistSelection()
{
    std::vector<std::string> selected;
    for (const auto& r : rows)
        if (r.selected)
            selected.push_back (r.articName);
    project.data().measureSelection = std::move (selected);
    try { project::ProjectIO::save (project); }
    catch (...) { /* non-fatal — selection just won't survive a restart */ }
}

void MeasurePage::refreshState()
{
    const bool havePlugin   = firstLoadedPluginId() != 0;
    const bool haveSelected = std::any_of (rows.begin(), rows.end(),
                                              [] (const Row& r) { return r.selected; });
    startButton.setEnabled (havePlugin && haveSelected && pipeline == nullptr);

    if (! havePlugin)
        statusLabel.setText ("Load a plugin on the Configure step before measuring.",
                              juce::dontSendNotification);
    else if (rows.empty())
        statusLabel.setText ("No articulations yet — create at least one on the Articulations tab.",
                              juce::dontSendNotification);
    else if (! haveSelected)
        statusLabel.setText ("Tick at least one articulation to measure.",
                              juce::dontSendNotification);
    else if (pipeline == nullptr)
        statusLabel.setText ("Ready.", juce::dontSendNotification);
}

juce::File MeasurePage::defaultOutDir() const
{
    const auto stamp = juce::Time::getCurrentTime().toISO8601 (true)
                            .replaceCharacter (':', '-');
    return project.root().getChildFile ("runs").getChildFile (stamp);
}

std::uint32_t MeasurePage::firstLoadedPluginId() const
{
    const auto ids = manager.getPluginIds();
    return ids.empty() ? 0u : ids.front();
}

void MeasurePage::chooseOutDir()
{
    // Start the picker in an existing directory.  The default outDir
    // (`runs/<timestamp>`) doesn't exist yet, and on macOS the native
    // panel falls back to "~" rather than the project root if we point it
    // at a missing path — surface the project root explicitly instead.
    auto startIn = juce::File (outDirEditor.getText()).getParentDirectory();
    if (! startIn.isDirectory())
        startIn = project.root().getChildFile ("runs");
    if (! startIn.isDirectory())
        startIn = project.root();

    outDirChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Pick an output directory…"),
        startIn,
        "*");

    // openMode + canSelectDirectories is the macOS-supported combination
    // for picking a directory.  saveMode triggers an NSSavePanel that
    // (despite the canSelectDirectories flag) only accepts a *file* path,
    // which is exactly the bug the user hit.
    juce::Component::SafePointer<MeasurePage> safeThis (this);
    outDirChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis] (const juce::FileChooser& fc)
        {
            if (safeThis == nullptr)
                return;
            const auto dir = fc.getResult();
            if (dir.getFullPathName().isNotEmpty())
                safeThis->outDirEditor.setText (dir.getFullPathName(), juce::dontSendNotification);
        });
}

std::vector<schemas::Articulation> MeasurePage::resolveSelectedArticulations()
{
    std::vector<schemas::Articulation> out;
    out.reserve (rows.size());
    for (const auto& r : rows)
    {
        if (! r.selected) continue;
        try
        {
            out.push_back (ArticulationFormIo::load (r.file));
        }
        catch (const std::exception& e)
        {
            log.appendLine (juce::String ("Skipping ") + r.file.getFileName()
                              + ": " + e.what());
        }
    }
    return out;
}

void MeasurePage::start()
{
    if (pipeline != nullptr) return;

    const auto outDirText = outDirEditor.getText().trim();
    const juce::File outDir = outDirText.isEmpty() ? defaultOutDir() : juce::File (outDirText);
    activeOutDir = outDir;

    auto arts = resolveSelectedArticulations();
    if (arts.empty())
    {
        statusLabel.setText ("Nothing to measure — pick at least one articulation.",
                              juce::dontSendNotification);
        return;
    }

    measure::Pipeline::Settings s;
    s.outDir              = outDir;
    s.articulations       = arts;
    s.measurementDefaults = project.data().measurementDefaults;
    s.pluginId            = firstLoadedPluginId();
    s.sampleRate          = static_cast<int> (manager.getCurrentSampleRate());
    s.blockSize           = manager.getCurrentBlockSize();
    if (auto* d = manager.getPluginData (s.pluginId))
    {
        s.pluginName    = d->name.toStdString();
        s.pluginVersion = d->description.version.toStdString();
        s.pluginPath    = d->description.fileOrIdentifier.toStdString();
    }

    log.clear();
    log.appendLine ("Run output: " + outDir.getFullPathName());
    log.appendLine (juce::String (static_cast<int> (arts.size())) + " articulation(s) selected:");
    for (const auto& a : arts)
        log.appendLine (juce::String ("  - ") + juce::String (a.name)
                          + " (" + juce::String (schemas::toString (a.type)) + ")");

    pipeline = std::make_unique<measure::Pipeline> (std::move (s), manager);
    pipeline->onCellComplete = [this] (const std::string& id, schemas::CellStatus status)
    {
        const auto label = juce::String (id) + " "
                              + juce::String (schemas::toString (status));
        log.appendLine (label);
    };

    // Per-articulation breakdown of how many cells each picked
    // articulation contributed.  Zero-cell articulations are highlighted
    // so the user knows their range / velocities / legato block produced
    // nothing measurable.
    std::map<std::string, int> cellsByArt;
    for (const auto& c : pipeline->cells())
        ++cellsByArt[c.articulationName];

    log.appendLine ("Resolved cells:");
    for (const auto& a : arts)
    {
        const int count = cellsByArt.count (a.name) ? cellsByArt[a.name] : 0;
        juce::String line = juce::String ("  ") + juce::String (a.name)
                              + " (" + juce::String (schemas::toString (a.type))
                              + "): " + juce::String (count) + " cells";

        if (count == 0)
        {
            const auto noteCount = a.range.step <= 0 ? 0
                                       : (a.range.high - a.range.low) / a.range.step + 1;
            const auto& vels  = a.velocitiesOverride.has_value()
                                     ? *a.velocitiesOverride
                                     : project.data().measurementDefaults.velocities;
            const int  reps   = a.repetitionsOverride
                                     .value_or (project.data().measurementDefaults.repetitions);
            const int  warmup = a.warmupRepetitionsOverride
                                     .value_or (project.data().measurementDefaults.warmupRepetitions);
            line += " — note grid=" + juce::String (noteCount)
                     + ", velocities=" + juce::String (static_cast<int> (vels.size()));
            if (a.type == schemas::ArticulationType::Legato)
            {
                if (! a.legato.has_value())
                    line += ", legato block missing";
                else
                    line += ", intervals=" + juce::String (static_cast<int> (a.legato->intervals.size()))
                            + ", directions=" + juce::String (static_cast<int> (a.legato->directions.size()));
            }
            line += ", reps=" + juce::String (reps) + ", warmup=" + juce::String (warmup);
        }
        log.appendLine (line);
    }
    if (cellsByArt.empty())
        log.appendLine ("  (no cells overall — nothing to render)");

    startButton .setEnabled (false);
    cancelButton.setEnabled (true);
    statusLabel.setText (app::utf8 (u8"Running… ")
                            + juce::String (pipeline->cells().size()) + " cells",
                          juce::dontSendNotification);
    progressValue = 0.0;

    if (muteToggle.getToggleState())
        manager.setLiveOutputMuted (true);

    scheduleNextStep();
}

void MeasurePage::scheduleNextStep()
{
    juce::MessageManager::callAsync (
        [safeThis = juce::Component::SafePointer<MeasurePage> (this)]
        {
            if (safeThis == nullptr || safeThis->pipeline == nullptr)
                return;

            const bool more = safeThis->pipeline->stepOneCell();

            const auto p = safeThis->pipeline->snapshotProgress();
            const auto totalProcessed = p.doneCells + p.failedCells + p.skippedCells;
            const auto total          = juce::jmax (1, p.totalCells);
            safeThis->progressValue   = static_cast<double> (totalProcessed) / total;
            safeThis->progressLabel.setText (
                juce::String (totalProcessed) + " / "
                    + juce::String (p.totalCells) + " cells  "
                    + "(done=" + juce::String (p.doneCells)
                    + " skipped=" + juce::String (p.skippedCells)
                    + " failed=" + juce::String (p.failedCells) + ")",
                juce::dontSendNotification);

            if (more)
                safeThis->scheduleNextStep();
            else
                safeThis->onRunFinished();
        });
}

void MeasurePage::onRunFinished()
{
    if (pipeline == nullptr)
        return;

    const auto p = pipeline->snapshotProgress();
    const auto runDir = activeOutDir.getFullPathName().isNotEmpty()
                            ? activeOutDir
                            : juce::File (outDirEditor.getText());
    log.appendLine (p.cancelled ? juce::String ("Cancelled.")
                                 : juce::String ("Finished."));
    statusLabel.setText (p.cancelled ? juce::String ("Cancelled. ")
                                       : juce::String ("Done. ")
                            + juce::String (p.doneCells) + " done, "
                            + juce::String (p.skippedCells) + " skipped, "
                            + juce::String (p.failedCells) + " failed.",
                          juce::dontSendNotification);

    if (! p.cancelled || p.doneCells > 0)
    {
        // Mark this run dir as the project's last run for the analyze step.
        project.data().lastRunDir = runDir
                                        .getRelativePathFrom (project.root())
                                        .toStdString();
        try { project::ProjectIO::save (project); }
        catch (...) { /* non-fatal — log already written to disk */ }
        if (onProjectMutated)
            onProjectMutated();
    }

    pipeline.reset();
    activeOutDir = juce::File{};
    manager.setLiveOutputMuted (false);
    cancelButton.setEnabled (false);
    refreshState();
}

void MeasurePage::cancel()
{
    if (pipeline != nullptr)
    {
        pipeline->cancel();
        log.appendLine (app::utf8 (u8"Cancel requested — finishing in-flight cell."));
        cancelButton.setEnabled (false);
    }
}

}  // namespace vstdelayest::ui::pages
