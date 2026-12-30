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

#include <string>
#include <vector>

#include <juce_core/juce_core.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/project/CaptureSprintSession.h>
#include <audio_plugin/project/PatchIO.h>
#include <audio_plugin/project/ProjectIO.h>
#include <audio_plugin/schemas/BatchPlan.h>
#include <audio_plugin/schemas/Patch.h>
#include <audio_plugin/schemas/Plugin.h>
#include <audio_plugin/ui/widgets/CaptureSprintDialog.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_capture_sprint").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }

    [[nodiscard]] juce::File root() const { return dir; }
    [[nodiscard]] juce::File child (const juce::String& name) const
    {
        return dir.getChildFile (name);
    }

private:
    juce::File dir;
};

juce::PluginDescription makeSyntheticPluginDesc()
{
    juce::PluginDescription desc;
    desc.name             = "Albion Colossus";
    desc.descriptiveName  = "Albion Colossus";
    desc.pluginFormatName = "VST3";
    desc.category         = "Instrument";
    desc.manufacturerName = "Spitfire Audio";
    desc.version          = "1.2.0";
    desc.fileOrIdentifier = "/Library/Audio/Plug-Ins/VST3/Albion Colossus.vst3";
    desc.uniqueId         = 0x41434f4c;
    desc.isInstrument     = true;
    desc.numInputChannels  = 0;
    desc.numOutputChannels = 2;
    return desc;
}

vstdelayest::schemas::BatchPlan makeMixedPlan (const juce::File& outputRoot)
{
    using namespace vstdelayest::schemas;
    BatchPlan plan;
    plan.schemaVersion = 1;
    plan.name          = "Test Sprint Plan";
    plan.outputRoot    = outputRoot.getFullPathName().toStdString();

    {
        BatchInstrument inst;
        inst.id                = "colossus_violins";
        inst.library           = "Albion Colossus";
        inst.instrument        = "Strings Violins";
        inst.projectDir        = "strings_violins";
        inst.status            = BatchItemStatus::NeedsPrep;
        inst.loader            = BatchLoaderType::NeedsManualPrep;
        inst.expressionMapPath = "/tmp/Strings_Violins.expressionmap";
        inst.setupNotes        = "Disable reverb, Close mic";
        inst.lastError         = "stale error";
        plan.instruments.push_back (std::move (inst));
    }
    {
        BatchInstrument inst;
        inst.id                = "colossus_already_done";
        inst.library           = "Albion Colossus";
        inst.instrument        = "Already Done Brass";
        inst.projectDir        = "already_done_brass";
        inst.status            = BatchItemStatus::Done;
        inst.loader            = BatchLoaderType::SavedPatch;
        inst.patchPath         = "patches/brass.yaml";
        plan.instruments.push_back (std::move (inst));
    }
    {
        BatchInstrument inst;
        inst.id                = "colossus_cellos";
        inst.library           = "Albion Colossus";
        inst.instrument        = "Strings Cellos";
        inst.projectDir        = "strings_cellos";
        inst.status            = BatchItemStatus::NeedsPrep;
        inst.loader            = BatchLoaderType::NeedsManualPrep;
        inst.expressionMapPath = "/tmp/Strings_Cellos.expressionmap";
        inst.setupNotes        = "Close + Tree 50/50";
        plan.instruments.push_back (std::move (inst));
    }
    {
        BatchInstrument inst;
        inst.id                = "colossus_basses";
        inst.library           = "Albion Colossus";
        inst.instrument        = "Strings Basses";
        inst.projectDir        = "strings_basses";
        inst.status            = BatchItemStatus::Pending;
        inst.loader            = BatchLoaderType::NeedsManualPrep;  // still needs prep by loader
        plan.instruments.push_back (std::move (inst));
    }
    return plan;
}

void expectVisibleChildrenWithinBoundsAndNonOverlapping (juce::Component& comp,
                                                         int expectedW,
                                                         int expectedH)
{
    std::vector<juce::Component*> visible;
    for (int i = 0; i < comp.getNumChildComponents(); ++i)
    {
        auto* c = comp.getChildComponent (i);
        if (! c->isVisible())
            continue;
        EXPECT_GT (c->getWidth(),  0) << "Child index " << i << " width <= 0";
        EXPECT_GT (c->getHeight(), 0) << "Child index " << i << " height <= 0";
        EXPECT_GE (c->getX(),      0) << "Child index " << i << " x < 0";
        EXPECT_GE (c->getY(),      0) << "Child index " << i << " y < 0";
        EXPECT_LE (c->getRight(),  expectedW) << "Child index " << i << " exceeds width";
        EXPECT_LE (c->getBottom(), expectedH) << "Child index " << i << " exceeds height";
        visible.push_back (c);
    }

    for (std::size_t i = 0; i < visible.size(); ++i)
    {
        for (std::size_t j = i + 1; j < visible.size(); ++j)
        {
            EXPECT_FALSE (visible[i]->getBounds().intersects (visible[j]->getBounds()))
                << "Overlap between child " << i << " ("
                << visible[i]->getBounds().toString().toStdString() << ") and child " << j
                << " (" << visible[j]->getBounds().toString().toStdString() << ")";
        }
    }
}

}  // namespace

// ── CaptureSprintSession tests ───────────────────────────────────────────────

TEST (CaptureSprintSession, LoadsPlanAndFiltersNeedsPrepVsShowAll)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");
    schemas::saveBatchPlan (planFile, makeMixedPlan (outRoot));

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;
    EXPECT_TRUE (session.isLoaded());
    EXPECT_EQ (session.totalCount(), 4);
    EXPECT_EQ (session.needsPrepCount(), 3);
    EXPECT_EQ (session.capturedCount(), 1);

    // Default showAll == false: only the 3 items needing prep are visible.
    EXPECT_FALSE (session.getShowAll());
    ASSERT_EQ (session.visibleIndices().size(), 3u);
    EXPECT_EQ (session.currentVisibleIndex(), 0);
    ASSERT_NE (session.currentInstrument(), nullptr);
    EXPECT_EQ (session.currentInstrument()->id, "colossus_violins");

    // Toggle showAll == true: all 4 items are visible and current selection stays on violins.
    session.setShowAll (true);
    EXPECT_TRUE (session.getShowAll());
    ASSERT_EQ (session.visibleIndices().size(), 4u);
    ASSERT_NE (session.currentInstrument(), nullptr);
    EXPECT_EQ (session.currentInstrument()->id, "colossus_violins");

    // Select the Done item, then turn showAll back off: falls back to first needs_prep item.
    ASSERT_TRUE (session.selectIndex (1));
    EXPECT_EQ (session.currentInstrument()->id, "colossus_already_done");

    session.setShowAll (false);
    ASSERT_EQ (session.visibleIndices().size(), 3u);
    ASSERT_NE (session.currentInstrument(), nullptr);
    EXPECT_EQ (session.currentInstrument()->id, "colossus_violins");
}

