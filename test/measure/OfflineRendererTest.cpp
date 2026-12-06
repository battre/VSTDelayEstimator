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
// Tests for OfflineRenderer.
//
// Always-on: error paths (no instance, bad args).  Opt-in integration:
// renders a single C4 note through the plugin in VSTDELAYEST_TEST_PLUGIN
// and asserts non-zero RMS in the first 200 ms after the note-on offset
// plus silence before the note-on.  Skipped if env var unset.

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <utility>
#include <vector>

#include <juce_core/juce_core.h>

#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/measure/OfflineRenderer.h>

namespace
{

juce::String getEnvPluginPath()
{
    if (const char* env = std::getenv ("VSTDELAYEST_TEST_PLUGIN"))
        return juce::String (juce::CharPointer_UTF8 (env));
    return {};
}

float computeRmsDb (const juce::AudioBuffer<float>& buf,
                    int                              startSample,
                    int                              numSamples)
{
    if (numSamples <= 0 || startSample < 0
        || startSample + numSamples > buf.getNumSamples())
        return -200.0f;

    double sumSq = 0.0;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
    {
        const auto* data = buf.getReadPointer (ch);
        for (int i = 0; i < numSamples; ++i)
        {
            const double s = data[startSample + i];
            sumSq += s * s;
        }
    }
    const auto rms = std::sqrt (sumSq
                                  / (static_cast<double> (numSamples) * buf.getNumChannels()));
    if (rms <= 0.0)
        return -200.0f;
    return 20.0f * std::log10 (static_cast<float> (rms));
}

}  // namespace

// ── Always-on tests ──────────────────────────────────────────────────────────

TEST (OfflineRenderer, ThrowsOnUnknownPluginId)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    juce::MidiBuffer empty;
    EXPECT_THROW (vstdelayest::measure::OfflineRenderer::render (
                       mgr, /*pluginId*/ 42u, empty, /*totalSamples*/ 1024, {}),
                   vstdelayest::measure::OfflineRenderError);
}

TEST (OfflineRenderer, ThrowsOnZeroSamples)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    juce::MidiBuffer empty;
    // Even though the plugin id is unknown the args check fires first; we just
    // assert the error type is consistent for all bad-arg paths.
    EXPECT_THROW (vstdelayest::measure::OfflineRenderer::render (
                       mgr, /*pluginId*/ 1u, empty, /*totalSamples*/ 0, {}),
                   vstdelayest::measure::OfflineRenderError);
}

namespace
{

class OfflineSpyPlugin final : public juce::AudioPluginInstance
{
public:
    explicit OfflineSpyPlugin (bool throwInProcess = false)
        : juce::AudioPluginInstance (BusesProperties()
                                         .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          shouldThrowInProcess (throwInProcess)
    {
    }

    const juce::String getName() const override { return "OfflineSpyPlugin"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name              = "OfflineSpyPlugin";
        d.pluginFormatName  = "OfflineSpyFormat";
        d.isInstrument      = true;
        d.numInputChannels  = 0;
        d.numOutputChannels = 2;
    }

    void prepareToPlay (double sampleRate, int blockSize) override
    {
        prepareHistory.emplace_back (sampleRate, blockSize);
    }

    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        sawNonRealtimeInProcess = isNonRealtime();
        if (shouldThrowInProcess)
            throw std::runtime_error ("simulated processBlock crash");
        buffer.clear();
    }

    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override  { return true; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

    bool                                  shouldThrowInProcess    { false };
    bool                                  sawNonRealtimeInProcess { false };
    std::vector<std::pair<double, int>>   prepareHistory;
};

class OfflineSpyFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "OfflineSpyFormat"; }
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("offlinespy://"); }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }

