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

#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/measure/BatchRunner.h>
#include <audio_plugin/project/ProjectIO.h>
#include <audio_plugin/project/ProjectScaffold.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/schemas/Manifest.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_batch").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }

private:
    juce::File dir;
};

}  // namespace

TEST (BatchRunner, BuildCombinedCsvMultipleProjectsAndErrors)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    std::vector<BatchProjectResult> results;

    BatchProjectResult v1;
    v1.projectName = "Violins I";
    v1.status      = BatchProjectStatus::Done;
    {
        BatchArticulationResult art;
        art.name               = "Staccato";
        art.type               = schemas::ArticulationType::Short;
        art.recommendedDelayMs = -42;
        art.recommendedByVelocity = { { 40, -55 }, { 80, -42 }, { 110, -35 } };
        art.nCells             = 18;
        v1.articulations.push_back (art);
    }
    {
        BatchArticulationResult art;
        art.name               = "Sustain";
        art.type               = schemas::ArticulationType::Sustain;
        art.recommendedDelayMs = -110;
        art.nCells             = 12;
        v1.articulations.push_back (art);
    }
    results.push_back (v1);

    BatchProjectResult cellos;
    cellos.projectName = "Cellos, \"Solo\"";
    cellos.status      = BatchProjectStatus::Done;
    {
        BatchArticulationResult art;
        art.name               = "Legato";
        art.type               = schemas::ArticulationType::Legato;
        art.recommendedDelayMs = -85;
        art.nCells             = 24;
        cellos.articulations.push_back (art);
    }
    results.push_back (cellos);

    BatchProjectResult violas;
    violas.projectName  = "Violas";
    violas.status       = BatchProjectStatus::Failed;
    violas.errorMessage = "Could not restore plugin: missing VST3";
    results.push_back (violas);

    BatchProjectResult basses;
    basses.projectName = "Basses";
    basses.status      = BatchProjectStatus::Cancelled;
    results.push_back (basses);

    const std::string csv = buildCombinedCsv (results);

    EXPECT_NE (csv.find ("project,articulation,type,recommended_delay_ms,recommended_by_velocity,n_cells,status,error\n"),
               std::string::npos);
    EXPECT_NE (csv.find ("Violins I,Staccato,short,-42,v40:-55;v80:-42;v110:-35,18,done,\n"),
               std::string::npos);
    EXPECT_NE (csv.find ("Violins I,Sustain,sustain,-110,,12,done,\n"),
               std::string::npos);
    EXPECT_NE (csv.find ("\"Cellos, \"\"Solo\"\"\",Legato,legato,-85,,24,done,\n"),
               std::string::npos);
    EXPECT_NE (csv.find ("Violas,,,,,0,failed,Could not restore plugin: missing VST3\n"),
               std::string::npos);
    EXPECT_NE (csv.find ("Basses,,,,,0,cancelled,\n"),
               std::string::npos);
}

TEST (BatchRunner, BuildCombinedMarkdownGroupedByProject)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    std::vector<BatchProjectResult> results;

    BatchProjectResult v1;
    v1.projectName = "Violins I";
    v1.status      = BatchProjectStatus::Done;
    BatchArticulationResult art;
    art.name                  = "Spiccato";
    art.type                  = schemas::ArticulationType::Short;
    art.recommendedDelayMs    = -30;
    art.recommendedByVelocity = { { 40, -40 }, { 110, -25 } };
    art.nCells                = 10;
    v1.articulations.push_back (art);
    results.push_back (v1);

    BatchProjectResult v2;
    v2.projectName  = "Violins II";
    v2.status       = BatchProjectStatus::Failed;
    v2.errorMessage = "plugin.yaml missing";
    results.push_back (v2);

    const std::string md = buildCombinedMarkdown (results);

    EXPECT_NE (md.find ("# Batch Delay Sheet"), std::string::npos);
    EXPECT_NE (md.find ("Projects: 2 (1 done, 1 failed, 0 cancelled)"), std::string::npos);
    EXPECT_NE (md.find ("## Violins I"), std::string::npos);
    EXPECT_NE (md.find ("| Spiccato | short | -30 ms | v40: -40 ms, v110: -25 ms | 10 |"),
               std::string::npos);
    EXPECT_NE (md.find ("## Violins II"), std::string::npos);
    EXPECT_NE (md.find ("**Failed:** plugin.yaml missing"), std::string::npos);
}