TEST (CaptureSprintSession, CaptureCurrentWritesProjectPatchUpdatesPlanAndAdvances)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");
    schemas::saveBatchPlan (planFile, makeMixedPlan (outRoot));

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;

    // Edit setup notes before capture.
    session.setCurrentSetupNotes ("Disable reverb, Close mic, Tightness 100%");

    const auto desc = makeSyntheticPluginDesc();
    const std::string payload = "SYNTHETIC_VST3_STATE_BLOB_0123456789";
    juce::MemoryBlock state (payload.data(), payload.size());

    ASSERT_TRUE (session.captureCurrent (desc, state, 48000, 128, err)) << err;

    // 1. Verify <project_dir> files were scaffolded and written cleanly.
    const auto projDir      = outRoot.getChildFile ("strings_violins");
    const auto projYaml     = projDir.getChildFile ("project.yaml");
    const auto pluginYaml   = projDir.getChildFile ("plugin.yaml");
    const auto patchYaml    = projDir.getChildFile ("patches/strings-violins.yaml");
    const auto stateBinFile = projDir.getChildFile ("patches/state/strings-violins.bin");

    EXPECT_TRUE (projYaml.existsAsFile());
    EXPECT_TRUE (pluginYaml.existsAsFile());
    EXPECT_TRUE (patchYaml.existsAsFile());
    EXPECT_TRUE (stateBinFile.existsAsFile());

    // Load project back via ProjectIO and verify pointers.
    const auto loadedProj = project::ProjectIO::load (projDir);
    EXPECT_EQ (loadedProj.data().pluginYaml, "plugin.yaml");
    EXPECT_EQ (loadedProj.data().patchYaml,  "patches/strings-violins.yaml");
    EXPECT_EQ (loadedProj.data().notes,      "Disable reverb, Close mic, Tightness 100%");

    // Load plugin.yaml back and verify description + host settings.
    const auto loadedPlugin = io::YamlIO::load (pluginYaml).as<schemas::Plugin>();
    EXPECT_EQ (loadedPlugin.name, "Albion Colossus");
    EXPECT_EQ (loadedPlugin.path, "/Library/Audio/Plug-Ins/VST3/Albion Colossus.vst3");
    EXPECT_EQ (loadedPlugin.host.sampleRate, 48000);
    EXPECT_EQ (loadedPlugin.host.blockSize,  128);
    EXPECT_FALSE (loadedPlugin.descriptionXml.empty());

    // Load patch.yaml + binary sidecar back and verify state bytes round-trip.
    const auto loadedPatch = io::YamlIO::load (patchYaml).as<schemas::Patch>();
    const auto loadedBlob  = project::PatchIO::loadStateBlob (patchYaml, loadedPatch);
    EXPECT_EQ (loadedBlob.getSize(), state.getSize());
    EXPECT_EQ (std::memcmp (loadedBlob.getData(), state.getData(), state.getSize()), 0);

    // 2. Verify batch_plan.yaml was atomically updated on disk.
    const auto reloadedPlan = schemas::loadBatchPlan (planFile);
    ASSERT_EQ (reloadedPlan.instruments.size(), 4u);
    const auto& updatedInst = reloadedPlan.instruments[0];
    EXPECT_EQ (updatedInst.loader,       schemas::BatchLoaderType::SavedPatch);
    EXPECT_EQ (updatedInst.status,       schemas::BatchItemStatus::Pending);
    EXPECT_EQ (updatedInst.patchPath,    "patches/strings-violins.yaml");
    EXPECT_EQ (updatedInst.pluginName,   "Albion Colossus");
    EXPECT_EQ (updatedInst.pluginFormat, "VST3");
    EXPECT_EQ (updatedInst.pluginPath,   "/Library/Audio/Plug-Ins/VST3/Albion Colossus.vst3");
    EXPECT_TRUE (updatedInst.lastError.empty());
    EXPECT_EQ (updatedInst.setupNotes,   "Disable reverb, Close mic, Tightness 100%");

    // 3. Cursor automatically advanced to the next uncaptured item (cellos).
    EXPECT_EQ (session.needsPrepCount(), 2);
    EXPECT_EQ (session.capturedCount(),  2);
    ASSERT_EQ (session.visibleIndices().size(), 2u);
    ASSERT_NE (session.currentInstrument(), nullptr);
    EXPECT_EQ (session.currentInstrument()->id, "colossus_cellos");

    // 4. Ready project dirs includes the newly captured project, and CLI command references plan.
    const auto ready = session.readyProjectDirs();
    ASSERT_EQ (ready.size(), 1u);
    EXPECT_EQ (ready[0], projDir);
    EXPECT_NE (session.cliCommand().find (planFile.getFullPathName().toStdString()),
               std::string::npos);
}

TEST (CaptureSprintSession, NavigationSkipMarkSkippedPreviousAndSelectIndex)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");
    schemas::saveBatchPlan (planFile, makeMixedPlan (outRoot));

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;

    // Initial: visible = [violins, cellos, basses]
    EXPECT_FALSE (session.previous());
    EXPECT_EQ (session.currentInstrument()->id, "colossus_violins");

    // skipCurrent() advances without changing status (violins remains NeedsPrep)
    EXPECT_TRUE (session.skipCurrent());
    EXPECT_EQ (session.currentInstrument()->id, "colossus_cellos");
    EXPECT_EQ (session.getPlan().instruments[0].status, schemas::BatchItemStatus::NeedsPrep);

    // previous() goes back to violins
    EXPECT_TRUE (session.previous());
    EXPECT_EQ (session.currentInstrument()->id, "colossus_violins");

    // selectIndex() jumps directly to basses (visible index 2)
    EXPECT_TRUE (session.selectIndex (2));
    EXPECT_EQ (session.currentInstrument()->id, "colossus_basses");
    EXPECT_FALSE (session.skipCurrent());   // already at last item
    EXPECT_FALSE (session.selectIndex (99));
    EXPECT_FALSE (session.selectIndex (-1));

    // markSkipped() on cellos (visible index 1) persists Skipped to disk and advances to basses
    ASSERT_TRUE (session.selectIndex (1));
    EXPECT_EQ (session.currentInstrument()->id, "colossus_cellos");
    ASSERT_TRUE (session.markSkipped (err)) << err;

    const auto reloaded = schemas::loadBatchPlan (planFile);
    EXPECT_EQ (reloaded.instruments[2].status, schemas::BatchItemStatus::Skipped);
    // basses still has loader == NeedsManualPrep, so cursor advances to basses
    ASSERT_NE (session.currentInstrument(), nullptr);
    EXPECT_EQ (session.currentInstrument()->id, "colossus_basses");
}

