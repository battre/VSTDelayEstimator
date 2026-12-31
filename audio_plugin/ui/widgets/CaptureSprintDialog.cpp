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
#include "CaptureSprintDialog.h"

#include <algorithm>
#include <utility>

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../hosting/PluginScanner.h"

namespace vstdelayest::ui::widgets
{

namespace
{

constexpr juce::uint32 kAmberColour = 0xfff0b95b;
constexpr juce::uint32 kErrorColour = 0xfff08a75;

juce::String statusIcon (schemas::BatchItemStatus status)
{
    switch (status)
    {
        case schemas::BatchItemStatus::Done:      return app::utf8 (u8"✓");
        case schemas::BatchItemStatus::Pending:   return app::utf8 (u8"●");
        case schemas::BatchItemStatus::NeedsPrep: return app::utf8 (u8"○");
        case schemas::BatchItemStatus::Running:   return app::utf8 (u8"▶");
        case schemas::BatchItemStatus::Failed:    return app::utf8 (u8"✕");
        case schemas::BatchItemStatus::Skipped:   return app::utf8 (u8"–");
    }
    return "?";
}

juce::Colour statusColour (schemas::BatchItemStatus status)
{
    switch (status)
    {
        case schemas::BatchItemStatus::Done:      return theme::success();
        case schemas::BatchItemStatus::Pending:   return theme::accent();
        case schemas::BatchItemStatus::NeedsPrep: return juce::Colour (kAmberColour);
        case schemas::BatchItemStatus::Running:   return theme::accent();
        case schemas::BatchItemStatus::Failed:    return juce::Colour (kErrorColour);
        case schemas::BatchItemStatus::Skipped:   return theme::textDim();
    }
    return theme::textDim();
}

juce::String statusBadgeText (schemas::BatchItemStatus status)
{
    switch (status)
    {
        case schemas::BatchItemStatus::Done:      return "DONE";
        case schemas::BatchItemStatus::Pending:   return "CAPTURED / PENDING";
        case schemas::BatchItemStatus::NeedsPrep: return "NEEDS PREP";
        case schemas::BatchItemStatus::Running:   return "RUNNING";
        case schemas::BatchItemStatus::Failed:    return "FAILED";
        case schemas::BatchItemStatus::Skipped:   return "SKIPPED";
    }
    return {};
}

juce::Colour priorityBadgeColour (int priority)
{
    switch (std::clamp (priority, 1, 4))
    {
        case 1:  return theme::accent();
        case 2:  return theme::textDim();
        default: return theme::textDim().withAlpha (0.65f);
    }
}

juce::String profileDisplayName (const std::string& name)
{
    const auto norm = schemas::normalizeSamplingProfileName (name);
    if (norm == "full")     return "Full";
    if (norm == "smart")    return "Smart (high-fidelity)";
    if (norm == "balanced") return "Balanced";
    if (norm == "survey")   return "Survey (fast)";
    return juce::String (name);
}

juce::String formatIntList (const std::vector<int>& values)
{
    juce::StringArray parts;
    for (const int v : values)
        parts.add (juce::String (v));
    return parts.joinIntoString (", ");
}

bool parseIntList (const juce::String& text,
                   std::vector<int>&   outValues,
                   std::string&        outError,
                   const char*         fieldName)
{
    outValues.clear();
    if (text.trim().isEmpty())
        return true;

    juce::StringArray tokens;
    tokens.addTokens (text, ",", "");
    for (const auto& rawTok : tokens)
    {
        const auto tok = rawTok.trim();
        if (tok.isEmpty())
            continue;
        std::size_t pos = 0;
        try
        {
            const int v = std::stoi (tok.toStdString(), &pos);
            if (pos != static_cast<std::size_t> (tok.length()))
            {
                outError = std::string (fieldName) + ": invalid integer '" + tok.toStdString() + "'";
                return false;
            }
            outValues.push_back (v);
        }
        catch (...)
        {
            outError = std::string (fieldName) + ": invalid integer '" + tok.toStdString() + "'";
            return false;
        }
    }
    return true;
}

bool parseSingleInt (const juce::String& text,
                     int                 defaultValue,
                     int&                outValue,
                     std::string&        outError,
                     const char*         fieldName)
{
    const auto tok = text.trim();
    if (tok.isEmpty())
    {
        outValue = defaultValue;
        return true;
    }
    std::size_t pos = 0;
    try
    {
        const int v = std::stoi (tok.toStdString(), &pos);
        if (pos != static_cast<std::size_t> (tok.length()))
        {
            outError = std::string (fieldName) + ": invalid integer '" + tok.toStdString() + "'";
            return false;
        }
        outValue = v;
        return true;
    }
    catch (...)
    {
        outError = std::string (fieldName) + ": invalid integer '" + tok.toStdString() + "'";
        return false;
    }
}

juce::String estimateProfileCellsText (const schemas::SamplingProfileConfig& cfg)
{
    constexpr int kRefSpan = 36;  // 3-octave reference range
    const int notes = cfg.targetNotes >= 2
                          ? cfg.targetNotes
                          : (1 + kRefSpan / std::max (1, cfg.noteStep > 0 ? cfg.noteStep : 3));
    const int vels    = cfg.velocities.empty()       ? 3 : static_cast<int> (cfg.velocities.size());
    const int cc1     = cfg.cc1.empty()              ? 1 : static_cast<int> (cfg.cc1.size());
    const int cc11    = cfg.cc11.empty()             ? 1 : static_cast<int> (cfg.cc11.size());
    const int reps    = cfg.maxRepetitions > 0       ? cfg.maxRepetitions : 6;
    const int legIvs  = cfg.legatoIntervals.empty()  ? 3 : static_cast<int> (cfg.legatoIntervals.size());
    const int legDirs = cfg.legatoDirections.empty() ? 2 : static_cast<int> (cfg.legatoDirections.size());

    const int sustainCells = notes * vels * cc1 * cc11 * reps;
    const int legatoCells  = sustainCells * legIvs * legDirs;

    return "Est. cells / articulation (3-oct): ~"
           + juce::String (sustainCells) + " Short/Sustain"
           + app::utf8 (u8"  ·  ~")
           + juce::String (legatoCells) + " Legato";
}

/** Compact modal dialog for inspecting built-in sampling profiles and creating,
 *  duplicating, editing, or deleting custom sampling profiles. */
class ManageProfilesDialog final : public juce::Component,
                                   private juce::ListBoxModel
{
public:
    ManageProfilesDialog (project::CaptureSprintSession& sessionRef,
                          std::string                    initialProfile,
                          std::function<void()>          onChangedCb)
        : session (sessionRef),
          onChanged (std::move (onChangedCb))
    {
        listHeaderLabel.setColour (juce::Label::textColourId, theme::text());
        listHeaderLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        listHeaderLabel.setText ("Sampling Profiles", juce::dontSendNotification);
        addAndMakeVisible (listHeaderLabel);

        profileList.setColour (juce::ListBox::backgroundColourId, theme::surface());
        profileList.setColour (juce::ListBox::outlineColourId,    theme::border());
        profileList.setOutlineThickness (1);
        profileList.setRowHeight (26);
        addAndMakeVisible (profileList);

        auto styleLbl = [] (juce::Label& l, const juce::String& text)
        {
            l.setColour (juce::Label::textColourId, theme::text());
            l.setFont (juce::FontOptions (12.0f, juce::Font::bold));
            l.setText (text, juce::dontSendNotification);
        };
        styleLbl (nameLabel,       "Name");
        styleLbl (targetNotesLbl,  "Target Notes (0 = step)");
        styleLbl (noteStepLbl,     "Note Step (semitones)");
        styleLbl (velocitiesLbl,   "Velocities (1..127)");
        styleLbl (cc1Lbl,          "CC1 Values (-1..127)");
        styleLbl (cc11Lbl,         "CC11 Values (-1..127)");
        styleLbl (maxRepsLbl,      "Max Repetitions (0 = auto)");
        styleLbl (warmupRepsLbl,   "Warmup Reps (-1 = default)");
        styleLbl (legIntervalsLbl, "Legato Intervals (1..24)");
        styleLbl (legDirsLbl,      "Legato Directions");

        for (auto* l : { &nameLabel, &targetNotesLbl, &noteStepLbl, &velocitiesLbl,
                         &cc1Lbl, &cc11Lbl, &maxRepsLbl, &warmupRepsLbl,
                         &legIntervalsLbl, &legDirsLbl })
        {
            addAndMakeVisible (*l);
        }

        juce::Component::SafePointer<ManageProfilesDialog> safeSelf (this);
        auto styleEd = [this, safeSelf] (juce::TextEditor& ed, const juce::String& placeholder)
        {
            ed.setMultiLine (false);
            ed.setColour (juce::TextEditor::backgroundColourId, theme::surface());
            ed.setColour (juce::TextEditor::textColourId,       theme::text());
            ed.setColour (juce::TextEditor::outlineColourId,    theme::border());
            ed.setFont (juce::FontOptions (12.5f));
            ed.setTextToShowWhenEmpty (placeholder, theme::textDim());
            ed.onTextChange = [safeSelf]
            {
                if (safeSelf != nullptr && ! safeSelf->syncingForm)
                    safeSelf->updateLiveEstimate();
            };
            addAndMakeVisible (ed);
        };

        styleEd (nameEditor,       "e.g. strings_fast");
        styleEd (targetNotesEd,    "0");
        styleEd (noteStepEd,       "3");
        styleEd (velocitiesEd,     "default (40, 80, 110)");
        styleEd (cc1Ed,            "default (80)");
        styleEd (cc11Ed,           "default (127)");
        styleEd (maxRepsEd,        "0");
        styleEd (warmupRepsEd,     "-1");
        styleEd (legIntervalsEd,   "default (2, 5, 7)");

        legDirsCombo.addItem ("Up & Down", 1);
        legDirsCombo.addItem ("Up",        2);
        legDirsCombo.addItem ("Down",      3);
        legDirsCombo.setSelectedId (1, juce::dontSendNotification);
        legDirsCombo.onChange = [safeSelf]
        {
            if (safeSelf != nullptr && ! safeSelf->syncingForm)
                safeSelf->updateLiveEstimate();
        };
        addAndMakeVisible (legDirsCombo);

        estimateLabel.setColour (juce::Label::textColourId, theme::accent());
        estimateLabel.setFont (juce::FontOptions (12.0f, juce::Font::bold));
        addAndMakeVisible (estimateLabel);

        statusLabel.setColour (juce::Label::textColourId, theme::textDim());
        statusLabel.setFont (juce::FontOptions (12.0f));
        addAndMakeVisible (statusLabel);

        saveButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->handleSave();
        };
        duplicateButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->handleDuplicate();
        };
        deleteButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->handleDelete();
        };
        closeButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->closeModal();
        };

        addAndMakeVisible (saveButton);
        addAndMakeVisible (duplicateButton);
        addAndMakeVisible (deleteButton);
        addAndMakeVisible (closeButton);

        reloadProfileList (initialProfile);
        setSize (660, 468);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg());
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced (16);

        // Footer buttons
        auto footer = b.removeFromBottom (32);
        closeButton.setBounds (footer.removeFromRight (84));
        footer.removeFromRight (8);
        deleteButton.setBounds (footer.removeFromRight (82));
        footer.removeFromRight (8);
        duplicateButton.setBounds (footer.removeFromRight (92));
        footer.removeFromRight (8);
        saveButton.setBounds (footer.removeFromRight (106));
        b.removeFromBottom (10);

        // Left list
        auto left = b.removeFromLeft (188);
        listHeaderLabel.setBounds (left.removeFromTop (20));
        left.removeFromTop (6);
        profileList.setBounds (left);
        b.removeFromLeft (16);

        // Right form
        auto right = b;
        auto layoutSingle = [&right] (juce::Label& l, juce::Component& c)
        {
            l.setBounds (right.removeFromTop (16));
            right.removeFromTop (2);
            c.setBounds (right.removeFromTop (26));
            right.removeFromTop (8);
        };
        auto layoutPair = [&right] (juce::Label& l1, juce::Component& c1,
                                    juce::Label& l2, juce::Component& c2)
        {
            auto lblRow = right.removeFromTop (16);
            const int halfW = (lblRow.getWidth() - 10) / 2;
            l1.setBounds (lblRow.removeFromLeft (halfW));
            lblRow.removeFromLeft (10);
            l2.setBounds (lblRow);
            right.removeFromTop (2);

            auto edRow = right.removeFromTop (26);
            c1.setBounds (edRow.removeFromLeft (halfW));
            edRow.removeFromLeft (10);
            c2.setBounds (edRow);
            right.removeFromTop (8);
        };

        layoutSingle (nameLabel, nameEditor);
        layoutPair   (targetNotesLbl, targetNotesEd, noteStepLbl, noteStepEd);
        layoutSingle (velocitiesLbl, velocitiesEd);
        layoutPair   (cc1Lbl, cc1Ed, cc11Lbl, cc11Ed);
        layoutPair   (maxRepsLbl, maxRepsEd, warmupRepsLbl, warmupRepsEd);
        layoutPair   (legIntervalsLbl, legIntervalsEd, legDirsLbl, legDirsCombo);

        estimateLabel.setBounds (right.removeFromTop (20));
        right.removeFromTop (4);
        statusLabel.setBounds (right.removeFromTop (22));
    }

