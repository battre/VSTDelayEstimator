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
#include <unordered_map>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../audition/AuditionEngine.h"
#include "../../audition/PhraseBuilder.h"
#include "../../project/Project.h"

namespace vstdelayest::ui::pages
{

/** Workflow step 7 — let the user listen to one articulation with a
 *  click track and dial the track-delay live until it sounds in time.
 *
 *  The page is a thin shell over `audition::AuditionEngine`: every
 *  setter on the page forwards to an engine setter, and *Save chosen
 *  delay* writes `chosen_track_delay_ms` back into the articulation
 *  YAML. */
class AuditionPage final : public juce::Component
{
public:
    AuditionPage (audition::AuditionEngine& engine,
                   project::Project&         project);
    ~AuditionPage() override;

    /** Fired after writeBack so the sidebar can re-check `hasReport()`. */
    std::function<void()> onProjectMutated;

    void paint            (juce::Graphics& g) override;
    void resized          () override;
    void visibilityChanged() override;

private:
    void refreshArticulationCombo();
    void onArticulationChanged();
    void togglePlay();
    void resetDelayTo (int ms);
    void saveChosenDelay();

    /** Push current UI selections to the engine as a freshly built phrase.
     *  Called whenever the articulation, note mode, specific note, velocity,
     *  or any Legato control changes. */
    void rebuildPhrase();

    /** Show / hide the Note inc-dec + Legato controls based on the current
     *  articulation type and note mode, then re-layout. */
    void refreshControlVisibility();

    /** Re-populate the Legato Interval combo from the current articulation's
     *  `LegatoConfig.intervals`, falling back to `{2}` when none are
     *  configured.  Preserves the previously-picked interval when present
     *  in the new list. */
    void refreshLegatoIntervalCombo();

    /** Collect the current control state into a builder options struct. */
    [[nodiscard]] audition::PhraseBuilderOptions currentOptions() const;

    audition::AuditionEngine& engine;
    project::Project&         project;

    juce::Label      articulationLabel;
    juce::ComboBox   articulationCombo;
    juce::Label      noteModeLabel;
    juce::ComboBox   noteModeCombo;
    juce::Label      noteLabel;
    juce::Slider     noteSlider;     ///< inc-dec; readout shows note name
    juce::Label      velocityLabel;
    juce::Slider     velocitySlider;
    juce::Label      legatoPatternLabel;
    juce::ComboBox   legatoPatternCombo;
    juce::Label      legatoIntervalLabel;
    juce::ComboBox   legatoIntervalCombo;
    juce::Label      legatoDirectionLabel;
    juce::ComboBox   legatoDirectionCombo;
    juce::Label      bpmLabel;
    juce::Slider     bpmSlider;
    juce::Label      delayLabel;
    juce::Slider     delaySlider;
    juce::Label      delayLabel2;
    juce::Slider     delaySlider2;   ///< Note-2 delay for two-note slurs
    juce::Label      monitorLabel;
    juce::ComboBox   monitorCombo;
    juce::TextButton playButton    { "Play" };
    juce::TextButton resetZero     { "0 ms" };
    juce::TextButton resetRec      { "Recommended" };
    juce::TextButton saveButton    { "Save chosen delay" };
    juce::Label      statusLabel;

    struct ArticulationEntry
    {
        juce::File           file;
        juce::String         displayName;
        schemas::Articulation data;
    };
    std::vector<ArticulationEntry> articulations;
    int                             currentIndex { -1 };

    /** Remembers the user's interval pick per articulation index for the
     *  current session.  Doesn't survive an app restart — audition state
     *  isn't persisted by design (see plan: "session-only"). */
    std::unordered_map<int, int> legatoIntervalByIndex;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AuditionPage)
};

}  // namespace vstdelayest::ui::pages