TEST (CaptureSprintSession, CreatesSprintPlanFromExpressionMapsFolder)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto mapsDir    = tmp.child ("maps");
    const auto outputRoot = tmp.child ("sprint_out");
    const auto planFile   = outputRoot.getChildFile ("batch_plan.yaml");
    mapsDir.createDirectory();

    // Create synthetic .expressionmap, .plist, and an unrelated .txt file (out of alphabetical order)
    mapsDir.getChildFile ("Zebra_Horns.plist").replaceWithText ("<plist/>");
    mapsDir.getChildFile ("Alpha Violins.expressionmap").replaceWithText ("<InstrumentMap/>");
    mapsDir.getChildFile ("Middle Cellos.EXPRESSIONMAP").replaceWithText ("<InstrumentMap/>");
    mapsDir.getChildFile ("README.txt").replaceWithText ("ignore me");

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.createFromExpressionMapsFolder (
        mapsDir, outputRoot, "SINE Berlin", planFile, err)) << err;

    EXPECT_TRUE (planFile.existsAsFile());
    EXPECT_EQ (session.totalCount(), 3);
    EXPECT_EQ (session.needsPrepCount(), 3);
    EXPECT_EQ (session.capturedCount(), 0);

    // Reload from disk and verify alphabetical ordering & fields
    const auto reloaded = schemas::loadBatchPlan (planFile);
    ASSERT_EQ (reloaded.instruments.size(), 3u);

    EXPECT_EQ (reloaded.instruments[0].instrument, "Alpha Violins");
    EXPECT_EQ (reloaded.instruments[1].instrument, "Middle Cellos");
    EXPECT_EQ (reloaded.instruments[2].instrument, "Zebra_Horns");

    for (const auto& inst : reloaded.instruments)
    {
        EXPECT_EQ (inst.library, "SINE Berlin");
        EXPECT_EQ (inst.status,  schemas::BatchItemStatus::NeedsPrep);
        EXPECT_EQ (inst.loader,  schemas::BatchLoaderType::NeedsManualPrep);
        EXPECT_FALSE (inst.id.empty());
        EXPECT_FALSE (inst.projectDir.empty());
        EXPECT_FALSE (inst.expressionMapPath.empty());
    }
}

// ── CaptureSprintDialog UI layout & interaction tests ────────────────────────

TEST (CaptureSprintDialog, LayoutHasPositiveNonOverlappingBounds)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager manager;
    ui::widgets::CaptureSprintDialog dialog (manager);

    for (const auto [w, h] : std::vector<std::pair<int, int>> { { 860, 620 }, { 900, 640 }, { 1100, 740 } })
    {
        dialog.setBounds (0, 0, w, h);
        dialog.resized();
        expectVisibleChildrenWithinBoundsAndNonOverlapping (dialog, w, h);
    }
}

TEST (CaptureSprintDialog, KeyboardShortcutCapturesWithInjectedStateProvider)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");
    schemas::saveBatchPlan (planFile, makeMixedPlan (outRoot));

    hosting::HostedPluginManager manager;
    ui::widgets::CaptureSprintDialog dialog (manager);
    dialog.setBounds (0, 0, 860, 620);
    dialog.resized();

    ASSERT_TRUE (dialog.loadPlanFile (planFile));
    EXPECT_EQ (dialog.getSession().needsPrepCount(), 3);

    const std::string payload = "DIALOG_SHORTCUT_STATE_BYTES";
    dialog.setTestStateProvider (
        makeSyntheticPluginDesc(),
        [payload]
        {
            return juce::MemoryBlock (payload.data(), payload.size());
        });

    // Trigger Cmd+S / Ctrl+S
    const bool handled = dialog.keyPressed (
        juce::KeyPress ('s', juce::ModifierKeys::commandModifier, 0));
    EXPECT_TRUE (handled);

    EXPECT_EQ (dialog.getSession().needsPrepCount(), 2);
    EXPECT_EQ (dialog.getSession().capturedCount(),  2);
    ASSERT_NE (dialog.getSession().currentInstrument(), nullptr);
    EXPECT_EQ (dialog.getSession().currentInstrument()->id, "colossus_cellos");
    EXPECT_TRUE (outRoot.getChildFile ("strings_violins/project.yaml").existsAsFile());
}

TEST (CaptureSprintSession, ResolvesRelativeAndAbsoluteProjectDirsConsistently)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto planDir  = tmp.child ("plans");
    planDir.createDirectory();
    const auto planFile = planDir.getChildFile ("batch_plan.yaml");
    const auto absProj  = tmp.child ("abs_project");

    schemas::BatchPlan plan;
    plan.schemaVersion = 1;
    plan.name          = "Relative Paths Plan";
    plan.outputRoot    = "../out_projects";

    {
        schemas::BatchInstrument inst;
        inst.id         = "rel_inst";
        inst.projectDir = "violins";
        inst.status     = schemas::BatchItemStatus::NeedsPrep;
        inst.loader     = schemas::BatchLoaderType::NeedsManualPrep;
        plan.instruments.push_back (inst);
    }
    {
        schemas::BatchInstrument inst;
        inst.id         = "abs_inst";
        inst.projectDir = absProj.getFullPathName().toStdString();
        inst.status     = schemas::BatchItemStatus::NeedsPrep;
        inst.loader     = schemas::BatchLoaderType::NeedsManualPrep;
        plan.instruments.push_back (inst);
    }
    schemas::saveBatchPlan (planFile, plan);

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;

    EXPECT_EQ (session.resolveInstrumentProjectDir (session.getPlan().instruments[0]),
               tmp.child ("out_projects/violins"));
    EXPECT_EQ (session.resolveInstrumentProjectDir (session.getPlan().instruments[1]),
               absProj);

    // Also verify empty output_root resolves relative to planFile's directory.
    plan.outputRoot.clear();
    schemas::saveBatchPlan (planFile, plan);
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;
    EXPECT_EQ (session.resolveInstrumentProjectDir (session.getPlan().instruments[0]),
               planDir.getChildFile ("violins"));
}

