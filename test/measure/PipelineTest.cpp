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
// Tests for the measurement pipeline.
//
// Always-on tests cover empty-plan handling and direct manifest read/write
// (no plugin needed).  An opt-in integration test gated by
// VSTDELAYEST_TEST_PLUGIN runs a 4-cell plan end-to-end against a real
// plugin, then re-runs to verify resume, then runs again with cancellation
// to verify partial state.

#include <gtest/gtest.h>

#include <atomic>
#include <cstdlib>

#include <juce_core/juce_core.h>

#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/measure/Pipeline.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/schemas/Manifest.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_pipeline").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }

private:
    juce::File dir;
};

juce::String getEnvPluginPath()
{
    if (const char* env = std::getenv ("VSTDELAYEST_TEST_PLUGIN"))
        return juce::String (juce::CharPointer_UTF8 (env));
    return {};
}

vstdelayest::schemas::Articulation makeSustain (const std::string& name,
                                                  int low, int high, int step)
{
    using namespace vstdelayest::schemas;
    Articulation a;
    a.name  = name;
    a.type  = ArticulationType::Sustain;
    a.range = PlayableRange { low, high, step };
    return a;
}

}  // namespace

// ── Always-on: empty-plan handling ───────────────────────────────────────────

TEST (Pipeline, EmptyPlanProducesEmptyCellList)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;

    measure::Pipeline::Settings s;
    s.outDir   = tmp.root();
    // plan + articulations are default-constructed: zero cells expected.

    measure::Pipeline pipe (s, mgr);
    EXPECT_TRUE (pipe.cells().empty());
}

