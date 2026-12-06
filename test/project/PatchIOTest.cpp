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
// Tests for PatchIO: state-blob round-trip and patch.yaml emission.
//
// The actual plugin instantiation happens at the ConfigurePage layer; here we
// fake the state blob with arbitrary bytes and assert the on-disk shape.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/project/PatchIO.h>
#include <audio_plugin/schemas/Patch.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_patchio").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }
private:
    juce::File dir;
};

juce::PluginDescription fakeDesc()
{
    juce::PluginDescription d;
    d.name              = "Fake Plugin";
    d.manufacturerName  = "Acme";
    d.version           = "1.2.3";
    d.fileOrIdentifier  = "/Library/Audio/Plug-Ins/VST3/Fake.vst3";
    d.pluginFormatName  = "VST3";
    return d;
}

juce::MemoryBlock makeBlob (std::size_t size, std::uint8_t seed)
{
    juce::MemoryBlock b;
    b.setSize (size);
    auto* d = static_cast<std::uint8_t*> (b.getData());
    for (std::size_t i = 0; i < size; ++i)
        d[i] = static_cast<std::uint8_t> ((seed + i) & 0xff);
    return b;
}

}  // namespace

// ── writePatch / loadStateBlob round-trip ────────────────────────────────────

TEST (PatchIO, WriteAndLoadRoundTripsBytes)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto patchYaml = tmp.root().getChildFile ("patches/fake.yaml");
    const auto stateBin  = tmp.root().getChildFile ("patches/state/fake.bin");

    const auto desc = fakeDesc();
    const auto blob = makeBlob (1024, 0xa5);

    project::PatchIO::writePatch (patchYaml, stateBin, desc, blob, "fake");

    EXPECT_TRUE (patchYaml.existsAsFile());
    EXPECT_TRUE (stateBin .existsAsFile());

    const auto patch = io::YamlIO::load (patchYaml).as<schemas::Patch>();
    EXPECT_EQ (patch.name,                     "fake");
    EXPECT_EQ (patch.pluginVersion,            "1.2.3");
    EXPECT_FALSE (patch.capturedAt.empty());
    // state_blob is stored relative to the patch yaml's directory.
    EXPECT_EQ (patch.stateBlob, "state/fake.bin");

    const auto reloaded = project::PatchIO::loadStateBlob (patchYaml, patch);
    EXPECT_EQ (reloaded.getSize(), blob.getSize());
    EXPECT_TRUE (reloaded == blob);
}

TEST (PatchIO, WritePatchOverwritesExistingFiles)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto patchYaml = tmp.root().getChildFile ("patches/fake.yaml");
    const auto stateBin  = tmp.root().getChildFile ("patches/state/fake.bin");

    project::PatchIO::writePatch (patchYaml, stateBin, fakeDesc(),
                                    makeBlob (256, 0x11), "fake");
    project::PatchIO::writePatch (patchYaml, stateBin, fakeDesc(),
                                    makeBlob (512, 0x22), "fake");

    const auto patch = io::YamlIO::load (patchYaml).as<schemas::Patch>();
    const auto blob  = project::PatchIO::loadStateBlob (patchYaml, patch);
    EXPECT_EQ (blob.getSize(), 512u);
}

TEST (PatchIO, LoadStateBlobReturnsEmptyOnMissingSidecar)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto patchYaml = tmp.root().getChildFile ("patches/fake.yaml");
    schemas::Patch patch;
    patch.stateBlob = "state/missing.bin";
    io::YamlIO::saveAtomic (patchYaml, YAML::convert<schemas::Patch>::encode (patch));

    const auto blob = project::PatchIO::loadStateBlob (patchYaml, patch);
    EXPECT_EQ (blob.getSize(), 0u);
}

TEST (PatchIO, LoadStateBlobReturnsEmptyWhenStateBlobFieldEmpty)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto patchYaml = tmp.root().getChildFile ("patches/fake.yaml");

    schemas::Patch patch;  // patch.stateBlob is empty
    io::YamlIO::saveAtomic (patchYaml, YAML::convert<schemas::Patch>::encode (patch));

    const auto blob = project::PatchIO::loadStateBlob (patchYaml, patch);
    EXPECT_EQ (blob.getSize(), 0u);
}

TEST (PatchIO, VerifyStateRoundTripIsAlwaysTrueInV1)
{
    // PatchIO.h documents that this is a stub returning true unconditionally.
    using namespace vstdelayest;
    EXPECT_TRUE (project::PatchIO::verifyStateRoundTrip (
        fakeDesc(), makeBlob (16, 0)));
}
