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
#include "BatchQueueDialog.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "../../analysis/HtmlReport.h"
#include "../../analysis/MasterReport.h"
#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../project/ProjectIO.h"
#include "../../schemas/BatchPlan.h"
#include "../../schemas/InstrumentSummary.h"

namespace vstdelayest::ui::widgets
{

namespace
{
namespace batch_dialog_detail
{
constexpr int kColIndex   = 1;
constexpr int kColProject = 2;
constexpr int kColPath    = 3;
constexpr int kColStatus  = 4;

juce::File findCommonParentDirectory (const std::vector<juce::File>& dirs)
{
    if (dirs.empty())
        return {};

    juce::File common = dirs.front().getParentDirectory();
    if (! common.isDirectory())
        return {};

    for (std::size_t i = 1; i < dirs.size(); ++i)
    {
        const auto parent = dirs[i].getParentDirectory();
        while (common.isDirectory() && parent != common && ! parent.isAChildOf (common))
        {
            const auto up = common.getParentDirectory();
            if (up == common)
                return dirs.front().getParentDirectory();
            common = up;
        }
    }
    return common.isDirectory() ? common : dirs.front().getParentDirectory();
}

void ensureLatestSummaryForBatchResult (const measure::BatchProjectResult& p)
{
    if (p.status != measure::BatchProjectStatus::Done
        && p.status != measure::BatchProjectStatus::Failed)
        return;

    if (! p.projectDir.isDirectory())
        return;

    auto toProjectRelative = [&p] (const juce::File& target) -> std::string
    {
        if (target == p.projectDir)
            return ".";
        if (target.isAChildOf (p.projectDir))
            return target.getRelativePathFrom (p.projectDir).replaceCharacter ('\\', '/').toStdString();
        return target.getFullPathName().toStdString();
    };

    const auto relRunDir = p.runDir.getFullPathName().isNotEmpty()
                               ? toProjectRelative (p.runDir)
                               : std::string {};
    const auto latestFile = p.projectDir.getChildFile ("latest_summary.yaml");
    if (latestFile.existsAsFile() && ! relRunDir.empty())
    {
        try
        {
            const auto existing = schemas::loadInstrumentSummary (latestFile);
            if (existing.runDir == relRunDir
                || existing.runDir == p.runDir.getFullPathName().toStdString())
                return;
        }
        catch (...) {}
    }

    schemas::InstrumentSummary summary;
    summary.id           = p.projectDir.getFileName().toStdString();
    summary.instrument   = p.projectName.empty() ? summary.id : p.projectName;
    summary.status       = (p.status == measure::BatchProjectStatus::Done)
                               ? schemas::BatchItemStatus::Done
                               : schemas::BatchItemStatus::Failed;
    summary.runDir       = relRunDir;
    summary.completedUtc = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
    summary.error        = p.errorMessage;

    if (p.runDir.isDirectory())
    {
        const auto reportHtml = p.runDir.getChildFile ("report.html");
        if (! reportHtml.existsAsFile()
            && p.status == measure::BatchProjectStatus::Done
            && p.projectDir.getChildFile ("project.yaml").existsAsFile()
            && p.runDir.getChildFile ("manifest.yaml").existsAsFile())
        {
            try
            {
                const auto proj = project::ProjectIO::load (p.projectDir);
                (void) analysis::writeHtmlReport (proj, p.runDir, reportHtml);
            }
            catch (...)
            {
                // Best-effort detailed report generation.
            }
        }
        if (reportHtml.existsAsFile())
            summary.reportHtml = toProjectRelative (reportHtml);
    }

    summary.articulations.reserve (p.articulations.size());
    for (const auto& a : p.articulations)
    {
        schemas::ArticulationSummary as;
        as.name                    = a.name;
        as.type                    = a.type;
        as.recommendedTrackDelayMs = a.recommendedDelayMs;
        as.medianMs                = static_cast<double> (std::abs (a.recommendedDelayMs));
        as.nValid                  = a.nCells;
        as.nTotal                  = a.nCells;
        summary.articulations.push_back (std::move (as));
    }

    try
    {
        schemas::saveInstrumentSummary (latestFile, summary);
    }
    catch (...)
    {
        // Best-effort summary write.
    }
}
}
}

BatchQueueDialog::BatchQueueDialog (hosting::HostedPluginManager&  m,
                                    const std::vector<juce::File>& recentProjects,
                                    const std::vector<juce::File>& initialQueue)
    : recents (recentProjects), runner (m)
{
    introLabel.setColour (juce::Label::textColourId, theme::textDim());
    introLabel.setFont (juce::FontOptions (13.0f));
    introLabel.setJustificationType (juce::Justification::centredLeft);
    introLabel.setText (
        "Queue multiple projects to measure and analyze sequentially unattended, "
        "then export one combined section-wide CSV + Markdown delay sheet.",
        juce::dontSendNotification);
    addAndMakeVisible (introLabel);

    addRecentLabel.setColour (juce::Label::textColourId, theme::text());
    addRecentLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    addRecentLabel.setText ("Recent", juce::dontSendNotification);
    addAndMakeVisible (addRecentLabel);

    recentCombo.setTextWhenNothingSelected (app::utf8 (u8"Pick a recent project…"));
    int itemId = 1;
    for (const auto& f : recents)
        recentCombo.addItem (f.getFileName() + "  (" + f.getParentDirectory().getFullPathName() + ")",
                             itemId++);
    if (recentCombo.getNumItems() > 0)
        recentCombo.setSelectedId (1, juce::dontSendNotification);
    addAndMakeVisible (recentCombo);

    addRecentButton.onClick = [this] { addSelectedRecent(); };
    addAndMakeVisible (addRecentButton);

    browseProjectButton.setButtonText (app::utf8 (u8"Browse Project…"));
    browseProjectButton.onClick = [this] { browseAddProject(); };
    addAndMakeVisible (browseProjectButton);

    moveUpButton  .onClick = [this] { moveSelected (-1); };
    moveDownButton.onClick = [this] { moveSelected (+1); };
    removeButton  .onClick = [this] { removeSelected();  };
    clearButton   .onClick = [this] { clearQueue();      };
    addAndMakeVisible (moveUpButton);
    addAndMakeVisible (moveDownButton);
    addAndMakeVisible (removeButton);
    addAndMakeVisible (clearButton);

    auto& header = queueTable.getHeader();
    header.addColumn ("#",       batch_dialog_detail::kColIndex,    36);
    header.addColumn ("Project", batch_dialog_detail::kColProject, 160);
    header.addColumn ("Folder",  batch_dialog_detail::kColPath,    260);
    header.addColumn ("Status",  batch_dialog_detail::kColStatus,  200);
    queueTable.setColour (juce::ListBox::backgroundColourId, theme::surface());
    queueTable.setHeaderHeight (24);
    queueTable.setRowHeight (24);
    addAndMakeVisible (queueTable);

    exportDirLabel.setColour (juce::Label::textColourId, theme::text());
    exportDirLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    exportDirLabel.setText ("Export folder", juce::dontSendNotification);
    addAndMakeVisible (exportDirLabel);

    exportDirEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
    exportDirEditor.setColour (juce::TextEditor::textColourId,       theme::text());
    exportDirEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
    exportDirEditor.setText (
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getFullPathName(),
        juce::dontSendNotification);
    exportDirEditor.onTextChange = [this] { exportDirCustomized = true; };
    addAndMakeVisible (exportDirEditor);

    browseExportButton.setButtonText (app::utf8 (u8"Browse…"));
    browseExportButton.onClick = [this] { browseExportDir(); };
    addAndMakeVisible (browseExportButton);

    progressBar.setColour (juce::ProgressBar::backgroundColourId, theme::surface());
    progressBar.setColour (juce::ProgressBar::foregroundColourId, theme::accent());
    addAndMakeVisible (progressBar);

    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setFont (juce::FontOptions (12.0f));
    statusLabel.setText ("Add one or more projects to begin.", juce::dontSendNotification);
    addAndMakeVisible (statusLabel);

    addAndMakeVisible (logView);

    openReportButton.onClick = [this] { openMasterReport(); };
    openReportButton.setEnabled (false);
    addAndMakeVisible (openReportButton);

    startButton .onClick = [this] { startBatch();  };
    cancelButton.onClick = [this] { cancelBatch(); };
    closeButton .onClick = [this] { closeModal();  };
    addAndMakeVisible (startButton);
    addAndMakeVisible (cancelButton);
    addAndMakeVisible (closeButton);

    juce::Component::SafePointer<BatchQueueDialog> safeSelf (this);
    runner.onProjectUpdated = [safeSelf] (std::size_t idx, const measure::BatchProjectResult& res)
    {
        if (safeSelf == nullptr || idx >= safeSelf->rows.size())
            return;
        auto& row = safeSelf->rows[idx];
        if (! res.projectName.empty())
            row.name = juce::String (res.projectName);
        row.status     = res.status;
        row.doneCells  = res.doneCells + res.failedCells + res.skippedCells + res.prunedCells;
        row.totalCells = res.totalCells;
        row.artCount   = static_cast<int> (res.articulations.size());
        row.error      = juce::String (res.errorMessage);
        safeSelf->queueTable.repaintRow (static_cast<int> (idx));
        safeSelf->updateOverallProgress();
    };

    runner.onLog = [safeSelf] (const juce::String& line)
    {
        if (safeSelf != nullptr)
            safeSelf->logView.appendLine (line);
    };

    runner.onFinished = [safeSelf] (const measure::BatchSummary& sum)
    {
        if (safeSelf == nullptr)
            return;
        safeSelf->progressValue = sum.cancelled ? safeSelf->progressValue : 1.0;

        int doneCount   = 0;
        int failedCount = 0;
        for (const auto& p : sum.projects)
        {
            if (p.status == measure::BatchProjectStatus::Done)        ++doneCount;
            else if (p.status == measure::BatchProjectStatus::Failed) ++failedCount;
        }

        juce::String msg = (sum.cancelled ? "Cancelled" : "Finished")
                           + juce::String (": ") + juce::String (doneCount) + " done, "
                           + juce::String (failedCount) + " failed.";
        if (! sum.exportError.empty())
        {
            msg += " Export error: " + juce::String (sum.exportError);
        }
        else if (sum.csvFile.existsAsFile() || sum.markdownFile.existsAsFile())
        {
            msg += " Exported to " + sum.csvFile.getParentDirectory().getFullPathName()
                   + " (batch_delay_sheet.csv / .md)";
        }
        if (doneCount + failedCount > 0 && ! sum.projects.empty())
        {
            std::vector<juce::File> projDirs;
            projDirs.reserve (sum.projects.size());
            for (const auto& p : sum.projects)
            {
                batch_dialog_detail::ensureLatestSummaryForBatchResult (p);
                if (p.projectDir.getFullPathName().isNotEmpty())
                    projDirs.push_back (p.projectDir);
            }

            if (! projDirs.empty())
            {
                const auto reportDir  = batch_dialog_detail::findCommonParentDirectory (projDirs);
                const auto reportFile = reportDir.getChildFile ("master_report.html");
                const auto planFile   = reportDir.getChildFile ("batch_plan.yaml");

                // If a batch_plan.yaml lives in reportDir, sync the statuses of the
                // projects we just ran and build master_report.html from the full plan
                // so previously measured instruments are never dropped from the report.
                analysis::MasterReportData reportData;
                if (planFile.existsAsFile())
                {
                    try
                    {
                        auto plan = schemas::loadBatchPlan (planFile);
                        const auto planDir = planFile.getParentDirectory();
                        const auto rootDir = plan.outputRoot.empty()
                                                 ? planDir
                                                 : (juce::File::isAbsolutePath (juce::String (plan.outputRoot))
                                                        ? juce::File (juce::String (plan.outputRoot))
                                                        : planDir.getChildFile (juce::String (plan.outputRoot)));
                        bool planChanged = false;
                        for (auto& inst : plan.instruments)
                        {
                            if (inst.projectDir.empty())
                                continue;
                            const auto instDir = juce::File::isAbsolutePath (juce::String (inst.projectDir))
                                                     ? juce::File (juce::String (inst.projectDir))
                                                     : rootDir.getChildFile (juce::String (inst.projectDir));
                            for (const auto& p : sum.projects)
                            {
                                if (p.projectDir != instDir)
                                    continue;
                                if (p.status == measure::BatchProjectStatus::Done)
                                {
                                    inst.status = schemas::BatchItemStatus::Done;
                                    inst.lastError.clear();
                                    if (p.runDir.getFullPathName().isNotEmpty())
                                    {
                                        inst.lastRunDir = p.runDir.isAChildOf (instDir)
                                                              ? p.runDir.getRelativePathFrom (instDir)
                                                                    .replaceCharacter ('\\', '/')
                                                                    .toStdString()
                                                              : p.runDir.getFullPathName().toStdString();
                                    }
                                    inst.lastUpdatedUtc = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
                                    planChanged = true;
                                }
                                else if (p.status == measure::BatchProjectStatus::Failed)
                                {
                                    inst.status = schemas::BatchItemStatus::Failed;
                                    inst.lastError = p.errorMessage;
                                    inst.lastUpdatedUtc = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
                                    planChanged = true;
                                }
                            }
                        }
                        if (planChanged)
                            schemas::saveBatchPlan (planFile, plan);
                    }
                    catch (...)
                    {
                        // Best-effort sync; still load master report from plan below.
                    }

                    reportData = analysis::loadMasterReportFromBatchPlan (planFile);
                }
                else
                {
                    reportData = analysis::loadMasterReportFromProjectDirs (
                        projDirs, "Batch Measurement Report");
                }

                const auto reportRes = analysis::writeMasterReport (reportData, reportFile);
                if (reportRes.ok)
                {
                    safeSelf->masterReportFile = reportFile;
                    safeSelf->logView.appendLine (
                        "Generated master report: " + reportFile.getFullPathName()
                        + " (" + juce::String (reportData.flaggedInstruments)
                        + " instrument(s) need attention)");
                }
                else
                {
                    safeSelf->logView.appendLine (
                        "Master report failed: " + reportRes.errorMessage);
                }
            }
        }

        safeSelf->statusLabel.setText (msg, juce::dontSendNotification);
        safeSelf->refreshControls();
    };

    for (const auto& dir : initialQueue)
        addProjectDir (dir);

    refreshControls();
    setSize (720, 560);
}

BatchQueueDialog::~BatchQueueDialog()
{
    if (runner.isRunning())
        runner.cancel();
}

void BatchQueueDialog::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void BatchQueueDialog::resized()
{
    auto b = getLocalBounds().reduced (16);

    introLabel.setBounds (b.removeFromTop (36));
    b.removeFromTop (8);

    // Add project row
    auto addRow = b.removeFromTop (28);
    addRecentLabel     .setBounds (addRow.removeFromLeft (56));
    browseProjectButton.setBounds (addRow.removeFromRight (136));
    addRow.removeFromRight (8);
    addRecentButton    .setBounds (addRow.removeFromRight (64));
    addRow.removeFromRight (8);
    recentCombo        .setBounds (addRow);
    b.removeFromTop (8);

    // Queue toolbar row
    auto toolRow = b.removeFromTop (26);
    moveUpButton  .setBounds (toolRow.removeFromLeft (64));
    toolRow.removeFromLeft (6);
    moveDownButton.setBounds (toolRow.removeFromLeft (64));
    toolRow.removeFromLeft (6);
    removeButton  .setBounds (toolRow.removeFromLeft (72));
    toolRow.removeFromLeft (6);
    clearButton   .setBounds (toolRow.removeFromLeft (64));
    b.removeFromTop (6);

    // Bottom action row
    auto bottomRow = b.removeFromBottom (34);
    openReportButton.setBounds (bottomRow.removeFromLeft (154));
    closeButton .setBounds (bottomRow.removeFromRight (92));
    bottomRow.removeFromRight (8);
    cancelButton.setBounds (bottomRow.removeFromRight (92));
    bottomRow.removeFromRight (8);
    startButton .setBounds (bottomRow.removeFromRight (116));
    b.removeFromBottom (10);

    // Log view
    logView.setBounds (b.removeFromBottom (110));
    b.removeFromBottom (8);

    // Progress + status
    statusLabel.setBounds (b.removeFromBottom (22));
    b.removeFromBottom (4);
    progressBar.setBounds (b.removeFromBottom (18));
    b.removeFromBottom (10);

    // Export folder row
    auto expRow = b.removeFromBottom (28);
    exportDirLabel    .setBounds (expRow.removeFromLeft (96));
    browseExportButton.setBounds (expRow.removeFromRight (92));
    expRow.removeFromRight (8);
    exportDirEditor   .setBounds (expRow);
    b.removeFromBottom (10);

    // Queue table takes the remaining space
    queueTable.setBounds (b);
}

// ── TableListBoxModel ────────────────────────────────────────────────────────

int BatchQueueDialog::getNumRows()
{
    return static_cast<int> (rows.size());
}

void BatchQueueDialog::paintRowBackground (juce::Graphics& g, int /*row*/,
                                           int w, int h, bool selected)
{
    g.fillAll (selected ? theme::accent().withAlpha (0.18f) : theme::surface());
    g.setColour (theme::border());
    g.fillRect (0, h - 1, w, 1);
}

void BatchQueueDialog::paintCell (juce::Graphics& g, int row, int columnId,
                                  int width, int height, bool /*selected*/)
{
    if (row < 0 || row >= static_cast<int> (rows.size()))
        return;

    const auto& r = rows[static_cast<std::size_t> (row)];
    g.setFont (juce::FontOptions (12.5f));

    juce::String text;
    auto colour = theme::text();

    switch (columnId)
    {
        case batch_dialog_detail::kColIndex:
            text   = juce::String (row + 1);
            colour = theme::textDim();
            break;
        case batch_dialog_detail::kColProject:
            text = r.name;
            break;
        case batch_dialog_detail::kColPath:
            text   = r.dir.getFullPathName();
            colour = theme::textDim();
            break;
        case batch_dialog_detail::kColStatus:
            text = formatRowStatus (r);
            if (r.status == measure::BatchProjectStatus::Failed)
                colour = juce::Colour (0xfff08a75);
            else if (r.status == measure::BatchProjectStatus::Done)
                colour = juce::Colour (0xff7cd49c);
            else if (r.status == measure::BatchProjectStatus::Measuring
                     || r.status == measure::BatchProjectStatus::Analyzing
                     || r.status == measure::BatchProjectStatus::Loading)
                colour = theme::accent();
            else
                colour = theme::textDim();
            break;
        default:
            break;
    }

    g.setColour (colour);
    g.drawText (text, 6, 0, width - 12, height, juce::Justification::centredLeft, true);
}

void BatchQueueDialog::selectedRowsChanged (int /*lastRowSelected*/)
{
    refreshControls();
}

// ── Actions ──────────────────────────────────────────────────────────────────

void BatchQueueDialog::addProjectDir (const juce::File& dir)
{
    if (! dir.isDirectory())
        return;

    if (! dir.getChildFile ("project.yaml").existsAsFile())
    {
        statusLabel.setText ("Not a project directory (missing project.yaml): "
                             + dir.getFullPathName(),
                             juce::dontSendNotification);
        return;
    }

    const auto full = dir.getFullPathName();
    for (const auto& existing : rows)
    {
        if (existing.dir.getFullPathName() == full)
        {
            statusLabel.setText ("Project is already in the queue: " + dir.getFileName(),
                                 juce::dontSendNotification);
            return;
        }
    }

    QueueRow r;
    r.dir  = dir;
    r.name = dir.getFileName();
    rows.push_back (std::move (r));

    if (! exportDirCustomized && rows.size() == 1)
    {
        const auto parent = dir.getParentDirectory();
        if (parent.isDirectory())
            exportDirEditor.setText (parent.getFullPathName(), juce::dontSendNotification);
    }

    queueTable.updateContent();
    queueTable.repaint();
    statusLabel.setText (juce::String (static_cast<int> (rows.size()))
                         + " project(s) queued.",
                         juce::dontSendNotification);
    refreshControls();
}

void BatchQueueDialog::addSelectedRecent()
{
    const int idx = recentCombo.getSelectedItemIndex();
    if (idx < 0 || idx >= static_cast<int> (recents.size()))
        return;
    addProjectDir (recents[static_cast<std::size_t> (idx)]);
}

void BatchQueueDialog::browseAddProject()
{
    const auto startDir = rows.empty()
                              ? juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                              : rows.back().dir.getParentDirectory();

    fileChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Select a project directory to add to the batch…"),
        startDir.isDirectory()
            ? startDir
            : juce::File::getSpecialLocation (juce::File::userHomeDirectory),
        "*");

