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
#include "AuditionPage.h"

#include <cmath>

#include "ArticulationFormIo.h"

#include "../PageCommon.h"
#include "../../analysis/AnalyzeSession.h"
#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../io/YamlIO.h"
#include "../../measure/Cell.h"
#include "../../schemas/InstrumentSummary.h"

namespace vstdelayest::ui::pages
{

using common::styleField;

AuditionPage::AuditionPage (audition::AuditionEngine& e, project::Project& p)
    : engine (e), project (p)
{
    styleField (bpmLabel,             "BPM");
    styleField (noteSpeedLabel,       "Note speed");
    styleField (articulationLabel,    "Articulation");
    styleField (noteModeLabel,        "Note mode");
    styleField (noteLabel,            "Note");
    styleField (scaleRootLabel,       "Start note");
    styleField (velocityLabel,        "Velocity");
    styleField (legatoIntervalLabel,  "Interval");
    styleField (legatoDirectionLabel, "Direction");
    styleField (delayLabel,           "Track delay (ms)");
    styleField (delayLabel2,          "Transition delay (ms)");
    styleField (monitorLabel,         "Monitor");

    const juce::String note2Tooltip =
        "Adjusts legato transition timing (notes 2-7 of each scale run) during "
        "live Scale (legato) auditioning.";
    delayLabel2 .setTooltip (note2Tooltip);
    delaySlider2.setTooltip (note2Tooltip);

    prevButton.onClick = [this] { selectPreviousArticulation(); };
    nextButton.onClick = [this] { selectNextArticulation(); };
    prevButton.setTooltip ("Switch to the previous articulation.");
    nextButton.setTooltip ("Switch to the next articulation.");

    auditionProgressLabel.setColour (juce::Label::textColourId, theme::textDim());
    auditionProgressLabel.setFont (juce::FontOptions (12.0f, juce::Font::bold));
    auditionProgressLabel.setJustificationType (juce::Justification::centredLeft);

    noteDurationLabel.setColour (juce::Label::textColourId, theme::textDim());
    noteDurationLabel.setFont (juce::FontOptions (12.0f));
    noteDurationLabel.setJustificationType (juce::Justification::centredLeft);

    addAndMakeVisible (bpmLabel);
    addAndMakeVisible (bpmSlider);
    addAndMakeVisible (noteSpeedLabel);
    addAndMakeVisible (noteSpeedCombo);
    addAndMakeVisible (noteDurationLabel);
    addAndMakeVisible (articulationLabel);
    addAndMakeVisible (articulationCombo);
    addAndMakeVisible (prevButton);
    addAndMakeVisible (nextButton);
    addAndMakeVisible (auditionProgressLabel);
    addAndMakeVisible (noteModeLabel);
    addAndMakeVisible (noteModeCombo);
    addAndMakeVisible (noteLabel);
    addAndMakeVisible (noteSlider);
    addAndMakeVisible (scaleRootLabel);
    addAndMakeVisible (scaleRootCombo);
    addAndMakeVisible (velocityLabel);
    addAndMakeVisible (velocitySlider);
    addAndMakeVisible (legatoIntervalLabel);
    addAndMakeVisible (legatoIntervalCombo);
    addAndMakeVisible (legatoDirectionLabel);
    addAndMakeVisible (legatoDirectionCombo);
    addAndMakeVisible (delayLabel);
    addAndMakeVisible (delaySlider);
    addAndMakeVisible (delayLabel2);
    addAndMakeVisible (delaySlider2);
    addAndMakeVisible (monitorLabel);
    addAndMakeVisible (monitorCombo);
    addAndMakeVisible (playButton);
    addAndMakeVisible (resetZero);
    addAndMakeVisible (resetRec);
    addAndMakeVisible (resetManual);
    addAndMakeVisible (saveButton);

    setWantsKeyboardFocus (true);
    for (auto* btn : { &prevButton, &nextButton, &playButton,
                       &resetZero, &resetRec, &resetManual, &saveButton })
        btn->setWantsKeyboardFocus (false);

    using Speed = audition::PhraseBuilderOptions::NoteSpeed;
    noteSpeedCombo.addItem ("Eighths",     static_cast<int> (Speed::Eighth)  + 1);
    noteSpeedCombo.addItem ("Quarters",    static_cast<int> (Speed::Quarter) + 1);
    noteSpeedCombo.addItem ("Half notes",  static_cast<int> (Speed::Half)    + 1);
    noteSpeedCombo.addItem ("Whole notes", static_cast<int> (Speed::Whole)   + 1);
    noteSpeedCombo.setSelectedId (static_cast<int> (Speed::Quarter) + 1,
                                   juce::dontSendNotification);
    noteSpeedCombo.onChange = [this]
    {
        updateNoteDurationLabel();
        rebuildPhrase();
    };

    using Mode = audition::PhraseBuilderOptions::NoteMode;
    noteModeCombo.onChange = [this]
    {
        if (noteModeCombo.getSelectedId() == static_cast<int> (Mode::Random) + 1)
            reseedRandom();
        refreshControlVisibility();
        rebuildPhrase();
    };
    refreshNoteModeCombo (/*resetToDefaultForType*/ true);

    scaleRootCombo.onChange = [this] { rebuildPhrase(); };

    // Note inc-dec.  The valueToText hook renders "C4", "F#3" etc. instead
    // of the raw MIDI number so the user can see what they're picking.
    noteSlider.setSliderStyle (juce::Slider::IncDecButtons);
    noteSlider.setIncDecButtonsMode (juce::Slider::incDecButtonsDraggable_Vertical);
    noteSlider.setRange (0.0, 127.0, 1.0);
    noteSlider.setValue (60.0, juce::dontSendNotification);
    noteSlider.setColour (juce::Slider::textBoxTextColourId,       theme::text());
    noteSlider.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    noteSlider.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    noteSlider.textFromValueFunction = [] (double v)
    {
        return juce::MidiMessage::getMidiNoteName (
            juce::jlimit (0, 127, static_cast<int> (std::round (v))),
            /*useSharps*/        true,
            /*includeOctaveNum*/ true,
            /*octaveForMiddleC*/ 4);
    };
    noteSlider.onValueChange = [this] { rebuildPhrase(); };

    velocitySlider.setSliderStyle (juce::Slider::LinearHorizontal);
    velocitySlider.setRange (1.0, 127.0, 1.0);
    velocitySlider.setValue (100.0, juce::dontSendNotification);
    velocitySlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 60, 22);
    velocitySlider.setColour (juce::Slider::textBoxTextColourId,       theme::text());
    velocitySlider.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    velocitySlider.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    velocitySlider.onValueChange = [this]
    {
        updateDelayLabelsForVelocity();
        rebuildPhrase();
    };

