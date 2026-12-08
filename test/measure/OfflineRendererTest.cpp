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

// ── Proposal 3.6: Synthetic AudioPlayHead (BPM & Transport) ──────────────────

namespace
{

struct PlayHeadSnapshot
{
    bool         hasPlayHead               { false };
    bool         hasPosition               { false };
    bool         isPlaying                 { false };
    bool         isRecording               { false };
    bool         isLooping                 { false };
    double       bpm                       { 0.0 };
    int          timeSigNumerator          { 0 };
    int          timeSigDenominator        { 0 };
    std::int64_t timeInSamples             { -1 };
    double       timeInSeconds             { -1.0 };
    double       ppqPosition               { -1.0 };
    std::int64_t barCount                  { -1 };
    double       ppqPositionOfLastBarStart { -1.0 };
};

class DummyCustomPlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setBpm (77.0);
        info.setIsPlaying (false);
        return info;
    }
};

class PlayHeadSpyPlugin final : public juce::AudioPluginInstance
{
public:
    explicit PlayHeadSpyPlugin (int throwAtBlockIn = -1)
        : juce::AudioPluginInstance (BusesProperties()
                                         .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          throwAtBlock (throwAtBlockIn)
    {
    }

    const juce::String getName() const override { return "PlayHeadSpyPlugin"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name              = "PlayHeadSpyPlugin";
        d.pluginFormatName  = "PlayHeadSpyFormat";
        d.isInstrument      = true;
        d.numInputChannels  = 0;
        d.numOutputChannels = 2;
    }

    void prepareToPlay (double, int) override {}
    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        PlayHeadSnapshot snap;
        if (auto* ph = getPlayHead())
        {
            snap.hasPlayHead = true;
            if (const auto pos = ph->getPosition())
            {
                snap.hasPosition = true;
                snap.isPlaying   = pos->getIsPlaying();
                snap.isRecording = pos->getIsRecording();
                snap.isLooping   = pos->getIsLooping();
                if (const auto b = pos->getBpm())
                    snap.bpm = *b;
                if (const auto ts = pos->getTimeSignature())
                {
                    snap.timeSigNumerator   = ts->numerator;
                    snap.timeSigDenominator = ts->denominator;
                }
                if (const auto s = pos->getTimeInSamples())
                    snap.timeInSamples = *s;
                if (const auto sec = pos->getTimeInSeconds())
                    snap.timeInSeconds = *sec;
                if (const auto ppq = pos->getPpqPosition())
                    snap.ppqPosition = *ppq;
                if (const auto bar = pos->getBarCount())
                    snap.barCount = *bar;
                if (const auto lastBar = pos->getPpqPositionOfLastBarStart())
                    snap.ppqPositionOfLastBarStart = *lastBar;
            }
        }
        const int blockIndex = static_cast<int> (snapshots.size());
        snapshots.push_back (snap);

        if (throwAtBlock >= 0 && blockIndex == throwAtBlock)
            throw std::runtime_error ("simulated PlayHeadSpyPlugin crash");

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

    int                           throwAtBlock { -1 };
    std::vector<PlayHeadSnapshot> snapshots;
};

class PlayHeadSpyFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "PlayHeadSpyFormat"; }
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("phspy://"); }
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
        if (desc.fileOrIdentifier == "phspy://ok")
            cb (std::make_unique<PlayHeadSpyPlugin> (-1), {});
        else if (desc.fileOrIdentifier == "phspy://throw")
            cb (std::make_unique<PlayHeadSpyPlugin> (2), {});
        else
            cb (nullptr, "unsupported");
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
};

juce::PluginDescription makePlayHeadSpyDesc (bool throwInProcess = false)
{
    juce::PluginDescription d;
    d.name              = "PlayHeadSpyPlugin";
    d.pluginFormatName  = "PlayHeadSpyFormat";
    d.fileOrIdentifier  = throwInProcess ? "phspy://throw" : "phspy://ok";
    d.isInstrument      = true;
    d.numInputChannels  = 0;
    d.numOutputChannels = 2;
    return d;
}

}  // namespace

