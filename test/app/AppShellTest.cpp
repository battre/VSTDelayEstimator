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
#include <audio_plugin/project/ProjectScaffold.h>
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

TEST (AppShell, InitialStepForProjectCoversAllFourStages)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto dir = tmp.root().getChildFile ("staged");
    auto proj = project::ProjectScaffold::create (dir, "Staged");

    // Stage 1: empty project -> Configure.
    EXPECT_EQ (app::AppShell::initialStepForProject (proj), app::Step::Configure);

    // Plugin file alone (without saved patch) still lands on Configure.
    const auto pluginYaml = dir.getChildFile ("plugin.yaml");
    pluginYaml.replaceWithText ("name: FakePlugin\npath: /nonexistent/fake.vst3\n");
    proj.data().pluginYaml = "plugin.yaml";
    EXPECT_EQ (app::AppShell::initialStepForProject (proj), app::Step::Configure);

    // Stage 2: plugin + patch present -> Articulations.
    const auto patchYaml = dir.getChildFile ("patches/fake.yaml");
    patchYaml.getParentDirectory().createDirectory();
    patchYaml.replaceWithText ("name: fake\n");
    proj.data().patchYaml = "patches/fake.yaml";
    EXPECT_EQ (app::AppShell::initialStepForProject (proj), app::Step::Articulations);

    // Stage 3: + articulations -> Measure.
    schemas::Articulation art;
    art.name = "Staccato";
    art.type = schemas::ArticulationType::Short;
    io::YamlIO::saveAtomic (dir.getChildFile ("articulations/staccato.yaml"),
                            YAML::convert<schemas::Articulation>::encode (art));
    proj.refresh();
    EXPECT_EQ (app::AppShell::initialStepForProject (proj), app::Step::Measure);

    // Stage 4: + measurement run -> Analyze.
    const auto runDir = dir.getChildFile ("runs/2026-01-01");
    runDir.createDirectory();
    runDir.getChildFile ("manifest.yaml").replaceWithText ("cells: []\n");
    proj.data().lastRunDir = "runs/2026-01-01";
    EXPECT_EQ (app::AppShell::initialStepForProject (proj), app::Step::Analyze);
}

TEST (AppShell, OpenProjectSmartLandsOnFirstIncompleteRequiredStep)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    const auto dir = tmp.root().getChildFile ("smartland");
    auto proj = project::ProjectScaffold::create (dir, "SmartLand");

    // Populate plugin + patch + articulation (no run yet).
    dir.getChildFile ("plugin.yaml").replaceWithText ("name: FakePlugin\npath: /nonexistent/fake.vst3\n");
    dir.getChildFile ("patches").createDirectory();
    dir.getChildFile ("patches/fake.yaml").replaceWithText ("name: fake\n");
    proj.data().pluginYaml = "plugin.yaml";
    proj.data().patchYaml  = "patches/fake.yaml";

    schemas::Articulation art;
    art.name = "Sustain";
    art.type = schemas::ArticulationType::Sustain;
    io::YamlIO::saveAtomic (dir.getChildFile ("articulations/sustain.yaml"),
                            YAML::convert<schemas::Articulation>::encode (art));
    proj.refresh();
    project::ProjectIO::save (proj);

    ASSERT_TRUE (shell.openProject (dir));
    EXPECT_EQ   (shell.getCurrentStep(), app::Step::Measure);

    // Add a completed run and reopen -> lands on Analyze.
    const auto runDir = dir.getChildFile ("runs/2026-01-02");
    runDir.createDirectory();
    runDir.getChildFile ("manifest.yaml").replaceWithText ("cells: []\n");
    proj.data().lastRunDir = "runs/2026-01-02";
    project::ProjectIO::save (proj);

    ASSERT_TRUE (shell.openProject (dir));
    EXPECT_EQ   (shell.getCurrentStep(), app::Step::Analyze);
}

