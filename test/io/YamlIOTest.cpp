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
// Coverage for YamlIO::load / saveAtomic / duplicate / mutate.
//
// Each test creates a fresh juce::TemporaryFile for the project root, so
// nothing leaks onto the user's filesystem and tests are isolated.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/io/AudioIO.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/schemas/Articulation.h>

namespace
{

/** RAII tmp dir helper.  juce::File::createTempFile gives us a unique name;
 *  we delete the file it created and use the path as a directory instead. */
class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_test").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }

    [[nodiscard]] juce::File file (const juce::String& name) const
    {
        return dir.getChildFile (name);
    }
    [[nodiscard]] juce::File root() const { return dir; }

private:
    juce::File dir;
};

}  // namespace

// ── load / saveAtomic ────────────────────────────────────────────────────────

TEST (YamlIO, SaveAtomicThenLoad)
{
    ScopedTempDir tmp;
    const auto path = tmp.file ("plugin.yaml");

    YAML::Node node;
    node["schema"] = "vstdelay/plugin/v1";
    node["name"]   = "test-plugin";
    node["host"]["sample_rate"] = 44100;

    vstdelayest::io::YamlIO::saveAtomic (path, node);

    EXPECT_TRUE (path.existsAsFile());
    const auto loaded = vstdelayest::io::YamlIO::load (path);
    EXPECT_EQ (loaded["name"].as<std::string>(), "test-plugin");
    EXPECT_EQ (loaded["host"]["sample_rate"].as<int>(), 44100);
}

TEST (YamlIO, SaveAtomicCreatesParentDirectories)
{
    ScopedTempDir tmp;
    const auto path = tmp.root().getChildFile ("nested/deeper/articulation.yaml");

    YAML::Node node;
    node["name"] = "child";
    vstdelayest::io::YamlIO::saveAtomic (path, node);
    EXPECT_TRUE (path.existsAsFile());
}

TEST (YamlIO, SaveAtomicOverwritesExistingFile)
{
    ScopedTempDir tmp;
    const auto path = tmp.file ("plan.yaml");

    YAML::Node first;
    first["count"] = 1;
    vstdelayest::io::YamlIO::saveAtomic (path, first);

    YAML::Node second;
    second["count"] = 2;
    vstdelayest::io::YamlIO::saveAtomic (path, second);

    EXPECT_EQ (vstdelayest::io::YamlIO::load (path)["count"].as<int>(), 2);
}

TEST (YamlIO, SaveAtomicLeavesNoTempFileBehind)
{
    ScopedTempDir tmp;
    const auto path    = tmp.file ("articulation.yaml");
    const auto tmpPath = tmp.file ("articulation.yaml.tmp");

    YAML::Node node;
    node["name"] = "x";
    vstdelayest::io::YamlIO::saveAtomic (path, node);

    EXPECT_TRUE  (path.existsAsFile());
    EXPECT_FALSE (tmpPath.existsAsFile());
}

TEST (YamlIO, LoadThrowsOnMissingFile)
{
    ScopedTempDir tmp;
    EXPECT_THROW (vstdelayest::io::YamlIO::load (tmp.file ("missing.yaml")),
                  vstdelayest::io::YamlIOError);
}

TEST (YamlIO, LoadThrowsOnMalformedYaml)
{
    ScopedTempDir tmp;
    const auto path = tmp.file ("bad.yaml");
    path.replaceWithText ("[unterminated:\n  key: value");
    EXPECT_THROW (vstdelayest::io::YamlIO::load (path),
                  vstdelayest::io::YamlIOError);
}

// ── duplicate ────────────────────────────────────────────────────────────────

TEST (YamlIO, DuplicatePreservesContentWithoutNameRewrite)
{
    using namespace vstdelayest::schemas;
    ScopedTempDir tmp;
    const auto src = tmp.file ("source.yaml");
    const auto dst = tmp.file ("copy.yaml");

    Articulation art;
    art.name = "legato-base";
    art.type = ArticulationType::Legato;
    art.prefix.events = { NoteEvent { 1, 24, 100, 50, "" } };
    art.prefix.settleMs = 300;
    vstdelayest::io::YamlIO::saveAtomic (src, YAML::convert<Articulation>::encode (art));

    vstdelayest::io::YamlIO::duplicate (src, dst);

    const auto reloaded = vstdelayest::io::YamlIO::load (dst).as<Articulation>();
    EXPECT_EQ (reloaded.name, "legato-base");
    EXPECT_EQ (reloaded.type, ArticulationType::Legato);
    EXPECT_EQ (reloaded.prefix.settleMs, 300);
    ASSERT_EQ (reloaded.prefix.events.size(), 1u);
    EXPECT_TRUE (std::holds_alternative<NoteEvent> (reloaded.prefix.events.front()));
}

TEST (YamlIO, DuplicateRewritesName)
{
    ScopedTempDir tmp;
    const auto src = tmp.file ("source.yaml");
    const auto dst = tmp.file ("copy.yaml");

    YAML::Node node;
    node["name"] = "original";
    node["payload"] = 42;
    vstdelayest::io::YamlIO::saveAtomic (src, node);

    vstdelayest::io::YamlIO::duplicate (src, dst, std::string { "renamed" });

    const auto reloaded = vstdelayest::io::YamlIO::load (dst);
    EXPECT_EQ (reloaded["name"].as<std::string>(),   "renamed");
    EXPECT_EQ (reloaded["payload"].as<int>(),         42);
}

