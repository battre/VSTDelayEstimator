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

#include <cmath>
#include <limits>

#include <juce_core/juce_core.h>

#include <audio_plugin/app/AppShell.h>
#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/measure/PlanExpansion.h>
#include <audio_plugin/project/Project.h>
#include <audio_plugin/project/ProjectIO.h>
#include <audio_plugin/project/ProjectScaffold.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/schemas/Manifest.h>
#include <audio_plugin/ui/pages/MeasurePage.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_measurepage").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }

private:
    juce::File dir;
};

vstdelayest::schemas::Articulation makeShortArticulation (const std::string& name,
                                                          int low, int high, int step)
{
    vstdelayest::schemas::Articulation a;
    a.name       = name;
    a.type       = vstdelayest::schemas::ArticulationType::Short;
    a.range.low  = low;
    a.range.high = high;
    a.range.step = step;
    a.prefix.settleMs = 50;
    return a;
}

vstdelayest::schemas::Articulation makeSustainArticulation (const std::string& name,
                                                            int low, int high, int step)
{
    vstdelayest::schemas::Articulation a;
    a.name       = name;
    a.type       = vstdelayest::schemas::ArticulationType::Sustain;
    a.range.low  = low;
    a.range.high = high;
    a.range.step = step;
    a.prefix.settleMs = 50;
    return a;
}

vstdelayest::schemas::Articulation makeLegatoArticulation (const std::string& name,
                                                           int low, int high, int step,
                                                           int holdFirstMs)
{
    vstdelayest::schemas::Articulation a;
    a.name       = name;
    a.type       = vstdelayest::schemas::ArticulationType::Legato;
    a.range.low  = low;
    a.range.high = high;
    a.range.step = step;
    a.prefix.settleMs = 50;

    vstdelayest::schemas::LegatoConfig leg;
    leg.intervals   = { 2, 7 };
    leg.directions  = { vstdelayest::schemas::LegatoDirection::Up,
                        vstdelayest::schemas::LegatoDirection::Down };
    leg.holdFirstMs = holdFirstMs;
    a.legato = leg;
    return a;
}

}  // namespace

// ── Pre-run cell count & duration estimation ────────────────────────────────

TEST (MeasureEstimate, ShortSustainLegatoCellCountsAndDurations)
{
    using namespace vstdelayest;

    schemas::MeasurementDefaults defaults;
    defaults.velocities        = { 64, 100 };
    defaults.cc1Values         = { 64 };
    defaults.cc11Values        = { 127 };
    defaults.repetitions       = 3;
    defaults.warmupRepetitions = 1;

    // 3 notes (60, 66, 72) × 2 vels × (1 warmup + 3 reps) = 24 cells
    const auto spiccato = makeShortArticulation ("Spiccato", 60, 72, 6);
    const auto shortEst = measure::estimateArticulationRun (spiccato, defaults);
    EXPECT_EQ (shortEst.totalCells, 24);
    EXPECT_EQ (shortEst.warmupCells, 6);
    EXPECT_EQ (shortEst.measurementCells, 18);
    EXPECT_GT (shortEst.renderedAudioSec, 20.0);
    EXPECT_GT (shortEst.estimatedWallSec, 0.0);
    EXPECT_LT (shortEst.estimatedWallSec, shortEst.renderedAudioSec);

    // Sustain has the same grid (24 cells) but longer audio per cell than Short.
    const auto sustain    = makeSustainArticulation ("Sustain", 60, 72, 6);
    const auto sustainEst = measure::estimateArticulationRun (sustain, defaults);
    EXPECT_EQ (sustainEst.totalCells, 24);
    EXPECT_GT (sustainEst.renderedAudioSec, shortEst.renderedAudioSec * 2.5);
    EXPECT_GT (sustainEst.estimatedWallSec, shortEst.estimatedWallSec);

    // Legato: notes 60, 66, 72; high = 72.
    //   60 + 2 = 62 <= 72 (Up, Down)  -> 2 pairs
    //   60 + 7 = 67 <= 72 (Up, Down)  -> 2 pairs
    //   66 + 2 = 68 <= 72 (Up, Down)  -> 2 pairs
    //   66 + 7 = 73 >  72 (skipped)
    //   72 + 2 = 74 >  72 (skipped)
    //   72 + 7 = 79 >  72 (skipped)
    // Total: 6 (note, interval, dir) × 2 vels × 4 (warmup+reps) = 48 cells.
    const auto legato    = makeLegatoArticulation ("Legato", 60, 72, 6, 1500);
    const auto legatoEst = measure::estimateArticulationRun (legato, defaults);
    EXPECT_EQ (legatoEst.totalCells, 48);
    EXPECT_EQ (legatoEst.warmupCells, 12);
    EXPECT_EQ (legatoEst.measurementCells, 36);
    EXPECT_GT (legatoEst.renderedAudioSec, 150.0);

    // Combined estimate sums all articulations.
    const auto combined = measure::estimateRun ({ spiccato, sustain, legato }, defaults);
    EXPECT_EQ (combined.totalCells, shortEst.totalCells + sustainEst.totalCells + legatoEst.totalCells);
    EXPECT_NEAR (combined.renderedAudioSec,
                 shortEst.renderedAudioSec + sustainEst.renderedAudioSec + legatoEst.renderedAudioSec,
                 1e-6);
    EXPECT_NEAR (combined.estimatedWallSec,
                 shortEst.estimatedWallSec + sustainEst.estimatedWallSec + legatoEst.estimatedWallSec,
                 1e-6);
}