TEST (AppShell, SwitchProjectCloseProjectAndEditorNoOpsAreSafe)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);

    // Editor controls are safe no-ops when no plugin is loaded.
    EXPECT_FALSE (shell.isPluginEditorOpen());
    shell.openPluginEditor();
    EXPECT_FALSE (shell.isPluginEditorOpen());
    shell.togglePluginEditor();
    EXPECT_FALSE (shell.isPluginEditorOpen());
    shell.closePluginEditor();
    EXPECT_FALSE (shell.isPluginEditorOpen());

    const auto dirA = tmp.root().getChildFile ("projectA");
    const auto dirB = tmp.root().getChildFile ("projectB");
    ASSERT_TRUE (shell.createProject (dirA, "Project A"));
    ASSERT_TRUE (shell.hasProject());
    EXPECT_EQ   (shell.getProject()->data().name, "Project A");

    ASSERT_TRUE (shell.createProject (dirB, "Project B"));
    ASSERT_TRUE (shell.hasProject());
    EXPECT_EQ   (shell.getProject()->data().name, "Project B");

    // Direct switch B -> A -> B -> close to WelcomePage.
    ASSERT_TRUE (shell.openProject (dirA));
    EXPECT_EQ   (shell.getProject()->data().name, "Project A");

    ASSERT_TRUE (shell.openProject (dirB));
    EXPECT_EQ   (shell.getProject()->data().name, "Project B");

    shell.closeProject();
    EXPECT_FALSE (shell.hasProject());
    EXPECT_EQ    (shell.getProject(), nullptr);
    EXPECT_FALSE (shell.isPluginEditorOpen());
}

namespace
{
class DummyPluginInstance final : public juce::AudioPluginInstance
{
public:
    DummyPluginInstance()
        : juce::AudioPluginInstance (BusesProperties()
                                         .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
    {}
    const juce::String getName() const override { return "CrashySynth"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override { b.clear(); }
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
    void setStateInformation (const void*, int) override {}
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name             = "CrashySynth";
        d.pluginFormatName = "DummyCrashFormat";
        d.fileOrIdentifier = "dummy://crashy";
        d.numInputChannels = 0;
        d.numOutputChannels = 2;
    }
};

class DummyCrashFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "DummyCrashFormat"; }
    bool fileMightContainThisPluginType (const juce::String& s) override { return s.startsWith ("dummy://"); }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    void createPluginInstance (const juce::PluginDescription&,
                               double, int,
                               PluginCreationCallback cb) override
    {
        cb (std::make_unique<DummyPluginInstance>(), {});
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override
    {
        return false;
    }
};
}  // namespace

TEST (AppShell, CrashBannerAppearsOnMarkCrashedAndClearsOnUnload)
{
    ScopedTempDir tmp;
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<DummyCrashFormat>());
    mgr.prepareToPlay (48'000.0, 256);

    vstdelayest::app::AppShell shell (mgr);
    shell.setBounds (0, 0, 1000, 700);
    ASSERT_TRUE (shell.createProject (tmp.root().getChildFile ("crash_proj"), "Crash Proj"));

    EXPECT_FALSE (shell.isCrashBannerVisible());

    juce::PluginDescription desc;
    desc.name             = "CrashySynth";
    desc.pluginFormatName = "DummyCrashFormat";
    desc.fileOrIdentifier = "dummy://crashy";
    desc.numOutputChannels = 2;

    const auto id = mgr.loadPlugin (desc);
    ASSERT_NE (id, 0u);
    shell.refreshCrashBanner();
    EXPECT_FALSE (shell.isCrashBannerVisible());

    mgr.markCrashed (id);
    shell.refreshCrashBanner();
    EXPECT_TRUE (shell.isCrashBannerVisible());
    EXPECT_TRUE (shell.getCrashBannerMessage().contains ("CrashySynth"));
    EXPECT_TRUE (shell.getCrashBannerMessage().containsIgnoreCase ("crashed"));

    mgr.unloadPlugin (id);
    shell.refreshCrashBanner();
    EXPECT_FALSE (shell.isCrashBannerVisible());
}