    legatoIntervalCombo.onChange = [this]
    {
        if (currentIndex >= 0)
            legatoIntervalByIndex[currentIndex] = std::abs (legatoIntervalCombo.getSelectedId());
        rebuildPhrase();
    };

    legatoDirectionCombo.addItem ("Up",   1);
    legatoDirectionCombo.addItem ("Down", 2);
    legatoDirectionCombo.setSelectedId (1, juce::dontSendNotification);
    legatoDirectionCombo.onChange = [this] { rebuildPhrase(); };

    bpmSlider.setSliderStyle (juce::Slider::IncDecButtons);
    bpmSlider.setIncDecButtonsMode (juce::Slider::incDecButtonsDraggable_Vertical);
    bpmSlider.setRange (40.0, 240.0, 1.0);
    bpmSlider.setValue (engine.getBpm(), juce::dontSendNotification);
    bpmSlider.setColour (juce::Slider::textBoxTextColourId,       theme::text());
    bpmSlider.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    bpmSlider.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    bpmSlider.onValueChange = [this]
    {
        engine.setBpm (bpmSlider.getValue());
        updateNoteDurationLabel();
    };

    delaySlider.setSliderStyle (juce::Slider::LinearHorizontal);
    delaySlider.setRange (-500.0, 100.0, 1);
    delaySlider.setValue (engine.getDelayMs(), juce::dontSendNotification);
    delaySlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 80, 22);
    delaySlider.setColour (juce::Slider::textBoxTextColourId,       theme::text());
    delaySlider.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    delaySlider.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    delaySlider.onValueChange = [this]
    {
        engine.setDelayMs (delaySlider.getValue());
        // The note-2 offset is derived from (delay2 - delay1) at phrase
        // build time — moving delay 1 alone changes that difference, so
        // rebuild to update the slur partner's per-event offset.
        rebuildPhrase();
    };

    delaySlider2.setSliderStyle (juce::Slider::LinearHorizontal);
    delaySlider2.setRange (-500.0, 100.0, 1);
    delaySlider2.setValue (engine.getDelayMs(), juce::dontSendNotification);
    delaySlider2.setTextBoxStyle (juce::Slider::TextBoxRight, false, 80, 22);
    delaySlider2.setColour (juce::Slider::textBoxTextColourId,       theme::text());
    delaySlider2.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    delaySlider2.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    delaySlider2.onValueChange = [this] { rebuildPhrase(); };

    monitorCombo.addItem ("Overlay (click + instrument on both channels)", 1);
    monitorCombo.addItem ("Click L, instrument R", 2);
    monitorCombo.addItem ("Click R, instrument L", 3);
    monitorCombo.setSelectedId (1, juce::dontSendNotification);
    monitorCombo.onChange = [this]
    {
        using MonMode = audition::AuditionEngine::MonitorMode;
        switch (monitorCombo.getSelectedId())
        {
            case 2: engine.setMonitorMode (MonMode::ClickLeftInstrumentRight); break;
            case 3: engine.setMonitorMode (MonMode::ClickRightInstrumentLeft); break;
            default: engine.setMonitorMode (MonMode::Overlay); break;
        }
    };

    playButton.setClickingTogglesState (true);
    playButton.setTooltip ("Play or pause the audition loop (shortcut: Space).");
    playButton.onClick = [this] { togglePlay(); };

    resetZero.setTooltip ("Set delay to 0 ms (shortcut: 0).");
    resetZero.onClick = [this] { applyZeroDelay(); };

    resetRec.setTooltip ("Set delay to the recommended value from Analyze (shortcut: R).");
    resetRec.onClick = [this] { applyRecommendedDelay(); };

    resetManual.setTooltip ("No manual anchors set for this articulation in the latest run (shortcut: M).");
    resetManual.setEnabled (false);
    resetManual.onClick = [this] { applyManualAnchorDelay(); };

    saveButton.setTooltip ("Save the current delay as chosen_track_delay_ms (shortcut: S).");
    saveButton.onClick = [this] { saveChosenDelay(); };

    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setFont (juce::FontOptions (12.0f));
    addAndMakeVisible (statusLabel);

    shortcutHintLabel.setText (
        app::utf8 (u8"Shortcuts: Space play/pause · ←/→ ±1 ms · Shift+←/→ ±5 ms · 0 zero · R recommended · M manual anchor · S save"),
        juce::dontSendNotification);
    shortcutHintLabel.setColour (juce::Label::textColourId, theme::textDim());
    shortcutHintLabel.setFont (juce::FontOptions (11.0f));
    addAndMakeVisible (shortcutHintLabel);

    articulationCombo.onChange = [this] { onArticulationChanged(); };

    updateNoteDurationLabel();
    refreshArticulationCombo();
}

AuditionPage::~AuditionPage()
{
    engine.pause();
    engine.allNotesOff();
}

void AuditionPage::paint (juce::Graphics& g) { g.fillAll (theme::bg()); }

