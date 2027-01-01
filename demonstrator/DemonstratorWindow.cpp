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
#include "DemonstratorWindow.h"

#include <algorithm>
#include <cmath>

#include "app/Theme.h"
#include "app/Utf8.h"

namespace vstdelayest::demonstrator
{

namespace
{

constexpr double kTwoPi = 6.2831853071795864769;

/** Render a crisp 12 ms 1800 Hz sine-burst click at @a samplePos into @a dst. */
void addClickAt (juce::AudioBuffer<float>& dst,
                 int                       samplePos,
                 double                    sampleRate,
                 float                     gain,
                 bool                      leftCh,
                 bool                      rightCh)
{
    const int clickLen = static_cast<int> (std::round (0.012 * sampleRate));
    const int total    = dst.getNumSamples();
    for (int i = 0; i < clickLen; ++i)
    {
        const int idx = samplePos + i;
        if (idx < 0 || idx >= total)
            continue;
        const double t   = static_cast<double> (i) / sampleRate;
        const float  env = std::exp (-static_cast<float> (i) / static_cast<float> (clickLen) * 5.0f);
        const float  s   = gain * env * static_cast<float> (std::sin (kTwoPi * 1800.0 * t));
        if (leftCh && dst.getNumChannels() > 0)
            dst.addSample (0, idx, s);
        if (rightCh && dst.getNumChannels() > 1)
            dst.addSample (1, idx, s);
    }
}

juce::String midiNoteLabel (int midi)
{
    static constexpr const char* kNames[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const int c = std::clamp (midi, 0, 127);
    return juce::String (kNames[c % 12]) + juce::String ((c / 12) - 1)
           + " (" + juce::String (c) + ")";
}

/** Extract the active detector's onset time (in seconds from WAV start) from CellAnalysis. */
std::optional<double> extractActiveCellOnsetSec (const analysis::CellAnalysis& an)
{
    if (an.isLegato)
    {
        if (const auto it = an.legatoOnsetByDetectorSec.find (an.activeLegatoOnsetDetector);
            it != an.legatoOnsetByDetectorSec.end())
            return it->second;
        if (! an.legatoOnsetByDetectorSec.empty())
            return an.legatoOnsetByDetectorSec.begin()->second;
        return std::nullopt;
    }
    if (an.isSustain || an.isLegatoAttack)
    {
        if (const auto it = an.sustainOnsetByDetectorSec.find (an.activeSustainOnsetDetector);
            it != an.sustainOnsetByDetectorSec.end())
            return it->second;
        if (! an.sustainOnsetByDetectorSec.empty())
            return an.sustainOnsetByDetectorSec.begin()->second;
        return std::nullopt;
    }
    if (const auto it = an.onsetByDetectorSec.find (an.activeOnsetDetector);
        it != an.onsetByDetectorSec.end())
        return it->second;
    if (! an.onsetByDetectorSec.empty())
        return an.onsetByDetectorSec.begin()->second;
    return std::nullopt;
}

}  // namespace

// ── ScaleOverviewPlot ───────────────────────────────────────────────────────

void ScaleOverviewPlot::setClip (const RenderedScaleClip* clip)
{
    activeClip     = clip;
    playheadSample = 0;
    repaint();
}

void ScaleOverviewPlot::setPlayheadSample (int sampleIndex)
{
    playheadSample = sampleIndex;
    repaint();
}

void ScaleOverviewPlot::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour (theme::surface());
    g.fillRoundedRectangle (bounds, 6.0f);
    g.setColour (theme::border());
    g.drawRoundedRectangle (bounds.reduced (0.5f), 6.0f, 1.0f);

    if (activeClip == nullptr || ! activeClip->ok || activeClip->instrumentAudio.getNumSamples() <= 0)
    {
        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (14.0f));
        const juce::String msg = (activeClip != nullptr && ! activeClip->errorMessage.empty())
                                     ? ("Render failed: " + juce::String (activeClip->errorMessage))
                                     : "Preparing scale audio...";
        g.drawText (msg, getLocalBounds().reduced (16), juce::Justification::centred);
        return;
    }

    const auto area   = getLocalBounds().reduced (14, 24);
    const int  total  = activeClip->instrumentAudio.getNumSamples();
    const float midY  = static_cast<float> (area.getCentreY());
    const float halfH = static_cast<float> (area.getHeight()) * 0.44f;