private:
    int getNumRows() override
    {
        return static_cast<int> (profileNames.size());
    }

    void paintListBoxItem (int rowNumber, juce::Graphics& g,
                           int width, int height, bool rowIsSelected) override
    {
        if (rowNumber < 0 || static_cast<std::size_t> (rowNumber) >= profileNames.size())
            return;

        const auto& name    = profileNames[static_cast<std::size_t> (rowNumber)];
        const bool  builtIn = schemas::isBuiltInSamplingProfile (name);

        g.fillAll (rowIsSelected ? theme::surfaceHi() : theme::surface());
        g.setColour (theme::border());
        g.fillRect (0, height - 1, width, 1);

        g.setFont (juce::FontOptions (12.5f, rowIsSelected ? juce::Font::bold : juce::Font::plain));
        g.setColour (theme::text());
        g.drawText (profileDisplayName (name), 8, 0, width - (builtIn ? 62 : 16), height,
                    juce::Justification::centredLeft, true);

        if (builtIn)
        {
            g.setFont (juce::FontOptions (10.5f));
            g.setColour (theme::textDim());
            g.drawText ("built-in", width - 56, 0, 50, height,
                        juce::Justification::centredRight, false);
        }
    }

    void selectedRowsChanged (int lastRowSelected) override
    {
        if (syncingList)
            return;
        if (lastRowSelected >= 0 && static_cast<std::size_t> (lastRowSelected) < profileNames.size())
            loadProfileIntoForm (profileNames[static_cast<std::size_t> (lastRowSelected)]);
    }

    void reloadProfileList (const std::string& selectName)
    {
        profileNames = session.availableProfileNames();
        syncingList = true;
        profileList.updateContent();

        int targetRow = 0;
        const auto normTarget = schemas::normalizeSamplingProfileName (selectName);
        for (std::size_t i = 0; i < profileNames.size(); ++i)
        {
            if (profileNames[i] == normTarget || profileNames[i] == selectName)
            {
                targetRow = static_cast<int> (i);
                break;
            }
        }
        profileList.selectRow (targetRow);
        profileList.repaint();
        syncingList = false;

        if (! profileNames.empty())
            loadProfileIntoForm (profileNames[static_cast<std::size_t> (targetRow)]);
    }

    void loadProfileIntoForm (const std::string& name)
    {
        selectedName = name;
        const bool builtIn = schemas::isBuiltInSamplingProfile (name);
        const auto cfg = session.getProfileConfig (name)
                             .value_or (*schemas::getBuiltInSamplingProfile ("full"));

        syncingForm = true;
        nameEditor.setText (juce::String (name), false);
        targetNotesEd.setText (juce::String (cfg.targetNotes), false);
        noteStepEd.setText (juce::String (cfg.noteStep), false);
        velocitiesEd.setText (formatIntList (cfg.velocities), false);
        cc1Ed.setText (formatIntList (cfg.cc1), false);
        cc11Ed.setText (formatIntList (cfg.cc11), false);
        maxRepsEd.setText (juce::String (cfg.maxRepetitions), false);
        warmupRepsEd.setText (juce::String (cfg.warmupRepetitions), false);
        legIntervalsEd.setText (formatIntList (cfg.legatoIntervals), false);

        if (cfg.legatoDirections.size() == 1 && cfg.legatoDirections[0] == schemas::LegatoDirection::Up)
            legDirsCombo.setSelectedId (2, juce::dontSendNotification);
        else if (cfg.legatoDirections.size() == 1 && cfg.legatoDirections[0] == schemas::LegatoDirection::Down)
            legDirsCombo.setSelectedId (3, juce::dontSendNotification);
        else
            legDirsCombo.setSelectedId (1, juce::dontSendNotification);
        syncingForm = false;

        const bool editable = ! builtIn;
        for (auto* ed : { &nameEditor, &targetNotesEd, &noteStepEd, &velocitiesEd,
                          &cc1Ed, &cc11Ed, &maxRepsEd, &warmupRepsEd, &legIntervalsEd })
        {
            ed->setReadOnly (! editable);
            ed->setAlpha (editable ? 1.0f : 0.72f);
        }
        legDirsCombo.setEnabled (editable);
        saveButton.setEnabled (editable);
        deleteButton.setEnabled (editable);
        duplicateButton.setEnabled (true);

        estimateLabel.setText (estimateProfileCellsText (cfg), juce::dontSendNotification);
        setStatus (builtIn ? "Built-in profile (read-only). Click Duplicate to customize."
                           : "Edit fields and click Save Profile.",
                   false);
    }

    bool parseForm (schemas::SamplingProfileConfig& outCfg, std::string& outError) const
    {
        outCfg = {};
        if (! parseSingleInt (targetNotesEd.getText(), 0, outCfg.targetNotes, outError, "Target Notes"))
            return false;
        if (! parseSingleInt (noteStepEd.getText(), 0, outCfg.noteStep, outError, "Note Step"))
            return false;
        if (! parseIntList (velocitiesEd.getText(), outCfg.velocities, outError, "Velocities"))
            return false;
        if (! parseIntList (cc1Ed.getText(), outCfg.cc1, outError, "CC1"))
            return false;
        if (! parseIntList (cc11Ed.getText(), outCfg.cc11, outError, "CC11"))
            return false;
        if (! parseSingleInt (maxRepsEd.getText(), 0, outCfg.maxRepetitions, outError, "Max Repetitions"))
            return false;
        if (! parseSingleInt (warmupRepsEd.getText(), -1, outCfg.warmupRepetitions, outError, "Warmup Reps"))
            return false;
        if (! parseIntList (legIntervalsEd.getText(), outCfg.legatoIntervals, outError, "Legato Intervals"))
            return false;

        switch (legDirsCombo.getSelectedId())
        {
            case 2:  outCfg.legatoDirections = { schemas::LegatoDirection::Up }; break;
            case 3:  outCfg.legatoDirections = { schemas::LegatoDirection::Down }; break;
            default: outCfg.legatoDirections = { schemas::LegatoDirection::Up, schemas::LegatoDirection::Down }; break;
        }
        return true;
    }

    void updateLiveEstimate()
    {
        schemas::SamplingProfileConfig cfg;
        std::string err;
        if (! parseForm (cfg, err))
        {
            estimateLabel.setText ("Check input: " + juce::String (err), juce::dontSendNotification);
            return;
        }
        estimateLabel.setText (estimateProfileCellsText (cfg), juce::dontSendNotification);
    }

    void handleSave()
    {
        const std::string newName = nameEditor.getText().trim().toStdString();
        schemas::SamplingProfileConfig cfg;
        std::string err;
        if (! parseForm (cfg, err))
        {
            setStatus (juce::String (err), true);
            return;
        }
        if (! session.saveCustomProfile (newName, cfg, err))
        {
            setStatus (juce::String (err), true);
            return;
        }
        reloadProfileList (newName);
        setStatus ("Saved profile '" + juce::String (newName) + "'.", false);
        if (onChanged)
            onChanged();
    }

    void handleDuplicate()
    {
        const auto baseCfg = session.getProfileConfig (selectedName)
                                 .value_or (*schemas::getBuiltInSamplingProfile ("balanced"));
        const std::string base = selectedName.empty() ? "custom" : selectedName;
        std::string candidate = base + "_custom";
        int suffix = 2;
        while (session.getProfileConfig (candidate).has_value())
            candidate = base + "_custom_" + std::to_string (suffix++);

        std::string err;
        if (! session.saveCustomProfile (candidate, baseCfg, err))
        {
            setStatus (juce::String (err), true);
            return;
        }
        reloadProfileList (candidate);
        setStatus ("Created '" + juce::String::fromUTF8 (candidate.c_str()) + app::utf8 (u8"' — edit fields and click Save Profile."), false);
        if (onChanged)
            onChanged();
    }

    void handleDelete()
    {
        if (selectedName.empty() || schemas::isBuiltInSamplingProfile (selectedName))
            return;

        const std::string toDelete = selectedName;
        std::string err;
        if (! session.deleteCustomProfile (toDelete, err))
        {
            setStatus (juce::String (err), true);
            return;
        }
        reloadProfileList ("full");
        setStatus ("Deleted profile '" + juce::String (toDelete) + "'.", false);
        if (onChanged)
            onChanged();
    }

    void setStatus (const juce::String& msg, bool isError)
    {
        statusLabel.setColour (juce::Label::textColourId,
                               isError ? juce::Colour (kErrorColour) : theme::textDim());
        statusLabel.setText (msg, juce::dontSendNotification);
    }

    void closeModal()
    {
        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState (0);
    }

    project::CaptureSprintSession& session;
    std::function<void()>          onChanged;
    std::vector<std::string>       profileNames;
    std::string                    selectedName;
    bool                           syncingList { false };
    bool                           syncingForm { false };

    juce::Label       listHeaderLabel;
    juce::ListBox     profileList { "profiles-list", this };

    juce::Label       nameLabel;
    juce::TextEditor  nameEditor;
    juce::Label       targetNotesLbl;
    juce::TextEditor  targetNotesEd;
    juce::Label       noteStepLbl;
    juce::TextEditor  noteStepEd;
    juce::Label       velocitiesLbl;
    juce::TextEditor  velocitiesEd;
    juce::Label       cc1Lbl;
    juce::TextEditor  cc1Ed;
    juce::Label       cc11Lbl;
    juce::TextEditor  cc11Ed;
    juce::Label       maxRepsLbl;
    juce::TextEditor  maxRepsEd;
    juce::Label       warmupRepsLbl;
    juce::TextEditor  warmupRepsEd;
    juce::Label       legIntervalsLbl;
    juce::TextEditor  legIntervalsEd;
    juce::Label       legDirsLbl;
    juce::ComboBox    legDirsCombo;
    juce::Label       estimateLabel;
    juce::Label       statusLabel;

    juce::TextButton  saveButton      { "Save Profile" };
    juce::TextButton  duplicateButton { "Duplicate" };
    juce::TextButton  deleteButton    { "Delete" };
    juce::TextButton  closeButton     { "Close" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ManageProfilesDialog)
};