TEST (BatchRunner, ExportCombinedDelaySheetWritesAtomically)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    ScopedTempDir tmp;
    const auto exportDir = tmp.root().getChildFile ("section_export");

    BatchProjectResult r;
    r.projectName = "Horns";
    r.status      = BatchProjectStatus::Done;
    BatchArticulationResult a;
    a.name               = "Marcato";
    a.type               = schemas::ArticulationType::Short;
    a.recommendedDelayMs = -50;
    a.nCells             = 6;
    r.articulations.push_back (a);

    const auto exp = exportCombinedDelaySheet ({ r }, exportDir, true, true);
    ASSERT_TRUE (exp.ok) << exp.errorMessage;
    ASSERT_TRUE (exp.csvFile.existsAsFile());
    ASSERT_TRUE (exp.markdownFile.existsAsFile());
    EXPECT_EQ   (exp.csvFile.getFileName(),      juce::String ("batch_delay_sheet.csv"));
    EXPECT_EQ   (exp.markdownFile.getFileName(), juce::String ("batch_delay_sheet.md"));

    const auto csvContent = exp.csvFile.loadFileAsString().toStdString();
    const auto mdContent  = exp.markdownFile.loadFileAsString().toStdString();
    EXPECT_EQ (csvContent, buildCombinedCsv ({ r }));
    EXPECT_EQ (mdContent,  buildCombinedMarkdown ({ r }));

    // Re-exporting overwrites cleanly.
    r.articulations[0].recommendedDelayMs = -60;
    const auto exp2 = exportCombinedDelaySheet ({ r }, exportDir, true, true);
    ASSERT_TRUE (exp2.ok);
    EXPECT_NE (exp2.csvFile.loadFileAsString().toStdString().find ("-60"), std::string::npos);
}

TEST (BatchRunner, AnalyzeRunForProjectComputesAndWritesBackRecommendations)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    ScopedTempDir tmp;
    const auto projDir = tmp.root().getChildFile ("violins_1");
    project::ProjectScaffold::create (projDir, "Violins I");

    // Add a Short articulation.
    schemas::Articulation stacc;
    stacc.name = "Staccato";
    stacc.type = schemas::ArticulationType::Short;
    const auto staccFile = projDir.getChildFile ("articulations/staccato.yaml");
    io::YamlIO::saveAtomic (staccFile, YAML::convert<schemas::Articulation>::encode (stacc));

    auto proj = project::ProjectIO::load (projDir);
    proj.refresh();

    // Create a synthetic run directory with manifest + features.
    const auto runDir = projDir.getChildFile ("runs/2026-01-01T00-00-00Z");
    const auto featDir = runDir.getChildFile ("features");
    featDir.createDirectory();

    auto writeFeat = [&] (const std::string& cellId, double onsetMs, double peakDbfs)
    {
        YAML::Node root (YAML::NodeType::Map);
        YAML::Node metrics (YAML::NodeType::Map);
        YAML::Node onset (YAML::NodeType::Map);
        onset["rms_derivative"] = onsetMs;
        metrics["onset_ms"]     = onset;
        metrics["peak_dbfs"]    = peakDbfs;
        root["metrics"]         = metrics;
        io::YamlIO::saveAtomic (featDir.getChildFile (cellId + ".yaml"), root);
    };

    schemas::Manifest manifest;
    auto addCell = [&] (const std::string& cellId, double onsetMs, double peakDbfs)
    {
        writeFeat (cellId, onsetMs, peakDbfs);
        schemas::ManifestCell c;
        c.cellId       = cellId;
        c.featuresPath = "features/" + cellId + ".yaml";
        c.audioPath    = "audio/" + cellId + ".wav";
        c.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (c);
    };

    // Velocity 40 -> ~50ms, Velocity 110 -> ~30ms (spread 20ms > 10ms triggers velocity map).
    addCell ("staccato__n60__v40__r0",  49.0, -12.0);
    addCell ("staccato__n60__v40__r1",  51.0, -12.0);
    addCell ("staccato__n60__v110__r0", 29.0, -10.0);
    addCell ("staccato__n60__v110__r1", 31.0, -10.0);
    // Warmup cell: should be ignored.
    addCell ("staccato__n60__v40__r0__warmup", 200.0, -12.0);
    // Silent cell: peak_dbfs < -60 -> should be dropped.
    addCell ("staccato__n60__v40__r2", 500.0, -80.0);

    io::YamlIO::saveAtomic (runDir.getChildFile ("manifest.yaml"),
                            YAML::convert<schemas::Manifest>::encode (manifest));

    const auto artResults = analyzeRunForProject (proj, runDir);
    ASSERT_EQ (artResults.size(), 1u);
    EXPECT_EQ (artResults[0].name, "Staccato");
    EXPECT_EQ (artResults[0].type, schemas::ArticulationType::Short);
    EXPECT_EQ (artResults[0].nCells, 4);
    EXPECT_EQ (artResults[0].recommendedDelayMs, -40);
    ASSERT_EQ (artResults[0].recommendedByVelocity.size(), 2u);
    EXPECT_EQ (artResults[0].recommendedByVelocity.at (40),  -50);
    EXPECT_EQ (artResults[0].recommendedByVelocity.at (110), -30);

    // Verify write-back persisted to staccato.yaml.
    const auto reloaded = io::YamlIO::load (staccFile).as<schemas::Articulation>();
    ASSERT_TRUE (reloaded.recommendedTrackDelayMs.has_value());
    EXPECT_EQ   (*reloaded.recommendedTrackDelayMs, -40);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (40),  -50);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (110), -30);
}