TEST (CaptureSprintSession, DeduplicatesIdsAndProjectDirsFromExpressionMapsFolder)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto mapsDir    = tmp.child ("dup_maps");
    const auto outputRoot = tmp.child ("dup_out");
    const auto planFile   = outputRoot.getChildFile ("batch_plan.yaml");
    mapsDir.createDirectory();

    // Colliding stems across .expressionmap / .plist and punctuation variants
    mapsDir.getChildFile ("Violins.expressionmap").replaceWithText ("<InstrumentMap/>");
    mapsDir.getChildFile ("Violins.plist").replaceWithText ("<plist/>");
    mapsDir.getChildFile ("Violins!.expressionmap").replaceWithText ("<InstrumentMap/>");

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.createFromExpressionMapsFolder (
        mapsDir, outputRoot, "Colossus", planFile, err)) << err;

    const auto val = schemas::validateBatchPlan (session.getPlan());
    EXPECT_TRUE (val.ok);
    ASSERT_EQ (session.getPlan().instruments.size(), 3u);

    std::set<std::string> ids;
    std::set<std::string> dirs;
    for (const auto& inst : session.getPlan().instruments)
    {
        EXPECT_TRUE (ids.insert (inst.id).second) << "Duplicate id: " << inst.id;
        EXPECT_TRUE (dirs.insert (inst.projectDir).second) << "Duplicate projectDir: " << inst.projectDir;
    }
}

TEST (CaptureSprintSession, CliCommandEscapesShellMetacharactersInPath)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto trickyDir = tmp.child ("My $100 \"Orchestra\" `Sprint`");
    trickyDir.createDirectory();
    const auto planFile = trickyDir.getChildFile ("batch_plan.yaml");
    schemas::saveBatchPlan (planFile, makeMixedPlan (tmp.child ("projects")));

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;

    const auto cmd = session.cliCommand();
    EXPECT_NE (cmd.find ("\\$100"), std::string::npos) << cmd;
    EXPECT_NE (cmd.find ("\\\"Orchestra\\\""), std::string::npos) << cmd;
    EXPECT_NE (cmd.find ("\\`Sprint\\`"), std::string::npos) << cmd;
}

TEST (CaptureSprintSession, ShowAllAndCapturingLastNeedsPrepKeepsCursorValid)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");
    schemas::saveBatchPlan (planFile, makeMixedPlan (outRoot));

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;

    const auto desc = makeSyntheticPluginDesc();
    const std::string payload = "STATE_BYTES";
    juce::MemoryBlock state (payload.data(), payload.size());

    // Capture all 3 NeedsPrep items with showAll == false
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_NE (session.currentInstrument(), nullptr);
        ASSERT_TRUE (session.captureCurrent (desc, state, 48000, 128, err)) << err;
    }

    EXPECT_EQ (session.needsPrepCount(), 0);
    EXPECT_TRUE (session.visibleIndices().empty());
    EXPECT_EQ (session.currentVisibleIndex(), -1);
    EXPECT_EQ (session.currentInstrument(), nullptr);

    // Toggle showAll == true: all 4 items appear and cursor snaps to 0
    session.setShowAll (true);
    ASSERT_EQ (session.visibleIndices().size(), 4u);
    EXPECT_EQ (session.currentVisibleIndex(), 0);
    ASSERT_NE (session.currentInstrument(), nullptr);

    // Re-capturing while showAll == true advances cleanly without going out of bounds
    ASSERT_TRUE (session.selectIndex (3));
    ASSERT_TRUE (session.captureCurrent (desc, state, 48000, 128, err)) << err;
    EXPECT_GE (session.currentVisibleIndex(), 0);
    EXPECT_LT (session.currentVisibleIndex(), 4);
    ASSERT_NE (session.currentInstrument(), nullptr);

    // Toggle showAll back to false when 0 items need prep -> empty, cursor == -1
    session.setShowAll (false);
    EXPECT_TRUE (session.visibleIndices().empty());
    EXPECT_EQ (session.currentVisibleIndex(), -1);
    EXPECT_EQ (session.currentInstrument(), nullptr);
}

TEST (CaptureSprintDialog, ShortcutWorksWhenSetupNotesEditorIsOriginatingComponent)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");
    schemas::saveBatchPlan (planFile, makeMixedPlan (outRoot));

    hosting::HostedPluginManager manager;
    ui::widgets::CaptureSprintDialog dialog (manager);
    dialog.setBounds (0, 0, 900, 640);
    dialog.resized();

    ASSERT_TRUE (dialog.loadPlanFile (planFile));

    const std::string payload = "NOTES_FOCUSED_SHORTCUT_STATE";
    dialog.setTestStateProvider (
        makeSyntheticPluginDesc(),
        [payload]
        {
            return juce::MemoryBlock (payload.data(), payload.size());
        });

    // Locate the child TextEditor (setupNotesEditor) and verify Cmd+S / Ctrl+S
    // dispatched through it does not get swallowed as text input.
    juce::TextEditor* notesEditor = nullptr;
    for (int i = 0; i < dialog.getNumChildComponents(); ++i)
    {
        if (auto* te = dynamic_cast<juce::TextEditor*> (dialog.getChildComponent (i)))
        {
            notesEditor = te;
            break;
        }
    }
    ASSERT_NE (notesEditor, nullptr);
    const auto textBefore = notesEditor->getText();

    // Simulate ComponentPeer::handleKeyPress dispatch when setupNotesEditor has focus:
    // JUCE runs attached KeyListeners BEFORE TextEditor::keyPressed, so CaptureSprintDialog's
    // KeyListener intercepts Cmd+S / Ctrl+S before TextEditor can swallow it as text input.
    const juce::KeyPress cmdS ('s', juce::ModifierKeys::commandModifier, 's');
    EXPECT_TRUE (dialog.keyPressed (cmdS, notesEditor));

    EXPECT_EQ (dialog.getSession().needsPrepCount(), 2);
    EXPECT_EQ (dialog.getSession().capturedCount(),  2);
    EXPECT_TRUE (outRoot.getChildFile ("strings_violins/project.yaml").existsAsFile());
    // Captured setup notes were not corrupted by an 's' keystroke
    const auto reloaded = schemas::loadBatchPlan (planFile);
    EXPECT_EQ (reloaded.instruments[0].setupNotes, textBefore.toStdString());
}