/** Compact modal dialog for "New from Expression Maps…": lets the user choose
 *  a folder of `.expressionmap` / `.plist` files, an output root folder, and a
 *  library name to generate a fresh `batch_plan.yaml`. */
class CreateSprintFromMapsDialog final : public juce::Component
{
public:
    using ConfirmCallback = std::function<void (juce::File                   exprMapFolder,
                                                juce::File                   outputRoot,
                                                std::string                  libraryName,
                                                project::CreateSprintOptions options)>;

    explicit CreateSprintFromMapsDialog (std::vector<std::string> availableProfiles,
                                         ConfirmCallback          onConfirmCb)
        : profileNames (std::move (availableProfiles)),
          onConfirm (std::move (onConfirmCb))
    {
        introLabel.setColour (juce::Label::textColourId, theme::textDim());
        introLabel.setFont (juce::FontOptions (13.0f));
        introLabel.setJustificationType (juce::Justification::topLeft);
        introLabel.setText (
            "Scan a folder of Cubase (.expressionmap) or Logic (.plist) files "
            "and generate a new batch_plan.yaml ready for Capture Sprint.",
            juce::dontSendNotification);
        addAndMakeVisible (introLabel);

        auto styleHeader = [] (juce::Label& l, const juce::String& text)
        {
            l.setColour (juce::Label::textColourId, theme::text());
            l.setFont (juce::FontOptions (13.0f, juce::Font::bold));
            l.setText (text, juce::dontSendNotification);
        };
        styleHeader (mapsHeaderLabel,    "Expression maps folder");
        styleHeader (outputHeaderLabel,  "Output root folder");
        styleHeader (libraryHeaderLabel, "Library name");
        addAndMakeVisible (mapsHeaderLabel);
        addAndMakeVisible (outputHeaderLabel);
        addAndMakeVisible (libraryHeaderLabel);

        auto stylePath = [] (juce::Label& l)
        {
            l.setColour (juce::Label::backgroundColourId, theme::surface());
            l.setColour (juce::Label::outlineColourId,    theme::border());
            l.setColour (juce::Label::textColourId,       theme::textDim());
            l.setFont (juce::FontOptions (12.5f));
            l.setMinimumHorizontalScale (0.7f);
        };
        stylePath (mapsPathLabel);
        stylePath (outputPathLabel);
        addAndMakeVisible (mapsPathLabel);
        addAndMakeVisible (outputPathLabel);

        juce::Component::SafePointer<CreateSprintFromMapsDialog> safeSelf (this);
        browseMapsButton.setButtonText (app::utf8 (u8"Browse…"));
        browseMapsButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->browseMapsFolder();
        };
        addAndMakeVisible (browseMapsButton);

        browseOutputButton.setButtonText (app::utf8 (u8"Browse…"));
        browseOutputButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->browseOutputFolder();
        };
        addAndMakeVisible (browseOutputButton);

        libraryEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
        libraryEditor.setColour (juce::TextEditor::textColourId,       theme::text());
        libraryEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
        libraryEditor.setFont (juce::FontOptions (13.5f));
        libraryEditor.setTextToShowWhenEmpty ("e.g. Albion Colossus", theme::textDim());
        libraryEditor.onTextChange = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->updateValidation();
        };
        libraryEditor.onReturnKey = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->tryConfirm();
        };
        libraryEditor.onEscapeKey = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->closeModal (0);
        };
        addAndMakeVisible (libraryEditor);

        profileLabel.setColour (juce::Label::textColourId, theme::text());
        profileLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        profileLabel.setText ("Profile", juce::dontSendNotification);
        addAndMakeVisible (profileLabel);

        if (profileNames.empty())
            profileNames = schemas::builtInSamplingProfileNames();
        for (std::size_t i = 0; i < profileNames.size(); ++i)
            profileCombo.addItem (profileDisplayName (profileNames[i]), static_cast<int> (i) + 1);
        profileCombo.setSelectedId (1, juce::dontSendNotification);
        addAndMakeVisible (profileCombo);

        cc1OffShortsToggle.setColour (juce::ToggleButton::textColourId, theme::text());
        cc1OffShortsToggle.setToggleState (true, juce::dontSendNotification);
        cc1OffShortsToggle.setTooltip (
            app::utf8 (u8"Prevents sweeping CC1 on Short articulations — required when CC1 selects short sub-articulations (e.g. CSS)"));
        addAndMakeVisible (cc1OffShortsToggle);

        previewLabel.setFont (juce::FontOptions (12.0f));
        previewLabel.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (previewLabel);

        cancelButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->closeModal (0);
        };
        createButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->tryConfirm();
        };
        addAndMakeVisible (cancelButton);
        addAndMakeVisible (createButton);

        updateValidation();
        setSize (560, 386);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg());
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced (16);

        introLabel.setBounds (b.removeFromTop (36));
        b.removeFromTop (8);

        mapsHeaderLabel.setBounds (b.removeFromTop (18));
        b.removeFromTop (4);
        auto mapsRow = b.removeFromTop (28);
        browseMapsButton.setBounds (mapsRow.removeFromRight (92));
        mapsRow.removeFromRight (8);
        mapsPathLabel.setBounds (mapsRow);
        b.removeFromTop (10);

        outputHeaderLabel.setBounds (b.removeFromTop (18));
        b.removeFromTop (4);
        auto outRow = b.removeFromTop (28);
        browseOutputButton.setBounds (outRow.removeFromRight (92));
        outRow.removeFromRight (8);
        outputPathLabel.setBounds (outRow);
        b.removeFromTop (10);

        libraryHeaderLabel.setBounds (b.removeFromTop (18));
        b.removeFromTop (4);
        libraryEditor.setBounds (b.removeFromTop (28));
        b.removeFromTop (10);

        auto optionsRow = b.removeFromTop (28);
        profileLabel.setBounds (optionsRow.removeFromLeft (50));
        optionsRow.removeFromLeft (6);
        profileCombo.setBounds (optionsRow.removeFromLeft (140));
        optionsRow.removeFromLeft (14);
        cc1OffShortsToggle.setBounds (optionsRow);
        b.removeFromTop (10);

        auto buttons = b.removeFromBottom (32);
        cancelButton.setBounds (buttons.removeFromRight (90));
        buttons.removeFromRight (8);
        createButton.setBounds (buttons.removeFromRight (110));
        b.removeFromBottom (8);

        previewLabel.setBounds (b);
    }

