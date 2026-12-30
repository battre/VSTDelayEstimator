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
#include <audio_plugin/measure/Cell.h>
#include <audio_plugin/measure/Cc1ZoneProber.h>
#include <audio_plugin/measure/VelocityZoneProber.h>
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
    // Self-contained: no external scripts or stylesheets (only the attribution footer link is allowed)
    EXPECT_FALSE (html.contains ("http://"));
    EXPECT_TRUE (html.contains ("Generated by <a href=\"https://github.com/battre/VSTDelayEstimator\""));
    EXPECT_FALSE (html.replace ("https://github.com/battre/VSTDelayEstimator", "").contains ("https://"));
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

TEST (HtmlReport, CheatsheetLegatoSummaryVelocityTieredStratificationAndEscaping)
{
    TempReportProject tmp;

    // 1. Short articulation with >10 notes (12 notes) to trigger collapsible per-note table
    schemas::Articulation spicc;
    spicc.name  = "Spiccato CS";
    spicc.type  = schemas::ArticulationType::Short;
    spicc.range = schemas::PlayableRange { 55, 79, 2 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/spiccato_cs.yaml"), YAML::Node (spicc));

    // 2. Velocity-tiered Legato articulation (v40 ~ 311 ms, v80 ~ 235 ms, v110 ~ 154 ms)
    schemas::Articulation legEsp;
    legEsp.name  = "Legato Espressivo";
    legEsp.type  = schemas::ArticulationType::Legato;
    legEsp.range = schemas::PlayableRange { 55, 79, 6 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legato_espressivo.yaml"), YAML::Node (legEsp));

    // 3. Legato with 12-semitone octave divergence + hostile name for escaping/CSV injection test
    schemas::Articulation legOct;
    legOct.name  = "=Legato</script><img src=x>";
    legOct.type  = schemas::ArticulationType::Legato;
    legOct.range = schemas::PlayableRange { 55, 79, 6 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legato_oct.yaml"), YAML::Node (legOct));

    schemas::Project ps;
    ps.name          = "CSS Violins 1 </script>";
    ps.articulations = {
        "articulations/spiccato_cs.yaml",
        "articulations/legato_espressivo.yaml",
        "articulations/legato_oct.yaml"
    };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName = "Kontakt 7";
    manifest.sampleRate = 48000;
    manifest.blockSize  = 512;

    auto addShort = [&] (const std::string& id, double ms)
    {
        schemas::ManifestCell mc;
        mc.cellId       = id;
        mc.featuresPath = "cells/" + id + ".yaml";
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);

        YAML::Node root;
        root["metrics"]["onset_ms"]["rms_derivative"] = ms;
        root["metrics"]["peak_dbfs"]                  = -12.0;
        tmp.writeFeatures (mc.featuresPath, root);
    };

    // 12 distinct pitches for Spiccato CS (around 58 ms)
    const auto spiccKey = measure::sanitiseArticulationKey (spicc.name);
    for (int n = 60; n < 72; ++n)
        addShort (spiccKey + "__n" + std::to_string (n) + "__v80__r0", 56.0 + static_cast<double> (n - 60) * 0.4);

    auto addLegato = [&] (const std::string& id, double atkMs, double transMs)
    {
        schemas::ManifestCell mc;
        mc.cellId       = id;
        mc.featuresPath = "cells/" + id + ".yaml";
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);

        YAML::Node root;
        root["metrics"]["sustain_onset_ms"]["perceptual_attack_time"] = atkMs;
        root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"]  = transMs;
        root["metrics"]["peak_dbfs"]                                  = -14.0;
        tmp.writeFeatures (mc.featuresPath, root);
    };

    // Legato Espressivo: tight within each velocity, huge spread across v40/v80/v110
    const auto legEspKey = measure::sanitiseArticulationKey (legEsp.name);
    const std::vector<std::pair<int, double>> tiers { { 40, 311.0 }, { 80, 235.0 }, { 110, 154.0 } };
    for (const auto& [vel, baseMs] : tiers)
    {
        const std::string v = "__v" + std::to_string (vel);
        addLegato (legEspKey + "__n62from60_up" + v + "__r0",   63.0, baseMs - 2.0);
        addLegato (legEspKey + "__n67from60_up" + v + "__r0",   64.0, baseMs + 2.0);
        addLegato (legEspKey + "__n60from62_down" + v + "__r0", 62.0, baseMs - 1.0);
        addLegato (legEspKey + "__n60from67_down" + v + "__r0", 65.0, baseMs + 1.0);
    }

    // Legato with 12-semitone octave divergence (non-octave ~ 110 ms, 12st ~ 220 ms)
    const auto octKey = measure::sanitiseArticulationKey (legOct.name);
    addLegato (octKey + "__n62from60_up__v80__r0",   65.0, 108.0);
    addLegato (octKey + "__n64from60_up__v80__r0",   66.0, 110.0);
    addLegato (octKey + "__n67from60_up__v80__r0",   64.0, 112.0);
    addLegato (octKey + "__n60from62_down__v80__r0", 65.0, 109.0);
    addLegato (octKey + "__n72from60_up__v80__r0",   65.0, 215.0);
    addLegato (octKey + "__n72from60_up__v80__r1",   66.0, 225.0);
    addLegato (octKey + "__n60from72_down__v80__r0", 64.0, 220.0);

    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    const auto outFile = tmp.root.getChildFile ("report_v2.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);
    ASSERT_TRUE (res.ok) << res.errorMessage;

    const auto html = outFile.loadFileAsString();

    // 1. DAW Track Delay Cheatsheet + expanded velocity tiers + copy/export buttons
    EXPECT_TRUE (html.contains ("DAW Track Delay Cheatsheet"));
    EXPECT_TRUE (html.contains ("id=\"btn-copy-md\""));
    EXPECT_TRUE (html.contains ("id=\"btn-export-csv\""));
    EXPECT_TRUE (html.contains ("Legato Espressivo (v40)"));
    EXPECT_TRUE (html.contains ("Legato Espressivo (v80)"));
    EXPECT_TRUE (html.contains ("Legato Espressivo (v110)"));

    // 2. Paired Legato Summary (Phrase Start -> Connected Notes)
    EXPECT_TRUE (html.contains ("Legato Summary (Phrase Start &#8594; Connected Notes)"));
    EXPECT_TRUE (html.contains ("Phrase Start (Note 1)"));
    EXPECT_TRUE (html.contains ("Connected Transition (Note 2)"));

    // 3. Inline velocity delays & within-vel IQR in Overview + Velocity filter pills in Drilldown
    EXPECT_TRUE (html.contains ("v40: -311"));
    EXPECT_TRUE (html.contains ("v80: -235"));
    EXPECT_TRUE (html.contains ("v110: -154 ms"));
    EXPECT_TRUE (html.contains ("Velocity-tiered"));
    EXPECT_TRUE (html.contains ("within-vel IQR:"));
    EXPECT_TRUE (html.contains ("class=\"vel-filter-bar\""));
    EXPECT_TRUE (html.contains ("data-vel=\"40\""));
    EXPECT_TRUE (html.contains ("data-vel=\"80\""));
    EXPECT_TRUE (html.contains ("data-vel=\"110\""));
    EXPECT_TRUE (html.contains ("data-vel-pane=\"40\""));
    EXPECT_TRUE (html.contains ("Velocity &#215; Interval"));

    // 4. Octave (12 st) divergence note
    EXPECT_TRUE (html.contains ("non-12st:"));

    // 5. Collapsible per-note table (> 10 notes)
    EXPECT_TRUE (html.contains ("<details class=\"nested-table\"><summary>Show per-note table (12 notes)</summary>"));

    // 6. Search & Type-Filter bar + Hide CS attribute
    EXPECT_TRUE (html.contains ("id=\"art-search\""));
    EXPECT_TRUE (html.contains ("id=\"btn-hide-cs\""));
    EXPECT_TRUE (html.contains ("data-filter-type=\"flagged\""));
    EXPECT_TRUE (html.contains ("data-cs=\"1\""));

    // 7. Strict security: zero external CDN links, no raw </script> breakouts, CSV formula-injection prefix
    EXPECT_FALSE (html.contains ("http://"));
    EXPECT_FALSE (html.replace ("https://github.com/battre/VSTDelayEstimator", "").contains ("https://"));
    // Exactly one closing </script> tag (the real script terminator)
    const int firstScriptClose = html.indexOf ("</script>");
    ASSERT_GT (firstScriptClose, 0);
    EXPECT_EQ (html.indexOf (firstScriptClose + 9, "</script>"), -1);
    EXPECT_FALSE (html.contains ("<img src=x>"));
    EXPECT_TRUE (html.contains ("'=Legato"));
}

TEST (HtmlReport, RendersVelocityZoneStepChartWhenYamlPresent)
{
    TempReportProject tmp;

    schemas::Articulation leg;
    leg.name  = "Legato & Portamento <CSS>";
    leg.type  = schemas::ArticulationType::Legato;
    leg.range = schemas::PlayableRange { 55, 79, 6 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legato.yaml"), YAML::Node (leg));

    schemas::Project ps;
    ps.name          = "CSS Violins 1";
    ps.articulations = { "articulations/legato.yaml" };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName = "Kontakt 7";
    manifest.sampleRate = 48000;
    manifest.blockSize  = 512;

    const auto legKey = measure::sanitiseArticulationKey (leg.name);
    auto addLegato = [&] (const std::string& id, double atkMs, double transMs)
    {
        schemas::ManifestCell mc;
        mc.cellId       = id;
        mc.featuresPath = "cells/" + id + ".yaml";
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);

        YAML::Node root;
        root["metrics"]["sustain_onset_ms"]["perceptual_attack_time"] = atkMs;
        root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"]  = transMs;
        root["metrics"]["peak_dbfs"]                                  = -14.0;
        tmp.writeFeatures (mc.featuresPath, root);
    };

    addLegato (legKey + "__n62from60_up__v40__r0",  65.0, 310.0);
    addLegato (legKey + "__n62from60_up__v80__r0",  65.0, 235.0);
    addLegato (legKey + "__n62from60_up__v110__r0", 65.0, 150.0);
    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    // Persist velocity_zones.yaml into runDir
    measure::VelocityZoneProfile vz;
    vz.articulationKey  = legKey;
    vz.articulationName = leg.name;
    vz.startNote        = 60;
    vz.probeNote        = 62;
    vz.points = {
        { 10,  410.0, true },
        { 20,  410.0, true },
        { 30,  310.0, true },
        { 45,  310.0, true },
        { 60,  310.0, true },
        { 65,  235.0, true },
        { 75,  235.0, true },
        { 85,  235.0, true },
        { 95,  235.0, true },
        { 101, 150.0, true },
        { 115, 150.0, true },
        { 127, 150.0, true },
    };
    vz.zones = measure::detectVelocityZones (vz.points, 30.0);
    measure::saveVelocityZonesFile (tmp.runDir.getChildFile ("velocity_zones.yaml"), { vz });

    const auto outFile = tmp.root.getChildFile ("report_vz.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);
    ASSERT_TRUE (res.ok) << res.errorMessage;

    const auto html = outFile.loadFileAsString();
    EXPECT_FALSE (html.contains ("http://"));
    EXPECT_FALSE (html.replace ("https://github.com/battre/VSTDelayEstimator", "").contains ("https://"));
    EXPECT_TRUE (html.contains ("Legato &amp; Portamento &lt;CSS&gt;"));
    EXPECT_FALSE (html.contains ("Legato & Portamento <CSS>"));

    // Velocity-Zone Step Chart SVG & elements
    EXPECT_TRUE (html.contains ("Velocity-Zone Boundary Probe"));
    EXPECT_TRUE (html.contains ("4 zones detected"));
    EXPECT_TRUE (html.contains ("class=\"mini-svg velocity-zone-svg\""));
    EXPECT_TRUE (html.contains ("class=\"vz-step-line\""));
    EXPECT_TRUE (html.contains ("class=\"vz-boundary\""));
    EXPECT_TRUE (html.contains ("class=\"vz-point\""));

    // Summary table zones: Probe Delay* for all zones, and full-scale Rec. Delay
    // for zones covered by full-scale measured velocities (v40, v80, v110; v1-25 has no full-scale cells).
    EXPECT_TRUE (html.contains ("Probe Delay*"));
    EXPECT_TRUE (html.contains ("Full-Scale Median"));
    EXPECT_TRUE (html.contains ("v1&#8211;25"));
    EXPECT_TRUE (html.contains ("v26&#8211;62"));
    EXPECT_TRUE (html.contains ("v63&#8211;98"));
    EXPECT_TRUE (html.contains ("v99&#8211;127"));
    EXPECT_TRUE (html.contains ("410.0 ms"));
    EXPECT_FALSE (html.contains ("-410 ms"));
    EXPECT_TRUE (html.contains ("-310 ms"));
    EXPECT_TRUE (html.contains ("-235 ms"));
    EXPECT_TRUE (html.contains ("-150 ms"));
}

TEST (HtmlReport, FallsBackToProjectRootVelocityZonesWhenRunDirHasNone)
{
    TempReportProject tmp;

    schemas::Articulation leg;
    leg.name  = "Legato";
    leg.type  = schemas::ArticulationType::Legato;
    leg.range = schemas::PlayableRange { 55, 79, 6 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legato.yaml"), YAML::Node (leg));

    schemas::Project ps;
    ps.name          = "Test Strings";
    ps.articulations = { "articulations/legato.yaml" };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName = "MockSynth";
    manifest.sampleRate = 48000;
    manifest.blockSize  = 512;

    const auto legKey = measure::sanitiseArticulationKey (leg.name);
    auto addLegato = [&] (const std::string& id, double atkMs, double transMs)
    {
        schemas::ManifestCell mc;
        mc.cellId       = id;
        mc.featuresPath = "cells/" + id + ".yaml";
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);

        YAML::Node root;
        root["metrics"]["sustain_onset_ms"]["perceptual_attack_time"] = atkMs;
        root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"]  = transMs;
        root["metrics"]["peak_dbfs"]                                  = -14.0;
        tmp.writeFeatures (mc.featuresPath, root);
    };

    addLegato (legKey + "__n62from60_up__v40__r0",  60.0, 300.0);
    addLegato (legKey + "__n62from60_up__v110__r0", 60.0, 140.0);
    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    // Persist velocity_zones.yaml ONLY in project.root() (simulating Import Expr. Map probing),
    // leaving runDir without its own velocity_zones.yaml.
    measure::VelocityZoneProfile vz;
    vz.articulationKey  = legKey;
    vz.articulationName = leg.name;
    vz.startNote        = 60;
    vz.probeNote        = 62;
    vz.points = {
        { 20,  300.0, true },
        { 45,  300.0, true },
        { 85,  140.0, true },
        { 115, 140.0, true },
    };
    vz.zones = measure::detectVelocityZones (vz.points, 30.0);
    measure::saveVelocityZonesFile (tmp.root.getChildFile ("velocity_zones.yaml"), { vz });
    ASSERT_FALSE (tmp.runDir.getChildFile ("velocity_zones.yaml").existsAsFile());

    const auto outFile = tmp.root.getChildFile ("report_vz_fallback.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);
    ASSERT_TRUE (res.ok) << res.errorMessage;

    const auto html = outFile.loadFileAsString();
    EXPECT_TRUE (html.contains ("Velocity-Zone Boundary Probe"));
    EXPECT_TRUE (html.contains ("2 zones detected"));
    EXPECT_TRUE (html.contains ("v1&#8211;65"));
    EXPECT_TRUE (html.contains ("v66&#8211;127"));
    // Single-transition probe values differ from full-scale observations:
    // Probe Delay* shows the single-pitch probe value with a footnote, while
    // Rec. Delay uses the full-scale measured observations inside each zone.
    EXPECT_TRUE (html.contains ("Probe Delay*"));
    EXPECT_TRUE (html.contains ("Full-Scale Median"));
    EXPECT_TRUE (html.contains ("not representative of the full pitch/interval range"));
    // Legato Summary & Delay Overview show per-line velocity layers with exact velocity-zone bounds:
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("<span class=\"vel-line\">v1\xe2\x80\x93" "65: -300 ms</span>")));
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("<span class=\"vel-line\">v66\xe2\x80\x93" "127: -140 ms</span>")));
    EXPECT_TRUE (html.contains ("-300 ms"));
    EXPECT_TRUE (html.contains ("-140 ms"));
}

