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
// Tests for HostedPluginManager.
//
// Always-on tests cover the empty manager, format registration, and lookups
// for unknown ids.  An opt-in integration test loads a plugin from the path
// in the VSTDELAYEST_TEST_PLUGIN env var (or skips if unset) and asserts
// the state-blob round-trip.

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <thread>
#include <vector>

#include <juce_core/juce_core.h>

#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/measure/OfflineRenderer.h>

namespace
{

/** Returns the VST3 path to test against, or empty if VSTDELAYEST_TEST_PLUGIN
 *  is unset.  We honour both an absolute path and a bare ".vst3" file name. */
juce::String getEnvPluginPath()
{
    if (const char* env = std::getenv ("VSTDELAYEST_TEST_PLUGIN"))
        return juce::String (juce::CharPointer_UTF8 (env));
    return {};
}

float computeRmsDb (const juce::AudioBuffer<float>& buf)
{
    if (buf.getNumSamples() == 0 || buf.getNumChannels() == 0)
        return -200.0f;
    double sumSq = 0.0;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
    {
        const auto* d = buf.getReadPointer (ch);
        for (int i = 0; i < buf.getNumSamples(); ++i)
            sumSq += static_cast<double> (d[i]) * d[i];
    }
    const auto rms = std::sqrt (sumSq
                                  / (static_cast<double> (buf.getNumSamples()) * buf.getNumChannels()));
    if (rms <= 0.0)
        return -200.0f;
    return 20.0f * std::log10 (static_cast<float> (rms));
}

/** Render a fixed C4 phrase through the plugin currently held in @a mgr at
 *  @a id and return the resulting buffer.  Used to compare audio output
 *  before vs after a state save / restore. */
juce::AudioBuffer<float> renderProbePhrase (vstdelayest::hosting::HostedPluginManager& mgr,
                                              std::uint32_t                              id)
{
    constexpr int sampleRate    = 48'000;
    constexpr int totalSamples  = sampleRate;            // 1.0 s
    constexpr int noteOnSample  = sampleRate / 10;       // 100 ms
    constexpr int noteOffSample = (sampleRate * 6) / 10; // 600 ms

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn  (1, 60, juce::uint8 { 100 }), noteOnSample);
    midi.addEvent (juce::MidiMessage::noteOff (1, 60),                         noteOffSample);

    vstdelayest::measure::OfflineRenderer::Options opts;
    opts.sampleRate  = sampleRate;
    opts.blockSize   = 64;
    opts.numChannels = 2;
    return vstdelayest::measure::OfflineRenderer::render (mgr, id, midi, totalSamples, opts);
}

/** Minimal spy AudioPluginInstance that records block sizes, channel counts,
 *  prepare/release invocations, and whether the incoming audio buffer was clean. */
class SpyPlugin final : public juce::AudioPluginInstance
{
public:
    SpyPlugin (int inCh, int outCh)
        : juce::AudioPluginInstance (makeBuses (inCh, outCh))
    {
    }

    const juce::String getName() const override { return "SpyPlugin"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name              = "SpyPlugin";
        d.pluginFormatName  = "SpyFormat";
        d.isInstrument      = true;
        d.numInputChannels  = getTotalNumInputChannels();
        d.numOutputChannels = getTotalNumOutputChannels();
    }

    void prepareToPlay (double sampleRate, int blockSize) override
    {
        lastPrepareSampleRate.store (sampleRate, std::memory_order_release);
        lastPrepareBlockSize.store  (blockSize,  std::memory_order_release);
        prepareCount.fetch_add (1, std::memory_order_acq_rel);
    }

    void releaseResources() override
    {
        releaseCount.fetch_add (1, std::memory_order_acq_rel);
    }

