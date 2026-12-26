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

#include <cstdint>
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

    /** Optional hook invoked before starting playback so the host shell can
     *  lazy-load the configured plugin & patch when the user jumps straight to
     *  Audition without opening the plugin editor first.  Returning false
     *  aborts playback and resets the Play button. */
    std::function<bool()> onEnsurePluginLoaded;

    void paint            (juce::Graphics& g) override;
    void resized          () override;
    void visibilityChanged() override;
    bool keyPressed       (const juce::KeyPress& key) override;

    /** Format one articulation combo entry with its recommended & chosen
     *  track delays, e.g. `"Spiccato  [Rec: -42 ms | Chosen: -40 ms]"` or
     *  `"Spiccato  [Rec: -42 ms | —]"`. */
    [[nodiscard]] static juce::String formatArticulationItem (const schemas::Articulation& art);

    /** Format the compact audition progress badge, e.g. `"3 / 10 auditioned"`. */
    [[nodiscard]] static juce::String formatAuditionProgress (int auditionedCount, int totalCount);

    void selectPreviousArticulation();
    void selectNextArticulation();
    void setVelocity (int vel);

    [[nodiscard]] int          getCurrentArticulationIndex() const noexcept { return currentIndex; }
    [[nodiscard]] int          getArticulationCount()        const noexcept { return static_cast<int> (articulations.size()); }
    [[nodiscard]] bool         isPrevEnabled()               const noexcept { return prevButton.isEnabled(); }
    [[nodiscard]] bool         isNextEnabled()               const noexcept { return nextButton.isEnabled(); }
    [[nodiscard]] juce::String getAuditionProgressText()     const          { return auditionProgressLabel.getText(); }
    [[nodiscard]] juce::String getSelectedArticulationText() const          { return articulationCombo.getText(); }
    [[nodiscard]] juce::String getNote2DelayLabelText()      const          { return delayLabel2.getText(); }
    [[nodiscard]] juce::String getNote2DelayTooltip()                       { return delaySlider2.getTooltip(); }
    [[nodiscard]] double       getNote1DelayValue()          const noexcept { return delaySlider.getValue(); }
    [[nodiscard]] double       getNote2DelayValue()          const noexcept { return delaySlider2.getValue(); }
    [[nodiscard]] bool         isPlaying()                   const noexcept { return playButton.getToggleState(); }
    [[nodiscard]] bool         isManualAnchorEnabled()       const noexcept { return resetManual.isEnabled(); }
    [[nodiscard]] juce::String getStatusText()               const          { return statusLabel.getText(); }
    [[nodiscard]] juce::String getNoteDurationText()         const          { return noteDurationLabel.getText(); }

private:
    struct ManualAnchorSummary
    {
        std::optional<double> primaryAvgMs;
        int                   primaryCount { 0 };
        std::optional<double> attackAvgMs;
        int                   attackCount  { 0 };

        [[nodiscard]] bool hasAny() const noexcept
        {
            return primaryAvgMs.has_value() || attackAvgMs.has_value();
        }
    };

    void refreshArticulationCombo();
    void updateAuditionOverview();
    void onArticulationChanged();
    void togglePlay();
    void resetDelayTo (int ms);
    void nudgeNote1DelayBy (int deltaMs);
    void applyZeroDelay();
    void applyRecommendedDelay();
    void applyManualAnchorDelay();
    void saveChosenDelay();

    [[nodiscard]] ManualAnchorSummary loadManualAnchorsFor (const schemas::Articulation& art) const;

    /** Push current UI selections to the engine as a freshly built phrase.
     *  Called whenever the articulation, note mode, specific note, velocity,
     *  or any Legato control changes. */
    void rebuildPhrase();

    /** Show / hide the Note inc-dec + Legato controls based on the current
     *  articulation type and note mode, then re-layout. */
    void refreshControlVisibility();

    /** Re-populate Note Mode combo for the current articulation type (offering
     *  `Scale (legato)` only for Legato articulations). */
    void refreshNoteModeCombo (bool resetToDefaultForType);

    /** Re-populate the Scale Start Note dropdown with all valid roots in
     *  `validScaleRootRange(art.range)`. */
    void refreshScaleRootCombo();

    /** Update the Attack / Transition / Track delay labels to include the
     *  recommended delay for the currently selected velocity. */
    void updateDelayLabelsForVelocity();

    /** Update the ms-per-note readout next to BPM & Note speed. */
    void updateNoteDurationLabel();

    /** Re-populate the Trill Interval combo from the current articulation's
     *  `LegatoConfig.intervals`, falling back to `{1, 2}`. */
    void refreshLegatoIntervalCombo();

    /** Collect the current control state into a builder options struct. */
    [[nodiscard]] audition::PhraseBuilderOptions currentOptions() const;

    /** Pick a fresh non-zero seed for NoteMode::Random. */
    void reseedRandom();

    audition::AuditionEngine& engine;
    project::Project&         project;

    juce::Label      bpmLabel;
    juce::Slider     bpmSlider;
    juce::Label      noteSpeedLabel;
    juce::ComboBox   noteSpeedCombo;
    juce::Label      noteDurationLabel;
    juce::Label      articulationLabel;
    juce::ComboBox   articulationCombo;
    juce::TextButton prevButton    { "Prev" };
    juce::TextButton nextButton    { "Next" };
    juce::Label      auditionProgressLabel;
    juce::Label      noteModeLabel;
    juce::ComboBox   noteModeCombo;
    juce::Label      noteLabel;
    juce::Slider     noteSlider;     ///< inc-dec; readout shows note name
    juce::Label      scaleRootLabel;
    juce::ComboBox   scaleRootCombo; ///< start note dropdown for Scale / Scale (legato)
    juce::Label      velocityLabel;
    juce::Slider     velocitySlider;
    juce::Label      legatoIntervalLabel;
    juce::ComboBox   legatoIntervalCombo;
    juce::Label      legatoDirectionLabel;
    juce::ComboBox   legatoDirectionCombo;
    juce::Label      delayLabel;
    juce::Slider     delaySlider;
    juce::Label      delayLabel2;
    juce::Slider     delaySlider2;   ///< Transition delay for Scale (legato)
    juce::Label      monitorLabel;
    juce::ComboBox   monitorCombo;
    juce::TextButton playButton    { "Play" };
    juce::TextButton resetZero     { "0 ms" };
    juce::TextButton resetRec      { "Recommended" };
    juce::TextButton resetManual   { "Manual anchor" };
    juce::TextButton saveButton    { "Save chosen delay" };
    juce::Label      statusLabel;
    juce::Label      shortcutHintLabel;
    juce::TooltipWindow tooltipWindow { this, 400 };

    ManualAnchorSummary currentManualAnchors;

    struct VelocityLayerHint
    {
        int velocity                { 0 };
        int minVelocity             { 0 };
        int maxVelocity             { 0 };
        int recommendedTrackDelayMs { 0 };
    };

    struct ArticulationEntry
    {
        juce::File                     file;
        juce::String                   displayName;
        schemas::Articulation          data;
        std::vector<VelocityLayerHint> primaryVelLayers;
        std::vector<VelocityLayerHint> attackVelLayers;
    };
    std::vector<ArticulationEntry> articulations;
    int                             currentIndex { -1 };

    /** Remembers the user's interval pick per articulation index for the
     *  current session.  Doesn't survive an app restart — audition state
     *  isn't persisted by design (see plan: "session-only"). */
    std::unordered_map<int, int> legatoIntervalByIndex;
    std::uint32_t                randomSeed { 1 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AuditionPage)
};

}  // namespace vstdelayest::ui::pages
