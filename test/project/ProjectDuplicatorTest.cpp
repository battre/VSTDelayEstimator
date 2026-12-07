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
// Tests for ProjectDuplicator.
//
// Scaffolds a project with an articulation + a fake run directory, duplicates
// it with the default (runs excluded) and opt-in (runs included) policies,
// verifies destination contents, and asserts that merging into a populated
// destination is refused.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/project/Project.h>
#include <audio_plugin/project/ProjectDuplicator.h>
#include <audio_plugin/project/ProjectIO.h>
#include <audio_plugin/project/ProjectScaffold.h>
#include <audio_plugin/io/YamlIO.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_dup").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }
private:
    juce::File dir;
};

void writeFakeRun (const juce::File& projectRoot)
{
    const auto runDir = projectRoot.getChildFile ("runs/2026-01-01T00-00-00Z");
    runDir.createDirectory();
    runDir.getChildFile ("manifest.yaml").replaceWithText (
        "schema: vstdelay/manifest/v1\nstarted_at: '2026-01-01T00:00:00Z'\n");
    runDir.getChildFile ("audio")   .createDirectory();
    runDir.getChildFile ("audio/cell0.wav").replaceWithText ("RIFFfake");
    runDir.getChildFile ("features").createDirectory();
}

void writeFakeCheck (const juce::File& projectRoot)
{
    const auto checksDir = projectRoot.getChildFile ("checks");
    checksDir.createDirectory();
    checksDir.getChildFile ("metronome.wav").replaceWithText ("RIFFfake");
}

}  // namespace

TEST (ProjectDuplicator, DefaultExcludesRunsAndChecksAndRewritesName)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto src = tmp.root().getChildFile ("source-project");
    auto p = project::ProjectScaffold::create (src, "Source Project");
    p.data().lastRunDir = "runs/2026-01-01T00-00-00Z";
    p.data().lastReport = "reports/last.yaml";
    project::ProjectIO::save (p);
    writeFakeRun   (src);
    writeFakeCheck (src);

    const auto dst = tmp.root().getChildFile ("dup-default");
    project::ProjectDuplicator::Options opts;
    opts.includeRunsAndChecks = false;
    opts.newName              = "Duplicate";

    ASSERT_NO_THROW (project::ProjectDuplicator::duplicate (src, dst, opts));

    // project.yaml exists at the destination and runs/checks are NOT copied.
    EXPECT_TRUE  (dst.getChildFile ("project.yaml").existsAsFile());
    EXPECT_FALSE (dst.getChildFile ("runs/2026-01-01T00-00-00Z").exists());
    EXPECT_FALSE (dst.getChildFile ("checks/metronome.wav").existsAsFile());

    // name + last_run_dir + last_report rewritten.
    auto reloaded = project::ProjectIO::load (dst);
    EXPECT_EQ (reloaded.data().name, "Duplicate");
    EXPECT_TRUE (reloaded.data().lastRunDir.empty());
    EXPECT_TRUE (reloaded.data().lastReport.empty());
}

TEST (ProjectDuplicator, IncludeRunsAndChecksCopiesEverything)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto src = tmp.root().getChildFile ("source-project");
    auto p = project::ProjectScaffold::create (src, "Source");
    p.data().lastRunDir = "runs/2026-01-01T00-00-00Z";
    project::ProjectIO::save (p);
    writeFakeRun   (src);
    writeFakeCheck (src);

    const auto dst = tmp.root().getChildFile ("dup-full");
    project::ProjectDuplicator::Options opts;
    opts.includeRunsAndChecks = true;

    ASSERT_NO_THROW (project::ProjectDuplicator::duplicate (src, dst, opts));

    EXPECT_TRUE (dst.getChildFile ("runs/2026-01-01T00-00-00Z/manifest.yaml").existsAsFile());
    EXPECT_TRUE (dst.getChildFile ("runs/2026-01-01T00-00-00Z/audio/cell0.wav").existsAsFile());
    EXPECT_TRUE (dst.getChildFile ("checks/metronome.wav").existsAsFile());

    // last_run_dir preserved when runs were included.
    const auto reloaded = project::ProjectIO::load (dst);
    EXPECT_EQ (reloaded.data().lastRunDir, "runs/2026-01-01T00-00-00Z");
}

TEST (ProjectDuplicator, RefusesToMergeIntoPopulatedDestination)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto src = tmp.root().getChildFile ("source-project");
    project::ProjectScaffold::create (src, "Source");

    const auto dst = tmp.root().getChildFile ("existing-project");
    project::ProjectScaffold::create (dst, "Existing");

    EXPECT_THROW (project::ProjectDuplicator::duplicate (src, dst),
                   project::ProjectDuplicator::DuplicationError);

    // The existing project must be untouched.
    const auto reloaded = project::ProjectIO::load (dst);
    EXPECT_EQ (reloaded.data().name, "Existing");
}

TEST (ProjectDuplicator, RefusesNonProjectSource)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto fakeSrc = tmp.root().getChildFile ("not-a-project");
    fakeSrc.createDirectory();

    const auto dst = tmp.root().getChildFile ("dup");
    EXPECT_THROW (project::ProjectDuplicator::duplicate (fakeSrc, dst),
                   project::ProjectDuplicator::DuplicationError);
    // Cleanup: destination directory should not be left behind.
    EXPECT_FALSE (dst.exists());
}

TEST (ProjectDuplicator, DefaultPreservesFilesStartingWithRunsOrChecks)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto src = tmp.root().getChildFile ("source-project");
    project::ProjectScaffold::create (src, "Source");
    writeFakeRun   (src);
    writeFakeCheck (src);

    // Sibling files/dirs whose names merely start with "runs" or "checks"
    // must NOT be over-excluded.
    src.getChildFile ("runs_notes.txt").replaceWithText ("notes");
    src.getChildFile ("checks_backup.yaml").replaceWithText ("backup: true\n");
    src.getChildFile ("runs2").createDirectory();
    src.getChildFile ("runs2/extra.txt").replaceWithText ("keep me");

    const auto dst = tmp.root().getChildFile ("dup-exact");
    project::ProjectDuplicator::Options opts;
    opts.includeRunsAndChecks = false;

    ASSERT_NO_THROW (project::ProjectDuplicator::duplicate (src, dst, opts));

    EXPECT_FALSE (dst.getChildFile ("runs").exists());
    EXPECT_FALSE (dst.getChildFile ("checks").exists());
    EXPECT_TRUE  (dst.getChildFile ("runs_notes.txt").existsAsFile());
    EXPECT_TRUE  (dst.getChildFile ("checks_backup.yaml").existsAsFile());
    EXPECT_TRUE  (dst.getChildFile ("runs2/extra.txt").existsAsFile());
}

TEST (ProjectDuplicator, RefusesSameOrChildDestination)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto src = tmp.root().getChildFile ("source-project");
    project::ProjectScaffold::create (src, "Source");

    EXPECT_THROW (project::ProjectDuplicator::duplicate (src, src),
                   project::ProjectDuplicator::DuplicationError);
    EXPECT_THROW (project::ProjectDuplicator::duplicate (src, src.getChildFile ("sub")),
                   project::ProjectDuplicator::DuplicationError);
    EXPECT_THROW (project::ProjectDuplicator::duplicate (src, src.getChildFile ("a/b/c")),
                   project::ProjectDuplicator::DuplicationError);
    EXPECT_FALSE (src.getChildFile ("sub").exists());
    EXPECT_FALSE (src.getChildFile ("a").exists());
}