TEST (MeasureEstimate, ZeroCellArticulationProducesZeroDuration)
{
    using namespace vstdelayest;

    schemas::MeasurementDefaults defaults;
    defaults.velocities        = {};
    defaults.repetitions       = 3;
    defaults.warmupRepetitions = 1;

    const auto art = makeShortArticulation ("Empty", 60, 72, 6);
    const auto est = measure::estimateArticulationRun (art, defaults);
    EXPECT_EQ (est.totalCells, 0);
    EXPECT_EQ (est.warmupCells, 0);
    EXPECT_EQ (est.measurementCells, 0);
    EXPECT_DOUBLE_EQ (est.renderedAudioSec, 0.0);
    EXPECT_DOUBLE_EQ (est.estimatedWallSec, 0.0);
}

TEST (MeasureEstimate, FormatDurationEstimateCoversAllRanges)
{
    using vstdelayest::measure::formatDurationEstimate;

    EXPECT_EQ (formatDurationEstimate (-5.0), "0s");
    EXPECT_EQ (formatDurationEstimate (0.0), "0s");
    EXPECT_EQ (formatDurationEstimate (std::numeric_limits<double>::quiet_NaN()), "0s");
    EXPECT_EQ (formatDurationEstimate (0.4), "<1s");
    EXPECT_EQ (formatDurationEstimate (1.0), "1s");
    EXPECT_EQ (formatDurationEstimate (45.2), "45s");
    EXPECT_EQ (formatDurationEstimate (60.0), "1m");
    EXPECT_EQ (formatDurationEstimate (80.0), "1m 20s");
    EXPECT_EQ (formatDurationEstimate (3600.0), "1h");
    EXPECT_EQ (formatDurationEstimate (3900.0), "1h 5m");
}

TEST (MeasureEstimate, DensifyRangeStepForMinSamplesTargetsFiftySamples)
{
    using namespace vstdelayest;

    schemas::MeasurementDefaults defaults;
    defaults.velocities        = { 80 };
    defaults.cc1Values         = { 80 };
    defaults.cc11Values        = { 127 };
    defaults.repetitions       = 1;
    defaults.warmupRepetitions = 1;

    // Narrow RR=1 sustain (e.g. Harmonics 55..79, step 3 -> 9 cells):
    // drops all the way to step 1 (25 cells, finest possible).
    auto harmonics = makeSustainArticulation ("Harmonics", 55, 79, 3);
    EXPECT_TRUE (measure::densifyRangeStepForMinSamples (harmonics, defaults, 50));
    EXPECT_EQ (harmonics.range.step, 1);
    EXPECT_EQ (measure::estimateArticulationRun (harmonics, defaults).measurementCells, 25);

    // Standard RR=1 sustain (55..97, step 3 -> 15 cells): drops to step 1 (43 cells).
    auto longArt = makeSustainArticulation ("Long", 55, 97, 3);
    EXPECT_TRUE (measure::densifyRangeStepForMinSamples (longArt, defaults, 50));
    EXPECT_EQ (longArt.range.step, 1);
    EXPECT_EQ (measure::estimateArticulationRun (longArt, defaults).measurementCells, 43);

    // Wide range with 2 velocities (21..108, step 6 -> 15 * 2 = 30 cells):
    // picks largest step reaching >= 50 (step 3 -> 30 * 2 = 60 cells).
    auto wideArt = makeSustainArticulation ("Piano", 21, 108, 6);
    wideArt.velocitiesOverride = { 40, 110 };
    EXPECT_TRUE (measure::densifyRangeStepForMinSamples (wideArt, defaults, 50));
    EXPECT_EQ (wideArt.range.step, 3);
    EXPECT_EQ (measure::estimateArticulationRun (wideArt, defaults).measurementCells, 60);

    // Multi-RR articulation already >= 50 cells is left untouched.
    auto spiccato = makeShortArticulation ("Spiccato", 55, 97, 3);
    spiccato.velocitiesOverride  = { 40, 80, 110 };
    spiccato.repetitionsOverride = 4;
    EXPECT_FALSE (measure::densifyRangeStepForMinSamples (spiccato, defaults, 50));
    EXPECT_EQ (spiccato.range.step, 3);
}

