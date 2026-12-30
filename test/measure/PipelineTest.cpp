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
// Tests for the measurement pipeline.
//
// Always-on tests cover empty-plan handling and direct manifest read/write
// (no plugin needed).  An opt-in integration test gated by
// VSTDELAYEST_TEST_PLUGIN runs a 4-cell plan end-to-end against a real
// plugin, then re-runs to verify resume, then runs again with cancellation
// to verify partial state.

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <memory>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/measure/Pipeline.h>
#include <audio_plugin/measure/Strategies.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/schemas/Manifest.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_pipeline").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }

private:
    juce::File dir;
};

juce::String getEnvPluginPath()
{
    if (const char* env = std::getenv ("VSTDELAYEST_TEST_PLUGIN"))
        return juce::String (juce::CharPointer_UTF8 (env));
    return {};
}

vstdelayest::schemas::Articulation makeSustain (const std::string& name,
                                                  int low, int high, int step)
{
    using namespace vstdelayest::schemas;
    Articulation a;
    a.name  = name;
    a.type  = ArticulationType::Sustain;
    a.range = PlayableRange { low, high, step };
    return a;
}

/** Minimal 16-output mock AudioPluginInstance for Pipeline unit tests.
 *  - Outputs a 440 Hz sine at amplitude 0.5 on channels 0–1 while a
 *    measurement note (>= 48) is held; leaves channels 2–15 silent.
 *  - Starts with 0 latency and updates its reported latency when it receives
 *    keyswitch note-on events (note 24 → 128 samples, note 25 → 512 samples). */
class MockMultiOutPlugin final : public juce::AudioPluginInstance
{
public:
    MockMultiOutPlugin()
        : juce::AudioPluginInstance (
              BusesProperties().withOutput ("Out", juce::AudioChannelSet::discreteChannels (16), true))
    {
        setLatencySamples (0);
    }

    const juce::String getName() const override { return "MockMultiOut"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name             = "MockMultiOut";
        d.pluginFormatName = "MockFormat";
        d.isInstrument     = true;
        d.numOutputChannels = 16;
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr    = sampleRate > 0.0 ? sampleRate : 48'000.0;
        phase = 0.0;
    }
    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer,
                       juce::MidiBuffer&         midi) override
    {
        buffer.clear();
        const int numSamples = buffer.getNumSamples();
        auto it = midi.cbegin();

        for (int i = 0; i < numSamples; ++i)
        {
            while (it != midi.cend() && (*it).samplePosition <= i)
            {
                const auto msg = (*it).getMessage();
                if (msg.isAllNotesOff() || msg.isAllSoundOff())
                {
                    heldNotes = 0;
                }
                else if (msg.isNoteOn())
                {
                    const int note = msg.getNoteNumber();
                    if (note == 24)
                        setLatencySamples (128);
                    else if (note == 25)
                        setLatencySamples (512);
                    else if (note >= 48)
                        ++heldNotes;
                }
                else if (msg.isNoteOff())
                {
                    if (msg.getNoteNumber() >= 48 && heldNotes > 0)
                        --heldNotes;
                }
                ++it;
            }

            if (heldNotes > 0)
            {
                const float sample = 0.5f * std::sin (static_cast<float> (phase));
                phase += 2.0 * juce::MathConstants<double>::pi * 440.0 / sr;
                if (buffer.getNumChannels() > 0) buffer.setSample (0, i, sample);
                if (buffer.getNumChannels() > 1) buffer.setSample (1, i, sample);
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

private:
    double sr        { 48'000.0 };
    double phase     { 0.0 };
    int    heldNotes { 0 };
};

class MockPluginFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "MockFormat"; }
    bool fileMightContainThisPluginType (const juce::String& fileOrIdentifier) override
    {
        return fileOrIdentifier.startsWith ("mock://");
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
        if (desc.pluginFormatName == "MockFormat")
            callback (std::make_unique<MockMultiOutPlugin>(), {});
        else
            callback (nullptr, "unsupported format");
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override
    {
        return false;
    }
};

}  // namespace

// ── Always-on: empty-plan handling ───────────────────────────────────────────

TEST (Pipeline, EmptyPlanProducesEmptyCellList)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;

    measure::Pipeline::Settings s;
    s.outDir   = tmp.root();
    // plan + articulations are default-constructed: zero cells expected.

    measure::Pipeline pipe (s, mgr);
    EXPECT_TRUE (pipe.cells().empty());
}