    juce::Component::SafePointer<BatchQueueDialog> safeSelf (this);
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeSelf] (const juce::FileChooser& fc)
        {
            if (safeSelf == nullptr)
                return;
            const auto chosen = fc.getResult();
            if (chosen.isDirectory())
                safeSelf->addProjectDir (chosen);
        });
}

void BatchQueueDialog::moveSelected (int delta)
{
    if (runner.isRunning())
        return;
    const int row = queueTable.getSelectedRow();
    const int target = row + delta;
    if (row < 0 || target < 0 || target >= static_cast<int> (rows.size()))
        return;

    std::swap (rows[static_cast<std::size_t> (row)],
               rows[static_cast<std::size_t> (target)]);
    queueTable.updateContent();
    queueTable.selectRow (target);
    queueTable.repaint();
    refreshControls();
}

void BatchQueueDialog::removeSelected()
{
    if (runner.isRunning())
        return;
    const int row = queueTable.getSelectedRow();
    if (row < 0 || row >= static_cast<int> (rows.size()))
        return;

    rows.erase (rows.begin() + row);
    queueTable.updateContent();
    if (! rows.empty())
        queueTable.selectRow (std::min (row, static_cast<int> (rows.size()) - 1));
    queueTable.repaint();
    refreshControls();
}