TEST (CaptureSprintSession, CaptureCurrentImportsExpressionMapArticulations)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto mapsDir = tmp.child ("maps");
    mapsDir.createDirectory();
    const auto plistFile = mapsDir.getChildFile ("Violins.plist");
    plistFile.replaceWithText (R"xml(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>Name</key><string>Violins</string>
  <key>Articulations</key>
  <array>
    <dict>
      <key>Name</key><string>Spiccato</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>24</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
    <dict>
      <key>Name</key><string>Legato</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>26</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
  </array>
</dict>
</plist>)xml");

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.createFromExpressionMapsFolder (mapsDir, outRoot, "Test Strings", planFile, err)) << err;

    const std::string payload = "FAKE_STATE_BYTES";
    juce::MemoryBlock state (payload.data(), payload.size());
    ASSERT_TRUE (session.captureCurrent (makeSyntheticPluginDesc(), state, 48000, 512, err)) << err;

    const auto projDir = outRoot.getChildFile ("violins");
    const auto proj = project::ProjectIO::load (projDir);
    EXPECT_TRUE (proj.hasArticulations());
    EXPECT_EQ (proj.articulationFiles().size(), 2u);
}

TEST (CaptureSprintSession, CreateFromExpressionMapsAppliesSprintOptions)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto mapsDir    = tmp.child ("maps_opts");
    const auto outputRoot = tmp.child ("out_opts");
    const auto planFile   = outputRoot.getChildFile ("batch_plan.yaml");
    mapsDir.createDirectory();
    mapsDir.getChildFile ("Violins.expressionmap").replaceWithText ("<InstrumentMap/>");
    mapsDir.getChildFile ("Cellos.plist").replaceWithText ("<plist/>");

    project::CaptureSprintSession session;
    std::string err;
    const project::CreateSprintOptions opts { "survey", false };
    ASSERT_TRUE (session.createFromExpressionMapsFolder (
        mapsDir, outputRoot, "CSS", planFile, err, opts)) << err;

    const auto reloaded = schemas::loadBatchPlan (planFile);
    ASSERT_EQ (reloaded.instruments.size(), 2u);
    for (const auto& inst : reloaded.instruments)
    {
        EXPECT_EQ (inst.priority,        2);
        EXPECT_EQ (inst.samplingProfile, "survey");
        EXPECT_FALSE (inst.cc1OffForShorts);
    }
}

TEST (CaptureSprintSession, PerInstrumentSettersPersistAndTakeEffectInCapture)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto mapsDir = tmp.child ("maps_setters");
    mapsDir.createDirectory();

    const char* kThreeArtPlist = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>Name</key><string>Strings</string>
  <key>Articulations</key>
  <array>
    <dict>
      <key>Name</key><string>Spiccato</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>24</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
    <dict>
      <key>Name</key><string>Legato</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>26</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
    <dict>
      <key>Name</key><string>Tremolo FX</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>28</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
  </array>
</dict>
</plist>)xml";

    mapsDir.getChildFile ("Alpha_Violins.plist").replaceWithText (kThreeArtPlist);
    mapsDir.getChildFile ("Beta_Cellos.plist").replaceWithText (kThreeArtPlist);

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.createFromExpressionMapsFolder (
        mapsDir, outRoot, "Test Strings", planFile, err)) << err;

    // 1. Mutate Alpha_Violins: priority (clamped), Survey profile, cc1OffForShorts = false,
    //    and include only spiccato + legato (excluding fx).
    ASSERT_TRUE (session.setCurrentPriority (0, err)) << err;  // clamps to 1
    EXPECT_EQ (session.currentInstrument()->priority, 1);
    ASSERT_TRUE (session.setCurrentPriority (99, err)) << err; // clamps to 4
    EXPECT_EQ (session.currentInstrument()->priority, 4);
    ASSERT_TRUE (session.setCurrentPriority (1, err)) << err;

    ASSERT_TRUE (session.setCurrentSamplingProfile ("survey", err)) << err;
    ASSERT_TRUE (session.setCurrentCc1OffForShorts (false, err)) << err;
    ASSERT_TRUE (session.setCurrentArticulationFilters (
        { " spiccato ", "legato", "" }, { "fx" }, err)) << err;

    // Verify atomic persistence to batch_plan.yaml before capture
    {
        const auto reloaded = schemas::loadBatchPlan (planFile);
        ASSERT_EQ (reloaded.instruments.size(), 2u);
        const auto& v = reloaded.instruments[0];
        EXPECT_EQ (v.priority, 1);
        EXPECT_EQ (v.samplingProfile, "survey");
        EXPECT_FALSE (v.cc1OffForShorts);
        EXPECT_EQ (v.articulationInclude, (std::vector<std::string> { "spiccato", "legato" }));
        EXPECT_EQ (v.articulationExclude, (std::vector<std::string> { "fx" }));
    }

    const std::string payload = "FAKE_STATE_BYTES";
    juce::MemoryBlock state (payload.data(), payload.size());
    ASSERT_TRUE (session.captureCurrent (makeSyntheticPluginDesc(), state, 48000, 512, err)) << err;

    // Verify Alpha_Violins imported ONLY Spiccato & Legato (Tremolo FX filtered out),
    // and Spiccato does NOT have cc1Override == {-1} because cc1OffForShorts == false,
    // and Survey sampling profile downsampled the grid.
    {
        const auto projDir = outRoot.getChildFile ("alpha_violins");
        const auto proj    = project::ProjectIO::load (projDir);
        ASSERT_EQ (proj.articulationFiles().size(), 2u);

        const auto spicFile = projDir.getChildFile ("articulations/spiccato.yaml");
        const auto legFile  = projDir.getChildFile ("articulations/legato.yaml");
        const auto fxFile   = projDir.getChildFile ("articulations/tremolo_fx.yaml");
        ASSERT_TRUE (spicFile.existsAsFile());
        ASSERT_TRUE (legFile.existsAsFile());
        EXPECT_FALSE (fxFile.existsAsFile());

        const auto spic = io::YamlIO::load (spicFile).as<schemas::Articulation>();
        EXPECT_FALSE (spic.cc1Override.has_value());
        EXPECT_GT (spic.range.step, 3);  // Survey downsamples range.step from default 3
    }

    // 2. Now on Beta_Cellos (cc1OffForShorts == true by default, Full profile):
    //    set include filter to "spiccato" only, capture, and verify cc1Override == {-1}.
    ASSERT_NE (session.currentInstrument(), nullptr);
    EXPECT_EQ (session.currentInstrument()->instrument, "Beta_Cellos");
    EXPECT_TRUE (session.currentInstrument()->cc1OffForShorts);
    ASSERT_TRUE (session.setCurrentArticulationFilters ({ "spiccato" }, {}, err)) << err;

    ASSERT_TRUE (session.captureCurrent (makeSyntheticPluginDesc(), state, 48000, 512, err)) << err;

    {
        const auto projDir  = outRoot.getChildFile ("beta_cellos");
        const auto proj     = project::ProjectIO::load (projDir);
        ASSERT_EQ (proj.articulationFiles().size(), 1u);

        const auto spicFile = projDir.getChildFile ("articulations/spiccato.yaml");
        ASSERT_TRUE (spicFile.existsAsFile());
        const auto spic = io::YamlIO::load (spicFile).as<schemas::Articulation>();
        ASSERT_TRUE (spic.cc1Override.has_value());
        EXPECT_EQ (*spic.cc1Override, (std::vector<int> { -1 }));
        EXPECT_EQ (spic.range.step, 3);  // Full profile keeps default range.step
    }
}