TEST (BatchRunner, AnalyzeRunForProjectWritesBackLegatoAttackRecommendation)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    ScopedTempDir tmp;
    const auto projDir = tmp.root().getChildFile ("legato_proj");
    auto proj = project::ProjectScaffold::create (projDir, "Legato Test");

    schemas::Articulation art;
    art.name = "Performance Legato";
    art.type = schemas::ArticulationType::Legato;
    const auto legFile = projDir.getChildFile ("articulations/performance_legato.yaml");
    io::YamlIO::saveAtomic (legFile, YAML::convert<schemas::Articulation>::encode (art));
    proj.refresh();

    const auto runDir  = projDir.getChildFile ("runs/2026-12-22");
    const auto featDir = runDir.getChildFile ("features");
    featDir.createDirectory();

    schemas::Manifest manifest;
    auto addCell = [&] (const std::string& cellId, double attackMs, double transitionMs)
    {
        const auto relFeat = "features/" + cellId + ".yaml";
        YAML::Node feat;
        feat["metrics"]["peak_dbfs"] = -12.0;
        feat["metrics"]["sustain_onset_ms"][schemas::kDefaultSustainOnsetDetector] = attackMs;
        feat["metrics"]["legato_onset_ms"][schemas::kDefaultLegatoOnsetDetector]   = transitionMs;
        io::YamlIO::saveAtomic (runDir.getChildFile (relFeat), feat);

        schemas::ManifestCell mc;
        mc.cellId       = cellId;
        mc.featuresPath = relFeat;
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);
    };

    addCell ("performancelegato__n62from60_up__v80__r0", 120.0, 160.0);
    addCell ("performancelegato__n64from62_up__v80__r0", 130.0, 168.0);

    io::YamlIO::saveAtomic (runDir.getChildFile ("manifest.yaml"),
                            YAML::convert<schemas::Manifest>::encode (manifest));

    const auto artResults = analyzeRunForProject (proj, runDir);
    ASSERT_EQ (artResults.size(), 1u);
    EXPECT_EQ (artResults[0].recommendedDelayMs, -164);

    const auto reloaded = io::YamlIO::load (legFile).as<schemas::Articulation>();
    ASSERT_TRUE (reloaded.recommendedTrackDelayMs.has_value());
    EXPECT_EQ   (*reloaded.recommendedTrackDelayMs, -164);
    ASSERT_TRUE (reloaded.recommendedAttackDelayMs.has_value());
    EXPECT_EQ   (*reloaded.recommendedAttackDelayMs, -125);
}