private:
    void browseMapsFolder()
    {
        const auto startDir = mapsDir.isDirectory()
                                  ? mapsDir
                                  : juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        folderChooser = std::make_unique<juce::FileChooser> (
            app::utf8 (u8"Choose folder containing .expressionmap / .plist files…"),
            startDir,
            "*");
        juce::Component::SafePointer<CreateSprintFromMapsDialog> safeSelf (this);
        folderChooser->launchAsync (
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safeSelf] (const juce::FileChooser& fc)
            {
                if (safeSelf == nullptr)
                    return;
                const auto chosen = fc.getResult();
                if (chosen.isDirectory())
                {
                    safeSelf->mapsDir = chosen;
                    if (safeSelf->libraryEditor.getText().trim().isEmpty())
                        safeSelf->libraryEditor.setText (chosen.getFileName(), juce::dontSendNotification);
                    safeSelf->updateValidation();
                }
            });
    }

    void browseOutputFolder()
    {
        const auto startDir = outputDir.isDirectory()
                                  ? outputDir
                                  : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
        folderChooser = std::make_unique<juce::FileChooser> (
            app::utf8 (u8"Choose output root folder for batch_plan.yaml and projects…"),
            startDir,
            "*");
        juce::Component::SafePointer<CreateSprintFromMapsDialog> safeSelf (this);
        folderChooser->launchAsync (
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safeSelf] (const juce::FileChooser& fc)
            {
                if (safeSelf == nullptr)
                    return;
                const auto chosen = fc.getResult();
                if (chosen.getFullPathName().isNotEmpty())
                {
                    safeSelf->outputDir = chosen;
                    safeSelf->updateValidation();
                }
            });
    }

    void updateValidation()
    {
        mapsPathLabel.setText (
            mapsDir.getFullPathName().isNotEmpty() ? mapsDir.getFullPathName() : "No folder selected",
            juce::dontSendNotification);
        outputPathLabel.setText (
            outputDir.getFullPathName().isNotEmpty() ? outputDir.getFullPathName() : "No folder selected",
            juce::dontSendNotification);

        bool valid = false;
        juce::String msg;
        if (! mapsDir.isDirectory())
        {
            msg = "Choose a folder containing .expressionmap or .plist files.";
        }
        else
        {
            const auto maps = project::CaptureSprintSession::findExpressionMapFiles (mapsDir);
            if (maps.empty())
            {
                msg = "No .expressionmap or .plist files found in the chosen folder.";
            }
            else if (outputDir.getFullPathName().isEmpty())
            {
                msg = juce::String (static_cast<int> (maps.size()))
                      + " expression map(s) found. Choose an output root folder.";
            }
            else if (libraryEditor.getText().trim().isEmpty())
            {
                msg = "Enter a library name.";
            }
            else
            {
                valid = true;
                msg = "Found " + juce::String (static_cast<int> (maps.size()))
                      + " map(s). Will create "
                      + outputDir.getChildFile ("batch_plan.yaml").getFullPathName();
            }
        }

        previewLabel.setColour (juce::Label::textColourId,
                                valid ? theme::textDim() : juce::Colour (kErrorColour));
        previewLabel.setText (msg, juce::dontSendNotification);
        createButton.setEnabled (valid);
    }

    void tryConfirm()
    {
        if (! createButton.isEnabled())
            return;

        auto cb = std::move (onConfirm);
        const auto mDir = mapsDir;
        const auto oDir = outputDir;
        const auto lib  = libraryEditor.getText().trim().toStdString();
        project::CreateSprintOptions opts;
        const int selIdx = profileCombo.getSelectedId() - 1;
        opts.samplingProfile = (selIdx >= 0 && static_cast<std::size_t> (selIdx) < profileNames.size())
                                   ? profileNames[static_cast<std::size_t> (selIdx)]
                                   : std::string ("full");
        opts.cc1OffForShorts = cc1OffShortsToggle.getToggleState();
        closeModal (1);
        if (cb)
            cb (mDir, oDir, lib, opts);
    }

    void closeModal (int result)
    {
        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState (result);
    }

    juce::File               mapsDir;
    juce::File               outputDir;
    std::vector<std::string> profileNames;
    ConfirmCallback          onConfirm;

    juce::Label      introLabel;
    juce::Label      mapsHeaderLabel;
    juce::Label      mapsPathLabel;
    juce::TextButton browseMapsButton;
    juce::Label      outputHeaderLabel;
    juce::Label      outputPathLabel;
    juce::TextButton browseOutputButton;
    juce::Label        libraryHeaderLabel;
    juce::TextEditor   libraryEditor;
    juce::Label        profileLabel;
    juce::ComboBox     profileCombo;
    juce::ToggleButton cc1OffShortsToggle { "Disable CC1 sweep on Shorts" };
    juce::Label        previewLabel;
    juce::TextButton createButton { "Create Plan" };
    juce::TextButton cancelButton { "Cancel" };
    std::unique_ptr<juce::FileChooser> folderChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CreateSprintFromMapsDialog)
};

}  // namespace

// ── ArticulationTableModel ───────────────────────────────────────────────────

class CaptureSprintDialog::ArticulationTableModel final : public juce::TableListBoxModel
{
public:
    using OnChanged = std::function<void (const std::vector<project::SprintArticulationRow>&)>;

    explicit ArticulationTableModel (OnChanged onChangedCb)
        : onChanged (std::move (onChangedCb))
    {
    }

    void setRows (std::vector<project::SprintArticulationRow> newRows)
    {
        rows = std::move (newRows);
    }

    int getNumRows() override
    {
        return static_cast<int> (rows.size());
    }

    void paintRowBackground (juce::Graphics& g, int rowNumber, int width, int height,
                             bool /*rowIsSelected*/) override
    {
        g.fillAll ((rowNumber % 2 == 0) ? theme::surface() : theme::surface().brighter (0.03f));
        g.setColour (theme::border());
        g.fillRect (0, height - 1, width, 1);
    }

    void paintCell (juce::Graphics& g, int rowNumber, int columnId,
                    int width, int height, bool /*rowIsSelected*/) override
    {
        if (columnId != 2 || rowNumber < 0 || static_cast<std::size_t> (rowNumber) >= rows.size())
            return;

        const auto& r = rows[static_cast<std::size_t> (rowNumber)];
        g.setFont (juce::FontOptions (12.5f));
        g.setColour (r.measure ? theme::text() : theme::textDim());
        g.drawText (juce::String (r.name), 6, 0, width - 10, height,
                    juce::Justification::centredLeft, true);
    }

    juce::Component* refreshComponentForCell (int rowNumber, int columnId,
                                              bool /*isRowSelected*/,
                                              juce::Component* existingComponentToUpdate) override
    {
        if (rowNumber < 0 || static_cast<std::size_t> (rowNumber) >= rows.size())
        {
            delete existingComponentToUpdate;
            return nullptr;
        }

        const auto idx = static_cast<std::size_t> (rowNumber);

        if (columnId == 1)
        {
            auto* cell = dynamic_cast<MeasureCell*> (existingComponentToUpdate);
            if (cell == nullptr)
            {
                delete existingComponentToUpdate;
                cell = new MeasureCell (*this);
            }
            cell->update (idx, rows[idx].measure);
            return cell;
        }

        if (columnId == 3)
        {
            auto* cell = dynamic_cast<TypeCell*> (existingComponentToUpdate);
            if (cell == nullptr)
            {
                delete existingComponentToUpdate;
                cell = new TypeCell (*this);
            }
            cell->update (idx, rows[idx].type, rows[idx].measure);
            return cell;
        }

        delete existingComponentToUpdate;
        return nullptr;
    }

private:
    static int typeToComboId (schemas::ArticulationType t) noexcept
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

    static schemas::ArticulationType comboIdToType (int id) noexcept
    {
        switch (id)
        {
            case 1:  return schemas::ArticulationType::Short;
            case 2:  return schemas::ArticulationType::Sustain;
            case 3:  return schemas::ArticulationType::Legato;
            case 4:  return schemas::ArticulationType::Trill;
            default: return schemas::ArticulationType::Sustain;
        }
    }

    void handleMeasureToggled (std::size_t idx, bool measure)
    {
        if (idx >= rows.size() || rows[idx].measure == measure)
            return;
        rows[idx].measure = measure;
        if (onChanged)
            onChanged (rows);
    }

    void handleTypeChanged (std::size_t idx, schemas::ArticulationType type)
    {
        if (idx >= rows.size() || rows[idx].type == type)
            return;
        rows[idx].type = type;
        if (onChanged)
            onChanged (rows);
    }

    class MeasureCell final : public juce::Component
    {
    public:
        explicit MeasureCell (ArticulationTableModel& ownerRef)
            : owner (ownerRef)
        {
            toggle.onClick = [this]
            {
                if (! updating)
                    owner.handleMeasureToggled (rowIdx, toggle.getToggleState());
            };
            addAndMakeVisible (toggle);
        }

        void update (std::size_t row, bool checked)
        {
            updating = true;
            rowIdx   = row;
            toggle.setToggleState (checked, juce::dontSendNotification);
            updating = false;
        }

        void resized() override
        {
            const int s = 22;
            toggle.setBounds ((getWidth() - s) / 2, (getHeight() - s) / 2, s, s);
        }

    private:
        ArticulationTableModel& owner;
        juce::ToggleButton      toggle;
        std::size_t             rowIdx   { 0 };
        bool                    updating { false };
    };

    class TypeCell final : public juce::Component
    {
    public:
        explicit TypeCell (ArticulationTableModel& ownerRef)
            : owner (ownerRef)
        {
            combo.addItem ("Short",   1);
            combo.addItem ("Sustain", 2);
            combo.addItem ("Legato",  3);
            combo.addItem ("Trill",   4);
            combo.setTooltip (app::utf8 (
                u8"Short: 100 ms hold, RMS-derivative onset (no plateau or steady pitch needed — "
                u8"staccato, marcato, stabs, runs, clusters, rips, one-shot swells/crescendos/glissandi).\n"
                u8"Sustain: 3000 ms hold, perceptual attack into steady plateau — "
                u8"longs, sustained chords, tremolos, piano, or note-off-gated swells.\n"
                u8"Legato: 2-note overlapping transition using YIN pitch tracking (monophonic pitch transition).\n"
                u8"Trill: 2-note simultaneous hold for libraries requiring two keys to trigger a trill."));
            combo.onChange = [this]
            {
                if (! updating)
                    owner.handleTypeChanged (rowIdx, comboIdToType (combo.getSelectedId()));
            };
            addAndMakeVisible (combo);
        }

        void update (std::size_t row, schemas::ArticulationType type, bool measured)
        {
            updating = true;
            rowIdx   = row;
            combo.setSelectedId (typeToComboId (type), juce::dontSendNotification);
            combo.setAlpha (measured ? 1.0f : 0.55f);
            updating = false;
        }

        void resized() override
        {
            combo.setBounds (getLocalBounds().reduced (3, 1));
        }

    private:
        ArticulationTableModel& owner;
        juce::ComboBox          combo;
        std::size_t             rowIdx   { 0 };
        bool                    updating { false };
    };

    OnChanged                                     onChanged;
    std::vector<project::SprintArticulationRow>   rows;
};

// ── CaptureSprintDialog ──────────────────────────────────────────────────────