TEST (OfflineRenderer, SyntheticPlayHeadAdvancesBlockByBlockAtDefaultAndCustomBpm)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<PlayHeadSpyFormat>());
    mgr.prepareToPlay (48000.0, 64);

    const auto id = mgr.loadPlugin (makePlayHeadSpyDesc());
    ASSERT_NE (id, 0u);
    auto* spy = dynamic_cast<PlayHeadSpyPlugin*> (mgr.getPluginInstance (id));
    ASSERT_NE (spy, nullptr);

    // 1) Default BPM (120.0): 48000 Hz, blockSize 64, 96128 samples = 1502 blocks.
    //    At 120 BPM, 1 bar (4 beats) = 2.0 s = 96000 samples (block index 1500).
    {
        spy->snapshots.clear();
        juce::MidiBuffer midi;
        measure::OfflineRenderer::Options opts;
        opts.sampleRate = 48000.0;
        opts.blockSize  = 64;
        // Leave opts.bpm at default (120.0).

        ASSERT_NO_THROW (measure::OfflineRenderer::render (mgr, id, midi, 96128, opts));
        ASSERT_EQ (spy->snapshots.size(), 1502u);

        for (std::size_t i = 0; i < spy->snapshots.size(); ++i)
        {
            const auto& s = spy->snapshots[i];
            const auto expectedSamples = static_cast<std::int64_t> (i) * 64;
            const double expectedSec   = static_cast<double> (expectedSamples) / 48000.0;
            const double expectedPpq   = expectedSec * 120.0 / 60.0;

            ASSERT_TRUE  (s.hasPlayHead);
            ASSERT_TRUE  (s.hasPosition);
            EXPECT_TRUE  (s.isPlaying);
            EXPECT_FALSE (s.isRecording);
            EXPECT_FALSE (s.isLooping);
            EXPECT_DOUBLE_EQ (s.bpm, 120.0);
            EXPECT_EQ    (s.timeSigNumerator,   4);
            EXPECT_EQ    (s.timeSigDenominator, 4);
            EXPECT_EQ    (s.timeInSamples, expectedSamples);
            EXPECT_NEAR  (s.timeInSeconds, expectedSec, 1e-12);
            EXPECT_NEAR  (s.ppqPosition,   expectedPpq, 1e-12);
        }

        // Block 0: bar 0, last bar start = 0.0
        EXPECT_EQ        (spy->snapshots[0].barCount, 0);
        EXPECT_DOUBLE_EQ (spy->snapshots[0].ppqPositionOfLastBarStart, 0.0);
        // Block 1499 (sample 95936 < 96000): still bar 0
        EXPECT_EQ        (spy->snapshots[1499].barCount, 0);
        EXPECT_DOUBLE_EQ (spy->snapshots[1499].ppqPositionOfLastBarStart, 0.0);
        // Block 1500 (sample 96000 == 2.0 s == 4.0 PPQ): bar 1, last bar start = 4.0
        EXPECT_EQ        (spy->snapshots[1500].barCount, 1);
        EXPECT_DOUBLE_EQ (spy->snapshots[1500].ppqPositionOfLastBarStart, 4.0);
    }

    // 2) Custom BPM (90.0): 48000 Hz, blockSize 64, 128128 samples = 2002 blocks.
    //    At 90 BPM, 1 bar (4 beats) = 4 * 60 / 90 = 8/3 s = 128000 samples (block index 2000).
    {
        spy->snapshots.clear();
        juce::MidiBuffer midi;
        measure::OfflineRenderer::Options opts;
        opts.sampleRate = 48000.0;
        opts.blockSize  = 64;
        opts.bpm        = 90.0;

        ASSERT_NO_THROW (measure::OfflineRenderer::render (mgr, id, midi, 128128, opts));
        ASSERT_EQ (spy->snapshots.size(), 2002u);

        for (std::size_t i = 0; i < spy->snapshots.size(); ++i)
        {
            const auto& s = spy->snapshots[i];
            const auto expectedSamples = static_cast<std::int64_t> (i) * 64;
            const double expectedSec   = static_cast<double> (expectedSamples) / 48000.0;
            const double expectedPpq   = expectedSec * 90.0 / 60.0;

            ASSERT_TRUE  (s.hasPlayHead);
            ASSERT_TRUE  (s.hasPosition);
            EXPECT_TRUE  (s.isPlaying);
            EXPECT_DOUBLE_EQ (s.bpm, 90.0);
            EXPECT_EQ    (s.timeInSamples, expectedSamples);
            EXPECT_NEAR  (s.timeInSeconds, expectedSec, 1e-12);
            EXPECT_NEAR  (s.ppqPosition,   expectedPpq, 1e-12);
        }

        EXPECT_EQ        (spy->snapshots[1999].barCount, 0);
        EXPECT_DOUBLE_EQ (spy->snapshots[1999].ppqPositionOfLastBarStart, 0.0);
        EXPECT_EQ        (spy->snapshots[2000].barCount, 1);
        EXPECT_DOUBLE_EQ (spy->snapshots[2000].ppqPositionOfLastBarStart, 4.0);
    }

    mgr.unloadPlugin (id);
}

