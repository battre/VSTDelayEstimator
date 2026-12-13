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

#include <audio_plugin/hosting/VstPresetLoader.h>

namespace
{

void appendInt32LE (std::vector<std::uint8_t>& buf, std::int32_t v)
{
    const auto u = static_cast<std::uint32_t> (v);
    buf.push_back (static_cast<std::uint8_t> (u & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> ((u >> 8) & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> ((u >> 16) & 0xFFu));
    buf.push_back (static_cast<std::uint8_t> ((u >> 24) & 0xFFu));
}

void appendInt64LE (std::vector<std::uint8_t>& buf, std::int64_t v)
{
    const auto u = static_cast<std::uint64_t> (v);
    for (int shift = 0; shift < 64; shift += 8)
        buf.push_back (static_cast<std::uint8_t> ((u >> shift) & 0xFFu));
}

void writeInt64LEAt (std::vector<std::uint8_t>& buf, std::size_t pos, std::int64_t v)
{
    const auto u = static_cast<std::uint64_t> (v);
    for (int i = 0; i < 8; ++i)
        buf[pos + static_cast<std::size_t> (i)] = static_cast<std::uint8_t> ((u >> (i * 8)) & 0xFFu);
}

struct RawChunkSpec
{
    char                      id[4];
    std::vector<std::uint8_t> payload;
};

std::vector<std::uint8_t> buildSyntheticVstPreset (const std::string&               classId,
                                                   const std::vector<RawChunkSpec>& chunks,
                                                   std::int32_t                     version = 1)
{
    std::vector<std::uint8_t> buf;
    // 0..3: Magic "VST3"
    buf.insert (buf.end(), { 'V', 'S', 'T', '3' });
    // 4..7: Version
    appendInt32LE (buf, version);
    // 8..39: 32-byte Class ID
    for (std::size_t i = 0; i < 32; ++i)
        buf.push_back (i < classId.size() ? static_cast<std::uint8_t> (classId[i]) : static_cast<std::uint8_t> ('0'));
    // 40..47: Placeholder for chunk list offset
    appendInt64LE (buf, 0);

    struct PlacedChunk
    {
        char         id[4];
        std::int64_t offset;
        std::int64_t size;
    };
    std::vector<PlacedChunk> placed;
    for (const auto& c : chunks)
    {
        PlacedChunk p {};
        std::memcpy (p.id, c.id, 4);
        p.offset = static_cast<std::int64_t> (buf.size());
        p.size   = static_cast<std::int64_t> (c.payload.size());
        buf.insert (buf.end(), c.payload.begin(), c.payload.end());
        placed.push_back (p);
    }

    const auto listOffset = static_cast<std::int64_t> (buf.size());
    writeInt64LEAt (buf, 40, listOffset);

    // Chunk list
    buf.insert (buf.end(), { 'L', 'i', 's', 't' });
    appendInt32LE (buf, static_cast<std::int32_t> (placed.size()));
    for (const auto& p : placed)
    {
        buf.insert (buf.end(), p.id, p.id + 4);
        appendInt64LE (buf, p.offset);
        appendInt64LE (buf, p.size);
    }

    return buf;
}

class MockStateCapturingPlugin final : public juce::AudioPluginInstance
{
public:
    MockStateCapturingPlugin()
        : juce::AudioPluginInstance (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true))
    {}

    const juce::String getName() const override { return "MockVst3Plugin"; }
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
        d.name             = "MockVst3Plugin";
        d.pluginFormatName = "VST3";
    }

    juce::MemoryBlock capturedState;
    int               setStateCalls { 0 };
};

}  // namespace