void AuditionPage::resized()
{
    auto bounds = getLocalBounds().reduced (16);

    // Top row: BPM & Note speed (always visible at the top).
    auto rowTempo = bounds.removeFromTop (32);
    bpmLabel         .setBounds (rowTempo.removeFromLeft (90));
    bpmSlider        .setBounds (rowTempo.removeFromLeft (130));
    rowTempo.removeFromLeft (16);
    noteSpeedLabel   .setBounds (rowTempo.removeFromLeft (80));
    noteSpeedCombo   .setBounds (rowTempo.removeFromLeft (130));
    rowTempo.removeFromLeft (12);
    noteDurationLabel.setBounds (rowTempo);
    bounds.removeFromTop (8);

    auto row1 = bounds.removeFromTop (32);
    const int comboW = juce::jlimit (220, 420,
                                     row1.getWidth() - 90 - 8 - 60 - 6 - 60 - 12 - 140);
    articulationLabel    .setBounds (row1.removeFromLeft (90));
    articulationCombo    .setBounds (row1.removeFromLeft (comboW));
    row1.removeFromLeft (8);
    prevButton           .setBounds (row1.removeFromLeft (60));
    row1.removeFromLeft (6);
    nextButton           .setBounds (row1.removeFromLeft (60));
    row1.removeFromLeft (12);
    auditionProgressLabel.setBounds (row1);
    bounds.removeFromTop (8);

    auto rowNote = bounds.removeFromTop (32);
    noteModeLabel.setBounds (rowNote.removeFromLeft (90));
    noteModeCombo.setBounds (rowNote.removeFromLeft (170));
    rowNote.removeFromLeft (12);
    if (noteSlider.isVisible())
    {
        noteLabel .setBounds (rowNote.removeFromLeft (44));
        noteSlider.setBounds (rowNote.removeFromLeft (120));
    }
    else if (scaleRootCombo.isVisible())
    {
        scaleRootLabel.setBounds (rowNote.removeFromLeft (72));
        scaleRootCombo.setBounds (rowNote.removeFromLeft (100));
    }
    bounds.removeFromTop (8);

    auto rowVel = bounds.removeFromTop (32);
    velocityLabel .setBounds (rowVel.removeFromLeft (90));
    velocitySlider.setBounds (rowVel.removeFromLeft (260));
    bounds.removeFromTop (8);

    // Trill interval / direction controls.
    if (legatoIntervalCombo.isVisible())
    {
        auto rowTrill = bounds.removeFromTop (32);
        legatoIntervalLabel .setBounds (rowTrill.removeFromLeft (90));
        legatoIntervalCombo .setBounds (rowTrill.removeFromLeft (90));
        rowTrill.removeFromLeft (12);
        legatoDirectionLabel.setBounds (rowTrill.removeFromLeft (70));
        legatoDirectionCombo.setBounds (rowTrill.removeFromLeft (80));
        bounds.removeFromTop (8);
    }

    bounds.removeFromTop (4);

    delayLabel.setBounds (bounds.removeFromTop (20));
    delaySlider.setBounds (bounds.removeFromTop (32));
    bounds.removeFromTop (8);

    if (delaySlider2.isVisible())
    {
        delayLabel2 .setBounds (bounds.removeFromTop (20));
        delaySlider2.setBounds (bounds.removeFromTop (32));
        bounds.removeFromTop (8);
    }

    auto rowMon = bounds.removeFromTop (32);
    monitorLabel.setBounds (rowMon.removeFromLeft (90));
    monitorCombo.setBounds (rowMon.removeFromLeft (320));
    bounds.removeFromTop (8);

    auto row3 = bounds.removeFromTop (32);
    playButton .setBounds (row3.removeFromLeft (80));
    row3.removeFromLeft (8);
    resetZero  .setBounds (row3.removeFromLeft (60));
    row3.removeFromLeft (8);
    resetRec   .setBounds (row3.removeFromLeft (125));
    row3.removeFromLeft (8);
    resetManual.setBounds (row3.removeFromLeft (135));
    row3.removeFromLeft (8);
    saveButton .setBounds (row3.removeFromLeft (155));
    bounds.removeFromTop (12);

    statusLabel.setBounds (bounds.removeFromTop (24));
    bounds.removeFromTop (6);
    shortcutHintLabel.setBounds (bounds.removeFromTop (20));
}

bool AuditionPage::keyPressed (const juce::KeyPress& key)
{
    if (dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr)
        return false;

    const auto mods = key.getModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
        return false;

    if (key == juce::KeyPress::spaceKey)
    {
        if (currentIndex >= 0)
        {
            playButton.setToggleState (! playButton.getToggleState(), juce::dontSendNotification);
            togglePlay();
        }
        return true;
    }

    if (key.getKeyCode() == juce::KeyPress::leftKey
        || key.getKeyCode() == juce::KeyPress::rightKey)
    {
        const int step  = mods.isShiftDown() ? 5 : 1;
        const int delta = (key.getKeyCode() == juce::KeyPress::leftKey) ? -step : step;
        nudgeNote1DelayBy (delta);
        return true;
    }

    const auto ch = juce::CharacterFunctions::toLowerCase (key.getTextCharacter());
    if (ch == '0')
    {
        applyZeroDelay();
        return true;
    }
    if (ch == 'r')
    {
        applyRecommendedDelay();
        return true;
    }
    if (ch == 'm')
    {
        applyManualAnchorDelay();
        return true;
    }
    if (ch == 's')
    {
        saveChosenDelay();
        return true;
    }
    return false;
}

void AuditionPage::visibilityChanged()
{
    if (! isVisible())
    {
        engine.pause();
        engine.allNotesOff();
        playButton.setToggleState (false, juce::dontSendNotification);
        playButton.setButtonText ("Play");
        return;
    }
    refreshArticulationCombo();
}

juce::String AuditionPage::formatArticulationItem (const schemas::Articulation& art)
{
    const auto dash = app::utf8 (u8"—");
    const auto recText = art.recommendedTrackDelayMs.has_value()
                             ? (juce::String (*art.recommendedTrackDelayMs) + " ms")
                             : dash;
    if (art.chosenTrackDelayMs.has_value())
    {
        return juce::String (art.name)
               + "  [Rec: " + recText
               + " | Chosen: " + juce::String (*art.chosenTrackDelayMs) + " ms]";
    }
    return juce::String (art.name) + "  [Rec: " + recText + " | " + dash + "]";
}

juce::String AuditionPage::formatAuditionProgress (int auditionedCount, int totalCount)
{
    return juce::String (auditionedCount) + " / " + juce::String (totalCount) + " auditioned";
}

void AuditionPage::selectPreviousArticulation()
{
    if (currentIndex <= 0)
        return;
    articulationCombo.setSelectedId (currentIndex, juce::sendNotificationSync);
}

void AuditionPage::selectNextArticulation()
{
    if (currentIndex < 0 || currentIndex + 1 >= static_cast<int> (articulations.size()))
        return;
    articulationCombo.setSelectedId (currentIndex + 2, juce::sendNotificationSync);
}

void AuditionPage::setVelocity (int vel)
{
    velocitySlider.setValue (static_cast<double> (juce::jlimit (1, 127, vel)),
                             juce::sendNotificationSync);
}

void AuditionPage::updateAuditionOverview()
{
    int auditioned = 0;
    for (const auto& e : articulations)
        if (e.data.chosenTrackDelayMs.has_value())
            ++auditioned;

    const int total = static_cast<int> (articulations.size());
    auditionProgressLabel.setText (formatAuditionProgress (auditioned, total),
                                    juce::dontSendNotification);
    auditionProgressLabel.setColour (
        juce::Label::textColourId,
        (total > 0 && auditioned == total) ? theme::success() : theme::textDim());

    prevButton.setEnabled (currentIndex > 0);
    nextButton.setEnabled (currentIndex >= 0 && currentIndex + 1 < total);
}

