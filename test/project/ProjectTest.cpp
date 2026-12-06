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
// Tests for Project, ProjectIO, and ProjectScaffold.
//
// Each test scaffolds a project in a tmp directory, runs the operation
// under test, and asserts both in-memory and on-disk state match.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/project/Project.h>
#include <audio_plugin/project/ProjectIO.h>
#include <audio_plugin/project/ProjectScaffold.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/schemas/Articulation.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_proj").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }

    [[nodiscard]] juce::File root() const { return dir; }

private:
    juce::File dir;
};

void writeMinimalArticulation (const juce::File& path, const std::string& name)
{
    using namespace vstdelayest::schemas;
    Articulation art;
    art.name = name;
    art.type = ArticulationType::Sustain;
    vstdelayest::io::YamlIO::saveAtomic (path, YAML::convert<Articulation>::encode (art));
}

}  // namespace

// ── ProjectScaffold ──────────────────────────────────────────────────────────

TEST (ProjectScaffold, CreatesStandardSubdirsAndProjectYaml)
{
    ScopedTempDir tmp;
    const auto projectDir = tmp.root().getChildFile ("my-project");

    auto project = vstdelayest::project::ProjectScaffold::create (projectDir, "my-project");

    EXPECT_TRUE (projectDir.getChildFile ("project.yaml").existsAsFile());
    EXPECT_TRUE (projectDir.getChildFile ("patches").isDirectory());
    EXPECT_TRUE (projectDir.getChildFile ("patches/state").isDirectory());
    EXPECT_TRUE (projectDir.getChildFile ("articulations").isDirectory());
    EXPECT_TRUE (projectDir.getChildFile ("plans").isDirectory());
    EXPECT_TRUE (projectDir.getChildFile ("runs").isDirectory());
    EXPECT_TRUE (projectDir.getChildFile ("checks").isDirectory());
    EXPECT_TRUE (projectDir.getChildFile ("reports").isDirectory());

    EXPECT_EQ (project.data().name,       "my-project");
    EXPECT_EQ (project.data().pluginYaml, "plugin.yaml");
    EXPECT_FALSE (project.data().createdAt.empty());
}

TEST (ProjectScaffold, NameDefaultsToDirectoryLeaf)
{
    ScopedTempDir tmp;
    const auto projectDir = tmp.root().getChildFile ("strings-violin-1");

    auto project = vstdelayest::project::ProjectScaffold::create (projectDir);
    EXPECT_EQ (project.data().name, "strings-violin-1");
}

TEST (ProjectScaffold, RefusesToOverwriteExistingProject)
{
    ScopedTempDir tmp;
    const auto projectDir = tmp.root().getChildFile ("dup");
    vstdelayest::project::ProjectScaffold::create (projectDir);

    EXPECT_THROW (vstdelayest::project::ProjectScaffold::create (projectDir),
                  vstdelayest::io::YamlIOError);
}

// ── ProjectIO::load + save ───────────────────────────────────────────────────

TEST (ProjectIO, SaveAndReloadRoundTrip)
{
    ScopedTempDir tmp;
    const auto dir = tmp.root().getChildFile ("p");

    auto project = vstdelayest::project::ProjectScaffold::create (dir, "vital-default");

    project.data().notes      = "Initial sweep";
    project.data().lastRunDir = "runs/2026-05-10T17-30";
    vstdelayest::project::ProjectIO::save (project);

    const auto reloaded = vstdelayest::project::ProjectIO::load (dir);
    EXPECT_EQ (reloaded.data().name,       "vital-default");
    EXPECT_EQ (reloaded.data().notes,      "Initial sweep");
    EXPECT_EQ (reloaded.data().lastRunDir, "runs/2026-05-10T17-30");
    EXPECT_EQ (reloaded.root().getFullPathName(), dir.getFullPathName());
}

