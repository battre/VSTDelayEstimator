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

#include <cmath>
#include <cstdlib>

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
