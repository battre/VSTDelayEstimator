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
#include "ArticulationsPage.h"

#include "ArticulationFormIo.h"

#include "../../app/MidiLearn.h"
#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../io/ExpressionMapIO.h"
#include "../../io/YamlIO.h"
#include "../../project/ProjectIO.h"
#include "../PageCommon.h"
#include "../widgets/ExpressionMapImportDialog.h"
#include "../widgets/FindRangesDialog.h"

namespace vstdelayest::ui::pages
{

namespace
{

constexpr int kArticulationsSidebarWidth = common::kSidebarWidth;
constexpr int kFormPadding               = 16;

using common::styleHeader;
using common::styleField;
using common::intsToCsv;
using common::csvToInts;

struct ArticulationBadgeSpec
{
    const char*  label;
    juce::Colour colour;
};

ArticulationBadgeSpec articulationTypeBadge (schemas::ArticulationType t) noexcept
{
    switch (t)
    {
        case schemas::ArticulationType::Short:
            return { "Short", juce::Colour (0xffe0a458) };
        case schemas::ArticulationType::Sustain:
            return { "Sus",   theme::accent() };
        case schemas::ArticulationType::Legato:
            return { "Leg",   theme::success() };
        case schemas::ArticulationType::Trill:
            return { "Trill", juce::Colour (0xffc084fc) };
        case schemas::ArticulationType::FromPrefix:
            return { "Auto",  theme::textDim() };
    }
    return { "Sus", theme::accent() };
}

}  // namespace

// ── Construction ─────────────────────────────────────────────────────────────

ArticulationsPage::ArticulationsPage (project::Project& p,
                                      hosting::HostedPluginManager* mgr)
    : project (p), pluginManager (mgr)
{
    // Left rail
    styleHeader (listHeader, "Articulations");
    addAndMakeVisible (listHeader);

    list.setColour (juce::ListBox::backgroundColourId, theme::surface());
    list.setRowHeight (28);
    list.setMultipleSelectionEnabled (false);
    addAndMakeVisible (list);

    newButton          .onClick = [this] { createNewArticulation(); };
    duplicateButton    .onClick = [this] { duplicateSelected(); };
    importButton       .onClick = [this] { launchImportDialog(); };
    findRangesButton   .onClick = [this] { launchFindRangesDialog(); };
    findRangesButton   .setTooltip (
        "Probe the loaded plugin to detect and update the playable note range "
        "for every articulation in this project.");
    deleteButton       .onClick = [this] { deleteSelected(); };
    deleteAllButton    .onClick = [this] { deleteAll(); };
    deleteAllButton    .setTooltip ("Delete all configured articulations from this project.");
    importExprMapButton.setButtonText (app::utf8 (u8"Import Expr. Map…"));
    importExprMapButton.setTooltip (
        "Import articulations from a Cubase .expressionmap or Logic Pro Articulation Set .plist file, "
        "with optional automatic playable-range and round-robin probing.");
    importExprMapButton.onClick = [this] { launchExpressionMapImportDialog(); };
    addAndMakeVisible (newButton);
    addAndMakeVisible (duplicateButton);
    addAndMakeVisible (importButton);
    addAndMakeVisible (findRangesButton);
    addAndMakeVisible (deleteButton);
    addAndMakeVisible (deleteAllButton);
    addAndMakeVisible (importExprMapButton);

    // Right form: container + viewport so it scrolls when needed.
    formViewport.setViewedComponent (&formContent, false);
    formViewport.setScrollBarsShown (true, false);
    addAndMakeVisible (formViewport);

    styleField (nameLabel,    "Name");
    styleField (typeLabel,    "Type");
    styleField (soundingOffsetLabel, "Sounding offset");
    styleField (settleLabel,  "Prefix settle (ms)");
    styleHeader (rangeHeader, "Playable range");
    styleHeader (legatoHeader, "Legato");
    styleField (legatoHoldLabel, "Hold first note (ms)");
    styleField (legatoIntervalsLabel, "Intervals (semitones, comma-separated)");

    styleHeader (overridesHeader,    "Measurement overrides (leave empty to inherit project defaults)");
    styleField  (overrideVelocitiesLabel,  "Velocities (CSV)");
    styleField  (overrideCc1Label,         "CC1 (CSV)");
    styleField  (overrideCc11Label,        "CC11 (CSV)");
    styleField  (overrideRepetitionsLabel, "Repetitions");
    styleField  (overrideWarmupLabel,      "Warmup repetitions");

    auto styleOverrideEditor = [] (juce::TextEditor& e)
    {
        e.setColour (juce::TextEditor::backgroundColourId, theme::surface());
        e.setColour (juce::TextEditor::textColourId,       theme::text());
        e.setColour (juce::TextEditor::outlineColourId,    theme::border());
        e.setColour (juce::TextEditor::shadowColourId,     juce::Colours::transparentBlack);
        e.setMultiLine (false);
        e.setReturnKeyStartsNewLine (false);
    };
    styleOverrideEditor (overrideVelocitiesEditor);
    styleOverrideEditor (overrideCc1Editor);
    styleOverrideEditor (overrideCc11Editor);
    styleOverrideEditor (overrideRepetitionsEditor);
    styleOverrideEditor (overrideWarmupEditor);
    // Restrict the numeric overrides to digit input so an empty editor
    // unambiguously means "inherit".  Velocities stays free-form so the
    // user can type a CSV list.
    overrideRepetitionsEditor.setInputRestrictions (3, "0123456789");
    overrideWarmupEditor     .setInputRestrictions (3, "0123456789");
    overrideVelocitiesEditor .setTooltip (app::utf8 (
        u8"Override the project's velocities CSV for this articulation only.  "
        u8"Leave empty to inherit."));
    overrideCc1Editor        .setTooltip (app::utf8 (
        u8"Override the project's CC1 (mod wheel) CSV for this articulation only.  "
        u8"Each value multiplies the cell count.  Leave empty to inherit."));
    overrideCc11Editor       .setTooltip (app::utf8 (
        u8"Override the project's CC11 (expression) CSV for this articulation only.  "
        u8"Each value multiplies the cell count.  Leave empty to inherit."));
    overrideRepetitionsEditor.setTooltip (app::utf8 (
        u8"Override the project's repetition count for this articulation only.  "
        u8"Leave empty to inherit."));
    overrideWarmupEditor     .setTooltip (app::utf8 (
        u8"Override the project's warmup-repetition count for this articulation only.  "
        u8"Leave empty to inherit."));

    styleHeader (shortOnsetHeader,  "Short onset detector");
    styleHeader (legatoOnsetHeader,  "Legato onset detector");
    styleHeader (sustainOnsetHeader, "Sustain onset detector");

    // The picker widgets carry their own combo + per-kind parameter
    // sliders; we just give them a sensible label width for this form.
    shortOnsetPicker  .setLabelWidth (180);
    legatoOnsetPicker .setLabelWidth (180);
    sustainOnsetPicker.setLabelWidth (180);

    soundingOffsetBox.addItem (app::utf8 (u8"Auto (detect ±1/+2 oct)"), 1);
    soundingOffsetBox.addItem (app::utf8 (u8"−1 octave (−12 st — Basses, Contrabassoon)"), 2);
    soundingOffsetBox.addItem (app::utf8 (u8"+1 octave (+12 st — Piccolo, Celesta)"), 3);
    soundingOffsetBox.addItem (app::utf8 (u8"+2 octaves (+24 st — Glockenspiel)"), 4);
    soundingOffsetBox.setSelectedId (1, juce::dontSendNotification);
    soundingOffsetBox.setTooltip (
        app::utf8 (u8"Sounding pitch transposition relative to MIDI notes.  Leave on "
                   u8"Auto (detect ±1/+2 oct) for normal use — octave transpositions are "
                   u8"automatically detected from audio during range probing, measurement, "
                   u8"analysis, and in the Cell Viewer.  Pick an explicit value only to lock "
                   u8"the offset manually."));
    soundingOffsetLabel.setTooltip (soundingOffsetBox.getTooltip());

    formContent.addAndMakeVisible (nameLabel);
    formContent.addAndMakeVisible (nameEditor);
    formContent.addAndMakeVisible (typeLabel);
    formContent.addAndMakeVisible (typeBox);
    formContent.addAndMakeVisible (rangeHeader);
    formContent.addAndMakeVisible (rangePicker);
    formContent.addAndMakeVisible (soundingOffsetLabel);
    formContent.addAndMakeVisible (soundingOffsetBox);
    formContent.addAndMakeVisible (settleLabel);
    formContent.addAndMakeVisible (settleSlider);
    prefixEditor.setMidiLearn (&app::MidiLearn::getInstance());
    copyRangeResetButton.setTooltip (
        "Copy this articulation's playable range and Reset CCs to every other "
        "articulation in the project.");
    copyRangeResetButton.onClick = [this] { copyRangeAndResetCcsToAll(); };

    formContent.addAndMakeVisible (prefixEditor);
    formContent.addAndMakeVisible (resetCcsEditor);
    formContent.addAndMakeVisible (copyRangeResetButton);
    formContent.addAndMakeVisible (legatoHeader);
    formContent.addAndMakeVisible (legatoHoldLabel);
    formContent.addAndMakeVisible (legatoHoldSlider);
    formContent.addAndMakeVisible (legatoIntervalsLabel);
    formContent.addAndMakeVisible (legatoIntervalsEditor);
    formContent.addAndMakeVisible (legatoUpToggle);
    formContent.addAndMakeVisible (legatoDownToggle);

    formContent.addAndMakeVisible (overridesHeader);
    formContent.addAndMakeVisible (overrideVelocitiesLabel);
    formContent.addAndMakeVisible (overrideVelocitiesEditor);
    formContent.addAndMakeVisible (overrideCc1Label);
    formContent.addAndMakeVisible (overrideCc1Editor);
    formContent.addAndMakeVisible (overrideCc11Label);
    formContent.addAndMakeVisible (overrideCc11Editor);
    formContent.addAndMakeVisible (overrideRepetitionsLabel);
    formContent.addAndMakeVisible (overrideRepetitionsEditor);
    formContent.addAndMakeVisible (overrideWarmupLabel);
    formContent.addAndMakeVisible (overrideWarmupEditor);

    formContent.addAndMakeVisible (shortOnsetHeader);
    formContent.addAndMakeVisible (shortOnsetPicker);

    formContent.addAndMakeVisible (legatoOnsetHeader);
    formContent.addAndMakeVisible (legatoOnsetPicker);

    formContent.addAndMakeVisible (sustainOnsetHeader);
    formContent.addAndMakeVisible (sustainOnsetPicker);

    // Save / Discard / status sit outside the form-content viewport so
    // they stay sticky at the bottom of the page even when the form
    // scrolls.  Status sits beside the buttons on the same row.
    addAndMakeVisible (saveButton);
    addAndMakeVisible (discardButton);
    addAndMakeVisible (statusLabel);

    // Articulation type drives which measurement strategy runs.  We keep the
    // schema's `from-prefix` value parseable for backward compatibility, but
    // hide it from the UI since "the prefix decides" doesn't actually
    // determine a measurement strategy — the user should pick short / sustain
    // / legato explicitly.
    typeBox.addItem ("short",           1);
    typeBox.addItem ("sustain",         2);
    typeBox.addItem ("legato",          3);
    typeBox.addItem ("Trill (2 notes)", 4);

    settleSlider.setSliderStyle (juce::Slider::IncDecButtons);
    settleSlider.setRange (0.0, 5'000.0, 1.0);
    settleSlider.setValue (250.0, juce::dontSendNotification);
    settleSlider.setColour (juce::Slider::textBoxTextColourId,       theme::text());
    settleSlider.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    settleSlider.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());

    legatoHoldSlider.setSliderStyle (juce::Slider::IncDecButtons);
    legatoHoldSlider.setRange (0.0, 10'000.0, 10.0);
    legatoHoldSlider.setValue (1'000.0, juce::dontSendNotification);
    legatoHoldSlider.setColour (juce::Slider::textBoxTextColourId,       theme::text());
    legatoHoldSlider.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    legatoHoldSlider.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());

    nameEditor             .onTextChange  = [this] { markDirty(); };
    // Type change → legato block visibility flips → form needs to re-flow.
    typeBox                .onChange      = [this] { markDirty(); updateFormState(); resized(); };
    settleSlider           .onValueChange = [this] { markDirty(); };
    rangePicker            .onChanged     = [this] { markDirty(); };
    soundingOffsetBox      .onChange      = [this] { markDirty(); };
    prefixEditor           .onChanged     = [this] { markDirty(); };
    resetCcsEditor         .onChanged     = [this] { markDirty(); };
    legatoHoldSlider       .onValueChange = [this] { markDirty(); };
    legatoIntervalsEditor  .onTextChange  = [this] { markDirty(); };
    legatoUpToggle         .onClick       = [this] { markDirty(); };
    legatoDownToggle       .onClick       = [this] { markDirty(); };

    overrideVelocitiesEditor .onTextChange = [this] { markDirty(); };
    overrideCc1Editor        .onTextChange = [this] { markDirty(); };
    overrideCc11Editor       .onTextChange = [this] { markDirty(); };
    overrideRepetitionsEditor.onTextChange = [this] { markDirty(); };
    overrideWarmupEditor     .onTextChange = [this] { markDirty(); };

    // Detector pickers: any change marks the form dirty; switching the
    // detector kind changes which params are visible, so the form needs
    // a re-flow as well.
    shortOnsetPicker .onChanged     = [this] { markDirty(); };
    shortOnsetPicker .onSizeChanged = [this] { resized(); };
    legatoOnsetPicker.onChanged     = [this] { markDirty(); };
    legatoOnsetPicker.onSizeChanged = [this] { resized(); };

    sustainOnsetPicker.onChanged     = [this] { markDirty(); };
    sustainOnsetPicker.onSizeChanged = [this] { resized(); };

    // Either MIDI editor adding / removing rows changes its preferred
    // height; resized() owns the y-cursor walk so we re-run it.
    prefixEditor   .onSizeChanged = [this] { resized(); };
    resetCcsEditor .onSizeChanged = [this] { resized(); };

    saveButton   .onClick = [this] { persistFormToDisk(); };
    discardButton.onClick = [this] { loadIntoForm (selectedRow); };

    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setFont (juce::FontOptions (12.0f));

    refreshList();
    updateFormState();
}

void ArticulationsPage::confirmDiscardIfDirty (const juce::String& promptMessage,
                                               std::function<void (bool)> onDecided)
{
    if (! formDirty)
    {
        if (onDecided) onDecided (true);
        return;
    }

    // Three buttons: Save / Discard / Cancel.  JUCE returns a 1-based
    // index for which button was hit, or 0 if the dialog was closed via
    // Esc (treated as Cancel).  Capture `this` via SafePointer so a
    // closing project mid-dialog doesn't fire into a dangling page.
    juce::Component::SafePointer<ArticulationsPage> self (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::QuestionIcon)
            .withTitle ("Unsaved changes")
            .withMessage (promptMessage)
            .withButton (juce::MessageBoxButtonOptions ("Save", 1).withPreferredAction())
            .withButton ("Discard", 2)
            .withButton (juce::MessageBoxButtonOptions ("Cancel", 0)
                             .withRole (juce::MessageBoxButtonRole::cancel)),
        [self, onDecided] (int result)
        {
            if (self == nullptr)
                return;
            switch (result)
            {
                case 1:  // Save
                {
                    const bool saved = self->persistFormToDisk();
                    if (onDecided) onDecided (saved);
                    break;
                }
                case 2:  // Discard
                    self->formDirty = false;
                    self->updateFormState();
                    if (self->selectedRow >= 0)
                        self->list.repaintRow (self->selectedRow);
                    if (onDecided) onDecided (true);
                    break;
                default: // Cancel or Esc → stay on the current articulation/page
                    if (onDecided) onDecided (false);
                    break;
            }
        });
}

void ArticulationsPage::selectRowSilently (int row)
{
    suppressSelectionGuard = true;
    if (row >= 0 && row < getNumRows())
        list.selectRow (row);
    else
        list.deselectAllRows();
    suppressSelectionGuard = false;
}

void ArticulationsPage::requestLeave (std::function<void (bool)> onDecided)
{
    confirmDiscardIfDirty (
        app::utf8 (u8"This articulation has unsaved changes.  "
                   u8"Save them before leaving the tab?"),
        std::move (onDecided));
}

void ArticulationsPage::updateFormState()
{
    const bool hasSelection = (selectedRow >= 0
                                  && selectedRow < static_cast<int> (project.articulationFiles().size()));

    // Keep the array as a named local so its storage outlives the loop;
    // calling `.data()` on a temporary makes the pointer dangle at the
    // end of the full-expression (caught by -Wdangling-gsl).
    const std::array<juce::Component*, 19> fields {
        &nameEditor, &typeBox, &settleSlider, &rangePicker, &soundingOffsetBox,
        &prefixEditor, &resetCcsEditor,
        &legatoHoldSlider, &legatoIntervalsEditor,
        &legatoUpToggle,  &legatoDownToggle,
        &overrideVelocitiesEditor, &overrideCc1Editor, &overrideCc11Editor,
        &overrideRepetitionsEditor, &overrideWarmupEditor,
        &shortOnsetPicker, &legatoOnsetPicker, &sustainOnsetPicker
    };
    for (auto* c : fields)
        c->setEnabled (hasSelection);
    // Save mirrors Discard — only active when there's something to write.
    // Avoids the "Save" button looking inviting when nothing has changed.
    saveButton          .setEnabled (hasSelection && formDirty);
    discardButton       .setEnabled (hasSelection && formDirty);
    const bool hasPlugin = (pluginManager != nullptr && ! pluginManager->getPluginIds().empty());
    duplicateButton     .setEnabled (hasSelection);
    deleteButton        .setEnabled (hasSelection);
    deleteAllButton     .setEnabled (! listEntries.empty());
    findRangesButton    .setEnabled (! listEntries.empty() && hasPlugin);
    copyRangeResetButton.setEnabled (hasSelection && listEntries.size() > 1);

    // The Legato / Trill interval block is meaningful for type=legato or type=trill.
    const int  typeId  = typeBox.getSelectedId();
    const bool legato  = (typeId == 3);
    const bool isTrill = (typeId == 4);
    legatoHeader.setText (isTrill ? "Trill (2 notes) intervals & direction" : "Legato",
                          juce::dontSendNotification);
    legatoHeader         .setVisible (legato || isTrill);
    legatoHoldLabel      .setVisible (legato);
    legatoHoldSlider     .setVisible (legato);
    legatoIntervalsLabel .setVisible (legato || isTrill);
    legatoIntervalsEditor.setVisible (legato || isTrill);
    legatoUpToggle       .setVisible (legato || isTrill);
    legatoDownToggle     .setVisible (legato || isTrill);

    // Short-onset block: only Short articulations have onset detectors.
    const bool isShort = (typeId == 1);
    shortOnsetHeader.setVisible (isShort);
    shortOnsetPicker.setVisible (isShort);

    // Legato-onset block: Note-2 transition detector knobs.
    legatoOnsetHeader.setText ("Legato transition detector (Note 2)", juce::dontSendNotification);
    legatoOnsetHeader.setVisible (legato);
    legatoOnsetPicker.setVisible (legato);

    // Sustain-onset block: Sustain / Trill articulations AND Note-1 attack
    // detection on Legato articulations.
    const bool isSustain = (typeId == 2 || typeId == 4 || typeId == 5 || typeId <= 0);
    sustainOnsetHeader.setText (
        legato ? "Legato attack detector (Note 1)"
               : (isTrill ? "Trill onset detector" : "Sustain onset detector"),
        juce::dontSendNotification);
    sustainOnsetHeader.setVisible (isSustain || legato);
    sustainOnsetPicker.setVisible (isSustain || legato);
}

ArticulationsPage::~ArticulationsPage() = default;

// ── Layout ───────────────────────────────────────────────────────────────────

void ArticulationsPage::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void ArticulationsPage::resized()
{
    auto bounds = getLocalBounds();
    auto sidebar = bounds.removeFromLeft (kArticulationsSidebarWidth).reduced (16);

    listHeader.setBounds (sidebar.removeFromTop (24));
    sidebar.removeFromTop (4);

    // Four-row button block at the bottom of the sidebar.
    // Row 1: New + Duplicate.  Row 2: Delete + Delete all.
    // Row 3: Import... + Find ranges.  Row 4: full-width "Import Expr. Map…" so labels never clip.
    auto buttons       = sidebar.removeFromBottom (32 * 4 + 6 * 3);
    auto buttonRow1    = buttons.removeFromTop (32);
    buttons.removeFromTop (6);
    auto buttonRow2    = buttons.removeFromTop (32);
    buttons.removeFromTop (6);
    auto buttonRow3    = buttons.removeFromTop (32);
    buttons.removeFromTop (6);
    auto buttonRow4    = buttons;
    const int half = (buttonRow1.getWidth() - 6) / 2;

    newButton          .setBounds (buttonRow1.removeFromLeft (half));
    buttonRow1.removeFromLeft (6);
    duplicateButton    .setBounds (buttonRow1);

    deleteButton       .setBounds (buttonRow2.removeFromLeft (half));
    buttonRow2.removeFromLeft (6);
    deleteAllButton    .setBounds (buttonRow2);

    importButton       .setBounds (buttonRow3.removeFromLeft (half));
    buttonRow3.removeFromLeft (6);
    findRangesButton   .setBounds (buttonRow3);

    importExprMapButton.setBounds (buttonRow4);

    sidebar.removeFromBottom (8);
    list.setBounds (sidebar);

    // Right-hand pane: padded box, with a sticky Save / Discard / status
    // row pinned to the bottom and the scrollable form viewport filling
    // everything above it.
    auto rightPane = bounds.reduced (kFormPadding);

    constexpr int kButtonRowH = 36;
    constexpr int kButtonRowGap = 12;
    auto buttonRow = rightPane.removeFromBottom (kButtonRowH);
    rightPane.removeFromBottom (kButtonRowGap);

    saveButton   .setBounds (buttonRow.removeFromLeft (100));
    buttonRow.removeFromLeft (8);
    discardButton.setBounds (buttonRow.removeFromLeft (160));
    buttonRow.removeFromLeft (16);
    statusLabel  .setBounds (buttonRow);

    formViewport.setBounds (rightPane);

    // Lay out top-down using a y-cursor so the prefix / reset CC editors
    // can grow with their row count without colliding into the next
    // section.  formContent's height is set to whatever the cursor reaches,
    // so the Viewport picks up the right scroll extent.
    const int innerPad   = 8;
    const int innerWidth = formViewport.getWidth() - 14;
    const int contentW   = innerWidth - innerPad * 2;
    const int labelW     = 180;
    int y = innerPad;

    auto layoutPair = [&] (juce::Component& l, juce::Component& v, int h)
    {
        l.setBounds (innerPad,             y, labelW,            h);
        v.setBounds (innerPad + labelW,    y, contentW - labelW, h);
        y += h + 8;
    };

    auto layoutSingle = [&] (juce::Component& c, int h)
    {
        c.setBounds (innerPad, y, contentW, h);
        y += h;
    };

    layoutPair (nameLabel, nameEditor, 32);
    layoutPair (typeLabel, typeBox,    30);

    layoutSingle (rangeHeader, 24);
    y += 4;
    layoutSingle (rangePicker, 68);
    y += 8;
    layoutPair (soundingOffsetLabel, soundingOffsetBox, 30);
    y += 4;

    layoutPair (settleLabel, settleSlider, 32);

    layoutSingle (prefixEditor,   prefixEditor  .getPreferredHeight());
    y += 12;
    layoutSingle (resetCcsEditor, resetCcsEditor.getPreferredHeight());
    y += 4;
    copyRangeResetButton.setBounds (innerPad, y, juce::jmin (240, contentW), 30);
    y += 30 + 12;

    if (legatoHeader.isVisible())
    {
        layoutSingle (legatoHeader, 24);
        y += 4;
        if (legatoHoldSlider.isVisible())
            layoutPair (legatoHoldLabel,  legatoHoldSlider,      32);
        layoutPair (legatoIntervalsLabel, legatoIntervalsEditor, 32);

        legatoUpToggle  .setBounds (innerPad,        y, 90, 28);
        legatoDownToggle.setBounds (innerPad + 100,  y, 90, 28);
        y += 28 + 8;
    }

    layoutSingle (overridesHeader, 24);
    y += 4;
    layoutPair (overrideVelocitiesLabel,  overrideVelocitiesEditor,  28);
    layoutPair (overrideCc1Label,         overrideCc1Editor,         28);
    layoutPair (overrideCc11Label,        overrideCc11Editor,        28);
    layoutPair (overrideRepetitionsLabel, overrideRepetitionsEditor, 28);
    layoutPair (overrideWarmupLabel,      overrideWarmupEditor,      28);
    y += 8;

    if (shortOnsetHeader.isVisible())
    {
        layoutSingle (shortOnsetHeader, 24);
        y += 4;
        layoutSingle (shortOnsetPicker, shortOnsetPicker.getPreferredHeight());
        y += 4;
    }

    if (legatoOnsetHeader.isVisible())
    {
        layoutSingle (legatoOnsetHeader, 24);
        y += 4;
        layoutSingle (legatoOnsetPicker, legatoOnsetPicker.getPreferredHeight());
        y += 4;
    }

    if (sustainOnsetHeader.isVisible())
    {
        layoutSingle (sustainOnsetHeader, 24);
        y += 4;
        layoutSingle (sustainOnsetPicker, sustainOnsetPicker.getPreferredHeight());
        y += 4;
    }

    y += 8;

    formContent.setBounds (0, 0, innerWidth, y);
}

// ── ListBoxModel ─────────────────────────────────────────────────────────────

int ArticulationsPage::getNumRows()
{
    return static_cast<int> (listEntries.size());
}

void ArticulationsPage::paintListBoxItem (int rowNumber, juce::Graphics& g,
                                              int width, int height, bool selected)
{
    if (rowNumber < 0 || rowNumber >= static_cast<int> (listEntries.size()))
        return;

    const auto& entry = listEntries[static_cast<std::size_t> (rowNumber)];

    g.fillAll (selected ? theme::surfaceHi() : theme::surface());

    // Compact type pill badge on the right ("Short" / "Sus" / "Leg").
    constexpr int kBadgeW        = 40;
    constexpr int kBadgeH        = 18;
    constexpr int kBadgeRightPad = 8;
    const auto badge = articulationTypeBadge (entry.type);
    const auto badgeRect = juce::Rectangle<float> (
        static_cast<float> (width - kBadgeW - kBadgeRightPad),
        static_cast<float> ((height - kBadgeH) / 2),
        static_cast<float> (kBadgeW),
        static_cast<float> (kBadgeH));
    g.setColour (badge.colour.withAlpha (0.18f));
    g.fillRoundedRectangle (badgeRect, 4.0f);
    g.setColour (badge.colour.withAlpha (0.45f));
    g.drawRoundedRectangle (badgeRect, 4.0f, 1.0f);
    g.setColour (badge.colour);
    g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
    g.drawText (badge.label, badgeRect.toNearestInt(),
                juce::Justification::centred, false);

    // Prefix the row with "•" when the form has unsaved changes for it,
    // mirroring the convention used on the Plan page.
    const bool isDirtyRow = (rowNumber == selectedRow && formDirty);
    const auto prefix     = isDirtyRow ? juce::String (app::utf8 (u8"• ")) : juce::String();
    const int  textRight  = width - kBadgeW - kBadgeRightPad - 6;

    g.setColour (theme::text());
    g.setFont (juce::FontOptions (13.0f));
    g.drawText (prefix + entry.displayName,
                juce::Rectangle<int> (12, 0, juce::jmax (0, textRight - 12), height),
                juce::Justification::centredLeft,
                /*useEllipsesIfTooBig*/ true);
}

void ArticulationsPage::selectedRowsChanged (int lastRowSelected)
{
    if (suppressSelectionGuard)
        return;

    if (lastRowSelected == selectedRow)
        return;

    if (formDirty)
    {
        const bool hasTarget = (lastRowSelected >= 0
                                && lastRowSelected < static_cast<int> (listEntries.size()));
        const juce::File targetFile = hasTarget
            ? listEntries[static_cast<std::size_t> (lastRowSelected)].file
            : juce::File();

        // Keep the list highlight on the currently-edited row while the
        // confirmation dialog is open so the list and form stay in sync.
        selectRowSilently (selectedRow);

        juce::Component::SafePointer<ArticulationsPage> self (this);
        confirmDiscardIfDirty (
            app::utf8 (u8"This articulation has unsaved changes.  "
                       u8"Save them before switching articulations?"),
            [self, hasTarget, targetFile] (bool proceed)
            {
                if (self == nullptr || ! proceed)
                    return;

                if (! hasTarget)
                {
                    self->selectedRow = -1;
                    self->selectRowSilently (-1);
                    self->clearForm();
                    return;
                }

                // Re-locate targetFile in case Save renamed the previous
                // articulation and reordered listEntries.
                int targetIdx = -1;
                for (std::size_t i = 0; i < self->listEntries.size(); ++i)
                {
                    if (self->listEntries[i].file.getFullPathName()
                        == targetFile.getFullPathName())
                    {
                        targetIdx = static_cast<int> (i);
                        break;
                    }
                }

                self->selectedRow = targetIdx;
                self->selectRowSilently (targetIdx);
                if (targetIdx >= 0)
                    self->loadIntoForm (targetIdx);
                else
                    self->clearForm();
            });
        return;
    }

    if (lastRowSelected < 0 || lastRowSelected >= getNumRows())
    {
        selectedRow = -1;
        clearForm();
        return;
    }
    selectedRow = lastRowSelected;
    loadIntoForm (selectedRow);
}

// ── Form ↔ schema ────────────────────────────────────────────────────────────

void ArticulationsPage::clearForm()
{
    nameEditor.setText ("", juce::dontSendNotification);
    typeBox.setSelectedId (2, juce::dontSendNotification);  // sustain default
    settleSlider.setValue (250.0, juce::dontSendNotification);
    rangePicker.setRange ({});
    soundingOffsetBox.setSelectedId (1, juce::dontSendNotification);
    prefixEditor.setEvents ({});
    resetCcsEditor.setEvents ({});
    legatoHoldSlider.setValue (1'000.0, juce::dontSendNotification);
    legatoIntervalsEditor.setText ("", juce::dontSendNotification);
    legatoUpToggle  .setToggleState (true,  juce::dontSendNotification);
    legatoDownToggle.setToggleState (true,  juce::dontSendNotification);
    shortOnsetPicker .setFromSchema (schemas::ShortOnsetConfig{});
    legatoOnsetPicker.setFromSchema (schemas::LegatoOnsetConfig{});
    sustainOnsetPicker.setFromSchema (schemas::SustainOnsetConfig{});
    overrideVelocitiesEditor .setText ({}, juce::dontSendNotification);
    overrideCc1Editor        .setText ({}, juce::dontSendNotification);
    overrideCc11Editor       .setText ({}, juce::dontSendNotification);
    overrideRepetitionsEditor.setText ({}, juce::dontSendNotification);
    overrideWarmupEditor     .setText ({}, juce::dontSendNotification);
    refreshOverridePlaceholders();
    statusLabel.setText ("Select an articulation on the left, or create a new one.",
                          juce::dontSendNotification);
    formDirty = false;
    updateFormState();
}

void ArticulationsPage::refreshOverridePlaceholders()
{
    const auto& d = project.data().measurementDefaults;
    overrideVelocitiesEditor.setTextToShowWhenEmpty (
        juce::String ("Inherit: ") + intsToCsv (d.velocities), theme::textDim());
    overrideCc1Editor.setTextToShowWhenEmpty (
        juce::String ("Inherit: ") + intsToCsv (d.cc1Values),  theme::textDim());
    overrideCc11Editor.setTextToShowWhenEmpty (
        juce::String ("Inherit: ") + intsToCsv (d.cc11Values), theme::textDim());
    overrideRepetitionsEditor.setTextToShowWhenEmpty (
        juce::String ("Inherit: ") + juce::String (d.repetitions), theme::textDim());
    overrideWarmupEditor.setTextToShowWhenEmpty (
        juce::String ("Inherit: ") + juce::String (d.warmupRepetitions), theme::textDim());
    // Empty editors otherwise wouldn't repaint themselves; nudge them.
    if (overrideVelocitiesEditor .isEmpty()) overrideVelocitiesEditor .repaint();
    if (overrideCc1Editor        .isEmpty()) overrideCc1Editor        .repaint();
    if (overrideCc11Editor       .isEmpty()) overrideCc11Editor       .repaint();
    if (overrideRepetitionsEditor.isEmpty()) overrideRepetitionsEditor.repaint();
    if (overrideWarmupEditor     .isEmpty()) overrideWarmupEditor     .repaint();
}

void ArticulationsPage::visibilityChanged()
{
    if (isVisible())
    {
        refreshOverridePlaceholders();
        updateFormState();
    }
}

void ArticulationsPage::loadIntoForm (int rowIndex)
{
    const auto files = project.articulationFiles();
    if (rowIndex < 0 || rowIndex >= static_cast<int> (files.size()))
    {
        clearForm();
        return;
    }
    const auto& file = files[static_cast<std::size_t> (rowIndex)];

    schemas::Articulation art;
    try
    {
        art = ArticulationFormIo::load (file);
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Could not load: ") + e.what(),
                              juce::dontSendNotification);
        return;
    }

    nameEditor   .setText (juce::String (art.name), juce::dontSendNotification);
    typeBox      .setSelectedId (static_cast<int> (art.type) + 1, juce::dontSendNotification);
    settleSlider .setValue (art.prefix.settleMs, juce::dontSendNotification);
    rangePicker  .setRange (art.range);
    {
        const int off = art.soundingOffsetSemitones;
        int id = 1;
        if      (off == -12) id = 2;
        else if (off ==  12) id = 3;
        else if (off ==  24) id = 4;
        else if (off !=   0)
        {
            // Preserve custom non-octave YAML offsets (e.g. -2, -7) cleanly.
            constexpr int kCustomId = 5;
            if (soundingOffsetBox.indexOfItemId (kCustomId) >= 0)
                soundingOffsetBox.changeItemText (kCustomId,
                    (off > 0 ? "+" : "") + juce::String (off) + " st (custom)");
            else
                soundingOffsetBox.addItem (
                    (off > 0 ? "+" : "") + juce::String (off) + " st (custom)", kCustomId);
            id = kCustomId;
        }
        soundingOffsetBox.setSelectedId (id, juce::dontSendNotification);
    }
    prefixEditor .setEvents (art.prefix.events);

    // Reset CCs are stored as `schemas::ResetCc` (controller + value); render
    // them via the prefix editor by lifting each into a CcEvent on channel 1,
    // carrying the user's comment along so it survives the round-trip.
    std::vector<schemas::MidiPrefixEvent> resetAsEvents;
    resetAsEvents.reserve (art.resetCcs.size());
    for (const auto& cc : art.resetCcs)
        resetAsEvents.emplace_back (schemas::CcEvent { 1, cc.controller, cc.value, cc.comment });
    resetCcsEditor.setEvents (resetAsEvents);

    // Make sure the legato block's visibility reflects the loaded type
    // BEFORE we drop new toggle states on it.  Setting setToggleState on a
    // hidden component had a tendency to leave the previously-drawn state
    // on screen until something else triggered a repaint.
    updateFormState();

    if (art.legato.has_value())
    {
        legatoHoldSlider.setValue (art.legato->holdFirstMs, juce::dontSendNotification);
        legatoIntervalsEditor.setText (intsToCsv (art.legato->intervals),
                                          juce::dontSendNotification);
        bool up = false, down = false;
        for (const auto d : art.legato->directions)
        {
            up   |= (d == schemas::LegatoDirection::Up);
            down |= (d == schemas::LegatoDirection::Down);
        }
        legatoUpToggle  .setToggleState (up,   juce::dontSendNotification);
        legatoDownToggle.setToggleState (down, juce::dontSendNotification);
    }
    else
    {
        legatoHoldSlider.setValue (1'000.0, juce::dontSendNotification);
        legatoIntervalsEditor.setText ("", juce::dontSendNotification);
        legatoUpToggle  .setToggleState (true, juce::dontSendNotification);
        legatoDownToggle.setToggleState (true, juce::dontSendNotification);
    }

    // The picker widgets own all kind-string-to-combo and slider-mapping
    // logic — feeding them the schema struct (or its default-constructed
    // value when the YAML doesn't carry one) is enough.
    shortOnsetPicker .setFromSchema (art.shortOnset .value_or (schemas::ShortOnsetConfig{}));
    legatoOnsetPicker.setFromSchema (art.legatoOnset.value_or (schemas::LegatoOnsetConfig{}));
    sustainOnsetPicker.setFromSchema (art.sustainOnset.value_or (schemas::SustainOnsetConfig{}));

    // Measurement overrides: empty editor = inherit.  Placeholder is
    // refreshed below from the project defaults so the user always sees
    // the value they'll get on save.
    overrideVelocitiesEditor.setText (
        art.velocitiesOverride.has_value() ? intsToCsv (*art.velocitiesOverride) : juce::String(),
        juce::dontSendNotification);
    overrideCc1Editor.setText (
        art.cc1Override.has_value() ? intsToCsv (*art.cc1Override) : juce::String(),
        juce::dontSendNotification);
    overrideCc11Editor.setText (
        art.cc11Override.has_value() ? intsToCsv (*art.cc11Override) : juce::String(),
        juce::dontSendNotification);
    overrideRepetitionsEditor.setText (
        art.repetitionsOverride.has_value() ? juce::String (*art.repetitionsOverride) : juce::String(),
        juce::dontSendNotification);
    overrideWarmupEditor.setText (
        art.warmupRepetitionsOverride.has_value() ? juce::String (*art.warmupRepetitionsOverride)
                                                   : juce::String(),
        juce::dontSendNotification);
    refreshOverridePlaceholders();

    // Force a redraw of the toggles so the new state is reflected even if
    // their setToggleState call decided nothing changed (e.g. when the
    // previous selection happened to leave the same boolean in place but
    // a different visual context — selection-highlight, enabled flag).
    legatoUpToggle  .repaint();
    legatoDownToggle.repaint();

    formDirty = false;
    statusLabel.setText ("Loaded " + file.getFileName(), juce::dontSendNotification);
    // Disable the Discard button now that the form matches disk again, and
    // repaint the row so the "•" prefix from `paintListBoxItem` clears.
    updateFormState();
    if (rowIndex >= 0)
        list.repaintRow (rowIndex);
    resized();
}

schemas::Articulation ArticulationsPage::collectFormValues() const
{
    schemas::Articulation art;
    art.name = nameEditor.getText().toStdString();

    switch (typeBox.getSelectedId())
    {
        case 1:  art.type = schemas::ArticulationType::Short;      break;
        case 3:  art.type = schemas::ArticulationType::Legato;     break;
        case 4:  art.type = schemas::ArticulationType::Trill;      break;
        case 5:  art.type = schemas::ArticulationType::FromPrefix; break;
        default: art.type = schemas::ArticulationType::Sustain;    break;
    }

    art.prefix.events    = prefixEditor.getEvents();
    art.prefix.settleMs  = juce::roundToInt (settleSlider.getValue());

    for (const auto& ev : resetCcsEditor.getEvents())
    {
        if (auto* cc = std::get_if<schemas::CcEvent> (&ev))
            art.resetCcs.push_back ({ cc->controller, cc->value, cc->comment });
        // Note + ProgramChange in the reset list are silently dropped: reset
        // CCs are CCs by definition.  The widget allows them but we filter
        // here so the YAML stays well-formed.
    }

    art.range = rangePicker.getRange();
    switch (soundingOffsetBox.getSelectedId())
    {
        case 2:  art.soundingOffsetSemitones = -12; break;
        case 3:  art.soundingOffsetSemitones =  12; break;
        case 4:  art.soundingOffsetSemitones =  24; break;
        case 5:  art.soundingOffsetSemitones = soundingOffsetBox.getText().getIntValue(); break;
        default: art.soundingOffsetSemitones =   0; break;
    }

    if (art.type == schemas::ArticulationType::Legato
        || art.type == schemas::ArticulationType::Trill)
    {
        schemas::LegatoConfig l;
        l.holdFirstMs = (art.type == schemas::ArticulationType::Trill)
                            ? 15
                            : juce::roundToInt (legatoHoldSlider.getValue());
        l.intervals   = common::csvToClampedInts (legatoIntervalsEditor.getText(), 1, 127);
        l.directions.clear();
        if (legatoUpToggle  .getToggleState()) l.directions.push_back (schemas::LegatoDirection::Up);
        if (legatoDownToggle.getToggleState()) l.directions.push_back (schemas::LegatoDirection::Down);
        art.legato = l;
    }
    if (art.type == schemas::ArticulationType::Short)
        art.shortOnset = shortOnsetPicker.toSchema();
    if (art.type == schemas::ArticulationType::Legato)
    {
        art.legatoOnset  = legatoOnsetPicker.toSchema();
        art.sustainOnset = sustainOnsetPicker.toSchema();
    }
    if (art.type == schemas::ArticulationType::Sustain
            || art.type == schemas::ArticulationType::Trill
            || art.type == schemas::ArticulationType::FromPrefix)
        art.sustainOnset = sustainOnsetPicker.toSchema();

    // Measurement-parameter overrides: empty editor = inherit (optional
    // stays nullopt).  Velocities CSV with at least one valid int becomes
    // an override; an all-whitespace string also inherits.
    if (const auto velocitiesText = overrideVelocitiesEditor.getText().trim();
        velocitiesText.isNotEmpty())
    {
        auto v = common::csvToClampedInts (velocitiesText, 1, 127);
        if (! v.empty())
            art.velocitiesOverride = std::move (v);
    }
    if (const auto cc1Text = overrideCc1Editor.getText().trim();
        cc1Text.isNotEmpty())
    {
        auto v = common::csvToClampedInts (cc1Text, -1, 127);
        if (! v.empty())
            art.cc1Override = std::move (v);
    }
    if (const auto cc11Text = overrideCc11Editor.getText().trim();
        cc11Text.isNotEmpty())
    {
        auto v = common::csvToClampedInts (cc11Text, -1, 127);
        if (! v.empty())
            art.cc11Override = std::move (v);
    }
    if (const auto repsText = overrideRepetitionsEditor.getText().trim();
        repsText.isNotEmpty())
    {
        if (const auto v = common::parseStrictInt (repsText); v.has_value())
            art.repetitionsOverride = std::max (1, *v);
    }
    if (const auto warmupText = overrideWarmupEditor.getText().trim();
        warmupText.isNotEmpty())
    {
        if (const auto v = common::parseStrictInt (warmupText); v.has_value())
            art.warmupRepetitionsOverride = std::max (0, *v);
    }
    return art;
}

bool ArticulationsPage::persistFormToDisk()
{
    if (selectedRow < 0 || selectedRow >= static_cast<int> (listEntries.size()))
        return false;

    const auto art         = collectFormValues();
    const auto currentFile = listEntries[static_cast<std::size_t> (selectedRow)].file;

    // A legato articulation with no intervals or no directions silently
    // expands to zero cells in the plan, which leaves the user staring at
    // a measurement that ran "successfully" without ever firing a legato
    // note.  Refuse the save with a specific reason so they fix it here.
    if (art.type == schemas::ArticulationType::Legato
        || art.type == schemas::ArticulationType::Trill)
    {
        const bool hasLegato     = art.legato.has_value();
        const bool hasIntervals  = hasLegato && ! art.legato->intervals.empty();
        const bool hasDirections = hasLegato && ! art.legato->directions.empty();
        if (! hasIntervals || ! hasDirections)
        {
            juce::StringArray problems;
            if (! hasIntervals)
                problems.add ("at least one interval (semitones)");
            if (! hasDirections)
                problems.add ("at least one direction (up and/or down)");
            statusLabel.setText (
                juce::String ("Can't save: ")
                    + (art.type == schemas::ArticulationType::Trill ? "trill" : "legato")
                    + " needs " + problems.joinIntoString (" and ") + ".",
                juce::dontSendNotification);
            return false;
        }
    }

    // Compute the desired filename from the form's `name` field so the
    // YAML on disk follows the user's chosen name (instead of staying
    // "untitled.yaml" forever).  We only rename when the new name actually
    // differs and the target sibling doesn't already exist; conflicting
    // names fall back to the current file name so the user never silently
    // overwrites another articulation.
    auto sanitised = juce::File::createLegalFileName (juce::String (art.name)).trim();
    if (sanitised.isEmpty())
        sanitised = "untitled";
    const auto desiredFilename = sanitised + ".yaml";

    juce::File targetFile = currentFile;
    if (desiredFilename != currentFile.getFileName())
    {
        const auto candidate = currentFile.getSiblingFile (desiredFilename);
        if (! candidate.existsAsFile())
            targetFile = candidate;
        // else: collision — keep current file, user can rename to something free.
    }

    try
    {
        if (targetFile != currentFile)
        {
            ArticulationFormIo::saveRenamed (currentFile, targetFile, art);
            statusLabel.setText (juce::String ("Saved as ") + targetFile.getFileName(),
                                  juce::dontSendNotification);
        }
        else
        {
            ArticulationFormIo::save (targetFile, art);
            statusLabel.setText ("Saved.", juce::dontSendNotification);
        }
        formDirty = false;
        // Explicitly disable the Discard button now that the form
        // matches disk again — refreshList() may not re-select the
        // current row (selection unchanged → no `selectedRowsChanged`),
        // which would otherwise leave the button stuck enabled.
        updateFormState();

        // Refresh + reselect the (possibly renamed) row so the list shows
        // the new display name and type badge immediately.
        refreshList();
        for (std::size_t i = 0; i < listEntries.size(); ++i)
        {
            if (listEntries[i].file.getFullPathName() == targetFile.getFullPathName())
            {
                selectedRow = static_cast<int> (i);
                selectRowSilently (selectedRow);
                break;
            }
        }

        if (onProjectMutated) onProjectMutated();
        return true;
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Save failed: ") + e.what(),
                              juce::dontSendNotification);
        return false;
    }
}

void ArticulationsPage::markDirty()
{
    const bool wasDirty = formDirty;
    formDirty = true;
    statusLabel.setText ("Unsaved changes.", juce::dontSendNotification);
    if (selectedRow >= 0)
        list.repaintRow (selectedRow);
    // Discard-changes button visibility depends on `formDirty`; the
    // first edit on a clean form needs to flip it from disabled to
    // enabled.  Cheap to call unconditionally, but skip when the dirty
    // flag was already set to avoid a redundant re-flow.
    if (! wasDirty)
        updateFormState();
}

void ArticulationsPage::refreshList()
{
    project.refresh();

    // Cache one ListEntry per articulation YAML.  Loading every YAML to read
    // its `name` and `type` fields is O(N file reads); for typical projects
    // (N < 50) this is well under a frame and avoids re-parsing on every paint.
    listEntries.clear();
    for (const auto& f : project.articulationFiles())
    {
        ListEntry e { f, f.getFileNameWithoutExtension(), schemas::ArticulationType::Sustain };
        try
        {
            const auto art = ArticulationFormIo::load (f);
            if (! art.name.empty())
                e.displayName = juce::String (art.name);
            e.type = art.type;
        }
        catch (...) { /* keep filename fallback */ }
        listEntries.push_back (std::move (e));
    }

    list.updateContent();
    list.repaint();
    if (selectedRow >= 0 && selectedRow < getNumRows())
    {
        selectRowSilently (selectedRow);
        updateFormState();
    }
    else
    {
        selectedRow = -1;
        selectRowSilently (-1);
        clearForm();
    }
}

// ── New / Duplicate / Delete ─────────────────────────────────────────────────

void ArticulationsPage::createNewArticulation()
{
    const auto dir = project.root().getChildFile ("articulations");
    dir.createDirectory();

    juce::String stem = "untitled";
    juce::File   path;
    int          n = 1;
    do
    {
        path = dir.getChildFile (stem + (n == 1 ? "" : "-" + juce::String (n)) + ".yaml");
        ++n;
    } while (path.existsAsFile() && n < 1'000);

    schemas::Articulation art;
    art.name = path.getFileNameWithoutExtension().toStdString();
    art.type = schemas::ArticulationType::Sustain;

    try
    {
        ArticulationFormIo::save (path, art);
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Could not create: ") + e.what(),
                              juce::dontSendNotification);
        return;
    }

    refreshList();
    project::ProjectIO::save (project);
    if (onProjectMutated) onProjectMutated();

    // Select the new file.
    const auto files = project.articulationFiles();
    for (std::size_t i = 0; i < files.size(); ++i)
    {
        if (files[i].getFullPathName() == path.getFullPathName())
        {
            list.selectRow (static_cast<int> (i));
            break;
        }
    }
}

void ArticulationsPage::duplicateSelected()
{
    const auto files = project.articulationFiles();
    if (selectedRow < 0 || selectedRow >= static_cast<int> (files.size()))
        return;

    const auto src = files[static_cast<std::size_t> (selectedRow)];
    auto dst = src.getNonexistentSibling (true);

    try
    {
        io::YamlIO::duplicate (src, dst,
                                  dst.getFileNameWithoutExtension().toStdString());
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Duplicate failed: ") + e.what(),
                              juce::dontSendNotification);
        return;
    }