void BatchQueueDialog::clearQueue()
{
    if (runner.isRunning())
        return;
    rows.clear();
    queueTable.updateContent();
    queueTable.repaint();
    progressValue = 0.0;
    statusLabel.setText ("Queue cleared.", juce::dontSendNotification);
    refreshControls();
}

void BatchQueueDialog::browseExportDir()
{
    auto startDir = juce::File (exportDirEditor.getText().trim());
    if (! startDir.isDirectory())
        startDir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);

    fileChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Choose export folder for combined delay sheet…"),
        startDir,
        "*");

    juce::Component::SafePointer<BatchQueueDialog> safeSelf (this);
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeSelf] (const juce::FileChooser& fc)
        {
            if (safeSelf == nullptr)
                return;
            const auto chosen = fc.getResult();
            if (chosen.isDirectory())
            {
                safeSelf->exportDirCustomized = true;
                safeSelf->exportDirEditor.setText (chosen.getFullPathName(),
                                                   juce::dontSendNotification);
            }
        });
}

void BatchQueueDialog::startBatch()
{
    if (runner.isRunning() || rows.empty())
        return;

    measure::BatchOptions opts;
    opts.projectDirs.reserve (rows.size());
    for (auto& r : rows)
    {
        r.status     = measure::BatchProjectStatus::Pending;
        r.doneCells  = 0;
        r.totalCells = 0;
        r.artCount   = 0;
        r.error.clear();
        opts.projectDirs.push_back (r.dir);
    }

    const auto exportText = exportDirEditor.getText().trim();
    opts.exportDir = exportText.isNotEmpty()
                         ? juce::File (exportText)
                         : rows.front().dir.getParentDirectory();
    opts.writeCombinedCsv      = true;
    opts.writeCombinedMarkdown = true;
    opts.muteLiveOutput        = true;

    logView.clear();
    masterReportFile = juce::File();
    progressValue = 0.0;
    queueTable.repaint();
    statusLabel.setText (app::utf8 (u8"Running batch…"), juce::dontSendNotification);

    if (runner.start (std::move (opts)))
        refreshControls();
}