TEST (VstPresetLoader, ParsesCompContAndInfoChunks)
{
    using namespace vstdelayest::hosting;

    const std::string classId = "0123456789ABCDEF0123456789ABCDEF";
    const std::vector<std::uint8_t> compBytes { 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02 };
    const std::vector<std::uint8_t> contBytes { 0xCA, 0xFE, 0xBA, 0xBE };
    const std::string infoStr = "<MetaInfo><Attribute id=\"Name\" value=\"Test\"/></MetaInfo>";
    const std::vector<std::uint8_t> infoBytes (infoStr.begin(), infoStr.end());

    const auto raw = buildSyntheticVstPreset (classId, {
        { { 'C', 'o', 'm', 'p' }, compBytes },
        { { 'C', 'o', 'n', 't' }, contBytes },
        { { 'I', 'n', 'f', 'o' }, infoBytes }
    });

    VstPresetData parsed;
    std::string err;
    ASSERT_TRUE (parseVstPresetBytes (raw.data(), raw.size(), parsed, err)) << err;
    EXPECT_TRUE (err.empty());
    EXPECT_EQ (parsed.version, 1);
    EXPECT_EQ (parsed.classId, classId);
    EXPECT_EQ (parsed.componentState, compBytes);
    EXPECT_EQ (parsed.controllerState, contBytes);
    EXPECT_EQ (parsed.infoXml, infoStr);
}

TEST (VstPresetLoader, ParsesCompOnlyPresetAndLoadsFromDisk)
{
    using namespace vstdelayest::hosting;

    const std::string classId = "AABBCCDDEEFF00112233445566778899";
    const std::vector<std::uint8_t> compBytes { 0x10, 0x20, 0x30, 0x40 };
    const auto raw = buildSyntheticVstPreset (classId, {
        { { 'C', 'o', 'm', 'p' }, compBytes }
    });

    const auto tmpFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("vde_test_" + juce::Uuid().toString() + ".vstpreset");
    ASSERT_TRUE (tmpFile.replaceWithData (raw.data(), raw.size()));

    VstPresetData parsed;
    std::string err;
    ASSERT_TRUE (loadVstPresetFile (tmpFile, parsed, err)) << err;
    EXPECT_EQ (parsed.version, 1);
    EXPECT_EQ (parsed.classId, classId);
    EXPECT_EQ (parsed.componentState, compBytes);
    EXPECT_TRUE (parsed.controllerState.empty());
    EXPECT_TRUE (parsed.infoXml.empty());

    tmpFile.deleteFile();

    // Non-existent file fails cleanly
    EXPECT_FALSE (loadVstPresetFile (tmpFile, parsed, err));
    EXPECT_FALSE (err.empty());
}

TEST (VstPresetLoader, ApplyToPluginEncodesJuceVst3PluginStateXml)
{
    using namespace vstdelayest::hosting;

    VstPresetData preset;
    preset.version         = 1;
    preset.classId         = "0123456789ABCDEF0123456789ABCDEF";
    preset.componentState  = { 0x01, 0x02, 0x03, 0x04, 0xFF };
    preset.controllerState = { 0xAA, 0xBB, 0xCC };

    MockStateCapturingPlugin mockPlugin;
    std::string err;
    ASSERT_TRUE (applyVstPresetToPlugin (mockPlugin, preset, err)) << err;
    EXPECT_EQ (mockPlugin.setStateCalls, 1);

    // Verify JUCE's AudioProcessor::getXmlFromBinary decodes <VST3PluginState>
    // with exact <IComponent> and <IEditController> round-trip bytes.
    auto xml = juce::AudioProcessor::getXmlFromBinary (
        mockPlugin.capturedState.getData(),
        static_cast<int> (mockPlugin.capturedState.getSize()));
    ASSERT_NE (xml, nullptr);
    EXPECT_EQ (xml->getTagName(), "VST3PluginState");

    auto* compEl = xml->getChildByName ("IComponent");
    ASSERT_NE (compEl, nullptr);
    juce::MemoryBlock decodedComp;
    ASSERT_TRUE (decodedComp.fromBase64Encoding (compEl->getAllSubText()));
    ASSERT_EQ (decodedComp.getSize(), preset.componentState.size());
    EXPECT_EQ (std::memcmp (decodedComp.getData(), preset.componentState.data(), preset.componentState.size()), 0);

    auto* contEl = xml->getChildByName ("IEditController");
    ASSERT_NE (contEl, nullptr);
    juce::MemoryBlock decodedCont;
    ASSERT_TRUE (decodedCont.fromBase64Encoding (contEl->getAllSubText()));
    ASSERT_EQ (decodedCont.getSize(), preset.controllerState.size());
    EXPECT_EQ (std::memcmp (decodedCont.getData(), preset.controllerState.data(), preset.controllerState.size()), 0);

    // Empty component state is rejected cleanly
    VstPresetData emptyPreset;
    EXPECT_FALSE (applyVstPresetToPlugin (mockPlugin, emptyPreset, err));
    EXPECT_FALSE (err.empty());
}