    // Count-in shading
    if (activeClip->countInSamples > 0)
    {
        const float ciX = static_cast<float> (area.getX())
                          + (static_cast<float> (activeClip->countInSamples) / static_cast<float> (total))
                                * static_cast<float> (area.getWidth());
        g.setColour (theme::accent().withAlpha (0.07f));
        g.fillRect (static_cast<float> (area.getX()), static_cast<float> (area.getY()),
                    ciX - static_cast<float> (area.getX()), static_cast<float> (area.getHeight()));
        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (11.0f));
        g.drawText ("Count-in (4 beats)", area.getX() + 6, area.getY() - 18, 140, 16,
                    juce::Justification::centredLeft);
    }

    // Beat & bar grid lines (including exact right-edge end-of-phrase bar line)
    const double spb = (60.0 / std::max (30.0, activeClip->bpm)) * activeClip->sampleRate;
    const int numBeats = static_cast<int> (std::llround (static_cast<double> (total) / spb));
    g.setFont (juce::FontOptions (11.0f));
    for (int b = 0; b <= numBeats; ++b)
    {
        const float frac = std::min (1.0f, static_cast<float> ((b * spb) / static_cast<double> (total)));
        const int x = (b == numBeats)
                          ? (area.getRight() - 1)
                          : (area.getX() + static_cast<int> (std::round (frac * static_cast<float> (area.getWidth()))));
        const bool isBar = (b % 4 == 0) || (b == numBeats);
        g.setColour (isBar ? theme::border().brighter (0.45f) : theme::border().withAlpha (0.45f));
        g.drawVerticalLine (x, static_cast<float> (area.getY()), static_cast<float> (area.getBottom()));

        if (isBar && b >= 4)
        {
            g.setColour (theme::textDim());
            if (b == numBeats)
                g.drawText ("End", x - 34, area.getY() - 18, 34, 16, juce::Justification::centredRight);
            else
                g.drawText ("Bar " + juce::String ((b - 4) / 4 + 1),
                            x + 4, area.getY() - 18, 60, 16, juce::Justification::centredLeft);
        }
    }

    // Waveform peaks (mono sum)
    const int w = std::max (1, area.getWidth());
    const float* l = activeClip->instrumentAudio.getReadPointer (0);
    const float* r = (activeClip->instrumentAudio.getNumChannels() > 1)
                         ? activeClip->instrumentAudio.getReadPointer (1)
                         : l;
    float globalPeak = 1e-4f;
    for (int i = 0; i < total; i += 8)
        globalPeak = std::max (globalPeak, 0.5f * (std::abs (l[i]) + std::abs (r[i])));
    const float invPeak = 1.0f / globalPeak;

    g.setColour (theme::accent().withAlpha (0.85f));
    for (int px = 0; px < w; ++px)
    {
        const int s0 = static_cast<int> ((static_cast<std::int64_t> (px) * total) / w);
        const int s1 = std::min (total, static_cast<int> ((static_cast<std::int64_t> (px + 1) * total) / w));
        float pk = 0.0f;
        for (int s = s0; s < s1; s += std::max (1, (s1 - s0) / 32))
            pk = std::max (pk, 0.5f * (std::abs (l[s]) + std::abs (r[s])));
        const float h = std::min (1.0f, pk * invPeak) * halfH;
        g.drawVerticalLine (area.getX() + px, midY - h, midY + h);
    }

    // Piano-roll overlay of played MIDI notes (above waveform, below playhead)
    if (! activeClip->midiNotes.empty())
    {
        int minPitch = 127;
        int maxPitch = 0;
        for (const auto& note : activeClip->midiNotes)
        {
            minPitch = std::min (minPitch, note.midiNote);
            maxPitch = std::max (maxPitch, note.midiNote);
        }
        const int pitchSpan = std::max (1, maxPitch - minPitch);
        const float padY    = static_cast<float> (area.getHeight()) * 0.12f;
        const float rollTop = static_cast<float> (area.getY()) + padY;
        const float rollH   = std::max (16.0f, static_cast<float> (area.getHeight()) - 2.0f * padY);
        const float barH    = std::clamp ((rollH / static_cast<float> (pitchSpan + 2)) * 0.85f, 6.0f, 14.0f);
        const float usableH = std::max (0.0f, rollH - barH);

        const auto noteFill   = juce::Colour (0xffff8a4c).withAlpha (0.38f);
        const auto noteBorder = juce::Colour (0xffffa870).withAlpha (0.85f);

        for (const auto& note : activeClip->midiNotes)
        {
            const float x0 = static_cast<float> (area.getX())
                             + (static_cast<float> (std::clamp (note.startSample, 0, total)) / static_cast<float> (total))
                                   * static_cast<float> (area.getWidth());
            const float x1 = static_cast<float> (area.getX())
                             + (static_cast<float> (std::clamp (note.endSample, 0, total)) / static_cast<float> (total))
                                   * static_cast<float> (area.getWidth());
            const float barW = std::max (2.0f, x1 - x0);
            const float pitchNorm = (maxPitch == minPitch)
                                        ? 0.5f
                                        : static_cast<float> (note.midiNote - minPitch) / static_cast<float> (pitchSpan);
            const float y = rollTop + (1.0f - pitchNorm) * usableH;

            const juce::Rectangle<float> rect (x0, y, barW, barH);
            g.setColour (noteFill);
            g.fillRoundedRectangle (rect, 2.5f);
            g.setColour (noteBorder);
            g.drawRoundedRectangle (rect, 2.5f, 1.0f);
        }
    }

    // Playhead
    if (playheadSample >= 0 && playheadSample <= total)
    {
        const float px = static_cast<float> (area.getX())
                         + (static_cast<float> (playheadSample) / static_cast<float> (total))
                               * static_cast<float> (area.getWidth());
        g.setColour (juce::Colours::yellow);
        g.drawLine (px, static_cast<float> (area.getY()),
                    px, static_cast<float> (area.getBottom()), 2.0f);
    }
}

// ── DemonstratorMainComponent ───────────────────────────────────────────────

