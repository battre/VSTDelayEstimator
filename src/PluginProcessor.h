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

#include <juce_audio_processors/juce_audio_processors.h>

#include <audio_plugin/audio_plugin.h>
#include <audio_plugin/audition/AuditionEngine.h>
#include <audio_plugin/hosting/HostedPluginManager.h>

namespace vstdelayest
{

/** Top-level AudioProcessor for VST Delay Estimator.
 *
 *  The tool is offline by design: it does not produce audio when running as a
 *  VST3 effect on a DAW track, and the standalone form does its real work
 *  (rendering through *hosted* plugins, audition playback) outside the
 *  AudioProcessor's processBlock.  This class therefore stays minimal: it
 *  exists so JUCE's plugin client wrappers have something to construct, and
 *  so the editor (which holds the AppShell) has a host to attach to.
 */
class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    // ── AudioProcessor ────────────────────────────────────────────────────────
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>& buffer,
                       juce::MidiBuffer&         midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "VST Delay Estimator"; }

    bool   acceptsMidi()  const override { return true; }
    bool   producesMidi() const override { return false; }
    bool   isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int  getNumPrograms()                               override { return 1; }
    int  getCurrentProgram()                            override { return 0; }
    void setCurrentProgram (int)                        override {}
    const juce::String getProgramName (int)             override { return "Default"; }
    void changeProgramName (int, const juce::String&)   override {}

    void getStateInformation (juce::MemoryBlock& destData)        override;
    void setStateInformation (const void* data, int sizeInBytes)  override;

    /** Process-wide hosted-plugin manager.  Lives as long as the
     *  AudioProcessor (one per plugin instance) so editors / pages can
     *  access it through the processor reference. */
    [[nodiscard]] hosting::HostedPluginManager& getHostedPluginManager() noexcept
    {
        return hostedPluginManager;
    }

    /** Audition phrase + click generator.  AuditionPage drives the
     *  message-thread setters; PluginProcessor::processBlock invokes
     *  its processBlock every audio block so the engine emits sample-
     *  accurate MIDI to the hosted plugin and clicks into the host
     *  buffer. */
    [[nodiscard]] audition::AuditionEngine& getAuditionEngine() noexcept
    {
        return auditionEngine;
    }

private:
    hosting::HostedPluginManager hostedPluginManager;
    audition::AuditionEngine     auditionEngine;
    double                       currentSampleRate { 48000.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginProcessor)
};

}  // namespace vstdelayest