TEST (ProjectIO, LoadThrowsOnMissingProjectYaml)
{
    ScopedTempDir tmp;
    const auto dir = tmp.root().getChildFile ("empty");
    dir.createDirectory();
    EXPECT_THROW (vstdelayest::project::ProjectIO::load (dir),
                  vstdelayest::io::YamlIOError);
}

// ── Project::refresh ─────────────────────────────────────────────────────────

TEST (Project, RefreshPicksUpHandDroppedArticulations)
{
    ScopedTempDir tmp;
    const auto dir = tmp.root().getChildFile ("p");
    auto project = vstdelayest::project::ProjectScaffold::create (dir, "p");

    EXPECT_TRUE (project.articulationFiles().empty());

    // User drops three articulations into the directory by hand.
    writeMinimalArticulation (dir.getChildFile ("articulations/sustain.yaml"), "sustain");
    writeMinimalArticulation (dir.getChildFile ("articulations/legato.yaml"),  "legato");
    writeMinimalArticulation (dir.getChildFile ("articulations/short.yaml"),   "short");

    project.refresh();
    const auto files = project.articulationFiles();
    ASSERT_EQ (files.size(), 3u);
    // Refresh sorts alphabetically for stable ordering.
    EXPECT_EQ (files[0].getFileName(), "legato.yaml");
    EXPECT_EQ (files[1].getFileName(), "short.yaml");
    EXPECT_EQ (files[2].getFileName(), "sustain.yaml");

    // Refreshed list survives a save / reload cycle.
    vstdelayest::project::ProjectIO::save (project);
    const auto reloaded = vstdelayest::project::ProjectIO::load (dir);
    EXPECT_EQ (reloaded.data().articulations.size(), 3u);
}

TEST (Project, RefreshDropsMissingArticulationsFromList)
{
    ScopedTempDir tmp;
    const auto dir = tmp.root().getChildFile ("p");
    auto project = vstdelayest::project::ProjectScaffold::create (dir, "p");

    writeMinimalArticulation (dir.getChildFile ("articulations/keep.yaml"),   "keep");
    writeMinimalArticulation (dir.getChildFile ("articulations/remove.yaml"), "remove");
    project.refresh();
    ASSERT_EQ (project.data().articulations.size(), 2u);

    dir.getChildFile ("articulations/remove.yaml").deleteFile();
    project.refresh();
    ASSERT_EQ (project.data().articulations.size(), 1u);
    EXPECT_EQ (project.articulationFiles().front().getFileName(), "keep.yaml");
}

TEST (Project, StepCompletionFlagsTrackOnDiskState)
{
    ScopedTempDir tmp;
    const auto dir = tmp.root().getChildFile ("p");
    auto project = vstdelayest::project::ProjectScaffold::create (dir, "p");

    EXPECT_FALSE (project.hasPlugin());
    EXPECT_FALSE (project.hasArticulations());
    EXPECT_FALSE (project.hasRun());
    EXPECT_FALSE (project.hasReport());

    // pluginYaml is preset to "plugin.yaml" but the file isn't there yet.
    YAML::Node placeholder;
    placeholder["schema"] = "vstdelay/plugin/v1";
    placeholder["name"]   = "stub";
    vstdelayest::io::YamlIO::saveAtomic (dir.getChildFile ("plugin.yaml"), placeholder);
    EXPECT_TRUE (project.hasPlugin());

    writeMinimalArticulation (dir.getChildFile ("articulations/sustain.yaml"), "sustain");
    project.refresh();
    EXPECT_TRUE (project.hasArticulations());
}

TEST (Project, ResolvedPathsAreUnderRoot)
{
    ScopedTempDir tmp;
    const auto dir = tmp.root().getChildFile ("p");
    auto project = vstdelayest::project::ProjectScaffold::create (dir, "p");

    const auto pluginYaml = project.pluginYamlFile();
    EXPECT_EQ (pluginYaml.getParentDirectory().getFullPathName(),
               dir.getFullPathName());
    EXPECT_EQ (pluginYaml.getFileName(), "plugin.yaml");
}