DemonstratorMainComponent::DemonstratorMainComponent (DemonstratorConfig cfg,
                                                      DemonstratorCatalog cat)
    : config (std::move (cfg)),
      catalog (std::move (cat)),
      mode1ClickSource (config.clickSrc)
{
    if (config.seed != 0)
        rng.seed (config.seed);
    else
    {
        std::random_device rd;
        rng.seed ((static_cast<std::uint64_t> (rd()) << 32) ^ static_cast<std::uint64_t> (rd()));
    }

    formatManager.registerBasicFormats();

    // Open default stereo audio output
    audioDeviceManager.initialiseWithDefaultDevices (0, 2);
    audioDeviceManager.addAudioCallback (this);

    setWantsKeyboardFocus (true);

    // Header labels
    titleLabel.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    titleLabel.setColour (juce::Label::textColourId, theme::text());
    addAndMakeVisible (titleLabel);

    roleBadgeLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    roleBadgeLabel.setJustificationType (juce::Justification::centred);
    roleBadgeLabel.setColour (juce::Label::textColourId, theme::bg());
    roleBadgeLabel.setColour (juce::Label::backgroundColourId, theme::accent());
    addAndMakeVisible (roleBadgeLabel);

    paramsLabel.setFont (juce::FontOptions (14.0f));
    paramsLabel.setColour (juce::Label::textColourId, theme::text());
    addAndMakeVisible (paramsLabel);

    timingLabel.setFont (juce::FontOptions (13.5f));
    timingLabel.setColour (juce::Label::textColourId, theme::accent());
    addAndMakeVisible (timingLabel);

    statusLabel.setFont (juce::FontOptions (12.5f));
    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (statusLabel);

    // Plots
    addChildComponent (cellPlot);
    addChildComponent (scalePlot);
    cellPlot.setVisible (config.mode == DemoMode::CellViewer);
    scalePlot.setVisible (config.mode == DemoMode::ScaleAudition);

    // Mode 1 click toggle
    clickSourceButton.setWantsKeyboardFocus (false);
    clickSourceButton.onClick = [this]
    {
        mode1ClickSource = (mode1ClickSource == Mode1ClickSource::CellDetectedOnset)
                               ? Mode1ClickSource::AggregatedRecommended
                               : Mode1ClickSource::CellDetectedOnset;
        if (config.mode == DemoMode::CellViewer && ! history.empty())
            rebuildMode1AudioAndPlay (false);
        updateHeaderAndButtons();
    };
    addChildComponent (clickSourceButton);
    clickSourceButton.setVisible (config.mode == DemoMode::CellViewer);

    // Monitor mode combo
    monitorBox.addItem ("Monitor: Overlay", 1);
    monitorBox.addItem ("Monitor: Click L / Inst R", 2);
    monitorBox.addItem ("Monitor: Click R / Inst L", 3);
    monitorBox.setSelectedId (1, juce::dontSendNotification);
    monitorBox.setWantsKeyboardFocus (false);
    monitorBox.onChange = [this]
    {
        const int id = monitorBox.getSelectedId();
        monitorMode = (id == 2) ? MonitorMode::ClickLeftInstRight
                    : (id == 3) ? MonitorMode::ClickRightInstLeft
                                : MonitorMode::Overlay;
        if (! history.empty())
        {
            if (config.mode == DemoMode::CellViewer)
                rebuildMode1AudioAndPlay (false);
            else
                rebuildMode2AudioAndPlay (false);
        }
    };
    addAndMakeVisible (monitorBox);

    // Transport buttons
    prevButton.setButtonText (app::utf8 (u8"\u25C0 Prev"));
    nextButton.setButtonText (app::utf8 (u8"Next \u25B6"));
    repeatInfButton.setButtonText (app::utf8 (u8"Repeat \u221E"));
    flagButton.setButtonText (app::utf8 (u8"\u2691 Flag for Review"));
    flagButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff8a3b2a));

    for (auto* b : { &prevButton, &playPauseButton, &nextButton, &repeatInfButton,
                     &earlyButton, &okButton, &lateButton, &flagButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (*b);
    }

    prevButton.onClick      = [this] { goBack(); };
    playPauseButton.onClick = [this] { togglePlayPause(); };
    nextButton.onClick      = [this] { goForwardOrNext(); };
    repeatInfButton.onClick = [this] { toggleRepeatInfinite(); };
    earlyButton.onClick     = [this] { toggleVerdict (TimingVerdict::Early); };
    okButton.onClick        = [this] { toggleVerdict (TimingVerdict::Ok); };
    lateButton.onClick      = [this] { toggleVerdict (TimingVerdict::Late); };
    flagButton.onClick      = [this] { openFlagDialog(); };

    // Progress bar for Mode 2 rendering
    progressBar.setPercentageDisplay (true);
    progressLabel.setFont (juce::FontOptions (13.0f));
    progressLabel.setColour (juce::Label::textColourId, theme::text());
    progressLabel.setJustificationType (juce::Justification::centred);
    addChildComponent (progressBar);
    addChildComponent (progressLabel);

    startTimerHz (30);

    // Kick off first tuple asynchronously once the window is on screen
    juce::Component::SafePointer<DemonstratorMainComponent> safeThis (this);
    juce::MessageManager::callAsync ([safeThis]
    {
        if (safeThis != nullptr)
            safeThis->startNextTuple();
    });
}

DemonstratorMainComponent::~DemonstratorMainComponent()
{
    mode2CancelFlag.store (true, std::memory_order_release);
    stopTimer();
    previewPlayer.stop (this);
    audioDeviceManager.removeAudioCallback (this);
    audioDeviceManager.closeAudioDevice();
}

void DemonstratorMainComponent::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    if (device != nullptr)
    {
        deviceSampleRate = device->getCurrentSampleRate();
        previewPlayer.prepareToPlay (deviceSampleRate, device->getCurrentBufferSizeSamples());
    }
}

void DemonstratorMainComponent::audioDeviceStopped()
{
    previewPlayer.releaseResources();
}

void DemonstratorMainComponent::audioDeviceIOCallbackWithContext (
    const float* const*, int,
    float* const* outputChannelData, int numOutputChannels,
    int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    if (numOutputChannels <= 0 || numSamples <= 0)
        return;

    juce::AudioBuffer<float> out (outputChannelData, numOutputChannels, numSamples);
    out.clear();
    previewPlayer.processBlock (out);
}

void DemonstratorMainComponent::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());

    // Subtle header panel
    auto header = getLocalBounds().reduced (12, 10).removeFromTop (96);
    g.setColour (theme::surface());
    g.fillRoundedRectangle (header.toFloat(), 6.0f);
    g.setColour (theme::border());
    g.drawRoundedRectangle (header.toFloat().reduced (0.5f), 6.0f, 1.0f);
}

void DemonstratorMainComponent::resized()
{
    auto area = getLocalBounds().reduced (12, 10);

    // Header (96 px)
    auto header = area.removeFromTop (96).reduced (14, 10);
    auto row1   = header.removeFromTop (28);
    roleBadgeLabel.setBounds (row1.removeFromRight (140).reduced (0, 2));
    row1.removeFromRight (10);
    titleLabel.setBounds (row1);

    header.removeFromTop (4);
    auto row2 = header.removeFromTop (22);
    paramsLabel.setBounds (row2);

    header.removeFromTop (4);
    auto row3 = header.removeFromTop (22);
    statusLabel.setBounds (row3.removeFromRight (280));
    timingLabel.setBounds (row3);

    area.removeFromTop (10);

    // Bottom transport bar (44 px)
    auto bottom = area.removeFromBottom (44);
    area.removeFromBottom (8);

    // Mode-specific controls bar (34 px)
    auto controls = area.removeFromBottom (34);
    area.removeFromBottom (8);

    // Main visualization area
    cellPlot.setBounds (area);
    scalePlot.setBounds (area);

    // Progress overlay centred in main area
    auto progBox = area.withSizeKeepingCentre (std::min (560, area.getWidth() - 40), 64);
    progressLabel.setBounds (progBox.removeFromTop (26));
    progBox.removeFromTop (8);
    progressBar.setBounds (progBox.removeFromTop (22));

    // Controls bar
    monitorBox.setBounds (controls.removeFromLeft (200).reduced (0, 3));
    controls.removeFromLeft (10);
    if (config.mode == DemoMode::CellViewer)
        clickSourceButton.setBounds (controls.removeFromLeft (220).reduced (0, 3));

    // Bottom transport bar
    prevButton.setBounds (bottom.removeFromLeft (100).reduced (0, 4));
    bottom.removeFromLeft (8);
    playPauseButton.setBounds (bottom.removeFromLeft (110).reduced (0, 4));
    bottom.removeFromLeft (8);
    nextButton.setBounds (bottom.removeFromLeft (100).reduced (0, 4));
    bottom.removeFromLeft (16);
    repeatInfButton.setBounds (bottom.removeFromLeft (125).reduced (0, 4));

    flagButton.setBounds (bottom.removeFromRight (160).reduced (0, 4));
    bottom.removeFromRight (12);
    lateButton.setBounds (bottom.removeFromRight (84).reduced (0, 4));
    bottom.removeFromRight (6);
    okButton.setBounds (bottom.removeFromRight (84).reduced (0, 4));
    bottom.removeFromRight (6);
    earlyButton.setBounds (bottom.removeFromRight (84).reduced (0, 4));
}