TEST (HtmlReport, EmitsBothVelocityAndCc1SubRowsForLegatoWithCc1Zones)
{
    TempReportProject tmp;

    schemas::Articulation leg;
    leg.name  = "Legato";
    leg.type  = schemas::ArticulationType::Legato;
    leg.range = schemas::PlayableRange { 60, 72, 2 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legato.yaml"), YAML::Node (leg));

    schemas::Project ps;
    ps.name          = "CSS Violins I";
    ps.articulations = { "articulations/legato.yaml" };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName = "Kontakt";
    manifest.sampleRate = 48000;
    manifest.blockSize  = 512;

    const auto legKey = measure::sanitiseArticulationKey (leg.name);
    auto addLegato = [&] (const std::string& id, double atkMs, double transMs)
    {
        schemas::ManifestCell mc;
        mc.cellId       = id;
        mc.featuresPath = "cells/" + id + ".yaml";
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);

        YAML::Node root;
        root["metrics"]["sustain_onset_ms"]["perceptual_attack_time"] = atkMs;
        root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"]  = transMs;
        root["metrics"]["peak_dbfs"]                                  = -14.0;
        tmp.writeFeatures (mc.featuresPath, root);
    };

    // 2 velocities x 2 CC1 values
    addLegato (legKey + "__n62from60_up__v40__c1_26__r0",  70.0, 320.0);
    addLegato (legKey + "__n62from60_up__v40__c1_114__r0", 50.0, 280.0);
    addLegato (legKey + "__n62from60_up__v110__c1_26__r0", 70.0, 170.0);
    addLegato (legKey + "__n62from60_up__v110__c1_114__r0", 50.0, 130.0);
    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    measure::Cc1ZoneProfile cz;
    cz.articulationKey  = legKey;
    cz.articulationName = leg.name;
    cz.startNote        = 60;
    cz.probeNote        = 62;
    cz.zones = {
        { 1,  51, 245.0, 3 },
        { 52, 127, 205.0, 3 }
    };
    measure::saveCc1ZonesFile (tmp.runDir.getChildFile ("cc1_zones.yaml"), { cz });

    const auto outFile = tmp.root.getChildFile ("report_vel_and_cc1.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);
    ASSERT_TRUE (res.ok) << res.errorMessage;

    const auto html = outFile.loadFileAsString();
    // Both velocity sub-rows AND CC1 sub-rows must appear in the Delay Overview table
    EXPECT_TRUE (html.contains ("&#8627; v40"));
    EXPECT_TRUE (html.contains ("&#8627; v110"));
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("&#8627; CC1 1\xe2\x80\x93" "51")));
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("&#8627; CC1 52\xe2\x80\x93" "127")));

    // Drilldown has both Velocity and CC1 pill selectors, CC1 Dependence card, and 2D panes
    EXPECT_TRUE (html.contains ("data-vel=\"all\""));
    EXPECT_TRUE (html.contains ("data-vel=\"40\""));
    EXPECT_TRUE (html.contains ("data-vel=\"110\""));
    EXPECT_TRUE (html.contains ("data-cc1=\"all\""));
    EXPECT_TRUE (html.contains ("data-cc1=\"26\""));
    EXPECT_TRUE (html.contains ("data-cc1=\"114\""));
    EXPECT_TRUE (html.contains ("<h3>Velocity Dependence (CC1: all)</h3>"));
    EXPECT_TRUE (html.contains ("<h3>Velocity Dependence (CC1=26)</h3>"));
    EXPECT_TRUE (html.contains ("<h3>CC1 Dependence (Velocity: all)</h3>"));
    EXPECT_TRUE (html.contains ("<h3>CC1 Dependence (v40)</h3>"));
    EXPECT_TRUE (html.contains ("data-vel-pane=\"40\" data-cc1-pane=\"any\""));
    EXPECT_TRUE (html.contains ("data-vel-pane=\"any\" data-cc1-pane=\"26\""));
}