CaptureSprintDialog::CaptureSprintDialog (hosting::HostedPluginManager& m,
                                          RunBatchQueueCallback         onRunBatchQueueCb)
    : manager (m),
      onRunBatchQueue (std::move (onRunBatchQueueCb))
{
    setWantsKeyboardFocus (true);

    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);

    // ── Top plan bar ─────────────────────────────────────────────────────────
    loadPlanButton.setButtonText (app::utf8 (u8"Load batch_plan.yaml…"));
    loadPlanButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->browseLoadPlan();
    };
    addAndMakeVisible (loadPlanButton);

    createFromMapsButton.setButtonText (app::utf8 (u8"New from Expression Maps…"));
    createFromMapsButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->launchCreateFromMapsDialog();
    };
    addAndMakeVisible (createFromMapsButton);

    planPathLabel.setColour (juce::Label::backgroundColourId, theme::surface());
    planPathLabel.setColour (juce::Label::outlineColourId,    theme::border());
    planPathLabel.setColour (juce::Label::textColourId,       theme::textDim());
    planPathLabel.setFont (juce::FontOptions (12.5f));
    planPathLabel.setMinimumHorizontalScale (0.7f);
    planPathLabel.setText ("No batch plan loaded", juce::dontSendNotification);
    addAndMakeVisible (planPathLabel);

    showAllToggle.setColour (juce::ToggleButton::textColourId, theme::text());
    showAllToggle.setToggleState (false, juce::dontSendNotification);
    showAllToggle.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleShowAllToggled();
    };
    addAndMakeVisible (showAllToggle);

    // ── Plugin hosting bar ───────────────────────────────────────────────────
    pluginLabel.setColour (juce::Label::textColourId, theme::text());
    pluginLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    pluginLabel.setText ("Plugin", juce::dontSendNotification);
    addAndMakeVisible (pluginLabel);

    pluginCombo.setTextWhenNothingSelected (app::utf8 (u8"Select a scanned VST3 / AU plugin…"));
    addAndMakeVisible (pluginCombo);

    loadPluginButton.setTooltip ("Load the selected plugin and open its editor window");
    loadPluginButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->loadSelectedPluginAndOpenWindow();
    };
    addAndMakeVisible (loadPluginButton);

    showWindowButton.setTooltip ("Show or bring the hosted plugin editor window to front");
    showWindowButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->openOrFocusEditorWindow();
    };
    addAndMakeVisible (showWindowButton);

    unloadPluginButton.setTooltip ("Close the plugin window and unload the hosted plugin");
    unloadPluginButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->unloadHostedPlugin();
    };
    addAndMakeVisible (unloadPluginButton);

    // ── Progress row ─────────────────────────────────────────────────────────
    progressBar.setColour (juce::ProgressBar::backgroundColourId, theme::surface());
    progressBar.setColour (juce::ProgressBar::foregroundColourId, theme::accent());
    addAndMakeVisible (progressBar);

    progressLabel.setColour (juce::Label::textColourId, theme::textDim());
    progressLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    progressLabel.setJustificationType (juce::Justification::centredRight);
    progressLabel.setText ("Captured 0 / 0", juce::dontSendNotification);
    addAndMakeVisible (progressLabel);

    // ── Left checklist ───────────────────────────────────────────────────────
    instrumentList.setColour (juce::ListBox::backgroundColourId, theme::surface());
    instrumentList.setColour (juce::ListBox::outlineColourId,    theme::border());
    instrumentList.setOutlineThickness (1);
    instrumentList.setRowHeight (30);
    addAndMakeVisible (instrumentList);

    // ── Right active-instrument detail panel ─────────────────────────────────
    stepCounterLabel.setColour (juce::Label::textColourId, theme::accent());
    stepCounterLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    addAndMakeVisible (stepCounterLabel);

    instrumentTitleLabel.setColour (juce::Label::textColourId, theme::text());
    instrumentTitleLabel.setFont (juce::FontOptions (21.0f, juce::Font::bold));
    instrumentTitleLabel.setMinimumHorizontalScale (0.65f);
    addAndMakeVisible (instrumentTitleLabel);

    libraryDetailLabel.setColour (juce::Label::textColourId, theme::textDim());
    libraryDetailLabel.setFont (juce::FontOptions (13.0f));
    libraryDetailLabel.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (libraryDetailLabel);

    projectDirLabel.setColour (juce::Label::textColourId, theme::textDim());
    projectDirLabel.setFont (juce::FontOptions (12.0f));
    projectDirLabel.setMinimumHorizontalScale (0.65f);
    addAndMakeVisible (projectDirLabel);

    // Per-instrument measurement settings row
    priorityLabel.setColour (juce::Label::textColourId, theme::text());
    priorityLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    priorityLabel.setText ("Priority", juce::dontSendNotification);
    addAndMakeVisible (priorityLabel);

    priorityCombo.addItem ("P1 (Highest)",   1);
    priorityCombo.addItem ("P2 (Core)",      2);
    priorityCombo.addItem ("P3 (Secondary)", 3);
    priorityCombo.addItem ("P4 (Backlog)",   4);
    priorityCombo.setSelectedId (2, juce::dontSendNotification);
    priorityCombo.setTooltip ("Batch scheduling priority for this instrument (P1 = highest, P4 = backlog)");
    priorityCombo.onChange = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->handlePriorityChanged();
    };
    addAndMakeVisible (priorityCombo);

    profileLabel.setColour (juce::Label::textColourId, theme::text());
    profileLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    profileLabel.setText ("Profile", juce::dontSendNotification);
    addAndMakeVisible (profileLabel);

    profileCombo.setTooltip ("Sampling grid density: Full, Balanced, Survey (fast), or custom profiles");
    profileCombo.onChange = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->handleSamplingProfileChanged();
    };
    addAndMakeVisible (profileCombo);

    editProfilesButton.setButtonText (app::utf8 (u8"Edit…"));
    editProfilesButton.setTooltip ("Inspect built-in sampling profiles or create/edit custom profiles");
    editProfilesButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->launchManageProfilesDialog();
    };
    addAndMakeVisible (editProfilesButton);
    refreshProfileCombo();

    cc1OffShortsToggle.setColour (juce::ToggleButton::textColourId, theme::text());
    cc1OffShortsToggle.setToggleState (true, juce::dontSendNotification);
    cc1OffShortsToggle.setTooltip (
        app::utf8 (u8"Prevents sweeping CC1 on Short articulations — required when CC1 selects short sub-articulations (e.g. CSS)"));
    cc1OffShortsToggle.onClick = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->handleCc1OffForShortsToggled();
    };
    addAndMakeVisible (cc1OffShortsToggle);

    setupNotesHeaderLabel.setColour (juce::Label::textColourId, theme::text());
    setupNotesHeaderLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    setupNotesHeaderLabel.setText ("Setup Notes", juce::dontSendNotification);
    addAndMakeVisible (setupNotesHeaderLabel);

    setupNotesEditor.setMultiLine (true, true);
    setupNotesEditor.setReturnKeyStartsNewLine (true);
    setupNotesEditor.setScrollbarsShown (true);
    setupNotesEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
    setupNotesEditor.setColour (juce::TextEditor::textColourId,       theme::text());
    setupNotesEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
    setupNotesEditor.setFont (juce::FontOptions (13.5f));
    setupNotesEditor.setTextToShowWhenEmpty (
        app::utf8 (u8"Optional setup notes (e.g. Disable reverb, Close mic) — saved with the plan on capture."),
        theme::textDim());
    setupNotesEditor.onTextChange = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingNotesEditor)
            safeSelf->session.setCurrentSetupNotes (safeSelf->setupNotesEditor.getText().toStdString());
    };
    setupNotesEditor.addKeyListener (this);
    addAndMakeVisible (setupNotesEditor);

    // Per-instrument articulation selection & type table (max 8 visible rows, scrollable)
    articulationsHeaderLabel.setColour (juce::Label::textColourId, theme::text());
    articulationsHeaderLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    articulationsHeaderLabel.setText ("Articulations", juce::dontSendNotification);
    addAndMakeVisible (articulationsHeaderLabel);

    articulationTableModel = std::make_unique<ArticulationTableModel> (
        [safeSelf] (const std::vector<project::SprintArticulationRow>& rows)
        {
            if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
                safeSelf->handleArticulationRowsChanged (rows);
        });
    articulationTable.setModel (articulationTableModel.get());
    articulationTable.setColour (juce::ListBox::backgroundColourId, theme::surface());
    articulationTable.setColour (juce::ListBox::outlineColourId,    theme::border());
    articulationTable.setOutlineThickness (1);
    articulationTable.setRowHeight (24);
    articulationTable.setHeaderHeight (24);
    articulationTable.getHeader().setStretchToFitActive (true);
    articulationTable.getHeader().addColumn ("Measure",      1,  66,  66,  66,
                                             juce::TableHeaderComponent::notResizableOrSortable);
    articulationTable.getHeader().addColumn ("Articulation", 2, 260, 120, 800,
                                             juce::TableHeaderComponent::notSortable);
    articulationTable.getHeader().addColumn ("Type",         3, 116, 116, 116,
                                             juce::TableHeaderComponent::notResizableOrSortable);
    addAndMakeVisible (articulationTable);

    previousButton.setTooltip ("Go back to the previous instrument in the list");
    previousButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handlePreviousClicked();
    };
    addAndMakeVisible (previousButton);

    skipButton.setTooltip ("Advance to the next instrument without changing its status (keeps needs_prep)");
    skipButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleSkipClicked();
    };
    addAndMakeVisible (skipButton);

    markSkippedButton.setTooltip ("Mark this instrument as skipped in batch_plan.yaml and advance");
    markSkippedButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleMarkSkippedClicked();
    };
    addAndMakeVisible (markSkippedButton);

    resetPendingButton.setTooltip (
        "Reset a Done, Failed, or Skipped instrument back to Pending so it will be re-measured");
    resetPendingButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleResetPendingClicked();
    };
    addAndMakeVisible (resetPendingButton);

#if JUCE_MAC
    captureNextButton.setButtonText (app::utf8 (u8"Capture & Next (⌘S)"));
#else
    captureNextButton.setButtonText ("Capture & Next (Ctrl+S)");