bool DemonstratorMainComponent::keyPressed (const juce::KeyPress& key)
{
    if (mode2Rendering.load (std::memory_order_acquire))
        return false;

    if (key == juce::KeyPress::spaceKey)
    {
        togglePlayPause();
        return true;
    }
    if (key == juce::KeyPress::leftKey)
    {
        goBack();
        return true;
    }
    if (key == juce::KeyPress::rightKey)
    {
        goForwardOrNext();
        return true;
    }
    const auto ch = juce::CharacterFunctions::toLowerCase (key.getTextCharacter());
    if (ch == '1' || key == juce::KeyPress::numberPad1)
    {
        toggleVerdict (TimingVerdict::Early);
        return true;
    }
    if (ch == '2' || key == juce::KeyPress::numberPad2)
    {
        toggleVerdict (TimingVerdict::Ok);
        return true;
    }
    if (ch == '3' || key == juce::KeyPress::numberPad3)
    {
        toggleVerdict (TimingVerdict::Late);
        return true;
    }
    if (ch == 'r')
    {
        toggleRepeatInfinite();
        return true;
    }
    if (ch == 'f')
    {
        openFlagDialog();
        return true;
    }
    return false;
}

void DemonstratorMainComponent::startNextTuple()
{
    if (catalog.empty())
    {
        statusBanner = "No measured instruments found in the provided directories.";
        updateHeaderAndButtons();
        return;
    }

    if (config.mode == DemoMode::CellViewer)
    {
        auto tuple = catalog.sampleRandom (rng, config.bpm);
        history.push (std::move (tuple));
        presentTuple (history.current());
        return;
    }

    // Mode 2: ensure batch is rendered
    prepareMode2BatchIfNeeded();
    if (mode2Queue.empty())
        return;

    auto clip = std::move (mode2Queue.front());
    mode2Queue.pop_front();

    // Trim forward branch if user had stepped back
    if (! mode2HistoryClips.empty() && mode2HistoryCursor + 1 < mode2HistoryClips.size())
    {
        mode2HistoryClips.erase (
            mode2HistoryClips.begin() + static_cast<std::ptrdiff_t> (mode2HistoryCursor + 1),
            mode2HistoryClips.end());
    }
    mode2HistoryClips.push_back (std::move (clip));
    while (mode2HistoryClips.size() > DemoHistory::kMaxBackSteps + 1)
        mode2HistoryClips.pop_front();
    mode2HistoryCursor = mode2HistoryClips.size() - 1;

    history.push (mode2HistoryClips[mode2HistoryCursor].tuple);
    presentTuple (history.current(), mode2HistoryCursor);
}

void DemonstratorMainComponent::presentTuple (const DemoTuple&           /*tuple*/,
                                              std::optional<std::size_t> mode2CacheIndex)
{
    completedRepeats   = 0;
    lastObservedPosSec = 0.0;
    isPaused           = false;

    if (config.mode == DemoMode::CellViewer)
    {
        prepareMode1Playback (history.current());
        rebuildMode1AudioAndPlay (true);
    }
    else
    {
        if (mode2CacheIndex.has_value() && *mode2CacheIndex < mode2HistoryClips.size())
            activeMode2Clip = &mode2HistoryClips[*mode2CacheIndex];
        else
            activeMode2Clip = nullptr;
        scalePlot.setClip (activeMode2Clip);
        rebuildMode2AudioAndPlay (true);
    }

    updateHeaderAndButtons();
}

