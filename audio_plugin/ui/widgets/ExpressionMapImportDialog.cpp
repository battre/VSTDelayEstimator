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
#include "ExpressionMapImportDialog.h"

#include <algorithm>
#include <utility>

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../check/RoundRobinCheck.h"
#include "../../io/YamlIO.h"
#include "../../measure/DynamicsProber.h"
#include "../../measure/MidiBuilders.h"
#include "../../measure/OfflineRenderer.h"
#include "../../measure/PlanExpansion.h"
#include "../../measure/RangeProber.h"
#include "../../project/ProjectIO.h"
#include "../pages/ArticulationFormIo.h"

namespace vstdelayest::ui::widgets
{

namespace
{
namespace expr_map_dialog_detail
{

constexpr int kColCheck  = 1;
constexpr int kColName   = 2;
constexpr int kColType   = 3;
constexpr int kColVel    = 4;
constexpr int kColCc1    = 5;
constexpr int kColPrefix = 6;
constexpr int kColStatus = 7;
constexpr int kStepAutoId = 100;

int axisChoiceToId (ExpressionMapImportDialog::AxisChoice c) noexcept
{
    using AC = ExpressionMapImportDialog::AxisChoice;
    switch (c)
    {
        case AC::All:      return 2;
        case AC::One:      return 3;
        case AC::DontSend: return 4;
        case AC::Auto:
        default:           return 1;
    }
}

ExpressionMapImportDialog::AxisChoice idToAxisChoice (int id) noexcept
{
    using AC = ExpressionMapImportDialog::AxisChoice;
    switch (id)
    {
        case 2:  return AC::All;
        case 3:  return AC::One;
        case 4:  return AC::DontSend;
        default: return AC::Auto;
    }
}

class AxisChoiceCell final : public juce::Component
{
public:
    explicit AxisChoiceCell (bool allowDontSend)
    {
        combo.addItem ("Auto", 1);
        combo.addItem ("All",  2);
        combo.addItem ("Max",  3);
        if (allowDontSend)
            combo.addItem ("Off (-1)", 4);
        combo.onChange = [this]
        {
            if (onChange)
                onChange (idToAxisChoice (combo.getSelectedId()));
        };
        addAndMakeVisible (combo);
    }

    void setState (ExpressionMapImportDialog::AxisChoice choice, bool enabled,
                   std::function<void (ExpressionMapImportDialog::AxisChoice)> cb)
    {
        onChange = nullptr;
        combo.setSelectedId (axisChoiceToId (choice), juce::dontSendNotification);
        combo.setEnabled (enabled);
        onChange = std::move (cb);
    }

    void resized() override { combo.setBounds (getLocalBounds().reduced (2, 2)); }

private:
    juce::ComboBox combo;
    std::function<void (ExpressionMapImportDialog::AxisChoice)> onChange;
};

int typeToComboId (schemas::ArticulationType t) noexcept
{
    switch (t)
    {
        case schemas::ArticulationType::Short:      return 1;
        case schemas::ArticulationType::Sustain:    return 2;
        case schemas::ArticulationType::Legato:     return 3;
        case schemas::ArticulationType::Trill:      return 4;
        case schemas::ArticulationType::FromPrefix: return 2;
    }
    return 2;
}

schemas::ArticulationType comboIdToType (int id) noexcept
{
    switch (id)
    {
        case 1:  return schemas::ArticulationType::Short;
        case 3:  return schemas::ArticulationType::Legato;
        case 4:  return schemas::ArticulationType::Trill;
        default: return schemas::ArticulationType::Sustain;
    }
}

juce::String profileDisplayName (const std::string& name)
{
    const auto norm = schemas::normalizeSamplingProfileName (name);
    if (norm == "full")     return "Full";
    if (norm == "smart")    return "Smart (high-fidelity)";
    if (norm == "balanced") return "Balanced";
    if (norm == "survey")   return "Survey (fast)";
    return juce::String::fromUTF8 (name.c_str());
}

juce::String formatNoteShort (int midiNote)
{
    return juce::MidiMessage::getMidiNoteName (
        std::clamp (midiNote, 0, 127), /*useSharps*/ true, /*includeOctave*/ true, /*middleC*/ 4);
}

juce::String formatIntList (const std::vector<int>& vals)
{
    juce::StringArray parts;
    for (const int v : vals)
        parts.add (juce::String (v));
    return parts.joinIntoString (", ");
}

std::optional<std::vector<int>> parseMidiIntList (const juce::String& text,
                                                  int minVal, int maxVal)
{
    const auto trimmed = text.trim();
    if (trimmed.isEmpty())
        return std::nullopt;

    std::vector<int> out;
    juce::StringArray tokens;
    tokens.addTokens (trimmed, ",", "");
    for (const auto& rawTok : tokens)
    {
        const auto tok = rawTok.trim();
        if (tok.isEmpty())
            continue;
        bool valid = true;
        int  start = 0;
        if (tok[0] == '+' || tok[0] == '-')
            start = 1;
        if (start >= tok.length())
            valid = false;
        for (int i = start; valid && i < tok.length(); ++i)
            if (! juce::CharacterFunctions::isDigit (tok[i]))
                valid = false;
        if (! valid)
            continue;

        const int clamped = juce::jlimit (minVal, maxVal, tok.getIntValue());
        if (std::find (out.begin(), out.end(), clamped) == out.end())
            out.push_back (clamped);
    }

    if (out.empty())
        return std::nullopt;
    return out;
}

class CheckCell final : public juce::Component
{
public:
    CheckCell()
    {
        toggle.onClick = [this]
        {
            if (onToggled)
                onToggled (toggle.getToggleState());
        };
        addAndMakeVisible (toggle);
    }

    void resized() override
    {
        auto b = getLocalBounds();
        toggle.setBounds (b.withSizeKeepingCentre (24, 24));
    }

    void setState (bool checked, bool enabled, std::function<void (bool)> cb)
    {
        onToggled = nullptr;
        toggle.setToggleState (checked, juce::dontSendNotification);
        toggle.setEnabled (enabled);
        onToggled = std::move (cb);
    }

private:
    juce::ToggleButton         toggle;
    std::function<void (bool)> onToggled;
};

class TypeCell final : public juce::Component
{
public:
    TypeCell()
    {
        combo.addItem ("Short",           1);
        combo.addItem ("Sustain",         2);
        combo.addItem ("Legato",          3);
        combo.addItem ("Trill (2 notes)", 4);
        combo.onChange = [this]
        {
            if (onChanged)
                onChanged (comboIdToType (combo.getSelectedId()));
        };
        addAndMakeVisible (combo);
    }

    void resized() override
    {
        combo.setBounds (getLocalBounds().reduced (2, 2));
    }