#endif
    captureNextButton.setColour (juce::TextButton::buttonColourId, theme::accent().darker (0.25f));
    captureNextButton.setColour (juce::TextButton::textColourOffId, theme::text());
    captureNextButton.setTooltip ("Capture current plugin state, save project & batch_plan.yaml, and advance");
    captureNextButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleCaptureAndNext();
    };
    addAndMakeVisible (captureNextButton);

    feedbackLabel.setColour (juce::Label::textColourId, theme::textDim());
    feedbackLabel.setFont (juce::FontOptions (12.5f));
    feedbackLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (feedbackLabel);

    // ── Footer actions ───────────────────────────────────────────────────────
    copyCliButton.setTooltip ("Copy the vstdelayest-cli run-batch command to the clipboard");
    copyCliButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleCopyCliCommand();
    };
    addAndMakeVisible (copyCliButton);

    runBatchQueueButton.setButtonText (app::utf8 (u8"Run Ready in Batch Queue…"));
    runBatchQueueButton.setTooltip ("Open Batch Measure & Analyze pre-loaded with all ready projects");
    runBatchQueueButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleRunReadyInBatchQueue();
    };
    addAndMakeVisible (runBatchQueueButton);

    closeButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->closeModal();
    };
    addAndMakeVisible (closeButton);

    populatePluginList();
    syncUIFromSession();
    setSize (920, 680);
}

CaptureSprintDialog::~CaptureSprintDialog()
{
    articulationTable.setModel (nullptr);
    setupNotesEditor.removeKeyListener (this);
    unloadHostedPlugin (/*updateUi=*/false);
}

bool CaptureSprintDialog::loadPlanFile (const juce::File& planFile)
{
    std::string err;
    if (! session.loadPlan (planFile, err))
    {
        setFeedback ("Failed to load plan: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return false;
    }

    setFeedback ("Loaded " + planFile.getFileName() + " ("
                 + juce::String (session.needsPrepCount()) + " needing prep).");
    syncUIFromSession();
    return true;
}

void CaptureSprintDialog::setTestStateProvider (juce::PluginDescription desc,
                                                StateProvider           provider)
{
    loadedDesc        = std::move (desc);
    testStateProvider = std::move (provider);
    syncUIFromSession();
}

void CaptureSprintDialog::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void CaptureSprintDialog::resized()
{
    auto b = getLocalBounds().reduced (16);

    // Row 1: Plan source & filter
    auto planRow = b.removeFromTop (28);
    loadPlanButton      .setBounds (planRow.removeFromLeft (158));
    planRow.removeFromLeft (8);
    createFromMapsButton.setBounds (planRow.removeFromLeft (192));
    planRow.removeFromLeft (8);
    showAllToggle       .setBounds (planRow.removeFromRight (160));
    planRow.removeFromRight (8);
    planPathLabel       .setBounds (planRow);
    b.removeFromTop (10);

    // Row 2: One-window plugin selector & controls
    auto pluginRow = b.removeFromTop (28);
    pluginLabel       .setBounds (pluginRow.removeFromLeft (52));
    unloadPluginButton.setBounds (pluginRow.removeFromRight (68));
    pluginRow.removeFromRight (6);
    showWindowButton  .setBounds (pluginRow.removeFromRight (112));
    pluginRow.removeFromRight (6);
    loadPluginButton  .setBounds (pluginRow.removeFromRight (156));
    pluginRow.removeFromRight (8);
    pluginCombo       .setBounds (pluginRow);
    b.removeFromTop (10);

    // Row 3: Progress bar + counter
    auto progRow = b.removeFromTop (20);
    progressLabel.setBounds (progRow.removeFromRight (128));
    progRow.removeFromRight (10);
    progressBar  .setBounds (progRow);
    b.removeFromTop (12);

    // Footer row
    auto footerRow = b.removeFromBottom (34);
    copyCliButton      .setBounds (footerRow.removeFromLeft (148));
    footerRow.removeFromLeft (8);
    runBatchQueueButton.setBounds (footerRow.removeFromLeft (206));
    closeButton        .setBounds (footerRow.removeFromRight (92));
    b.removeFromBottom (12);

    // Main split: left checklist + right detail panel
    const int listW = juce::jlimit (220, 300, b.getWidth() / 3);
    instrumentList.setBounds (b.removeFromLeft (listW));
    b.removeFromLeft (16);

    auto right = b;
    stepCounterLabel    .setBounds (right.removeFromTop (20));
    right.removeFromTop (4);
    instrumentTitleLabel.setBounds (right.removeFromTop (30));
    right.removeFromTop (4);
    libraryDetailLabel  .setBounds (right.removeFromTop (20));
    right.removeFromTop (2);
    projectDirLabel     .setBounds (right.removeFromTop (18));
    right.removeFromTop (10);

    // Settings row: Priority, Profile, Edit…, Disable CC1 on Shorts
    auto settingsRow = right.removeFromTop (26);
    priorityLabel.setBounds (settingsRow.removeFromLeft (46));
    settingsRow.removeFromLeft (4);
    priorityCombo.setBounds (settingsRow.removeFromLeft (104));
    settingsRow.removeFromLeft (8);
    profileLabel.setBounds (settingsRow.removeFromLeft (40));
    settingsRow.removeFromLeft (4);
    profileCombo.setBounds (settingsRow.removeFromLeft (108));
    settingsRow.removeFromLeft (4);
    editProfilesButton.setBounds (settingsRow.removeFromLeft (50));
    settingsRow.removeFromLeft (8);
    cc1OffShortsToggle.setBounds (settingsRow);
    right.removeFromTop (8);

    // Bottom of right panel: feedback + action buttons
    feedbackLabel.setBounds (right.removeFromBottom (22));
    right.removeFromBottom (8);

    auto actionRow = right.removeFromBottom (36);
    const int captureW = juce::jmin (196, actionRow.getWidth() / 3 + 24);
    captureNextButton .setBounds (actionRow.removeFromRight (captureW));
    actionRow.removeFromRight (8);
    previousButton    .setBounds (actionRow.removeFromLeft (74));
    actionRow.removeFromLeft (6);
    skipButton        .setBounds (actionRow.removeFromLeft (56));
    actionRow.removeFromLeft (6);
    markSkippedButton .setBounds (actionRow.removeFromLeft (98));
    actionRow.removeFromLeft (6);
    resetPendingButton.setBounds (actionRow.removeFromLeft (82));
    right.removeFromBottom (10);

    // Compact Setup Notes (3 rows of text)
    setupNotesHeaderLabel.setBounds (right.removeFromTop (18));
    right.removeFromTop (2);
    setupNotesEditor     .setBounds (right.removeFromTop (62));
    right.removeFromTop (10);

    // Articulations table: capped at 8 visible rows + header (220 px), scrollable
    articulationsHeaderLabel.setBounds (right.removeFromTop (18));
    right.removeFromTop (4);
    const int maxTableH = 24 + (8 * 24) + 4;
    articulationTable.setBounds (right.removeFromTop (juce::jmin (maxTableH, right.getHeight())));
}

bool CaptureSprintDialog::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress ('s', juce::ModifierKeys::commandModifier, 0))
    {
        if (captureNextButton.isEnabled())
            handleCaptureAndNext();
        return true;
    }
    return false;
}

bool CaptureSprintDialog::keyPressed (const juce::KeyPress& key,
                                      juce::Component* /*originatingComponent*/)
{
    return keyPressed (key);
}

// ── ListBoxModel ─────────────────────────────────────────────────────────────

int CaptureSprintDialog::getNumRows()
{
    return static_cast<int> (session.visibleIndices().size());
}

void CaptureSprintDialog::paintListBoxItem (int rowNumber, juce::Graphics& g,
                                            int width, int height, bool rowIsSelected)
{
    const auto& vis = session.visibleIndices();
    if (rowNumber < 0 || static_cast<std::size_t> (rowNumber) >= vis.size())
        return;

    const auto& inst = session.getPlan().instruments[vis[static_cast<std::size_t> (rowNumber)]];

    g.fillAll (rowIsSelected ? theme::surfaceHi() : theme::surface());
    g.setColour (theme::border());
    g.fillRect (0, height - 1, width, 1);

    // Status icon
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.setColour (statusColour (inst.status));
    g.drawText (statusIcon (inst.status), 8, 0, 18, height, juce::Justification::centred, false);

    // Subtle priority badge (P1..P4) on the right
    const int clampedPriority = std::clamp (inst.priority, 1, 4);
    const int badgeW = 26;
    const int badgeH = 18;
    const auto badgeRect = juce::Rectangle<int> (width - badgeW - 6,
                                                 (height - badgeH) / 2,
                                                 badgeW,
                                                 badgeH);
    g.setColour (theme::border().withAlpha (0.45f));
    g.fillRoundedRectangle (badgeRect.toFloat(), 4.0f);
    g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
    g.setColour (priorityBadgeColour (clampedPriority));
    g.drawText ("P" + juce::String (clampedPriority),
                badgeRect,
                juce::Justification::centred,
                false);

    // Instrument Name (Library)
    juce::String label (inst.instrument.empty() ? inst.id : inst.instrument);
    if (! inst.library.empty())
        label += " (" + juce::String (inst.library) + ")";

    g.setFont (juce::FontOptions (12.5f, rowIsSelected ? juce::Font::bold : juce::Font::plain));
    g.setColour (inst.status == schemas::BatchItemStatus::Skipped ? theme::textDim() : theme::text());
    g.drawText (label, 30, 0, width - badgeW - 42, height, juce::Justification::centredLeft, true);
}

void CaptureSprintDialog::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    if (session.selectIndex (row))
        syncUIFromSession();
}

void CaptureSprintDialog::selectedRowsChanged (int lastRowSelected)
{
    if (syncingListSelection)
        return;
    if (session.selectIndex (lastRowSelected))
        syncUIFromSession();
}

// ── Plugin hosting ───────────────────────────────────────────────────────────

void CaptureSprintDialog::populatePluginList()
{
    hosting::PluginScanner::loadCacheFromDiskInto (manager.getKnownPluginList());

    knownPlugins.clear();
    const auto& types = manager.getKnownPluginList().getTypes();
    for (const auto& desc : types)
        knownPlugins.push_back (desc);

    std::sort (knownPlugins.begin(), knownPlugins.end(),
               [] (const juce::PluginDescription& a, const juce::PluginDescription& b)
               {
                   const auto an = a.name.toLowerCase();
                   const auto bn = b.name.toLowerCase();
                   if (an != bn)
                       return an < bn;
                   return a.pluginFormatName.toLowerCase() < b.pluginFormatName.toLowerCase();
               });

    pluginCombo.clear (juce::dontSendNotification);
    int itemId = 1;
    for (const auto& desc : knownPlugins)
    {
        pluginCombo.addItem (desc.name + "  [" + desc.pluginFormatName + "]", itemId++);
    }
    if (pluginCombo.getNumItems() > 0)
        pluginCombo.setSelectedId (1, juce::dontSendNotification);
}

