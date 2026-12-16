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

#include <atomic>
#include <cstdint>
#include <functional>
#include <set>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/HostedPluginManager.h"
#include "../../project/Project.h"
#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::widgets
{

/** Modal dialog that probes the loaded plugin to detect the playable MIDI
 *  note range for every articulation in the current project.
 *
 *  Typical workflow: after copying articulations from one patch (e.g. Violins)
 *  to another (e.g. Violas), click "Find ranges" on the Articulations tab to
 *  probe all articulations against the loaded instrument and save the updated
 *  ranges without modifying any other articulation settings. */
class FindRangesDialog final : public juce::Component,
                               private juce::TableListBoxModel
{
public:
    FindRangesDialog (project::Project&             project,
                      hosting::HostedPluginManager* manager,
                      std::function<void()>         onSaved   = {},
                      bool                          autoStart = true);
    ~FindRangesDialog() override;

    void paint   (juce::Graphics& g) override;
    void resized () override;

    /** Synchronous helpers for unit tests (bypass async message-loop hopping). */
    void probeSynchronously();
    void commitToDisk();

    /** Step mode selector helper for unit tests:
     *  0 = keep existing step, -1 = auto (4–7 semitones), 1..12 = explicit step. */
    void setStepMode (int stepSemitones);

    [[nodiscard]] int getRowCount()   const noexcept { return static_cast<int> (rows.size()); }
    [[nodiscard]] int getFoundCount() const noexcept;

private:
    struct Row
    {
        juce::File             file;
        schemas::Articulation  art;
        bool                   loaded        { false };
        bool                   probed        { false };
        bool                   found         { false };
        bool                   detectedTrill { false };
        schemas::PlayableRange newRange;
        int                    newSoundingOffset { 0 };
        juce::String           currentRangeText;
        juce::String           status;
    };

    // ── TableListBoxModel ────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintRowBackground (juce::Graphics& g, int row, int width, int height, bool selected) override;
    void paintCell (juce::Graphics& g, int row, int columnId, int width, int height, bool selected) override;

    // ── Probing execution ────────────────────────────────────────────────────
    void loadProjectArticulations();
    void beginAsyncProbe();
    void runNextAsyncStep();
    bool probeOneRow (std::size_t rowIdx, std::uint32_t pluginId);
    void finishProbe (bool cancelled);
    void restoreLiveMuteIfNeeded();
    void updateControlStates();
    void closeModal();
    [[nodiscard]] std::uint32_t firstLoadedPluginId() const;
    [[nodiscard]] int           resolveStepForRow (const Row& row) const noexcept;

    project::Project&             project;
    hosting::HostedPluginManager* manager { nullptr };
    std::function<void()>         onSaved;

    std::vector<Row> rows;
    std::set<int>    keyswitchNotes;

    // Header
    juce::Label titleLabel;
    juce::Label subtitleLabel;

    // Table
    juce::TableListBox table { "find_ranges_table", this };

    // Options
    juce::Label        stepLabel;
    juce::ComboBox     stepBox;
    juce::ToggleButton muteOutputToggle { "Mute output" };

    // Progress & footer
    double            progressValue { 0.0 };
    juce::ProgressBar progressBar   { progressValue };
    juce::Label       statusLabel;
    juce::TextButton  probeButton   { "Re-probe" };
    juce::TextButton  cancelButton  { "Cancel" };
    juce::TextButton  saveButton    { "Save" };

    // Async state
    bool              running            { false };
    std::atomic<bool> cancelFlag         { false };
    std::size_t       cursor             { 0 };
    int               foundCount         { 0 };
    int               silentCount        { 0 };
    int               errorCount         { 0 };
    std::uint32_t     activePluginId     { 0 };
    bool              wasLiveOutputMuted { false };
    bool              mutedByUs          { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FindRangesDialog)
};

}  // namespace vstdelayest::ui::widgets