void AuditionPage::refreshArticulationCombo()
{
    juce::File previousFile;
    if (currentIndex >= 0 && currentIndex < static_cast<int> (articulations.size()))
        previousFile = articulations[static_cast<std::size_t> (currentIndex)].file;

    articulations.clear();
    articulationCombo.clear (juce::dontSendNotification);

    int comboId = 1;
    int matchedIndex = -1;

    // Fallback attack delays & velocity-layer hints from latest summary.yaml.
    std::unordered_map<std::string, int> summaryAttackDelayByName;
    std::unordered_map<std::string, std::vector<VelocityLayerHint>> summaryPrimaryVelByName;
    std::unordered_map<std::string, std::vector<VelocityLayerHint>> summaryAttackVelByName;
    {
        auto sumFile = project.root().getChildFile ("latest_summary.yaml");
        if (! sumFile.existsAsFile())
        {
            const auto runDir = project.lastRunDir();
            if (runDir.isDirectory())
                sumFile = runDir.getChildFile ("summary.yaml");
        }
        if (sumFile.existsAsFile())
        {
            try
            {
                const auto sum = io::YamlIO::load (sumFile).as<schemas::InstrumentSummary>();
                for (const auto& a : sum.articulations)
                {
                    if (a.nValid <= 0)
                        continue;
                    std::vector<VelocityLayerHint> hints;
                    hints.reserve (a.velocityLayers.size());
                    for (const auto& vl : a.velocityLayers)
                        hints.push_back ({ vl.velocity, vl.minVelocity, vl.maxVelocity, vl.recommendedTrackDelayMs });

                    if (a.type == schemas::ArticulationType::Legato
                        && a.typeLabel == "Legato Attack")
                    {
                        summaryAttackDelayByName[a.name] = a.recommendedTrackDelayMs;
                        if (! hints.empty())
                            summaryAttackVelByName[a.name] = std::move (hints);
                    }
                    else
                    {
                        if (! hints.empty())
                            summaryPrimaryVelByName[a.name] = std::move (hints);
                    }
                }
            }
            catch (...) { /* best-effort fallback */ }
        }
    }

    for (const auto& f : project.articulationFiles())
    {
        try
        {
            auto art = ArticulationFormIo::load (f);
            if (art.type == schemas::ArticulationType::Legato
                && ! art.recommendedAttackDelayMs.has_value())
            {
                if (const auto it = summaryAttackDelayByName.find (art.name);
                    it != summaryAttackDelayByName.end())
                {
                    art.recommendedAttackDelayMs = it->second;
                }
            }
            ArticulationEntry entry;
            entry.file         = f;
            entry.displayName  = juce::String (art.name);
            if (const auto it = summaryPrimaryVelByName.find (art.name);
                it != summaryPrimaryVelByName.end())
                entry.primaryVelLayers = it->second;
            if (const auto it = summaryAttackVelByName.find (art.name);
                it != summaryAttackVelByName.end())
                entry.attackVelLayers = it->second;
            entry.data         = std::move (art);
            if (previousFile.existsAsFile() && f == previousFile)
                matchedIndex = static_cast<int> (articulations.size());
            articulationCombo.addItem (formatArticulationItem (entry.data), comboId++);
            articulations.push_back (std::move (entry));
        }
        catch (...) { /* skip unreadable */ }
    }

    if (! articulations.empty())
    {
        if (matchedIndex >= 0)
            currentIndex = matchedIndex;
        else if (currentIndex < 0 || currentIndex >= static_cast<int> (articulations.size()))
            currentIndex = 0;
        articulationCombo.setSelectedId (currentIndex + 1, juce::dontSendNotification);
        onArticulationChanged();
    }
    else
    {
        currentIndex = -1;
        currentManualAnchors = {};
        resetManual.setEnabled (false);
        updateAuditionOverview();
        statusLabel.setText ("No articulations in this project yet.",
                              juce::dontSendNotification);
    }
}

void AuditionPage::onArticulationChanged()
{
    const int id = articulationCombo.getSelectedId();
    if (id <= 0 || id > static_cast<int> (articulations.size()))
        return;
    currentIndex = id - 1;
    const auto& entry = articulations[static_cast<std::size_t> (currentIndex)];

    engine.setArticulation (entry.data);
    reseedRandom();

    // Constrain the Note inc-dec to this articulation's playable range
    // (with the range's step granularity) and seed it at the range
    // centre.  The user can still override by switching note mode to
    // Specific note; this just gives a sensible starting point.
    const auto& r = entry.data.range;
    const int lo = std::min (r.low, r.high);
    const int hi = std::max (r.low, r.high);
    const int step = r.step > 0 ? r.step : 1;
    noteSlider.setRange (static_cast<double> (lo),
                            static_cast<double> (hi),
                            static_cast<double> (step));
    noteSlider.setValue ((lo + hi) / 2.0, juce::dontSendNotification);

    // BPM and note speed are NOT touched here — the user's tempo & speed
    // carry across articulation switches so timing comparisons stay fair.

    refreshNoteModeCombo (/*resetToDefaultForType*/ true);
    refreshScaleRootCombo();
    refreshLegatoIntervalCombo();
    refreshControlVisibility();

    currentManualAnchors = loadManualAnchorsFor (entry.data);
    const bool hasManual = (entry.data.type == schemas::ArticulationType::Legato)
                               ? currentManualAnchors.hasAny()
                               : currentManualAnchors.primaryAvgMs.has_value();
    resetManual.setEnabled (hasManual);
    if (hasManual)
    {
        if (entry.data.type == schemas::ArticulationType::Legato)
        {
            const int note2Ms = currentManualAnchors.primaryAvgMs.has_value()
                                    ? -static_cast<int> (std::lround (*currentManualAnchors.primaryAvgMs))
                                    : -static_cast<int> (std::lround (*currentManualAnchors.attackAvgMs));
            const int note1Ms = currentManualAnchors.attackAvgMs.has_value()
                                    ? -static_cast<int> (std::lround (*currentManualAnchors.attackAvgMs))
                                    : note2Ms;
            resetManual.setTooltip (
                "Set delay from manual anchor average: attack " + juce::String (note1Ms)
                + " ms, transition " + juce::String (note2Ms) + " ms (shortcut: M).");
        }
        else
        {
            const int ms = -static_cast<int> (std::lround (*currentManualAnchors.primaryAvgMs));
            resetManual.setTooltip (
                "Set delay from manual anchor average: " + juce::String (ms)
                + " ms, N=" + juce::String (currentManualAnchors.primaryCount) + " (shortcut: M).");
        }
    }
    else
    {
        resetManual.setTooltip (
            "No manual anchors set for this articulation in the latest run (shortcut: M).");
    }

    // Seed the delay slider(s).
    // For Legato: Note 1 (attack) uses chosenAttack → velocity-resolved
    // recommendedAttack → chosenTrack → velocity-resolved recommendedTrack → 0;
    // Note 2 (transition) uses chosenTrack → velocity-resolved recommendedTrack → 0
    // so both measured delays match the configured velocity right away.
    const int vel = juce::jlimit (1, 127, static_cast<int> (std::round (velocitySlider.getValue())));
    auto resolveForVel = [vel] (const std::vector<VelocityLayerHint>& layers,
                                const std::map<int, int>&             byVelMap,
                                std::optional<int>                    overallRec) -> std::optional<int>
    {
        if (! layers.empty())
        {
            for (const auto& l : layers)
                if (l.minVelocity > 0 && l.maxVelocity >= l.minVelocity
                    && vel >= l.minVelocity && vel <= l.maxVelocity)
                    return l.recommendedTrackDelayMs;
            int bestDist = 1000;
            const VelocityLayerHint* best = nullptr;
            for (const auto& l : layers)
                if (const int d = std::abs (l.velocity - vel); d < bestDist)
                    { bestDist = d; best = &l; }
            if (best != nullptr)
                return best->recommendedTrackDelayMs;
        }
        if (! byVelMap.empty())
        {
            int bestVal  = byVelMap.begin()->second;
            int bestDist = std::abs (byVelMap.begin()->first - vel);
            for (const auto& [v, d] : byVelMap)
                if (std::abs (v - vel) < bestDist)
                    { bestDist = std::abs (v - vel); bestVal = d; }
            return bestVal;
        }
        return overallRec;
    };

    const auto recPrimary = resolveForVel (entry.primaryVelLayers,
                                           entry.data.recommendedTrackDelayMsByVelocity,
                                           entry.data.recommendedTrackDelayMs);
    const auto recAttack  = resolveForVel (entry.attackVelLayers,
                                           entry.data.recommendedAttackDelayMsByVelocity,
                                           entry.data.recommendedAttackDelayMs);

    int initialNote1 = 0;
    int initialNote2 = 0;
    if (entry.data.type == schemas::ArticulationType::Legato)
    {
        if (entry.data.chosenTrackDelayMs.has_value())
            initialNote2 = *entry.data.chosenTrackDelayMs;
        else if (recPrimary.has_value())
            initialNote2 = *recPrimary;

        if (entry.data.chosenAttackDelayMs.has_value())
            initialNote1 = *entry.data.chosenAttackDelayMs;
        else if (recAttack.has_value())
            initialNote1 = *recAttack;
        else
            initialNote1 = initialNote2;
    }
    else
    {
        if (entry.data.chosenTrackDelayMs.has_value())
            initialNote1 = *entry.data.chosenTrackDelayMs;
        else if (recPrimary.has_value())
            initialNote1 = *recPrimary;
        initialNote2 = initialNote1;
    }
    resetDelayTo (initialNote1);
    delaySlider2.setValue (static_cast<double> (initialNote2), juce::dontSendNotification);

    rebuildPhrase();

    if (entry.data.type == schemas::ArticulationType::Legato
        && (entry.data.recommendedAttackDelayMs.has_value()
            || entry.data.chosenAttackDelayMs.has_value()))
    {
        statusLabel.setText (
            entry.displayName
                + app::utf8 (u8" — attack ") + juce::String (initialNote1) + " ms, transition "
                + juce::String (initialNote2) + " ms",
            juce::dontSendNotification);
    }
    else
    {
        statusLabel.setText (entry.displayName
                                 + (entry.data.chosenTrackDelayMs.has_value()
                                        ? app::utf8 (u8" — chosen ")
                                              + juce::String (*entry.data.chosenTrackDelayMs) + " ms"
                                        : (entry.data.recommendedTrackDelayMs.has_value()
                                              ? app::utf8 (u8" — recommended ")
                                                    + juce::String (*entry.data.recommendedTrackDelayMs) + " ms"
                                              : app::utf8 (u8" — no delay set"))),
                              juce::dontSendNotification);
    }
    updateAuditionOverview();
}