TEST (VstPresetLoader, RejectsMalformedAndMaliciousInputs)
{
    using namespace vstdelayest::hosting;

    VstPresetData parsed;
    std::string err;

    // 1. Truncated header (< 48 bytes)
    const std::vector<std::uint8_t> shortBuf (20, 0);
    EXPECT_FALSE (parseVstPresetBytes (shortBuf.data(), shortBuf.size(), parsed, err));
    EXPECT_FALSE (err.empty());

    // 2. Bad header magic
    auto badMagic = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    badMagic[3] = '2';
    EXPECT_FALSE (parseVstPresetBytes (badMagic.data(), badMagic.size(), parsed, err));

    // 3. Invalid version (0)
    auto badVersion = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    }, 0);
    EXPECT_FALSE (parseVstPresetBytes (badVersion.data(), badVersion.size(), parsed, err));

    // 4. Missing Comp chunk (only Cont)
    auto noComp = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'n', 't' }, { 1, 2, 3 } }
    });
    EXPECT_FALSE (parseVstPresetBytes (noComp.data(), noComp.size(), parsed, err));

    // 5. Bad chunk list magic
    auto badListMagic = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    badListMagic[48 + 3] = 'X';  // "List" starts at offset 51
    EXPECT_FALSE (parseVstPresetBytes (badListMagic.data(), badListMagic.size(), parsed, err));

    // 6. Out-of-bounds chunk list offset
    auto oobList = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    writeInt64LEAt (oobList, 40, 999999);
    EXPECT_FALSE (parseVstPresetBytes (oobList.data(), oobList.size(), parsed, err));

    // 7. Negative chunk list offset
    auto negList = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    writeInt64LEAt (negList, 40, -16);
    EXPECT_FALSE (parseVstPresetBytes (negList.data(), negList.size(), parsed, err));

    // 8. Out-of-bounds chunk size
    auto oobChunkSize = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    // List starts at 51: 4("List") + 4(count) + 4("Comp") + 8(offset) + 8(size) -> size is at 51+20 = 71
    writeInt64LEAt (oobChunkSize, 71, 50000);
    EXPECT_FALSE (parseVstPresetBytes (oobChunkSize.data(), oobChunkSize.size(), parsed, err));

    // 9. Integer overflow in offset + size (offset = 48, size = INT64_MAX)
    auto overflowChunk = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    writeInt64LEAt (overflowChunk, 71, std::numeric_limits<std::int64_t>::max());
    EXPECT_FALSE (parseVstPresetBytes (overflowChunk.data(), overflowChunk.size(), parsed, err));

    // 10. Negative chunk offset
    auto negOffset = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    // offset is at 51 + 12 = 63
    writeInt64LEAt (negOffset, 63, -1);
    EXPECT_FALSE (parseVstPresetBytes (negOffset.data(), negOffset.size(), parsed, err));

    // 11. Negative chunk size
    auto negSize = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    writeInt64LEAt (negSize, 71, -5);
    EXPECT_FALSE (parseVstPresetBytes (negSize.data(), negSize.size(), parsed, err));

    // 12. Negative entry count
    auto negCount = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    // List starts at 51; entryCount is at 51 + 4 = 55
    negCount[55] = 0xFF; negCount[56] = 0xFF; negCount[57] = 0xFF; negCount[58] = 0xFF;
    EXPECT_FALSE (parseVstPresetBytes (negCount.data(), negCount.size(), parsed, err));

    // 13. Huge entry count (overflow / DoS guard)
    auto hugeCount = buildSyntheticVstPreset ("0123456789ABCDEF0123456789ABCDEF", {
        { { 'C', 'o', 'm', 'p' }, { 1, 2, 3 } }
    });
    hugeCount[55] = 0xFF; hugeCount[56] = 0xFF; hugeCount[57] = 0xFF; hugeCount[58] = 0x7F;
    EXPECT_FALSE (parseVstPresetBytes (hugeCount.data(), hugeCount.size(), parsed, err));
}