void CaptureSprintDialog::loadSelectedPluginAndOpenWindow()
{
    const int idx = pluginCombo.getSelectedItemIndex();
    if (idx < 0 || static_cast<std::size_t> (idx) >= knownPlugins.size())
    {
        setFeedback ("Select a plugin from the dropdown first.", /*isError=*/true);
        return;
    }

    const auto desc = knownPlugins[static_cast<std::size_t> (idx)];
    unloadHostedPlugin();

    const auto id = manager.loadPlugin (desc);
    if (id == 0)
    {
        setFeedback ("Failed to load plugin: " + desc.name, /*isError=*/true);
        syncUIFromSession();
        return;
    }

    loadedPluginId = id;
    loadedDesc     = desc;
    openOrFocusEditorWindow();
    setFeedback ("Loaded " + desc.name + app::utf8 (u8" — keep this window open and capture patches as you go."));
    syncUIFromSession();
}

void CaptureSprintDialog::openOrFocusEditorWindow()
{
    if (loadedPluginId == 0)
        return;

    if (editorWindow != nullptr && editorWindow->isVisible())
    {
        editorWindow->toFront (true);
        return;
    }

    auto* instance = manager.getPluginInstance (loadedPluginId);
    const auto* data = manager.getPluginData (loadedPluginId);
    if (instance == nullptr || data == nullptr || data->hasCrashed)
    {
        setFeedback ("Hosted plugin instance is unavailable.", /*isError=*/true);
        return;
    }

    closeEditorWindow();

    auto window = std::make_unique<PluginEditorWindow> (
        app::utf8 (u8"Capture Sprint — ") + data->description.name, *instance);
    auto* rawWindow = window.get();
    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);
    window->onCloseRequested = [safeSelf, rawWindow]
    {
        if (safeSelf != nullptr && safeSelf->editorWindow.get() == rawWindow)
            safeSelf->closeEditorWindow();
    };
    editorWindow = std::move (window);
}

void CaptureSprintDialog::closeEditorWindow()
{
    editorWindow.reset();
}

void CaptureSprintDialog::unloadHostedPlugin (bool updateUi)
{
    closeEditorWindow();
    if (loadedPluginId != 0)
    {
        manager.unloadPlugin (loadedPluginId);
        loadedPluginId = 0;
    }
    if (! testStateProvider)
        loadedDesc.reset();
    if (updateUi)
        syncUIFromSession();
}

// ── Actions ──────────────────────────────────────────────────────────────────

void CaptureSprintDialog::browseLoadPlan()
{
    const auto startDir = session.isLoaded()
                              ? session.getPlanFile().getParentDirectory()
                              : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    // Use "*" instead of "*.yaml;*.yml": on macOS, NSOpenPanel's UTType
    // filtering greys out .yaml files when an installed editor registers a
    // non-dynamic UTI for .yaml.  loadPlanFile() validates the chosen file.
    fileChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Choose a batch_plan.yaml file…"),
        startDir,
        "*");

    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeSelf] (const juce::FileChooser& fc)
        {
            if (safeSelf == nullptr)
                return;
            const auto chosen = fc.getResult();
            if (chosen.existsAsFile())
                safeSelf->loadPlanFile (chosen);
        });
}

void CaptureSprintDialog::launchCreateFromMapsDialog()
{
    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);
    auto* content = new CreateSprintFromMapsDialog (
        session.availableProfileNames(),
        [safeSelf] (juce::File                   mapsDir,
                    juce::File                   outputRoot,
                    std::string                  libraryName,
                    project::CreateSprintOptions sprintOpts)
        {
            juce::MessageManager::callAsync ([safeSelf, mapsDir, outputRoot, libraryName, sprintOpts]
            {
                if (safeSelf == nullptr)
                    return;
                const auto planOut = outputRoot.getChildFile ("batch_plan.yaml");
                std::string err;
                if (! safeSelf->session.createFromExpressionMapsFolder (
                        mapsDir, outputRoot, libraryName, planOut, err, sprintOpts))
                {
                    safeSelf->setFeedback ("Could not create plan: " + juce::String (err),
                                           /*isError=*/true);
                    return;
                }
                safeSelf->setFeedback ("Created " + planOut.getFullPathName() + " ("
                                       + juce::String (safeSelf->session.totalCount())
                                       + " instruments).");
                safeSelf->syncUIFromSession();
            });
        });

    juce::DialogWindow::LaunchOptions opts;
    opts.dialogTitle                  = "New Capture Sprint from Expression Maps";
    opts.content.setOwned (content);
    opts.componentToCentreAround       = this;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar             = true;
    opts.resizable                     = false;
    opts.dialogBackgroundColour        = theme::bg();
    opts.launchAsync();
}

void CaptureSprintDialog::handleShowAllToggled()
{
    session.setShowAll (showAllToggle.getToggleState());
    syncUIFromSession();
}

void CaptureSprintDialog::handlePriorityChanged()
{
    const int selectedId = priorityCombo.getSelectedId();
    if (selectedId < 1 || selectedId > 4)
        return;

    std::string err;
    if (! session.setCurrentPriority (selectedId, err))
    {
        setFeedback ("Failed to update priority: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return;
    }
    instrumentList.repaint();
}

void CaptureSprintDialog::refreshProfileCombo()
{
    const auto names = session.availableProfileNames();
    if (names == profileComboNames && profileCombo.getNumItems() == static_cast<int> (names.size()))
        return;

    profileComboNames = names;
    profileCombo.clear (juce::dontSendNotification);
    for (std::size_t i = 0; i < profileComboNames.size(); ++i)
    {
        profileCombo.addItem (profileDisplayName (profileComboNames[i]),
                              static_cast<int> (i) + 1);
    }
    if (profileCombo.getNumItems() > 0)
        profileCombo.setSelectedId (1, juce::dontSendNotification);
}

void CaptureSprintDialog::launchManageProfilesDialog()
{
    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);
    const auto* inst = session.currentInstrument();
    const std::string initialProfile = inst != nullptr ? inst->samplingProfile : std::string ("full");

    auto* content = new ManageProfilesDialog (
        session,
        initialProfile,
        [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->syncUIFromSession();
        });

    juce::DialogWindow::LaunchOptions opts;
    opts.dialogTitle                  = "Manage Sampling Profiles";
    opts.content.setOwned (content);
    opts.componentToCentreAround       = this;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar             = true;
    opts.resizable                     = false;
    opts.dialogBackgroundColour        = theme::bg();
    opts.launchAsync();
}

