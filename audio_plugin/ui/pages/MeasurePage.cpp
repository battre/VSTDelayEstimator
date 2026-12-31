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
#include <set>

#include "ArticulationFormIo.h"

#include "../PageCommon.h"
#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../io/YamlIO.h"
#include "../../measure/BatchRunner.h"
#include "../../project/ProjectIO.h"

namespace vstdelayest::ui::pages
{

namespace
{
namespace measure_page_detail
{

juce::File makeUniqueTimestampedRunDir (const juce::File& projectRoot)
{
    const auto stamp = juce::Time::getCurrentTime().toISO8601 (true)
                           .replaceCharacter (':', '-');
    const auto runsDir = projectRoot.getChildFile ("runs");
    auto candidate = runsDir.getChildFile (stamp);
    int suffix = 1;
    while (candidate.exists())
    {
        candidate = runsDir.getChildFile (stamp + "_" + juce::String (suffix));
        ++suffix;
    }
    return candidate;
}

bool isNonEmptyOrFile (const juce::File& target)
{
    if (! target.exists())
        return false;
    if (! target.isDirectory())
        return true;
    return target.getNumberOfChildFiles (juce::File::findFilesAndDirectories) > 0;
}

}  // namespace measure_page_detail
}  // namespace

using common::styleField;

MeasurePage::OutputDirResolution MeasurePage::resolveOutputDirForStart (
    const juce::File& requestedDir,
    const juce::File& projectRoot,
    bool              allowMergeIntoExisting)
{
    OutputDirResolution res;
    if (requestedDir.getFullPathName().trim().isEmpty())
    {
        res.dir = measure_page_detail::makeUniqueTimestampedRunDir (projectRoot);
        return res;
    }

    if (measure_page_detail::isNonEmptyOrFile (requestedDir))
    {
        if (allowMergeIntoExisting && requestedDir.isDirectory())
        {
            res.dir                 = requestedDir;
            res.mergingIntoExisting = true;
            return res;
        }
        res.dir                 = measure_page_detail::makeUniqueTimestampedRunDir (projectRoot);
        res.rotatedFromNonEmpty = true;
        return res;
    }

    res.dir = requestedDir;
    return res;
}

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

    outDirEditor.onTextChange = [this] { mergeIntoBrowsedDir = false; };
    addAndMakeVisible (outDirEditor);

    browseButton.setButtonText (app::utf8 (u8"Browse…"));
    browseButton.onClick = [this] { chooseOutDir(); };
    addAndMakeVisible (browseButton);

    // "New" regenerates a fresh `runs/<current-timestamp>` so the user
    // can spawn a new run dir without typing.  Convenient when the
    // editor still points at the previous (now-finished) run.
    newPathButton.onClick = [this]
    {
        mergeIntoBrowsedDir = false;
        outDirEditor.setText (defaultOutDir().getFullPathName(),
                                juce::dontSendNotification);
    };
    addAndMakeVisible (newPathButton);

    startButton .onClick = [this] { start(); };
    cancelButton.onClick = [this] { cancel(); };
    cancelButton.setEnabled (false);
    addAndMakeVisible (startButton);
    addAndMakeVisible (cancelButton);

    estimateLabel.setColour (juce::Label::textColourId, theme::text());
    estimateLabel.setFont (juce::FontOptions (13.0f));
    estimateLabel.setJustificationType (juce::Justification::centredLeft);
    estimateLabel.setMinimumHorizontalScale (0.75f);
    addAndMakeVisible (estimateLabel);

    viewResultsButton.setButtonText (app::utf8 (u8"View Results →"));
    viewResultsButton.onClick = [this]
    {
        if (onViewResults)
            onViewResults();
    };
    addChildComponent (viewResultsButton);  // shown once a valid run exists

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

    // Auto-analyze toggle: default ON so a completed measurement immediately
    // computes & persists recommendations without requiring a manual Analyze click.
    autoAnalyzeToggle.setColour (juce::ToggleButton::textColourId, theme::textDim());
    autoAnalyzeToggle.setToggleState (true, juce::dontSendNotification);
    addAndMakeVisible (autoAnalyzeToggle);