TEST (CaptureSprintDialog, ShortcutWorksWhenNotesEditorFocusedAndArticulationTablePresent)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");
    schemas::saveBatchPlan (planFile, makeMixedPlan (outRoot));

    hosting::HostedPluginManager manager;
    ui::widgets::CaptureSprintDialog dialog (manager);
    dialog.setBounds (0, 0, 920, 680);
    dialog.resized();

    ASSERT_TRUE (dialog.loadPlanFile (planFile));

    const std::string payload = "NOTES_FOCUSED_SHORTCUT_STATE";
    dialog.setTestStateProvider (
        makeSyntheticPluginDesc(),
        [payload]
        {
            return juce::MemoryBlock (payload.data(), payload.size());
        });

    std::vector<juce::TextEditor*> editors;
    int tableCount = 0;
    for (int i = 0; i < dialog.getNumChildComponents(); ++i)
    {
        if (auto* te = dynamic_cast<juce::TextEditor*> (dialog.getChildComponent (i)))
            editors.push_back (te);
        if (dynamic_cast<juce::TableListBox*> (dialog.getChildComponent (i)) != nullptr)
            ++tableCount;
    }
    // Expect only setupNotesEditor (Include/Exclude editors replaced by the articulation table)
    ASSERT_EQ (editors.size(), 1u);
    EXPECT_EQ (tableCount, 1);

    const juce::KeyPress cmdS ('s', juce::ModifierKeys::commandModifier, 's');
    EXPECT_TRUE (dialog.keyPressed (cmdS, editors[0]));
    EXPECT_EQ (dialog.getSession().needsPrepCount(), 2);
}

TEST (CaptureSprintSession, IgnoresCubaseDirectionsMapsInArtConductorAndPairedFolders)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    // 1. Inside an "Art Conductor" path: ignore all " D.expressionmap" / "_D" / "-D",
    //    even without a sibling A, while keeping " A.expressionmap" and names merely ending in 'd'.
    const auto acDir = tmp.child ("Art Conductor Cubase/Strings");
    acDir.createDirectory();
    acDir.getChildFile ("CSSS17 Violins 1 A.expressionmap").replaceWithText ("<InstrumentMap/>");
    acDir.getChildFile ("CSSS17 Violins 1 D.expressionmap").replaceWithText ("<InstrumentMap/>");
    acDir.getChildFile ("Solo Cello D.expressionmap").replaceWithText ("<InstrumentMap/>");
    acDir.getChildFile ("Woodwind.expressionmap").replaceWithText ("<InstrumentMap/>");

    const auto acFiles = project::CaptureSprintSession::findExpressionMapFiles (acDir);
    ASSERT_EQ (acFiles.size(), 2u);
    EXPECT_EQ (acFiles[0].getFileName(), "CSSS17 Violins 1 A.expressionmap");
    EXPECT_EQ (acFiles[1].getFileName(), "Woodwind.expressionmap");

    // 2. Outside an "Art Conductor" path: skip " D.expressionmap" when paired with " A.expressionmap",
    //    but keep an unpaired "Horn D.expressionmap".
    const auto genericDir = tmp.child ("OtherMaps");
    genericDir.createDirectory();
    genericDir.getChildFile ("Cellos A.expressionmap").replaceWithText ("<InstrumentMap/>");
    genericDir.getChildFile ("Cellos D.expressionmap").replaceWithText ("<InstrumentMap/>");
    genericDir.getChildFile ("Horn D.expressionmap").replaceWithText ("<InstrumentMap/>");

    const auto genFiles = project::CaptureSprintSession::findExpressionMapFiles (genericDir);
    ASSERT_EQ (genFiles.size(), 2u);
    EXPECT_EQ (genFiles[0].getFileName(), "Cellos A.expressionmap");
    EXPECT_EQ (genFiles[1].getFileName(), "Horn D.expressionmap");
}

TEST (CaptureSprintSession, UpgradingDoneInstrumentFromSurveyToFullResetsStatusAndArticulations)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto mapsDir = tmp.child ("maps");
    mapsDir.createDirectory();
    mapsDir.getChildFile ("Violins.plist").replaceWithText (R"xml(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>Name</key><string>Violins</string>
  <key>Articulations</key>
  <array>
    <dict>
      <key>Name</key><string>Legato</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>24</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
  </array>
</dict>
</plist>)xml");

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");

    project::CreateSprintOptions opts;
    opts.samplingProfile = "survey";
    project::CaptureSprintSession session (tmp.child ("user_profiles.yaml"));
    std::string err;
    ASSERT_TRUE (session.createFromExpressionMapsFolder (
        mapsDir, outRoot, "Test Strings", planFile, err, opts)) << err;

    // Capture in Survey mode so articulations/legato.yaml gets Survey overrides.
    const std::string payload = "FAKE_STATE";
    juce::MemoryBlock state (payload.data(), payload.size());
    ASSERT_TRUE (session.captureCurrent (makeSyntheticPluginDesc(), state, 48000, 512, err)) << err;

    const auto legFile = outRoot.getChildFile ("violins/articulations/legato.yaml");
    ASSERT_TRUE (legFile.existsAsFile());
    {
        const auto leg = io::YamlIO::load (legFile).as<schemas::Articulation>();
        EXPECT_TRUE (leg.repetitionsOverride.has_value());
        EXPECT_EQ (*leg.repetitionsOverride, 2);
        EXPECT_GT (leg.range.step, 3);
        ASSERT_TRUE (leg.legato.has_value());
        EXPECT_EQ (leg.legato->intervals.size(), 2u);
    }

    // Mark instrument Done on disk (simulating a completed Survey batch run) and reload.
    {
        auto diskPlan = schemas::loadBatchPlan (planFile);
        diskPlan.instruments[0].status = schemas::BatchItemStatus::Done;
        schemas::saveBatchPlan (planFile, diskPlan);
    }

    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;
    session.setShowAll (true);
    ASSERT_NE (session.currentInstrument(), nullptr);
    EXPECT_EQ (session.currentInstrument()->status, schemas::BatchItemStatus::Done);
    EXPECT_TRUE (session.readyProjectDirs().empty());

    // Upgrade from Survey -> Full.
    ASSERT_TRUE (session.setCurrentSamplingProfile ("full", err)) << err;

    // 1. Status is automatically reset from Done -> Pending in batch_plan.yaml,
    //    and readyProjectDirs() now includes ONLY this upgraded instrument.
    const auto reloadedPlan = schemas::loadBatchPlan (planFile);
    EXPECT_EQ (reloadedPlan.instruments[0].samplingProfile, "full");
    EXPECT_EQ (reloadedPlan.instruments[0].status, schemas::BatchItemStatus::Pending);
    ASSERT_EQ (session.readyProjectDirs().size(), 1u);

    // 2. Existing articulation YAML is restored to Full defaults.
    const auto legAfter = io::YamlIO::load (legFile).as<schemas::Articulation>();
    EXPECT_FALSE (legAfter.velocitiesOverride.has_value());
    EXPECT_FALSE (legAfter.repetitionsOverride.has_value());
    EXPECT_FALSE (legAfter.warmupRepetitionsOverride.has_value());
    EXPECT_EQ (legAfter.range.step, 3);
    ASSERT_TRUE (legAfter.legato.has_value());
    EXPECT_EQ (legAfter.legato->intervals, schemas::LegatoConfig {}.intervals);
}