void DemonstratorMainComponent::prepareMode1Playback (DemoTuple& tuple)
{
    analysis::CellAnalysisInput input;
    input.wavFile                    = tuple.wavFile;
    input.featuresFile               = tuple.featuresFile;
    input.label                      = juce::String::fromUTF8 (tuple.library.c_str())
                                           + app::utf8 (u8" \u2014 ")
                                           + juce::String::fromUTF8 (tuple.instrument.c_str())
                                           + " :: "
                                           + juce::String::fromUTF8 (tuple.articulation.name.c_str());
    input.type                       = tuple.articulation.type;
    input.destinationNote            = tuple.pitch;
    input.startNote                  = tuple.startPitch;
    input.holdFirstMs                = tuple.articulation.legato.has_value()
                                           ? tuple.articulation.legato->holdFirstMs
                                           : 1000;
    if (tuple.startPitch.has_value())
        input.direction              = tuple.directionUp ? "up" : "down";
    input.activeOnsetDetector        = (tuple.articulation.shortOnset.has_value()
                                        && ! tuple.articulation.shortOnset->kind.empty())
                                           ? tuple.articulation.shortOnset->kind
                                           : std::string (schemas::kDefaultShortOnsetDetector);
    input.activeLegatoOnsetDetector  = (tuple.articulation.legatoOnset.has_value()
                                        && ! tuple.articulation.legatoOnset->kind.empty())
                                           ? tuple.articulation.legatoOnset->kind
                                           : std::string (schemas::kDefaultLegatoOnsetDetector);
    input.activeSustainOnsetDetector = (tuple.articulation.sustainOnset.has_value()
                                        && ! tuple.articulation.sustainOnset->kind.empty())
                                           ? tuple.articulation.sustainOnset->kind
                                           : std::string (schemas::kDefaultSustainOnsetDetector);
    input.inspectLegatoAttack        = (tuple.role == DemoRole::LegatoAttack);
    input.soundingOffsetSemitones    = tuple.articulation.soundingOffsetSemitones;

    currentCellAnalysis = analysis::loadAndAnalyseCell (input, formatManager);

    const double anchorSec = currentCellAnalysis.isLegato
                                 ? currentCellAnalysis.note2OnSec
                                 : currentCellAnalysis.note1OnSec;

    if (const auto onsetSec = extractActiveCellOnsetSec (currentCellAnalysis); onsetSec.has_value())
        tuple.cellDetectedDelayMs = (*onsetSec - anchorSec) * 1000.0;
    else
        tuple.cellDetectedDelayMs = std::nullopt;

    cellPlot.setAnalysis (&currentCellAnalysis);

    // Draw cyan dashed marker at the layer-aware aggregated recommended onset
    const double aggSec = anchorSec + tuple.aggregatedDelayMs * 0.001;
    cellPlot.setReferenceMarker (
        aggSec,
        juce::String::formatted ("agg %+.1f ms (%s)",
                                 tuple.aggregatedDelayMs,
                                 tuple.layerLabel.c_str()));

    mode1LeadInSec = cellPlot.leadInSeconds();
    const double totalAudioSec = (currentCellAnalysis.sampleRate > 0)
                                     ? static_cast<double> (currentCellAnalysis.audio.getNumSamples())
                                           / static_cast<double> (currentCellAnalysis.sampleRate)
                                     : 1.0;

    // Guarantee the loop region covers at least 500 ms past both the cell's
    // detected onset and the aggregated recommended onset so slow swells/attacks
    // are always fully audible.
    double requiredEndSec = aggSec + 0.5;
    if (const auto onsetSec = extractActiveCellOnsetSec (currentCellAnalysis); onsetSec.has_value())
        requiredEndSec = std::max (requiredEndSec, *onsetSec + 0.5);
    requiredEndSec = std::min (totalAudioSec, requiredEndSec);

    if (const auto lr = cellPlot.getLoopRegion(); lr.has_value())
    {
        mode1LoopStartSec = lr->first;
        mode1LoopEndSec   = std::max (lr->second, requiredEndSec);
    }
    else
    {
        mode1LoopStartSec = -mode1LeadInSec;
        mode1LoopEndSec   = std::min (totalAudioSec, std::max (1.5, requiredEndSec));
    }
    cellPlot.setLoopRegion (mode1LoopStartSec, mode1LoopEndSec);
}

void DemonstratorMainComponent::rebuildMode1AudioAndPlay (bool resetRepeatCounter)
{
    if (resetRepeatCounter)
        completedRepeats = 0;

    if (currentCellAnalysis.audio.getNumSamples() <= 0 || currentCellAnalysis.sampleRate <= 0)
    {
        previewPlayer.stop (this);
        return;
    }

    const double sr        = static_cast<double> (currentCellAnalysis.sampleRate);
    const int    leadSamps = static_cast<int> (std::llround (mode1LeadInSec * sr));
    const int    srcSamps  = currentCellAnalysis.audio.getNumSamples();
    const int    total     = leadSamps + srcSamps;

    juce::AudioBuffer<float> mix (2, total);
    mix.clear();

    const bool instL  = (monitorMode != MonitorMode::ClickLeftInstRight);
    const bool instR  = (monitorMode != MonitorMode::ClickRightInstLeft);
    const bool clickL = (monitorMode != MonitorMode::ClickRightInstLeft);
    const bool clickR = (monitorMode != MonitorMode::ClickLeftInstRight);

    const int srcCh = currentCellAnalysis.audio.getNumChannels();
    if (instL && srcCh > 0)
        mix.copyFrom (0, leadSamps, currentCellAnalysis.audio, 0, 0, srcSamps);
    if (instR && srcCh > 0)
        mix.copyFrom (1, leadSamps, currentCellAnalysis.audio, (srcCh > 1) ? 1 : 0, 0, srcSamps);

    // Determine click time in seconds relative to WAV start
    const double anchorSec = currentCellAnalysis.isLegato
                                 ? currentCellAnalysis.note2OnSec
                                 : currentCellAnalysis.note1OnSec;
    std::optional<double> clickSec;
    if (mode1ClickSource == Mode1ClickSource::CellDetectedOnset)
        clickSec = extractActiveCellOnsetSec (currentCellAnalysis);
    else if (! history.empty())
        clickSec = anchorSec + history.current().aggregatedDelayMs * 0.001;

    if (clickSec.has_value())
    {
        const int clickSample = leadSamps + static_cast<int> (std::llround (*clickSec * sr));
        addClickAt (mix, clickSample, sr, 0.55f, clickL, clickR);
    }

    const double loopStartBuf = std::max (0.0, mode1LoopStartSec + mode1LeadInSec);
    const double loopEndBuf   = std::clamp (mode1LoopEndSec + mode1LeadInSec,
                                            loopStartBuf + 0.05,
                                            static_cast<double> (total) / sr);
    mode1ClipLenSec = loopEndBuf - loopStartBuf;

    hosting::PreviewAudioPlayer::PlayOptions opts;
    opts.sampleRate       = sr;
    opts.startSeconds     = loopStartBuf;
    opts.loop             = true;
    opts.loopStartSeconds = loopStartBuf;
    opts.loopEndSeconds   = loopEndBuf;

    lastObservedPosSec = loopStartBuf;
    if (! isPaused)
        previewPlayer.playBuffer (this, mix, opts);
}

void DemonstratorMainComponent::prepareMode2BatchIfNeeded()
{
    if (! mode2Queue.empty() || mode2Rendering.load (std::memory_order_acquire))
        return;

    previewPlayer.stop (this);
    mode2Rendering.store (true, std::memory_order_release);
    mode2CancelFlag.store (false, std::memory_order_release);

    renderProgress = 0.0;
    progressLabel.setText ("Preparing Mode 2 batch...", juce::dontSendNotification);
    progressBar.setVisible (true);
    progressLabel.setVisible (true);
    scalePlot.setVisible (false);
    repaint();

    const auto batchTuples = catalog.sampleBatch (rng, config.batchSize, config.bpm);
    const double sr = (deviceSampleRate > 0.0) ? deviceSampleRate : 48000.0;

    auto rendered = Mode2Renderer::renderBatch (
        batchTuples, config.bpm, sr, mode2CancelFlag,
        [this] (int done, int total, const std::string& text)
        {
            renderProgress = (total > 0) ? (static_cast<double> (done) / static_cast<double> (total)) : 1.0;
            progressLabel.setText (
                "Preparing batch (" + juce::String (done) + " / " + juce::String (total)
                    + "): " + juce::String::fromUTF8 (text.c_str()),
                juce::dontSendNotification);
            repaint();
        });

    for (auto& clip : rendered)
    {
        if (clip.ok)
            mode2Queue.push_back (std::move (clip));
    }

    progressBar.setVisible (false);
    progressLabel.setVisible (false);
    scalePlot.setVisible (true);
    mode2Rendering.store (false, std::memory_order_release);

    if (mode2Queue.empty())
        statusBanner = "Mode 2 batch produced 0 playable clips.";
}