    // Velocity-zone probing toggle: default ON so Legato runs map discrete
    // velocity-switched speed/portamento zones into <run_dir>/velocity_zones.yaml.
    probeVelocityZonesToggle.setColour (juce::ToggleButton::textColourId, theme::textDim());
    probeVelocityZonesToggle.setToggleState (true, juce::dontSendNotification);
    probeVelocityZonesToggle.setTooltip (
        "Probes 12 velocities on a mid-range note for selected Legato articulations and saves "
        "velocity_zones.yaml in the run folder for HTML report step-charts.");
    addAndMakeVisible (probeVelocityZonesToggle);

    // Overwrite toggle: default OFF so merging into an existing run folder
    // resumes by skipping cells already marked done in manifest.yaml.  Tick to
    // re-measure and overwrite selected articulations in place.
    overwriteCellsToggle.setColour (juce::ToggleButton::textColourId, theme::textDim());
    overwriteCellsToggle.setToggleState (false, juce::dontSendNotification);
    overwriteCellsToggle.setTooltip (
        "Re-measure and overwrite cells that are already marked done in the selected output "
        "folder's manifest.yaml (useful when re-measuring a single articulation into an existing run).");
    addAndMakeVisible (overwriteCellsToggle);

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
    vzCancelFlag.store (true, std::memory_order_release);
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

    auto row3 = bounds.removeFromTop (36);
    startButton      .setBounds (row3.removeFromLeft (96));
    row3.removeFromLeft (8);
    cancelButton     .setBounds (row3.removeFromLeft (90));
    row3.removeFromLeft (12);
    viewResultsButton.setBounds (row3.removeFromRight (134));
    row3.removeFromRight (8);
    estimateLabel    .setBounds (row3);
    bounds.removeFromTop (8);