void AuditionPage::refreshNoteModeCombo (bool resetToDefaultForType)
{
    using Mode = audition::PhraseBuilderOptions::NoteMode;
    const auto type = currentIndex >= 0
                          ? articulations[static_cast<std::size_t> (currentIndex)].data.type
                          : schemas::ArticulationType::Sustain;
    const bool isLegato = (type == schemas::ArticulationType::Legato);

    const int prevId = noteModeCombo.getSelectedId();
    noteModeCombo.clear (juce::dontSendNotification);
    if (isLegato)
        noteModeCombo.addItem ("Scale (legato)", static_cast<int> (Mode::ScaleLegato) + 1);
    noteModeCombo.addItem ("Range centre",       static_cast<int> (Mode::RangeCentre)  + 1);
    noteModeCombo.addItem ("Specific note",      static_cast<int> (Mode::SpecificNote) + 1);
    noteModeCombo.addItem ("Walk range",         static_cast<int> (Mode::WalkRange)    + 1);
    noteModeCombo.addItem ("Random",             static_cast<int> (Mode::Random)       + 1);
    noteModeCombo.addItem ("Scale (non-legato)", static_cast<int> (Mode::Scale)        + 1);

    const int defaultId = isLegato
                              ? (static_cast<int> (Mode::ScaleLegato) + 1)
                              : (static_cast<int> (Mode::RangeCentre) + 1);
    if (resetToDefaultForType || noteModeCombo.indexOfItemId (prevId) < 0)
        noteModeCombo.setSelectedId (defaultId, juce::dontSendNotification);
    else
        noteModeCombo.setSelectedId (prevId, juce::dontSendNotification);
}

void AuditionPage::refreshScaleRootCombo()
{
    scaleRootCombo.clear (juce::dontSendNotification);
    if (currentIndex < 0)
        return;

    const auto& range = articulations[static_cast<std::size_t> (currentIndex)].data.range;
    const auto [minRoot, maxRoot] = audition::validScaleRootRange (range);
    for (int n = minRoot; n <= maxRoot; ++n)
    {
        const auto name = juce::MidiMessage::getMidiNoteName (
            n, /*useSharps*/ true, /*includeOctaveNum*/ true, /*octaveForMiddleC*/ 4);
        scaleRootCombo.addItem (name, n + 1);  // id = midiNote + 1 (always >= 1)
    }
    const int defRoot = audition::defaultScaleRoot (range);
    scaleRootCombo.setSelectedId (defRoot + 1, juce::dontSendNotification);
}

void AuditionPage::refreshControlVisibility()
{
    using Mode = audition::PhraseBuilderOptions::NoteMode;

    const auto mode = static_cast<Mode> (
        std::max (0, noteModeCombo.getSelectedId() - 1));
    const bool showSpecificNote = (mode == Mode::SpecificNote);
    const bool showScaleRoot    = (mode == Mode::Scale || mode == Mode::ScaleLegato);
    noteLabel     .setVisible (showSpecificNote);
    noteSlider    .setVisible (showSpecificNote);
    scaleRootLabel.setVisible (showScaleRoot);
    scaleRootCombo.setVisible (showScaleRoot);

    const auto type = currentIndex >= 0
                          ? articulations[static_cast<std::size_t> (currentIndex)].data.type
                          : schemas::ArticulationType::Sustain;
    const bool isTrill = (type == schemas::ArticulationType::Trill);
    legatoIntervalLabel .setVisible (isTrill);
    legatoIntervalCombo .setVisible (isTrill);
    legatoDirectionLabel.setVisible (isTrill);
    legatoDirectionCombo.setVisible (isTrill);

    // Show both Attack & Transition delay sliders when Scale (legato) is active.
    const bool isScaleLegato = (type == schemas::ArticulationType::Legato
                                && mode == Mode::ScaleLegato);
    delayLabel2 .setVisible (isScaleLegato);
    delaySlider2.setVisible (isScaleLegato);
    updateDelayLabelsForVelocity();

    resized();
}