TEST (HtmlReport, RendersVelocityZonesCardAndPrimaryZoneBadge)
{
    TempReportProject tmp;

    schemas::Articulation leg;
    leg.name  = "Perf Legato";
    leg.type  = schemas::ArticulationType::Legato;
    leg.range = schemas::PlayableRange { 55, 79, 3 };
    leg.roundRobin = schemas::RoundRobinReport { 6, "cyclic", 10, 4, false, {} };
    leg.roundRobinTransition = schemas::RoundRobinReport { 1, "cyclic", 4, 3, false, {} };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/perf_legato.yaml"), YAML::Node (leg));

    schemas::Project ps;
    ps.name          = "Sinphonica Vln1";
    ps.articulations = { "articulations/perf_legato.yaml" };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName = "Kontakt";
    manifest.sampleRate = 48000;
    manifest.blockSize  = 512;

    const auto legKey = measure::sanitiseArticulationKey (leg.name);
    auto addCell = [&] (int note, int startNote, int vel, int rep, double transMs)
    {
        const std::string id = legKey + "__n" + std::to_string (note) + "from"
                             + std::to_string (startNote) + "_up__v" + std::to_string (vel)
                             + "__c1_64__c11_127__r" + std::to_string (rep);
        schemas::ManifestCell mc;
        mc.cellId       = id;
        mc.featuresPath = "cells/" + id + ".yaml";
        mc.status       = schemas::CellStatus::Done;
        manifest.cells.push_back (mc);

        YAML::Node root;
        root["metrics"]["sustain_onset_ms"]["perceptual_attack_time"] = 50.0 + rep * 3.0;
        root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"]  = transMs;
        root["metrics"]["peak_dbfs"]                                  = -14.0;
        tmp.writeFeatures (mc.featuresPath, root);
    };

    // 10 notes x 2 reps (identical) in v2 (portamento ~440 ms) and v83 (main ~68 ms)
    for (int i = 0; i < 10; ++i)
    {
        const int note = 57 + i * 2;
        for (int r = 0; r < 2; ++r)
        {
            addCell (note, note - 2, 2,  r, 430.0 + (i % 4) * 5.0);
            addCell (note, note - 2, 83, r,  66.0 + (i % 4) * 2.0);
        }
    }
    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    measure::VelocityZoneProfile vz;
    vz.articulationKey  = legKey;
    vz.articulationName = leg.name;
    vz.startNote        = 60;
    vz.probeNote        = 62;
    vz.zones = {
        {  1,   4, 435.0, 2 },
        { 40, 127,  68.0, 4 },
    };
    measure::saveVelocityZonesFile (tmp.runDir.getChildFile ("velocity_zones.yaml"), { vz });

    const auto outFile = tmp.root.getChildFile ("report_zones.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);
    ASSERT_TRUE (res.ok) << res.errorMessage;

    const auto html = outFile.loadFileAsString();
    EXPECT_TRUE (html.contains ("<h3>Velocity zones</h3>"));
    EXPECT_TRUE (html.contains ("zone v40&#8211;127"));
    EXPECT_TRUE (html.contains ("zone-distinct"));
    EXPECT_TRUE (html.contains ("N=20 unique (40 renders)"));
    EXPECT_TRUE (html.contains ("Typical spread"));
    EXPECT_TRUE (html.contains ("Group median"));
    EXPECT_TRUE (html.contains ("Grouped by:"));
    EXPECT_TRUE (html.contains ("<div class=\"suggestions detail-only\">"));
    EXPECT_TRUE (html.contains ("sugg-warn"));
    EXPECT_TRUE (html.contains ("sugg-suggest"));
    EXPECT_TRUE (html.contains ("auto-applicable"));
    EXPECT_TRUE (html.contains ("sugg-summary"));
    EXPECT_TRUE (html.contains ("distinct_velocity_zone"));
    EXPECT_TRUE (html.contains ("RR 6&#215; attack &#183; 1&#215; transition"));
}

TEST (HtmlReport, FlatLegatoTransitionSuppressesOverviewVelocitySubRows)
{
    TempReportProject tmp;

    schemas::Articulation leg;
    leg.name       = "Legato";
    leg.type       = schemas::ArticulationType::Legato;
    leg.range      = schemas::PlayableRange { 40, 72, 3 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legato.yaml"), YAML::Node (leg));

    schemas::Project ps;
    ps.name          = "CSB 2 Trombones";
    ps.articulations = { "articulations/legato.yaml" };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName = "Kontakt 8";
    manifest.sampleRate = 48000;
    manifest.blockSize  = 512;

    const auto legKey = measure::sanitiseArticulationKey (leg.name);
    for (int i = 0; i < 6; ++i)
    {
        const int note = 46 + i * 3;
        for (const int vel : { 64, 96 })
        {
            const std::string id = legKey + "__n" + std::to_string (note) + "from"
                                 + std::to_string (note - 2) + "_up__v" + std::to_string (vel)
                                 + "__c1_80__c11_127__r0";
            schemas::ManifestCell mc;
            mc.cellId       = id;
            mc.featuresPath = "cells/" + id + ".yaml";
            mc.status       = schemas::CellStatus::Done;
            manifest.cells.push_back (mc);

            YAML::Node root;
            // Attack IS velocity-tiered (52 ms vs 70 ms), Transition is flat (~207 ms at both).
            root["metrics"]["sustain_onset_ms"]["early_peak_threshold"]   = (vel == 64 ? 52.0 : 70.0) + (i % 3);
            root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"]  = 206.0 + (i % 3);
            root["metrics"]["peak_dbfs"]                                  = -14.0;
            tmp.writeFeatures (mc.featuresPath, root);
        }
    }
    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    measure::VelocityZoneProfile vz;
    vz.articulationKey  = legKey;
    vz.articulationName = leg.name;
    vz.startNote        = 54;
    vz.probeNote        = 56;
    vz.zones            = { { 1, 127, 201.3, 13 } };
    vz.attackZones      = { { 1, 64, 65.4, 9 }, { 65, 127, 75.4, 7 } };
    measure::saveVelocityZonesFile (tmp.runDir.getChildFile ("velocity_zones.yaml"), { vz });

    const auto outFile = tmp.root.getChildFile ("report_flat_legato.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);
    ASSERT_TRUE (res.ok) << res.errorMessage;

    const auto html = outFile.loadFileAsString();
    // Legato Attack IS velocity-tiered -> shows v1-64 and v65-127 sub-rows.
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("<span class=\"vel-line\">v1\xe2\x80\x93" "64: -53 ms</span>")));
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("<span class=\"vel-line\">v65\xe2\x80\x93" "127: -71 ms</span>")));
    // Legato Transition is NOT velocity-tiered -> must NOT emit redundant v64 / v96 sub-rows.
    EXPECT_FALSE (html.contains ("<span class=\"vel-line\">v64:"));
    EXPECT_FALSE (html.contains ("<span class=\"vel-line\">v96:"));
}