    refreshList();
    project::ProjectIO::save (project);
    if (onProjectMutated) onProjectMutated();
}

void ArticulationsPage::deleteSelected()
{
    if (selectedRow < 0 || selectedRow >= static_cast<int> (listEntries.size()))
        return;

    const auto targetFile  = listEntries[static_cast<std::size_t> (selectedRow)].file;
    const auto displayName = listEntries[static_cast<std::size_t> (selectedRow)].displayName;

    juce::Component::SafePointer<ArticulationsPage> self (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::WarningIcon)
            .withTitle ("Delete articulation")
            .withMessage (juce::String ("Delete \"") + displayName + "\" ("
                          + targetFile.getFileName() + ")?  This cannot be undone.")
            .withButton (juce::MessageBoxButtonOptions ("Delete", 1))
            .withButton (juce::MessageBoxButtonOptions ("Cancel", 0)
                             .withRole (juce::MessageBoxButtonRole::cancel)),
        [self, targetFile] (int result)
        {
            if (self == nullptr || result != 1)
                return;

            targetFile.deleteFile();
            self->formDirty   = false;
            self->selectedRow = -1;
            self->refreshList();
            project::ProjectIO::save (self->project);
            self->statusLabel.setText ("Deleted " + targetFile.getFileName() + ".",
                                       juce::dontSendNotification);
            if (self->onProjectMutated)
                self->onProjectMutated();
        });
}