void AuditionPage::updateNoteDurationLabel()
{
    using Speed = audition::PhraseBuilderOptions::NoteSpeed;
    const auto speed = static_cast<Speed> (std::max (0, noteSpeedCombo.getSelectedId() - 1));
    const double bpm = std::max (1.0, bpmSlider.getValue());
    const long ms    = std::lround (audition::beatsPerNote (speed) * 60000.0 / bpm);
    noteDurationLabel.setText (juce::String (ms) + " ms / note", juce::dontSendNotification);
}

void AuditionPage::updateDelayLabelsForVelocity()
{
    using Mode = audition::PhraseBuilderOptions::NoteMode;
    const auto mode = static_cast<Mode> (std::max (0, noteModeCombo.getSelectedId() - 1));
    const int vel   = juce::jlimit (1, 127, static_cast<int> (std::round (velocitySlider.getValue())));

    const bool hasEntry = (currentIndex >= 0
                           && currentIndex < static_cast<int> (articulations.size()));
    const bool isLegato = hasEntry
                          && articulations[static_cast<std::size_t> (currentIndex)].data.type
                                 == schemas::ArticulationType::Legato;
    const bool isScaleLegato = (isLegato && mode == Mode::ScaleLegato);

    auto formatRecSuffix = [vel] (const std::vector<VelocityLayerHint>& layers,
                                  const std::map<int, int>&             byVelMap,
                                  std::optional<int>                    overallRec) -> juce::String
    {
        if (! layers.empty())
        {
            // Prefer exact [minVelocity, maxVelocity] zone match; else nearest sampled velocity.
            const VelocityLayerHint* best = nullptr;
            for (const auto& l : layers)
            {
                if (l.minVelocity > 0 && l.maxVelocity >= l.minVelocity
                    && vel >= l.minVelocity && vel <= l.maxVelocity)
                {
                    best = &l;
                    break;
                }
            }
            if (best == nullptr)
            {
                int bestDist = 1000;
                for (const auto& l : layers)
                {
                    const int d = std::abs (l.velocity - vel);
                    if (d < bestDist) { bestDist = d; best = &l; }
                }
            }
            if (best != nullptr)
            {
                juce::String zoneTag;
                if (best->minVelocity > 0 && best->maxVelocity > best->minVelocity)
                    zoneTag = " (v" + juce::String (best->minVelocity) + app::utf8 (u8"–")
                              + juce::String (best->maxVelocity) + ")";
                return app::utf8 (u8"  —  recommended at v") + juce::String (vel) + zoneTag
                       + ": " + juce::String (best->recommendedTrackDelayMs) + " ms";
            }
        }
        if (! byVelMap.empty())
        {
            int bestVel = byVelMap.begin()->first;
            int bestVal = byVelMap.begin()->second;
            int bestDist = std::abs (bestVel - vel);
            for (const auto& [v, d] : byVelMap)
            {
                if (std::abs (v - vel) < bestDist)
                {
                    bestDist = std::abs (v - vel);
                    bestVel  = v;
                    bestVal  = d;
                }
            }
            return app::utf8 (u8"  —  recommended near v") + juce::String (bestVel)
                   + ": " + juce::String (bestVal) + " ms";
        }
        if (overallRec.has_value())
            return app::utf8 (u8"  —  recommended: ") + juce::String (*overallRec) + " ms";
        return {};
    };

    if (! hasEntry)
    {
        delayLabel .setText ("Track delay (ms)",      juce::dontSendNotification);
        delayLabel2.setText ("Transition delay (ms)", juce::dontSendNotification);
        return;
    }

    const auto& entry = articulations[static_cast<std::size_t> (currentIndex)];
    if (isScaleLegato)
    {
        const auto atkSuffix = formatRecSuffix (entry.attackVelLayers,
                                                entry.data.recommendedAttackDelayMsByVelocity,
                                                entry.data.recommendedAttackDelayMs);
        const auto trSuffix  = formatRecSuffix (entry.primaryVelLayers,
                                                entry.data.recommendedTrackDelayMsByVelocity,
                                                entry.data.recommendedTrackDelayMs);
        delayLabel .setText ("Attack delay (ms)"     + atkSuffix, juce::dontSendNotification);
        delayLabel2.setText ("Transition delay (ms)" + trSuffix,  juce::dontSendNotification);
    }
    else if (isLegato)
    {
        const auto atkSuffix = formatRecSuffix (entry.attackVelLayers,
                                                entry.data.recommendedAttackDelayMsByVelocity,
                                                entry.data.recommendedAttackDelayMs.has_value()
                                                    ? entry.data.recommendedAttackDelayMs
                                                    : entry.data.recommendedTrackDelayMs);
        delayLabel .setText ("Track delay (ms)" + atkSuffix, juce::dontSendNotification);
        delayLabel2.setText ("Transition delay (ms)",        juce::dontSendNotification);
    }
    else
    {
        const auto suffix = formatRecSuffix (entry.primaryVelLayers,
                                             entry.data.recommendedTrackDelayMsByVelocity,
                                             entry.data.recommendedTrackDelayMs);
        delayLabel .setText ("Track delay (ms)" + suffix, juce::dontSendNotification);
        delayLabel2.setText ("Transition delay (ms)",     juce::dontSendNotification);
    }
}

void AuditionPage::refreshLegatoIntervalCombo()
{
    legatoIntervalCombo.clear (juce::dontSendNotification);
    if (currentIndex < 0)
        return;

    // Pull the candidate intervals from the articulation's LegatoConfig.
    // Each combo item's id == the absolute semitone count, so onChange
    // can read it back via getSelectedId().  Falls back to {2} for
    // articulations without a LegatoConfig (or with an empty one) so the
    // combo always has at least one entry to pick.
    const auto& art = articulations[static_cast<std::size_t> (currentIndex)].data;
    std::vector<int> candidates;
    if (art.legato.has_value() && ! art.legato->intervals.empty())
        for (const auto i : art.legato->intervals)
            if (const int semi = std::abs (i); semi > 0)
                candidates.push_back (semi);
    // 1 semitone is always offered — useful for auditioning neighbour
    // tones on Sustains and the smallest legato step on Legatos, even
    // when the articulation's LegatoConfig doesn't list it.
    candidates.push_back (1);
    if (candidates.empty())
        candidates.push_back (2);
    std::sort (candidates.begin(), candidates.end());
    candidates.erase (std::unique (candidates.begin(), candidates.end()),
                        candidates.end());

    for (const auto i : candidates)
        legatoIntervalCombo.addItem (juce::String (i) + " semi", i);

    // Restore the user's last pick for this articulation if any; otherwise
    // pick the smallest interval available.
    const auto remembered = legatoIntervalByIndex.find (currentIndex);
    const int desired = remembered != legatoIntervalByIndex.end()
                              ? remembered->second
                              : candidates.front();
    const int target = std::count (candidates.begin(), candidates.end(), desired) > 0
                              ? desired
                              : candidates.front();
    legatoIntervalCombo.setSelectedId (target, juce::dontSendNotification);
}