TEST (Pipeline, RunWithMissingPluginIdFinishesWithoutHang)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;

    measure::Pipeline::Settings s;
    s.outDir   = tmp.root();
    s.measurementDefaults.velocities        = { 80 };
    s.measurementDefaults.repetitions       = 1;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations          = { makeSustain ("sustain", 60, 60, 1) };
    s.pluginId               = 9'999;  // not loaded

    measure::Pipeline pipe (s, mgr);
    pipe.startThread();
    ASSERT_TRUE (pipe.waitForThreadToExit (5'000));

    const auto p = pipe.snapshotProgress();
    EXPECT_TRUE  (p.finished);
    EXPECT_FALSE (p.cancelled);
    // No cells were rendered; pipeline aborted cleanly when it discovered the
    // plugin instance was missing.
    EXPECT_EQ (p.doneCells,   0);
    EXPECT_EQ (p.failedCells, 0);
}

// ── Always-on: Bug 1.2 (multi-out stereo trim + dynamic PDC) ─────────────────

TEST (Pipeline, SliceMainStereoBusMatchesStereoMetricsOnMultiOutBuffer)
{
    using namespace vstdelayest;

    constexpr int sr = 48'000;
    const auto art   = makeSustain ("sustain", 60, 60, 1);

    measure::Cell cell;
    cell.articulationName = art.name;
    cell.midiNote         = 60;
    cell.velocity         = 80;
    cell.repetitionIndex  = 0;

    measure::StrategyConfig cfg;
    cfg.articulation = art;
    cfg.sampleRate   = sr;
    cfg.pdcSamples   = 0;

    const auto strategy = measure::makeStrategy (art.type);
    const auto prepared = strategy->prepare (cell, cfg);

    // Prepend a 1000-sample prefix, then fill [noteOn, noteOff) with a 440 Hz
    // sine at amplitude 0.5 on channels 0–1.  Channels 2–15 remain silent.
    constexpr int prefixSamples = 1'000;
    const int fullLen           = prefixSamples + prepared.totalSamples;

    juce::AudioBuffer<float> stereoFull (2, fullLen);
    juce::AudioBuffer<float> multiOutFull (16, fullLen);
    stereoFull.clear();
    multiOutFull.clear();

    const int onIdx  = prefixSamples + prepared.measurementNoteOnSample;
    const int offIdx = prefixSamples + prepared.measurementNoteOffSample;
    for (int i = onIdx; i < offIdx && i < fullLen; ++i)
    {
        const float s = 0.5f * std::sin (
            2.0f * juce::MathConstants<float>::pi * 440.0f
            * static_cast<float> (i - onIdx) / static_cast<float> (sr));
        for (int ch = 0; ch < 2; ++ch)
        {
            stereoFull.setSample (ch, i, s);
            multiOutFull.setSample (ch, i, s);
        }
    }

    const auto trimmedStereo   = measure::sliceMainStereoBus (stereoFull,   prefixSamples, prepared.totalSamples);
    const auto trimmedMultiOut = measure::sliceMainStereoBus (multiOutFull, prefixSamples, prepared.totalSamples);

    ASSERT_EQ (trimmedStereo.getNumChannels(),   2);
    ASSERT_EQ (trimmedMultiOut.getNumChannels(), 2);
    ASSERT_EQ (trimmedMultiOut.getNumSamples(),  prepared.totalSamples);

    const auto mStereo   = strategy->extract (trimmedStereo,   prepared, cfg);
    const auto mMultiOut = strategy->extract (trimmedMultiOut, prepared, cfg);

    ASSERT_TRUE (mStereo.sustainLevelDbfs.has_value());
    ASSERT_TRUE (mMultiOut.sustainLevelDbfs.has_value());
    EXPECT_NEAR (*mMultiOut.sustainLevelDbfs, *mStereo.sustainLevelDbfs, 1e-4f);
    EXPECT_NEAR (*mMultiOut.sustainLevelDbfs, -9.03f, 0.1f);

    ASSERT_TRUE (mStereo.peakDbfs.has_value());
    ASSERT_TRUE (mMultiOut.peakDbfs.has_value());
    EXPECT_NEAR (*mMultiOut.peakDbfs, *mStereo.peakDbfs, 1e-4f);

    EXPECT_EQ (mMultiOut.timeToThresholdMs,        mStereo.timeToThresholdMs);
    EXPECT_EQ (mMultiOut.timeToNinetyPctSustainMs, mStereo.timeToNinetyPctSustainMs);
    EXPECT_EQ (mMultiOut.timeToSilenceMs,          mStereo.timeToSilenceMs);
    EXPECT_EQ (mMultiOut.sustainOnsetMsByDetector, mStereo.sustainOnsetMsByDetector);
}

TEST (Pipeline, MultiOutPluginNotAttenuatedAndDynamicPdcCaptured)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<MockPluginFormat>());
    mgr.prepareToPlay (48'000.0, 64);

    juce::PluginDescription desc;
    desc.name              = "MockMultiOut";
    desc.pluginFormatName  = "MockFormat";
    desc.fileOrIdentifier  = "mock://multiout";
    desc.isInstrument      = true;
    desc.numOutputChannels = 16;

    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    // Two articulations whose keyswitch prefixes trigger different PDC values
    // (128 samples for art1 via note 24, 512 samples for art2 via note 25).
    auto art1 = makeSustain ("art_ks24", 60, 60, 1);
    art1.prefix.events.push_back (schemas::NoteEvent { 1, 24, 100, 10, {} });
    art1.prefix.settleMs = 20;

    auto art2 = makeSustain ("art_ks25", 60, 60, 1);
    art2.prefix.events.push_back (schemas::NoteEvent { 1, 25, 100, 10, {} });
    art2.prefix.settleMs = 20;

    measure::Pipeline::Settings s;
    s.outDir                                = tmp.root().getChildFile ("run");
    s.measurementDefaults.velocities        = { 80 };
    s.measurementDefaults.repetitions       = 1;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations                         = { art1, art2 };
    s.pluginId                              = pluginId;
    s.pluginName                            = "MockMultiOut";

    measure::Pipeline pipe (s, mgr);
    ASSERT_EQ (pipe.cells().size(), 2u);
    pipe.runSynchronously();

    const auto p = pipe.snapshotProgress();
    EXPECT_TRUE (p.finished);
    EXPECT_EQ   (p.doneCells,   2);
    EXPECT_EQ   (p.failedCells, 0);

    // Manifest should persist the updated PDC (not stale 0 from before render).
    const auto manifestFile = s.outDir.getChildFile ("manifest.yaml");
    ASSERT_TRUE (manifestFile.existsAsFile());
    const auto m = io::YamlIO::load (manifestFile).as<schemas::Manifest>();
    ASSERT_EQ (m.cells.size(), 2u);
    EXPECT_EQ (m.pdcSamples, 512);

    // Verify per-cell PDC and unattenuated sustain level (~ -9.03 dBFS for
    // 0.5-amplitude stereo sine; would be ~ -18.06 dBFS if averaged over 16 ch).
    juce::WavAudioFormat wavFormat;
    const int expectedPdc[2] = { 128, 512 };
    for (std::size_t i = 0; i < 2; ++i)
    {
        const auto wavFile  = s.outDir.getChildFile (juce::String (m.cells[i].audioPath));
        const auto featFile = s.outDir.getChildFile (juce::String (m.cells[i].featuresPath));
        ASSERT_TRUE (wavFile.existsAsFile());
        ASSERT_TRUE (featFile.existsAsFile());

        std::unique_ptr<juce::AudioFormatReader> reader (
            wavFormat.createReaderFor (wavFile.createInputStream().release(), true));
        ASSERT_NE (reader, nullptr);
        EXPECT_EQ (reader->numChannels, 2u);

        const auto node = io::YamlIO::load (featFile);
        EXPECT_EQ (node["pdc_samples"].as<int>(), expectedPdc[i]);

        const auto sustainDbfs = node["metrics"]["sustain_level_dbfs"].as<float>();
        EXPECT_NEAR (sustainDbfs, -9.03f, 0.15f);
    }

    mgr.unloadPlugin (pluginId);
}

