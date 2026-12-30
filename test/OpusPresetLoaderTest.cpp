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

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include <audio_plugin/hosting/OpusPresetLoader.h>
#include <audio_plugin/schemas/BatchPlan.h>

namespace
{

std::vector<std::uint8_t> makeSyntheticOib (const std::string& json)
{
    // 20-byte .oib header: [0, 20, 2, 0, 8020]
    std::vector<std::uint8_t> out = {
        0x00, 0x00, 0x00, 0x00,
        0x14, 0x00, 0x00, 0x00,
        0x02, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x54, 0x1f, 0x00, 0x00
    };

    juce::MemoryOutputStream compressed;
    {
        juce::GZIPCompressorOutputStream gz (compressed, 6,
                                             juce::GZIPCompressorOutputStream::windowBitsGZIP);
        gz.write (json.data(), json.size());
        gz.flush();
    }
    const auto* p = static_cast<const std::uint8_t*> (compressed.getData());
    out.insert (out.end(), p, p + compressed.getDataSize());
    return out;
}

std::string decompressPerformanceJson (const std::vector<std::uint8_t>& compState)
{
    if (compState.size() <= 20)
        return {};
    juce::MemoryInputStream in (compState.data() + 20, compState.size() - 20, false);
    juce::GZIPDecompressorInputStream gz (&in, false,
                                          juce::GZIPDecompressorInputStream::gzipFormat);
    return gz.readEntireStreamAsString().toStdString();
}

const char* kSyntheticInstrumentJson = R"JSON({
  "class": "Instrument",
  "name": "Test Brass KS",
  "locator": "//com.eastwest.8020/Test/Test Brass KS.oit",
  "groups": [{"id": 1, "note": "kept verbatim"}],
  "mixer": {
    "channels": [
      {
        "channelId": "main",
        "label": "Master",
        "active": true,
        "mute": false,
        "inserts": [
          {"class": "SSLChannelStrip", "label": "SSL Channelstrip", "active": true}
        ]
      },
      {
        "channelId": "sub:0",
        "label": "Close",
        "active": true,
        "mute": false,
        "inserts": [
          {"class": "SendProcessor", "label": "Reverb Send", "active": true, "level": 0.25, "output": "fx:0"}
        ]
      },
      {
        "channelId": "fx:0",
        "label": "Reverb",
        "active": true,
        "mute": false,
        "inserts": [
          {"class": "ConvolutionReverb", "label": "Reverb", "active": true, "wet": 1.5, "dry": 0.0}
        ]
      }
    ]
  }
})JSON";

}  // namespace

TEST (OpusPresetLoader, WrapsOibIntoPerformanceAndDisablesReverbByDefault)
{
    using namespace vstdelayest::hosting;

    const auto oib = makeSyntheticOib (kSyntheticInstrumentJson);
    VstPresetData preset;
    OpusOibInfo info;
    std::string err;

    ASSERT_TRUE (parseOpusOibBytes (oib.data(), oib.size(), preset, err, {}, &info)) << err;
    EXPECT_TRUE (err.empty());
    EXPECT_EQ (info.instrumentName, "Test Brass KS");
    EXPECT_EQ (info.locator, "//com.eastwest.8020/Test/Test Brass KS.oit");
    EXPECT_EQ (info.reverbNodesDisabled, 3);  // ConvolutionReverb insert + fx:0 bus + Reverb Send

    ASSERT_GT (preset.componentState.size(), 22u);
    EXPECT_EQ (preset.componentState[0], 0x01);  // Performance header version
    EXPECT_EQ (preset.componentState[4], 0x14);  // offset 20
    EXPECT_EQ (preset.componentState[16], 0xff); // -1 product ID
    EXPECT_EQ (preset.componentState[20], 0x1f); // GZIP magic
    EXPECT_EQ (preset.componentState[21], 0x8b);

    const std::string perfJson = decompressPerformanceJson (preset.componentState);
    ASSERT_FALSE (perfJson.empty());

    const auto parsed = juce::JSON::parse (juce::String (perfJson));
    ASSERT_TRUE (parsed.isObject());
    EXPECT_EQ (parsed["class"].toString(), "Performance");

    const auto* zones = parsed["zones"].getArray();
    ASSERT_NE (zones, nullptr);
    ASSERT_EQ (zones->size(), 1);

    const auto inst = (*zones)[0]["instrument"];
    ASSERT_TRUE (inst.isObject());
    EXPECT_EQ (inst["name"].toString(), "Test Brass KS");

    const auto* channels = inst["mixer"]["channels"].getArray();
    ASSERT_NE (channels, nullptr);
    ASSERT_EQ (channels->size(), 3);

    // Master SSL insert untouched
    EXPECT_TRUE (static_cast<bool> ((*channels)[0]["inserts"][0]["active"]));

    // Close mic Reverb Send disabled
    EXPECT_FALSE (static_cast<bool> ((*channels)[1]["inserts"][0]["active"]));
    EXPECT_DOUBLE_EQ (static_cast<double> ((*channels)[1]["inserts"][0]["level"]), 0.0);

    // Reverb FX bus muted/inactive & ConvolutionReverb insert disabled
    EXPECT_FALSE (static_cast<bool> ((*channels)[2]["active"]));
    EXPECT_TRUE (static_cast<bool> ((*channels)[2]["mute"]));
    EXPECT_FALSE (static_cast<bool> ((*channels)[2]["inserts"][0]["active"]));
    EXPECT_DOUBLE_EQ (static_cast<double> ((*channels)[2]["inserts"][0]["wet"]), 0.0);
}

