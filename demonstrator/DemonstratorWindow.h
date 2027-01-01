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

#include <atomic>
#include <deque>
#include <memory>
#include <optional>
#include <random>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "DemonstratorModel.h"
#include "Mode2Renderer.h"
#include "analysis/CellAnalysis.h"
#include "hosting/PreviewAudioPlayer.h"
#include "ui/widgets/CellInspectorWindow.h"

namespace vstdelayest::demonstrator
{

/** Lightweight stereo waveform + beat-grid visualizer for Mode 2 scale clips. */
class ScaleOverviewPlot final : public juce::Component
{
public:
    void setClip (const RenderedScaleClip* clip);
    void setPlayheadSample (int sampleIndex);
    void paint (juce::Graphics& g) override;

private:
    const RenderedScaleClip* activeClip     { nullptr };
    int                      playheadSample { 0 };
};

/** Main GUI content component for VstDelayDemonstrator. */
class DemonstratorMainComponent final : public juce::Component,
                                        private juce::AudioIODeviceCallback,
                                        private juce::Timer
{
public:
    DemonstratorMainComponent (DemonstratorConfig config,
                                 DemonstratorCatalog catalog);
    ~DemonstratorMainComponent() override;

    void paint (juce::Graphics& g) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress& key) override;

private:
    enum class MonitorMode { Overlay, ClickLeftInstRight, ClickRightInstLeft };

    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                           int                 numInputChannels,
                                           float* const*       outputChannelData,
                                           int                 numOutputChannels,
                                           int                 numSamples,
                                           const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

    // Timer (30 Hz playhead & repeat/auto-advance tracking)
    void timerCallback() override;

    // Playback & navigation
    void startNextTuple();
    void presentTuple (const DemoTuple& tuple, std::optional<std::size_t> mode2CacheIndex = std::nullopt);
    void prepareMode1Playback (DemoTuple& tuple);
    void rebuildMode1AudioAndPlay (bool resetRepeatCounter);
    void prepareMode2BatchIfNeeded();
    void rebuildMode2AudioAndPlay (bool resetRepeatCounter);

    void goBack();
    void goForwardOrNext();
    void togglePlayPause();
    void toggleRepeatInfinite();
    void toggleVerdict (TimingVerdict clicked);
    void openFlagDialog();
    void updateHeaderAndButtons();

    // Configuration & catalog
    DemonstratorConfig  config;
    DemonstratorCatalog catalog;
    std::mt19937_64     rng;
    DemoHistory         history;

    // Audio output
    juce::AudioDeviceManager    audioDeviceManager;
    hosting::PreviewAudioPlayer previewPlayer;
    juce::AudioFormatManager    formatManager;
    double                      deviceSampleRate { 48000.0 };

    // Mode 1 state
    analysis::CellAnalysis currentCellAnalysis;
    double                 mode1LoopStartSec  { 0.0 };
    double                 mode1LoopEndSec    { 1.0 };
    double                 mode1LeadInSec     { 0.0 };
    double                 mode1ClipLenSec    { 0.0 };
    Mode1ClickSource       mode1ClickSource   { Mode1ClickSource::CellDetectedOnset };

    // Mode 2 batch cache (keeps up to 11 past + current batch clips so Back works instantly)
    std::deque<RenderedScaleClip> mode2Queue;
    std::deque<RenderedScaleClip> mode2HistoryClips;
    std::size_t                   mode2HistoryCursor { 0 };
    const RenderedScaleClip*      activeMode2Clip    { nullptr };
    std::atomic<bool>             mode2Rendering     { false };
    std::atomic<bool>             mode2CancelFlag    { false };

    // Playback repeat & state tracking
    bool        isPaused          { false };
    bool        repeatInfinite    { false };
    int         completedRepeats  { 0 };
    double      lastObservedPosSec { 0.0 };
    MonitorMode monitorMode       { MonitorMode::Overlay };
    juce::String statusBanner;

    // UI widgets
    juce::Label titleLabel;
    juce::Label roleBadgeLabel;
    juce::Label paramsLabel;
    juce::Label timingLabel;
    juce::Label statusLabel;

    ui::widgets::EmbeddedCellPlot cellPlot;
    ScaleOverviewPlot             scalePlot;

    // Mode-specific controls
    juce::TextButton clickSourceButton  { "Click: Cell Onset" };
    juce::ComboBox   monitorBox;

    // Transport & review controls
    juce::TextButton prevButton         { "Prev" };
    juce::TextButton playPauseButton    { "Pause" };
    juce::TextButton nextButton         { "Next" };
    juce::TextButton repeatInfButton    { "Repeat Inf" };
    juce::TextButton earlyButton        { "1 Early" };
    juce::TextButton okButton           { "2 Good" };
    juce::TextButton lateButton         { "3 Late" };
    juce::TextButton flagButton         { "Flag for Review" };

    // Progress overlay for Mode 2 batch rendering
    double           renderProgress { 0.0 };
    juce::ProgressBar progressBar { renderProgress };
    juce::Label      progressLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DemonstratorMainComponent)
};

class DemonstratorWindow final : public juce::DocumentWindow
{
public:
    DemonstratorWindow (DemonstratorConfig config, DemonstratorCatalog catalog);
    void closeButtonPressed() override;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DemonstratorWindow)
};

}  // namespace vstdelayest::demonstrator