void ArticulationsPage::deleteAll()
{
    if (listEntries.empty())
        return;

    const int count = static_cast<int> (listEntries.size());
    std::vector<juce::File> filesToDelete;
    filesToDelete.reserve (listEntries.size());
    for (const auto& entry : listEntries)
        filesToDelete.push_back (entry.file);

    juce::Component::SafePointer<ArticulationsPage> self (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::WarningIcon)
            .withTitle ("Delete all articulations")
            .withMessage ("Delete all " + juce::String (count)
                          + " configured articulation" + (count == 1 ? "" : "s")
                          + "?  This cannot be undone.")
            .withButton (juce::MessageBoxButtonOptions ("Delete All", 1))
            .withButton (juce::MessageBoxButtonOptions ("Cancel", 0)
                             .withRole (juce::MessageBoxButtonRole::cancel)),
        [self, files = std::move (filesToDelete)] (int result)
        {
            if (self == nullptr || result != 1)
                return;

            int deleted = 0;
            for (const auto& f : files)
                if (f.deleteFile())
                    ++deleted;

            self->formDirty   = false;
            self->selectedRow = -1;
            self->refreshList();
            project::ProjectIO::save (self->project);
            self->statusLabel.setText (
                "Deleted " + juce::String (deleted) + " articulation"
                    + (deleted == 1 ? "" : "s") + ".",
                juce::dontSendNotification);
            if (self->onProjectMutated)
                self->onProjectMutated();
        });
}

