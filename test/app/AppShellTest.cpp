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
// Tests for AppShell lifecycle.
//
// Construction + open/close transitions are testable headlessly thanks to
// the ScopedJuceInitialiser_GUI in test/main.cpp.  Sidebar/welcome
// rendering requires interactive verification.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/app/AppShell.h>
#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/project/Project.h>
#include <audio_plugin/project/ProjectIO.h>
#include <audio_plugin/schemas/Articulation.h>

namespace
{
class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_appshell").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }
private:
    juce::File dir;
};
}

TEST (AppShell, StartsWithoutProject)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);
    EXPECT_FALSE (shell.hasProject());
    EXPECT_EQ    (shell.getProject(), nullptr);
}

TEST (AppShell, CreateProjectScaffoldsAndOpens)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    EXPECT_TRUE (shell.createProject (tmp.root().getChildFile ("fresh"), "fresh"));
    ASSERT_TRUE (shell.hasProject());
    EXPECT_EQ   (shell.getProject()->data().name, "fresh");
    EXPECT_EQ   (shell.getCurrentStep(), app::Step::Configure);
}

TEST (AppShell, OpenProjectFailsGracefullyOnMissingDir)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    // No project.yaml at this path — open should return false and not
    // mutate state.  Note: AppShell's failure path also opens an alert
    // window asynchronously; that won't actually display in the test
    // harness because we never spin the message loop, but it doesn't
    // throw or hang.
    EXPECT_FALSE (shell.openProject (tmp.root().getChildFile ("does-not-exist")));
    EXPECT_FALSE (shell.hasProject());
}

TEST (AppShell, NavigateToOnlyWorksWhenProjectOpen)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    shell.navigateTo (app::Step::Audition);
    EXPECT_FALSE (shell.hasProject());
    EXPECT_EQ    (shell.getCurrentStep(), app::Step::Configure);  // unchanged

    ASSERT_TRUE (shell.createProject (tmp.root().getChildFile ("p"), "p"));
    shell.navigateTo (app::Step::Articulations);
    EXPECT_EQ (shell.getCurrentStep(), app::Step::Articulations);
}

TEST (AppShell, CloseProjectReturnsToWelcome)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    ASSERT_TRUE (shell.createProject (tmp.root().getChildFile ("p"), "p"));
    ASSERT_TRUE (shell.hasProject());

    shell.closeProject();
    EXPECT_FALSE (shell.hasProject());
}

TEST (AppShell, RecentsUpdatedAfterCreate)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    const auto dir = tmp.root().getChildFile ("p");
    ASSERT_TRUE (shell.createProject (dir, "p"));

    bool foundInRecents = false;
    for (const auto& f : shell.getRecents().entries())
        if (f.getFullPathName() == dir.getFullPathName())
            foundInRecents = true;
    EXPECT_TRUE (foundInRecents);
}

TEST (AppShell, OpenProjectPreservesCurrentProjectOnFailure)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    const auto dirA = tmp.root().getChildFile ("projA");
    ASSERT_TRUE (shell.createProject (dirA, "projA"));
    ASSERT_TRUE (shell.hasProject());

    EXPECT_FALSE (shell.openProject (tmp.root().getChildFile ("does-not-exist")));
    ASSERT_TRUE  (shell.hasProject());
    EXPECT_EQ    (shell.getProject()->data().name, "projA");
}

TEST (AppShell, ReopenClearsPreviousPagesAndSwitchesProject)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    const auto dirA = tmp.root().getChildFile ("projA");
    const auto dirB = tmp.root().getChildFile ("projB");
    ASSERT_TRUE (shell.createProject (dirA, "projA"));
    ASSERT_TRUE (shell.createProject (dirB, "projB"));
    ASSERT_TRUE (shell.openProject (dirA));

    struct SentinelPage : juce::Component
    {
        explicit SentinelPage (bool& flag) : destroyed (flag) {}
        ~SentinelPage() override { destroyed = true; }
        bool& destroyed;
    };

    bool oldPageDestroyed = false;
    shell.setStepPage (app::Step::Configure, std::make_unique<SentinelPage> (oldPageDestroyed));
    EXPECT_FALSE (oldPageDestroyed);

    ASSERT_TRUE (shell.openProject (dirB));
    EXPECT_TRUE (oldPageDestroyed);
    ASSERT_TRUE (shell.hasProject());
    EXPECT_EQ   (shell.getProject()->data().name, "projB");
    EXPECT_EQ   (shell.getCurrentStep(), app::Step::Configure);
}

