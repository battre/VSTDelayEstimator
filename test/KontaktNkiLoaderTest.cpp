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
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <audio_plugin/hosting/KontaktNkiLoader.h>
#include <audio_plugin/hosting/NksPresetLoader.h>

namespace
{

void appendUint32LE (std::vector<std::uint8_t>& buf, std::uint32_t v)
{
    buf.push_back (static_cast<std::uint8_t> (v & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> ((v >> 8) & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> ((v >> 16) & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> ((v >> 24) & 0xFFu));
}

void writeUint32LEAt (std::vector<std::uint8_t>& buf, std::size_t pos, std::uint32_t v)
{
    buf[pos + 0] = static_cast<std::uint8_t> (v & 0xFFu);
    buf[pos + 1] = static_cast<std::uint8_t> ((v >> 8) & 0xFFu);
    buf[pos + 2] = static_cast<std::uint8_t> ((v >> 16) & 0xFFu);
    buf[pos + 3] = static_cast<std::uint8_t> ((v >> 24) & 0xFFu);
}

struct RiffChunkSpec
{
    char                      id[4];
    std::vector<std::uint8_t> payload;
};

std::vector<std::uint8_t> buildSyntheticNksRiff (const std::vector<RiffChunkSpec>& chunks)
{
    std::vector<std::uint8_t> buf;
    buf.insert (buf.end(), { 'R', 'I', 'F', 'F' });
    appendUint32LE (buf, 0);  // placeholder for RIFF size
    buf.insert (buf.end(), { 'N', 'I', 'K', 'S' });

    for (const auto& c : chunks)
    {
        buf.insert (buf.end(), c.id, c.id + 4);
        appendUint32LE (buf, static_cast<std::uint32_t> (c.payload.size()));
        buf.insert (buf.end(), c.payload.begin(), c.payload.end());
        if ((c.payload.size() & 1u) != 0u)
            buf.push_back (0x00);  // RIFF word-alignment pad byte
    }

    writeUint32LEAt (buf, 4, static_cast<std::uint32_t> (buf.size() - 8u));
    return buf;
}

std::vector<std::uint8_t> makePchkPayload (std::uint32_t                    version,
                                           const std::vector<std::uint8_t>& state)
{
    std::vector<std::uint8_t> out;
    appendUint32LE (out, version);
    out.insert (out.end(), state.begin(), state.end());
    return out;
}

class MockNksPlugin final : public juce::AudioPluginInstance
{
public:
    explicit MockNksPlugin (juce::String formatName)
        : juce::AudioPluginInstance (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          pluginFormat (std::move (formatName))
    {}

    const juce::String getName() const override { return "MockKontakt"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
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
    void setStateInformation (const void* data, int sizeInBytes) override
    {
        capturedState.replaceAll (data, static_cast<std::size_t> (sizeInBytes));
        ++setStateCalls;
    }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name             = "MockKontakt";
        d.pluginFormatName = pluginFormat;
    }

    juce::String      pluginFormat;
    juce::MemoryBlock capturedState;
    int               setStateCalls { 0 };
};

}  // namespace

// ── NKS RIFF PCHK Parser Tests ───────────────────────────────────────────────

TEST (NksPresetLoader, ParsesOddLengthNisiPaddingAndPchk)
{
    using namespace vstdelayest::hosting;

    // NISI has 5 bytes (odd!) to verify RIFF 2-byte word-alignment padding is skipped
    // before reading NICA and PCHK.
    const std::vector<std::uint8_t> nisiBytes  { 0x81, 0xA4, 'n', 'a', 'm' };
    const std::vector<std::uint8_t> nicaBytes  { 0x01, 0x02, 0x03, 0x04 };
    const std::vector<std::uint8_t> stateBytes { 0xDE, 0xAD, 0xBE, 0xEF, 0x42, 0x99, 0x11 };

    const auto raw = buildSyntheticNksRiff ({
        { { 'N', 'I', 'S', 'I' }, nisiBytes },
        { { 'N', 'I', 'C', 'A' }, nicaBytes },
        { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, stateBytes) }
    });

    NksPresetData parsed;
    std::string err;
    ASSERT_TRUE (parseNksPresetBytes (raw.data(), raw.size(), parsed, err)) << err;
    EXPECT_TRUE (err.empty());
    EXPECT_EQ (parsed.pchkVersion, 1u);
    EXPECT_EQ (parsed.pluginState, stateBytes);
    EXPECT_EQ (parsed.nisiMetadata, nisiBytes);
    EXPECT_EQ (parsed.nicaMetadata, nicaBytes);
}

TEST (NksPresetLoader, ParsesMinimalPchkOnlyAndDiskRoundTrip)
{
    using namespace vstdelayest::hosting;

    const std::vector<std::uint8_t> stateBytes { 0x10, 0x20, 0x30, 0x40, 0x50 };
    const auto raw = buildSyntheticNksRiff ({
        { { 'P', 'C', 'H', 'K' }, makePchkPayload (2u, stateBytes) }
    });

    const auto tmpFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("vde_test_" + juce::Uuid().toString() + ".nksn");
    ASSERT_TRUE (tmpFile.replaceWithData (raw.data(), raw.size()));

    NksPresetData parsed;
    std::string err;
    ASSERT_TRUE (loadNksPresetFile (tmpFile, parsed, err)) << err;
    EXPECT_EQ (parsed.pchkVersion, 2u);
    EXPECT_EQ (parsed.pluginState, stateBytes);
    EXPECT_TRUE (parsed.nisiMetadata.empty());
    EXPECT_TRUE (parsed.nicaMetadata.empty());

    tmpFile.deleteFile();

    // Non-existent file fails cleanly
    EXPECT_FALSE (loadNksPresetFile (tmpFile, parsed, err));
    EXPECT_FALSE (err.empty());
}

TEST (NksPresetLoader, ApplyToPluginHandlesVst3WrappingAndRawFormats)
{
    using namespace vstdelayest::hosting;

    NksPresetData preset;
    preset.pchkVersion = 1u;
    preset.pluginState = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE };

    // 1. VST3 plugin receives <VST3PluginState><IComponent>...</IComponent></VST3PluginState>
    MockNksPlugin vst3Plugin ("VST3");
    std::string err;
    ASSERT_TRUE (applyNksPresetToPlugin (vst3Plugin, preset, err)) << err;
    EXPECT_EQ (vst3Plugin.setStateCalls, 1);

    auto xml = juce::AudioProcessor::getXmlFromBinary (
        vst3Plugin.capturedState.getData(),
        static_cast<int> (vst3Plugin.capturedState.getSize()));
    ASSERT_NE (xml, nullptr);
    EXPECT_EQ (xml->getTagName(), "VST3PluginState");

    auto* compEl = xml->getChildByName ("IComponent");
    ASSERT_NE (compEl, nullptr);
    juce::MemoryBlock decodedComp;
    ASSERT_TRUE (decodedComp.fromBase64Encoding (compEl->getAllSubText()));
    ASSERT_EQ (decodedComp.getSize(), preset.pluginState.size());
    EXPECT_EQ (std::memcmp (decodedComp.getData(), preset.pluginState.data(), preset.pluginState.size()), 0);

    // 2. VST3 plugin with already-wrapped JUCE binary XML passes through unchanged
    NksPresetData preWrapped;
    preWrapped.pchkVersion = 1u;
    preWrapped.pluginState.assign (
        static_cast<const std::uint8_t*> (vst3Plugin.capturedState.getData()),
        static_cast<const std::uint8_t*> (vst3Plugin.capturedState.getData()) + vst3Plugin.capturedState.getSize());

    MockNksPlugin vst3Plugin2 ("VST3");
    ASSERT_TRUE (applyNksPresetToPlugin (vst3Plugin2, preWrapped, err)) << err;
    EXPECT_EQ (vst3Plugin2.capturedState.getSize(), preWrapped.pluginState.size());
    EXPECT_EQ (std::memcmp (vst3Plugin2.capturedState.getData(), preWrapped.pluginState.data(), preWrapped.pluginState.size()), 0);

    // 3. Non-VST3 plugin (e.g. AudioUnit) receives raw PCHK state bytes directly
    MockNksPlugin auPlugin ("AudioUnit");
    ASSERT_TRUE (applyNksPresetToPlugin (auPlugin, preset, err)) << err;
    EXPECT_EQ (auPlugin.setStateCalls, 1);
    ASSERT_EQ (auPlugin.capturedState.getSize(), preset.pluginState.size());
    EXPECT_EQ (std::memcmp (auPlugin.capturedState.getData(), preset.pluginState.data(), preset.pluginState.size()), 0);

    // 4. Empty plugin state is rejected cleanly
    NksPresetData emptyPreset;
    EXPECT_FALSE (applyNksPresetToPlugin (vst3Plugin, emptyPreset, err));
    EXPECT_FALSE (err.empty());
}

TEST (NksPresetLoader, RejectsMalformedAndOverflowInputs)
{
    using namespace vstdelayest::hosting;

    NksPresetData parsed;
    std::string err;

    // 1. Too short / null
    EXPECT_FALSE (parseNksPresetBytes (nullptr, 0, parsed, err));
    const std::vector<std::uint8_t> shortBuf (8, 0);
    EXPECT_FALSE (parseNksPresetBytes (shortBuf.data(), shortBuf.size(), parsed, err));

    // 2. Bad "RIFF" magic
    auto badRiff = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, { 1, 2 }) } });
    badRiff[0] = 'X';
    EXPECT_FALSE (parseNksPresetBytes (badRiff.data(), badRiff.size(), parsed, err));

    // 3. Bad "NIKS" form type
    auto badNiks = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, { 1, 2 }) } });
    badNiks[11] = 'X';
    EXPECT_FALSE (parseNksPresetBytes (badNiks.data(), badNiks.size(), parsed, err));

    // 4. RIFF size < 4
    auto tinyRiffSize = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, { 1, 2 }) } });
    writeUint32LEAt (tinyRiffSize, 4, 2u);
    EXPECT_FALSE (parseNksPresetBytes (tinyRiffSize.data(), tinyRiffSize.size(), parsed, err));

    // 5. RIFF size exceeds buffer
    auto oobRiffSize = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, { 1, 2 }) } });
    writeUint32LEAt (oobRiffSize, 4, 99999u);
    EXPECT_FALSE (parseNksPresetBytes (oobRiffSize.data(), oobRiffSize.size(), parsed, err));

    // 6. Missing PCHK chunk
    auto noPchk = buildSyntheticNksRiff ({ { { 'N', 'I', 'S', 'I' }, { 1, 2, 3, 4 } } });
    EXPECT_FALSE (parseNksPresetBytes (noPchk.data(), noPchk.size(), parsed, err));

    // 7. PCHK with < 4 bytes
    auto shortPchk = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, { 0x01, 0x00, 0x00 } } });
    EXPECT_FALSE (parseNksPresetBytes (shortPchk.data(), shortPchk.size(), parsed, err));

    // 8. Truncated chunk payload (claim 100 bytes when only 6 exist)
    auto truncPayload = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, { 1, 2 }) } });
    writeUint32LEAt (truncPayload, 16, 100u);
    EXPECT_FALSE (parseNksPresetBytes (truncPayload.data(), truncPayload.size(), parsed, err));

    // 9. UINT32_MAX chunk size overflow
    auto overflowChunk = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, { 1, 2 }) } });
    writeUint32LEAt (overflowChunk, 16, std::numeric_limits<std::uint32_t>::max());
    EXPECT_FALSE (parseNksPresetBytes (overflowChunk.data(), overflowChunk.size(), parsed, err));

    // 10. Truncated sub-chunk header (trailing 4 bytes inside RIFF size)
    auto truncSubHdr = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, { 1, 2 }) } });
    truncSubHdr.insert (truncSubHdr.end(), { 'J', 'U', 'N', 'K' });
    writeUint32LEAt (truncSubHdr, 4, static_cast<std::uint32_t> (truncSubHdr.size() - 8u));
    EXPECT_FALSE (parseNksPresetBytes (truncSubHdr.data(), truncSubHdr.size(), parsed, err));

    // 11. UINT32_MAX RIFF container size overflow
    auto overflowRiff = buildSyntheticNksRiff ({ { { 'P', 'C', 'H', 'K' }, makePchkPayload (1u, { 1, 2 }) } });
    writeUint32LEAt (overflowRiff, 4, std::numeric_limits<std::uint32_t>::max());
    EXPECT_FALSE (parseNksPresetBytes (overflowRiff.data(), overflowRiff.size(), parsed, err));

    // 12. Odd-length final PCHK chunk without trailing pad byte (at containerEnd) still parses cleanly
    std::vector<std::uint8_t> oddFinal;
    oddFinal.insert (oddFinal.end(), { 'R', 'I', 'F', 'F' });
    appendUint32LE (oddFinal, 0);
    oddFinal.insert (oddFinal.end(), { 'N', 'I', 'K', 'S' });
    oddFinal.insert (oddFinal.end(), { 'P', 'C', 'H', 'K' });
    const auto oddPayload = makePchkPayload (1u, { 0xAA, 0xBB, 0xCC });  // 7 bytes (odd)
    appendUint32LE (oddFinal, static_cast<std::uint32_t> (oddPayload.size()));
    oddFinal.insert (oddFinal.end(), oddPayload.begin(), oddPayload.end());
    writeUint32LEAt (oddFinal, 4, static_cast<std::uint32_t> (oddFinal.size() - 8u));
    ASSERT_TRUE (parseNksPresetBytes (oddFinal.data(), oddFinal.size(), parsed, err)) << err;
    EXPECT_EQ (parsed.pluginState, (std::vector<std::uint8_t> { 0xAA, 0xBB, 0xCC }));
}