TEST (YamlIO, DuplicateRefusesToOverwrite)
{
    ScopedTempDir tmp;
    const auto src = tmp.file ("source.yaml");
    const auto dst = tmp.file ("dst.yaml");

    YAML::Node srcNode;
    srcNode["name"] = "src";
    vstdelayest::io::YamlIO::saveAtomic (src, srcNode);

    YAML::Node dstNode;
    dstNode["name"] = "preserve me";
    vstdelayest::io::YamlIO::saveAtomic (dst, dstNode);

    EXPECT_THROW (vstdelayest::io::YamlIO::duplicate (src, dst),
                  vstdelayest::io::YamlIOError);

    // The pre-existing destination must be untouched.
    EXPECT_EQ (vstdelayest::io::YamlIO::load (dst)["name"].as<std::string>(),
               "preserve me");
}

// ── mutate (partial-write) ───────────────────────────────────────────────────

TEST (YamlIO, MutateOnlyTouchesNamedKeys)
{
    using namespace vstdelayest::schemas;
    ScopedTempDir tmp;
    const auto path = tmp.file ("articulation.yaml");

    Articulation art;
    art.name              = "user-edited";
    art.type              = ArticulationType::Legato;
    art.range             = PlayableRange { 60, 84, 2 };
    art.chosenTrackDelayMs = -34;  // user's audition-saved value
    vstdelayest::io::YamlIO::saveAtomic (path,
        YAML::convert<Articulation>::encode (art));

    // Simulate the analyze write-back path: only touch the recommendation
    // fields.  Existing user fields (name, range, chosen_*) must survive.
    vstdelayest::io::YamlIO::mutate (path, [] (YAML::Node& n)
    {
        n["recommended_track_delay_ms"] = -38;
        YAML::Node byVel (YAML::NodeType::Map);
        byVel[40]  = -52;
        byVel[80]  = -38;
        byVel[110] = -24;
        n["recommended_track_delay_ms_by_velocity"] = byVel;
    });

    const auto reloaded = vstdelayest::io::YamlIO::load (path).as<Articulation>();

    EXPECT_EQ (reloaded.name,                                 "user-edited");
    EXPECT_EQ (reloaded.type,                                 ArticulationType::Legato);
    EXPECT_EQ (reloaded.range.low,                            60);
    EXPECT_EQ (reloaded.range.high,                           84);
    EXPECT_EQ (reloaded.range.step,                           2);
    EXPECT_EQ (reloaded.chosenTrackDelayMs.value_or (0),      -34);
    EXPECT_EQ (reloaded.recommendedTrackDelayMs.value_or (0), -38);
    ASSERT_EQ (reloaded.recommendedTrackDelayMsByVelocity.size(), 3u);
    EXPECT_EQ (reloaded.recommendedTrackDelayMsByVelocity.at (80), -38);
}

TEST (YamlIO, MutatePropagatesYamlIOErrorOnMissingFile)
{
    ScopedTempDir tmp;
    EXPECT_THROW (
        vstdelayest::io::YamlIO::mutate (tmp.file ("nope.yaml"),
            [] (YAML::Node&) {}),
        vstdelayest::io::YamlIOError);
}

// ── AudioIO::writeWav ────────────────────────────────────────────────────────

TEST (AudioIO, WriteWavAtomicRoundTripAndPreservesExistingOnFailure)
{
    ScopedTempDir tmp;
    const auto path = tmp.file ("nested/test.wav");

    juce::AudioBuffer<float> buf (2, 128);
    for (int i = 0; i < 128; ++i)
    {
        buf.setSample (0, i, 0.25f);
        buf.setSample (1, i, -0.50f);
    }

    ASSERT_NO_THROW (vstdelayest::io::AudioIO::writeWav (path, buf, 48000.0));
    ASSERT_TRUE (path.existsAsFile());

    // Read back via JUCE WavAudioFormat and verify sample fidelity.
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::AudioFormatReader> reader (fmt.createReaderFor (path.createInputStream().release(), true));
    ASSERT_NE (reader, nullptr);
    EXPECT_EQ (reader->numChannels, 2u);
    EXPECT_EQ (reader->lengthInSamples, 128);
    EXPECT_DOUBLE_EQ (reader->sampleRate, 48000.0);

    juce::AudioBuffer<float> readBack (2, 128);
    reader->read (&readBack, 0, 128, 0, true, true);
    EXPECT_NEAR (readBack.getSample (0, 64),  0.25f, 1e-4f);
    EXPECT_NEAR (readBack.getSample (1, 64), -0.50f, 1e-4f);
    reader.reset();

    // Attempt an invalid write (0 channels) over the existing WAV: must throw
    // AND preserve the previously written valid file intact.
    juce::AudioBuffer<float> invalidBuf (0, 0);
    EXPECT_THROW (vstdelayest::io::AudioIO::writeWav (path, invalidBuf, 48000.0),
                   std::runtime_error);
    EXPECT_TRUE (path.existsAsFile());
    EXPECT_GT   (path.getSize(), 0);
}