// ── Always-on: Proposal 3.5 (adaptive tail trim + inter-cell reverb flush) ───

namespace
{

class MockReverbPlugin final : public juce::AudioPluginInstance
{
public:
    explicit MockReverbPlugin (double decayTauSecIn)
        : juce::AudioPluginInstance (
              BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          decayTauSec (decayTauSecIn)
    {
    }

    const juce::String getName() const override { return "MockReverb"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name              = "MockReverb";
        d.pluginFormatName  = "MockReverbFormat";
        d.isInstrument      = true;
        d.numOutputChannels = 2;
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr = sampleRate > 0.0 ? sampleRate : 48'000.0;
    }
    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer,
                       juce::MidiBuffer&         midi) override
    {
        buffer.clear();
        const int numSamples = buffer.getNumSamples();
        auto it = midi.cbegin();

        for (int i = 0; i < numSamples; ++i)
        {
            while (it != midi.cend() && (*it).samplePosition <= i)
            {
                const auto msg = (*it).getMessage();
                if (msg.isNoteOn())
                {
                    held = true;
                    env  = 0.5;
                }
                else if (msg.isNoteOff() || msg.isAllNotesOff() || msg.isAllSoundOff())
                {
                    held = false;
                    if (decayTauSec <= 0.0)
                        env = 0.0;
                }
                ++it;
            }

            if (held)
            {
                env = 0.5;
            }
            else if (decayTauSec > 0.0 && env > 1e-9)
            {
                env *= std::exp (-1.0 / (decayTauSec * sr));
            }

            if (env > 1e-9)
            {
                const float s = static_cast<float> (env * std::sin (phase));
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

private:
    double decayTauSec { 0.0 };
    double sr          { 48'000.0 };
    double phase       { 0.0 };
    bool   held        { false };
    double env         { 0.0 };
};

class MockReverbFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "MockReverbFormat"; }
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("mockrev://"); }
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
        if (desc.fileOrIdentifier == "mockrev://dry")
            cb (std::make_unique<MockReverbPlugin> (0.0), {});
        else if (desc.fileOrIdentifier == "mockrev://wet")
            cb (std::make_unique<MockReverbPlugin> (0.25), {});
        else
            cb (nullptr, "unsupported");
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
};

}  // namespace

TEST (Pipeline, AdaptiveEarlyStopTrimsDryShortCellAndPreservesMetrics)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<MockReverbFormat>());
    mgr.prepareToPlay (48'000.0, 64);

    juce::PluginDescription desc;
    desc.name              = "MockReverb";
    desc.pluginFormatName  = "MockReverbFormat";
    desc.fileOrIdentifier  = "mockrev://dry";
    desc.isInstrument      = true;
    desc.numOutputChannels = 2;

    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    schemas::Articulation art;
    art.name  = "stacc";
    art.type  = schemas::ArticulationType::Short;
    art.range = schemas::PlayableRange { 60, 60, 1 };

    measure::Pipeline::Settings s;
    s.outDir                                = tmp.root().getChildFile ("run-dry");
    s.measurementDefaults.velocities        = { 100 };
    s.measurementDefaults.repetitions       = 1;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations                         = { art };
    s.pluginId                              = pluginId;

    measure::Pipeline pipe (s, mgr);
    pipe.runSynchronously();

    const auto p = pipe.snapshotProgress();
    EXPECT_EQ (p.doneCells,   1);
    EXPECT_EQ (p.failedCells, 0);

    const auto m = io::YamlIO::load (s.outDir.getChildFile ("manifest.yaml")).as<schemas::Manifest>();
    ASSERT_EQ (m.cells.size(), 1u);

    juce::WavAudioFormat wavFormat;
    const auto wavFile = s.outDir.getChildFile (juce::String (m.cells[0].audioPath));
    std::unique_ptr<juce::AudioFormatReader> reader (
        wavFormat.createReaderFor (wavFile.createInputStream().release(), true));
    ASSERT_NE (reader, nullptr);

    // Un-trimmed ShortStrategy totalSamples is 1100 ms (52,800 samples);
    // dry early-stop should trim around ~500 ms (24,000 samples).
    EXPECT_LT (reader->lengthInSamples, 35'000);
    EXPECT_GT (reader->lengthInSamples, 20'000);

    const auto feat = io::YamlIO::load (s.outDir.getChildFile (juce::String (m.cells[0].featuresPath)));
    EXPECT_TRUE (feat["metrics"]["time_to_peak_ms"].IsDefined());
    EXPECT_TRUE (feat["metrics"]["time_to_threshold_ms"].IsDefined());

    mgr.unloadPlugin (pluginId);
}

TEST (Pipeline, StepOneCellFlushesManifestBeforeReturningFalse)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<MockReverbFormat>());
    mgr.prepareToPlay (48'000.0, 64);

    juce::PluginDescription desc;
    desc.name              = "MockReverb";
    desc.pluginFormatName  = "MockReverbFormat";
    desc.fileOrIdentifier  = "mockrev://dry";
    desc.isInstrument      = true;
    desc.numOutputChannels = 2;

    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    schemas::Articulation art;
    art.name  = "stacc";
    art.type  = schemas::ArticulationType::Short;
    art.range = schemas::PlayableRange { 60, 62, 2 };  // 2 cells (< batch flush threshold)

    measure::Pipeline::Settings s;
    s.outDir                                = tmp.root().getChildFile ("run-stepped");
    s.measurementDefaults.velocities        = { 100 };
    s.measurementDefaults.repetitions       = 1;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations                         = { art };
    s.pluginId                              = pluginId;

    // Drive Pipeline via stepOneCell() exactly as MeasurePage::scheduleNextStep()
    // does, and verify manifest.yaml is ALREADY flushed on disk BEFORE the
    // Pipeline object is destroyed (so MeasurePage's auto-analysis finds it).
    measure::Pipeline pipe (s, mgr);
    ASSERT_EQ (pipe.cells().size(), 2u);
    EXPECT_TRUE  (pipe.stepOneCell());
    EXPECT_FALSE (pipe.stepOneCell());

    const auto p = pipe.snapshotProgress();
    EXPECT_TRUE (p.finished);
    EXPECT_EQ   (p.doneCells, 2);

    const auto manifestFile = s.outDir.getChildFile ("manifest.yaml");
    ASSERT_TRUE (manifestFile.existsAsFile());
    const auto m = io::YamlIO::load (manifestFile).as<schemas::Manifest>();
    EXPECT_EQ (m.cells.size(), 2u);
    EXPECT_FALSE (m.finishedAt.empty());

    mgr.unloadPlugin (pluginId);
}

TEST (Pipeline, FlushesReverbBetweenCellsToPreventBleed)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<MockReverbFormat>());
    mgr.prepareToPlay (48'000.0, 64);

    juce::PluginDescription desc;
    desc.name              = "MockReverb";
    desc.pluginFormatName  = "MockReverbFormat";
    desc.fileOrIdentifier  = "mockrev://wet";
    desc.isInstrument      = true;
    desc.numOutputChannels = 2;

    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    schemas::Articulation art;
    art.name  = "stacc_wet";
    art.type  = schemas::ArticulationType::Short;
    art.range = schemas::PlayableRange { 60, 62, 2 };  // 2 cells

    measure::Pipeline::Settings s;
    s.outDir                                = tmp.root().getChildFile ("run-wet");
    s.measurementDefaults.velocities        = { 100 };
    s.measurementDefaults.repetitions       = 1;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations                         = { art };
    s.pluginId                              = pluginId;

    measure::Pipeline pipe (s, mgr);
    ASSERT_EQ (pipe.cells().size(), 2u);
    pipe.runSynchronously();

    const auto m = io::YamlIO::load (s.outDir.getChildFile ("manifest.yaml")).as<schemas::Manifest>();
    ASSERT_EQ (m.cells.size(), 2u);

    // Read cell 2's WAV and verify its pre-roll (first 90 ms before note-on at 100 ms)
    // is silent (< -60 dBFS), proving cell 1's reverb tail was flushed before cell 2!
    juce::WavAudioFormat wavFormat;
    const auto wav2 = s.outDir.getChildFile (juce::String (m.cells[1].audioPath));
    std::unique_ptr<juce::AudioFormatReader> reader (
        wavFormat.createReaderFor (wav2.createInputStream().release(), true));
    ASSERT_NE (reader, nullptr);

    constexpr int preRollSamples = 48'000 * 90 / 1000;
    juce::AudioBuffer<float> buf (static_cast<int> (reader->numChannels), preRollSamples);
    reader->read (&buf, 0, preRollSamples, 0, true, true);

    double sumSq = 0.0;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
    {
        const float* d = buf.getReadPointer (ch);
        for (int i = 0; i < preRollSamples; ++i)
            sumSq += static_cast<double> (d[i]) * static_cast<double> (d[i]);
    }
    const double rms = std::sqrt (sumSq / (static_cast<double> (buf.getNumChannels()) * preRollSamples));
    const double db  = (rms > 0.0) ? (20.0 * std::log10 (rms)) : -200.0;
    EXPECT_LT (db, -60.0) << "Cell 1 reverb bled into cell 2 pre-roll: " << db << " dBFS";

    mgr.unloadPlugin (pluginId);
}