// ── KontaktNkiLoader Tests ───────────────────────────────────────────────────

TEST (KontaktNkiLoader, PumpDispatchLoopFiresJuceTimers)
{
    using namespace vstdelayest::hosting;

    struct CountingTimer final : juce::Timer
    {
        int fires { 0 };
        void timerCallback() override
        {
            ++fires;
            if (fires >= 2)
                stopTimer();
        }
    };

    CountingTimer timer;
    timer.startTimer (15);
    const auto deadline = juce::Time::currentTimeMillis() + 2000;
    while (timer.fires < 2 && juce::Time::currentTimeMillis() < deadline)
        KontaktNkiLoader::pumpDispatchLoopUntil (50);
    timer.stopTimer();

    EXPECT_GE (timer.fires, 2);
}

TEST (KontaktNkiLoader, RejectsMissingFileAndNullEditor)
{
    using namespace vstdelayest::hosting;

    const auto missingFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getChildFile ("vde_definitely_does_not_exist_" + juce::Uuid().toString() + ".nki");
    ASSERT_FALSE (missingFile.existsAsFile());

    // 1. loadKontaktNkiIntoPlugin with nonexistent file returns clean error
    MockNksPlugin plugin ("VST3");
    std::string err;
    EXPECT_FALSE (loadKontaktNkiIntoPlugin (plugin, missingFile, 1000, err, 1000));
    EXPECT_FALSE (err.empty());

    // 2. KontaktNkiLoader::startLoading with missing file invokes failure callback cleanly
    KontaktNkiLoader loader;
    bool cbCalled = false;
    bool cbOk     = true;
    std::string cbMsg;
    loader.startLoading (nullptr, missingFile, [&] (bool ok, const std::string& msg)
    {
        cbCalled = true;
        cbOk     = ok;
        cbMsg    = msg;
    });
    EXPECT_TRUE (cbCalled);
    EXPECT_FALSE (cbOk);
    EXPECT_FALSE (cbMsg.empty());
    EXPECT_FALSE (loader.isLoading());

    // 3. KontaktNkiLoader::startLoading with existing file but null editor invokes failure callback
    const auto tmpNki = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("vde_dummy_" + juce::Uuid().toString() + ".nki");
    ASSERT_TRUE (tmpNki.replaceWithText ("dummy"));

    cbCalled = false;
    cbOk     = true;
    cbMsg.clear();
    loader.startLoading (nullptr, tmpNki, [&] (bool ok, const std::string& msg)
    {
        cbCalled = true;
        cbOk     = ok;
        cbMsg    = msg;
    });
    EXPECT_TRUE (cbCalled);
    EXPECT_FALSE (cbOk);
    EXPECT_FALSE (cbMsg.empty());
    EXPECT_FALSE (loader.isLoading());

    // 4. loadKontaktNkiIntoPlugin with existing file but plugin having no editor returns clean error
    err.clear();
    EXPECT_FALSE (loadKontaktNkiIntoPlugin (plugin, tmpNki, 1000, err, 1000));
    EXPECT_FALSE (err.empty());

    // 5. cancel() is safe to call repeatedly both when idle and when active
    loader.cancel();
    loader.cancel();

    juce::Component dummyEditor;
    loader.startLoading (&dummyEditor, tmpNki, [] (bool, const std::string&) {});
    loader.cancel();
    loader.cancel();
    EXPECT_FALSE (loader.isLoading());

    tmpNki.deleteFile();
}
