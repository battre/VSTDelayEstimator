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
#include "PluginProcessor.h"

#include "PluginEditor.h"

#include <audio_plugin/app/MidiLearn.h>

namespace vstdelayest
{

PluginProcessor::PluginProcessor()
    : juce::AudioProcessor (BusesProperties()
                                .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::prepareToPlay (double sampleRate, int blockSize)
{
    currentSampleRate = sampleRate;
    hostedPluginManager.prepareToPlay (sampleRate, blockSize);
}

void PluginProcessor::releaseResources()
{
    hostedPluginManager.releaseResources();
}

bool PluginProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // Accept mono or stereo on the main output bus; we do not produce audio
    // here (see class doc) but DAWs still negotiate a layout.
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::mono()
        || out == juce::AudioChannelSet::stereo();
}

void PluginProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                    juce::MidiBuffer&         midiMessages)
{
    // Silence the output bus.  Hosted-plugin rendering happens off this thread
    // via OfflineRenderer and the audition playback path.
    buffer.clear();

    // MIDI Learn: forward note-ons to the learn coordinator so widgets like
    // RangeNotePicker can capture the next played note.
    if (app::MidiLearn::getInstance().hasPendingLearn())
    {
        for (const auto meta : midiMessages)
        {
            const auto msg = meta.getMessage();
            if (msg.isNoteOn())
            {
                app::MidiLearn::getInstance().feedNoteOn (msg.getNoteNumber());
                break;
            }
        }
    }

    // Audition: have the engine emit phrase MIDI + click into the buffer.
    // The engine appends to midiMessages so the hosted plugin sees its
    // own phrase MIDI alongside whatever live MIDI the user is playing.
    auditionEngine.processBlock (buffer, midiMessages, currentSampleRate);

    // Derive the plugin-output channel mask from the engine's monitor
    // mode so the split-monitor audition routes the plugin away from
    // the click channel.  Default to overlay (both channels) whenever
    // the engine isn't actively playing so non-audition paths
    // (Configure live monitoring) aren't affected by stale state.
    int channelMask = 0b11;
    if (auditionEngine.isPlaying())
    {
        switch (auditionEngine.getMonitorMode())
        {
            case audition::AuditionEngine::MonitorMode::ClickLeftInstrumentRight:
                channelMask = 0b10;  // plugin on right only
                break;
            case audition::AuditionEngine::MonitorMode::ClickRightInstrumentLeft:
                channelMask = 0b01;  // plugin on left only
                break;
            case audition::AuditionEngine::MonitorMode::Overlay:
            default:
                channelMask = 0b11;
                break;
        }
    }
    hostedPluginManager.setLiveOutputChannelMask (channelMask);

    // Drive hosted plugins live: mixes their output into the host buffer so
    // the user can hear what the plugin is doing, and keeps scripted UIs
    // (Kontakt + CSS Strings et al.) ticking.  Try-locked: skipped while the
    // offline measurement renderer holds the instances.
    hostedPluginManager.processLiveBlock (buffer, midiMessages);

    // Mix UI preview audio (ChecksPage WAV preview, CellInspectorWindow loop
    // audition) directly into the host output bus so we never open a second
    // AudioDeviceManager that conflicts with ASIO / exclusive WASAPI.
    hostedPluginManager.getPreviewPlayer().processBlock (buffer);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new PluginEditor (*this);
}

void PluginProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    // No persisted state; the project path and UI prefs are managed outside
    // the DAW state blob.
    destData.setSize (0);
}

void PluginProcessor::setStateInformation (const void* /*data*/, int /*sizeInBytes*/)
{
}

}  // namespace vstdelayest

// JUCE plugin client entry point.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new vstdelayest::PluginProcessor();
}