TEST (Pipeline, AdaptiveRepetitionsPrunesIdenticalBurstsAndResumesCleanly)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<MockPluginFormat>());
    mgr.prepareToPlay (48'000.0, 256);

    juce::PluginDescription desc;
    desc.name              = "MockMultiOut";
    desc.pluginFormatName  = "MockFormat";
    desc.fileOrIdentifier  = "mock://multiout";
    desc.isInstrument      = true;
    desc.numOutputChannels = 16;

    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    // 12 notes x 1 velocity x 3 reps = 36 cells (12 bursts).
    // MockMultiOut produces identical deterministic onsets across reps:
    //   - first 8 bursts (pilot): 8 x 3 = 24 cells rendered
    //   - remaining 4 bursts (j=0..3): 4 x 1 = 4 rendered, 4 x 2 = 8 pruned.
    schemas::Articulation art;
    art.name                = "short_adapt";
    art.type                = schemas::ArticulationType::Short;
    art.range               = schemas::PlayableRange { 60, 71, 1 };
    art.adaptiveRepetitions = true;

    measure::Pipeline::Settings s;
    s.outDir                                = tmp.root().getChildFile ("run-adapt");
    s.measurementDefaults.velocities        = { 100 };
    s.measurementDefaults.repetitions       = 3;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations                         = { art };
    s.pluginId                              = pluginId;
    s.blockSize                             = 256;

    {
        measure::Pipeline pipe (s, mgr);
        ASSERT_EQ (pipe.cells().size(), 36u);
        pipe.runSynchronously();

        const auto p = pipe.snapshotProgress();
        EXPECT_TRUE (p.finished);
        EXPECT_EQ   (p.totalCells,  36);
        EXPECT_EQ   (p.doneCells,   28);
        EXPECT_EQ   (p.prunedCells,  8);
        EXPECT_EQ   (p.failedCells,  0);

        const auto m = io::YamlIO::load (s.outDir.getChildFile ("manifest.yaml")).as<schemas::Manifest>();
        ASSERT_EQ (m.cells.size(), 36u);
        int doneCnt = 0, prunedCnt = 0;
        for (const auto& c : m.cells)
        {
            if (c.status == schemas::CellStatus::Done)
            {
                ++doneCnt;
                EXPECT_TRUE (s.outDir.getChildFile (juce::String (c.featuresPath)).existsAsFile());
            }
            else if (c.status == schemas::CellStatus::Pruned)
            {
                ++prunedCnt;
                EXPECT_TRUE (c.audioPath.empty());
                EXPECT_TRUE (c.featuresPath.empty());
                EXPECT_FALSE (s.outDir.getChildFile ("features")
                                      .getChildFile (juce::String (c.cellId) + ".yaml")
                                      .existsAsFile());
            }
        }
        EXPECT_EQ (doneCnt,   28);
        EXPECT_EQ (prunedCnt,  8);

        const auto adaptFile = s.outDir.getChildFile ("adaptive_repetitions.yaml");
        ASSERT_TRUE (adaptFile.existsAsFile());
        const auto states = measure::loadAdaptiveRepetitionsFile (adaptFile);
        ASSERT_EQ (states.count ("short_adapt"), 1u);
        EXPECT_EQ (states.at ("short_adapt").decision, measure::RepDecision::Reduced);
        EXPECT_EQ (states.at ("short_adapt").pruned, 8);
    }

    // Resume: both Done and Pruned cells are treated as already done -> 0 re-renders.
    {
        measure::Pipeline pipe (s, mgr);
        pipe.runSynchronously();
        const auto p = pipe.snapshotProgress();
        EXPECT_EQ (p.doneCells,    0);
        EXPECT_EQ (p.prunedCells,  0);
        EXPECT_EQ (p.skippedCells, 36);
    }

    mgr.unloadPlugin (pluginId);
}