TEST (HtmlReport, LegatoAttackRendersOwnCc1ProbeChartAndZoneLabels)
{
    TempReportProject tmp;

    schemas::Articulation leg;
    leg.name  = "Legato Muted";
    leg.type  = schemas::ArticulationType::Legato;
    leg.range = schemas::PlayableRange { 40, 72, 3 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legatomuted.yaml"), YAML::Node (leg));

    schemas::Project ps;
    ps.name          = "CSB 2 Trombones";
    ps.articulations = { "articulations/legatomuted.yaml" };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName = "Kontakt 8";
    manifest.sampleRate = 48000;
    manifest.blockSize  = 512;

    const auto legKey = measure::sanitiseArticulationKey (leg.name);
    for (int i = 0; i < 6; ++i)
    {
        const int note = 46 + i * 3;
        for (const int cc1 : { 19, 83 })
        {
            const std::string id = legKey + "__n" + std::to_string (note) + "from"
                                 + std::to_string (note - 2) + "_up__v80__c1_"
                                 + std::to_string (cc1) + "__c11_127__r0";
            schemas::ManifestCell mc;
            mc.cellId       = id;
            mc.featuresPath = "cells/" + id + ".yaml";
            mc.status       = schemas::CellStatus::Done;
            manifest.cells.push_back (mc);

            YAML::Node root;
            // Attack has 2 distinct CC1 zones (36 ms vs 56 ms); Transition is flat (~50 ms).
            root["metrics"]["sustain_onset_ms"]["early_peak_threshold"]  = (cc1 == 19 ? 35.0 : 55.0) + (i % 3);
            root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"] = 50.0 + (i % 3);
            root["metrics"]["peak_dbfs"]                                 = -14.0;
            tmp.writeFeatures (mc.featuresPath, root);
        }
    }
    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    measure::Cc1ZoneProfile cz;
    cz.articulationKey  = legKey;
    cz.articulationName = leg.name;
    cz.probeNote        = 56;
    cz.startNote        = 54;
    cz.points           = { { 12, 50.0, true }, { 64, 50.5, true }, { 127, 50.0, true } };
    cz.zones            = { { 0, 127, 50.0, 11 } };
    cz.attackPoints     = { { 12, 36.0, true }, { 38, 36.0, true }, { 39, 56.0, true }, { 110, 56.0, true } };
    cz.attackZones      = { { 0, 38, 36.0, 4 }, { 39, 127, 56.0, 7 } };
    measure::saveCc1ZonesFile (tmp.runDir.getChildFile ("cc1_zones.yaml"), { cz });

    const auto outFile = tmp.root.getChildFile ("report_legato_atk_cc1.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);
    ASSERT_TRUE (res.ok) << res.errorMessage;

    const auto html = outFile.loadFileAsString();
    // Legato Attack gets its own CC1-Zone Boundary Probe card and CC1 0-38 / 39-127 labels.
    EXPECT_TRUE (html.contains ("<h3>CC1-Zone Boundary Probe</h3>"));
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("CC1 0\xe2\x80\x93" "38: -36 ms")));
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("CC1 39\xe2\x80\x93" "127: -56 ms")));
}

