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

#include <algorithm>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "../audio_plugin/analysis/MasterReport.h"
#include "../audio_plugin/schemas/BatchPlan.h"
#include "../audio_plugin/schemas/InstrumentSummary.h"
#include "../cli/CliRunner.h"

namespace
{

using namespace vstdelayest::analysis;
using namespace vstdelayest::schemas;
using namespace vstdelayest::cli;

struct ScopedTempDir
{
    juce::File dir;

    explicit ScopedTempDir (const juce::String& prefix)
    {
#if JUCE_WINDOWS
        const auto base = juce::File::getSpecialLocation (juce::File::tempDirectory);
#else
        const auto base = juce::File ("/tmp");
#endif
        dir = base.getNonexistentChildFile (prefix, "", false);
        EXPECT_TRUE (dir.createDirectory().wasOk());
    }

    ~ScopedTempDir()
    {
        dir.deleteRecursively();
    }
};

MasterArticulationRow makeCleanArt (const std::string& name = "Spiccato",
                                    const std::string& type = "short")
{
    MasterArticulationRow a;
    a.name                    = name;
    a.type                    = type;
    a.detector                = "rms_derivative";
    a.medianMs                = 42.0;
    a.recommendedTrackDelayMs = -42;
    a.ciLowMs                 = 38.0;
    a.ciHighMs                = 46.0;  // width = 8.0 <= 15.0
    a.iqrMs                   = 10.0;  // <= 35.0
    a.nValid                  = 16;
    a.nTotal                  = 16;    // 100% >= 50%
    a.upDownSpreadMs          = 5.0;   // <= 20.0
    a.meanYinConfidence       = 0.92;  // >= 0.70
    a.rrCount                 = 4;     // > 1
    return a;
}

bool hasFlagCode (const std::vector<TriageFlag>& flags,
                  const std::string&             code,
                  const std::string&             severity = {})
{
    return std::any_of (flags.begin(), flags.end(), [&] (const TriageFlag& f)
    {
        return f.code == code && (severity.empty() || f.severity == severity);
    });
}

// ── Triage Threshold Tests ────────────────────────────────────────────────────

TEST (MasterReportTriage, CleanAndExactBoundaryValuesProduceZeroFlags)
{
    MasterReportData data;
    MasterInstrumentRow inst;
    inst.id         = "clean_inst";
    inst.library    = "CSS";
    inst.instrument = "Violins I";
    inst.status     = "done";

    // Exact boundary values: all at threshold, none strictly violating
    MasterArticulationRow art = makeCleanArt ("Spiccato", "short");
    art.ciLowMs           = 30.0;
    art.ciHighMs          = 45.0;  // width == 15.0 (not > 15.0)
    art.iqrMs             = 35.0;  // == 35.0 (not > 35.0)
    art.upDownSpreadMs    = 20.0;  // == 20.0 (not > 20.0)
    art.meanYinConfidence = 0.70;  // == 0.70 (not < 0.70)
    art.nValid            = 5;
    art.nTotal            = 10;    // == 0.50 (not < 0.50)
    art.rrCount           = 2;

    // Also test sustain with rrCount == 1 (must NOT flag single_rr) and zero CI/YIN
    MasterArticulationRow sus = makeCleanArt ("Sustain", "sustain");
    sus.ciLowMs           = 0.0;
    sus.ciHighMs          = 0.0;
    sus.meanYinConfidence = 0.0;
    sus.rrCount           = 1;

    inst.articulations.push_back (art);
    inst.articulations.push_back (sus);
    data.instruments.push_back (inst);

    evaluateMasterReport (data);

    EXPECT_EQ (data.totalInstruments, 1);
    EXPECT_EQ (data.doneCount, 1);
    EXPECT_EQ (data.failedCount, 0);
    EXPECT_EQ (data.flaggedInstruments, 0);
    EXPECT_EQ (data.flaggedArticulations, 0);
    EXPECT_EQ (data.totalArticulations, 2);
    EXPECT_TRUE (data.instruments[0].instrumentFlags.empty());
    EXPECT_TRUE (data.instruments[0].articulations[0].flags.empty());
    EXPECT_TRUE (data.instruments[0].articulations[1].flags.empty());
}

TEST (MasterReportTriage, InstrumentLevelFailedAndDoneZeroArticulations)
{
    MasterReportData data;

    MasterInstrumentRow failedInst;
    failedInst.id     = "inst_fail";
    failedInst.status = "failed";
    failedInst.error  = "Plugin crashed (SIGSEGV)";
    data.instruments.push_back (failedInst);

    MasterInstrumentRow errorOnlyInst;
    errorOnlyInst.id     = "inst_err";
    errorOnlyInst.status = "pending";
    errorOnlyInst.error  = "Missing patch";
    data.instruments.push_back (errorOnlyInst);

    MasterInstrumentRow doneEmpty;
    doneEmpty.id     = "inst_empty";
    doneEmpty.status = "done";
    data.instruments.push_back (doneEmpty);

    MasterInstrumentRow needsPrep;
    needsPrep.id     = "inst_prep";
    needsPrep.status = "needs_prep";
    data.instruments.push_back (needsPrep);

    MasterInstrumentRow skipped;
    skipped.id     = "inst_skip";
    skipped.status = "skipped";
    data.instruments.push_back (skipped);

    evaluateMasterReport (data);

    EXPECT_EQ (data.totalInstruments, 5);
    EXPECT_EQ (data.doneCount, 1);
    EXPECT_EQ (data.failedCount, 1);
    EXPECT_EQ (data.needsPrepCount, 1);
    EXPECT_EQ (data.skippedCount, 1);
    EXPECT_EQ (data.flaggedInstruments, 3);

    EXPECT_TRUE (hasFlagCode (data.instruments[0].instrumentFlags, "instrument_failed", "error"));
    EXPECT_TRUE (hasFlagCode (data.instruments[1].instrumentFlags, "instrument_failed", "error"));
    EXPECT_TRUE (hasFlagCode (data.instruments[2].instrumentFlags, "no_articulations", "warning"));
    EXPECT_TRUE (data.instruments[3].instrumentFlags.empty());
    EXPECT_TRUE (data.instruments[4].instrumentFlags.empty());
}

TEST (MasterReportTriage, EveryArticulationFlagTriggersAboveThreshold)
{
    MasterReportData data;
    MasterInstrumentRow inst;
    inst.id     = "triage_suite";
    inst.status = "done";

    // 0: silent (nValid == 0) -> error("silent"), must NOT also emit low_valid_rate
    {
        auto a = makeCleanArt ("SilentArt");
        a.nValid = 0;
        a.nTotal = 12;
        inst.articulations.push_back (a);
    }
    // 1: low_valid_rate (4/10 < 0.5)
    {
        auto a = makeCleanArt ("LowValidArt");
        a.nValid = 4;
        a.nTotal = 10;
        inst.articulations.push_back (a);
    }
    // 2: wide_ci (ciHigh - ciLow = 15.1 > 15.0)
    {
        auto a = makeCleanArt ("WideCiArt");
        a.ciLowMs  = 30.0;
        a.ciHighMs = 45.1;
        inst.articulations.push_back (a);
    }
    // 3: high_iqr (35.1 > 35.0)
    {
        auto a = makeCleanArt ("HighIqrArt");
        a.iqrMs = 35.1;
        inst.articulations.push_back (a);
    }
    // 4: up_down_spread (20.1 > 20.0)
    {
        auto a = makeCleanArt ("LegatoSpreadArt", "legato");
        a.upDownSpreadMs = 20.1;
        inst.articulations.push_back (a);
    }
    // 5: low_yin_confidence (0.69 < 0.70 on a YIN-based detector)
    {
        auto a = makeCleanArt ("LowYinArt", "legato");
        a.detector          = "pitch_transition";
        a.meanYinConfidence = 0.69;
        inst.articulations.push_back (a);
    }
    // 6: single_rr on short
    {
        auto a = makeCleanArt ("SingleRrShort", "short");
        a.rrCount = 1;
        inst.articulations.push_back (a);
    }
    // 7: detector_warning
    {
        auto a = makeCleanArt ("DetectorWarnArt", "sustain");
        a.warnings = { "High outlier ratio" };
        inst.articulations.push_back (a);
    }

    data.instruments.push_back (inst);
    evaluateMasterReport (data);

    EXPECT_EQ (data.flaggedInstruments, 1);
    EXPECT_EQ (data.flaggedArticulations, 8);
    EXPECT_EQ (data.totalArticulations, 8);

    const auto& arts = data.instruments[0].articulations;
    EXPECT_TRUE  (hasFlagCode (arts[0].flags, "silent", "error"));
    EXPECT_FALSE (hasFlagCode (arts[0].flags, "low_valid_rate"));
    EXPECT_TRUE  (hasFlagCode (arts[1].flags, "low_valid_rate", "warning"));
    EXPECT_TRUE  (hasFlagCode (arts[2].flags, "wide_ci", "warning"));
    EXPECT_TRUE  (hasFlagCode (arts[3].flags, "high_iqr", "warning"));
    EXPECT_TRUE  (hasFlagCode (arts[4].flags, "up_down_spread", "warning"));
    EXPECT_TRUE  (hasFlagCode (arts[5].flags, "low_yin_confidence", "warning"));
    EXPECT_TRUE  (hasFlagCode (arts[6].flags, "single_rr", "warning"));
    EXPECT_TRUE  (hasFlagCode (arts[7].flags, "detector_warning", "warning"));

    // Verify disabling flagSingleRrShort suppresses single_rr
    TriageThresholds custom;
    custom.flagSingleRrShort = false;
    evaluateMasterReport (data, custom);
    EXPECT_FALSE (hasFlagCode (data.instruments[0].articulations[6].flags, "single_rr"));
}

TEST (MasterReportTriage, BenignDetectorWarningsDowngradeToInfoAndExcludeFromDefaultTriage)
{
    MasterReportData data;
    MasterInstrumentRow inst;
    inst.id     = "info_suite";
    inst.status = "done";

    // 0: 1 outlier in 270 cells (< 10%), 15 ms pitch register spread (< 30 ms),
    //    and +/-10 ms CI (< 15 ms) -> all downgraded to "info" (FYI), NOT flagged.
    {
        auto a = makeCleanArt ("BenignFyiArt", "short");
        a.nValid   = 270;
        a.nTotal   = 270;
        a.warnings = {
            "1 outlier filtered",
            "Pitch register spread: 15 ms (Mid 125 ms vs High 110 ms)",
            "wide CI (\xc2\xb1" "10 ms)"
        };
        inst.articulations.push_back (a);
    }

    // 1: 30 outliers in 200 cells (15% >= 10%) and 45 ms register spread (>= 30 ms)
    //    -> both stay "warning" and flag the articulation.
    {
        auto a = makeCleanArt ("SevereWarnArt", "sustain");
        a.nValid   = 200;
        a.nTotal   = 200;
        a.warnings = {
            "30 outliers filtered",
            "Pitch register spread: 45 ms (High 210 ms vs Low 165 ms)"
        };
        inst.articulations.push_back (a);
    }

    data.instruments.push_back (inst);
    evaluateMasterReport (data);

    EXPECT_EQ (data.flaggedInstruments,   1);
    EXPECT_EQ (data.flaggedArticulations, 1);

    const auto& benign = data.instruments[0].articulations[0];
    EXPECT_FALSE (benign.hasFlags());
    EXPECT_TRUE  (benign.hasAnyFlags());
    ASSERT_EQ    (benign.flags.size(), 3u);
    for (const auto& f : benign.flags)
        EXPECT_EQ (f.severity, "info");

    const auto& severe = data.instruments[0].articulations[1];
    EXPECT_TRUE (severe.hasFlags());
    ASSERT_EQ   (severe.flags.size(), 2u);
    for (const auto& f : severe.flags)
        EXPECT_EQ (f.severity, "warning");

    // HTML includes the warning-level selector with WARN & ERROR default and FYI option.
    const juce::String html = generateMasterReportHtml (data);
    EXPECT_TRUE (html.contains ("id=\"triage-severity\""));
    EXPECT_TRUE (html.contains ("All (incl. FYI)"));
}

// ── HTML Generation & Security Escaping Tests ─────────────────────────────────

TEST (MasterReportHtml, SelfContainedZeroExternalAssetsAndStrictEscaping)
{
    const std::string xss = "<script>alert(\"x\")</script>&'";

    MasterReportData data;
    data.title        = "Studio Dashboard " + xss;
    data.generatedUtc = "2026-12-13T19:30:00Z";
    data.planPath     = "/tmp/batch_plan.yaml";

    MasterInstrumentRow inst;
    inst.id             = "inst_xss";
    inst.library        = "Lib " + xss;
    inst.instrument     = "Inst " + xss;
    inst.pluginName     = "Kontakt 8";
    inst.status         = "failed";
    inst.projectDir     = "/tmp/projects/inst_xss";
    inst.reportHtmlPath = "/tmp/projects/inst_xss/runs/r1/report.html";
    inst.error          = "Err " + xss;

    auto art = makeCleanArt ("Art " + xss, "short");
    art.iqrMs = 45.0;  // triggers high_iqr
    inst.articulations.push_back (art);
    data.instruments.push_back (inst);

    evaluateMasterReport (data);

    const juce::File outFile ("/tmp/projects/master_report.html");
    const juce::String html = generateMasterReportHtml (data, outFile);

    // Zero external http:// or https:// <script or <link tags (only the attribution footer link is allowed)
    EXPECT_EQ (html.indexOf ("<script src=\"http"), -1);
    EXPECT_EQ (html.indexOf ("<link rel=\"stylesheet\" href=\"http"), -1);
    EXPECT_EQ (html.indexOf ("http://"), -1);
    EXPECT_TRUE (html.contains ("Generated by <a href=\"https://github.com/battre/VSTDelayEstimator\""));
    EXPECT_EQ (html.replace ("https://github.com/battre/VSTDelayEstimator", "").indexOf ("https://"), -1);

    // Key UI features present
    EXPECT_TRUE (html.contains ("Needs Attention"));
    EXPECT_TRUE (html.contains ("All Measurements"));
    EXPECT_TRUE (html.contains ("Export CSV"));
    EXPECT_TRUE (html.contains ("Copy Project Path"));
    EXPECT_TRUE (html.contains ("inst_xss/runs/r1/report.html"));

    // Raw XSS payload must NEVER appear unescaped anywhere in the HTML
    EXPECT_EQ (html.indexOf ("<script>alert"), -1);
    EXPECT_EQ (html.indexOf ("</script>&'"), -1);

    // Escaped title should be present in HTML
    EXPECT_TRUE (html.contains ("&lt;script&gt;alert(&quot;x&quot;)&lt;/script&gt;&amp;&#39;"));
    // JSON-escaped payload should be present in embedded data
    EXPECT_TRUE (html.contains ("\\u003cscript\\u003ealert(\\\"x\\\")\\u003c/script\\u003e\\u0026\\u0027"));
}

// ── Disk Loaders & End-to-End CLI Tests ───────────────────────────────────────

TEST (MasterReportLoaders, RoundTripFromBatchPlanAndProjectDirs)
{
    ScopedTempDir tmp ("vstdelayest_master_report_");

    const auto projectsRoot = tmp.dir.getChildFile ("projects");
    const auto projA        = projectsRoot.getChildFile ("css_vln1");
    const auto projB        = projectsRoot.getChildFile ("css_celli");
    const auto projFail     = projectsRoot.getChildFile ("broken_horn");
    const auto runB         = projB.getChildFile ("runs/2026-12-13T10-00-00Z");

    ASSERT_TRUE (projA.createDirectory().wasOk());
    ASSERT_TRUE (runB.createDirectory().wasOk());
    ASSERT_TRUE (projFail.createDirectory().wasOk());

    // Project A: has latest_summary.yaml (clean articulation)
    {
        InstrumentSummary sumA;
        sumA.id         = "css_vln1";
        sumA.library    = "Cinematic Studio Strings";
        sumA.instrument = "Violins I";
        sumA.status     = BatchItemStatus::Done;
        sumA.pluginName = "Kontakt 8";
        sumA.runDir     = projA.getChildFile ("runs/r1").getFullPathName().toStdString();
        sumA.reportHtml = projA.getChildFile ("runs/r1/report.html").getFullPathName().toStdString();

        ArticulationSummary artA;
        artA.name                    = "Spiccato";
        artA.type                    = ArticulationType::Short;
        artA.detector                = "rms_derivative";
        artA.medianMs                = 42.0;
        artA.recommendedTrackDelayMs = -42;
        artA.ciLowMs                 = 39.0;
        artA.ciHighMs                = 45.0;
        artA.iqrMs                   = 8.0;
        artA.nValid                  = 16;
        artA.nTotal                  = 16;
        artA.rrCount                 = 4;
        sumA.articulations.push_back (artA);

        saveInstrumentSummary (projA.getChildFile ("latest_summary.yaml"), sumA);
    }

    // Project B: only has runs/<run>/summary.yaml + report.html (flagged articulation)
    {
        ASSERT_TRUE (runB.getChildFile ("report.html").replaceWithText ("<html></html>", false, false, "\n"));

        InstrumentSummary sumB;
        sumB.id         = "css_celli";
        sumB.library    = "Cinematic Studio Strings";
        sumB.instrument = "Celli";
        sumB.status     = BatchItemStatus::Done;
        sumB.pluginName = "Kontakt 8";
        sumB.runDir     = runB.getFullPathName().toStdString();

        ArticulationSummary artB;
        artB.name                    = "Legato";
        artB.type                    = ArticulationType::Legato;
        artB.detector                = "pitch_arrival";
        artB.medianMs                = 118.0;
        artB.recommendedTrackDelayMs = -118;
        artB.ciLowMs                 = 105.0;
        artB.ciHighMs                = 130.0;  // wide_ci (25 > 15)
        artB.iqrMs                   = 22.0;
        artB.nValid                  = 12;
        artB.nTotal                  = 12;
        artB.upDownSpreadMs          = 26.5;   // up_down_spread (> 20)
        artB.meanYinConfidence       = 0.62;   // low_yin_confidence (< 0.70)
        sumB.articulations.push_back (artB);

        saveInstrumentSummary (runB.getChildFile ("summary.yaml"), sumB);
    }

    // Batch plan referencing all 3 projects
    BatchPlan plan;
    plan.name       = "Orchestral Studio Survey";
    plan.outputRoot = "projects";

    BatchInstrument iA;
    iA.id         = "css_vln1";
    iA.library    = "Cinematic Studio Strings";
    iA.instrument = "Violins I";
    iA.projectDir = "css_vln1";
    iA.status     = BatchItemStatus::Done;
    plan.instruments.push_back (iA);

    BatchInstrument iB;
    iB.id         = "css_celli";
    iB.library    = "Cinematic Studio Strings";
    iB.instrument = "Celli";
    iB.projectDir = "css_celli";
    iB.status     = BatchItemStatus::Done;
    iB.lastRunDir = "runs/2026-12-13T10-00-00Z";
    plan.instruments.push_back (iB);

    BatchInstrument iFail;
    iFail.id         = "broken_horn";
    iFail.library    = "Berlin Brass";
    iFail.instrument = "Horn 1";
    iFail.projectDir = "broken_horn";
    iFail.status     = BatchItemStatus::Failed;
    iFail.lastError  = "Timed out after 30 minutes";
    plan.instruments.push_back (iFail);

    const auto planFile = tmp.dir.getChildFile ("batch_plan.yaml");
    saveBatchPlan (planFile, plan);

    // 1. Test loadMasterReportFromBatchPlan
    const auto fromPlan = loadMasterReportFromBatchPlan (planFile);
    EXPECT_EQ (fromPlan.title, "Orchestral Studio Survey");
    EXPECT_EQ (fromPlan.totalInstruments, 3);
    EXPECT_EQ (fromPlan.doneCount, 2);
    EXPECT_EQ (fromPlan.failedCount, 1);
    EXPECT_EQ (fromPlan.totalArticulations, 2);
    EXPECT_EQ (fromPlan.flaggedInstruments, 2);    // css_celli + broken_horn
    EXPECT_EQ (fromPlan.flaggedArticulations, 1);  // css_celli Legato

    ASSERT_EQ (fromPlan.instruments.size(), 3u);
    EXPECT_FALSE (fromPlan.instruments[0].hasFlags());
    EXPECT_TRUE  (fromPlan.instruments[1].hasFlags());
    EXPECT_FALSE (fromPlan.instruments[1].reportHtmlPath.empty());
    EXPECT_TRUE  (fromPlan.instruments[2].hasErrors());

    // 2. Test loadMasterReportFromProjectDirs
    const auto fromDirs = loadMasterReportFromProjectDirs (
        { projA, projB }, "GUI Batch Run");
    EXPECT_EQ (fromDirs.title, "GUI Batch Run");
    EXPECT_EQ (fromDirs.totalInstruments, 2);
    EXPECT_EQ (fromDirs.doneCount, 2);
    EXPECT_EQ (fromDirs.flaggedInstruments, 1);
    EXPECT_EQ (fromDirs.flaggedArticulations, 1);
    EXPECT_FALSE (fromDirs.instruments[1].reportHtmlPath.empty());

    // 3. Test CLI `report <plan> --out <html_path>` end-to-end
    const auto customOut = tmp.dir.getChildFile ("out/custom_dashboard.html");
    std::ostringstream outStream, errStream;
    const int rc = runCli (
        { "report", planFile.getFullPathName().toStdString(),
          "--out", customOut.getFullPathName().toStdString() },
        outStream, errStream);

    EXPECT_EQ (rc, 0) << errStream.str();
    EXPECT_TRUE (customOut.existsAsFile());
    const auto writtenHtml = customOut.loadFileAsString();
    EXPECT_TRUE (writtenHtml.contains ("Orchestral Studio Survey"));
    EXPECT_TRUE (writtenHtml.contains ("Cinematic Studio Strings"));
    EXPECT_TRUE (writtenHtml.contains ("Timed out after 30 minutes"));
    EXPECT_NE (outStream.str().find ("needs attention: 2 instrument(s)"), std::string::npos);

    // 4. Test CLI `report <plan>` default output path (next to batch_plan.yaml)
    std::ostringstream outDefault, errDefault;
    const int rcDefault = runCli (
        { "report", planFile.getFullPathName().toStdString() },
        outDefault, errDefault);
    EXPECT_EQ (rcDefault, 0) << errDefault.str();
    EXPECT_TRUE (tmp.dir.getChildFile ("master_report.html").existsAsFile());
}

TEST (MasterReportTriage, NanInfNegativeAndInvertedEdgeCases)
{
    MasterReportData data;
    MasterInstrumentRow inst;
    inst.id     = "edge_cases";
    inst.status = "done";

    // 0: NaN / Inf values must not trigger false flags or crash
    {
        auto a = makeCleanArt ("NanInfArt", "short");
        a.ciLowMs           = std::numeric_limits<double>::quiet_NaN();
        a.ciHighMs          = std::numeric_limits<double>::infinity();
        a.iqrMs             = std::numeric_limits<double>::infinity();
        a.upDownSpreadMs    = std::numeric_limits<double>::quiet_NaN();
        a.meanYinConfidence = std::numeric_limits<double>::quiet_NaN();
        a.rrCount           = 0;  // 0 = unknown, must NOT flag single_rr on short
        inst.articulations.push_back (a);
    }
    // 1: Inverted CI (ciHigh < ciLow) must NOT flag wide_ci
    {
        auto a = makeCleanArt ("InvertedCiArt", "legato");
        a.ciLowMs  = 60.0;
        a.ciHighMs = 20.0;
        a.rrCount  = 1;  // legato with rrCount == 1 must NOT flag single_rr
        inst.articulations.push_back (a);
    }
    // 2: Negative CI with wide width (-25 to -5 => width 20 > 15) MUST flag wide_ci
    {
        auto a = makeCleanArt ("NegativeWideCiArt", "sustain");
        a.ciLowMs  = -25.0;
        a.ciHighMs = -5.0;
        inst.articulations.push_back (a);
    }
    // 3: nTotal == 0 with nValid > 0 must not divide by zero or flag low_valid_rate
    {
        auto a = makeCleanArt ("ZeroTotalArt", "sustain");
        a.nValid = 4;
        a.nTotal = 0;
        inst.articulations.push_back (a);
    }
    // 4: Negative nValid must flag silent, not low_valid_rate
    {
        auto a = makeCleanArt ("NegValidArt", "sustain");
        a.nValid = -1;
        a.nTotal = 10;
        inst.articulations.push_back (a);
    }

    data.instruments.push_back (inst);
    evaluateMasterReport (data);

    const auto& arts = data.instruments[0].articulations;
    EXPECT_TRUE  (arts[0].flags.empty());
    EXPECT_TRUE  (arts[1].flags.empty());
    EXPECT_TRUE  (hasFlagCode (arts[2].flags, "wide_ci", "warning"));
    EXPECT_TRUE  (arts[3].flags.empty());
    EXPECT_TRUE  (hasFlagCode (arts[4].flags, "silent", "error"));
    EXPECT_FALSE (hasFlagCode (arts[4].flags, "low_valid_rate"));
}

TEST (MasterReportHtml, RelativeHrefPercentEncodingAndSchemeSafety)
{
    MasterReportData data;
    data.title = "Href Test";

    // Nested path with spaces and special chars
    MasterInstrumentRow nested;
    nested.id             = "nested";
    nested.status         = "done";
    nested.projectDir     = "/tmp/studio/My Strings #1";
    nested.reportHtmlPath = "/tmp/studio/My Strings #1/runs/2026 12/report.html";
    nested.articulations.push_back (makeCleanArt());
    data.instruments.push_back (nested);

    // Sibling directory (../)
    MasterInstrumentRow sibling;
    sibling.id             = "sibling";
    sibling.status         = "done";
    sibling.projectDir     = "/tmp/other_dir/brass";
    sibling.reportHtmlPath = "/tmp/other_dir/brass/runs/r1/report.html";
    sibling.articulations.push_back (makeCleanArt());
    data.instruments.push_back (sibling);

    // Malicious scheme-like relative path
    MasterInstrumentRow scheme;
    scheme.id             = "scheme";
    scheme.status         = "done";
    scheme.projectDir     = "/tmp/studio";
    scheme.reportHtmlPath = "javascript:alert(1)";
    scheme.articulations.push_back (makeCleanArt());
    data.instruments.push_back (scheme);

    evaluateMasterReport (data);

    const juce::File outFile ("/tmp/studio/master_report.html");
    const juce::String html = generateMasterReportHtml (data, outFile);

    EXPECT_TRUE (html.contains ("My%20Strings%20%231/runs/2026%2012/report.html"));
    EXPECT_TRUE (html.contains ("../other_dir/brass/runs/r1/report.html"));
    EXPECT_EQ   (html.indexOf ("javascript:alert"), -1);
    EXPECT_TRUE (html.contains ("javascript%3Aalert%281%29"));
}

TEST (MasterReportLoaders, EmptyInstrumentFilledFromSummaryAndCliErrorHandling)
{
    ScopedTempDir tmp ("vstdelayest_master_report_edge_");
    const auto projDir = tmp.dir.getChildFile ("vln_proj");
    ASSERT_TRUE (projDir.createDirectory().wasOk());

    InstrumentSummary sum;
    sum.id         = "vln_proj";
    sum.library    = "CSS";
    sum.instrument = "Violins I Full Name";
    sum.status     = BatchItemStatus::Done;
    saveInstrumentSummary (projDir.getChildFile ("latest_summary.yaml"), sum);

    BatchPlan plan;
    plan.name = "Edge Plan";
    BatchInstrument i1;
    i1.id         = "vln_proj";
    i1.projectDir = "vln_proj";
    i1.status     = BatchItemStatus::Done;
    // i1.instrument intentionally left empty
    plan.instruments.push_back (i1);

    BatchInstrument i2;
    i2.id     = "unprepped";
    i2.status = BatchItemStatus::NeedsPrep;
    // i2.projectDir intentionally left empty
    plan.instruments.push_back (i2);

    const auto planFile = tmp.dir.getChildFile ("batch_plan.yaml");
    saveBatchPlan (planFile, plan);

    const auto loaded = loadMasterReportFromBatchPlan (planFile);
    ASSERT_EQ (loaded.instruments.size(), 2u);
    EXPECT_EQ (loaded.instruments[0].instrument, "Violins I Full Name");
    EXPECT_EQ (loaded.instruments[1].instrument, "unprepped");
    EXPECT_TRUE (loaded.instruments[1].projectDir.empty());
    EXPECT_EQ (loaded.needsPrepCount, 1);

    // CLI error handling for `report`
    {
        std::ostringstream out, err;
        EXPECT_NE (runCli ({ "report" }, out, err), 0);
    }
    {
        std::ostringstream out, err;
        EXPECT_NE (runCli ({ "report", planFile.getFullPathName().toStdString(), "--out" }, out, err), 0);
    }
    {
        std::ostringstream out, err;
        EXPECT_NE (runCli ({ "report", planFile.getFullPathName().toStdString(), "--bogus" }, out, err), 0);
    }
    {
        std::ostringstream out, err;
        EXPECT_NE (runCli ({ "report", tmp.dir.getChildFile ("missing.yaml").getFullPathName().toStdString() }, out, err), 0);
    }
}

TEST (MasterReportTriage, VelocityTieredUsesWithinVelocityIqrAndRendersInlineDelays)
{
    MasterReportData data;
    data.title = "Velocity Tiered Test";

    MasterInstrumentRow inst;
    inst.id         = "css_vln1";
    inst.library    = "CSS";
    inst.instrument = "Violins I";
    inst.status     = "done";

    auto leg = makeCleanArt ("Legato", "legato");
    leg.medianMs                = 235.0;
    leg.recommendedTrackDelayMs = -235;
    leg.iqrMs                   = 156.0;  // Huge pooled IQR (would normally trigger high_iqr > 35 ms)
    leg.velocityTiered          = true;
    leg.withinVelocityIqrMs     = 8.5;    // Tight precision within each speed tier
    leg.velocityTrackDelaysMs   = { { 40, -311 }, { 80, -235 }, { 110, -154 } };
    inst.articulations.push_back (leg);
    data.instruments.push_back (inst);

    evaluateMasterReport (data);
    EXPECT_FALSE (hasFlagCode (data.instruments[0].articulations[0].flags, "high_iqr"));
    EXPECT_EQ    (data.flaggedArticulations, 0);

    // HTML contains velocityTiered metadata, pill label, and per-velocity delays
    const juce::String html = generateMasterReportHtml (data);
    EXPECT_TRUE (html.contains ("\"velocityTiered\":true"));
    EXPECT_TRUE (html.contains ("Velocity-tiered"));
    EXPECT_TRUE (html.contains ("\"40\":-311"));
    EXPECT_TRUE (html.contains ("\"80\":-235"));
    EXPECT_TRUE (html.contains ("\"110\":-154"));

    // If within-velocity IQR itself exceeds maxIqrMs, high_iqr IS flagged
    data.instruments[0].articulations[0].withinVelocityIqrMs = 42.0;
    evaluateMasterReport (data);
    EXPECT_TRUE (hasFlagCode (data.instruments[0].articulations[0].flags, "high_iqr", "warning"));
    EXPECT_EQ   (data.flaggedArticulations, 1);
}

TEST (MasterReportLoaders, InstrumentSummaryVelocityTieredYamlRoundTrip)
{
    InstrumentSummary sum;
    sum.id         = "css_vln1";
    sum.library    = "CSS";
    sum.instrument = "Violins I";
    sum.status     = BatchItemStatus::Done;

    ArticulationSummary leg;
    leg.name                    = "Legato";
    leg.type                    = ArticulationType::Legato;
    leg.detector                = "targeted_spectral_flux";
    leg.medianMs                = 235.0;
    leg.recommendedTrackDelayMs = -235;
    leg.ciLowMs                 = 228.0;
    leg.ciHighMs                = 242.0;
    leg.iqrMs                   = 156.0;
    leg.velocityTiered          = true;
    leg.withinVelocityIqrMs     = 9.2;
    leg.velocityTrackDelaysMs   = { { 40, -311 }, { 80, -235 }, { 110, -154 } };
    leg.nValid                  = 36;
    leg.nTotal                  = 36;
    sum.articulations.push_back (leg);

    ArticulationSummary stac;
    stac.name                    = "Staccato";
    stac.type                    = ArticulationType::Short;
    stac.medianMs                = 42.0;
    stac.recommendedTrackDelayMs = -42;
    stac.iqrMs                   = 5.0;
    stac.nValid                  = 16;
    stac.nTotal                  = 16;
    sum.articulations.push_back (stac);

    const std::string yaml = instrumentSummaryToYaml (sum);
    EXPECT_NE (yaml.find ("velocity_tiered: true"), std::string::npos);
    EXPECT_NE (yaml.find ("within_velocity_iqr_ms:"), std::string::npos);
    EXPECT_NE (yaml.find ("velocity_track_delays_ms:"), std::string::npos);

    const InstrumentSummary decoded = instrumentSummaryFromYaml (yaml);
    EXPECT_EQ (decoded, sum);
}

TEST (MasterReportHtml, RendersBothVelocityAndCc1LayersWhenBothPresent)
{
    MasterReportData data;
    MasterInstrumentRow inst;
    inst.id         = "css_vln1";
    inst.library    = "CSS";
    inst.instrument = "Violins I";
    inst.status     = "done";

    MasterArticulationRow leg = makeCleanArt ("Legato", "legato");
    leg.velocityTiered        = true;
    leg.velocityLayers        = {
        MasterVelocityLayer { 32,  1,  64, -300, 300.0, 295.0, 305.0, 10.0, 12, "distinct", false },
        MasterVelocityLayer { 110, 65, 127, -150, 150.0, 145.0, 155.0,  8.0, 12, "none", true }
    };
    leg.cc1Layers = {
        MasterCc1Layer { 26,  1,  51, -260, 260.0, 252.0, 268.0, 12.0, 8 },
        MasterCc1Layer { 114, 52, 127, -210, 210.0, 204.0, 216.0, 10.0, 8 }
    };
    inst.articulations.push_back (leg);
    data.instruments.push_back (inst);

    evaluateMasterReport (data);
    const juce::String html = generateMasterReportHtml (data);

    // JSON payload contains both velocityLayers and cc1Layers
    EXPECT_TRUE (html.contains ("\"velocityLayers\":["));
    EXPECT_TRUE (html.contains ("\"cc1Layers\":["));
    EXPECT_TRUE (html.contains ("\"cc1\":26"));
    EXPECT_TRUE (html.contains ("\"cc1\":114"));
    // Renderer must not gate hasCc1Layers on !hasLayers, and must append (+=)
    EXPECT_TRUE (html.contains ("const hasCc1Layers = r.cc1Layers && r.cc1Layers.length >= 2;"));
    EXPECT_FALSE (html.contains ("const hasCc1Layers = !hasLayers"));
    EXPECT_TRUE (html.contains ("velDelaysHtml += '<span class=\"sub\">' + r.cc1Layers.map"));
}

TEST (MasterReportHtml, RendersSuggestionsColumnAndTriageFlags)
{
    MasterReportData data;
    MasterInstrumentRow inst;
    inst.id         = "sinph_vln1";
    inst.library    = "Sinphonica";
    inst.instrument = "Violins I";
    inst.status     = "done";

    MasterArticulationRow leg = makeCleanArt ("Perf Legato", "Legato Transition");
    leg.suggestions = {
        MasterSuggestion { "distinct_velocity_zone", "warn", "high", false,
                           "Velocity 1\xe2\x80\x93" "4 behaves like a different articulation",
                           "Transitions at v2 take 439 ms." },
        MasterSuggestion { "reduce_repetitions", "suggest", "high", true,
                           "Repetitions are identical \xe2\x80\x94 use 1 repetition",
                           "All 216 groups identical." },
        MasterSuggestion { "review_cells", "info", "medium", false,
                           "Review these 5 cells",
                           "Detectors disagree." }
    };
    inst.articulations.push_back (leg);
    data.instruments.push_back (inst);

    evaluateMasterReport (data);
    ASSERT_EQ (data.instruments[0].articulations.size(), 1u);
    const auto& flags = data.instruments[0].articulations[0].flags;
    EXPECT_TRUE  (hasFlagCode (flags, "suggestion_distinct_velocity_zone", "warning"));
    EXPECT_TRUE  (hasFlagCode (flags, "suggestion_reduce_repetitions", "info"));
    EXPECT_FALSE (hasFlagCode (flags, "suggestion_review_cells"));
    EXPECT_EQ (data.flaggedArticulations, 1);

    const juce::String html = generateMasterReportHtml (data);
    EXPECT_TRUE (html.contains ("\"suggestions\":["));
    EXPECT_TRUE (html.contains ("suggestionCount"));
    EXPECT_TRUE (html.contains ("distinct_velocity_zone"));
}

TEST (MasterReportLoaders, UsesPooledHeadlineValuesAndOmitsMainBadge)
{
    ScopedTempDir tmp ("vstdelay_master_pooled");

    const auto projDir = tmp.dir.getChildFile ("csb_solo_horn");
    projDir.createDirectory();

    InstrumentSummary sum;
    sum.id         = "csb_solo_horn";
    sum.library    = "Cinematic Studio Brass";
    sum.instrument = "CSB Solo Horn";
    sum.status     = BatchItemStatus::Done;

    ArticulationSummary leg;
    leg.name                    = "Legato";
    leg.type                    = ArticulationType::Legato;
    leg.typeLabel               = "Legato Transition";
    leg.detector                = "targeted_spectral_flux";
    // Primary-zone values stored in summary.yaml for report.html / recommendation
    leg.medianMs                = 127.0;
    leg.recommendedTrackDelayMs = -127;
    leg.ciLowMs                 = 121.0;
    leg.ciHighMs                = 132.0;
    // Aggregated (pooled) values used by master_report.html
    leg.pooledMedianMs          = 168.0;
    leg.pooledTrackDelayMs      = -168;
    leg.pooledCiLowMs           = 152.0;
    leg.pooledCiHighMs          = 186.0;
    leg.headlineBasis           = "velocity_zone";
    leg.iqrMs                   = 80.0;
    leg.velocityTiered          = true;
    leg.withinVelocityIqrMs     = 20.0;
    leg.nValid                  = 288;
    leg.nTotal                  = 288;
    leg.warnings                = {
        "Headline uses velocity zone 65\xe2\x80\x93" "127 (v96); zone(s) v1\xe2\x80\x93" "64 behave like a different transition type and are excluded"
    };
    leg.velocityLayers = {
        VelocityLayerSummary { 32, 1,  64, -207, 207.0, 201.0, 217.0, 24.0, 144, "distinct", false },
        VelocityLayerSummary { 96, 65, 127, -127, 127.0, 121.0, 132.0, 16.0, 144, "none",     true  }
    };
    sum.articulations.push_back (leg);

    const std::string yaml = instrumentSummaryToYaml (sum);
    EXPECT_NE (yaml.find ("pooled_ci_low_ms:"), std::string::npos);
    EXPECT_NE (yaml.find ("pooled_ci_high_ms:"), std::string::npos);
    EXPECT_EQ (instrumentSummaryFromYaml (yaml), sum);

    saveInstrumentSummary (projDir.getChildFile ("latest_summary.yaml"), sum);

    BatchPlan plan;
    plan.name = "CSB Batch";
    BatchInstrument bi;
    bi.id         = "csb_solo_horn";
    bi.library    = "Cinematic Studio Brass";
    bi.instrument = "CSB Solo Horn";
    bi.projectDir = "csb_solo_horn";
    bi.status     = BatchItemStatus::Done;
    plan.instruments.push_back (bi);
    const auto planFile = tmp.dir.getChildFile ("batch_plan.yaml");
    saveBatchPlan (planFile, plan);

    const MasterReportData data = loadMasterReportFromBatchPlan (planFile);
    ASSERT_EQ (data.instruments.size(), 1u);
    ASSERT_EQ (data.instruments[0].articulations.size(), 1u);
    const auto& row = data.instruments[0].articulations[0];
    EXPECT_DOUBLE_EQ (row.medianMs, 168.0);
    EXPECT_EQ        (row.recommendedTrackDelayMs, -168);
    EXPECT_DOUBLE_EQ (row.ciLowMs, 152.0);
    EXPECT_DOUBLE_EQ (row.ciHighMs, 186.0);
    // Primary-zone headline note is suppressed on master_report.html
    EXPECT_TRUE (row.warnings.empty());

    const juce::String html = generateMasterReportHtml (data);
    EXPECT_FALSE (html.contains ("vel-tag-main"));
    EXPECT_TRUE  (html.contains ("\"recommendedTrackDelayMs\":-168"));
    EXPECT_TRUE  (html.contains ("\"medianMs\":168"));
}

}  // namespace