void ArticulationsPage::copyRangeAndResetCcsToAll()
{
    if (selectedRow < 0 || selectedRow >= static_cast<int> (listEntries.size()))
        return;

    const int otherCount = static_cast<int> (listEntries.size()) - 1;
    if (otherCount <= 0)
        return;

    const auto sourceFile = listEntries[static_cast<std::size_t> (selectedRow)].file;
    const auto current    = collectFormValues();
    const auto range      = current.range;
    const auto resetCcs   = current.resetCcs;

    const auto rangeText = widgets::MidiEventListEditor::formatMidiNote (range.low)
                         + app::utf8 (u8" – ")
                         + widgets::MidiEventListEditor::formatMidiNote (range.high);
    const auto ccCount = static_cast<int> (resetCcs.size());

    juce::Component::SafePointer<ArticulationsPage> self (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::QuestionIcon)
            .withTitle ("Copy Range & Reset CCs to All")
            .withMessage (
                juce::String ("Copy playable range (") + rangeText
                + ", step " + juce::String (range.step) + " st) and "
                + juce::String (ccCount) + " Reset CC" + (ccCount == 1 ? "" : "s")
                + " to all " + juce::String (otherCount) + " other articulation"
                + (otherCount == 1 ? "" : "s") + " in this project?")
            .withButton (juce::MessageBoxButtonOptions ("Apply to All", 1).withPreferredAction())
            .withButton (juce::MessageBoxButtonOptions ("Cancel", 0)
                             .withRole (juce::MessageBoxButtonRole::cancel)),
        [self, sourceFile, range, resetCcs] (int result)
        {
            if (self == nullptr || result != 1)
                return;

            std::vector<juce::File> allFiles;
            allFiles.reserve (self->listEntries.size());
            for (const auto& entry : self->listEntries)
                allFiles.push_back (entry.file);

            const auto outcome = ArticulationFormIo::copyRangeAndResetCcsToAll (
                sourceFile, allFiles, range, resetCcs);

            self->statusLabel.setText (
                juce::String ("Copied range & Reset CCs to ")
                    + juce::String (outcome.updated) + " articulation"
                    + (outcome.updated == 1 ? "" : "s")
                    + (outcome.failed > 0
                           ? juce::String (" (") + juce::String (outcome.failed) + " failed)"
                           : juce::String())
                    + ".",
                juce::dontSendNotification);

            if (self->onProjectMutated)
                self->onProjectMutated();
        });
}

