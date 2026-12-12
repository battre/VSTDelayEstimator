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

#include <audio_plugin/analysis/HtmlReport.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/project/Project.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/schemas/Manifest.h>

namespace
{

using namespace vstdelayest;

struct TempReportProject
{
    juce::File root;
    juce::File runDir;

    TempReportProject()
    {
        root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("vstdelayest_htmlreport_test_"
                                  + juce::String (juce::Random::getSystemRandom().nextInt64()));
        root.createDirectory();
        root.getChildFile ("articulations").createDirectory();
        runDir = root.getChildFile ("runs/run1");
        runDir.createDirectory();
        runDir.getChildFile ("cells").createDirectory();
    }

    ~TempReportProject() { root.deleteRecursively(); }

    void writeFeatures (const std::string& relPath, const YAML::Node& node)
    {
        const auto f = runDir.getChildFile (juce::String (relPath));
        f.getParentDirectory().createDirectory();
        io::YamlIO::saveAtomic (f, node);
    }
};

}  // namespace

TEST (HtmlReport, GeneratesSelfContainedReportWithOverviewDrilldownsAndSvgCharts)
{
    TempReportProject tmp;

    // Articulations: Short + Legato (produces 3 rows: Spiccato, Legato Attack, Legato Transition)
    schemas::Articulation spicc;
    spicc.name               = "Spiccato";
    spicc.type               = schemas::ArticulationType::Short;
    spicc.range              = schemas::PlayableRange { 55, 79, 6 };
    spicc.chosenTrackDelayMs = -42;
    schemas::RoundRobinReport rr;
    rr.count         = 4;
    spicc.roundRobin = rr;
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/spiccato.yaml"), YAML::Node (spicc));

    schemas::Articulation leg;
    leg.name                 = "Legato";
    leg.type                 = schemas::ArticulationType::Legato;
    leg.range                = schemas::PlayableRange { 55, 79, 6 };
    leg.chosenTrackDelayMs   = -115;
    leg.chosenAttackDelayMs  = -80;
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legato.yaml"), YAML::Node (leg));

    schemas::Project ps;
    ps.name          = "Violins I & II <Test>";
    ps.articulations = { "articulations/spiccato.yaml", "articulations/legato.yaml" };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName    = "Kontakt 7";
    manifest.pluginVersion = "7.10.0";
    manifest.sampleRate    = 48000;
    manifest.blockSize     = 512;
    manifest.pdcSamples    = 480;
    manifest.startedAt     = "2026-12-11T20:00:00Z";
    manifest.finishedAt    = "2026-12-11T20:01:00Z";

    auto addShortCell = [&] (const std::string& id, double ms, double peakDb = -12.0,
                             std::optional<double> manual = std::nullopt)
    {
        schemas::ManifestCell mc;
        mc.cellId       = id;
        mc.featuresPath = "cells/" + id + ".yaml";
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);

        YAML::Node root;
        root["metrics"]["onset_ms"]["rms_derivative"] = ms;
        root["metrics"]["peak_dbfs"]                  = peakDb;
        if (manual.has_value())
            root["manual_anchor_ms"] = *manual;
        tmp.writeFeatures (mc.featuresPath, root);
    };

    // Spiccato cells across 2 pitches x 2 velocities x 2 reps (+ 1 warmup + 1 silent)
    addShortCell ("spiccato__n55__v40__r0", 52.0);
    addShortCell ("spiccato__n55__v40__r1", 55.0);
    addShortCell ("spiccato__n55__v110__r0", 38.0);
    addShortCell ("spiccato__n55__v110__r1", 40.0, -10.0, 41.0);
    addShortCell ("spiccato__n72__v40__r0", 48.0);
    addShortCell ("spiccato__n72__v40__r1", 50.0);
    addShortCell ("spiccato__n72__v110__r0", 35.0);
    addShortCell ("spiccato__n72__v110__r1", 37.0);
    addShortCell ("spiccato__n55__v80__r0__warmup", 250.0);  // must be skipped
    addShortCell ("spiccato__n79__v80__r0", 300.0, -90.0);    // silent, must be skipped

    auto addLegatoCell = [&] (const std::string& id, double atkMs, double transMs)
    {
        schemas::ManifestCell mc;
        mc.cellId       = id;
        mc.featuresPath = "cells/" + id + ".yaml";
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);

        YAML::Node root;
        root["metrics"]["sustain_onset_ms"]["perceptual_attack_time"] = atkMs;
        root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"]  = transMs;
        root["metrics"]["legato_onset_ms"]["harmonic_energy_balance"] = transMs + 150.0;
        root["metrics"]["peak_dbfs"]                                  = -14.0;
        tmp.writeFeatures (mc.featuresPath, root);
    };

    addLegatoCell ("legato__n62from60_up__v80__r0",   82.0, 110.0);
    addLegatoCell ("legato__n62from60_up__v80__r1",   85.0, 114.0);
    addLegatoCell ("legato__n67from60_up__v80__r0",   80.0, 128.0);
    addLegatoCell ("legato__n60from62_down__v80__r0", 84.0, 102.0);
    addLegatoCell ("legato__n60from67_down__v80__r0", 83.0, 120.0);

    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    const auto outFile = tmp.root.getChildFile ("report.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);

    ASSERT_TRUE (res.ok) << res.errorMessage;
    EXPECT_TRUE (outFile.existsAsFile());
    EXPECT_EQ (res.articulationRowCount, 3);
    EXPECT_EQ (res.totalCellsIncluded, 13);

    const auto html = outFile.loadFileAsString();
    EXPECT_TRUE (html.contains ("<!DOCTYPE html>"));
    // HTML escaping of project name
    EXPECT_TRUE (html.contains ("Violins I &amp; II &lt;Test&gt;"));
    EXPECT_FALSE (html.contains ("Violins I & II <Test>"));
    // Self-contained: no external scripts or stylesheets
    EXPECT_FALSE (html.contains ("http://"));
    EXPECT_FALSE (html.contains ("https://"));
    // Core sections & metrics
    EXPECT_TRUE (html.contains ("Kontakt 7"));
    EXPECT_TRUE (html.contains ("IQR (p25&#8211;p75)"));
    EXPECT_TRUE (html.contains ("SD (&#177;)"));
    EXPECT_TRUE (html.contains ("Legato Attack"));
    EXPECT_TRUE (html.contains ("Legato Transition"));
    EXPECT_TRUE (html.contains ("-42 ms"));   // chosen Spiccato
    EXPECT_TRUE (html.contains ("-115 ms"));  // chosen Legato Transition
    EXPECT_TRUE (html.contains ("-80 ms"));   // chosen Legato Attack
    EXPECT_TRUE (html.contains ("114.0 ms")); // targeted_spectral_flux median (not harmonic_energy_balance +150ms)
    EXPECT_FALSE (html.contains ("264.0 ms"));
    // Visual charts + drilldowns
    EXPECT_TRUE (html.contains ("<svg class=\"chart-svg\""));
    EXPECT_TRUE (html.contains ("<svg class=\"mini-svg\""));
    EXPECT_TRUE (html.contains ("Pitch Dependence"));
    EXPECT_TRUE (html.contains ("Velocity Dependence"));
    EXPECT_TRUE (html.contains ("Legato Direction &amp; Interval"));
    EXPECT_TRUE (html.contains ("RR Jitter"));
    EXPECT_TRUE (html.contains ("Suggested Track-Delay Groups"));
    EXPECT_TRUE (html.contains ("Largest Deviations from Median"));
    // Warmup & silent cells excluded
    EXPECT_FALSE (html.contains ("spiccato__n55__v80__r0__warmup"));
    EXPECT_FALSE (html.contains ("spiccato__n79__v80__r0"));
}

TEST (HtmlReport, FailsCleanlyWhenRunDirMissing)
{
    TempReportProject tmp;
    schemas::Project ps;
    ps.name = "Empty";
    project::Project proj (tmp.root, ps);

    const auto missingRun = tmp.root.getChildFile ("runs/does_not_exist");
    const auto outFile    = tmp.root.getChildFile ("report.html");
    const auto res        = analysis::writeHtmlReport (proj, missingRun, outFile);

    EXPECT_FALSE (res.ok);
    EXPECT_TRUE (res.errorMessage.isNotEmpty());
    EXPECT_FALSE (outFile.existsAsFile());
}