protected:
    void createPluginInstance (const juce::PluginDescription& desc,
                               double, int,
                               PluginCreationCallback cb) override
    {
        if (desc.pluginFormatName == "OfflineSpyFormat")
            cb (std::make_unique<OfflineSpyPlugin> (desc.fileOrIdentifier == "offlinespy://throw"), {});
        else
            cb (nullptr, "unsupported");
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
};

juce::PluginDescription makeOfflineSpyDesc (bool throwInProcess = false)
{
    juce::PluginDescription d;
    d.name              = "OfflineSpyPlugin";
    d.pluginFormatName  = "OfflineSpyFormat";
    d.fileOrIdentifier  = throwInProcess ? "offlinespy://throw" : "offlinespy://ok";
    d.isInstrument      = true;
    d.numInputChannels  = 0;
    d.numOutputChannels = 2;
    return d;
}

}  // namespace

TEST (OfflineRenderer, RestoresLiveSampleRateAndBlockSizeAfterDifferentOfflineRender)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<OfflineSpyFormat>());
    mgr.prepareToPlay (44100.0, 256);

    const auto id = mgr.loadPlugin (makeOfflineSpyDesc());
    ASSERT_NE (id, 0u);
    auto* spy = dynamic_cast<OfflineSpyPlugin*> (mgr.getPluginInstance (id));
    ASSERT_NE (spy, nullptr);
    spy->prepareHistory.clear();

    juce::MidiBuffer midi;
    vstdelayest::measure::OfflineRenderer::Options opts;
    opts.sampleRate  = 48000.0;
    opts.blockSize   = 64;
    opts.numChannels = 2;

    const auto rendered = vstdelayest::measure::OfflineRenderer::render (mgr, id, midi, 256, opts);
    EXPECT_EQ (rendered.getNumSamples(), 256);
    EXPECT_TRUE (spy->sawNonRealtimeInProcess);
    EXPECT_FALSE (spy->isNonRealtime());

    ASSERT_EQ (spy->prepareHistory.size(), 2u);
    EXPECT_DOUBLE_EQ (spy->prepareHistory[0].first, 48000.0);
    EXPECT_EQ        (spy->prepareHistory[0].second, 64);
    EXPECT_DOUBLE_EQ (spy->prepareHistory[1].first, 44100.0);
    EXPECT_EQ        (spy->prepareHistory[1].second, 256);

    mgr.unloadPlugin (id);
}

TEST (OfflineRenderer, RestoresLiveSampleRateAndBlockSizeWhenProcessBlockThrows)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<OfflineSpyFormat>());
    mgr.prepareToPlay (44100.0, 256);

    const auto id = mgr.loadPlugin (makeOfflineSpyDesc (/*throwInProcess*/ true));
    ASSERT_NE (id, 0u);
    auto* spy = dynamic_cast<OfflineSpyPlugin*> (mgr.getPluginInstance (id));
    ASSERT_NE (spy, nullptr);
    spy->prepareHistory.clear();

    juce::MidiBuffer midi;
    vstdelayest::measure::OfflineRenderer::Options opts;
    opts.sampleRate = 96000.0;
    opts.blockSize  = 128;

    EXPECT_THROW (vstdelayest::measure::OfflineRenderer::render (mgr, id, midi, 256, opts),
                   vstdelayest::measure::OfflineRenderError);

    EXPECT_FALSE (spy->isNonRealtime());
    ASSERT_EQ (spy->prepareHistory.size(), 2u);
    EXPECT_DOUBLE_EQ (spy->prepareHistory[0].first, 96000.0);
    EXPECT_EQ        (spy->prepareHistory[0].second, 128);
    EXPECT_DOUBLE_EQ (spy->prepareHistory[1].first, 44100.0);
    EXPECT_EQ        (spy->prepareHistory[1].second, 256);

    mgr.unloadPlugin (id);
}