TEST (Pipeline, RunWithMissingPluginIdFinishesWithoutHang)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;

    measure::Pipeline::Settings s;
    s.outDir   = tmp.root();
    s.measurementDefaults.velocities        = { 80 };
    s.measurementDefaults.repetitions       = 1;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations          = { makeSustain ("sustain", 60, 60, 1) };
    s.pluginId               = 9'999;  // not loaded

    measure::Pipeline pipe (s, mgr);
    pipe.startThread();
    ASSERT_TRUE (pipe.waitForThreadToExit (5'000));

    const auto p = pipe.snapshotProgress();
    EXPECT_TRUE  (p.finished);
    EXPECT_FALSE (p.cancelled);
    // No cells were rendered; pipeline aborted cleanly when it discovered the
    // plugin instance was missing.
    EXPECT_EQ (p.doneCells,   0);
    EXPECT_EQ (p.failedCells, 0);
}

// ── Opt-in integration: VSTDELAYEST_TEST_PLUGIN ──────────────────────────────

TEST (Pipeline, IntegrationFourCellPlanThenResumeThenCancel)
{
    const auto pluginPath = getEnvPluginPath();
    if (pluginPath.isEmpty())
        GTEST_SKIP() << "VSTDELAYEST_TEST_PLUGIN env var not set";
    if (! juce::File (pluginPath).exists())
        GTEST_SKIP() << "Plugin path does not exist: " << pluginPath;

    using namespace vstdelayest;
    ScopedTempDir tmp;
    hosting::HostedPluginManager mgr;
    mgr.prepareToPlay (48'000.0, 64);

    auto& fm = mgr.getFormatManager();
    juce::OwnedArray<juce::PluginDescription> descs;
    for (int i = 0; i < fm.getNumFormats(); ++i)
    {
        fm.getFormat (i)->findAllTypesForFile (descs, pluginPath);
        if (! descs.isEmpty()) break;
    }
    ASSERT_FALSE (descs.isEmpty());

    const auto pluginId = mgr.loadPlugin (*descs.getFirst());
    ASSERT_NE (pluginId, 0u);

    // Build a 4-cell plan: 2 articulations × 2 notes × 1 velocity × 1 rep.
    auto art1 = makeSustain ("a", 60, 62, 2);
    auto art2 = makeSustain ("b", 60, 62, 2);

    measure::Pipeline::Settings s;
    s.outDir   = tmp.root().getChildFile ("run");
    s.measurementDefaults.velocities        = { 80 };
    s.measurementDefaults.repetitions       = 1;
    s.measurementDefaults.warmupRepetitions = 0;
    s.articulations          = { art1, art2 };
    s.pluginId               = pluginId;
    s.pluginName             = descs.getFirst()->name.toStdString();
    s.pluginPath             = pluginPath.toStdString();

    // ── Phase 1: full run ────────────────────────────────────────────────────
    // Use runSynchronously instead of startThread because some hosted plugins
    // (Vital is one) hang when processBlock is invoked from a generic JUCE
    // worker thread.  In production the UI runs the pipeline on a thread that
    // has the message-thread guarantee via JUCE's MessageManager::Lock; tests
    // here just call run() directly to keep the integration test focused on
    // the pipeline's per-cell logic, not its thread-pool wiring.
    {
        measure::Pipeline pipe (s, mgr);
        ASSERT_EQ (pipe.cells().size(), 4u);
        pipe.runSynchronously();

        const auto p = pipe.snapshotProgress();
        EXPECT_TRUE (p.finished);
        EXPECT_EQ   (p.totalCells,   4);
        EXPECT_EQ   (p.doneCells,    4);
        EXPECT_EQ   (p.failedCells,  0);
        EXPECT_EQ   (p.skippedCells, 0);

        const auto manifestFile = s.outDir.getChildFile ("manifest.yaml");
        ASSERT_TRUE (manifestFile.existsAsFile());
        const auto m = io::YamlIO::load (manifestFile).as<schemas::Manifest>();
        ASSERT_EQ (m.cells.size(), 4u);
        for (const auto& c : m.cells)
            EXPECT_EQ (c.status, schemas::CellStatus::Done);

        // Every WAV + features file landed in the right place.
        for (const auto& c : m.cells)
        {
            EXPECT_TRUE (s.outDir.getChildFile (juce::String (c.audioPath))   .existsAsFile());
            EXPECT_TRUE (s.outDir.getChildFile (juce::String (c.featuresPath)).existsAsFile());
        }
    }

    // ── Phase 2: re-run is a no-op (resume) ──────────────────────────────────
    {
        measure::Pipeline pipe (s, mgr);
        pipe.runSynchronously();

        const auto p = pipe.snapshotProgress();
        EXPECT_EQ (p.doneCells,    0);
        EXPECT_EQ (p.skippedCells, 4);
    }

    // ── Phase 3: cancel after the second cell ────────────────────────────────
    {
        // Use a fresh out dir so the resume path doesn't short-circuit.
        s.outDir = tmp.root().getChildFile ("run-cancel");

        measure::Pipeline pipe (s, mgr);
        std::atomic<int> completedThisRun { 0 };
        pipe.onCellComplete = [&] (const std::string&, schemas::CellStatus st)
        {
            if (st == schemas::CellStatus::Done
                && completedThisRun.fetch_add (1, std::memory_order_acq_rel) == 1)
                pipe.cancel();   // cancel after the 2nd done cell
        };
        pipe.runSynchronously();

        const auto p = pipe.snapshotProgress();
        EXPECT_TRUE (p.finished);
        EXPECT_TRUE (p.cancelled);
        EXPECT_EQ   (p.doneCells, 2);
        EXPECT_LT   (p.doneCells, p.totalCells);

        const auto manifestFile = s.outDir.getChildFile ("manifest.yaml");
        ASSERT_TRUE (manifestFile.existsAsFile());
        const auto m = io::YamlIO::load (manifestFile).as<schemas::Manifest>();
        EXPECT_EQ (m.cells.size(), 2u);
        for (const auto& c : m.cells)
            EXPECT_EQ (c.status, schemas::CellStatus::Done);
    }

    mgr.unloadPlugin (pluginId);
}