audition::PhraseBuilderOptions AuditionPage::currentOptions() const
{
    audition::PhraseBuilderOptions o;
    using Speed = audition::PhraseBuilderOptions::NoteSpeed;
    using Mode  = audition::PhraseBuilderOptions::NoteMode;
    o.noteSpeed = static_cast<Speed> (std::max (0, noteSpeedCombo.getSelectedId() - 1));
    o.noteMode  = static_cast<Mode>  (std::max (0, noteModeCombo.getSelectedId() - 1));
    o.specificNote = juce::jlimit (0, 127,
                                     static_cast<int> (std::round (noteSlider.getValue())));
    if (scaleRootCombo.getSelectedId() > 0)
        o.scaleRootNote = juce::jlimit (0, 127, scaleRootCombo.getSelectedId() - 1);
    else if (currentIndex >= 0)
        o.scaleRootNote = audition::defaultScaleRoot (
            articulations[static_cast<std::size_t> (currentIndex)].data.range);
    o.velocity = juce::jlimit (1, 127,
                                 static_cast<int> (std::round (velocitySlider.getValue())));
    o.legatoInterval = std::abs (legatoIntervalCombo.getSelectedId());
    if (o.legatoInterval == 0) o.legatoInterval = 2;
    o.legatoDirectionUp = (legatoDirectionCombo.getSelectedId() != 2);
    // Transition delay is encoded as a per-event offset from the master
    // (attack) delay so the engine adds it to notes 2-7 of Scale (legato).
    o.note2DelayOffsetMs = delaySlider2.getValue() - delaySlider.getValue();
    o.randomSeed         = randomSeed;
    return o;
}

void AuditionPage::reseedRandom()
{
    const auto raw = static_cast<std::uint32_t> (juce::Random::getSystemRandom().nextInt());
    randomSeed = (raw != 0u) ? raw : 1u;
}

void AuditionPage::rebuildPhrase()
{
    if (currentIndex < 0)
        return;
    const auto& art = articulations[static_cast<std::size_t> (currentIndex)].data;
    engine.setPhrase (audition::buildPhrase (art, currentOptions()));
}

void AuditionPage::togglePlay()
{
    if (currentIndex < 0)
    {
        playButton.setToggleState (false, juce::dontSendNotification);
        return;
    }
    if (playButton.getToggleState())
    {
        if (onEnsurePluginLoaded && ! onEnsurePluginLoaded())
        {
            playButton.setToggleState (false, juce::dontSendNotification);
            playButton.setButtonText ("Play");
            statusLabel.setText (
                app::utf8 (u8"No plugin loaded — configure a plugin first."),
                juce::dontSendNotification);
            return;
        }
        engine.rewind();
        engine.play();
        playButton.setButtonText ("Pause");
    }
    else
    {
        engine.pause();
        engine.allNotesOff();
        playButton.setButtonText ("Play");
    }
}

void AuditionPage::resetDelayTo (int ms)
{
    delaySlider.setValue (static_cast<double> (ms), juce::sendNotificationSync);
}

void AuditionPage::nudgeNote1DelayBy (int deltaMs)
{
    if (currentIndex < 0)
        return;
    const double next = juce::jlimit (delaySlider.getMinimum(),
                                      delaySlider.getMaximum(),
                                      delaySlider.getValue() + static_cast<double> (deltaMs));
    delaySlider.setValue (next, juce::sendNotificationSync);
}

void AuditionPage::applyZeroDelay()
{
    if (currentIndex < 0)
        return;
    resetDelayTo (0);
    delaySlider2.setValue (0.0, juce::dontSendNotification);
    rebuildPhrase();
}

void AuditionPage::applyRecommendedDelay()
{
    if (currentIndex < 0)
        return;
    const auto& entry = articulations[static_cast<std::size_t> (currentIndex)];
    const auto& art   = entry.data;
    const int vel     = juce::jlimit (1, 127, static_cast<int> (std::round (velocitySlider.getValue())));

    auto resolveForVel = [vel] (const std::vector<VelocityLayerHint>& layers,
                                const std::map<int, int>&             byVelMap,
                                std::optional<int>                    overallRec) -> std::optional<int>
    {
        if (! layers.empty())
        {
            for (const auto& l : layers)
                if (l.minVelocity > 0 && l.maxVelocity >= l.minVelocity
                    && vel >= l.minVelocity && vel <= l.maxVelocity)
                    return l.recommendedTrackDelayMs;
            int bestDist = 1000;
            const VelocityLayerHint* best = nullptr;
            for (const auto& l : layers)
                if (const int d = std::abs (l.velocity - vel); d < bestDist)
                    { bestDist = d; best = &l; }
            if (best != nullptr)
                return best->recommendedTrackDelayMs;
        }
        if (! byVelMap.empty())
        {
            int bestVal  = byVelMap.begin()->second;
            int bestDist = std::abs (byVelMap.begin()->first - vel);
            for (const auto& [v, d] : byVelMap)
                if (std::abs (v - vel) < bestDist)
                    { bestDist = std::abs (v - vel); bestVal = d; }
            return bestVal;
        }
        return overallRec;
    };

    const auto recPrimary = resolveForVel (entry.primaryVelLayers,
                                           art.recommendedTrackDelayMsByVelocity,
                                           art.recommendedTrackDelayMs);

    if (art.type == schemas::ArticulationType::Legato)
    {
        const auto recAtkRaw = resolveForVel (entry.attackVelLayers,
                                              art.recommendedAttackDelayMsByVelocity,
                                              art.recommendedAttackDelayMs);
        const auto recAtk    = recAtkRaw.has_value() ? recAtkRaw : recPrimary;
        if (! recPrimary.has_value() && ! recAtk.has_value())
        {
            statusLabel.setText (app::utf8 (u8"No recommendation yet — run Analyze first."),
                                  juce::dontSendNotification);
            return;
        }
        const int note1Ms = recAtk.value_or (0);
        const int note2Ms = recPrimary.value_or (note1Ms);
        resetDelayTo (note1Ms);
        delaySlider2.setValue (static_cast<double> (note2Ms), juce::dontSendNotification);
        rebuildPhrase();
        statusLabel.setText (
            entry.displayName
                + app::utf8 (u8" — recommended at v") + juce::String (vel)
                + ": attack " + juce::String (note1Ms)
                + " ms, transition " + juce::String (note2Ms) + " ms",
            juce::dontSendNotification);
        return;
    }

    if (recPrimary.has_value())
    {
        resetDelayTo (*recPrimary);
        delaySlider2.setValue (static_cast<double> (*recPrimary), juce::dontSendNotification);
        rebuildPhrase();
        statusLabel.setText (
            entry.displayName
                + app::utf8 (u8" — recommended at v") + juce::String (vel)
                + ": " + juce::String (*recPrimary) + " ms",
            juce::dontSendNotification);
    }
    else
    {
        statusLabel.setText (app::utf8 (u8"No recommendation yet — run Analyze first."),
                              juce::dontSendNotification);
    }
}