TEST (HtmlReport, CrossSlicesVelocityAndCc1BoundaryProbeTables)
{
    TempReportProject tmp;

    schemas::Articulation leg;
    leg.name  = "Legato Expressive";
    leg.type  = schemas::ArticulationType::Legato;
    leg.range = schemas::PlayableRange { 58, 72, 2 };
    io::YamlIO::saveAtomic (tmp.root.getChildFile ("articulations/legatoexpressive.yaml"), YAML::Node (leg));

    schemas::Project ps;
    ps.name          = "CSW Solo Oboe";
    ps.articulations = { "articulations/legatoexpressive.yaml" };
    project::Project proj (tmp.root, ps);

    schemas::Manifest manifest;
    manifest.pluginName = "Kontakt 8";
    manifest.sampleRate = 48000;
    manifest.blockSize  = 512;

    const auto legKey = measure::sanitiseArticulationKey (leg.name);
    for (int i = 0; i < 4; ++i)
    {
        const int note = 62 + i * 2;
        for (const int vel : { 32, 96 })
        {
            for (const int cc1 : { 27, 91 })
            {
                const std::string id = legKey + "__n" + std::to_string (note) + "from"
                                     + std::to_string (note - 2) + "_up__v" + std::to_string (vel)
                                     + "__c1_" + std::to_string (cc1) + "__c11_127__r0";
                schemas::ManifestCell mc;
                mc.cellId       = id;
                mc.featuresPath = "cells/" + id + ".yaml";
                mc.status       = schemas::CellStatus::Done;
                manifest.cells.push_back (mc);

                // Distinct medians per (vel, cc1):
                //   v32/cc27 = 220, v32/cc91 = 240, v96/cc27 = 100, v96/cc91 = 120
                const double transMs = (vel == 32 ? 220.0 : 100.0) + (cc1 == 91 ? 20.0 : 0.0);
                YAML::Node root;
                root["metrics"]["sustain_onset_ms"]["early_peak_threshold"]  = 70.0;
                root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"] = transMs;
                root["metrics"]["peak_dbfs"]                                 = -14.0;
                tmp.writeFeatures (mc.featuresPath, root);
            }
        }
    }
    io::YamlIO::saveAtomic (tmp.runDir.getChildFile ("manifest.yaml"), YAML::Node (manifest));

    measure::VelocityZoneProfile vz;
    vz.articulationKey  = legKey;
    vz.articulationName = leg.name;
    vz.startNote        = 60;
    vz.probeNote        = 62;
    vz.points           = { { 32, 220.0, true }, { 96, 100.0, true } };
    vz.zones            = { { 1, 64, 220.0, 2 }, { 65, 127, 100.0, 2 } };
    measure::saveVelocityZonesFile (tmp.runDir.getChildFile ("velocity_zones.yaml"), { vz });

    measure::Cc1ZoneProfile cz;
    cz.articulationKey  = legKey;
    cz.articulationName = leg.name;
    cz.startNote        = 60;
    cz.probeNote        = 62;
    cz.points           = { { 27, 100.0, true }, { 91, 120.0, true } };
    cz.zones            = { { 0, 55, 100.0, 2 }, { 56, 127, 120.0, 2 } };
    measure::saveCc1ZonesFile (tmp.runDir.getChildFile ("cc1_zones.yaml"), { cz });

    const auto outFile = tmp.root.getChildFile ("report_cross_slice.html");
    const auto res = analysis::writeHtmlReport (proj, tmp.runDir, outFile);
    ASSERT_TRUE (res.ok) << res.errorMessage;

    const auto html = outFile.loadFileAsString();
    // Velocity-Zone Boundary Probe table has CC1-filtered panes
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("Full-scale filtered to CC1 0\xe2\x80\x93" "55")));
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("Full-scale filtered to CC1 56\xe2\x80\x93" "127")));
    // CC1-Zone Boundary Probe table has Velocity-filtered panes
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("Full-scale filtered to v1\xe2\x80\x93" "64")));
    EXPECT_TRUE (html.contains (juce::String::fromUTF8 ("Full-scale filtered to v65\xe2\x80\x93" "127")));
    // Sliced medians appear in the respective panes (220.0 / 240.0 for v1-64, 100.0 / 120.0 for v65-127)
    EXPECT_TRUE (html.contains ("220.0 ms<span class=\"sub\">(N=4)</span>"));
    EXPECT_TRUE (html.contains ("240.0 ms<span class=\"sub\">(N=4)</span>"));
    EXPECT_TRUE (html.contains ("100.0 ms<span class=\"sub\">(N=4)</span>"));
    EXPECT_TRUE (html.contains ("120.0 ms<span class=\"sub\">(N=4)</span>"));
}