// ── Import ──────────────────────────────────────────────────────────────────

namespace
{

/** Modal pick-list shown after the user chose a source project root.  One
 *  checkbox per articulation YAML in `<root>/articulations/`, plus
 *  Select-All / Cancel / Import.  Calls @p onImport with the user's
 *  selection when they hit Import.  Lives until DialogWindow closes. */
class ImportArticulationsList : public juce::Component
{
public:
    ImportArticulationsList (juce::File sourceProjectRoot,
                              std::function<void (std::vector<juce::File>)> onImportCb)
        : root (std::move (sourceProjectRoot)), onImport (std::move (onImportCb))
    {
        const auto dir = root.getChildFile ("articulations");
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*.yaml"))
        {
            // Show the YAML's `name:` field if we can parse it; fall back to
            // the file name otherwise.  Best-effort — parse failure just
            // surfaces the filename.
            juce::String label = f.getFileNameWithoutExtension();
            try
            {
                const auto art = ArticulationFormIo::load (f);
                if (! art.name.empty())
                    label = juce::String (art.name);
            }
            catch (...) { /* keep filename */ }
            entries.push_back ({ f, label, /*toggle*/ nullptr });
        }
        std::sort (entries.begin(), entries.end(),
                     [] (const Entry& a, const Entry& b)
                     { return a.label.compareNatural (b.label) < 0; });

        for (auto& e : entries)
        {
            e.toggle = std::make_unique<juce::ToggleButton> (e.label);
            e.toggle->setToggleState (true, juce::dontSendNotification);
            e.toggle->setColour (juce::ToggleButton::textColourId, theme::text());
            addAndMakeVisible (*e.toggle);
        }

        statusLabel.setColour (juce::Label::textColourId, theme::textDim());
        statusLabel.setFont (juce::FontOptions (12.0f));
        statusLabel.setText (
            entries.empty()
                ? juce::String ("No articulations found in this project.")
                : juce::String (entries.size())
                      + (entries.size() == 1 ? " articulation found." : " articulations found."),
            juce::dontSendNotification);
        addAndMakeVisible (statusLabel);

        selectAllButton.onClick = [this] { setAll (true);  };
        selectNoneButton.onClick = [this] { setAll (false); };
        addAndMakeVisible (selectAllButton);
        addAndMakeVisible (selectNoneButton);

        importBtn.onClick = [this]
        {
            std::vector<juce::File> picked;
            for (const auto& e : entries)
                if (e.toggle->getToggleState())
                    picked.push_back (e.file);
            if (onImport) onImport (std::move (picked));
            if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
                dw->exitModalState (1);
        };
        cancelBtn.onClick = [this]
        {
            if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
                dw->exitModalState (0);
        };
        importBtn.setEnabled (! entries.empty());
        addAndMakeVisible (importBtn);
        addAndMakeVisible (cancelBtn);

        setSize (420, juce::jmin (520,
                                       80 + 32 + 24
                                           + static_cast<int> (entries.size()) * 24));
    }