    void processBlock (juce::AudioBuffer<float>& buffer,
                       juce::MidiBuffer&         midi) override
    {
        const int numCh      = buffer.getNumChannels();
        const int numSamples = buffer.getNumSamples();
        observedNumChannels.push_back (numCh);
        observedNumSamples.push_back  (numSamples);

        for (int ch = 0; ch < numCh; ++ch)
        {
            const float* rd = buffer.getReadPointer (ch);
            for (int i = 0; i < numSamples; ++i)
                if (rd[i] != 0.0f)
                    sawNonZeroInput = true;
        }

        // Write non-zero audio to every channel so any uncleared tail in a
        // subsequent block would be detected.
        for (int ch = 0; ch < numCh; ++ch)
        {
            float* wr = buffer.getWritePointer (ch);
            for (int i = 0; i < numSamples; ++i)
                wr[i] = 0.25f;
        }

        midiEventsReceived += midi.getNumEvents();
        midi.clear();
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

    std::vector<int>    observedNumSamples;
    std::vector<int>    observedNumChannels;
    bool                sawNonZeroInput       { false };
    int                 midiEventsReceived    { 0 };
    std::atomic<int>    prepareCount          { 0 };
    std::atomic<int>    releaseCount          { 0 };
    std::atomic<double> lastPrepareSampleRate { 0.0 };
    std::atomic<int>    lastPrepareBlockSize  { 0 };

private:
    static BusesProperties makeBuses (int inCh, int outCh)
    {
        BusesProperties props;
        if (inCh > 0)
            props = props.withInput  ("In",  juce::AudioChannelSet::discreteChannels (inCh),  true);
        if (outCh > 0)
            props = props.withOutput ("Out", juce::AudioChannelSet::discreteChannels (outCh), true);
        return props;
    }
};

class SpyPluginFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "SpyFormat"; }
    bool fileMightContainThisPluginType (const juce::String& fileOrIdentifier) override
    {
        return fileOrIdentifier.startsWith ("spy://");
    }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&,
                              const juce::String&) override {}
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }

protected:
    void createPluginInstance (const juce::PluginDescription& desc,
                               double,
                               int,
                               PluginCreationCallback callback) override
    {
        if (desc.pluginFormatName == "SpyFormat")
            callback (std::make_unique<SpyPlugin> (desc.numInputChannels, desc.numOutputChannels), {});
        else
            callback (nullptr, "unsupported format");
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override
    {
        return false;
    }
};

juce::PluginDescription makeSpyDesc (int inCh, int outCh)
{
    juce::PluginDescription d;
    d.name              = "SpyPlugin";
    d.pluginFormatName  = "SpyFormat";
    d.fileOrIdentifier  = "spy://plugin";
    d.isInstrument      = true;
    d.numInputChannels  = inCh;
    d.numOutputChannels = outCh;
    return d;
}

}  // namespace

// ── Always-on tests ──────────────────────────────────────────────────────────

TEST (HostedPluginManager, EmptyManagerHasNoPlugins)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    EXPECT_EQ (mgr.getPluginCount(), 0);
    EXPECT_TRUE (mgr.getPluginIds().empty());
}

TEST (HostedPluginManager, FormatManagerRegistersVst3OnAllPlatforms)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    auto& fm = mgr.getFormatManager();

    bool foundVst3 = false;
    for (int i = 0; i < fm.getNumFormats(); ++i)
        if (fm.getFormat (i)->getName() == "VST3")
            foundVst3 = true;
    EXPECT_TRUE (foundVst3);
}

#if JUCE_PLUGINHOST_AU
TEST (HostedPluginManager, FormatManagerRegistersAudioUnitOnMac)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    auto& fm = mgr.getFormatManager();

    bool foundAu = false;
    for (int i = 0; i < fm.getNumFormats(); ++i)
        if (fm.getFormat (i)->getName() == "AudioUnit")
            foundAu = true;
    EXPECT_TRUE (foundAu);
}
#endif

TEST (HostedPluginManager, GetPluginInstanceForUnknownIdReturnsNull)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    EXPECT_EQ (mgr.getPluginInstance (12345u), nullptr);
    EXPECT_EQ (mgr.getPluginData     (12345u), nullptr);
    EXPECT_TRUE (mgr.getPluginLabel  (12345u).isEmpty());
}

TEST (HostedPluginManager, UnloadUnknownIdIsNoOp)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    EXPECT_NO_THROW (mgr.unloadPlugin (0u));
    EXPECT_NO_THROW (mgr.unloadPlugin (9999u));
}

TEST (HostedPluginManager, PrepareAndReleaseOnEmptyManagerNoOp)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    EXPECT_NO_THROW (mgr.prepareToPlay (44100.0, 256));
    EXPECT_NO_THROW (mgr.releaseResources());
    EXPECT_EQ (mgr.getCurrentSampleRate(), 44100.0);
    EXPECT_EQ (mgr.getCurrentBlockSize(),   256);
}