void DemonstratorMainComponent::rebuildMode2AudioAndPlay (bool resetRepeatCounter)
{
    if (resetRepeatCounter)
        completedRepeats = 0;

    if (activeMode2Clip == nullptr || ! activeMode2Clip->ok
        || activeMode2Clip->instrumentAudio.getNumSamples() <= 0)
    {
        previewPlayer.stop (this);
        return;
    }

    const int    total = activeMode2Clip->instrumentAudio.getNumSamples();
    const double sr    = activeMode2Clip->sampleRate;

    juce::AudioBuffer<float> mix (2, total);
    mix.clear();

    const bool instL  = (monitorMode != MonitorMode::ClickLeftInstRight);
    const bool instR  = (monitorMode != MonitorMode::ClickRightInstLeft);
    const bool clickL = (monitorMode != MonitorMode::ClickRightInstLeft);
    const bool clickR = (monitorMode != MonitorMode::ClickLeftInstRight);

    // Mix instrument
    for (int ch = 0; ch < 2; ++ch)
    {
        if ((ch == 0 && ! instL) || (ch == 1 && ! instR))
            continue;
        mix.addFrom (ch, 0, activeMode2Clip->instrumentAudio, ch, 0, total, 1.0f);
    }

    // Mix click
    for (int ch = 0; ch < 2; ++ch)
    {
        if ((ch == 0 && ! clickL) || (ch == 1 && ! clickR))
            continue;
        mix.addFrom (ch, 0, activeMode2Clip->clickAudio, ch, 0, total, 1.0f);
    }

    const double loopStartSec = static_cast<double> (activeMode2Clip->countInSamples) / sr;
    const double loopEndSec   = static_cast<double> (total) / sr;

    hosting::PreviewAudioPlayer::PlayOptions opts;
    opts.sampleRate       = sr;
    opts.startSeconds     = resetRepeatCounter ? 0.0 : loopStartSec;
    opts.loop             = true;
    opts.loopStartSeconds = loopStartSec;
    opts.loopEndSeconds   = loopEndSec;

    lastObservedPosSec = opts.startSeconds;
    if (! isPaused)
        previewPlayer.playBuffer (this, mix, opts);
}

void DemonstratorMainComponent::timerCallback()
{
    if (mode2Rendering.load (std::memory_order_acquire) || isPaused || history.empty())
        return;

    if (! previewPlayer.isPlaying (this))
        return;

    const double posSec = previewPlayer.getPositionSeconds (this);

    if (config.mode == DemoMode::CellViewer)
    {
        cellPlot.setPlayheadSec (posSec - mode1LeadInSec);
    }
    else if (activeMode2Clip != nullptr)
    {
        scalePlot.setPlayheadSample (static_cast<int> (std::llround (posSec * activeMode2Clip->sampleRate)));
    }

    // Detect loop wrap-around (position jumped backwards by > 30 ms)
    if (posSec + 0.03 < lastObservedPosSec)
    {
        ++completedRepeats;
        if (! repeatInfinite && completedRepeats >= config.repeats)
        {
            goForwardOrNext();
            return;
        }
        updateHeaderAndButtons();
    }
    lastObservedPosSec = posSec;
}

void DemonstratorMainComponent::goBack()
{
    if (! history.canGoBack())
        return;
    const auto& prev = history.goBack();
    if (config.mode == DemoMode::ScaleAudition && mode2HistoryCursor > 0)
        --mode2HistoryCursor;
    presentTuple (prev, (config.mode == DemoMode::ScaleAudition)
                            ? std::optional<std::size_t> (mode2HistoryCursor)
                            : std::nullopt);
}

void DemonstratorMainComponent::goForwardOrNext()
{
    if (history.canGoForward())
    {
        const auto& nxt = history.goForward();
        if (config.mode == DemoMode::ScaleAudition
            && mode2HistoryCursor + 1 < mode2HistoryClips.size())
            ++mode2HistoryCursor;
        presentTuple (nxt, (config.mode == DemoMode::ScaleAudition)
                               ? std::optional<std::size_t> (mode2HistoryCursor)
                               : std::nullopt);
    }
    else
    {
        startNextTuple();
    }
}

void DemonstratorMainComponent::togglePlayPause()
{
    if (history.empty())
        return;

    isPaused = ! isPaused;
    if (isPaused)
    {
        previewPlayer.stop (this);
    }
    else
    {
        if (config.mode == DemoMode::CellViewer)
            rebuildMode1AudioAndPlay (false);
        else
            rebuildMode2AudioAndPlay (false);
    }
    updateHeaderAndButtons();
}

void DemonstratorMainComponent::toggleRepeatInfinite()
{
    repeatInfinite = ! repeatInfinite;
    updateHeaderAndButtons();
}

void DemonstratorMainComponent::toggleVerdict (TimingVerdict clicked)
{
    if (history.empty())
        return;

    auto& cur = history.current();
    const TimingVerdict next = (cur.verdict == clicked) ? TimingVerdict::None : clicked;
    cur.verdict = next;

    double activeDelay = cur.aggregatedDelayMs;
    std::string clickLabel = "beat_grid";
    if (config.mode == DemoMode::CellViewer)
    {
        clickLabel = toString (mode1ClickSource);
        if (mode1ClickSource == Mode1ClickSource::CellDetectedOnset
            && cur.cellDetectedDelayMs.has_value())
            activeDelay = *cur.cellDetectedDelayMs;
    }

    std::string err;
    if (saveTimingVerdictRecord (config.ratingsFile, cur, config.mode,
                                 activeDelay, clickLabel, next, err))
    {
        statusBanner = (next == TimingVerdict::None)
                           ? "Rating cleared"
                           : ("Rated: " + juce::String (toString (next)).toUpperCase()
                              + " -> " + config.ratingsFile.getFileName());
    }
    else
    {
        statusBanner = "Rating save failed: " + juce::String (err);
    }
    updateHeaderAndButtons();
}