// ── Auto-new-folder resolution on Start ─────────────────────────────────────

TEST (MeasureOutputDir, PreservesNonexistentAndEmptyCustomDirs)
{
    using vstdelayest::ui::pages::MeasurePage;

    ScopedTempDir tmp;
    const auto projectRoot = tmp.root().getChildFile ("proj");
    projectRoot.createDirectory();

    // Nonexistent custom directory is preserved as-is.
    const auto brandNew = tmp.root().getChildFile ("custom_new_run");
    const auto res1 = MeasurePage::resolveOutputDirForStart (brandNew, projectRoot);
    EXPECT_EQ (res1.dir, brandNew);
    EXPECT_FALSE (res1.rotatedFromNonEmpty);

    // Existing but empty custom directory is preserved as-is.
    const auto emptyCustom = tmp.root().getChildFile ("custom_empty_run");
    ASSERT_TRUE (emptyCustom.createDirectory().wasOk());
    const auto res2 = MeasurePage::resolveOutputDirForStart (emptyCustom, projectRoot);
    EXPECT_EQ (res2.dir, emptyCustom);
    EXPECT_FALSE (res2.rotatedFromNonEmpty);
}

TEST (MeasureOutputDir, RotatesToFreshTimestampedDirWhenTargetIsNonEmpty)
{
    using vstdelayest::ui::pages::MeasurePage;

    ScopedTempDir tmp;
    const auto projectRoot = tmp.root().getChildFile ("proj");
    projectRoot.createDirectory();

    // Empty requested dir → generates fresh dir under <projectRoot>/runs/.
    const auto resEmpty = MeasurePage::resolveOutputDirForStart (juce::File{}, projectRoot);
    EXPECT_FALSE (resEmpty.rotatedFromNonEmpty);
    EXPECT_TRUE (resEmpty.dir.isAChildOf (projectRoot.getChildFile ("runs")));
    EXPECT_FALSE (resEmpty.dir.exists());

    // Simulate a completed run by creating manifest.yaml inside that directory.
    ASSERT_TRUE (resEmpty.dir.createDirectory().wasOk());
    ASSERT_TRUE (resEmpty.dir.getChildFile ("manifest.yaml").replaceWithText ("schema_version: 1\n"));

    // Calling resolveOutputDirForStart again on the non-empty folder must rotate
    // to a brand-new nonexistent timestamped folder under runs/.
    const auto resRotated = MeasurePage::resolveOutputDirForStart (resEmpty.dir, projectRoot);
    EXPECT_TRUE (resRotated.rotatedFromNonEmpty);
    EXPECT_FALSE (resRotated.mergingIntoExisting);
    EXPECT_NE (resRotated.dir, resEmpty.dir);
    EXPECT_TRUE (resRotated.dir.isAChildOf (projectRoot.getChildFile ("runs")));
    EXPECT_FALSE (resRotated.dir.exists());

    // When allowMergeIntoExisting is true (user explicitly picked the folder
    // via Browse), keep the existing folder so Pipeline merges/appends into it.
    const auto resMerged = MeasurePage::resolveOutputDirForStart (
        resEmpty.dir, projectRoot, /*allowMergeIntoExisting*/ true);
    EXPECT_FALSE (resMerged.rotatedFromNonEmpty);
    EXPECT_TRUE  (resMerged.mergingIntoExisting);
    EXPECT_EQ    (resMerged.dir, resEmpty.dir);
}