TEST (OpusPresetLoader, PreservesReverbWhenDisableReverbIsFalse)
{
    using namespace vstdelayest::hosting;

    const auto oib = makeSyntheticOib (kSyntheticInstrumentJson);
    VstPresetData preset;
    OpusOibInfo info;
    std::string err;
    OpusOibOptions opts;
    opts.disableReverb = false;

    ASSERT_TRUE (parseOpusOibBytes (oib.data(), oib.size(), preset, err, opts, &info)) << err;
    EXPECT_EQ (info.reverbNodesDisabled, 0);

    const auto parsed = juce::JSON::parse (juce::String (decompressPerformanceJson (preset.componentState)));
    const auto* channels = parsed["zones"][0]["instrument"]["mixer"]["channels"].getArray();
    ASSERT_NE (channels, nullptr);
    EXPECT_TRUE (static_cast<bool> ((*channels)[1]["inserts"][0]["active"]));
    EXPECT_TRUE (static_cast<bool> ((*channels)[2]["active"]));
    EXPECT_TRUE (static_cast<bool> ((*channels)[2]["inserts"][0]["active"]));
}

TEST (OpusPresetLoader, RejectsMalformedOibInputs)
{
    using namespace vstdelayest::hosting;

    VstPresetData preset;
    std::string err;

    // Too small
    const std::array<std::uint8_t, 8> tiny{};
    EXPECT_FALSE (parseOpusOibBytes (tiny.data(), tiny.size(), preset, err));
    EXPECT_FALSE (err.empty());

    // Missing GZIP magic at offset 20
    std::array<std::uint8_t, 32> badMagic{};
    badMagic[4] = 20;
    EXPECT_FALSE (parseOpusOibBytes (badMagic.data(), badMagic.size(), preset, err));
    EXPECT_NE (err.find ("GZIP"), std::string::npos);

    // Valid GZIP but unexpected class
    const auto wrongClass = makeSyntheticOib (R"({"class":"SomethingElse"})");
    EXPECT_FALSE (parseOpusOibBytes (wrongClass.data(), wrongClass.size(), preset, err));
    EXPECT_NE (err.find ("SomethingElse"), std::string::npos);
}

TEST (OpusPresetLoader, BatchPlanRoundTripsOpusOibLoaderAndDisableReverb)
{
    using namespace vstdelayest::schemas;

    BatchPlan plan;
    plan.name       = "Opus Test";
    plan.outputRoot = "/tmp/opus";

    BatchInstrument inst;
    inst.id            = "opus_trumpets";
    inst.projectDir    = "opus-trumpets";
    inst.loader        = BatchLoaderType::OpusOib;
    inst.patchPath     = "/path/to/2TP KS Master.oib";
    inst.disableReverb = false;
    plan.instruments.push_back (inst);

    const std::string yaml = batchPlanToYaml (plan);
    EXPECT_NE (yaml.find ("loader: opus_oib"), std::string::npos);
    EXPECT_NE (yaml.find ("disable_reverb: false"), std::string::npos);

    const BatchPlan roundTripped = batchPlanFromYaml (yaml);
    ASSERT_EQ (roundTripped.instruments.size(), 1u);
    EXPECT_EQ (roundTripped.instruments[0].loader, BatchLoaderType::OpusOib);
    EXPECT_FALSE (roundTripped.instruments[0].disableReverb);
}

TEST (OpusPresetLoader, NormalizesNonChannel1MidiChannelToChannel1)
{
    using namespace vstdelayest::hosting;

    const auto oib = makeSyntheticOib (
        R"({"class":"Instrument","name":"BS KS Master AC","midiChannel":5,"active":true})");

    VstPresetData preset;
    std::string   err;
    ASSERT_TRUE (parseOpusOibBytes (oib.data(), oib.size(), preset, err)) << err;
    ASSERT_GT (preset.componentState.size(), 20u);

    juce::MemoryInputStream  gzIn (preset.componentState.data() + 20,
                                   preset.componentState.size() - 20,
                                   false);
    juce::GZIPDecompressorInputStream decomp (&gzIn, false,
                                              juce::GZIPDecompressorInputStream::gzipFormat);
    const std::string perfJson = decomp.readEntireStreamAsString().toStdString();
    EXPECT_NE (perfJson.find (R"("midiChannel":1)"), std::string::npos);
    EXPECT_EQ (perfJson.find (R"("midiChannel":5)"), std::string::npos);
}