TEST (HostedPluginManager, MarkCrashedOnUnknownIdIsNoOp)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    EXPECT_NO_THROW (mgr.markCrashed (777u));
}

TEST (HostedPluginManager, ProcessLiveBlockPassesExactNumSamplesAfterLargerBlock)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<SpyPluginFormat>());
    mgr.prepareToPlay (48'000.0, 512);

    const auto id = mgr.loadPlugin (makeSpyDesc (0, 2));
    ASSERT_NE (id, 0u);
    auto* spy = dynamic_cast<SpyPlugin*> (mgr.getPluginInstance (id));
    ASSERT_NE (spy, nullptr);

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, juce::uint8 { 100 }), 10);

    // First process a larger block (512 samples), then a smaller block (64 samples).
    juce::AudioBuffer<float> bigBuf (2, 512);
    bigBuf.clear();
    mgr.processLiveBlock (bigBuf, midi);

    juce::AudioBuffer<float> smallBuf (2, 64);
    smallBuf.clear();
    mgr.processLiveBlock (smallBuf, midi);

    ASSERT_EQ (spy->observedNumSamples.size(), 2u);
    EXPECT_EQ (spy->observedNumSamples[0], 512);
    EXPECT_EQ (spy->observedNumSamples[1], 64);
    EXPECT_FALSE (spy->sawNonZeroInput);
    EXPECT_EQ (spy->midiEventsReceived, 2);

    // Verify output was mixed into smallBuf.
    EXPECT_NEAR (smallBuf.getSample (0, 0), 0.25f, 1e-6f);
    EXPECT_NEAR (smallBuf.getSample (1, 63), 0.25f, 1e-6f);

    mgr.unloadPlugin (id);
}

TEST (HostedPluginManager, ProcessLiveBlockProvidesEnoughChannelsForInputsAndOutputs)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<SpyPluginFormat>());
    mgr.prepareToPlay (48'000.0, 128);

    // Plugin with more inputs than outputs (inCh = 6, outCh = 2).
    const auto idInHeavy = mgr.loadPlugin (makeSpyDesc (6, 2));
    ASSERT_NE (idInHeavy, 0u);
    auto* spyIn = dynamic_cast<SpyPlugin*> (mgr.getPluginInstance (idInHeavy));
    ASSERT_NE (spyIn, nullptr);

    // Plugin with more than 2 outputs (inCh = 0, outCh = 8).
    const auto idOutHeavy = mgr.loadPlugin (makeSpyDesc (0, 8));
    ASSERT_NE (idOutHeavy, 0u);
    auto* spyOut = dynamic_cast<SpyPlugin*> (mgr.getPluginInstance (idOutHeavy));
    ASSERT_NE (spyOut, nullptr);

    juce::AudioBuffer<float> outBuf (2, 64);
    outBuf.clear();
    juce::MidiBuffer midi;
    mgr.processLiveBlock (outBuf, midi);

    ASSERT_EQ (spyIn->observedNumChannels.size(), 1u);
    EXPECT_GE (spyIn->observedNumChannels[0], 6);
    EXPECT_EQ (spyIn->observedNumSamples[0], 64);
    EXPECT_FALSE (spyIn->sawNonZeroInput);

    ASSERT_EQ (spyOut->observedNumChannels.size(), 1u);
    EXPECT_GE (spyOut->observedNumChannels[0], 8);
    EXPECT_EQ (spyOut->observedNumSamples[0], 64);
    EXPECT_FALSE (spyOut->sawNonZeroInput);

    mgr.unloadPlugin (idOutHeavy);
    mgr.unloadPlugin (idInHeavy);
}

