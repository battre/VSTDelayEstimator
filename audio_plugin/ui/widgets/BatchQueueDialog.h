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

#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "LogView.h"
#include "../../hosting/HostedPluginManager.h"
#include "../../measure/BatchRunner.h"

namespace vstdelayest::ui::widgets
{

/** Modal content component for "Batch Measure & Analyze…".
 *
 *  Lets the user build an ordered queue of projects (from Recent Projects or
 *  via folder picker), choose an export folder for the combined CSV + Markdown
 *  delay sheet, run the unattended batch, watch live per-project status and
 *  progress, cancel cleanly, and inspect the exported sheet paths before
 *  closing. */
class BatchQueueDialog final : public juce::Component,
                               private juce::TableListBoxModel
{
public:
    BatchQueueDialog (hosting::HostedPluginManager&  manager,
                      const std::vector<juce::File>& recentProjects,
                      const std::vector<juce::File>& initialQueue = {});
    ~BatchQueueDialog() override;

    void paint   (juce::Graphics& g) override;
    void resized () override;

private:
    struct QueueRow
    {
        juce::File                   dir;
        juce::String                 name;
        measure::BatchProjectStatus  status      { measure::BatchProjectStatus::Pending };
        int                          doneCells   { 0 };
        int                          totalCells  { 0 };
        int                          artCount    { 0 };
        juce::String                 error;
    };

    // ── TableListBoxModel ────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintRowBackground (juce::Graphics& g, int row, int w, int h, bool selected) override;
    void paintCell (juce::Graphics& g, int row, int columnId,
                    int width, int height, bool selected) override;
    void selectedRowsChanged (int lastRowSelected) override;

    void addProjectDir (const juce::File& dir);
    void addSelectedRecent();
    void browseAddProject();
    void moveSelected (int delta);
    void removeSelected();
    void clearQueue();
    void browseExportDir();
    void startBatch();
    void cancelBatch();
    void openMasterReport();
    void closeModal();
    void refreshControls();
    void updateOverallProgress();

    [[nodiscard]] juce::String formatRowStatus (const QueueRow& r) const;

    std::vector<juce::File>             recents;
    std::vector<QueueRow>               rows;
    measure::BatchRunner                runner;
    bool                                exportDirCustomized { false };

    juce::Label                         introLabel;
    juce::Label                         addRecentLabel;
    juce::ComboBox                      recentCombo;
    juce::TextButton                    addRecentButton { "Add" };
    juce::TextButton                    browseProjectButton;

    juce::TextButton                    moveUpButton    { "Up" };
    juce::TextButton                    moveDownButton  { "Down" };
    juce::TextButton                    removeButton    { "Remove" };
    juce::TextButton                    clearButton     { "Clear" };

    juce::TableListBox                  queueTable      { "batch-queue", this };

    juce::Label                         exportDirLabel;
    juce::TextEditor                    exportDirEditor;
    juce::TextButton                    browseExportButton;

    double                              progressValue   { 0.0 };
    juce::ProgressBar                   progressBar     { progressValue };
    juce::Label                         statusLabel;
    LogView                             logView;

    juce::TextButton                    openReportButton { "Open Master Report" };
    juce::TextButton                    startButton     { "Start Batch" };
    juce::TextButton                    cancelButton    { "Cancel" };
    juce::TextButton                    closeButton     { "Close" };

    juce::File                          masterReportFile;
    std::unique_ptr<juce::FileChooser>  fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BatchQueueDialog)
};

}  // namespace vstdelayest::ui::widgets