    void setState (schemas::ArticulationType t, bool enabled,
                   std::function<void (schemas::ArticulationType)> cb)
    {
        onChanged = nullptr;
        combo.setSelectedId (typeToComboId (t), juce::dontSendNotification);
        combo.setEnabled (enabled);
        onChanged = std::move (cb);
    }

private:
    juce::ComboBox                                  combo;
    std::function<void (schemas::ArticulationType)> onChanged;
};

}  // namespace expr_map_dialog_detail
}  // namespace

ExpressionMapImportDialog::ExpressionMapImportDialog (project::Project&             p,
                                                      hosting::HostedPluginManager* m,
                                                      io::ParsedExpressionMap       parsedMap,
                                                      std::function<void()>         onDone)
    : project (p),
      manager (m),
      parsed (std::move (parsedMap)),
      onImportCompleted (std::move (onDone))
{
    rows.reserve (parsed.slots.size());
    for (const auto& s : parsed.slots)
    {
        SlotRow r;
        r.slot          = s;
        r.prefixSummary = io::ExpressionMapIO::formatPrefixSummary (s.prefix);
        r.chosenType    = s.suggestedType;
        if (measure::prefixSetsController (s.prefix, 1))
            r.cc1Choice = AxisChoice::DontSend;
        r.selected      = true;
        rows.push_back (std::move (r));
    }

    // Header
    titleLabel.setColour (juce::Label::textColourId, theme::text());
    titleLabel.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    const auto headerName = parsed.mapName.isNotEmpty() ? parsed.mapName : juce::String ("Expression Map");
    titleLabel.setText (
        headerName + app::utf8 (u8" — ") + juce::String (rows.size())
            + (rows.size() == 1 ? " articulation" : " articulations"),
        juce::dontSendNotification);
    addAndMakeVisible (titleLabel);

    subtitleLabel.setColour (juce::Label::textColourId, theme::textDim());
    subtitleLabel.setFont (juce::FontOptions (12.0f));
    subtitleLabel.setText ("Supports Cubase Expression Maps (.expressionmap) and Logic Pro Articulation Sets (.plist).",
                           juce::dontSendNotification);
    addAndMakeVisible (subtitleLabel);

    multiChannelWarning.setColour (juce::Label::backgroundColourId, juce::Colour (0x33e0a458));
    multiChannelWarning.setColour (juce::Label::outlineColourId,    juce::Colour (0xffe0a458));
    multiChannelWarning.setColour (juce::Label::textColourId,       juce::Colour (0xfff6c77d));
    multiChannelWarning.setFont (juce::FontOptions (12.0f));
    multiChannelWarning.setText (
        "Note: this map uses multiple MIDI channels (-MC); single-channel keyswitch/CC prefixes are imported.",
        juce::dontSendNotification);
    multiChannelWarning.setVisible (parsed.hasMultiChannel);
    addChildComponent (multiChannelWarning);

    // Filter toolbar
    filterLabel.setColour (juce::Label::textColourId, theme::text());
    filterLabel.setFont (juce::FontOptions (13.0f));
    filterLabel.setText ("Filter:", juce::dontSendNotification);
    addAndMakeVisible (filterLabel);

    filterEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
    filterEditor.setColour (juce::TextEditor::textColourId,       theme::text());
    filterEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
    filterEditor.setTextToShowWhenEmpty ("Filter by name or MIDI prefix...", theme::textDim());
    filterEditor.onTextChange = [this] { rebuildFilter(); };
    addAndMakeVisible (filterEditor);

    selectAllButton      .onClick = [this] { selectAll(); };
    selectNoneButton     .onClick = [this] { selectNone(); };
    selectVisibleButton  .onClick = [this] { selectVisible(); };
    deselectVisibleButton.onClick = [this] { deselectVisible(); };
    addAndMakeVisible (selectAllButton);
    addAndMakeVisible (selectNoneButton);
    addAndMakeVisible (selectVisibleButton);
    addAndMakeVisible (deselectVisibleButton);

    selectedCountLabel.setColour (juce::Label::textColourId, theme::textDim());
    selectedCountLabel.setFont (juce::FontOptions (12.0f));
    selectedCountLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (selectedCountLabel);

    // Table
    auto& header = table.getHeader();
    header.addColumn ("",            expr_map_dialog_detail::kColCheck,   34);
    header.addColumn ("Name",        expr_map_dialog_detail::kColName,   175);
    header.addColumn ("Type",        expr_map_dialog_detail::kColType,    90);
    header.addColumn ("Vel",         expr_map_dialog_detail::kColVel,     82);
    header.addColumn ("CC1",         expr_map_dialog_detail::kColCc1,     96);
    header.addColumn ("MIDI Prefix", expr_map_dialog_detail::kColPrefix, 190);
    header.addColumn ("Status",      expr_map_dialog_detail::kColStatus, 170);
    table.setColour (juce::ListBox::backgroundColourId, theme::surface());
    table.setHeaderHeight (24);
    table.setRowHeight (26);
    addAndMakeVisible (table);

    // Options panel
    modeLabel.setColour (juce::Label::textColourId, theme::text());
    modeLabel.setFont (juce::FontOptions (13.0f));
    modeLabel.setText ("Import mode:", juce::dontSendNotification);
    addAndMakeVisible (modeLabel);

    modeBox.addItem ("Add / update matching names (preserve existing delays)", 1);
    modeBox.addItem ("Replace all existing articulations", 2);
    modeBox.setSelectedId (1, juce::dontSendNotification);
    addAndMakeVisible (modeBox);

    profileLabel.setColour (juce::Label::textColourId, theme::text());
    profileLabel.setFont (juce::FontOptions (13.0f));
    profileLabel.setText ("Profile:", juce::dontSendNotification);
    addAndMakeVisible (profileLabel);

    userProfiles = schemas::loadUserSamplingProfiles();
    profileNames = schemas::builtInSamplingProfileNames();
    for (const auto& [name, cfg] : userProfiles)
    {
        juce::ignoreUnused (cfg);
        if (! schemas::isBuiltInSamplingProfile (name))
            profileNames.push_back (name);
    }
    for (std::size_t i = 0; i < profileNames.size(); ++i)
        profileBox.addItem (expr_map_dialog_detail::profileDisplayName (profileNames[i]),
                            static_cast<int> (i) + 1);
    profileBox.setSelectedId (1, juce::dontSendNotification);
    profileBox.setTooltip (
        "Sampling density profile (Full, Balanced, Survey, or custom profiles from profiles.yaml).");
    profileBox.onChange = [this] { applySelectedProfileToControls(); };
    addAndMakeVisible (profileBox);

    stepLabel.setColour (juce::Label::textColourId, theme::text());
    stepLabel.setFont (juce::FontOptions (13.0f));
    stepLabel.setText ("Step:", juce::dontSendNotification);
    addAndMakeVisible (stepLabel);

    stepBox.addItem ("Auto (4-7 semi)", expr_map_dialog_detail::kStepAutoId);
    stepBox.addItem ("1 (every note)",  1);
    stepBox.addItem ("2 (whole tones)", 2);
    stepBox.addItem ("3 (minor 3rds)",  3);
    stepBox.addItem ("4 (major 3rds)",  4);
    stepBox.addItem ("6 (tritones)",    6);
    stepBox.addItem ("7 (fifths)",      7);
    stepBox.addItem ("12 (octaves)",   12);
    stepBox.setSelectedId (expr_map_dialog_detail::kStepAutoId, juce::dontSendNotification);
    stepBox.setTooltip ("Semitone spacing between measured notes in each articulation's playable range.");
    addAndMakeVisible (stepBox);

    const auto& mDef = project.data().measurementDefaults;
    auto styleOverrideField = [&] (juce::Label& lbl, const juce::String& title,
                                   juce::TextEditor& ed, const juce::String& placeholder,
                                   const juce::String& tooltip)
    {
        lbl.setColour (juce::Label::textColourId, theme::text());
        lbl.setFont (juce::FontOptions (13.0f));
        lbl.setText (title, juce::dontSendNotification);
        addAndMakeVisible (lbl);

        ed.setColour (juce::TextEditor::backgroundColourId, theme::surface());
        ed.setColour (juce::TextEditor::textColourId,       theme::text());
        ed.setColour (juce::TextEditor::outlineColourId,    theme::border());
        ed.setTextToShowWhenEmpty (placeholder, theme::textDim());
        ed.setTooltip (tooltip);
        addAndMakeVisible (ed);
    };

    styleOverrideField (
        velocitiesLabel, "Velocities:", velocitiesEditor,
        "Inherit (" + expr_map_dialog_detail::formatIntList (mDef.velocities) + ")",
        "Optional comma-separated MIDI velocities (1-127), e.g. 40, 80, 110. Leave blank to inherit project defaults.");
    styleOverrideField (
        cc1Label, "CC1:", cc1Editor,
        "Inherit (" + expr_map_dialog_detail::formatIntList (mDef.cc1Values) + ")",
        "Optional comma-separated CC1 (Mod Wheel) values (0-127, or -1 to leave untouched). Leave blank to inherit project defaults.");
    styleOverrideField (
        cc11Label, "CC11:", cc11Editor,
        "Inherit (" + expr_map_dialog_detail::formatIntList (mDef.cc11Values) + ")",
        "Optional comma-separated CC11 (Expression) values (0-127, or -1 to leave untouched). Leave blank to inherit project defaults.");

    cc1OffForShortsButton.setTooltip (
        "Set CC1 to Off (-1) on every Short articulation (useful for libraries like CSS where CC1 switches short articulations).");
    cc1OffForShortsButton.onClick = [this] { setCc1OffForShorts(); };
    addAndMakeVisible (cc1OffForShortsButton);

    const bool hasPlugin = (firstLoadedPluginId() != 0);
    probeRangeToggle        .setColour (juce::ToggleButton::textColourId, theme::text());
    probeRrToggle           .setColour (juce::ToggleButton::textColourId, theme::text());
    pruneDynamicsToggle     .setColour (juce::ToggleButton::textColourId, theme::text());
    probeVelocityZonesToggle.setColour (juce::ToggleButton::textColourId, theme::text());
    muteOutputToggle        .setColour (juce::ToggleButton::textColourId, theme::text());
    probeRangeToggle        .setToggleState (hasPlugin, juce::dontSendNotification);
    probeRrToggle           .setToggleState (hasPlugin, juce::dontSendNotification);
    pruneDynamicsToggle     .setToggleState (hasPlugin, juce::dontSendNotification);
    probeVelocityZonesToggle.setToggleState (hasPlugin, juce::dontSendNotification);
    muteOutputToggle        .setToggleState (true,      juce::dontSendNotification);
    pruneDynamicsToggle.setTooltip (
        "Probes 3 notes with repeated hits to detect whether Velocity and CC1 actually affect each "
        "articulation. Unused axes collapse to a single (maximum) value; in doubt, all values are kept.");
    probeVelocityZonesToggle.setTooltip (
        "Sweeps 12 velocities on a mid-range note for Legato articulations to map discrete velocity-switched "
        "speed/portamento zones and save them to velocity_zones.yaml.");
    muteOutputToggle.setTooltip (
        "Mute live audio output while probing (flushes any lingering tail before unmuting).");
    muteOutputToggle.onClick = [this]
    {
        if (running && manager != nullptr)
        {
            if (muteOutputToggle.getToggleState())
            {
                if (! mutedByUs)
                    wasLiveOutputMuted = manager->isLiveOutputMuted();
                manager->setLiveOutputMuted (true);
                mutedByUs = true;
            }
            else if (mutedByUs)
            {
                manager->setLiveOutputMuted (wasLiveOutputMuted);
                mutedByUs = false;
            }
        }
    };
    addAndMakeVisible (probeRangeToggle);
    addAndMakeVisible (probeRrToggle);
    addAndMakeVisible (pruneDynamicsToggle);
    addAndMakeVisible (probeVelocityZonesToggle);
    addAndMakeVisible (muteOutputToggle);

    probeHintLabel.setColour (juce::Label::textColourId, theme::textDim());
    probeHintLabel.setFont (juce::FontOptions (12.0f));
    probeHintLabel.setText (
        hasPlugin
            ? "Probing runs against the loaded plugin (live output is muted while probing)."
            : "Load a plugin on the Configure tab to enable automatic playable-range and round-robin probing.",
        juce::dontSendNotification);
    addAndMakeVisible (probeHintLabel);

    // Footer
    progressBar.setColour (juce::ProgressBar::backgroundColourId, theme::surface());
    progressBar.setColour (juce::ProgressBar::foregroundColourId, theme::accent());
    addAndMakeVisible (progressBar);

    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setFont (juce::FontOptions (12.0f));
    statusLabel.setText ("Ready to import.", juce::dontSendNotification);
    addAndMakeVisible (statusLabel);

    importButton.setTooltip (
        "Probe playable range, round robins, and dynamics for selected articulations. "
        "Changes are staged in memory until you click Save.");
    importButton.onClick = [this] { beginAsyncImport(); };
    cancelButton.setTooltip ("Cancel probing or close without modifying existing articulations.");
    cancelButton.onClick = [this]
    {
        if (running)
        {
            cancelFlag.store (true, std::memory_order_release);
            statusLabel.setText (app::utf8 (u8"Cancelling after current articulation…"),
                                 juce::dontSendNotification);
            cancelButton.setEnabled (false);
        }
        else
        {
            closeModal();
        }
    };
    saveButton.setTooltip ("Write selected articulations to disk and close.");
    saveButton.onClick = [this] { saveAndClose(); };

    addAndMakeVisible (importButton);
    addAndMakeVisible (cancelButton);
    addAndMakeVisible (saveButton);

    rebuildFilter();
    updateControlStates();

    setSize (820, parsed.hasMultiChannel ? 648 : 613);
}

ExpressionMapImportDialog::~ExpressionMapImportDialog()
{
    cancelFlag.store (true, std::memory_order_release);
    restoreLiveMuteIfNeeded();
}

void ExpressionMapImportDialog::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void ExpressionMapImportDialog::resized()
{
    auto b = getLocalBounds().reduced (14);

    titleLabel.setBounds (b.removeFromTop (22));
    subtitleLabel.setBounds (b.removeFromTop (18));
    b.removeFromTop (6);

    if (multiChannelWarning.isVisible())
    {
        multiChannelWarning.setBounds (b.removeFromTop (28));
        b.removeFromTop (8);
    }

    // Toolbar row
    auto toolbar = b.removeFromTop (26);
    filterLabel.setBounds (toolbar.removeFromLeft (46));
    selectedCountLabel.setBounds (toolbar.removeFromRight (110));
    toolbar.removeFromRight (6);
    deselectVisibleButton.setBounds (toolbar.removeFromRight (114));
    toolbar.removeFromRight (4);
    selectVisibleButton.setBounds (toolbar.removeFromRight (100));
    toolbar.removeFromRight (4);
    selectNoneButton.setBounds (toolbar.removeFromRight (88));
    toolbar.removeFromRight (4);
    selectAllButton.setBounds (toolbar.removeFromRight (78));
    toolbar.removeFromRight (8);
    filterEditor.setBounds (toolbar);
    b.removeFromTop (8);

    // Bottom footer
    auto footerButtons = b.removeFromBottom (32);
    saveButton.setBounds (footerButtons.removeFromRight (84));
    footerButtons.removeFromRight (8);
    cancelButton.setBounds (footerButtons.removeFromRight (84));
    footerButtons.removeFromRight (8);
    importButton.setBounds (footerButtons.removeFromRight (130));
    footerButtons.removeFromRight (12);
    statusLabel.setBounds (footerButtons);
    b.removeFromBottom (6);

    progressBar.setBounds (b.removeFromBottom (16));
    b.removeFromBottom (10);

    // Options panel
    probeHintLabel.setBounds (b.removeFromBottom (18));
    b.removeFromBottom (4);

    auto probeRow2 = b.removeFromBottom (24);
    const int muteW = 120;
    muteOutputToggle.setBounds (probeRow2.removeFromRight (muteW));
    probeRow2.removeFromRight (8);
    probeVelocityZonesToggle.setBounds (probeRow2);
    b.removeFromBottom (4);

    auto probeRow1 = b.removeFromBottom (24);
    const int thirdProbeW = (probeRow1.getWidth() - 16) / 3;
    probeRangeToggle   .setBounds (probeRow1.removeFromLeft (thirdProbeW));
    probeRow1.removeFromLeft (8);
    probeRrToggle      .setBounds (probeRow1.removeFromLeft (thirdProbeW));
    probeRow1.removeFromLeft (8);
    pruneDynamicsToggle.setBounds (probeRow1);
    b.removeFromBottom (6);

    auto dynamicsRow = b.removeFromBottom (26);
    cc1OffForShortsButton.setBounds (dynamicsRow.removeFromRight (138));
    dynamicsRow.removeFromRight (10);
    const int dynGap  = 10;
    const int velLblW = 72;
    const int ccLblW  = 40;
    const int dynEdW  = std::max (70, (dynamicsRow.getWidth() - velLblW - ccLblW * 2 - dynGap * 2) / 3);
    velocitiesLabel .setBounds (dynamicsRow.removeFromLeft (velLblW));
    velocitiesEditor.setBounds (dynamicsRow.removeFromLeft (dynEdW));
    dynamicsRow.removeFromLeft (dynGap);
    cc1Label        .setBounds (dynamicsRow.removeFromLeft (ccLblW));
    cc1Editor       .setBounds (dynamicsRow.removeFromLeft (dynEdW));
    dynamicsRow.removeFromLeft (dynGap);
    cc11Label       .setBounds (dynamicsRow.removeFromLeft (ccLblW));
    cc11Editor      .setBounds (dynamicsRow);
    b.removeFromBottom (6);

    auto modeRow = b.removeFromBottom (26);
    modeLabel   .setBounds (modeRow.removeFromLeft (84));
    stepBox     .setBounds (modeRow.removeFromRight (146));
    modeRow.removeFromRight (6);
    stepLabel   .setBounds (modeRow.removeFromRight (38));
    modeRow.removeFromRight (10);
    profileBox  .setBounds (modeRow.removeFromRight (138));
    modeRow.removeFromRight (6);
    profileLabel.setBounds (modeRow.removeFromRight (48));
    modeRow.removeFromRight (10);
    modeBox     .setBounds (modeRow);
    b.removeFromBottom (10);

    // Table fills remaining space
    table.setBounds (b);

    // Stretch Prefix + Status columns cleanly if dialog is resized wider
    const int fixedW = 34 + 175 + 90 + 82 + 96 + 18;
    const int avail  = std::max (200, table.getWidth() - fixedW);
    const int prefW  = (avail * 52) / 100;
    const int statW  = std::max (120, avail - prefW);
    table.getHeader().setColumnWidth (expr_map_dialog_detail::kColPrefix, prefW);
    table.getHeader().setColumnWidth (expr_map_dialog_detail::kColStatus, statW);
}

// ── Programmatic / test helpers ──────────────────────────────────────────────

void ExpressionMapImportDialog::setFilterText (const juce::String& text)
{
    filterEditor.setText (text, juce::dontSendNotification);
    rebuildFilter();
}

void ExpressionMapImportDialog::selectAll()
{
    for (auto& r : rows)
        r.selected = true;
    table.updateContent();
    table.repaint();
    updateSelectionSummary();
    updateControlStates();
}

void ExpressionMapImportDialog::selectNone()
{
    for (auto& r : rows)
        r.selected = false;
    table.updateContent();
    table.repaint();
    updateSelectionSummary();
    updateControlStates();
}

void ExpressionMapImportDialog::selectVisible()
{
    for (const auto idx : visibleIndices)
        rows[idx].selected = true;
    table.updateContent();
    table.repaint();
    updateSelectionSummary();
    updateControlStates();
}

void ExpressionMapImportDialog::deselectVisible()
{
    for (const auto idx : visibleIndices)
        rows[idx].selected = false;
    table.updateContent();
    table.repaint();
    updateSelectionSummary();
    updateControlStates();
}

void ExpressionMapImportDialog::setReplaceExistingMode (bool replace)
{
    modeBox.setSelectedId (replace ? 2 : 1, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setProbeRangeEnabled (bool enabled)
{
    probeRangeToggle.setToggleState (enabled, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setProbeRoundRobinEnabled (bool enabled)
{
    probeRrToggle.setToggleState (enabled, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setPruneDynamicsEnabled (bool enabled)
{
    pruneDynamicsToggle.setToggleState (enabled, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setProbeVelocityZonesEnabled (bool enabled)
{
    probeVelocityZonesToggle.setToggleState (enabled, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setSamplingProfile (const juce::String& profileName)
{
    const auto norm = schemas::normalizeSamplingProfileName (profileName.toStdString());
    for (std::size_t i = 0; i < profileNames.size(); ++i)
    {
        if (schemas::normalizeSamplingProfileName (profileNames[i]) == norm)
        {
            profileBox.setSelectedId (static_cast<int> (i) + 1, juce::dontSendNotification);
            applySelectedProfileToControls();
            return;
        }
    }
}

std::string ExpressionMapImportDialog::selectedProfileName() const
{
    const int id = profileBox.getSelectedId();
    if (id >= 1 && static_cast<std::size_t> (id - 1) < profileNames.size())
        return profileNames[static_cast<std::size_t> (id - 1)];
    return "full";
}

std::optional<schemas::SamplingProfileConfig> ExpressionMapImportDialog::selectedSamplingProfileConfig() const
{
    const auto name = selectedProfileName();
    if (auto builtin = schemas::getBuiltInSamplingProfile (name); builtin.has_value())
        return builtin;
    if (const auto it = userProfiles.find (name); it != userProfiles.end())
        return it->second;
    return std::nullopt;
}

void ExpressionMapImportDialog::applySelectedProfileToControls()
{
    const auto cfgOpt = selectedSamplingProfileConfig();
    if (! cfgOpt.has_value())
        return;
    const auto& cfg = *cfgOpt;

    velocitiesEditor.setText (
        cfg.velocities.empty() ? juce::String() : expr_map_dialog_detail::formatIntList (cfg.velocities),
        juce::dontSendNotification);
    cc1Editor.setText (
        cfg.cc1.empty() ? juce::String() : expr_map_dialog_detail::formatIntList (cfg.cc1),
        juce::dontSendNotification);
    cc11Editor.setText (
        cfg.cc11.empty() ? juce::String() : expr_map_dialog_detail::formatIntList (cfg.cc11),
        juce::dontSendNotification);

    if (cfg.targetNotes >= 2)
    {
        stepBox.setSelectedId (expr_map_dialog_detail::kStepAutoId, juce::dontSendNotification);
    }
    else if (cfg.noteStep > 0 && stepBox.indexOfItemId (cfg.noteStep) >= 0)
    {
        stepBox.setSelectedId (cfg.noteStep, juce::dontSendNotification);
    }
    else
    {
        stepBox.setSelectedId (expr_map_dialog_detail::kStepAutoId, juce::dontSendNotification);
    }
}

void ExpressionMapImportDialog::setRangeStepOverride (int semitones)
{
    if (semitones <= 0)
        stepBox.setSelectedId (expr_map_dialog_detail::kStepAutoId, juce::dontSendNotification);
    else
        stepBox.setSelectedId (semitones, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setVelocitiesText (const juce::String& text)
{
    velocitiesEditor.setText (text, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setCc1Text (const juce::String& text)
{
    cc1Editor.setText (text, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setCc11Text (const juce::String& text)
{
    cc11Editor.setText (text, juce::dontSendNotification);
}

void ExpressionMapImportDialog::setRowVelChoice (int rowIndex, AxisChoice choice)
{
    if (rowIndex >= 0 && static_cast<std::size_t> (rowIndex) < rows.size())
    {
        rows[static_cast<std::size_t> (rowIndex)].velChoice = choice;
        table.updateContent();
    }
}

void ExpressionMapImportDialog::setRowCc1Choice (int rowIndex, AxisChoice choice)
{
    if (rowIndex >= 0 && static_cast<std::size_t> (rowIndex) < rows.size())
    {
        rows[static_cast<std::size_t> (rowIndex)].cc1Choice = choice;
        table.updateContent();
    }
}

void ExpressionMapImportDialog::setCc1OffForShorts()
{
    int updated = 0;
    for (auto& r : rows)
    {
        if (r.chosenType == schemas::ArticulationType::Short)
        {
            r.cc1Choice = AxisChoice::DontSend;
            ++updated;
        }
    }
    table.updateContent();
    table.repaint();
    statusLabel.setText (
        "Set CC1 = Off (-1) for " + juce::String (updated) + " Short articulation"
            + (updated == 1 ? "" : "s") + ".",
        juce::dontSendNotification);
}

int ExpressionMapImportDialog::getSelectedCount() const noexcept
{
    int n = 0;
    for (const auto& r : rows)
        if (r.selected)
            ++n;
    return n;
}

// ── TableListBoxModel ────────────────────────────────────────────────────────

int ExpressionMapImportDialog::getNumRows()
{
    return static_cast<int> (visibleIndices.size());
}

void ExpressionMapImportDialog::paintRowBackground (juce::Graphics& g, int row,
                                                    int /*w*/, int /*h*/, bool selected)
{
    if (selected)
        g.fillAll (theme::surfaceHi());
    else if ((row % 2) == 1)
        g.fillAll (theme::surface().brighter (0.04f));
    else
        g.fillAll (theme::surface());
}

void ExpressionMapImportDialog::paintCell (juce::Graphics& g, int row, int columnId,
                                           int width, int height, bool /*selected*/)
{
    if (row < 0 || row >= static_cast<int> (visibleIndices.size()))
        return;

    const auto& r = rows[visibleIndices[static_cast<std::size_t> (row)]];

    g.setFont (juce::FontOptions (12.5f));
    if (columnId == expr_map_dialog_detail::kColName)
    {
        g.setColour (theme::text());
        g.drawText (r.slot.name, 6, 0, width - 10, height,
                    juce::Justification::centredLeft, true);
    }
    else if (columnId == expr_map_dialog_detail::kColPrefix)
    {
        g.setColour (theme::textDim());
        g.drawText (r.prefixSummary, 6, 0, width - 10, height,
                    juce::Justification::centredLeft, true);
    }
    else if (columnId == expr_map_dialog_detail::kColStatus)
    {
        if (r.status.startsWith ("Error") || r.status.startsWith ("No sound"))
            g.setColour (juce::Colour (0xffe0a458));
        else if (r.status.isNotEmpty() && ! r.status.startsWith ("Probing"))
            g.setColour (theme::success());
        else
            g.setColour (theme::accent());
        g.drawText (r.status, 6, 0, width - 10, height,
                    juce::Justification::centredLeft, true);
    }
}

juce::Component* ExpressionMapImportDialog::refreshComponentForCell (
    int rowNumber, int columnId, bool /*isRowSelected*/,
    juce::Component* existingComponentToUpdate)
{
    if (rowNumber < 0 || rowNumber >= static_cast<int> (visibleIndices.size()))
    {
        delete existingComponentToUpdate;
        return nullptr;
    }

    const auto dataIdx = visibleIndices[static_cast<std::size_t> (rowNumber)];

    if (columnId == expr_map_dialog_detail::kColCheck)
    {
        auto* cell = dynamic_cast<expr_map_dialog_detail::CheckCell*> (existingComponentToUpdate);
        if (cell == nullptr)
        {
            delete existingComponentToUpdate;
            cell = new expr_map_dialog_detail::CheckCell();
        }
        cell->setState (rows[dataIdx].selected, ! running, [this, dataIdx] (bool checked)
        {
            if (dataIdx < rows.size())
            {
                rows[dataIdx].selected = checked;
                updateSelectionSummary();
                updateControlStates();
            }
        });
        return cell;
    }

    if (columnId == expr_map_dialog_detail::kColType)
    {
        auto* cell = dynamic_cast<expr_map_dialog_detail::TypeCell*> (existingComponentToUpdate);
        if (cell == nullptr)
        {
            delete existingComponentToUpdate;
            cell = new expr_map_dialog_detail::TypeCell();
        }
        cell->setState (rows[dataIdx].chosenType, ! running, [this, dataIdx] (schemas::ArticulationType t)
        {
            if (dataIdx < rows.size())
                rows[dataIdx].chosenType = t;
        });
        return cell;
    }

    if (columnId == expr_map_dialog_detail::kColVel || columnId == expr_map_dialog_detail::kColCc1)
    {
        const bool isVel = (columnId == expr_map_dialog_detail::kColVel);
        auto* cell = dynamic_cast<expr_map_dialog_detail::AxisChoiceCell*> (existingComponentToUpdate);
        if (cell == nullptr)
        {
            delete existingComponentToUpdate;
            cell = new expr_map_dialog_detail::AxisChoiceCell (/*allowDontSend*/ ! isVel);
        }
        const auto current = isVel ? rows[dataIdx].velChoice : rows[dataIdx].cc1Choice;
        cell->setState (current, ! running, [this, dataIdx, isVel] (AxisChoice c)
        {
            if (dataIdx < rows.size())
            {
                if (isVel) rows[dataIdx].velChoice = c;
                else       rows[dataIdx].cc1Choice = c;
            }
        });
        return cell;
    }

    delete existingComponentToUpdate;
    return nullptr;
}

// ── Filtering & UI state ─────────────────────────────────────────────────────

void ExpressionMapImportDialog::rebuildFilter()
{
    const auto needle = filterEditor.getText().trim().toLowerCase();
    visibleIndices.clear();
    visibleIndices.reserve (rows.size());

    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        if (needle.isEmpty()
            || rows[i].slot.name.toLowerCase().contains (needle)
            || rows[i].prefixSummary.toLowerCase().contains (needle))
        {
            visibleIndices.push_back (i);
        }
    }

    table.updateContent();
    table.repaint();
    updateSelectionSummary();
}

void ExpressionMapImportDialog::updateSelectionSummary()
{
    selectedCountLabel.setText (
        juce::String (getSelectedCount()) + " / " + juce::String (rows.size()) + " selected",
        juce::dontSendNotification);
}

void ExpressionMapImportDialog::updateControlStates()
{
    const bool hasPlugin = (firstLoadedPluginId() != 0);
    const bool canEdit   = ! running;

    filterEditor         .setEnabled (canEdit);
    selectAllButton      .setEnabled (canEdit && ! rows.empty());
    selectNoneButton     .setEnabled (canEdit && ! rows.empty());
    selectVisibleButton  .setEnabled (canEdit && ! visibleIndices.empty());
    deselectVisibleButton.setEnabled (canEdit && ! visibleIndices.empty());
    modeBox                 .setEnabled (canEdit);
    profileBox              .setEnabled (canEdit);
    stepBox                 .setEnabled (canEdit);
    velocitiesEditor        .setEnabled (canEdit);
    cc1Editor               .setEnabled (canEdit);
    cc11Editor              .setEnabled (canEdit);
    cc1OffForShortsButton   .setEnabled (canEdit && ! rows.empty());
    probeRangeToggle        .setEnabled (canEdit && hasPlugin);
    probeRrToggle           .setEnabled (canEdit && hasPlugin);
    pruneDynamicsToggle     .setEnabled (canEdit && hasPlugin);
    probeVelocityZonesToggle.setEnabled (canEdit && hasPlugin);
    muteOutputToggle        .setEnabled (hasPlugin);

    importButton         .setEnabled (canEdit && getSelectedCount() > 0);
    cancelButton         .setEnabled (! running || ! cancelFlag.load (std::memory_order_acquire));
    saveButton           .setEnabled (canEdit && getSelectedCount() > 0);
}

std::uint32_t ExpressionMapImportDialog::firstLoadedPluginId() const
{
    if (manager == nullptr)
        return 0u;
    const auto ids = manager->getPluginIds();
    return ids.empty() ? 0u : ids.front();
}

// ── Import execution ─────────────────────────────────────────────────────────

void ExpressionMapImportDialog::clearExistingArticulations()
{
    const auto artDir = project.root().getChildFile ("articulations");
    if (! artDir.isDirectory())
        return;

    for (const auto& f : artDir.findChildFiles (juce::File::findFiles, false, "*.yaml"))
        f.deleteFile();
}

bool ExpressionMapImportDialog::importOneRow (std::size_t rowIdx, std::uint32_t pluginId)
{
    auto& row = rows[rowIdx];

    schemas::Articulation art;
    art.name   = row.slot.name.toStdString();
    art.type   = row.chosenType;
    art.prefix = row.slot.prefix;
    if (art.type == schemas::ArticulationType::Legato)
    {
        schemas::LegatoConfig lc;
        art.legato = lc;
    }
    else if (art.type == schemas::ArticulationType::Trill)
    {
        schemas::LegatoConfig lc;
        lc.holdFirstMs = 15;
        lc.intervals   = { 2 };
        lc.directions  = { schemas::LegatoDirection::Up };
        art.legato = lc;
    }

    const int selectedStepId = stepBox.getSelectedId();
    const bool hasExplicitStep = (selectedStepId > 0
                                  && selectedStepId != expr_map_dialog_detail::kStepAutoId);
    if (hasExplicitStep)
        art.range.step = selectedStepId;

    art.velocitiesOverride = expr_map_dialog_detail::parseMidiIntList (velocitiesEditor.getText(),  1, 127);
    art.cc1Override        = expr_map_dialog_detail::parseMidiIntList (cc1Editor.getText(),        -1, 127);
    art.cc11Override       = expr_map_dialog_detail::parseMidiIntList (cc11Editor.getText(),       -1, 127);

    // Protect articulation-switching CCs in the prefix from being overwritten.
    if (measure::prefixSetsController (art.prefix, 11))
        art.cc11Override = std::vector<int> { -1 };

    const bool doRange = probeRangeToggle.getToggleState() && manager != nullptr && pluginId != 0;
    const bool doRr    = probeRrToggle.getToggleState()    && manager != nullptr && pluginId != 0;

    bool rangeFound = false;
    juce::StringArray statusParts;

    if (doRange)
    {
        try
        {
            measure::RangeProber::Options opts;
            opts.sampleRate    = static_cast<int> (manager->getCurrentSampleRate());
            opts.blockSize     = std::max (64, manager->getCurrentBlockSize());
            opts.excludedNotes = parsed.keyswitchNotes;
            opts.cancelFlag    = &cancelFlag;

            auto r = measure::RangeProber::probe (*manager, pluginId, art, opts);
            if (r.cancelled)
                return false;

            bool detectedAsTwoNoteTrill = false;
            if (! r.found && art.type != schemas::ArticulationType::Trill)
            {
                // Fallback: some patches (e.g. CSS Trill / Legato Trill) stay
                // silent on a single note and only sound when two notes are
                // pressed in quick succession.  Retry as a 2-note trill.
                auto trillProbeArt = art;
                trillProbeArt.type = schemas::ArticulationType::Trill;
                const auto trillRes = measure::RangeProber::probe (*manager, pluginId, trillProbeArt, opts);
                if (trillRes.cancelled)
                    return false;
                if (trillRes.found)
                {
                    // Re-verify single-note silence in case the first probe ran while
                    // the sampler was still asynchronously preloading samples.
                    const auto singleRetry = measure::RangeProber::probe (*manager, pluginId, art, opts);
                    if (singleRetry.cancelled)
                        return false;
                    if (singleRetry.found)
                    {
                        r = singleRetry;
                    }
                    else
                    {
                        r                      = trillRes;
                        detectedAsTwoNoteTrill = true;
                        art.type               = schemas::ArticulationType::Trill;
                        row.chosenType         = schemas::ArticulationType::Trill;
                        schemas::LegatoConfig lc;
                        lc.holdFirstMs = 15;
                        lc.intervals   = { 2 };
                        lc.directions  = { schemas::LegatoDirection::Up };
                        art.legato     = lc;
                    }
                }
            }

            if (r.found)
            {
                rangeFound = true;
                const int chosenStep = hasExplicitStep ? selectedStepId : r.step;
                art.range  = schemas::PlayableRange { r.low, r.high, chosenStep };
                art.soundingOffsetSemitones = r.soundingOffsetSemitones;
                statusParts.add (expr_map_dialog_detail::formatNoteShort (r.low)
                                 + app::utf8 (u8"–")
                                 + expr_map_dialog_detail::formatNoteShort (r.high)
                                 + (detectedAsTwoNoteTrill ? juce::String (" (2-note trill)") : juce::String()));
            }
            else
            {
                statusParts.add ("No sound detected");
            }
        }
        catch (const std::exception& e)
        {
            row.status = juce::String ("Error: ") + e.what();
            return false;
        }
    }

    if (cancelFlag.load (std::memory_order_acquire))
        return false;

    if (doRr && (! doRange || rangeFound))
    {
        try
        {
            const int midNote = (art.range.low + art.range.high) / 2;
            check::RoundRobinCheck::Options rrOpts;
            rrOpts.sampleRate = static_cast<int> (manager->getCurrentSampleRate());
            rrOpts.blockSize  = manager->getCurrentBlockSize();

            const auto rr = check::RoundRobinCheck::run (*manager, pluginId, art, midNote, 80, rrOpts);

            schemas::RoundRobinReport report;
            report.count               = rr.variantCount;
            report.ordering            = check::RoundRobinCheck::orderingToString (rr.ordering);
            report.hitsProbed          = rr.hitsProbed;
            report.strikes             = rr.strikes;
            report.hitMaxWithoutStrike = rr.hitMaxWithoutStrike;
            report.lastProbedAt        = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
            art.roundRobin             = report;

            if (rr.suggestedRepetitions > 0)
                art.repetitionsOverride = rr.suggestedRepetitions;

            statusParts.add ("RR=" + juce::String (rr.variantCount));
        }
        catch (const std::exception& e)
        {
            statusParts.add (juce::String ("RR err: ") + e.what());
        }
    }

    if (cancelFlag.load (std::memory_order_acquire))
        return false;

    // ── Apply selected SamplingProfileConfig (respecting locked CC1/CC11 & explicit UI overrides) ─
    const bool cc1Locked  = (row.cc1Choice == AxisChoice::DontSend
                             || measure::prefixSetsController (art.prefix, 1));
    const bool cc11Locked = measure::prefixSetsController (art.prefix, 11);
    if (const auto profCfg = selectedSamplingProfileConfig(); profCfg.has_value())
    {
        const int preStep = art.range.step;
        schemas::applySamplingProfileConfig (art, *profCfg, cc1Locked, cc11Locked);
        if (hasExplicitStep)
            art.range.step = selectedStepId;
        else if (profCfg->targetNotes < 2 && selectedProfileName() == "full" && rangeFound)
            art.range.step = preStep;

        if (auto v = expr_map_dialog_detail::parseMidiIntList (velocitiesEditor.getText(), 1, 127); v.has_value())
            art.velocitiesOverride = std::move (v);
        if (! cc1Locked)
            if (auto c1 = expr_map_dialog_detail::parseMidiIntList (cc1Editor.getText(), -1, 127); c1.has_value())
                art.cc1Override = std::move (c1);
        if (! cc11Locked)
            if (auto c11 = expr_map_dialog_detail::parseMidiIntList (cc11Editor.getText(), -1, 127); c11.has_value())
                art.cc11Override = std::move (c11);
    }

    // ── Velocity / CC1 pruning (per-row One / All / Auto) ────────────────
    const auto& projDefs = project.data().measurementDefaults;
    const auto effectiveVels = art.velocitiesOverride.has_value()
                                   ? *art.velocitiesOverride
                                   : projDefs.velocities;
    const auto effectiveCc1s = art.cc1Override.has_value()
                                   ? *art.cc1Override
                                   : projDefs.cc1Values;
    const auto effectiveCc11s = art.cc11Override.has_value()
                                    ? *art.cc11Override
                                    : projDefs.cc11Values;

    const bool dontSendCc1 = (row.cc1Choice == AxisChoice::DontSend
                              || measure::prefixSetsController (art.prefix, 1));
    int activeCc1Count = 0;
    for (const int c : effectiveCc1s)
        if (c >= 0)
            ++activeCc1Count;

    const bool canAutoPrune = pruneDynamicsToggle.getToggleState()
                              && manager != nullptr && pluginId != 0
                              && (! doRange || rangeFound);
    // Never auto-prune velocities on Legato articulations (velocity often controls
    // legato transition speed / portamento while CC1 controls loudness).
    const bool wantProbeVel = canAutoPrune && row.velChoice == AxisChoice::Auto
                              && effectiveVels.size() > 1
                              && art.type != schemas::ArticulationType::Legato;
    const bool wantProbeCc1 = canAutoPrune && ! dontSendCc1
                              && row.cc1Choice == AxisChoice::Auto && activeCc1Count > 1;

    bool collapseVelToMax = (row.velChoice == AxisChoice::One);
    bool collapseCc1ToMax = (! dontSendCc1 && row.cc1Choice == AxisChoice::One);

    if (wantProbeVel || wantProbeCc1)
    {
        try
        {
            measure::DynamicsProber::Options dynOpts;
            dynOpts.sampleRate      = static_cast<int> (manager->getCurrentSampleRate());
            dynOpts.blockSize       = std::max (64, manager->getCurrentBlockSize());
            dynOpts.roundRobinCount = art.roundRobin.has_value() ? art.roundRobin->count : 0;
            dynOpts.velocities      = effectiveVels;
            dynOpts.cc1Values       = effectiveCc1s;
            dynOpts.fixedCc11       = effectiveCc11s.empty()
                                          ? 127
                                          : *std::max_element (effectiveCc11s.begin(), effectiveCc11s.end());
            dynOpts.probeVelocity   = wantProbeVel;
            dynOpts.probeCc1        = wantProbeCc1;
            dynOpts.excludedNotes   = parsed.keyswitchNotes;
            dynOpts.cancelFlag      = &cancelFlag;

            const auto dyn = measure::DynamicsProber::probe (*manager, pluginId, art, dynOpts);
            if (dyn.cancelled)
                return false;

            if (dyn.velocityProbed)
            {
                collapseVelToMax = ! dyn.velocitySensitive;
                row.velChoice    = collapseVelToMax ? AxisChoice::One : AxisChoice::All;
                statusParts.add (collapseVelToMax ? "Vel=1" : "Vel=all");
            }
            if (dyn.cc1Probed)
            {
                collapseCc1ToMax = ! dyn.cc1Sensitive;
                row.cc1Choice    = collapseCc1ToMax ? AxisChoice::One : AxisChoice::All;
                statusParts.add (collapseCc1ToMax ? "CC1=1" : "CC1=all");
            }
        }
        catch (const std::exception& e)
        {
            statusParts.add (juce::String ("Dyn err: ") + e.what());
        }
    }

    if (collapseVelToMax && ! effectiveVels.empty())
    {
        const int maxVel = *std::max_element (effectiveVels.begin(), effectiveVels.end());
        art.velocitiesOverride = std::vector<int> { maxVel };
    }
    if (dontSendCc1)
    {
        art.cc1Override = std::vector<int> { -1 };
        statusParts.add ("CC1=off");
    }
    else if (collapseCc1ToMax && ! effectiveCc1s.empty())
    {
        int maxCc1 = -1;
        for (const int c : effectiveCc1s)
            if (c >= 0)
                maxCc1 = std::max (maxCc1, c);
        if (maxCc1 >= 0)
            art.cc1Override = std::vector<int> { maxCc1 };
    }

    if (cancelFlag.load (std::memory_order_acquire))
        return false;

    // ── Velocity-zone probing for Legato articulations ───────────────────
    const bool doVelZones = probeVelocityZonesToggle.getToggleState()
                            && manager != nullptr && pluginId != 0
                            && art.type == schemas::ArticulationType::Legato
                            && (! doRange || rangeFound);
    if (doVelZones)
    {
        try
        {
            measure::VelocityZoneProber::Options vzOpts;
            vzOpts.sampleRate    = static_cast<int> (manager->getCurrentSampleRate());
            vzOpts.blockSize     = std::max (64, manager->getCurrentBlockSize());
            vzOpts.excludedNotes = parsed.keyswitchNotes;
            vzOpts.repetitionsPerVelocity = (art.roundRobin.has_value() && art.roundRobin->count >= 2)
                                                ? std::min (art.roundRobin->count, 3)
                                                : 1;
            vzOpts.cancelFlag    = &cancelFlag;

            auto vzProfile = measure::VelocityZoneProber::probe (*manager, pluginId, art, vzOpts);
            if (cancelFlag.load (std::memory_order_acquire))
                return false;

            if (vzProfile.zones.size() >= 2)
            {
                juce::StringArray zParts;
                for (const auto& z : vzProfile.zones)
                    zParts.add (juce::String (z.minVelocity) + "-" + juce::String (z.maxVelocity));
                statusParts.add ("Zones: " + zParts.joinIntoString (", "));
            }
            else if (vzProfile.zones.size() == 1)
            {
                statusParts.add ("1 zone");
            }

            if (row.velChoice == AxisChoice::Auto && effectiveVels.size() > 1)
            {
                const auto repVels = measure::representativeVelocitiesForZones (vzProfile.zones);
                if (! repVels.empty())
                {
                    art.velocitiesOverride = repVels;
                    if (repVels.size() == 1)
                        row.velChoice = AxisChoice::One;
                    juce::StringArray vParts;
                    for (const int v : repVels)
                        vParts.add (juce::String (v));
                    statusParts.add ("Vel=" + vParts.joinIntoString (","));
                }
            }

            if (! vzProfile.points.empty() || ! vzProfile.zones.empty())
                row.stagedVelocityZones = std::move (vzProfile);
        }
        catch (const std::exception& e)
        {
            statusParts.add (juce::String ("VZ err: ") + e.what());
        }
    }

    if (cancelFlag.load (std::memory_order_acquire))
        return false;

    row.stagedArt = art;

    const auto est = measure::estimateArticulationRun (art, project.data().measurementDefaults);
    totalPlannedSamples += est.totalCells;

    row.status = statusParts.isEmpty() ? juce::String ("Ready")
                                       : statusParts.joinIntoString (", ");
    return true;
}

schemas::Articulation ExpressionMapImportDialog::buildArticulationForRow (const SlotRow& row) const
{
    schemas::Articulation art = row.stagedArt.has_value() ? *row.stagedArt : schemas::Articulation {};
    art.name   = row.slot.name.toStdString();
    art.type   = row.chosenType;
    art.prefix = row.slot.prefix;
    if (art.type == schemas::ArticulationType::Legato)
    {
        if (! art.legato.has_value())
        {
            schemas::LegatoConfig lc;
            art.legato = lc;
        }
    }
    else if (art.type == schemas::ArticulationType::Trill)
    {
        if (! art.legato.has_value())
        {
            schemas::LegatoConfig lc;
            lc.holdFirstMs = 15;
            lc.intervals   = { 2 };
            lc.directions  = { schemas::LegatoDirection::Up };
            art.legato = lc;
        }
    }
    else
    {
        art.legato.reset();
    }

    const int selectedStepId   = stepBox.getSelectedId();
    const bool hasExplicitStep = (selectedStepId > 0
                                  && selectedStepId != expr_map_dialog_detail::kStepAutoId);
    if (hasExplicitStep)
        art.range.step = selectedStepId;

    const auto& projDefs = project.data().measurementDefaults;
    art.velocitiesOverride = expr_map_dialog_detail::parseMidiIntList (velocitiesEditor.getText(),  1, 127);
    art.cc1Override        = expr_map_dialog_detail::parseMidiIntList (cc1Editor.getText(),        -1, 127);
    art.cc11Override       = expr_map_dialog_detail::parseMidiIntList (cc11Editor.getText(),       -1, 127);

    if (measure::prefixSetsController (art.prefix, 11))
        art.cc11Override = std::vector<int> { -1 };

    const bool cc1Locked  = (row.cc1Choice == AxisChoice::DontSend
                             || measure::prefixSetsController (art.prefix, 1));
    const bool cc11Locked = measure::prefixSetsController (art.prefix, 11);
    if (const auto profCfg = selectedSamplingProfileConfig(); profCfg.has_value())
    {
        const int preStep = art.range.step;
        schemas::applySamplingProfileConfig (art, *profCfg, cc1Locked, cc11Locked);
        if (hasExplicitStep)
            art.range.step = selectedStepId;
        else if (profCfg->targetNotes < 2 && selectedProfileName() == "full")
            art.range.step = preStep;

        if (auto v = expr_map_dialog_detail::parseMidiIntList (velocitiesEditor.getText(), 1, 127); v.has_value())
            art.velocitiesOverride = std::move (v);
        if (! cc1Locked)
            if (auto c1 = expr_map_dialog_detail::parseMidiIntList (cc1Editor.getText(), -1, 127); c1.has_value())
                art.cc1Override = std::move (c1);
        if (! cc11Locked)
            if (auto c11 = expr_map_dialog_detail::parseMidiIntList (cc11Editor.getText(), -1, 127); c11.has_value())
                art.cc11Override = std::move (c11);
    }

    const auto effectiveVels = art.velocitiesOverride.has_value()
                                   ? *art.velocitiesOverride
                                   : projDefs.velocities;
    const auto effectiveCc1s = art.cc1Override.has_value()
                                   ? *art.cc1Override
                                   : projDefs.cc1Values;

    if (row.velChoice == AxisChoice::One && ! effectiveVels.empty())
    {
        const int maxVel = *std::max_element (effectiveVels.begin(), effectiveVels.end());
        art.velocitiesOverride = std::vector<int> { maxVel };
    }
    if (row.cc1Choice == AxisChoice::DontSend || measure::prefixSetsController (art.prefix, 1))
    {
        art.cc1Override = std::vector<int> { -1 };
    }
    else if (row.cc1Choice == AxisChoice::One && ! effectiveCc1s.empty())
    {
        int maxCc1 = -1;
        for (const int c : effectiveCc1s)
            if (c >= 0)
                maxCc1 = std::max (maxCc1, c);
        if (maxCc1 >= 0)
            art.cc1Override = std::vector<int> { maxCc1 };
    }

    return art;
}

void ExpressionMapImportDialog::commitStagedToDisk()
{
    if (modeBox.getSelectedId() == 2)
        clearExistingArticulations();

    const auto artDir = project.root().getChildFile ("articulations");
    artDir.createDirectory();

    int savedCount      = 0;
    int saveFailedCount = 0;
    int plannedSamples  = 0;
    std::vector<measure::VelocityZoneProfile> vzProfiles;

    for (auto& row : rows)
    {
        if (! row.selected)
            continue;

        const auto art = buildArticulationForRow (row);
        auto sanitised = juce::File::createLegalFileName (row.slot.name).trim();
        if (sanitised.isEmpty())
            sanitised = "articulation";
        const auto targetFile = artDir.getChildFile (sanitised + ".yaml");

        try
        {
            pages::ArticulationFormIo::save (targetFile, art);
            if (art.roundRobin.has_value())
            {
                io::YamlIO::mutate (targetFile, [&] (YAML::Node& node)
                {
                    node["round_robin"] = *art.roundRobin;
                });
            }
            if (row.stagedVelocityZones.has_value())
                vzProfiles.push_back (*row.stagedVelocityZones);
            const auto est = measure::estimateArticulationRun (art, project.data().measurementDefaults);
            plannedSamples += est.totalCells;
            ++savedCount;
        }
        catch (const std::exception& e)
        {
            row.status = juce::String ("Error: ") + e.what();
            ++saveFailedCount;
        }
    }

    if (! vzProfiles.empty())
    {
        try
        {
            measure::saveVelocityZonesFile (
                project.root().getChildFile ("velocity_zones.yaml"), vzProfiles);
        }
        catch (const std::exception&)
        {
            // Best-effort velocity-zone profile persistence.
        }
    }

    project.refresh();
    try
    {
        project::ProjectIO::save (project);
    }
    catch (const std::exception&)
    {
        // Best-effort project metadata refresh.
    }

    juce::String msg = "Done. Imported " + juce::String (savedCount) + " articulation"
                       + (savedCount == 1 ? "" : "s")
                       + " (" + juce::String (plannedSamples) + " sample"
                       + (plannedSamples == 1 ? "" : "s") + " to measure)";
    if (saveFailedCount > 0)
        msg += ", " + juce::String (saveFailedCount) + " failed";
    msg += ".";
    statusLabel.setText (msg, juce::dontSendNotification);

    if (onImportCompleted)
        onImportCompleted();
}

void ExpressionMapImportDialog::saveAndClose()
{
    if (running)
        return;
    commitStagedToDisk();
    closeModal();
}

void ExpressionMapImportDialog::probeSelectedSynchronously()
{
    pendingQueue.clear();
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        rows[i].stagedArt.reset();
        rows[i].stagedVelocityZones.reset();
        if (rows[i].selected)
            pendingQueue.push_back (i);
    }

    if (pendingQueue.empty())
        return;

    cancelFlag.store (false, std::memory_order_release);
    const auto pluginId = firstLoadedPluginId();
    importedCount       = 0;
    failedCount         = 0;
    totalPlannedSamples = 0;

    for (const auto rowIdx : pendingQueue)
    {
        if (importOneRow (rowIdx, pluginId))
            ++importedCount;
        else
            ++failedCount;
    }

    juce::String msg = "Ready to save " + juce::String (importedCount) + " articulation"
                       + (importedCount == 1 ? "" : "s")
                       + " (" + juce::String (totalPlannedSamples) + " sample"
                       + (totalPlannedSamples == 1 ? "" : "s") + " to measure). Click Save to apply.";
    statusLabel.setText (msg, juce::dontSendNotification);
}

void ExpressionMapImportDialog::executeImportSynchronously()
{
    probeSelectedSynchronously();
    if (! pendingQueue.empty())
        commitStagedToDisk();
}

void ExpressionMapImportDialog::beginAsyncImport()
{
    if (running)
        return;

    pendingQueue.clear();
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        rows[i].status.clear();
        if (rows[i].selected)
            pendingQueue.push_back (i);
    }

    if (pendingQueue.empty())
    {
        statusLabel.setText ("Select at least one articulation to import.",
                             juce::dontSendNotification);
        return;
    }

    running             = true;
    cancelFlag.store (false, std::memory_order_release);
    pendingCursor       = 0;
    importedCount       = 0;
    failedCount         = 0;
    totalPlannedSamples = 0;
    progressValue       = 0.0;
    activePluginId = firstLoadedPluginId();

    const bool willProbe = activePluginId != 0
                           && (probeRangeToggle.getToggleState()
                               || probeRrToggle.getToggleState()
                               || pruneDynamicsToggle.getToggleState()
                               || probeVelocityZonesToggle.getToggleState());
    if (willProbe && manager != nullptr && muteOutputToggle.getToggleState())
    {
        wasLiveOutputMuted = manager->isLiveOutputMuted();
        manager->setLiveOutputMuted (true);
        mutedByUs = true;
    }

    for (auto& r : rows)
    {
        r.stagedArt.reset();
        r.stagedVelocityZones.reset();
    }

    updateControlStates();
    table.updateContent();
    table.repaint();

    runNextAsyncStep();
}

void ExpressionMapImportDialog::runNextAsyncStep()
{
    if (cancelFlag.load (std::memory_order_acquire))
    {
        finishImport (/*cancelled*/ true);
        return;
    }

    if (pendingCursor >= pendingQueue.size())
    {
        finishImport (/*cancelled*/ false);
        return;
    }

    const auto rowIdx = pendingQueue[pendingCursor];
    const bool willProbe = activePluginId != 0
                           && (probeRangeToggle.getToggleState()
                               || probeRrToggle.getToggleState()
                               || pruneDynamicsToggle.getToggleState()
                               || probeVelocityZonesToggle.getToggleState());
    rows[rowIdx].status = willProbe ? app::utf8 (u8"Probing…") : app::utf8 (u8"Importing…");

    statusLabel.setText (
        juce::String ("Processing ") + juce::String (pendingCursor + 1)
            + " / " + juce::String (pendingQueue.size()) + ": " + rows[rowIdx].slot.name,
        juce::dontSendNotification);
    table.repaint();

    juce::Component::SafePointer<ExpressionMapImportDialog> safeSelf (this);
    juce::MessageManager::callAsync ([safeSelf, rowIdx]
    {
        if (safeSelf == nullptr)
            return;

        if (safeSelf->cancelFlag.load (std::memory_order_acquire))
        {
            safeSelf->finishImport (/*cancelled*/ true);
            return;
        }

        if (safeSelf->importOneRow (rowIdx, safeSelf->activePluginId))
            ++safeSelf->importedCount;
        else if (! safeSelf->cancelFlag.load (std::memory_order_acquire))
            ++safeSelf->failedCount;

        ++safeSelf->pendingCursor;
        safeSelf->progressValue = static_cast<double> (safeSelf->pendingCursor)
                                  / static_cast<double> (std::max<std::size_t> (1, safeSelf->pendingQueue.size()));
        safeSelf->table.repaint();

        safeSelf->runNextAsyncStep();
    });
}

void ExpressionMapImportDialog::finishImport (bool cancelled)
{
    restoreLiveMuteIfNeeded();
    running = false;
    if (! cancelled)
        progressValue = 1.0;

    juce::String msg;
    if (cancelled)
    {
        msg = app::utf8 (u8"Cancelled — no articulations were modified.");
    }
    else
    {
        msg = "Ready to save " + juce::String (importedCount) + " articulation"
              + (importedCount == 1 ? "" : "s")
              + " (" + juce::String (totalPlannedSamples) + " sample"
              + (totalPlannedSamples == 1 ? "" : "s") + " to measure)";
        if (failedCount > 0)
            msg += ", " + juce::String (failedCount) + " failed";
        msg += ". Click Save to apply.";
    }
    statusLabel.setText (msg, juce::dontSendNotification);

    updateControlStates();
    table.updateContent();
    table.repaint();
}

void ExpressionMapImportDialog::restoreLiveMuteIfNeeded()
{
    if (mutedByUs && manager != nullptr)
    {
        // Flush any lingering reverb / release tail from the last probe before
        // re-enabling live output so no stray sound bursts out of the speakers.
        if (activePluginId != 0 && manager->getPluginInstance (activePluginId) != nullptr)
        {
            try
            {
                measure::OfflineRenderer::FlushOptions flushOpts;
                flushOpts.sampleRate    = manager->getCurrentSampleRate();
                flushOpts.blockSize     = std::max (64, manager->getCurrentBlockSize());
                flushOpts.numChannels   = std::min (
                    2, std::max (1, manager->getPluginInstance (activePluginId)->getTotalNumOutputChannels()));
                flushOpts.thresholdDbfs = -65.0f;
                flushOpts.holdMs        = 20.0;
                flushOpts.maxFlushMs    = 500.0;
                measure::OfflineRenderer::flushTail (*manager, activePluginId, flushOpts);
            }
            catch (...) {}
        }
        manager->setLiveOutputMuted (wasLiveOutputMuted);
        mutedByUs = false;
    }
}

void ExpressionMapImportDialog::closeModal()
{
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState (0);
}

}  // namespace vstdelayest::ui::widgets