TEST (AppShell, NavigateAndTeardownAcrossPagesIsSafe)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;

    {
        app::AppShell shell (mgr);
        ASSERT_TRUE (shell.createProject (tmp.root().getChildFile ("p"), "p"));
        shell.navigateTo (app::Step::Articulations);
        EXPECT_EQ (shell.getCurrentStep(), app::Step::Articulations);
        shell.navigateTo (app::Step::Analyze);
        EXPECT_EQ (shell.getCurrentStep(), app::Step::Analyze);
        shell.closeProject();
        EXPECT_FALSE (shell.hasProject());
    }
}

TEST (AppShell, CloneProjectForNextPatchSwitchesToCloneAndUpdatesRecents)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    const auto dirA = tmp.root().getChildFile ("violins-1");
    ASSERT_TRUE (shell.createProject (dirA, "Violins I"));
    ASSERT_TRUE (shell.hasProject());

    // Add an articulation with patch-specific results to project A.
    schemas::Articulation art;
    art.name                    = "Staccato";
    art.type                    = schemas::ArticulationType::Short;
    art.patch                   = "../patches/kontakt.yaml";
    art.recommendedTrackDelayMs = 42;
    art.chosenTrackDelayMs      = 40;
    io::YamlIO::saveAtomic (dirA.getChildFile ("articulations/staccato.yaml"),
                            YAML::convert<schemas::Articulation>::encode (art));
    shell.getProject()->data().measurementDefaults.repetitions = 9;
    shell.getProject()->refresh();
    project::ProjectIO::save (*shell.getProject());

    shell.navigateTo (app::Step::Articulations);
    EXPECT_EQ (shell.getCurrentStep(), app::Step::Articulations);

    const auto dirB = tmp.root().getChildFile ("violins-2");
    ASSERT_TRUE (shell.cloneProjectForNextPatch (dirB, "Violins II"));
    ASSERT_TRUE (shell.hasProject());
    EXPECT_EQ   (shell.getProject()->root(), dirB);
    EXPECT_EQ   (shell.getProject()->data().name, "Violins II");
    EXPECT_EQ   (shell.getProject()->data().measurementDefaults.repetitions, 9);
    EXPECT_EQ   (shell.getCurrentStep(), app::Step::Configure);

    // Cloned project is added to recents.
    bool foundInRecents = false;
    for (const auto& f : shell.getRecents().entries())
        if (f.getFullPathName() == dirB.getFullPathName())
            foundInRecents = true;
    EXPECT_TRUE (foundInRecents);

    // Cloned articulation kept authoring fields and cleared measurement results.
    const auto clonedArt = io::YamlIO::load (dirB.getChildFile ("articulations/staccato.yaml"))
                               .as<schemas::Articulation>();
    EXPECT_EQ    (clonedArt.name, "Staccato");
    EXPECT_TRUE  (clonedArt.patch.empty());
    EXPECT_FALSE (clonedArt.recommendedTrackDelayMs.has_value());
    EXPECT_FALSE (clonedArt.chosenTrackDelayMs.has_value());
}

TEST (AppShell, CloneProjectForNextPatchFailsGracefully)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    // Fails when no project is open.
    EXPECT_FALSE (shell.cloneProjectForNextPatch (tmp.root().getChildFile ("dest"), "Dest"));
    EXPECT_FALSE (shell.hasProject());

    // Fails when cloning into source or a child of source, preserving current project.
    const auto dirA = tmp.root().getChildFile ("projA");
    ASSERT_TRUE  (shell.createProject (dirA, "projA"));
    EXPECT_FALSE (shell.cloneProjectForNextPatch (dirA, "projA"));
    EXPECT_FALSE (shell.cloneProjectForNextPatch (dirA.getChildFile ("nested"), "nested"));
    ASSERT_TRUE  (shell.hasProject());
    EXPECT_EQ    (shell.getProject()->data().name, "projA");
}