// ── Opt-in integration: VSTDELAYEST_TEST_PLUGIN ──────────────────────────────

TEST (Pipeline, IntegrationFourCellPlanThenResumeThenCancel)
{
    const auto pluginPath = getEnvPluginPath();
    if (pluginPath.isEmpty())
        GTEST_SKIP() << "VSTDELAYEST_TEST_PLUGIN env var not set";
    if (! juce::File (pluginPath).exists())
        GTEST_SKIP() << "Plugin path does not exist: " << pluginPath;

    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    mgr.prepareToPlay (48'000.0, 64);

    auto& fm = mgr.getFormatManager();
    juce::OwnedArray<juce::PluginDescription> descs;
    for (int i = 0; i < fm.getNumFormats(); ++i)
    {
        fm.getFormat (i)->findAllTypesForFile (descs, pluginPath);
        if (! descs.isEmpty()) break;
    }
    ASSERT_FALSE (descs.isEmpty());

    const auto pluginId = mgr.loadPlugin (*descs.getFirst());
    ASSERT_NE (pluginId, 0u);

    // Build a 4-cell plan: 2 articulations × 2 notes × 1 velocity × 1 rep.
    auto art1 = makeSustain ("a", 60, 62, 2);
    auto art2 = makeSustain ("b", 60, 62, 2);

    measure::Pipeline::Settings s;
    s.outDir   = tmp.root().getChildFile ("run");
    s.measurementDefaults.velocities        = { 80 };
    s.measurementDefaults.repetitions       = 1;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations          = { art1, art2 };
    s.pluginId               = pluginId;
    s.pluginName             = descs.getFirst()->name.toStdString();
    s.pluginPath             = pluginPath.toStdString();

    // ── Phase 1: full run ────────────────────────────────────────────────────
    // Use runSynchronously instead of startThread because some hosted plugins
    // (Vital is one) hang when processBlock is invoked from a generic JUCE
    // worker thread.  In production the UI runs the pipeline on a thread that
    // has the message-thread guarantee via JUCE's MessageManager::Lock; tests
    // here just call run() directly to keep the integration test focused on
    // the pipeline's per-cell logic, not its thread-pool wiring.
    {
        measure::Pipeline pipe (s, mgr);
        ASSERT_EQ (pipe.cells().size(), 4u);
        pipe.runSynchronously();

        const auto p = pipe.snapshotProgress();
        EXPECT_TRUE (p.finished);
        EXPECT_EQ   (p.totalCells,   4);
        EXPECT_EQ   (p.doneCells,    4);
        EXPECT_EQ   (p.failedCells,  0);
        EXPECT_EQ   (p.skippedCells, 0);

        const auto manifestFile = s.outDir.getChildFile ("manifest.yaml");
        ASSERT_TRUE (manifestFile.existsAsFile());
        const auto m = io::YamlIO::load (manifestFile).as<schemas::Manifest>();
        ASSERT_EQ (m.cells.size(), 4u);
        for (const auto& c : m.cells)
            EXPECT_EQ (c.status, schemas::CellStatus::Done);

        // Every WAV + features file landed in the right place.
        for (const auto& c : m.cells)
        {
            EXPECT_TRUE (s.outDir.getChildFile (juce::String (c.audioPath))   .existsAsFile());
            EXPECT_TRUE (s.outDir.getChildFile (juce::String (c.featuresPath)).existsAsFile());
        }
    }

    // ── Phase 2: re-run is a no-op (resume) ──────────────────────────────────
    {
        measure::Pipeline pipe (s, mgr);
        pipe.runSynchronously();

        const auto p = pipe.snapshotProgress();
        EXPECT_EQ (p.doneCells,    0);
        EXPECT_EQ (p.skippedCells, 4);
    }

    // ── Phase 3: cancel after the second cell ────────────────────────────────
    {
        // Use a fresh out dir so the resume path doesn't short-circuit.
        s.outDir = tmp.root().getChildFile ("run-cancel");

        measure::Pipeline pipe (s, mgr);
        std::atomic<int> completedThisRun { 0 };
        pipe.onCellComplete = [&] (const std::string&, schemas::CellStatus st)
        {
            if (st == schemas::CellStatus::Done
                && completedThisRun.fetch_add (1, std::memory_order_acq_rel) == 1)
                pipe.cancel();   // cancel after the 2nd done cell
        };
        pipe.runSynchronously();

        const auto p = pipe.snapshotProgress();
        EXPECT_TRUE (p.finished);
        EXPECT_TRUE (p.cancelled);
        EXPECT_EQ   (p.doneCells, 2);
        EXPECT_LT   (p.doneCells, p.totalCells);

        const auto manifestFile = s.outDir.getChildFile ("manifest.yaml");
        ASSERT_TRUE (manifestFile.existsAsFile());
        const auto m = io::YamlIO::load (manifestFile).as<schemas::Manifest>();
        EXPECT_EQ (m.cells.size(), 2u);
        for (const auto& c : m.cells)
            EXPECT_EQ (c.status, schemas::CellStatus::Done);
    }

    mgr.unloadPlugin (pluginId);
}

TEST (Pipeline, SkipsWarmupDiskWritesAndAutoRetriesColdSilentCells)
{
    using namespace vstdelayest;

    // Mock plugin whose note 64 simulates a purged/lazy-loaded sample: silent
    // on its very first Note-On trigger, audible (-6 dBFS) from trigger #2 on.
    class ColdLoadPlugin final : public juce::AudioPluginInstance
    {
    public:
        ColdLoadPlugin()
            : AudioPluginInstance (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true))
        {}
        const juce::String getName() const override { return "ColdLoad"; }
        void fillInPluginDescription (juce::PluginDescription& d) const override
        {
            d.name              = "ColdLoad";
            d.pluginFormatName  = "ColdLoadFmt";
            d.fileOrIdentifier  = "cold://synth";
            d.isInstrument      = true;
            d.numOutputChannels = 2;
        }
        void prepareToPlay (double s, int) override { sr = s > 0.0 ? s : 48'000.0; }
        void releaseResources() override {}
        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
        {
            buffer.clear();
            auto it = midi.cbegin();
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                while (it != midi.cend() && (*it).samplePosition <= i)
                {
                    const auto msg = (*it).getMessage();
                    if (msg.isAllNotesOff() || msg.isAllSoundOff())
                        sounding = false;
                    else if (msg.isNoteOn())
                    {
                        const int note = msg.getNoteNumber();
                        const int cnt  = ++triggersByNote[note];
                        sounding       = !(note == 64 && cnt == 1);
                        phase          = 0.0;
                    }
                    else if (msg.isNoteOff())
                        sounding = false;
                    ++it;
                }
                if (sounding)
                {
                    const float smp = 0.5f * static_cast<float> (std::sin (phase));
                    phase += juce::MathConstants<double>::twoPi * 440.0 / sr;
                    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                        buffer.setSample (ch, i, smp);
                }
            }
        }
        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return true; }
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
    private:
        double sr { 48'000.0 };
        double phase { 0.0 };
        bool sounding { false };
        std::map<int, int> triggersByNote;
    };

    class ColdLoadFormat final : public juce::AudioPluginFormat
    {
    public:
        juce::String getName() const override { return "ColdLoadFmt"; }
        bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("cold://"); }
        juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
        bool canScanForPlugins() const override { return false; }
        bool isTrivialToScan() const override { return true; }
        void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
        bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
        juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
        bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
        juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    protected:
        void createPluginInstance (const juce::PluginDescription&, double sr, int bs, PluginCreationCallback cb) override
        {
            auto inst = std::make_unique<ColdLoadPlugin>();
            inst->prepareToPlay (sr, bs);
            cb (std::move (inst), {});
        }
        bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
    };

    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<ColdLoadFormat>());
    mgr.prepareToPlay (48'000.0, 256);

    juce::PluginDescription desc;
    desc.name              = "ColdLoad";
    desc.pluginFormatName  = "ColdLoadFmt";
    desc.fileOrIdentifier  = "cold://synth";
    desc.isInstrument      = true;
    desc.numOutputChannels = 2;

    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    // Part 1: Explicit warmup_repetitions=1 skips writing warmup WAV/YAML to disk.
    {
        measure::Pipeline::Settings s;
        s.outDir        = tmp.root().getChildFile ("run-warmup-no-disk");
        s.pluginId      = pluginId;
        s.sampleRate    = 48'000;
        s.blockSize     = 256;
        s.articulations = { makeSustain ("sus", 60, 60, 1) };
        s.measurementDefaults.velocities        = { 80 };
        s.measurementDefaults.cc1Values         = { 80 };
        s.measurementDefaults.cc11Values        = { 127 };
        s.measurementDefaults.repetitions       = 1;
        s.measurementDefaults.warmupRepetitions = 1;

        measure::Pipeline pipe (s, mgr);
        pipe.runSynchronously();

        const auto audioFiles = s.outDir.getChildFile ("audio")
                                    .findChildFiles (juce::File::findFiles, false, "*.wav");
        const auto featFiles  = s.outDir.getChildFile ("features")
                                    .findChildFiles (juce::File::findFiles, false, "*.yaml");
        EXPECT_EQ (audioFiles.size(), 1);
        EXPECT_EQ (featFiles.size(),  1);
        EXPECT_FALSE (audioFiles[0].getFileName().contains ("__warmup"));
        EXPECT_FALSE (featFiles[0].getFileName().contains ("__warmup"));
    }

    // Part 2: warmup_repetitions=0 auto-retries note 64 (silent on trigger #1)
    // and records an audible peak on disk.
    {
        measure::Pipeline::Settings s;
        s.outDir        = tmp.root().getChildFile ("run-cold-retry");
        s.pluginId      = pluginId;
        s.sampleRate    = 48'000;
        s.blockSize     = 256;
        s.articulations = { makeSustain ("sus", 60, 64, 4) };
        s.measurementDefaults.velocities        = { 80 };
        s.measurementDefaults.cc1Values         = { 80 };
        s.measurementDefaults.cc11Values        = { 127 };
        s.measurementDefaults.repetitions       = 1;
        s.measurementDefaults.warmupRepetitions = 0;

        measure::Pipeline pipe (s, mgr);
        pipe.runSynchronously();

        const auto feat64 = s.outDir.getChildFile ("features/sus__n64__v80__c1_80__c11_127__r0.yaml");
        ASSERT_TRUE (feat64.existsAsFile());
        const auto node = io::YamlIO::load (feat64);
        EXPECT_GT (node["metrics"]["peak_dbfs"].as<double>(), -20.0);
    }

    mgr.unloadPlugin (pluginId);
}
