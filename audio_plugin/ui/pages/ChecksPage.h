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

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/HostedPluginManager.h"
#include "../../project/Project.h"

namespace vstdelayest::ui::pages
{

/** Workflow step 3 — pre-measurement sanity checks.
 *
 *  The user picks an articulation from the project and clicks Metronome,
 *  RR Probe, or Prefix Probe.  Each runs synchronously on the message
 *  thread (matching how `Pipeline::runSynchronously` is required to be
 *  safe across plugins — see Pipeline.h's threading note).  Outputs land
 *  in `<project>/checks/<timestamp>/` and appear in a list with
 *  *Play* + *Reveal in Finder* buttons.
 *
 *  Plugin lifetime: the page expects the configure step to have already
 *  loaded a plugin into the manager.  If no plugin is loaded, all run
 *  buttons are disabled and the status label explains why. */
class ChecksPage final : public juce::Component
{
public:
    ChecksPage (hosting::HostedPluginManager& manager,
                project::Project&             project);
    ~ChecksPage() override;

    /** Fired after a check writes back to an articulation YAML (currently
     *  just `runRoundRobin` persisting its report).  AppShell hooks this
     *  to refresh the sidebar / Articulations form so the new field is
     *  visible without a project reload. */
    std::function<void()> onProjectMutated;

    void paint            (juce::Graphics& g) override;
    void resized          () override;
    void visibilityChanged() override;

    /** Persist @a repetitions into @a articulationFile's `repetitions`
     *  override via `ArticulationFormIo::save`, preserving non-form fields
     *  (`patch`, `round_robin`, recommendations, `chosen_track_delay_ms`). */
    static void applySuggestedRepetitions (const juce::File& articulationFile,
                                           int repetitions);

    /** Returns the index of the newest (last) `.wav` file in @a files,
     *  or -1 when no entry is a WAV file. */
    [[nodiscard]] static int findNewestWavIndex (const std::vector<juce::File>& files) noexcept;

    [[nodiscard]] bool isBusy() const noexcept { return busy; }

private:
    struct BatchPrefixState;

    void refreshArticulationCombo();
    void refreshOutputList();
    void selectNewestWavOutput();
    void updateButtonStates();
    void setBusy (bool nowBusy, const juce::String& statusText = {});
    void updateApplySuggestedButton();
    void applySuggestedRepetitionsClicked();
    void runMetronome();
    void runRoundRobin();
    void runPrefix();
    void runPrefixAll();
    void runNextBatchPrefixStep (std::shared_ptr<BatchPrefixState> state);

    /** Returns the first loaded plugin's id. */
    [[nodiscard]] std::uint32_t firstLoadedPluginId() const;

    /** Returns the on-disk articulation YAML for the currently picked
     *  combo entry, or an empty File when nothing is selectable. */
    [[nodiscard]] juce::File currentArticulationFile() const;

    /** Subdir for this run: `<project>/checks/<ISO timestamp>/`.
     *  Created on first call inside a session. */
    [[nodiscard]] juce::File makeOutputDir() const;

    void playFile   (const juce::File& f);
    void stopPlayback();

    void appendOutput (const juce::File& wav, const juce::String& summary);

    hosting::HostedPluginManager& manager;
    project::Project&             project;

    juce::Label                   articulationLabel;
    juce::ComboBox                articulationBox;

    // Probe-target controls: which (MIDI note × velocity) the RR probe
    // should hit.  Defaults to the middle of the articulation's range
    // and velocity 100, but the user can override either to chase a
    // specific velocity layer / sample-zone the patch maps elsewhere.
    juce::Label                   probeNoteLabel;
    juce::Slider                  probeNoteSlider;
    juce::Label                   probeVelocityLabel;
    juce::Slider                  probeVelocitySlider;
    /** True until the user has selected an articulation in this session;
     *  flips to false once we seed the slider from the article range so
     *  later articulation switches don't blow away a hand-picked note. */
    bool                          probeNoteIsAuto { true };

    juce::TextButton              metronomeButton { "Run Metronome" };
    juce::TextButton              rrButton        { "Run RR Probe" };
    juce::TextButton              prefixButton    { "Run Prefix Probe" };
    juce::TextButton              prefixAllButton { "Run Prefix Check on All Articulations" };
    juce::TextButton              applySuggestedRepsButton { "Apply suggested repetitions" };

    bool                          busy { false };
    int                           suggestedRepetitions { 0 };
    juce::File                    suggestedRepetitionsFile;

    juce::Label                   statusLabel;

    // OutputRow / OutputsModel / outputsModel are declared *before*
    // outputsList because ListBox's constructor takes &outputsModel and
    // JUCE 8's ListBox dereferences the model at construction time
    // (shared_ptr<ListBoxModel::Empty> indirection).  C++ initialises data
    // members in declaration order, so any out-of-order layout reads
    // garbage.
    struct OutputRow { juce::File wav; juce::String summary; };
    std::vector<OutputRow>        outputs;

    struct OutputsModel final : public juce::ListBoxModel
    {
        explicit OutputsModel (ChecksPage& o) : owner (o) {}
        int getNumRows() override;
        void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
        void selectedRowsChanged (int lastRowSelected) override;
        ChecksPage& owner;
    };
    OutputsModel                  outputsModel { *this };

    juce::Label                   outputsLabel;
    juce::ListBox                 outputsList { "outputs", &outputsModel };

    juce::TextButton              playButton    { "Play" };
    juce::TextButton              stopButton    { "Stop" };
    juce::TextButton              revealButton  { "Reveal" };

    juce::AudioFormatManager      formats;

    // Tooltip window — owning one per page is fine; JUCE finds the
    // nearest ancestor with a TooltipWindow and binds tooltips to it.
    juce::TooltipWindow           tooltipWindow { this, 400 };

    // ── Waveform view (L + R) with a play cursor ────────────────────────────
    class WaveformView final : public juce::Component, private juce::Timer
    {
    public:
        WaveformView (ChecksPage& owner,
                       juce::AudioFormatManager& fmt,
                       hosting::PreviewAudioPlayer& player);
        ~WaveformView() override;

        void setSourceFile (const juce::File& f);
        void clear();
        void paint (juce::Graphics&) override;

    private:
        void timerCallback() override;
        void drawChannel (juce::Graphics& g, int channel, juce::Rectangle<int> area);

        ChecksPage&                   owner;
        hosting::PreviewAudioPlayer&  previewPlayer;
        juce::AudioThumbnailCache     cache { 4 };
        juce::AudioThumbnail          thumb { 512, owner.formats, cache };
        double                        sourceLengthSeconds { 0.0 };
    };
    WaveformView                  waveform { *this, formats, manager.getPreviewPlayer() };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChecksPage)
};

}  // namespace vstdelayest::ui::pages