TEST (BatchRunner, GracefulContinuationOnErrorsAndMuteRestore)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    ScopedTempDir tmp;

    // Project 1: does not exist on disk.
    const auto missingDir = tmp.root().getChildFile ("missing_proj");

    // Project 2: valid project, no articulations.
    const auto noArtsDir = tmp.root().getChildFile ("no_arts_proj");
    project::ProjectScaffold::create (noArtsDir, "No Arts");

    // Project 3: valid project with articulation, but no plugin.yaml.
    const auto noPluginDir = tmp.root().getChildFile ("no_plugin_proj");
    project::ProjectScaffold::create (noPluginDir, "No Plugin");
    schemas::Articulation art;
    art.name = "Sustain";
    art.type = schemas::ArticulationType::Sustain;
    io::YamlIO::saveAtomic (noPluginDir.getChildFile ("articulations/sustain.yaml"),
                            YAML::convert<schemas::Articulation>::encode (art));

    const auto exportDir = tmp.root().getChildFile ("batch_out");

    hosting::HostedPluginManager mgr;
    EXPECT_FALSE (mgr.isLiveOutputMuted());

    BatchRunner runner (mgr);
    bool finishedCalled = false;
    BatchSummary capturedSummary;
    runner.onFinished = [&] (const BatchSummary& s)
    {
        finishedCalled  = true;
        capturedSummary = s;
    };

    BatchOptions opts;
    opts.projectDirs           = { missingDir, noArtsDir, noPluginDir };
    opts.exportDir             = exportDir;
    opts.writeCombinedCsv      = true;
    opts.writeCombinedMarkdown = true;
    opts.muteLiveOutput        = true;

    ASSERT_TRUE (runner.startManual (opts));
    EXPECT_TRUE (runner.isRunning());
    EXPECT_TRUE (mgr.isLiveOutputMuted());

    int guard = 0;
    while (runner.stepOnce() && ++guard < 32) {}

    EXPECT_FALSE (runner.isRunning());
    EXPECT_FALSE (mgr.isLiveOutputMuted());
    ASSERT_TRUE  (finishedCalled);
    EXPECT_FALSE (capturedSummary.cancelled);
    ASSERT_EQ    (capturedSummary.projects.size(), 3u);

    for (const auto& p : capturedSummary.projects)
    {
        EXPECT_EQ    (p.status, BatchProjectStatus::Failed);
        EXPECT_FALSE (p.errorMessage.empty());
    }

    EXPECT_TRUE (capturedSummary.csvFile.existsAsFile());
    EXPECT_TRUE (capturedSummary.markdownFile.existsAsFile());
}

TEST (BatchRunner, CancelStopsQueueAndRestoresMute)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    ScopedTempDir tmp;
    const auto dir1 = tmp.root().getChildFile ("p1");
    const auto dir2 = tmp.root().getChildFile ("p2");
    const auto dir3 = tmp.root().getChildFile ("p3");

    hosting::HostedPluginManager mgr;
    EXPECT_FALSE (mgr.isLiveOutputMuted());

    BatchRunner runner (mgr);
    bool finishedCalled = false;
    BatchSummary capturedSummary;
    runner.onFinished = [&] (const BatchSummary& s)
    {
        finishedCalled  = true;
        capturedSummary = s;
    };

    BatchOptions opts;
    opts.projectDirs           = { dir1, dir2, dir3 };
    opts.exportDir             = tmp.root().getChildFile ("out");
    opts.writeCombinedCsv      = true;
    opts.writeCombinedMarkdown = false;
    opts.muteLiveOutput        = true;

    ASSERT_TRUE (runner.startManual (opts));
    EXPECT_TRUE (mgr.isLiveOutputMuted());

    // Process first project (fails because missing), then cancel before project 2.
    EXPECT_TRUE (runner.stepOnce());
    runner.cancel();
    EXPECT_FALSE (runner.stepOnce());

    EXPECT_FALSE (runner.isRunning());
    EXPECT_FALSE (mgr.isLiveOutputMuted());
    ASSERT_TRUE  (finishedCalled);
    EXPECT_TRUE  (capturedSummary.cancelled);
    ASSERT_EQ    (capturedSummary.projects.size(), 3u);
    EXPECT_EQ    (capturedSummary.projects[0].status, BatchProjectStatus::Failed);
    EXPECT_EQ    (capturedSummary.projects[1].status, BatchProjectStatus::Cancelled);
    EXPECT_EQ    (capturedSummary.projects[2].status, BatchProjectStatus::Cancelled);
}
