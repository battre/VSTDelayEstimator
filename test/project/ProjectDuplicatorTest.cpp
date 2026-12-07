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
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/schemas/Plugin.h>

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

TEST (ProjectDuplicator, CloneForNextPatchCopiesConfigAndClearsPatchState)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto src = tmp.root().getChildFile ("violins-1");
    auto p = project::ProjectScaffold::create (src, "Violins I");

    // Persist plugin.yaml + patch files + runs/checks.
    schemas::Plugin pluginSchema;
    pluginSchema.name           = "Kontakt 7";
    pluginSchema.path           = "/Library/Audio/Plug-Ins/VST3/Kontakt 7.vst3";
    pluginSchema.host           = schemas::HostSettings { 48000, 128 };
    pluginSchema.descriptionXml = "<PLUGIN name=\"Kontakt 7\" format=\"VST3\"/>";
    io::YamlIO::saveAtomic (src.getChildFile ("plugin.yaml"),
                            YAML::convert<schemas::Plugin>::encode (pluginSchema));

    src.getChildFile ("patches/state").createDirectory();
    src.getChildFile ("patches/kontakt-7.yaml").replaceWithText ("schema: vstdelay/patch/v1\n");
    src.getChildFile ("patches/state/kontakt-7.bin").replaceWithText ("FAKEBIN");
    writeFakeRun   (src);
    writeFakeCheck (src);

    // Populate project settings and patch-specific pointers.
    p.data().pluginYaml                        = "plugin.yaml";
    p.data().patchYaml                         = "patches/kontakt-7.yaml";
    p.data().lastRunDir                        = "runs/2026-01-01T00-00-00Z";
    p.data().lastReport                        = "reports/last.yaml";
    p.data().notes                             = "CSS Strings template";
    p.data().measurementDefaults.velocities        = { 30, 70, 120 };
    p.data().measurementDefaults.cc1Values         = { 64, 100 };
    p.data().measurementDefaults.cc11Values        = { 90 };
    p.data().measurementDefaults.repetitions       = 8;
    p.data().measurementDefaults.warmupRepetitions = 2;

    // Author a rich articulation with both authoring fields and patch-specific results.
    schemas::Articulation leg;
    leg.patch = "../patches/kontakt-7.yaml";
    leg.name  = "Legato";
    leg.type  = schemas::ArticulationType::Legato;
    leg.range = schemas::PlayableRange { 55, 88, 2 };
    leg.prefix.settleMs = 300;
    leg.prefix.events.push_back (schemas::NoteEvent { 1, 24, 100, 80, "KS C0" });
    leg.resetCcs.push_back (schemas::ResetCc { 1, 80, "mod" });
    leg.legato = schemas::LegatoConfig { 1200, { 2, 7 }, { schemas::LegatoDirection::Up } };
    schemas::LegatoOnsetConfig legOnset;
    legOnset.kind = "pitch_slope_peak";
    legOnset.pitchConfidence = 0.85f;
    leg.legatoOnset = legOnset;
    schemas::ShortOnsetConfig shortOnset;
    shortOnset.kind = "rms_derivative";
    shortOnset.rmsWindowMs = 5;
    leg.shortOnset = shortOnset;
    schemas::SustainOnsetConfig sustainOnset;
    sustainOnset.kind = "perceptual_attack_time";
    sustainOnset.sustainPercent = 0.85f;
    leg.sustainOnset = sustainOnset;
    leg.velocitiesOverride        = std::vector<int> { 50, 100 };
    leg.cc1Override               = std::vector<int> { 75 };
    leg.cc11Override              = std::vector<int> { 110 };
    leg.repetitionsOverride       = 4;
    leg.warmupRepetitionsOverride = 1;

    // Patch-specific results that MUST be cleared on clone.
    leg.roundRobin = schemas::RoundRobinReport { 4, "cyclic", 12, 3, false, "2026-01-01T00:00:00Z" };
    leg.recommendedTrackDelayMs = 65;
    leg.recommendedTrackDelayMsByVelocity = { { 50, 72 }, { 100, 58 } };
    leg.chosenTrackDelayMs = 60;

    io::YamlIO::saveAtomic (src.getChildFile ("articulations/legato.yaml"),
                            YAML::convert<schemas::Articulation>::encode (leg));

    p.refresh();
    project::ProjectIO::save (p);

    const auto dst = tmp.root().getChildFile ("violins-2");
    ASSERT_NO_THROW (project::ProjectDuplicator::cloneForNextPatch (src, dst, "Violins II"));

    // Runs, checks, and patches are NOT copied.
    EXPECT_FALSE (dst.getChildFile ("runs").exists());
    EXPECT_FALSE (dst.getChildFile ("checks").exists());
    EXPECT_FALSE (dst.getChildFile ("patches").exists());

    // plugin.yaml is preserved verbatim.
    ASSERT_TRUE (dst.getChildFile ("plugin.yaml").existsAsFile());
    const auto clonedPlugin = io::YamlIO::load (dst.getChildFile ("plugin.yaml"))
                                  .as<schemas::Plugin>();
    EXPECT_EQ (clonedPlugin, pluginSchema);

    // project.yaml preserves plugin & defaults, updates name, clears patch/run/report.
    const auto reloaded = project::ProjectIO::load (dst);
    EXPECT_EQ   (reloaded.data().name, "Violins II");
    EXPECT_EQ   (reloaded.data().pluginYaml, "plugin.yaml");
    EXPECT_TRUE (reloaded.data().patchYaml.empty());
    EXPECT_TRUE (reloaded.data().lastRunDir.empty());
    EXPECT_TRUE (reloaded.data().lastReport.empty());
    EXPECT_EQ   (reloaded.data().notes, "CSS Strings template");
    EXPECT_EQ   (reloaded.data().measurementDefaults, p.data().measurementDefaults);
    EXPECT_TRUE  (reloaded.hasPlugin());
    EXPECT_FALSE (reloaded.hasPatch());

    // Cloned articulation preserves all authoring fields and clears patch-specific results.
    ASSERT_TRUE (dst.getChildFile ("articulations/legato.yaml").existsAsFile());
    const auto clonedArt = io::YamlIO::load (dst.getChildFile ("articulations/legato.yaml"))
                               .as<schemas::Articulation>();
    EXPECT_EQ (clonedArt.name,                      leg.name);
    EXPECT_EQ (clonedArt.type,                      leg.type);
    EXPECT_EQ (clonedArt.range,                     leg.range);
    EXPECT_EQ (clonedArt.prefix,                    leg.prefix);
    EXPECT_EQ (clonedArt.resetCcs,                  leg.resetCcs);
    EXPECT_EQ (clonedArt.legato,                    leg.legato);
    EXPECT_EQ (clonedArt.shortOnset,                leg.shortOnset);
    EXPECT_EQ (clonedArt.legatoOnset,               leg.legatoOnset);
    EXPECT_EQ (clonedArt.sustainOnset,              leg.sustainOnset);
    EXPECT_EQ (clonedArt.velocitiesOverride,        leg.velocitiesOverride);
    EXPECT_EQ (clonedArt.cc1Override,               leg.cc1Override);
    EXPECT_EQ (clonedArt.cc11Override,              leg.cc11Override);
    EXPECT_EQ (clonedArt.repetitionsOverride,       leg.repetitionsOverride);
    EXPECT_EQ (clonedArt.warmupRepetitionsOverride, leg.warmupRepetitionsOverride);

    EXPECT_TRUE  (clonedArt.patch.empty());
    EXPECT_FALSE (clonedArt.roundRobin.has_value());
    EXPECT_FALSE (clonedArt.recommendedTrackDelayMs.has_value());
    EXPECT_TRUE  (clonedArt.recommendedTrackDelayMsByVelocity.empty());
    EXPECT_FALSE (clonedArt.chosenTrackDelayMs.has_value());

    // Source articulation remains untouched.
    const auto srcArt = io::YamlIO::load (src.getChildFile ("articulations/legato.yaml"))
                            .as<schemas::Articulation>();
    EXPECT_EQ (srcArt.chosenTrackDelayMs, 60);
    EXPECT_TRUE (srcArt.roundRobin.has_value());
}