void BatchQueueDialog::cancelBatch()
{
    if (! runner.isRunning())
        return;
    runner.cancel();
    cancelButton.setEnabled (false);
    statusLabel.setText (app::utf8 (u8"Cancelling — finishing in-flight cell…"),
                         juce::dontSendNotification);
}

void BatchQueueDialog::openMasterReport()
{
    if (masterReportFile.existsAsFile())
        masterReportFile.startAsProcess();
}

void BatchQueueDialog::closeModal()
{
    if (runner.isRunning())
        runner.cancel();

    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState (0);
}

void BatchQueueDialog::refreshControls()
{
    const bool busy = runner.isRunning();
    const int  sel  = queueTable.getSelectedRow();
    const int  n    = static_cast<int> (rows.size());

    recentCombo        .setEnabled (! busy && recentCombo.getNumItems() > 0);
    addRecentButton    .setEnabled (! busy && recentCombo.getNumItems() > 0);
    browseProjectButton.setEnabled (! busy);
    moveUpButton       .setEnabled (! busy && sel > 0);
    moveDownButton     .setEnabled (! busy && sel >= 0 && sel + 1 < n);
    removeButton       .setEnabled (! busy && sel >= 0 && sel < n);
    clearButton        .setEnabled (! busy && n > 0);
    exportDirEditor    .setEnabled (! busy);
    browseExportButton .setEnabled (! busy);
    openReportButton   .setEnabled (! busy && masterReportFile.existsAsFile());
    startButton        .setEnabled (! busy && n > 0);
    cancelButton       .setEnabled (busy);
}