void CaptureSprintDialog::handleSamplingProfileChanged()
{
    const auto* before = session.currentInstrument();
    const bool wasDone = (before != nullptr && before->status == schemas::BatchItemStatus::Done);
    const int selIdx   = profileCombo.getSelectedId() - 1;
    if (selIdx < 0 || static_cast<std::size_t> (selIdx) >= profileComboNames.size())
        return;

    const std::string profile = profileComboNames[static_cast<std::size_t> (selIdx)];
    std::string err;
    if (! session.setCurrentSamplingProfile (profile, err))
    {
        setFeedback ("Failed to update sampling profile: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return;
    }

    if (wasDone)
    {
        setFeedback ("Switched to " + profileDisplayName (profile)
                     + app::utf8 (u8" — reset status to Pending so only this instrument re-runs."));
    }
    syncUIFromSession();
}

void CaptureSprintDialog::handleCc1OffForShortsToggled()
{
    const auto* before = session.currentInstrument();
    const bool wasDone = (before != nullptr && before->status == schemas::BatchItemStatus::Done);
    std::string err;
    if (! session.setCurrentCc1OffForShorts (cc1OffShortsToggle.getToggleState(), err))
    {
        setFeedback ("Failed to update CC1 Shorts setting: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return;
    }
    if (wasDone)
        setFeedback (app::utf8 (u8"Updated CC1 on Shorts — reset status to Pending for re-measurement."));
    syncUIFromSession();
}

void CaptureSprintDialog::handleArticulationRowsChanged (
    const std::vector<project::SprintArticulationRow>& rows)
{
    const auto* before = session.currentInstrument();
    if (before == nullptr)
        return;
    const bool wasDone = (before->status == schemas::BatchItemStatus::Done);

    std::string err;
    if (! session.setCurrentArticulationConfig (rows, err))
    {
        setFeedback ("Failed to update articulations: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return;
    }

    int selectedCount = 0;
    for (const auto& r : rows)
        if (r.measure)
            ++selectedCount;
    articulationsHeaderLabel.setText (
        "Articulations (" + juce::String (selectedCount) + " / "
            + juce::String (static_cast<int> (rows.size())) + " selected)",
        juce::dontSendNotification);
    articulationTable.repaint();

    const auto* after = session.currentInstrument();
    if (wasDone && after != nullptr && after->status == schemas::BatchItemStatus::Pending)
    {
        setFeedback (app::utf8 (u8"Updated articulations — reset status to Pending for re-measurement."));
        syncUIFromSession();
    }
}

void CaptureSprintDialog::refreshArticulationTable()
{
    const auto rows = session.currentArticulationRows();
    if (articulationTableModel != nullptr)
        articulationTableModel->setRows (rows);
    articulationTable.updateContent();
    articulationTable.repaint();

    if (rows.empty())
    {
        const auto* inst = session.currentInstrument();
        if (inst != nullptr && inst->expressionMapPath.empty())
            articulationsHeaderLabel.setText ("Articulations (single-articulation / no expression map)",
                                              juce::dontSendNotification);
        else
            articulationsHeaderLabel.setText ("Articulations", juce::dontSendNotification);
    }
    else
    {
        int selectedCount = 0;
        for (const auto& r : rows)
            if (r.measure)
                ++selectedCount;
        articulationsHeaderLabel.setText (
            "Articulations (" + juce::String (selectedCount) + " / "
                + juce::String (static_cast<int> (rows.size())) + " selected)",
            juce::dontSendNotification);
    }
}

void CaptureSprintDialog::handleResetPendingClicked()
{
    const auto* inst = session.currentInstrument();
    const juce::String name = inst != nullptr ? juce::String (inst->instrument) : juce::String();
    std::string err;
    if (! session.resetCurrentToPending (err))
    {
        setFeedback ("Could not re-queue: " + juce::String (err), /*isError=*/true);
        return;
    }
    setFeedback ("Reset '" + name + "' to Pending in batch_plan.yaml.");
    syncUIFromSession();
}

void CaptureSprintDialog::handlePreviousClicked()
{
    if (session.previous())
        syncUIFromSession();
}

void CaptureSprintDialog::handleSkipClicked()
{
    if (session.skipCurrent())
    {
        setFeedback ("Skipped to next instrument (previous item kept as needs_prep).");
        syncUIFromSession();
    }
}

void CaptureSprintDialog::handleMarkSkippedClicked()
{
    const auto* inst = session.currentInstrument();
    const juce::String name = inst != nullptr ? juce::String (inst->instrument) : juce::String();
    std::string err;
    if (! session.markSkipped (err))
    {
        setFeedback ("Failed to mark skipped: " + juce::String (err), /*isError=*/true);
        return;
    }
    setFeedback ("Marked '" + name + "' as skipped and saved batch_plan.yaml.");
    syncUIFromSession();
}

void CaptureSprintDialog::handleCaptureAndNext()
{
    const auto* inst = session.currentInstrument();
    if (inst == nullptr)
        return;

    if (! loadedDesc.has_value() || (loadedPluginId == 0 && ! testStateProvider))
    {
        setFeedback ("Load a plugin first before capturing.", /*isError=*/true);
        return;
    }

    const juce::String capturedName = inst->instrument.empty()
                                          ? juce::String (inst->id)
                                          : juce::String (inst->instrument);

    // Ensure any edited setup notes are synced into the session before saving.
    session.setCurrentSetupNotes (setupNotesEditor.getText().toStdString());

    const juce::MemoryBlock state = testStateProvider
                                        ? testStateProvider()
                                        : manager.captureState (loadedPluginId);
    if (state.getSize() == 0)
    {
        setFeedback (app::utf8 (u8"Plugin returned an empty state blob — nothing captured."), /*isError=*/true);
        return;
    }

    std::string err;
    if (! session.captureCurrent (*loadedDesc,
                                  state,
                                  static_cast<int> (manager.getCurrentSampleRate()),
                                  manager.getCurrentBlockSize(),
                                  err))
    {
        setFeedback ("Capture failed: " + juce::String (err), /*isError=*/true);
        return;
    }

    setFeedback ("Captured '" + capturedName + "' (" + juce::String (state.getSize())
                 + app::utf8 (u8" B) — saved project & batch_plan.yaml."));
    syncUIFromSession();
}

void CaptureSprintDialog::handleCopyCliCommand()
{
    const auto cmd = session.cliCommand();
    juce::SystemClipboard::copyTextToClipboard (juce::String (cmd));
    setFeedback ("Copied to clipboard: " + juce::String (cmd));
}

void CaptureSprintDialog::handleRunReadyInBatchQueue()
{
    session.ensureReadyProjectsHaveArticulations();
    const auto ready = session.readyProjectDirs();
    if (ready.empty())
    {
        setFeedback ("No captured/ready projects found yet.", /*isError=*/true);
        return;
    }

    auto cb = onRunBatchQueue;
    closeModal();
    if (cb)
        cb (ready);
}

void CaptureSprintDialog::closeModal()
{
    unloadHostedPlugin (/*updateUi=*/false);
    if (onRequestClose)
    {
        auto cb = std::move (onRequestClose);
        cb();
        return;
    }
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState (0);
}

void CaptureSprintDialog::syncUIFromSession()
{
    const bool hasPlan   = session.isLoaded();
    const int  total     = session.totalCount();
    const int  captured  = session.capturedCount();
    const auto& vis      = session.visibleIndices();
    const int  curVisIdx = session.currentVisibleIndex();
    const auto* inst     = session.currentInstrument();

    planPathLabel.setText (
        hasPlan ? session.getPlanFile().getFullPathName() : "No batch plan loaded",
        juce::dontSendNotification);

    progressValue = total > 0
                        ? static_cast<double> (captured) / static_cast<double> (total)
                        : 0.0;
    progressLabel.setText (
        "Captured " + juce::String (captured) + " / " + juce::String (total),
        juce::dontSendNotification);

    syncingListSelection = true;
    instrumentList.updateContent();
    if (curVisIdx >= 0 && static_cast<std::size_t> (curVisIdx) < vis.size())
    {
        instrumentList.selectRow (curVisIdx);
        instrumentList.scrollToEnsureRowIsOnscreen (curVisIdx);
    }
    else
    {
        instrumentList.deselectAllRows();
    }
    instrumentList.repaint();
    syncingListSelection = false;

    const bool hasPlugin = loadedDesc.has_value()
                           && (loadedPluginId != 0 || static_cast<bool> (testStateProvider));
    loadPluginButton  .setEnabled (pluginCombo.getNumItems() > 0);
    showWindowButton  .setEnabled (loadedPluginId != 0);
    unloadPluginButton.setEnabled (loadedPluginId != 0);

    if (inst != nullptr)
    {
        stepCounterLabel.setColour (juce::Label::textColourId, statusColour (inst->status));
        stepCounterLabel.setText (
            "[" + juce::String (curVisIdx + 1) + " / " + juce::String (static_cast<int> (vis.size()))
                + "]  " + statusBadgeText (inst->status),
            juce::dontSendNotification);

        instrumentTitleLabel.setText (
            inst->instrument.empty() ? juce::String (inst->id) : juce::String (inst->instrument),
            juce::dontSendNotification);

        juce::String detail;
        if (! inst->library.empty())
            detail += "Library: " + juce::String (inst->library);
        if (! inst->expressionMapPath.empty())
        {
            if (detail.isNotEmpty())
                detail += app::utf8 (u8"  ·  ");
            detail += "Map: " + juce::File (juce::String (inst->expressionMapPath)).getFileName();
        }
        libraryDetailLabel.setText (detail, juce::dontSendNotification);

        const auto projDir = session.resolveInstrumentProjectDir (*inst);
        projectDirLabel.setText (
            "Project: " + projDir.getFullPathName(),
            juce::dontSendNotification);

        syncingInstrumentControls = true;
        refreshProfileCombo();
        priorityCombo.setSelectedId (std::clamp (inst->priority, 1, 4), juce::dontSendNotification);
        priorityCombo.setEnabled (true);
        {
            const std::string norm = schemas::normalizeSamplingProfileName (inst->samplingProfile);
            int targetId = 1;
            for (std::size_t i = 0; i < profileComboNames.size(); ++i)
            {
                if (profileComboNames[i] == norm || profileComboNames[i] == inst->samplingProfile)
                {
                    targetId = static_cast<int> (i) + 1;
                    break;
                }
            }
            profileCombo.setSelectedId (targetId, juce::dontSendNotification);
        }
        profileCombo.setEnabled (true);
        editProfilesButton.setEnabled (true);
        cc1OffShortsToggle.setToggleState (inst->cc1OffForShorts, juce::dontSendNotification);
        cc1OffShortsToggle.setEnabled (true);
        articulationTable.setEnabled (true);
        refreshArticulationTable();
        syncingInstrumentControls = false;

        syncingNotesEditor = true;
        setupNotesEditor.setText (juce::String (inst->setupNotes), false);
        setupNotesEditor.setEnabled (true);
        syncingNotesEditor = false;
    }
    else
    {
        stepCounterLabel.setColour (juce::Label::textColourId,
                                    hasPlan ? theme::success() : theme::textDim());
        stepCounterLabel.setText (
            hasPlan ? "ALL ITEMS CAPTURED" : "NO PLAN LOADED",
            juce::dontSendNotification);
        instrumentTitleLabel.setText (
            hasPlan ? "Sprint checklist complete!" : "Load or create a batch plan to begin",
            juce::dontSendNotification);
        libraryDetailLabel.setText (
            hasPlan ? "Toggle 'Show all instruments' above to inspect or re-capture any item."
                    : "Use 'Load batch_plan.yaml' or 'New from Expression Maps' above.",
            juce::dontSendNotification);
        projectDirLabel.setText ({}, juce::dontSendNotification);

        syncingInstrumentControls = true;
        refreshProfileCombo();
        priorityCombo.setSelectedId (2, juce::dontSendNotification);
        priorityCombo.setEnabled (false);
        profileCombo.setSelectedId (1, juce::dontSendNotification);
        profileCombo.setEnabled (false);
        editProfilesButton.setEnabled (true);
        cc1OffShortsToggle.setToggleState (true, juce::dontSendNotification);
        cc1OffShortsToggle.setEnabled (false);
        articulationTable.setEnabled (false);
        refreshArticulationTable();
        syncingInstrumentControls = false;

        syncingNotesEditor = true;
        setupNotesEditor.clear();
        setupNotesEditor.setEnabled (false);
        syncingNotesEditor = false;
    }

    previousButton   .setEnabled (curVisIdx > 0);
    skipButton       .setEnabled (curVisIdx >= 0
                                  && static_cast<std::size_t> (curVisIdx + 1) < vis.size());
    markSkippedButton.setEnabled (inst != nullptr);
    const bool canRequeue = inst != nullptr
                            && inst->loader != schemas::BatchLoaderType::NeedsManualPrep
                            && (inst->status == schemas::BatchItemStatus::Done
                                || inst->status == schemas::BatchItemStatus::Failed
                                || inst->status == schemas::BatchItemStatus::Skipped);
    resetPendingButton.setEnabled (canRequeue);
    captureNextButton.setEnabled (inst != nullptr && hasPlugin);

    copyCliButton      .setEnabled (hasPlan);
    runBatchQueueButton.setEnabled (hasPlan && ! session.readyProjectDirs().empty());
}

void CaptureSprintDialog::setFeedback (const juce::String& message, bool isError)
{
    feedbackLabel.setColour (juce::Label::textColourId,
                             isError ? juce::Colour (kErrorColour) : theme::textDim());
    feedbackLabel.setText (message, juce::dontSendNotification);
}

}  // namespace vstdelayest::ui::widgets