TEST (OfflineRenderer, RestoresPreviousPlayHeadOnNormalExitAndException)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<PlayHeadSpyFormat>());
    mgr.prepareToPlay (48000.0, 64);

    DummyCustomPlayHead customPlayHead;
    juce::MidiBuffer midi;
    measure::OfflineRenderer::Options opts;
    opts.sampleRate = 48000.0;
    opts.blockSize  = 64;

    // Case A: normal exit, previous playhead = nullptr and non-null.
    {
        const auto id = mgr.loadPlugin (makePlayHeadSpyDesc (/*throwInProcess*/ false));
        ASSERT_NE (id, 0u);
        auto* spy = dynamic_cast<PlayHeadSpyPlugin*> (mgr.getPluginInstance (id));
        ASSERT_NE (spy, nullptr);

        spy->setPlayHead (nullptr);
        ASSERT_NO_THROW (measure::OfflineRenderer::render (mgr, id, midi, 256, opts));
        EXPECT_EQ (spy->getPlayHead(), nullptr);
        ASSERT_FALSE (spy->snapshots.empty());
        EXPECT_TRUE (spy->snapshots.front().hasPlayHead);

        spy->setPlayHead (&customPlayHead);
        ASSERT_NO_THROW (measure::OfflineRenderer::render (mgr, id, midi, 256, opts));
        EXPECT_EQ (spy->getPlayHead(), &customPlayHead);

        mgr.unloadPlugin (id);
    }

    // Case B: processBlock throws, previous playhead = nullptr and non-null.
    {
        const auto id = mgr.loadPlugin (makePlayHeadSpyDesc (/*throwInProcess*/ true));
        ASSERT_NE (id, 0u);
        auto* spy = dynamic_cast<PlayHeadSpyPlugin*> (mgr.getPluginInstance (id));
        ASSERT_NE (spy, nullptr);

        spy->setPlayHead (nullptr);
        EXPECT_THROW (measure::OfflineRenderer::render (mgr, id, midi, 512, opts),
                      measure::OfflineRenderError);
        EXPECT_EQ (spy->getPlayHead(), nullptr);

        spy->snapshots.clear();
        spy->setPlayHead (&customPlayHead);
        EXPECT_THROW (measure::OfflineRenderer::render (mgr, id, midi, 512, opts),
                      measure::OfflineRenderError);
        EXPECT_EQ (spy->getPlayHead(), &customPlayHead);

        mgr.unloadPlugin (id);
    }
}

TEST (OfflineRenderer, FlushTailAttachesAndRestoresPlayHead)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<PlayHeadSpyFormat>());
    mgr.prepareToPlay (48000.0, 64);

    DummyCustomPlayHead customPlayHead;

    measure::OfflineRenderer::FlushOptions fopts;
    fopts.sampleRate    = 48000.0;
    fopts.blockSize     = 64;
    fopts.numChannels   = 2;
    fopts.thresholdDbfs = -70.0f;
    fopts.holdMs        = 10.0;   // 480 samples -> 8 blocks of 64
    fopts.maxFlushMs    = 200.0;
    fopts.bpm           = 90.0;

    // Normal flushTail: attaches synthetic playhead, advances block-by-block, restores customPlayHead.
    {
        const auto id = mgr.loadPlugin (makePlayHeadSpyDesc (/*throwInProcess*/ false));
        ASSERT_NE (id, 0u);
        auto* spy = dynamic_cast<PlayHeadSpyPlugin*> (mgr.getPluginInstance (id));
        ASSERT_NE (spy, nullptr);

        spy->setPlayHead (&customPlayHead);
        const int flushed = measure::OfflineRenderer::flushTail (mgr, id, fopts);
        EXPECT_EQ (spy->getPlayHead(), &customPlayHead);
        EXPECT_GE (flushed, 480);
        ASSERT_GE (spy->snapshots.size(), 8u);

        for (std::size_t i = 0; i < spy->snapshots.size(); ++i)
        {
            const auto& s = spy->snapshots[i];
            const auto expectedSamples = static_cast<std::int64_t> (i) * 64;
            const double expectedSec   = static_cast<double> (expectedSamples) / 48000.0;
            const double expectedPpq   = expectedSec * 90.0 / 60.0;

            ASSERT_TRUE (s.hasPlayHead);
            ASSERT_TRUE (s.hasPosition);
            EXPECT_TRUE (s.isPlaying);
            EXPECT_DOUBLE_EQ (s.bpm, 90.0);
            EXPECT_EQ   (s.timeInSamples, expectedSamples);
            EXPECT_NEAR (s.ppqPosition,   expectedPpq, 1e-12);
        }

        mgr.unloadPlugin (id);
    }

    // Throwing flushTail: still restores previous playhead (no dangling pointer).
    {
        const auto id = mgr.loadPlugin (makePlayHeadSpyDesc (/*throwInProcess*/ true));
        ASSERT_NE (id, 0u);
        auto* spy = dynamic_cast<PlayHeadSpyPlugin*> (mgr.getPluginInstance (id));
        ASSERT_NE (spy, nullptr);

        spy->setPlayHead (&customPlayHead);
        EXPECT_THROW (measure::OfflineRenderer::flushTail (mgr, id, fopts),
                      measure::OfflineRenderError);
        EXPECT_EQ (spy->getPlayHead(), &customPlayHead);

        mgr.unloadPlugin (id);
    }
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