    void paint (juce::Graphics& g) override { g.fillAll (theme::bg()); }

    void resized() override
    {
        auto b = getLocalBounds().reduced (12);
        statusLabel.setBounds (b.removeFromTop (20));
        b.removeFromTop (4);

        auto selectRow = b.removeFromTop (24);
        selectAllButton .setBounds (selectRow.removeFromLeft (90));
        selectRow.removeFromLeft (6);
        selectNoneButton.setBounds (selectRow.removeFromLeft (90));
        b.removeFromTop (8);

        auto buttons = b.removeFromBottom (32);
        cancelBtn.setBounds (buttons.removeFromRight (90));
        buttons.removeFromRight (8);
        importBtn.setBounds (buttons.removeFromRight (90));
        b.removeFromBottom (8);

        for (auto& e : entries)
            e.toggle->setBounds (b.removeFromTop (22));
    }

private:
    void setAll (bool on)
    {
        for (auto& e : entries) e.toggle->setToggleState (on, juce::dontSendNotification);
    }

    struct Entry
    {
        juce::File                          file;
        juce::String                        label;
        std::unique_ptr<juce::ToggleButton> toggle;
    };

    juce::File                  root;
    std::vector<Entry>          entries;
    std::function<void (std::vector<juce::File>)> onImport;
    juce::Label      statusLabel;
    juce::TextButton selectAllButton  { "Select all"  };
    juce::TextButton selectNoneButton { "Select none" };
    juce::TextButton importBtn { "Import" };
    juce::TextButton cancelBtn { "Cancel" };
};

}  // namespace