TEST (CaptureSprintSession, Cc1ShortsFiltersAndResetToPendingResetDoneStatus)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");

    schemas::BatchPlan plan;
    plan.schemaVersion = 1;
    plan.name          = "Reset Test";
    plan.outputRoot    = outRoot.getFullPathName().toStdString();
    {
        schemas::BatchInstrument inst;
        inst.id             = "inst_1";
        inst.instrument     = "Violins 1";
        inst.projectDir     = "violins_1";
        inst.loader         = schemas::BatchLoaderType::SavedPatch;
        inst.patchPath      = "patches/violins_1.yaml";
        inst.status         = schemas::BatchItemStatus::Done;
        inst.cc1OffForShorts = true;
        plan.instruments.push_back (inst);
    }
    schemas::saveBatchPlan (planFile, plan);

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;
    session.setShowAll (true);

    // 1. Toggling Disable CC1 on Shorts resets Done -> Pending in batch_plan.yaml.
    ASSERT_TRUE (session.setCurrentCc1OffForShorts (false, err)) << err;
    EXPECT_EQ (schemas::loadBatchPlan (planFile).instruments[0].status, schemas::BatchItemStatus::Pending);

    // Re-mark Done and verify changing articulation filters resets Done -> Pending.
    {
        auto p = schemas::loadBatchPlan (planFile);
        p.instruments[0].status = schemas::BatchItemStatus::Done;
        schemas::saveBatchPlan (planFile, p);
    }
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;
    session.setShowAll (true);
    ASSERT_TRUE (session.setCurrentArticulationFilters ({ "legato" }, {}, err)) << err;
    EXPECT_EQ (schemas::loadBatchPlan (planFile).instruments[0].status, schemas::BatchItemStatus::Pending);

    // Re-mark Done and verify explicit resetCurrentToPending resets Done -> Pending.
    {
        auto p = schemas::loadBatchPlan (planFile);
        p.instruments[0].status = schemas::BatchItemStatus::Done;
        schemas::saveBatchPlan (planFile, p);
    }
    ASSERT_TRUE (session.loadPlan (planFile, err)) << err;
    session.setShowAll (true);
    ASSERT_TRUE (session.resetCurrentToPending (err)) << err;
    EXPECT_EQ (schemas::loadBatchPlan (planFile).instruments[0].status, schemas::BatchItemStatus::Pending);
}

TEST (CaptureSprintSession, BalancedAndCustomProfilesEmbedInPlanAndUpdateArticulations)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto mapsDir = tmp.child ("maps_prof");
    mapsDir.createDirectory();
    mapsDir.getChildFile ("Violins.plist").replaceWithText (R"xml(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>Name</key><string>Violins</string>
  <key>Articulations</key>
  <array>
    <dict>
      <key>Name</key><string>Legato</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>24</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
    <dict>
      <key>Name</key><string>Spiccato</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>26</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
  </array>
</dict>
</plist>)xml");

    const auto outRoot          = tmp.child ("projects");
    const auto planFile         = tmp.child ("batch_plan.yaml");
    const auto userProfilesFile = tmp.child ("profiles.yaml");

    project::CaptureSprintSession session (userProfilesFile);
    std::string err;

    // 1. Save a custom profile with cc1 + cc11 into isolated user profiles.yaml.
    schemas::SamplingProfileConfig customCfg;
    customCfg.targetNotes       = 4;
    customCfg.velocities        = { 55, 105 };
    customCfg.cc1               = { 40, 110 };
    customCfg.cc11              = { 80, 127 };
    customCfg.maxRepetitions    = 3;
    customCfg.warmupRepetitions = 1;
    customCfg.legatoIntervals   = { 2, 5 };
    customCfg.legatoDirections  = { schemas::LegatoDirection::Up };

    EXPECT_FALSE (session.saveCustomProfile ("balanced", customCfg, err));  // cannot overwrite built-in
    ASSERT_TRUE (session.saveCustomProfile ("strings_cc", customCfg, err)) << err;

    const auto names = session.availableProfileNames();
    EXPECT_EQ (names, (std::vector<std::string> { "full", "smart", "balanced", "survey", "strings_cc" }));

    // 2. Create plan with "balanced", capture, and inspect articulation YAMLs.
    project::CreateSprintOptions opts;
    opts.samplingProfile = "balanced";
    ASSERT_TRUE (session.createFromExpressionMapsFolder (
        mapsDir, outRoot, "Strings", planFile, err, opts)) << err;

    const std::string payload = "FAKE_STATE";
    juce::MemoryBlock state (payload.data(), payload.size());
    ASSERT_TRUE (session.captureCurrent (makeSyntheticPluginDesc(), state, 48000, 512, err)) << err;

    const auto legFile  = outRoot.getChildFile ("violins/articulations/legato.yaml");
    const auto spicFile = outRoot.getChildFile ("violins/articulations/spiccato.yaml");
    ASSERT_TRUE (legFile.existsAsFile());
    ASSERT_TRUE (spicFile.existsAsFile());

    {
        const auto leg = io::YamlIO::load (legFile).as<schemas::Articulation>();
        EXPECT_EQ (leg.repetitionsOverride, std::optional<int> (4));
        ASSERT_TRUE (leg.legato.has_value());
        EXPECT_EQ (leg.legato->intervals, (std::vector<int> { 2, 7 }));
    }

    // 3. Switch instrument to custom profile "strings_cc": must embed into plan.profiles
    //    and update legato.yaml (including cc1/cc11) while keeping spiccato.yaml cc1 locked (-1).
    session.setShowAll (true);
    ASSERT_TRUE (session.setCurrentSamplingProfile ("strings_cc", err)) << err;

    const auto reloadedPlan = schemas::loadBatchPlan (planFile);
    EXPECT_EQ (reloadedPlan.instruments[0].samplingProfile, "strings_cc");
    ASSERT_EQ (reloadedPlan.profiles.count ("strings_cc"), 1u);
    EXPECT_EQ (reloadedPlan.profiles.at ("strings_cc"), customCfg);
    EXPECT_TRUE (schemas::validateBatchPlan (reloadedPlan).ok);

    {
        const auto leg  = io::YamlIO::load (legFile).as<schemas::Articulation>();
        const auto spic = io::YamlIO::load (spicFile).as<schemas::Articulation>();
        EXPECT_EQ (leg.cc1Override, (std::optional<std::vector<int>> { { 40, 110 } }));
        EXPECT_EQ (leg.cc11Override, (std::optional<std::vector<int>> { { 80, 127 } }));
        EXPECT_EQ (leg.repetitionsOverride, std::optional<int> (3));
        EXPECT_EQ (leg.legato->directions, (std::vector<schemas::LegatoDirection> { schemas::LegatoDirection::Up }));
        // Spiccato has cc1OffForShorts == true -> cc1Override remains {-1}
        EXPECT_EQ (spic.cc1Override, (std::optional<std::vector<int>> { { -1 } }));
        EXPECT_EQ (spic.cc11Override, (std::optional<std::vector<int>> { { 80, 127 } }));
    }

    // 4. Delete custom profile: rejects built-in, removes custom from plan & user file, resets instrument to "full".
    EXPECT_FALSE (session.deleteCustomProfile ("full", err));
    ASSERT_TRUE (session.deleteCustomProfile ("strings_cc", err)) << err;

    const auto afterDelete = schemas::loadBatchPlan (planFile);
    EXPECT_EQ (afterDelete.profiles.count ("strings_cc"), 0u);
    EXPECT_EQ (afterDelete.instruments[0].samplingProfile, "full");
    EXPECT_TRUE (schemas::loadUserSamplingProfiles (userProfilesFile).empty());
}