TEST (OfflineRenderer, SkipsReprepareWhenOfflineMatchesLiveSettings)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<OfflineSpyFormat>());
    mgr.prepareToPlay (48000.0, 64);

    const auto id = mgr.loadPlugin (makeOfflineSpyDesc());
    ASSERT_NE (id, 0u);
    auto* spy = dynamic_cast<OfflineSpyPlugin*> (mgr.getPluginInstance (id));
    ASSERT_NE (spy, nullptr);
    spy->prepareHistory.clear();

    juce::MidiBuffer midi;
    vstdelayest::measure::OfflineRenderer::Options opts;
    opts.sampleRate = 48000.0;
    opts.blockSize  = 64;

    ASSERT_NO_THROW (vstdelayest::measure::OfflineRenderer::render (mgr, id, midi, 128, opts));
    EXPECT_TRUE (spy->prepareHistory.empty());
    EXPECT_FALSE (spy->isNonRealtime());

    mgr.unloadPlugin (id);
}

// ── Opt-in integration: VSTDELAYEST_TEST_PLUGIN ──────────────────────────────

TEST (OfflineRenderer, IntegrationRendersNoteAboveSilenceFloor)
{
    const auto pluginPath = getEnvPluginPath();
    if (pluginPath.isEmpty())
        GTEST_SKIP() << "VSTDELAYEST_TEST_PLUGIN env var not set";
    if (! juce::File (pluginPath).exists())
        GTEST_SKIP() << "Plugin path does not exist: " << pluginPath;

    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.prepareToPlay (48000.0, 64);

    auto& fm = mgr.getFormatManager();
    juce::OwnedArray<juce::PluginDescription> descs;
    for (int i = 0; i < fm.getNumFormats(); ++i)
    {
        fm.getFormat (i)->findAllTypesForFile (descs, pluginPath);
        if (! descs.isEmpty())
            break;
    }
    ASSERT_FALSE (descs.isEmpty()) << pluginPath;

    const auto id = mgr.loadPlugin (*descs.getFirst());
    ASSERT_NE (id, 0u);

    // C4 note-on at 100 ms in, note-off at 600 ms in, render 1.0 s total.
    const int sampleRate    = 48'000;
    const int totalSamples  = sampleRate;            // 1.0 s
    const int noteOnSample  = sampleRate / 10;       // 100 ms
    const int noteOffSample = (sampleRate * 6) / 10; // 600 ms

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn  (1, 60, juce::uint8 { 100 }), noteOnSample);
    midi.addEvent (juce::MidiMessage::noteOff (1, 60),                         noteOffSample);

    vstdelayest::measure::OfflineRenderer::Options opts;
    opts.sampleRate  = sampleRate;
    opts.blockSize   = 64;
    opts.numChannels = 2;

    juce::AudioBuffer<float> audio;
    ASSERT_NO_THROW (audio = vstdelayest::measure::OfflineRenderer::render (
                                  mgr, id, midi, totalSamples, opts));

    EXPECT_EQ (audio.getNumChannels(), 2);
    EXPECT_EQ (audio.getNumSamples(),  totalSamples);

    // Pre-attack silence (skip the first ~10 ms to allow for plugin lookahead
    // that can produce a tiny pre-roll on some libraries).
    const float preAttackDb =
        computeRmsDb (audio, sampleRate / 100, noteOnSample - sampleRate / 100);
    EXPECT_LT (preAttackDb, -60.0f)
        << "Pre-attack window is louder than -60 dBFS (" << preAttackDb << " dBFS); "
        << "plugin may have generated audio without MIDI input";

    // Post-attack window: 200 ms after note-on should clearly exceed the
    // -60 dBFS sustain threshold for a typical synth voice.
    const float postAttackDb =
        computeRmsDb (audio, noteOnSample, sampleRate / 5);
    EXPECT_GT (postAttackDb, -60.0f)
        << "Post-attack window is below -60 dBFS (" << postAttackDb << " dBFS); "
        << "plugin '" << descs.getFirst()->name << "' may need a different default patch";

    mgr.unloadPlugin (id);
}
