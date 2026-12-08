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

// ── Proposal 3.5: Adaptive early-stop & reverb flush ─────────────────────────

namespace
{

enum class TailBehavior { DryNote, WetDecay, Drone };

class TailSynthPlugin final : public juce::AudioPluginInstance
{
public:
    TailSynthPlugin (TailBehavior modeIn, double decayTauSecIn = 0.08)
        : juce::AudioPluginInstance (BusesProperties()
                                         .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          mode (modeIn),
          decayTauSec (decayTauSecIn)
    {
    }

    const juce::String getName() const override { return "TailSynthPlugin"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name              = "TailSynthPlugin";
        d.pluginFormatName  = "TailSynthFormat";
        d.isInstrument      = true;
        d.numInputChannels  = 0;
        d.numOutputChannels = 2;
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    }

    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        buffer.clear();
        const int numSamples = buffer.getNumSamples();
        auto it = midi.cbegin();

        for (int i = 0; i < numSamples; ++i)
        {
            while (it != midi.cend() && (*it).samplePosition <= i)
            {
                const auto msg = (*it).getMessage();
                if (msg.isAllNotesOff())
                    sawAllNotesOff = true;
                if (msg.isAllSoundOff())
                    sawAllSoundOff = true;
                if (msg.isController() && msg.getControllerNumber() == 64 && msg.getControllerValue() == 0)
                    sawSustainPedalOff = true;

                if (msg.isNoteOn())
                {
                    noteHeld = true;
                    env      = 0.5;
                }
                else if (msg.isNoteOff() || msg.isAllNotesOff() || msg.isAllSoundOff())
                {
                    noteHeld = false;
                    if (mode == TailBehavior::DryNote)
                        env = 0.0;
                }
                ++it;
            }

            double amp = 0.0;
            if (mode == TailBehavior::Drone)
            {
                amp = 0.1;  // continuous -20 dBFS drone that ignores panic
            }
            else if (noteHeld)
            {
                amp = 0.5;
                env = 0.5;
            }
            else if (mode == TailBehavior::WetDecay && env > 1e-9)
            {
                env *= std::exp (-1.0 / (decayTauSec * sr));
                amp  = env;
            }

            if (amp > 0.0)
            {
                const float s = static_cast<float> (amp * std::sin (phase));
                phase += 2.0 * juce::MathConstants<double>::pi * 440.0 / sr;
                if (buffer.getNumChannels() > 0) buffer.setSample (0, i, s);
                if (buffer.getNumChannels() > 1) buffer.setSample (1, i, s);
            }
        }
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

    void triggerResidualTail (double initialAmp = 0.5)
    {
        noteHeld = false;
        env      = initialAmp;
    }

    double currentEnvelope() const noexcept { return env; }

    bool sawAllNotesOff     { false };
    bool sawAllSoundOff     { false };
    bool sawSustainPedalOff { false };

private:
    TailBehavior mode;
    double       decayTauSec { 0.08 };
    double       sr          { 48000.0 };
    double       phase       { 0.0 };
    bool         noteHeld    { false };
    double       env         { 0.0 };
};

class TailSynthFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "TailSynthFormat"; }
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("tailsynth://"); }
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
        if (desc.fileOrIdentifier == "tailsynth://dry")
            cb (std::make_unique<TailSynthPlugin> (TailBehavior::DryNote), {});
        else if (desc.fileOrIdentifier == "tailsynth://wet")
            cb (std::make_unique<TailSynthPlugin> (TailBehavior::WetDecay, 0.08), {});
        else if (desc.fileOrIdentifier == "tailsynth://drone")
            cb (std::make_unique<TailSynthPlugin> (TailBehavior::Drone), {});
        else
            cb (nullptr, "unsupported");
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
};

juce::PluginDescription makeTailSynthDesc (const juce::String& uri)
{
    juce::PluginDescription d;
    d.name              = "TailSynthPlugin";
    d.pluginFormatName  = "TailSynthFormat";
    d.fileOrIdentifier  = uri;
    d.isInstrument      = true;
    d.numInputChannels  = 0;
    d.numOutputChannels = 2;
    return d;
}

}  // namespace

TEST (OfflineRenderer, EarlyStopTrimsDryNoteAndHonoursMinSample)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<TailSynthFormat>());
    mgr.prepareToPlay (48000.0, 64);

    const auto id = mgr.loadPlugin (makeTailSynthDesc ("tailsynth://dry"));
    ASSERT_NE (id, 0u);

    constexpr int sr           = 48000;
    constexpr int noteOn       = sr / 10;        // 100 ms
    constexpr int noteOff      = (sr * 2) / 10;  // 200 ms
    constexpr int minStop      = (sr * 35) / 100; // 350 ms (noteOff + 150 ms)
    constexpr int holdSamples  = (sr * 15) / 100; // 150 ms
    constexpr int maxSamples   = sr * 2;          // 2.0 s

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn  (1, 60, juce::uint8 { 100 }), noteOn);
    midi.addEvent (juce::MidiMessage::noteOff (1, 60),                       noteOff);

    measure::OfflineRenderer::Options opts;
    opts.sampleRate             = sr;
    opts.blockSize              = 64;
    opts.numChannels            = 2;
    opts.earlyStopMinSample     = minStop;
    opts.earlyStopThresholdDbfs = -70.0f;
    opts.earlyStopHoldSamples   = holdSamples;

    const auto audio = measure::OfflineRenderer::render (mgr, id, midi, maxSamples, opts);

    // Must never stop before minStop + holdSamples, and must stop well before maxSamples.
    EXPECT_GE (audio.getNumSamples(), minStop + holdSamples);
    EXPECT_LT (audio.getNumSamples(), minStop + holdSamples + opts.blockSize * 2);
    EXPECT_LT (audio.getNumSamples(), maxSamples / 2);

    // The note itself was rendered cleanly.
    EXPECT_GT (computeRmsDb (audio, noteOn, noteOff - noteOn), -15.0f);

    // Completely silent render still respects earlyStopMinSample.
    juce::MidiBuffer emptyMidi;
    const auto silentAudio = measure::OfflineRenderer::render (mgr, id, emptyMidi, maxSamples, opts);
    EXPECT_GE (silentAudio.getNumSamples(), minStop + holdSamples);
    EXPECT_LT (silentAudio.getNumSamples(), minStop + holdSamples + opts.blockSize * 2);

    mgr.unloadPlugin (id);
}