TEST (ProjectDuplicator, CloneForNextPatchPreservesSiblingFilesStartingWithPatches)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto src = tmp.root().getChildFile ("source-project");
    project::ProjectScaffold::create (src, "Source");
    src.getChildFile ("patches/kontakt.yaml").replaceWithText ("schema: vstdelay/patch/v1\n");
    src.getChildFile ("patches_notes.txt").replaceWithText ("keep me");

    const auto dst = tmp.root().getChildFile ("next-patch");
    ASSERT_NO_THROW (project::ProjectDuplicator::cloneForNextPatch (src, dst));

    EXPECT_FALSE (dst.getChildFile ("patches").exists());
    EXPECT_TRUE  (dst.getChildFile ("patches_notes.txt").existsAsFile());
}

TEST (ProjectDuplicator, CloneForNextPatchRefusesSameChildAndPopulatedDestinations)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto src = tmp.root().getChildFile ("source-project");
    project::ProjectScaffold::create (src, "Source");

    const auto existing = tmp.root().getChildFile ("existing-project");
    project::ProjectScaffold::create (existing, "Existing");

    EXPECT_THROW (project::ProjectDuplicator::cloneForNextPatch (src, src),
                  project::ProjectDuplicator::DuplicationError);
    EXPECT_THROW (project::ProjectDuplicator::cloneForNextPatch (src, src.getChildFile ("child")),
                  project::ProjectDuplicator::DuplicationError);
    EXPECT_THROW (project::ProjectDuplicator::cloneForNextPatch (src, src.getChildFile ("a/b")),
                  project::ProjectDuplicator::DuplicationError);
    EXPECT_THROW (project::ProjectDuplicator::cloneForNextPatch (src, existing),
                  project::ProjectDuplicator::DuplicationError);
    EXPECT_FALSE (src.getChildFile ("child").exists());
    EXPECT_FALSE (src.getChildFile ("a").exists());
}
