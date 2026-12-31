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

#include "../../analysis/CellAnalysis.h"
#include "../../hosting/PreviewAudioPlayer.h"
#include "../../measure/LegatoOnsetDetector.h"
#include "../../measure/OnsetDetector.h"
#include "../../measure/SustainOnsetDetector.h"
#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::widgets
{

using CellInspectorEntry = analysis::CellAnalysisInput;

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
                          hosting::PreviewAudioPlayer*       previewPlayer = nullptr,
                          juce::File                         projectRoot   = {});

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

/** Embeddable 3-lane Cell Viewer plot (waveform + YIN pitch + active detector
 *  trace + onset markers + loop shading + playhead) for reuse outside
 *  CellInspectorWindow (e.g. VstDelayDemonstrator Mode 1). */
class EmbeddedCellPlot final : public juce::Component
{
public:
    EmbeddedCellPlot();
    ~EmbeddedCellPlot() override;

    void setAnalysis (const analysis::CellAnalysis* an);
    void setPlayheadSec (double sec);
    void setLoopRegion (double startSec, double endSec);
    void setReferenceMarker (std::optional<double> timeSec, juce::String label = {});
    void resetZoom();

    [[nodiscard]] double leadInSeconds() const noexcept;
    [[nodiscard]] std::optional<std::pair<double, double>> getLoopRegion() const;

    void resized() override;

private:
    std::unique_ptr<juce::Component> plotComp;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EmbeddedCellPlot)
};

}  // namespace vstdelayest::ui::widgets