TEST (OfflineRenderer, EarlyStopWaitsForWetTailToDecayBelowThreshold)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<TailSynthFormat>());
    mgr.prepareToPlay (48000.0, 64);

    const auto id = mgr.loadPlugin (makeTailSynthDesc ("tailsynth://wet"));
    ASSERT_NE (id, 0u);

    constexpr int sr          = 48000;
    constexpr int noteOn      = sr / 10;         // 100 ms
    constexpr int noteOff     = (sr * 2) / 10;   // 200 ms
    constexpr int minStop     = (sr * 35) / 100; // 350 ms
    constexpr int holdSamples = (sr * 15) / 100; // 150 ms
    constexpr int maxSamples  = sr * 2;          // 2.0 s

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn  (1, 60, juce::uint8 { 100 }), noteOn);
    midi.addEvent (juce::MidiMessage::noteOff (1, 60),                       noteOff);

    measure::OfflineRenderer::Options opts;
    opts.sampleRate             = sr;
    opts.blockSize              = 64;
    opts.numChannels            = 2;
    opts.earlyStopMinSample     = minStop;
    opts.earlyStopThresholdDbfs = -70.0f;
    opts.earlyStopHoldSamples   = holdSamples;

    const auto audio = measure::OfflineRenderer::render (mgr, id, midi, maxSamples, opts);

    // Decay tau = 80 ms from -9 dBFS RMS -> reaches -70 dBFS ~560 ms after noteOff
    // (~760 ms), then holds 150 ms -> stops around ~910 ms, well past minStop+hold
    // (500 ms) and well before maxSamples (2000 ms).
    EXPECT_GT (audio.getNumSamples(), (sr * 7) / 10);
    EXPECT_LT (audio.getNumSamples(), (sr * 15) / 10);

    // Final 150 ms should be quiet (< -70 dBFS).
    const float tailDb = computeRmsDb (audio, audio.getNumSamples() - holdSamples, holdSamples);
    EXPECT_LT (tailDb, -70.0f);

    mgr.unloadPlugin (id);
}

TEST (OfflineRenderer, FlushTailSilencesWetReverbAndSendsPanicCcs)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<TailSynthFormat>());
    mgr.prepareToPlay (48000.0, 64);

    const auto id = mgr.loadPlugin (makeTailSynthDesc ("tailsynth://wet"));
    ASSERT_NE (id, 0u);
    auto* synth = dynamic_cast<TailSynthPlugin*> (mgr.getPluginInstance (id));
    ASSERT_NE (synth, nullptr);

    // Prime a loud ringing reverb tail.
    synth->triggerResidualTail (0.5);

    measure::OfflineRenderer::FlushOptions fopts;
    fopts.sampleRate    = 48000.0;
    fopts.blockSize     = 64;
    fopts.numChannels   = 2;
    fopts.thresholdDbfs = -70.0f;
    fopts.holdMs        = 50.0;
    fopts.maxFlushMs    = 3000.0;

    const int flushed = measure::OfflineRenderer::flushTail (mgr, id, fopts);

    EXPECT_TRUE (synth->sawAllNotesOff);
    EXPECT_TRUE (synth->sawAllSoundOff);
    EXPECT_TRUE (synth->sawSustainPedalOff);
    EXPECT_GT   (flushed, 48000 / 4);       // took real time to decay
    EXPECT_LT   (flushed, 48000 * 2);       // finished well below 3000 ms cap
    EXPECT_LT   (synth->currentEnvelope(), 1e-3);  // below -60 dBFS (actually < -70 dBFS)

    mgr.unloadPlugin (id);
}

TEST (OfflineRenderer, FlushTailRespectsMaxFlushCapOnContinuousDrone)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<TailSynthFormat>());
    mgr.prepareToPlay (48000.0, 64);

    const auto id = mgr.loadPlugin (makeTailSynthDesc ("tailsynth://drone"));
    ASSERT_NE (id, 0u);

    measure::OfflineRenderer::FlushOptions fopts;
    fopts.sampleRate    = 48000.0;
    fopts.blockSize     = 64;
    fopts.numChannels   = 2;
    fopts.thresholdDbfs = -70.0f;
    fopts.holdMs        = 50.0;
    fopts.maxFlushMs    = 250.0;  // 12,000 samples

    const int flushed = measure::OfflineRenderer::flushTail (mgr, id, fopts);
    const int expectedMax = 12000;
    EXPECT_GE (flushed, expectedMax);
    EXPECT_LT (flushed, expectedMax + fopts.blockSize);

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