TEST (CaptureSprintSession, ArticulationTableExactMeasureAndTypeOverrides)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto mapsDir  = tmp.child ("maps");
    const auto outRoot  = tmp.child ("projects");
    const auto planFile = tmp.child ("batch_plan.yaml");
    mapsDir.createDirectory();

    const std::string mapPlist = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>Articulations</key>
  <array>
    <dict>
      <key>ArticulationID</key><integer>1</integer>
      <key>Name</key><string>Long</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>24</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
    <dict>
      <key>ArticulationID</key><integer>2</integer>
      <key>Name</key><string>Long Unison</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>25</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
    <dict>
      <key>ArticulationID</key><integer>3</integer>
      <key>Name</key><string>Spiccato</string>
      <key>Output</key>
      <dict>
        <key>Status</key><string>Note On</string>
        <key>MB1</key><integer>26</integer>
        <key>ValueLow</key><integer>100</integer>
      </dict>
    </dict>
  </array>
</dict>
</plist>)xml";
    mapsDir.getChildFile ("Strings.plist").replaceWithText (mapPlist);

    project::CaptureSprintSession session;
    std::string err;
    ASSERT_TRUE (session.createFromExpressionMapsFolder (mapsDir, outRoot, "TestLib", planFile, err)) << err;

    auto rows = session.currentArticulationRows();
    ASSERT_EQ (rows.size(), 3u);
    EXPECT_EQ (rows[0].name, "Long");
    EXPECT_TRUE (rows[0].measure);
    EXPECT_EQ (rows[1].name, "Long Unison");
    EXPECT_TRUE (rows[1].measure);
    EXPECT_EQ (rows[2].name, "Spiccato");
    EXPECT_EQ (rows[2].type, schemas::ArticulationType::Short);
    EXPECT_TRUE (rows[2].measure);

    // Uncheck "Long" (must NOT accidentally exclude "Long Unison") and override "Spiccato" -> Legato.
    rows[0].measure = false;
    rows[2].type    = schemas::ArticulationType::Legato;
    ASSERT_TRUE (session.setCurrentArticulationConfig (rows, err)) << err;

    // Reload from disk and verify exact include/exclude + type override persisted.
    const auto reloaded = schemas::loadBatchPlan (planFile);
    ASSERT_EQ (reloaded.instruments.size(), 1u);
    EXPECT_EQ (reloaded.instruments[0].articulationInclude, (std::vector<std::string> { "=Long Unison", "=Spiccato" }));
    EXPECT_EQ (reloaded.instruments[0].articulationExclude, (std::vector<std::string> { "=Long" }));
    ASSERT_EQ (reloaded.instruments[0].articulationTypeOverrides.count ("Spiccato"), 1u);
    EXPECT_EQ (reloaded.instruments[0].articulationTypeOverrides.at ("Spiccato"), schemas::ArticulationType::Legato);

    // Capture and verify only "Long Unison" and "Spiccato" (with type Legato) are imported.
    const std::string payload = "STATE_BLOB";
    juce::MemoryBlock state (payload.data(), payload.size());
    ASSERT_TRUE (session.captureCurrent (makeSyntheticPluginDesc(), state, 48000, 512, err)) << err;

    const auto projDir = outRoot.getChildFile ("strings");
    const auto proj    = project::ProjectIO::load (projDir);
    ASSERT_EQ (proj.articulationFiles().size(), 2u);
    EXPECT_FALSE (projDir.getChildFile ("articulations/long.yaml").existsAsFile());
    ASSERT_TRUE (projDir.getChildFile ("articulations/longunison.yaml").existsAsFile());
    ASSERT_TRUE (projDir.getChildFile ("articulations/spiccato.yaml").existsAsFile());

    const auto spic = io::YamlIO::load (projDir.getChildFile ("articulations/spiccato.yaml")).as<schemas::Articulation>();
    EXPECT_EQ (spic.type, schemas::ArticulationType::Legato);
    EXPECT_TRUE (spic.legato.has_value());
}
