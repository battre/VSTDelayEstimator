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

#include <cmath>
#include <cstdlib>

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
