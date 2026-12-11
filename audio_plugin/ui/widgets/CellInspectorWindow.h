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
#include <optional>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../../hosting/PreviewAudioPlayer.h"
#include "../../measure/LegatoOnsetDetector.h"
#include "../../measure/OnsetDetector.h"
#include "../../measure/SustainOnsetDetector.h"
#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::widgets
{

/** Per-cell descriptor handed to the inspector.  Carries everything the
 *  visualisation needs without forcing the caller to drag the project
 *  state around: the WAV path drives playback + waveform + YIN, the
 *  features YAML supplies the measured metric times, and the inline
 *  schedule fields (kPreRoll + holdFirstMs) reproduce the MIDI markers
 *  the strategy embedded in the rendered audio. */
struct CellInspectorEntry
{
    juce::File              wavFile;
    juce::File              featuresFile;
    juce::String            label;
    schemas::ArticulationType type { schemas::ArticulationType::Sustain };
    int                     destinationNote { 60 };
    /** The held (previous) note for legato cells.  When set, the pitch
     *  lane widens its y-axis to span both notes and draws reference
     *  bands for each so the user can see the transition. */
    std::optional<int>      startNote;
    int                     holdFirstMs     { 1000 };  ///< legato only
    std::optional<std::string> direction;              ///< "up"/"down" for legato
    /** Name of the onset detector the article's recommendation is
     *  computed from (matches the YAML keys under `metrics.onset_ms`,
     *  e.g. "rms_derivative").  Used by the inspector to highlight the
     *  active recommendation line over the per-detector markers. */
    std::string             activeOnsetDetector;
    /** Snapshot of the Analyze tab's detector parameters at the moment the
     *  inspector was opened.  The inspector re-runs every detector on the
     *  cell's audio with these values, so the per-detector lines reflect
     *  the *current* slider settings (rather than whatever was used at
     *  measurement time) and the label can show the parameter that
     *  produced each line (e.g. "Peak Relative (-10 dB)"). */
    measure::OnsetDetectorConfig detectorConfig {};
    /** Legato-detector parameters snapshot, parallel to @ref detectorConfig.
     *  Drives the per-detector vlines + recommendation line for Legato
     *  cells.  Only consulted when the cell is Legato. */
    measure::LegatoOnsetDetectorConfig legatoDetectorConfig {};
    /** YAML key of the active legato detector (e.g. "pitch_slope_peak");
     *  determines which line is highlighted as the recommendation. */
    std::string activeLegatoOnsetDetector;
    /** Sustain-detector parameters snapshot, parallel to @ref detectorConfig.
     *  Drives the per-detector vlines + recommendation line for Sustain
     *  cells.  Only consulted when the cell is Sustain / FromPrefix. */
    measure::SustainOnsetDetectorConfig sustainDetectorConfig {};
    /** YAML key of the active sustain detector (e.g. "rms_derivative_peak");
     *  determines which line is highlighted as the recommendation. */
    std::string activeSustainOnsetDetector;
    /** Legato-only: when true, the inspector anchors on Note 1 (the initial
     *  phrase-start attack, clamped to Note 2's onset) and runs the Sustain
     *  detector family instead of Note 2's Legato transition detectors. */
    bool inspectLegatoAttack { false };
};

/** Free-standing DocumentWindow that hosts the cell-inspector view.  The
 *  AnalyzePage opens one of these when the user clicks "View cells" on a
 *  row.  Implementation lives in the .cpp so the header keeps the
 *  juce_audio_* dependencies out of AnalyzePage. */
class CellInspectorWindow final : public juce::DocumentWindow
{
public:
    CellInspectorWindow (juce::String                       windowTitle,
                          std::vector<CellInspectorEntry>    cells,
                          std::function<void()>              onClose,
                          hosting::PreviewAudioPlayer*       previewPlayer = nullptr);

    ~CellInspectorWindow() override;

    void closeButtonPressed() override;

    /** Push fresh detector parameters + the currently-selected detector
     *  from the Analyze tab.  The inspector re-runs every detector on
     *  the current cell with the new config and repaints, so slider
     *  tweaks on the Analyze tab show up live in the inspector.  An
     *  empty @a activeDetector leaves the existing yellow-highlight
     *  detector alone — that's what the Analyze combo's *Auto* row
     *  passes, so per-articulation defaults stay in effect. */
    void setDetectorParams (const measure::OnsetDetectorConfig& cfg,
                              const std::string& activeDetector);

    /** Same as @ref setDetectorParams but for the parallel legato-detector
     *  family.  Updates every cell entry's legato detector config and the
     *  active-legato-detector pick, re-runs analysis on the currently
     *  displayed Legato cell, and repaints.  Empty @a activeDetector
     *  leaves the existing pick alone (Auto on the Analyze combo). */
    void setLegatoDetectorParams (const measure::LegatoOnsetDetectorConfig& cfg,
                                     const std::string& activeDetector);

    /** Same as @ref setDetectorParams but for the parallel sustain-detector
     *  family.  Updates every cell entry's sustain detector config and the
     *  active-sustain-detector pick, re-runs analysis on the currently
     *  displayed Sustain cell, and repaints.  Empty @a activeDetector
     *  leaves the existing pick alone (Auto on the Analyze combo). */
    void setSustainDetectorParams (const measure::SustainOnsetDetectorConfig& cfg,
                                      const std::string& activeDetector);

private:
    void updateTitleWithDetector (const juce::String& detectorLabel);

    juce::String          baseTitle;
    std::function<void()> onCloseRequested;
    /** Forward declaration of the inspector view class lives in the .cpp;
     *  the window holds a type-erased handle to avoid leaking the
     *  juce_audio_devices/juce_audio_formats dependencies through this
     *  header.  Set in the constructor and unused after the window is
     *  closed. */
    void* viewHandle { nullptr };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CellInspectorWindow)
};

}  // namespace vstdelayest::ui::widgets