void BatchQueueDialog::updateOverallProgress()
{
    if (rows.empty())
    {
        progressValue = 0.0;
        return;
    }

    double sum = 0.0;
    for (const auto& r : rows)
    {
        switch (r.status)
        {
            case measure::BatchProjectStatus::Pending:
                break;
            case measure::BatchProjectStatus::Loading:
                sum += 0.05;
                break;
            case measure::BatchProjectStatus::Measuring:
            {
                const double cellFrac = r.totalCells > 0
                                            ? static_cast<double> (r.doneCells)
                                                  / static_cast<double> (r.totalCells)
                                            : 0.0;
                sum += 0.05 + 0.85 * std::clamp (cellFrac, 0.0, 1.0);
                break;
            }
            case measure::BatchProjectStatus::Analyzing:
                sum += 0.95;
                break;
            case measure::BatchProjectStatus::Done:
            case measure::BatchProjectStatus::Failed:
            case measure::BatchProjectStatus::Cancelled:
                sum += 1.0;
                break;
        }
    }

    progressValue = std::clamp (sum / static_cast<double> (rows.size()), 0.0, 1.0);
}

juce::String BatchQueueDialog::formatRowStatus (const QueueRow& r) const
{
    switch (r.status)
    {
        case measure::BatchProjectStatus::Pending:
            return "Pending";
        case measure::BatchProjectStatus::Loading:
            return app::utf8 (u8"Loading…");
        case measure::BatchProjectStatus::Measuring:
            return "Measuring (" + juce::String (r.doneCells) + "/"
                   + juce::String (r.totalCells) + ")";
        case measure::BatchProjectStatus::Analyzing:
            return app::utf8 (u8"Analyzing…");
        case measure::BatchProjectStatus::Done:
            return "Done (" + juce::String (r.artCount) + " art"
                   + (r.artCount == 1 ? ")" : "s)");
        case measure::BatchProjectStatus::Failed:
            return r.error.isNotEmpty() ? ("Failed: " + r.error) : "Failed";
        case measure::BatchProjectStatus::Cancelled:
            return "Cancelled";
    }
    return {};
}

}  // namespace vstdelayest::ui::widgets