TEST (HostedPluginManager, PrepareAndReleaseAreSafeOffMessageThread)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<SpyPluginFormat>());

    const auto id = mgr.loadPlugin (makeSpyDesc (2, 2));
    ASSERT_NE (id, 0u);
    auto* spy = dynamic_cast<SpyPlugin*> (mgr.getPluginInstance (id));
    ASSERT_NE (spy, nullptr);

    const int initialPrepares = spy->prepareCount.load (std::memory_order_acquire);
    const int initialReleases = spy->releaseCount.load (std::memory_order_acquire);

    // DAWs may call prepareToPlay / releaseResources from non-message threads.
    std::thread worker ([&mgr]
    {
        mgr.prepareToPlay (96'000.0, 256);
        mgr.releaseResources();
    });
    worker.join();

    EXPECT_EQ (mgr.getCurrentSampleRate(), 96'000.0);
    EXPECT_EQ (mgr.getCurrentBlockSize(), 256);
    EXPECT_EQ (spy->prepareCount.load (std::memory_order_acquire), initialPrepares + 1);
    EXPECT_EQ (spy->releaseCount.load (std::memory_order_acquire), initialReleases + 1);
    EXPECT_EQ (spy->lastPrepareSampleRate.load (std::memory_order_acquire), 96'000.0);
    EXPECT_EQ (spy->lastPrepareBlockSize.load  (std::memory_order_acquire), 256);

    mgr.unloadPlugin (id);
}

TEST (PreviewAudioPlayer, MixesAdditivelyAndHonoursOwnerTags)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.prepareToPlay (48'000.0, 128);
    auto& player = mgr.getPreviewPlayer();

    int ownerA = 0;
    int ownerB = 0;

    juce::AudioBuffer<float> clip (2, 64);
    for (int i = 0; i < 64; ++i)
    {
        clip.setSample (0, i, 0.5f);
        clip.setSample (1, i, -0.25f);
    }

    vstdelayest::hosting::PreviewAudioPlayer::PlayOptions opts;
    opts.sampleRate   = 48'000.0;
    opts.startSeconds = 0.0;
    opts.loop         = false;
    player.playBuffer (&ownerA, clip, opts);

    EXPECT_TRUE  (player.isPlaying (&ownerA));
    EXPECT_FALSE (player.isPlaying (&ownerB));

    // Stopping with another owner tag must not stop ownerA.
    player.stop (&ownerB);
    EXPECT_TRUE (player.isPlaying (&ownerA));

    // Pre-fill output buffer with 0.1f so we verify additive mixing.
    juce::AudioBuffer<float> out (2, 128);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            out.setSample (ch, i, 0.1f);

    player.processBlock (out);

    // First 64 samples have clip mixed in; remaining 64 samples are untouched.
    EXPECT_NEAR (out.getSample (0, 0),   0.6f,  1e-5f);
    EXPECT_NEAR (out.getSample (1, 0),  -0.15f, 1e-5f);
    EXPECT_NEAR (out.getSample (0, 63),  0.6f,  1e-5f);
    EXPECT_NEAR (out.getSample (0, 64),  0.1f,  1e-5f);
    EXPECT_NEAR (out.getSample (1, 127), 0.1f,  1e-5f);

    // One-shot clip finished inside the 128-sample block.
    EXPECT_FALSE (player.isPlaying (&ownerA));
}

TEST (PreviewAudioPlayer, ResamplesAndLoopsSubRegion)
{
    vstdelayest::hosting::PreviewAudioPlayer player;
    player.prepareToPlay (48'000.0, 256);

    // Build a 24 kHz ramp [0, 1, 2, ... 239] so 2x upsampling to 48 kHz
    // advances by 0.5 source samples per host sample.
    juce::AudioBuffer<float> clip (1, 240);
    for (int i = 0; i < 240; ++i)
        clip.setSample (0, i, static_cast<float> (i));

    int owner = 0;
    vstdelayest::hosting::PreviewAudioPlayer::PlayOptions opts;
    opts.sampleRate       = 24'000.0;
    opts.startSeconds     = 0.0;
    opts.loop             = true;
    opts.loopStartSeconds = 100.0 / 24'000.0;
    opts.loopEndSeconds   = 110.0 / 24'000.0;  // 10 source samples = 20 host samples

    // Start inside the loop region at sample 100.
    opts.startSeconds = opts.loopStartSeconds;
    player.playBuffer (&owner, clip, opts);

    juce::AudioBuffer<float> out (2, 24);
    out.clear();
    player.processBlock (out);

    // Sample 0 -> source 100.0, sample 1 -> source 100.5, ..., sample 20 -> wraps to 100.0.
    EXPECT_NEAR (out.getSample (0, 0),  100.0f, 1e-4f);
    EXPECT_NEAR (out.getSample (1, 0),  100.0f, 1e-4f);  // mono duplicated to stereo
    EXPECT_NEAR (out.getSample (0, 1),  100.5f, 1e-4f);
    EXPECT_NEAR (out.getSample (0, 20), 100.0f, 1e-4f);
    EXPECT_TRUE (player.isPlaying (&owner));

    player.stop (&owner);
    EXPECT_FALSE (player.isPlaying (&owner));
}

// ── Opt-in integration: VSTDELAYEST_TEST_PLUGIN ──────────────────────────────

TEST (HostedPluginManager, IntegrationLoadAndStateRoundTrip)
{
    const auto pluginPath = getEnvPluginPath();
    if (pluginPath.isEmpty())
        GTEST_SKIP() << "VSTDELAYEST_TEST_PLUGIN env var not set";

    if (! juce::File (pluginPath).exists())
        GTEST_SKIP() << "Plugin path does not exist: " << pluginPath;

    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.prepareToPlay (48000.0, 64);

    auto& fm = mgr.getFormatManager();

    // Look up plugin types in the file (may be > 1 for shells like NI Komplete
    // Kontrol).  We host the first one we find.
    juce::OwnedArray<juce::PluginDescription> descs;
    for (int i = 0; i < fm.getNumFormats(); ++i)
    {
        auto* fmt = fm.getFormat (i);
        fmt->findAllTypesForFile (descs, pluginPath);
        if (! descs.isEmpty())
            break;
    }

    ASSERT_FALSE (descs.isEmpty()) << "No plugin types found in " << pluginPath;

    const auto id = mgr.loadPlugin (*descs.getFirst());
    ASSERT_NE (id, 0u) << "loadPlugin returned 0 for " << descs.getFirst()->name;
    ASSERT_EQ (mgr.getPluginCount(), 1);

    // Render a probe phrase, capture state, unload, reload with state, render
    // the same probe again.  We compare *audio*, not state-blob bytes: many
    // plugins serialise non-deterministic data (allocator addresses, RNG
    // state, timestamps) into their state, so byte-identity is too strict.
    // PRD F1.4 + ARCHITECTURE §11 explicitly call for an RMS-based check.
    juce::AudioBuffer<float> audioBefore;
    ASSERT_NO_THROW (audioBefore = renderProbePhrase (mgr, id));

    const auto state = mgr.captureState (id);
    if (state.getSize() == 0)
    {
        mgr.unloadPlugin (id);
        GTEST_SKIP() << "Plugin returned an empty state blob; cannot test round-trip";
    }

    mgr.unloadPlugin (id);
    EXPECT_EQ (mgr.getPluginCount(), 0);

    const auto id2 = mgr.loadPlugin (*descs.getFirst(), state);
    ASSERT_NE (id2, 0u);

    juce::AudioBuffer<float> audioAfter;
    ASSERT_NO_THROW (audioAfter = renderProbePhrase (mgr, id2));

    ASSERT_EQ (audioBefore.getNumChannels(), audioAfter.getNumChannels());
    ASSERT_EQ (audioBefore.getNumSamples(),  audioAfter.getNumSamples());

    const float rmsBeforeDb = computeRmsDb (audioBefore);
    const float rmsAfterDb  = computeRmsDb (audioAfter);

    // Tolerance of 0.5 dB: tight enough to catch any real divergence (a
    // dropped voice, a wrong filter cutoff) while ignoring tiny numerical
    // noise from voice phase or anti-denormal jitter.
    EXPECT_NEAR (rmsAfterDb, rmsBeforeDb, 0.5f)
        << "Patch RMS differs after state save/restore for plugin '"
        << descs.getFirst()->name << "': "
        << rmsBeforeDb << " dBFS vs " << rmsAfterDb << " dBFS";

    // Informational only: log when state blobs are non-deterministic across
    // load → save round-trips.  Many high-quality plugins (Vital, Kontakt)
    // exhibit this; it does not imply a bug as long as the audio matches.
    const auto state2 = mgr.captureState (id2);
    if (state.getSize() != state2.getSize() || ! (state == state2))
    {
        ::testing::Test::RecordProperty (
            "stateBlobNonDeterministic",
            (juce::String (descs.getFirst()->name) + " ("
             + juce::String (state.getSize()) + " vs "
             + juce::String (state2.getSize()) + " bytes)").toRawUTF8());
    }

    mgr.unloadPlugin (id2);
}