void ArticulationsPage::launchImportDialog()
{
    // Filter pattern must be a non-empty wildcard — the empty string
    // confuses NSOpenPanel on macOS (the XPC view-bridge silently times
    // out, "Connection interrupted" in the log) and the chooser never
    // appears.  "*" matches everything but keeps the dialog in a sane
    // state.
    importChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Pick a project to import articulations from…"),
        project.root().getParentDirectory(),
        "*");

    juce::Component::SafePointer<ArticulationsPage> safeThis (this);
    importChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis] (const juce::FileChooser& fc)
        {
            if (safeThis == nullptr)
                return;
            const auto sourceRoot = fc.getResult();
            if (! sourceRoot.isDirectory())
                return;

            // Refuse silently when the user picks the *current* project —
            // every YAML would be a same-name collision and the import
            // wouldn't add anything.
            if (sourceRoot.getFullPathName() == safeThis->project.root().getFullPathName())
            {
                safeThis->statusLabel.setText (
                    app::utf8 (u8"That's this project — pick a different one to import from."),
                    juce::dontSendNotification);
                return;
            }

            auto* picker = new ImportArticulationsList (
                sourceRoot,
                [safeThis] (std::vector<juce::File> chosen)
                {
                    if (safeThis != nullptr)
                        safeThis->importArticulationFiles (chosen);
                });

            juce::DialogWindow::LaunchOptions opts;
            opts.dialogTitle                  = "Import articulations";
            opts.content.setOwned (picker);
            opts.componentToCentreAround       = safeThis.getComponent();
            opts.escapeKeyTriggersCloseButton = true;
            opts.useNativeTitleBar             = true;
            opts.resizable                     = false;
            opts.dialogBackgroundColour        = theme::bg();
            opts.launchAsync();
        });
}

