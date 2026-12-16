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

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/HostedPluginManager.h"
#include "../../project/Project.h"
#include "../../schemas/Articulation.h"
#include "../widgets/LegatoOnsetDetectorPicker.h"
#include "../widgets/MidiEventListEditor.h"
#include "../widgets/OnsetDetectorPicker.h"
#include "../widgets/RangeNotePicker.h"
#include "../widgets/SustainOnsetDetectorPicker.h"

namespace vstdelayest::ui::pages
{

/** Workflow step 2 — articulation list + form editor.
 *
 *  Left rail: list of YAMLs in `<project>/articulations/`, plus
 *  *New / Duplicate / Delete* buttons.  Right pane: form bound to the
 *  currently selected articulation.  *Save* writes through
 *  `ArticulationFormIo::save`, which preserves analyze / audition fields. */
class ArticulationsPage final : public juce::Component,
                                  private juce::ListBoxModel
{
public:
    explicit ArticulationsPage (project::Project& project,
                                hosting::HostedPluginManager* manager = nullptr);
    ~ArticulationsPage() override;

    /** Fired after the on-disk articulation list has changed (new file
     *  created, duplicated, or deleted).  AppShell uses this to re-render
     *  the sidebar's done/pending icons. */
    std::function<void()> onProjectMutated;

    void paint            (juce::Graphics& g) override;
    void resized          () override;
    void visibilityChanged() override;

    /** True when the form has unsaved edits. */
    [[nodiscard]] bool isDirty() const noexcept { return formDirty; }

    /** Ask the user what to do about unsaved edits before navigating away.
     *  If the form is clean, calls @a onDecided(true) synchronously.  If
     *  dirty, shows a Save / Discard / Cancel alert and invokes
     *  @a onDecided asynchronously: `true` to proceed with the navigation
     *  (after saving or discarding as picked), `false` to stay on this
     *  page. */
    void requestLeave (std::function<void (bool)> onDecided);

    // ── ListBoxModel ─────────────────────────────────────────────────────────
    int  getNumRows() override;
    void paintListBoxItem (int rowNumber, juce::Graphics& g,
                             int width, int height, bool rowIsSelected) override;
    void selectedRowsChanged (int lastRowSelected) override;

private:
    void refreshList();
    void loadIntoForm (int rowIndex);
    void clearForm();
    bool persistFormToDisk();
    void confirmDiscardIfDirty (const juce::String& promptMessage,
                                std::function<void (bool)> onDecided);
    void selectRowSilently (int row);
    void createNewArticulation();
    void duplicateSelected();
    void deleteSelected();
    void deleteAll();
    void copyRangeAndResetCcsToAll();
    void launchImportDialog();
    void launchFindRangesDialog();
    void launchExpressionMapImportDialog();
    /** Copy the selected source YAMLs into this project's articulations
     *  directory, auto-renaming on filename collision (`-2`, `-3`, …)
     *  via @ref juce::File::getNonexistentSibling. */
    void importArticulationFiles (const std::vector<juce::File>& sources);
    void markDirty();
    /** Push the project-level measurement defaults into the override
     *  text-editors' "Inherit: …" placeholders.  Called from loadIntoForm,
     *  clearForm, and visibilityChanged so the placeholders track edits
     *  the user made on the Configure tab. */
    void refreshOverridePlaceholders();
    schemas::Articulation collectFormValues() const;

    /** Apply visibility / enable rules to the form widgets:
     *   - all editable fields are disabled when no articulation is selected;
     *   - the Legato block is hidden unless the type combo says "legato". */
    void updateFormState();

    /** One row of the left list — pairs the on-disk YAML with the
     *  human-readable `name` and `type` fields read from inside it.  Cached so
     *  painting doesn't re-parse YAMLs every frame; rebuilt on every
     *  refreshList(). */
    struct ListEntry
    {
        juce::File               file;
        juce::String             displayName;
        schemas::ArticulationType type { schemas::ArticulationType::Sustain };
    };
    std::vector<ListEntry> listEntries;

    project::Project&             project;
    hosting::HostedPluginManager* pluginManager { nullptr };

    // Left rail
    juce::Label       listHeader;
    juce::ListBox     list { "articulations", this };
    juce::TextButton  newButton            { "New" };
    juce::TextButton  duplicateButton      { "Duplicate" };
    juce::TextButton  importButton         { "Import..." };
    juce::TextButton  findRangesButton     { "Find ranges" };
    juce::TextButton  deleteButton         { "Delete" };
    juce::TextButton  deleteAllButton      { "Delete all" };
    juce::TextButton  importExprMapButton;

    /** File chooser for "Import" / "Import Expr. Map": held as a member so
     *  the async chooser doesn't outlive its capture context. */
    std::unique_ptr<juce::FileChooser> importChooser;

    // Right form
    juce::Viewport    formViewport;
    juce::Component   formContent;

    juce::Label       nameLabel,    typeLabel,    settleLabel,    rangeHeader, legatoHeader;
    juce::Label       soundingOffsetLabel;
    juce::TextEditor  nameEditor;
    juce::ComboBox    typeBox;
    juce::ComboBox    soundingOffsetBox;
    juce::Slider      settleSlider;
    widgets::RangeNotePicker     rangePicker;
    widgets::MidiEventListEditor prefixEditor   { "Prefix events" };
    widgets::MidiEventListEditor resetCcsEditor { "Reset CCs", /*ccOnly*/ true };
    juce::TextButton             copyRangeResetButton { "Copy Range & Reset CCs to All" };
    juce::Label       legatoHoldLabel;
    juce::Slider      legatoHoldSlider;
    juce::Label       legatoIntervalsLabel;
    juce::TextEditor  legatoIntervalsEditor;
    juce::ToggleButton legatoUpToggle   { "Up" };
    juce::ToggleButton legatoDownToggle { "Down" };

    // ── Measurement-overrides block ──────────────────────────────────────
    /** Per-articulation overrides for the project-level measurement
     *  defaults.  Each field shows the project default as a placeholder
     *  when empty; typing something turns the field into an override
     *  that's persisted as an optional in the YAML. */
    juce::Label       overridesHeader;
    juce::Label       overrideVelocitiesLabel;
    juce::TextEditor  overrideVelocitiesEditor;
    juce::Label       overrideCc1Label;
    juce::TextEditor  overrideCc1Editor;
    juce::Label       overrideCc11Label;
    juce::TextEditor  overrideCc11Editor;
    juce::Label       overrideRepetitionsLabel;
    juce::TextEditor  overrideRepetitionsEditor;
    juce::Label       overrideWarmupLabel;
    juce::TextEditor  overrideWarmupEditor;

    // ── Short-onset detector block ────────────────────────────────────────
    juce::Label                       shortOnsetHeader;
    widgets::OnsetDetectorPicker      shortOnsetPicker { /*includeAuto*/ false };

    // ── Legato-onset detector block ──────────────────────────────────────
    juce::Label                       legatoOnsetHeader;
    widgets::LegatoOnsetDetectorPicker legatoOnsetPicker { /*includeAuto*/ false };

    // ── Sustain-onset detector block ─────────────────────────────────────
    juce::Label                        sustainOnsetHeader;
    widgets::SustainOnsetDetectorPicker sustainOnsetPicker { /*includeAuto*/ false };

    juce::Label       statusLabel;

    juce::TextButton  saveButton    { "Save" };
    juce::TextButton  discardButton { "Discard changes" };

    /** Surfaces `setTooltip()` strings on the picker sliders / labels.
     *  Owned by the page so its lifetime matches the page's components. */
    juce::TooltipWindow tooltipWindow { this, /*delayMs*/ 400 };

    int              selectedRow            { -1 };
    bool             formDirty              { false };
    bool             suppressSelectionGuard { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ArticulationsPage)
};

}  // namespace vstdelayest::ui::pages