// ── MeasurePage pre-run UI, auto-analyze default, and View Results wiring ──

TEST (MeasurePageUi, PreRunEstimateAndViewResultsVisibility)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto projDir = tmp.root().getChildFile ("demo");
    project::ProjectScaffold::create (projDir, "demo");

    auto proj = project::ProjectIO::load (projDir);
    proj.data().measurementDefaults.velocities        = { 64, 100 };
    proj.data().measurementDefaults.cc1Values         = { 64 };
    proj.data().measurementDefaults.cc11Values        = { 127 };
    proj.data().measurementDefaults.repetitions       = 2;
    proj.data().measurementDefaults.warmupRepetitions = 1;
    project::ProjectIO::save (proj);

    // Add two articulations:
    //   Spiccato: 2 notes (60, 66) × 2 vels × 3 (1+2) = 12 cells
    //   Sustain:  3 notes (60, 66, 72) × 2 vels × 3 (1+2) = 18 cells
    const auto spiccato = makeShortArticulation ("Spiccato", 60, 66, 6);
    const auto sustain  = makeSustainArticulation ("Sustain", 60, 72, 6);
    const auto artDir = proj.root().getChildFile ("articulations");
    io::YamlIO::saveAtomic (artDir.getChildFile ("spiccato.yaml"),
                            YAML::Node (spiccato));
    io::YamlIO::saveAtomic (artDir.getChildFile ("sustain.yaml"),
                            YAML::Node (sustain));
    proj.refresh();

    hosting::HostedPluginManager mgr;
    ui::pages::MeasurePage page (mgr, proj);
    page.setBounds (0, 0, 880, 700);  // default 1100px window - 220px sidebar

    EXPECT_TRUE (page.isAutoAnalyzeEnabled());
    EXPECT_TRUE (page.isProbeVelocityZonesEnabled());
    EXPECT_EQ (page.getNumRows(), 2);
    EXPECT_EQ (page.getEstimatedTotalCells(), 30);
    EXPECT_TRUE (page.getEstimateText().contains ("30 cells"));
    EXPECT_TRUE (page.getEstimateText().contains ("est."));
    EXPECT_FALSE (page.isViewResultsVisibleAndEnabled());

    // Create a valid run dir with manifest.yaml and mark it as lastRunDir.
    const auto runDir = proj.root().getChildFile ("runs").getChildFile ("2026-01-01T12-00-00");
    ASSERT_TRUE (runDir.createDirectory().wasOk());
    schemas::Manifest m;
    io::YamlIO::saveAtomic (runDir.getChildFile ("manifest.yaml"), YAML::Node (m));

    proj.data().lastRunDir = runDir.getRelativePathFrom (proj.root()).toStdString();
    project::ProjectIO::save (proj);

    page.setVisible (true);  // triggers visibilityChanged() -> refreshArticulations() -> refreshState()
    EXPECT_TRUE (page.isViewResultsVisibleAndEnabled());
}

TEST (MeasurePageUi, AppShellViewResultsCallbackNavigatesToAnalyze)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto projDir = tmp.root().getChildFile ("nav_demo");
    hosting::HostedPluginManager mgr;
    app::AppShell shell (mgr);
    ASSERT_TRUE (shell.createProject (projDir, "nav_demo"));

    shell.navigateTo (app::Step::Measure);
    ASSERT_EQ (shell.getCurrentStep(), app::Step::Measure);

    // Find the MeasurePage child inside AppShell and fire its onViewResults callback.
    ui::pages::MeasurePage* measurePage = nullptr;
    for (int i = 0; i < shell.getNumChildComponents(); ++i)
    {
        if (auto* mp = dynamic_cast<ui::pages::MeasurePage*> (shell.getChildComponent (i)))
        {
            measurePage = mp;
            break;
        }
    }
    ASSERT_NE (measurePage, nullptr);
    ASSERT_TRUE (static_cast<bool> (measurePage->onViewResults));

    measurePage->onViewResults();
    EXPECT_EQ (shell.getCurrentStep(), app::Step::Analyze);
}