void ArticulationsPage::importArticulationFiles (const std::vector<juce::File>& sources)
{
    if (sources.empty())
    {
        statusLabel.setText (app::utf8 (u8"Nothing selected — no articulations imported."),
                              juce::dontSendNotification);
        return;
    }

    const auto dstDir = project.root().getChildFile ("articulations");
    dstDir.createDirectory();

    int copied = 0;
    int failed = 0;
    juce::File lastImported;
    for (const auto& src : sources)
    {
        // First-choice destination: same filename.  Collisions get
        // `-2`, `-3`, … via JUCE's getNonexistentSibling.
        auto dst = dstDir.getChildFile (src.getFileName());
        if (dst.existsAsFile())
            dst = dst.getNonexistentSibling (true);

        if (src.copyFileTo (dst))
        {
            ++copied;
            lastImported = dst;
        }
        else
        {
            ++failed;
        }
    }

    refreshList();
    project::ProjectIO::save (project);
    if (onProjectMutated) onProjectMutated();

    // Select the most-recently-copied row so the user lands on something
    // they just imported, not on an unrelated row.
    if (lastImported.existsAsFile())
    {
        const auto files = project.articulationFiles();
        for (std::size_t i = 0; i < files.size(); ++i)
        {
            if (files[i].getFullPathName() == lastImported.getFullPathName())
            {
                list.selectRow (static_cast<int> (i));
                break;
            }
        }
    }

    statusLabel.setText (
        juce::String ("Imported ") + juce::String (copied) + " articulation"
            + (copied == 1 ? "" : "s")
            + (failed > 0 ? juce::String (" (") + juce::String (failed) + " failed)"
                          : juce::String()) + ".",
        juce::dontSendNotification);
}

void ArticulationsPage::launchFindRangesDialog()
{
    if (listEntries.empty())
        return;

    if (pluginManager == nullptr || pluginManager->getPluginIds().empty())
    {
        statusLabel.setText (
            app::utf8 (u8"Load a plugin on the Configure tab before probing ranges."),
            juce::dontSendNotification);
        return;
    }

    juce::Component::SafePointer<ArticulationsPage> safeThis (this);
    confirmDiscardIfDirty (
        app::utf8 (u8"This articulation has unsaved changes.  "
                   u8"Save them before probing playable ranges?"),
        [safeThis] (bool proceed)
        {
            if (safeThis == nullptr || ! proceed)
                return;

            auto* dialog = new widgets::FindRangesDialog (
                safeThis->project,
                safeThis->pluginManager,
                [safeThis]
                {
                    if (safeThis == nullptr)
                        return;
                    const int prevRow = safeThis->selectedRow;
                    safeThis->refreshList();
                    if (prevRow >= 0 && prevRow < safeThis->getNumRows())
                    {
                        safeThis->selectedRow = prevRow;
                        safeThis->selectRowSilently (prevRow);
                        safeThis->loadIntoForm (prevRow);
                    }
                    safeThis->statusLabel.setText (
                        "Updated playable ranges.",
                        juce::dontSendNotification);
                    if (safeThis->onProjectMutated)
                        safeThis->onProjectMutated();
                });

            juce::DialogWindow::LaunchOptions opts;
            opts.dialogTitle                  = "Find Playable Ranges";
            opts.content.setOwned (dialog);
            opts.componentToCentreAround       = safeThis.getComponent();
            opts.escapeKeyTriggersCloseButton = true;
            opts.useNativeTitleBar             = true;
            opts.resizable                     = true;
            opts.dialogBackgroundColour        = theme::bg();
            opts.launchAsync();
        });
}

void ArticulationsPage::launchExpressionMapImportDialog()
{
    importChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Choose an Expression Map (.expressionmap) or Logic Pro Articulation Set (.plist)"),
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
        "*.expressionmap;*.plist;*.xml");

    juce::Component::SafePointer<ArticulationsPage> safeThis (this);
    importChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectFiles,
        [safeThis] (const juce::FileChooser& fc)
        {
            if (safeThis == nullptr)
                return;

            const auto chosenFile = fc.getResult();
            if (! chosenFile.existsAsFile())
                return;

            auto parsed = io::ExpressionMapIO::load (chosenFile);
            if (! parsed.ok() || parsed.slots.empty())
            {
                const auto msg = ! parsed.ok()
                                     ? parsed.errorMessage
                                     : juce::String ("No importable articulation slots were found in this expression map.");
                juce::AlertWindow::showAsync (
                    juce::MessageBoxOptions()
                        .withIconType (juce::MessageBoxIconType::WarningIcon)
                        .withTitle ("Expression Map Import")
                        .withMessage (msg)
                        .withButton ("OK", 0),
                    nullptr);
                return;
            }

            auto* dialog = new widgets::ExpressionMapImportDialog (
                safeThis->project,
                safeThis->pluginManager,
                std::move (parsed),
                [safeThis]
                {
                    if (safeThis == nullptr)
                        return;
                    safeThis->refreshList();
                    if (safeThis->onProjectMutated)
                        safeThis->onProjectMutated();
                });

            juce::DialogWindow::LaunchOptions opts;
            opts.dialogTitle                  = "Import Expression Map / Articulation Set";
            opts.content.setOwned (dialog);
            opts.componentToCentreAround       = safeThis.getComponent();
            opts.escapeKeyTriggersCloseButton = true;
            opts.useNativeTitleBar             = true;
            opts.resizable                     = true;
            opts.dialogBackgroundColour        = theme::bg();
            opts.launchAsync();
        });
}

}  // namespace vstdelayest::ui::pages