    auto row4 = bounds.removeFromTop (26);
    muteToggle              .setBounds (row4.removeFromLeft (120));
    row4.removeFromLeft (14);
    autoAnalyzeToggle       .setBounds (row4.removeFromLeft (215));
    row4.removeFromLeft (14);
    probeVelocityZonesToggle.setBounds (row4.removeFromLeft (235));
    row4.removeFromLeft (14);
    overwriteCellsToggle    .setBounds (row4.removeFromLeft (195));
    bounds.removeFromTop (10);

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
        // Parse the YAML so we can show the user-facing `name:` field and
        // exact pre-run cell count + duration estimate.
        try
        {
            const auto art = ArticulationFormIo::load (f);
            if (! art.name.empty())
            {
                r.displayName = juce::String (art.name);
                r.articName   = art.name;
            }
            r.estimate = measure::estimateArticulationRun (
                art, project.data().measurementDefaults);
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
    updateSelectionSummary();

    if (outDirEditor.getText().isEmpty())
        outDirEditor.setText (defaultOutDir().getFullPathName(), juce::dontSendNotification);

    refreshState();
}

int MeasurePage::getEstimatedTotalCells() const
{
    int total = 0;
    for (const auto& r : rows)
        if (r.selected)
            total += r.estimate.totalCells;
    return total;
}

void MeasurePage::updateSelectionSummary()
{
    int    selectedCount = 0;
    int    totalCells    = 0;
    int    warmupCells   = 0;
    int    measuredCells = 0;
    double totalAudioSec = 0.0;
    double totalWallSec  = 0.0;

    for (const auto& r : rows)
    {
        if (! r.selected)
            continue;
        ++selectedCount;
        totalCells    += r.estimate.totalCells;
        warmupCells   += r.estimate.warmupCells;
        measuredCells += r.estimate.measurementCells;
        totalAudioSec += r.estimate.renderedAudioSec;
        totalWallSec  += r.estimate.estimatedWallSec;
    }

    countLabel.setText (juce::String (selectedCount) + " of "
                            + juce::String (static_cast<int> (rows.size()))
                            + " selected",
                          juce::dontSendNotification);

    if (selectedCount == 0)
    {
        estimateLabel.setColour (juce::Label::textColourId, theme::textDim());
        estimateLabel.setText ("Total: 0 cells", juce::dontSendNotification);
        estimateLabel.setTooltip ({});
    }
    else if (totalCells == 0)
    {
        estimateLabel.setColour (juce::Label::textColourId, juce::Colour (0xfff08a75));
        estimateLabel.setText ("Total: 0 cells (check articulation ranges)",
                               juce::dontSendNotification);
        estimateLabel.setTooltip ({});
    }
    else
    {
        estimateLabel.setColour (juce::Label::textColourId, theme::text());
        const auto cellWord = totalCells == 1 ? juce::String (" cell") : juce::String (" cells");
        const auto etaStr   = juce::String (measure::formatDurationEstimate (totalWallSec));
        estimateLabel.setText (
            "Total: " + juce::String (totalCells) + cellWord
                + app::utf8 (u8" · ~") + etaStr + " est.",
            juce::dontSendNotification);
        estimateLabel.setTooltip (
            juce::String (totalCells) + cellWord
                + " (" + juce::String (measuredCells) + " measured, "
                + juce::String (warmupCells) + app::utf8 (u8" warmup) — ~")
                + juce::String (measure::formatDurationEstimate (totalAudioSec))
                + " of audio to render");
    }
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

    const int badgeWidth = 84;
    const int nameX      = boxX + boxSize + 10;
    const int nameWidth  = std::max (0, width - nameX - badgeWidth - 12);

    g.setColour (r.selected ? theme::text() : theme::textDim());
    g.setFont (juce::FontOptions (13.0f));
    g.drawText (r.displayName,
                  juce::Rectangle<int> (nameX, 0, nameWidth, height),
                  juce::Justification::centredLeft, true);

    const auto cellText = juce::String (r.estimate.totalCells)
                              + (r.estimate.totalCells == 1 ? " cell" : " cells");
    g.setColour (r.estimate.totalCells == 0 ? juce::Colour (0xfff08a75) : theme::textDim());
    g.setFont (juce::FontOptions (12.0f));
    g.drawText (cellText,
                  juce::Rectangle<int> (width - badgeWidth - 8, 0, badgeWidth, height),
                  juce::Justification::centredRight, false);
}

void MeasurePage::listBoxItemClicked (int rowNumber, const juce::MouseEvent&)
{
    if (rowNumber < 0 || rowNumber >= static_cast<int> (rows.size()))
        return;
    auto& r = rows[static_cast<std::size_t> (rowNumber)];
    r.selected = ! r.selected;
    articulationsList.repaintRow (rowNumber);
    persistSelection();
    updateSelectionSummary();
    refreshState();
}

void MeasurePage::selectAll (bool on)
{
    for (auto& r : rows) r.selected = on;
    articulationsList.repaint();
    persistSelection();
    updateSelectionSummary();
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

void MeasurePage::refreshState (bool preserveStatus)
{
    const bool havePlugin   = firstLoadedPluginId() != 0;
    const bool haveSelected = std::any_of (rows.begin(), rows.end(),
                                              [] (const Row& r) { return r.selected; });
    startButton.setEnabled (havePlugin && haveSelected && pipeline == nullptr);

    const auto lastRun = project.lastRunDir();
    const bool hasValidLastRun = lastRun.isDirectory()
                                     && lastRun.getChildFile ("manifest.yaml").existsAsFile();
    viewResultsButton.setVisible (hasValidLastRun);
    viewResultsButton.setEnabled (hasValidLastRun && pipeline == nullptr);

    if (preserveStatus)
        return;

    if (! havePlugin)
        statusLabel.setText ("Load a plugin on the Configure step before measuring.",
                              juce::dontSendNotification);
    else if (rows.empty())
        statusLabel.setText (app::utf8 (u8"No articulations yet — create at least one on the Articulations tab."),
                              juce::dontSendNotification);
    else if (! haveSelected)
        statusLabel.setText ("Tick at least one articulation to measure.",
                              juce::dontSendNotification);
    else if (pipeline == nullptr)
        statusLabel.setText ("Ready.", juce::dontSendNotification);
}

juce::File MeasurePage::defaultOutDir() const
{
    return measure_page_detail::makeUniqueTimestampedRunDir (project.root());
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
            {
                safeThis->outDirEditor.setText (dir.getFullPathName(), juce::dontSendNotification);
                safeThis->mergeIntoBrowsedDir = true;
                if (measure_page_detail::isNonEmptyOrFile (dir))
                {
                    safeThis->statusLabel.setText (
                        app::utf8 (u8"Selected existing folder — Start will merge/append into it (click New for a fresh run)."),
                        juce::dontSendNotification);
                }
            }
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

    auto arts = resolveSelectedArticulations();
    if (arts.empty())
    {
        statusLabel.setText (app::utf8 (u8"Nothing to measure — pick at least one articulation."),
                              juce::dontSendNotification);
        return;
    }

    const bool forceOverwrite = overwriteCellsToggle.getToggleState();
    const auto outDirText = outDirEditor.getText().trim();
    const auto resolvedOut = resolveOutputDirForStart (
        outDirText.isEmpty() ? juce::File{} : juce::File (outDirText),
        project.root(),
        mergeIntoBrowsedDir || forceOverwrite);
    const juce::File outDir = resolvedOut.dir;
    outDirEditor.setText (outDir.getFullPathName(), juce::dontSendNotification);
    activeOutDir = outDir;
    mergeIntoBrowsedDir = false;

    const auto pluginId   = firstLoadedPluginId();
    measure::Pipeline::Settings s;
    s.outDir              = outDir;
    s.articulations       = arts;
    s.measurementDefaults = project.data().measurementDefaults;
    s.pluginId            = pluginId;
    s.sampleRate          = static_cast<int> (manager.getCurrentSampleRate());
    s.blockSize           = manager.getCurrentBlockSize();
    s.force               = forceOverwrite;
    if (auto* d = manager.getPluginData (s.pluginId))
    {
        s.pluginName    = d->name.toStdString();
        s.pluginVersion = d->description.version.toStdString();
        s.pluginPath    = d->description.fileOrIdentifier.toStdString();
    }

    log.clear();
    if (resolvedOut.rotatedFromNonEmpty)
    {
        log.appendLine (app::utf8 (u8"Previous output folder is non-empty — created fresh run folder: ")
                        + outDir.getFullPathName());
    }
    else if (resolvedOut.mergingIntoExisting)
    {
        log.appendLine (app::utf8 (u8"Merging into existing run folder: ")
                        + outDir.getFullPathName()
                        + (forceOverwrite ? " (overwriting existing cells)"
                                          : " (completed cells will be skipped)"));
    }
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
            line += app::utf8 (u8" — note grid=") + juce::String (noteCount)
                     + ", velocities=" + juce::String (static_cast<int> (vels.size()));
            if (a.type == schemas::ArticulationType::Legato
                || a.type == schemas::ArticulationType::Trill)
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
        log.appendLine (app::utf8 (u8"  (no cells overall — nothing to render)"));

    startButton      .setEnabled (false);
    cancelButton     .setEnabled (true);
    viewResultsButton.setEnabled (false);
    statusLabel.setText (app::utf8 (u8"Running… ")
                            + juce::String (pipeline->cells().size()) + " cells",
                          juce::dontSendNotification);
    progressValue    = 0.0;
    runStartTimeMs   = juce::Time::getMillisecondCounterHiRes();
    ewmaSecPerWeight = 0.0;
    etaMeasuredCells = 0;
    lastActiveCount  = 0;

    // Precompute per-cell relative work weights + suffix sums so the live ETA
    // stays accurate when a run mixes fast Short/warmup cells with slower
    // Sustain and Legato cells.
    std::unordered_map<std::string, schemas::ArticulationType> artTypeByName;
    for (const auto& a : arts)
        artTypeByName.emplace (a.name, a.type);

    const auto& plannedCells = pipeline->cells();
    cellWorkWeights.resize (plannedCells.size(), 1.0);
    for (std::size_t i = 0; i < plannedCells.size(); ++i)
    {
        const auto& c = plannedCells[i];
        double w = 1.0;
        if (const auto it = artTypeByName.find (c.articulationName); it != artTypeByName.end())
        {
            switch (it->second)
            {
                case schemas::ArticulationType::Short:   w = 1.0; break;
                case schemas::ArticulationType::Legato:  w = 4.5; break;
                case schemas::ArticulationType::Sustain:
                case schemas::ArticulationType::Trill:
                case schemas::ArticulationType::FromPrefix:
                default:                                 w = 2.5; break;
            }
        }
        if (c.isWarmup)
            w *= 0.25;
        cellWorkWeights[i] = w;
    }

    remainingWorkAfter.assign (plannedCells.size() + 1, 0.0);
    for (std::size_t i = plannedCells.size(); i-- > 0;)
        remainingWorkAfter[i] = remainingWorkAfter[i + 1] + cellWorkWeights[i];

    activePluginId = pluginId;
    vzCancelFlag.store (false, std::memory_order_release);
    pendingVzArticulations.clear();
    pendingVzCursor = 0;
    collectedVzProfiles.clear();
    if (probeVelocityZonesToggle.getToggleState())
    {
        for (const auto& a : arts)
            if (a.type == schemas::ArticulationType::Legato)
                pendingVzArticulations.push_back (a);
    }

    if (muteToggle.getToggleState())
        manager.setLiveOutputMuted (true);

    if (! pendingVzArticulations.empty())
        scheduleNextVelocityZoneProbe();
    else
        scheduleNextStep();
}

void MeasurePage::scheduleNextVelocityZoneProbe()
{
    if (pipeline == nullptr)
        return;

    if (vzCancelFlag.load (std::memory_order_acquire))
    {
        pipeline->cancel();
        onRunFinished();
        return;
    }

    if (pendingVzCursor >= pendingVzArticulations.size())
    {
        if (! collectedVzProfiles.empty())
        {
            try
            {
                activeOutDir.createDirectory();
                measure::saveVelocityZonesFile (
                    activeOutDir.getChildFile ("velocity_zones.yaml"), collectedVzProfiles);
                log.appendLine ("Saved velocity_zones.yaml ("
                                + juce::String (static_cast<int> (collectedVzProfiles.size()))
                                + " profile"
                                + (collectedVzProfiles.size() == 1 ? "" : "s") + ").");
            }
            catch (const std::exception& e)
            {
                log.appendLine (juce::String ("Velocity-zone save warning: ") + e.what());
            }
        }
        statusLabel.setText (app::utf8 (u8"Running… ")
                                + juce::String (pipeline->cells().size()) + " cells",
                             juce::dontSendNotification);
        scheduleNextStep();
        return;
    }

    const auto& art = pendingVzArticulations[pendingVzCursor];
    statusLabel.setText (
        app::utf8 (u8"Probing velocity zones for ")
            + juce::String::fromUTF8 (art.name.c_str()) + app::utf8 (u8"…"),
        juce::dontSendNotification);

    juce::MessageManager::callAsync (
        [safeThis = juce::Component::SafePointer<MeasurePage> (this)]
        {
            if (safeThis == nullptr || safeThis->pipeline == nullptr)
                return;

            if (safeThis->vzCancelFlag.load (std::memory_order_acquire))
            {
                safeThis->pipeline->cancel();
                safeThis->onRunFinished();
                return;
            }

            const auto& curArt = safeThis->pendingVzArticulations[safeThis->pendingVzCursor];
            try
            {
                measure::VelocityZoneProber::Options vzOpts;
                vzOpts.sampleRate = static_cast<int> (safeThis->manager.getCurrentSampleRate());
                vzOpts.blockSize  = std::max (64, safeThis->manager.getCurrentBlockSize());
                vzOpts.repetitionsPerVelocity =
                    (curArt.roundRobin.has_value() && curArt.roundRobin->count >= 2)
                        ? std::min (curArt.roundRobin->count, 3)
                        : 1;
                vzOpts.cancelFlag = &safeThis->vzCancelFlag;

                auto prof = measure::VelocityZoneProber::probe (
                    safeThis->manager, safeThis->activePluginId, curArt, vzOpts);

                if (safeThis->vzCancelFlag.load (std::memory_order_acquire))
                {
                    safeThis->pipeline->cancel();
                    safeThis->onRunFinished();
                    return;
                }

                if (! prof.zones.empty())
                {
                    juce::StringArray zParts;
                    for (const auto& z : prof.zones)
                    {
                        zParts.add (juce::String (z.minVelocity) + "-" + juce::String (z.maxVelocity)
                                    + " (~" + juce::String (std::lround (z.medianDelayMs)) + " ms)");
                    }
                    safeThis->log.appendLine (
                        "Velocity zones [" + juce::String::fromUTF8 (curArt.name.c_str()) + "]: "
                        + zParts.joinIntoString (", "));
                }
                else
                {
                    safeThis->log.appendLine (
                        "Velocity zones [" + juce::String::fromUTF8 (curArt.name.c_str())
                        + "]: no valid points detected");
                }

                if (! prof.points.empty() || ! prof.zones.empty())
                    safeThis->collectedVzProfiles.push_back (std::move (prof));
            }
            catch (const std::exception& e)
            {
                safeThis->log.appendLine (
                    "Velocity-zone probe warning ["
                    + juce::String::fromUTF8 (curArt.name.c_str()) + "]: " + e.what());
            }

            ++safeThis->pendingVzCursor;
            safeThis->scheduleNextVelocityZoneProbe();
        });
}

void MeasurePage::scheduleNextStep()
{
    juce::MessageManager::callAsync (
        [safeThis = juce::Component::SafePointer<MeasurePage> (this)]
        {
            if (safeThis == nullptr || safeThis->pipeline == nullptr)
                return;

            const double stepStartMs = juce::Time::getMillisecondCounterHiRes();
            const bool more = safeThis->pipeline->stepOneCell();
            const double stepDurSec = std::clamp (
                (juce::Time::getMillisecondCounterHiRes() - stepStartMs) / 1'000.0,
                0.0005, 30.0);

            const auto p = safeThis->pipeline->snapshotProgress();
            const auto totalProcessed = p.doneCells + p.failedCells + p.skippedCells + p.prunedCells;
            const auto total          = juce::jmax (1, p.totalCells);
            safeThis->progressValue   = static_cast<double> (totalProcessed) / total;

            // Update work-weighted EWMA rate only on cells that were actually
            // rendered (not resumed/skipped cells, which take ~0 ms).
            const int activeCount = p.doneCells + p.failedCells;
            if (activeCount > safeThis->lastActiveCount && totalProcessed > 0)
            {
                const auto idx = static_cast<std::size_t> (totalProcessed - 1);
                const double w = (idx < safeThis->cellWorkWeights.size())
                                     ? safeThis->cellWorkWeights[idx]
                                     : 1.0;
                const double sampleSecPerW = stepDurSec / std::max (0.1, w);
                if (safeThis->etaMeasuredCells == 0)
                    safeThis->ewmaSecPerWeight = sampleSecPerW;
                else
                    safeThis->ewmaSecPerWeight = 0.05 * sampleSecPerW
                                                 + 0.95 * safeThis->ewmaSecPerWeight;
                ++safeThis->etaMeasuredCells;
                safeThis->lastActiveCount = activeCount;
            }

            juce::String progressText = juce::String (totalProcessed) + " / "
                + juce::String (p.totalCells) + " cells  "
                + "(done=" + juce::String (p.doneCells)
                + " skipped=" + juce::String (p.skippedCells)
                + (p.prunedCells > 0 ? (" pruned=" + juce::String (p.prunedCells)) : juce::String())
                + " failed=" + juce::String (p.failedCells) + ")";

            if (more && totalProcessed > 0 && totalProcessed < p.totalCells
                && safeThis->etaMeasuredCells >= 3
                && safeThis->ewmaSecPerWeight > 0.0)
            {
                const auto remIdx = static_cast<std::size_t> (totalProcessed);
                const double remWork = (remIdx < safeThis->remainingWorkAfter.size())
                                           ? safeThis->remainingWorkAfter[remIdx]
                                           : static_cast<double> (p.totalCells - totalProcessed);
                const double remainingSec = safeThis->ewmaSecPerWeight * remWork;
                progressText += app::utf8 (u8"  ·  ~")
                                + juce::String (measure::formatDurationEstimate (remainingSec))
                                + " left";
            }

            safeThis->progressLabel.setText (progressText, juce::dontSendNotification);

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
    const double elapsedSec = std::max (
        0.0, (juce::Time::getMillisecondCounterHiRes() - runStartTimeMs) / 1000.0);
    const auto elapsedStr = juce::String (measure::formatDurationEstimate (elapsedSec));
    log.appendLine ((p.cancelled ? juce::String ("Cancelled") : juce::String ("Finished"))
                    + " in " + elapsedStr + ".");

    if (! p.cancelled || p.doneCells > 0)
    {
        // Mark this run dir as the project's last run for the analyze step.
        project.data().lastRunDir = runDir
                                        .getRelativePathFrom (project.root())
                                        .toStdString();
        try { project::ProjectIO::save (project); }
        catch (...) { /* non-fatal — log already written to disk */ }
    }

    bool analyzedOk = false;
    if (! p.cancelled && p.doneCells > 0 && autoAnalyzeToggle.getToggleState())
    {
        log.appendLine (app::utf8 (u8"Auto-analyzing completed run…"));
        try
        {
            const auto results = measure::analyzeRunForProject (project, runDir);
            analyzedOk = true;
            log.appendLine ("Auto-analysis complete:");
            for (const auto& ar : results)
            {
                if (ar.nCells > 0)
                {
                    log.appendLine ("  - " + juce::String (ar.name) + ": "
                                    + juce::String (ar.recommendedDelayMs) + " ms ("
                                    + juce::String (ar.nCells) + " cells)");
                }
                else
                {
                    log.appendLine ("  - " + juce::String (ar.name) + ": no valid cells");
                }
            }
        }
        catch (const std::exception& e)
        {
            log.appendLine ("Auto-analysis failed: " + juce::String (e.what()));
        }
    }

    if (! p.cancelled || p.doneCells > 0)
    {
        if (onProjectMutated)
            onProjectMutated();
    }

    statusLabel.setText (
        (p.cancelled ? juce::String ("Cancelled. ") : juce::String ("Done. "))
            + juce::String (p.doneCells) + " done, "
            + juce::String (p.skippedCells) + " skipped, "
            + (p.prunedCells > 0 ? (juce::String (p.prunedCells) + " pruned, ") : juce::String())
            + juce::String (p.failedCells) + " failed"
            + (analyzedOk ? app::utf8 (u8" — analyzed.") : juce::String (".")),
        juce::dontSendNotification);

    pipeline.reset();
    activeOutDir = juce::File{};
    manager.setLiveOutputMuted (false);
    cancelButton.setEnabled (false);
    refreshState (/*preserveStatus*/ true);
}

void MeasurePage::cancel()
{
    vzCancelFlag.store (true, std::memory_order_release);
    if (pipeline != nullptr)
    {
        pipeline->cancel();
        log.appendLine (app::utf8 (u8"Cancel requested — finishing in-flight step."));
        cancelButton.setEnabled (false);
    }
}

}  // namespace vstdelayest::ui::pages
