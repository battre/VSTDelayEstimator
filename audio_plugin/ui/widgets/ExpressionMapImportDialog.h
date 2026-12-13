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
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/HostedPluginManager.h"
#include "../../io/ExpressionMapIO.h"
#include "../../measure/VelocityZoneProber.h"
#include "../../project/Project.h"
#include "../../schemas/BatchPlan.h"

namespace vstdelayest::ui::widgets
{

/** Modal import wizard for Cubase `.expressionmap` files.
 *
 *  Displays parsed articulation slots with live filtering, bulk selection,
 *  auto-classified editable types (Short / Sustain / Legato), MIDI prefix
 *  summaries, Add-or-Replace mode, and optional per-articulation playable-range
 *  and round-robin probing against the currently loaded plugin. */
class ExpressionMapImportDialog final : public juce::Component,
                                        private juce::TableListBoxModel
{
public:
    enum class AxisChoice
    {
        Auto,     ///< Probe sensitivity when auto-pruning is enabled, else keep all
        All,      ///< Always measure all configured values
        One,      ///< Collapse to a single value (maximum of the configured list)
        DontSend, ///< Set -1 ("don't modify") — e.g. when prefix switches via CC1
    };

    ExpressionMapImportDialog (project::Project&               project,
                               hosting::HostedPluginManager*   manager,
                               io::ParsedExpressionMap         parsedMap,
                               std::function<void()>           onImportCompleted = {});
    ~ExpressionMapImportDialog() override;

    void paint   (juce::Graphics& g) override;
    void resized () override;

    // ── Programmatic / test helpers ──────────────────────────────────────────
    void setFilterText (const juce::String& text);
    void selectAll();
    void selectNone();
    void selectVisible();
    void deselectVisible();
    void setReplaceExistingMode (bool replace);
    void setProbeRangeEnabled (bool enabled);
    void setProbeRoundRobinEnabled (bool enabled);
    void setPruneDynamicsEnabled (bool enabled);
    void setProbeVelocityZonesEnabled (bool enabled);
    /** Select a built-in or user sampling profile by name (case-insensitive for built-ins)
     *  and apply its defaults into the dialog controls. */
    void setSamplingProfile (const juce::String& profileName);
    /** Override the imported PlayableRange step size in semitones (`<= 0` = Auto). */
    void setRangeStepOverride (int semitones);
    /** Set optional comma-separated override lists (blank = inherit project defaults). */
    void setVelocitiesText (const juce::String& text);
    void setCc1Text        (const juce::String& text);
    void setCc11Text       (const juce::String& text);
    void setRowVelChoice   (int rowIndex, AxisChoice choice);
    void setRowCc1Choice   (int rowIndex, AxisChoice choice);
    void setCc1OffForShorts();

    [[nodiscard]] int getTotalRowCount()   const noexcept { return static_cast<int> (rows.size()); }
    [[nodiscard]] int getVisibleRowCount() const noexcept { return static_cast<int> (visibleIndices.size()); }
    [[nodiscard]] int getSelectedCount()   const noexcept;
    [[nodiscard]] juce::String getStatusText() const      { return statusLabel.getText(); }

    /** Run probing + commit synchronously on the calling thread (primarily for
     *  unit tests; UI clicks stage during Import Selected and commit on Save). */
    void executeImportSynchronously();
    /** Run probing/staging synchronously without writing to disk. */
    void probeSelectedSynchronously();
    /** Commit staged/selected articulations to disk without closing modal. */
    void commitStagedToDisk();

private:
    struct SlotRow
    {
        io::ExpressionMapSlot                slot;
        juce::String                         prefixSummary;
        schemas::ArticulationType            chosenType { schemas::ArticulationType::Sustain };
        AxisChoice                           velChoice  { AxisChoice::Auto };
        AxisChoice                           cc1Choice  { AxisChoice::Auto };
        bool                                 selected   { true };
        juce::String                                 status;
        std::optional<schemas::Articulation>         stagedArt;
        std::optional<measure::VelocityZoneProfile>  stagedVelocityZones;
    };

    // ── TableListBoxModel ────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintRowBackground (juce::Graphics& g, int row, int w, int h, bool selected) override;
    void paintCell (juce::Graphics& g, int row, int columnId,
                    int width, int height, bool selected) override;
    juce::Component* refreshComponentForCell (int rowNumber, int columnId,
                                              bool isRowSelected,
                                              juce::Component* existingComponentToUpdate) override;

    void rebuildFilter();
    void updateSelectionSummary();
    void updateControlStates();
    void applySelectedProfileToControls();
    [[nodiscard]] std::string selectedProfileName() const;
    [[nodiscard]] std::optional<schemas::SamplingProfileConfig> selectedSamplingProfileConfig() const;
    [[nodiscard]] std::uint32_t firstLoadedPluginId() const;

    void beginAsyncImport();
    void runNextAsyncStep();
    void finishImport (bool cancelled);
    void clearExistingArticulations();
    bool importOneRow (std::size_t rowIdx, std::uint32_t pluginId);
    [[nodiscard]] schemas::Articulation buildArticulationForRow (const SlotRow& row) const;
    void saveAndClose();
    void restoreLiveMuteIfNeeded();
    void closeModal();

    project::Project&             project;
    hosting::HostedPluginManager* manager { nullptr };
    io::ParsedExpressionMap       parsed;
    std::function<void()>         onImportCompleted;

    std::vector<SlotRow>          rows;
    std::vector<std::size_t>      visibleIndices;
    std::map<std::string, schemas::SamplingProfileConfig> userProfiles;
    std::vector<std::string>      profileNames;

    // Async execution state
    bool                          running             { false };
    std::atomic<bool>             cancelFlag          { false };
    bool                          mutedByUs           { false };
    bool                          wasLiveOutputMuted  { false };
    std::vector<std::size_t>      pendingQueue;
    std::size_t                   pendingCursor       { 0 };
    std::uint32_t                 activePluginId      { 0 };
    int                           importedCount       { 0 };
    int                           failedCount         { 0 };
    int                           totalPlannedSamples { 0 };

    // Header
    juce::Label                   titleLabel;
    juce::Label                   subtitleLabel;
    juce::Label                   multiChannelWarning;

    // Filter & bulk selection toolbar
    juce::Label                   filterLabel;
    juce::TextEditor              filterEditor;
    juce::TextButton              selectAllButton      { "Select All" };
    juce::TextButton              selectNoneButton     { "Select None" };
    juce::TextButton              selectVisibleButton  { "Select Visible" };
    juce::TextButton              deselectVisibleButton { "Deselect Visible" };
    juce::Label                   selectedCountLabel;

    // Table
    juce::TableListBox            table { "expression-map-slots", this };

    // Options panel
    juce::Label                   modeLabel;
    juce::ComboBox                modeBox;
    juce::Label                   profileLabel;
    juce::ComboBox                profileBox;
    juce::Label                   stepLabel;
    juce::ComboBox                stepBox;
    juce::Label                   velocitiesLabel;
    juce::TextEditor              velocitiesEditor;
    juce::Label                   cc1Label;
    juce::TextEditor              cc1Editor;
    juce::Label                   cc11Label;
    juce::TextEditor              cc11Editor;
    juce::TextButton              cc1OffForShortsButton    { "CC1 Off for Shorts" };
    juce::ToggleButton            probeRangeToggle         { "Probe playable range" };
    juce::ToggleButton            probeRrToggle            { "Probe round robins" };
    juce::ToggleButton            pruneDynamicsToggle      { "Auto-prune Vel / CC1" };
    juce::ToggleButton            probeVelocityZonesToggle { "Probe velocity zones (Legato)" };
    juce::ToggleButton            muteOutputToggle         { "Mute output" };
    juce::Label                   probeHintLabel;

    // Footer
    double                        progressValue { 0.0 };
    juce::ProgressBar             progressBar   { progressValue };
    juce::Label                   statusLabel;
    juce::TextButton              importButton  { "Import Selected" };
    juce::TextButton              cancelButton  { "Cancel" };
    juce::TextButton              saveButton    { "Save" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ExpressionMapImportDialog)
};

}  // namespace vstdelayest::ui::widgets