void AuditionPage::applyManualAnchorDelay()
{
    if (currentIndex < 0)
        return;
    const auto& entry = articulations[static_cast<std::size_t> (currentIndex)];
    if (entry.data.type == schemas::ArticulationType::Legato)
    {
        if (! currentManualAnchors.hasAny())
        {
            statusLabel.setText (
                app::utf8 (u8"No manual anchors yet — set anchors in the Analyze cell inspector first."),
                juce::dontSendNotification);
            return;
        }
        const int note2Ms = currentManualAnchors.primaryAvgMs.has_value()
                                ? -static_cast<int> (std::lround (*currentManualAnchors.primaryAvgMs))
                                : -static_cast<int> (std::lround (*currentManualAnchors.attackAvgMs));
        const int note1Ms = currentManualAnchors.attackAvgMs.has_value()
                                ? -static_cast<int> (std::lround (*currentManualAnchors.attackAvgMs))
                                : note2Ms;
        resetDelayTo (note1Ms);
        delaySlider2.setValue (static_cast<double> (note2Ms), juce::dontSendNotification);
        rebuildPhrase();
        statusLabel.setText (
            entry.displayName
                + app::utf8 (u8" — manual anchor: attack ") + juce::String (note1Ms)
                + " ms (N=" + juce::String (currentManualAnchors.attackCount)
                + "), transition " + juce::String (note2Ms)
                + " ms (N=" + juce::String (currentManualAnchors.primaryCount) + ")",
            juce::dontSendNotification);
        return;
    }

    if (! currentManualAnchors.primaryAvgMs.has_value())
    {
        statusLabel.setText (
            app::utf8 (u8"No manual anchors yet — set anchors in the Analyze cell inspector first."),
            juce::dontSendNotification);
        return;
    }
    const int ms = -static_cast<int> (std::lround (*currentManualAnchors.primaryAvgMs));
    resetDelayTo (ms);
    delaySlider2.setValue (static_cast<double> (ms), juce::dontSendNotification);
    rebuildPhrase();
    statusLabel.setText (
        entry.displayName
            + app::utf8 (u8" — manual anchor: ") + juce::String (ms)
            + " ms (N=" + juce::String (currentManualAnchors.primaryCount) + ")",
        juce::dontSendNotification);
}

AuditionPage::ManualAnchorSummary AuditionPage::loadManualAnchorsFor (
    const schemas::Articulation& art) const
{
    ManualAnchorSummary summary;
    const auto runDir = project.lastRunDir();
    if (! runDir.isDirectory())
        return summary;

    const auto featuresDir = runDir.getChildFile ("features");
    if (! featuresDir.isDirectory())
        return summary;

    const auto wantKey = measure::sanitiseArticulationKey (art.name);
    if (wantKey.empty())
        return summary;

    double primarySum   = 0.0;
    int    primaryCount = 0;
    double attackSum    = 0.0;
    int    attackCount  = 0;

    for (const auto& f : featuresDir.findChildFiles (juce::File::findFiles, false, "*.yaml"))
    {
        const auto parsed = measure::parseCellId (f.getFileNameWithoutExtension().toStdString());
        if (! parsed.has_value() || parsed->warmup || parsed->articulationKey != wantKey)
            continue;
        const auto m = analysis::readCellFeatures (f);
        if (! m.has_value())
            continue;
        if (m->manualAnchorMs.has_value())
        {
            primarySum += *m->manualAnchorMs;
            ++primaryCount;
        }
        if (m->manualAttackAnchorMs.has_value())
        {
            attackSum += *m->manualAttackAnchorMs;
            ++attackCount;
        }
    }

    if (primaryCount > 0)
    {
        summary.primaryAvgMs = primarySum / static_cast<double> (primaryCount);
        summary.primaryCount = primaryCount;
    }
    if (attackCount > 0)
    {
        summary.attackAvgMs = attackSum / static_cast<double> (attackCount);
        summary.attackCount = attackCount;
    }
    return summary;
}

void AuditionPage::saveChosenDelay()
{
    if (currentIndex < 0)
        return;

    auto& entry = articulations[static_cast<std::size_t> (currentIndex)];
    const bool isLegatoSlur = (entry.data.type == schemas::ArticulationType::Legato
                               && delaySlider2.isVisible());

    const int ms1 = static_cast<int> (std::round (delaySlider.getValue()));
    const int ms2 = static_cast<int> (std::round (delaySlider2.getValue()));

    try
    {
        if (isLegatoSlur)
        {
            io::YamlIO::mutate (entry.file, [ms1, ms2] (YAML::Node& n)
            {
                n["chosen_attack_delay_ms"] = ms1;
                n["chosen_track_delay_ms"]  = ms2;
            });
            entry.data.chosenAttackDelayMs = ms1;
            entry.data.chosenTrackDelayMs  = ms2;
            statusLabel.setText (entry.displayName
                                     + ": chosen_attack_delay_ms = " + juce::String (ms1)
                                     + ", chosen_track_delay_ms = " + juce::String (ms2) + " written.",
                                 juce::dontSendNotification);
        }
        else
        {
            io::YamlIO::mutate (entry.file, [ms1] (YAML::Node& n)
            {
                n["chosen_track_delay_ms"] = ms1;
            });
            entry.data.chosenTrackDelayMs = ms1;
            statusLabel.setText (entry.displayName + ": chosen_track_delay_ms = "
                                     + juce::String (ms1) + " written.",
                                 juce::dontSendNotification);
        }
        articulationCombo.changeItemText (currentIndex + 1, formatArticulationItem (entry.data));
        articulationCombo.setSelectedId (currentIndex + 1, juce::dontSendNotification);
        updateAuditionOverview();
        if (onProjectMutated)
            onProjectMutated();
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Save failed: ") + e.what(),
                              juce::dontSendNotification);
    }
}

}  // namespace vstdelayest::ui::pages