void DemonstratorMainComponent::openFlagDialog()
{
    if (history.empty())
        return;

    // Immediately pause playback while user enters a comment
    if (! isPaused)
    {
        isPaused = true;
        previewPlayer.stop (this);
        updateHeaderAndButtons();
    }

    const auto tupleCopy = history.current();
    double activeDelay = tupleCopy.aggregatedDelayMs;
    std::string clickLabel = "beat_grid";
    if (config.mode == DemoMode::CellViewer)
    {
        clickLabel = toString (mode1ClickSource);
        if (mode1ClickSource == Mode1ClickSource::CellDetectedOnset
            && tupleCopy.cellDetectedDelayMs.has_value())
            activeDelay = *tupleCopy.cellDetectedDelayMs;
    }
    else
    {
        activeDelay = tupleCopy.aggregatedDelayMs;
    }

    // Capture window screenshot and Mode 2 audio buffers BEFORE the modal
    // dialog opens so the PNG reflects the clean waveform/header state.
    const auto windowSnapshot = createComponentSnapshot (getLocalBounds());

    struct CapturedMode2Audio
    {
        juce::AudioBuffer<float> dry;
        juce::AudioBuffer<float> mix;
        double                   sampleRate { 0.0 };
        bool                     valid      { false };
    };
    auto capturedAudio = std::make_shared<CapturedMode2Audio>();
    if (config.mode == DemoMode::ScaleAudition
        && activeMode2Clip != nullptr
        && activeMode2Clip->ok
        && activeMode2Clip->instrumentAudio.getNumSamples() > 0)
    {
        const int total = activeMode2Clip->instrumentAudio.getNumSamples();
        capturedAudio->sampleRate = activeMode2Clip->sampleRate;
        capturedAudio->dry.makeCopyOf (activeMode2Clip->instrumentAudio);
        capturedAudio->mix.setSize (2, total);
        capturedAudio->mix.clear();

        const bool instL  = (monitorMode != MonitorMode::ClickLeftInstRight);
        const bool instR  = (monitorMode != MonitorMode::ClickRightInstLeft);
        const bool clickL = (monitorMode != MonitorMode::ClickRightInstLeft);
        const bool clickR = (monitorMode != MonitorMode::ClickLeftInstRight);
        for (int ch = 0; ch < 2; ++ch)
        {
            if ((ch == 0 && instL) || (ch == 1 && instR))
                capturedAudio->mix.addFrom (ch, 0, activeMode2Clip->instrumentAudio, ch, 0, total, 1.0f);
            if ((ch == 0 && clickL) || (ch == 1 && clickR))
                capturedAudio->mix.addFrom (ch, 0, activeMode2Clip->clickAudio, ch, 0, total, 1.0f);
        }
        capturedAudio->valid = true;
    }

    auto* aw = new juce::AlertWindow (
        "Flag Measurement for Review",
        juce::String::fromUTF8 (tupleCopy.library.c_str()) + app::utf8 (u8" \u2014 ")
            + juce::String::fromUTF8 (tupleCopy.instrument.c_str())
            + "\n" + juce::String::fromUTF8 (tupleCopy.articulation.name.c_str()) + " (" + toString (tupleCopy.role) + ")"
            + "\nAppends to: " + config.reviewFile.getFullPathName(),
        juce::MessageBoxIconType::QuestionIcon);
    aw->addTextEditor ("comment", "", "Comment:");
    aw->addButton ("Save Flag", 1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<DemonstratorMainComponent> safeThis (this);
    aw->enterModalState (true, juce::ModalCallbackFunction::create (
        [safeThis, aw, tupleCopy, activeDelay, clickLabel, windowSnapshot, capturedAudio] (int result)
        {
            if (safeThis == nullptr)
                return;
            if (result == 1)
            {
                const auto comment = aw->getTextEditorContents ("comment").toStdString();

                // Save PNG screenshot and (in Mode 2) dry + mixed WAVs alongside to_review.yaml
                ReviewArtifacts artifacts;
                const auto artDir = reviewArtifactsDir (safeThis->config.reviewFile);
                artDir.createDirectory();
                const auto stem = makeReviewArtifactStem (tupleCopy);

                if (windowSnapshot.isValid())
                {
                    const auto pngFile = artDir.getChildFile (juce::String (stem + ".png"));
                    if (auto out = pngFile.createOutputStream())
                    {
                        juce::PNGImageFormat png;
                        if (png.writeImageToStream (windowSnapshot, *out))
                            artifacts.screenshotFile = pngFile;
                    }
                }

                if (capturedAudio != nullptr && capturedAudio->valid)
                {
                    std::string wavErr;
                    const auto mixFile = artDir.getChildFile (juce::String (stem + "_mix.wav"));
                    if (writeWavFile24Bit (mixFile, capturedAudio->mix, capturedAudio->sampleRate, wavErr))
                        artifacts.renderedMixWavFile = mixFile;

                    const auto dryFile = artDir.getChildFile (juce::String (stem + "_dry.wav"));
                    if (writeWavFile24Bit (dryFile, capturedAudio->dry, capturedAudio->sampleRate, wavErr))
                        artifacts.renderedDryWavFile = dryFile;
                }

                std::string err;
                if (appendReviewRecord (safeThis->config.reviewFile,
                                        tupleCopy,
                                        safeThis->config.mode,
                                        activeDelay,
                                        clickLabel,
                                        comment,
                                        err,
                                        artifacts))
                {
                    safeThis->statusBanner = "Flagged -> " + safeThis->config.reviewFile.getFileName();
                }
                else
                {
                    safeThis->statusBanner = "Flag failed: " + juce::String (err);
                }
                safeThis->updateHeaderAndButtons();
            }
        }), true);
}

void DemonstratorMainComponent::updateHeaderAndButtons()
{
    prevButton.setEnabled (history.canGoBack());
    playPauseButton.setButtonText (isPaused ? app::utf8 (u8"\u25B6 Resume")
                                            : app::utf8 (u8"\u275A\u275A Pause"));
    repeatInfButton.setColour (
        juce::TextButton::buttonColourId,
        repeatInfinite ? theme::accent().darker (0.2f) : theme::surfaceHi());
    repeatInfButton.setButtonText (
        repeatInfinite ? app::utf8 (u8"Repeat \u221E: ON")
                       : app::utf8 (u8"Repeat \u221E: OFF"));

    const TimingVerdict activeVerdict = history.empty() ? TimingVerdict::None : history.current().verdict;
    const bool hasTuple = ! history.empty();
    earlyButton.setEnabled (hasTuple);
    okButton.setEnabled (hasTuple);
    lateButton.setEnabled (hasTuple);

    // Muted tones when inactive (matching Flag for Review's muted terracotta),
    // clearer vibrant tones when active (without looking neon/glowing).
    const auto yellowMuted  = juce::Colour (0xff6b5a28);
    const auto yellowActive = juce::Colour (0xffc99a24);
    const auto greenMuted   = juce::Colour (0xff2f6340);
    const auto greenActive  = juce::Colour (0xff3ea65c);

    auto styleVerdictBtn = [] (juce::TextButton& b, bool active, juce::Colour mutedBg, juce::Colour activeBg)
    {
        b.setColour (juce::TextButton::buttonColourId, active ? activeBg : mutedBg);
        b.setColour (juce::TextButton::textColourOffId, active ? juce::Colour (0xff12151a) : theme::text());
    };
    styleVerdictBtn (earlyButton, activeVerdict == TimingVerdict::Early, yellowMuted, yellowActive);
    styleVerdictBtn (okButton,    activeVerdict == TimingVerdict::Ok,    greenMuted,  greenActive);
    styleVerdictBtn (lateButton,  activeVerdict == TimingVerdict::Late,  yellowMuted, yellowActive);

    if (config.mode == DemoMode::CellViewer)
    {
        clickSourceButton.setButtonText (
            mode1ClickSource == Mode1ClickSource::CellDetectedOnset
                ? "Click: Cell Onset"
                : "Click: Aggregated (Layer)");
    }

    if (history.empty())
    {
        titleLabel.setText ("VstDelayDemonstrator", juce::dontSendNotification);
        roleBadgeLabel.setText ("Idle", juce::dontSendNotification);
        paramsLabel.setText (statusBanner, juce::dontSendNotification);
        timingLabel.setText ({}, juce::dontSendNotification);
        statusLabel.setText ({}, juce::dontSendNotification);
        return;
    }

    const auto& t = history.current();
    titleLabel.setText (
        juce::String::fromUTF8 (t.library.c_str()) + app::utf8 (u8" \u2014 ")
            + juce::String::fromUTF8 (t.instrument.c_str())
            + "   |   " + juce::String::fromUTF8 (t.articulation.name.c_str()),
        juce::dontSendNotification);
    roleBadgeLabel.setText (toString (t.role), juce::dontSendNotification);

    juce::String pStr;
    pStr << "Vel " << t.velocity
         << "  |  CC1 " << (t.cc1 < 0 ? juce::String ("Off") : juce::String (t.cc1))
         << "  |  CC11 " << (t.cc11 < 0 ? juce::String ("Off") : juce::String (t.cc11));
    if (config.mode == DemoMode::CellViewer)
    {
        pStr << "  |  Pitch " << midiNoteLabel (t.pitch);
        if (t.legatoInterval.has_value())
            pStr << "  |  Interval " << (t.directionUp ? "+" : "-") << *t.legatoInterval << " st";
    }
    else
    {
        pStr << "  |  " << ((t.role == DemoRole::LegatoTransition) ? "Scale (legato)" : "Scale (non-legato)")
             << "  |  " << juce::String (config.bpm, 0) << " BPM (" << toString (t.noteSpeed) << ")";
    }
    pStr << "  |  Layer: " << juce::String (t.layerLabel);
    paramsLabel.setText (pStr, juce::dontSendNotification);

    juce::String tmStr;
    if (config.mode == DemoMode::CellViewer)
    {
        if (t.cellDetectedDelayMs.has_value())
            tmStr << juce::String::formatted ("Cell onset: %.1f ms", *t.cellDetectedDelayMs);
        else
            tmStr << "Cell onset: n/a";
        tmStr << juce::String::formatted ("   |   Aggregated: -%.0f ms (%s)",
                                          t.aggregatedDelayMs, t.layerLabel.c_str());
    }
    else
    {
        tmStr << juce::String::formatted ("Applied track delay: -%.0f ms (%s)",
                                          t.aggregatedDelayMs, t.layerLabel.c_str());
        if (t.role == DemoRole::LegatoTransition)
            tmStr << juce::String::formatted ("  |  Note 1 attack: -%.0f ms", t.aggregatedAttackDelayMs);
    }
    timingLabel.setText (tmStr, juce::dontSendNotification);

    juce::String st;
    if (repeatInfinite)
        st << app::utf8 (u8"Repeat \u221E");
    else
        st << "Repeat " << (completedRepeats + 1) << "/" << config.repeats;
    if (history.canGoForward())
        st << "  |  Item " << static_cast<int> (history.currentNumber())
           << " / " << static_cast<int> (history.latestNumber());
    else
        st << "  |  Item " << static_cast<int> (history.currentNumber());
    if (statusBanner.isNotEmpty())
        st << "  |  " << statusBanner;
    statusLabel.setText (st, juce::dontSendNotification);
}

// ── DemonstratorWindow ──────────────────────────────────────────────────────

DemonstratorWindow::DemonstratorWindow (DemonstratorConfig config,
                                        DemonstratorCatalog catalog)
    : juce::DocumentWindow (
          config.mode == DemoMode::CellViewer
              ? app::utf8 (u8"VstDelayDemonstrator \u2014 Mode 1 (Cell Viewer)")
              : app::utf8 (u8"VstDelayDemonstrator \u2014 Mode 2 (Scale Audition)"),
          theme::bg(),
          juce::DocumentWindow::allButtons)
{
    setUsingNativeTitleBar (true);
    setResizable (true, true);
    setContentOwned (new DemonstratorMainComponent (std::move (config), std::move (catalog)), false);
    centreWithSize (1180, 760);
    setVisible (true);
}

void DemonstratorWindow::closeButtonPressed()
{
    juce::JUCEApplication::getInstance()->systemRequestedQuit();
}

}  // namespace vstdelayest::demonstrator
