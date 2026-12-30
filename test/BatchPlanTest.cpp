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

#include <sstream>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "../audio_plugin/io/YamlIO.h"
#include "../audio_plugin/measure/PlanExpansion.h"
#include "../audio_plugin/schemas/Articulation.h"
#include "../audio_plugin/schemas/BatchPlan.h"
#include "../audio_plugin/schemas/InstrumentSummary.h"
#include "../audio_plugin/schemas/Manifest.h"
#include "../cli/CliRunner.h"

namespace
{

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
        const auto r = dir.createDirectory();
        EXPECT_TRUE (r.wasOk());
    }

    ~ScopedTempDir()
    {
        dir.deleteRecursively();
    }
};

#if ! JUCE_WINDOWS
juce::File writeExecutableScript (const juce::File& dir,
                                  const juce::String& name,
                                  const juce::String& body)
{
    const auto f = dir.getChildFile (name);
    EXPECT_TRUE (f.replaceWithText (body, false, false, "\n"));
    EXPECT_TRUE (f.setExecutePermission (true));
    return f;
}
#endif

// ── Enum conversions ──────────────────────────────────────────────────────────

TEST (BatchPlanSchema, EnumRoundTrips)
{
    for (const auto l : { BatchLoaderType::SavedPatch,
                          BatchLoaderType::VstPreset,
                          BatchLoaderType::KontaktNkiDnd,
                          BatchLoaderType::NeedsManualPrep })
    {
        EXPECT_EQ (batchLoaderTypeFromString (toString (l)), l);
    }
    EXPECT_EQ (batchLoaderTypeFromString ("unknown_loader"), std::nullopt);

    for (const auto s : { BatchItemStatus::Pending,
                          BatchItemStatus::NeedsPrep,
                          BatchItemStatus::Running,
                          BatchItemStatus::Done,
                          BatchItemStatus::Failed,
                          BatchItemStatus::Skipped })
    {
        EXPECT_EQ (batchItemStatusFromString (toString (s)), s);
    }
    EXPECT_EQ (batchItemStatusFromString ("bogus"), std::nullopt);

    EXPECT_EQ (builtInSamplingProfileNames(), (std::vector<std::string> { "full", "smart", "balanced", "survey" }));
    EXPECT_TRUE (isBuiltInSamplingProfile ("full"));
    EXPECT_TRUE (isBuiltInSamplingProfile ("SMART"));
    EXPECT_TRUE (isBuiltInSamplingProfile ("BALANCED"));
    EXPECT_TRUE (isBuiltInSamplingProfile ("Survey"));
    EXPECT_FALSE (isBuiltInSamplingProfile ("my_custom"));
    EXPECT_EQ (normalizeSamplingProfileName ("FULL"), "full");
    EXPECT_EQ (normalizeSamplingProfileName (" Smart "), "smart");
    EXPECT_EQ (normalizeSamplingProfileName ("  Balanced "), "balanced");
    EXPECT_EQ (normalizeSamplingProfileName ("  MyCustom "), "MyCustom");
    EXPECT_EQ (normalizeSamplingProfileName (""), "full");
    ASSERT_TRUE (getBuiltInSamplingProfile ("smart").has_value());
    EXPECT_TRUE (getBuiltInSamplingProfile ("smart")->smartPruning);
    EXPECT_EQ   (getBuiltInSamplingProfile ("smart")->warmupRepetitions, 0);
    EXPECT_EQ   (getBuiltInSamplingProfile ("smart")->adaptiveRepetitions, std::optional<bool> (true));
    EXPECT_FALSE (getBuiltInSamplingProfile ("full")->smartPruning);
    EXPECT_TRUE (getBuiltInSamplingProfile ("balanced").has_value());
    EXPECT_FALSE (getBuiltInSamplingProfile ("fast").has_value());
}

// ── BatchPlan YAML round-trip & validation ────────────────────────────────────

TEST (BatchPlanSchema, YamlRoundTripAllFields)
{
    BatchPlan plan;
    plan.schemaVersion     = 1;
    plan.name              = "Orchestral Survey";
    plan.outputRoot        = "/tmp/batch_projects";
    plan.defaultTimeoutMin = 45;

    BatchInstrument inst;
    inst.id                  = "css_violins_1";
    inst.library             = "Cinematic Studio Strings";
    inst.instrument          = "Violins I";
    inst.projectDir          = "css_violins_1";
    inst.priority            = 1;
    inst.status              = BatchItemStatus::Pending;
    inst.pluginName          = "Kontakt 8";
    inst.pluginFormat        = "VST3";
    inst.pluginPath          = "/Library/Audio/Plug-Ins/VST3/Kontakt 8.vst3";
    inst.loader              = BatchLoaderType::KontaktNkiDnd;
    inst.patchPath           = "/Volumes/Samples/CSS/Violins I.nki";
    inst.expressionMapPath   = "/Users/domi/Maps/CSS_Violins_1.expressionmap";
    inst.articulationInclude = { "legato", "sustain*", "spiccato" };
    inst.articulationExclude = { "*fx*", "bartok" };
    inst.cc1OffForShorts     = false;
    inst.velocities          = { 40, 80, 120 };
    inst.cc1                 = { 40, 100 };
    inst.cc11                = { 127 };
    inst.stepOverride        = 4;
    inst.samplingProfile     = "survey";
    inst.probeRange          = true;
    inst.probeRoundRobins    = false;
    inst.probeDynamics       = true;
    inst.setupNotes          = "Set legato speed to default; disable reverb.";
    inst.lastRunDir          = "runs/2026-12-13T18-00-00Z";
    inst.lastError           = "";
    inst.lastDurationSec     = 123.5;
    inst.lastUpdatedUtc      = "2026-12-13T18:02:03Z";

    plan.instruments.push_back (inst);

    const std::string yaml = batchPlanToYaml (plan);
    const BatchPlan decoded = batchPlanFromYaml (yaml);
    EXPECT_EQ (decoded, plan);

    // Disk atomic round-trip
    ScopedTempDir tmp ("vde_batch_plan_");
    const auto file = tmp.dir.getChildFile ("batch_plan.yaml");
    saveBatchPlan (file, plan);
    EXPECT_EQ (loadBatchPlan (file), plan);
}

TEST (BatchPlanSchema, DefaultsAndInvalidYaml)
{
    const std::string minimalYaml = R"(
instruments:
  - id: test_inst
    project_dir: ./proj
)";
    const auto plan = batchPlanFromYaml (minimalYaml);
    EXPECT_EQ (plan.schemaVersion, 1);
    EXPECT_EQ (plan.defaultTimeoutMin, 120);
    ASSERT_EQ (plan.instruments.size(), 1u);
    const auto& inst = plan.instruments[0];
    EXPECT_EQ (inst.priority, 2);
    EXPECT_EQ (inst.status, BatchItemStatus::Pending);
    EXPECT_EQ (inst.loader, BatchLoaderType::SavedPatch);
    EXPECT_EQ (inst.samplingProfile, "full");
    EXPECT_TRUE (inst.cc1OffForShorts);
    EXPECT_TRUE (inst.probeRange);
    EXPECT_TRUE (inst.probeRoundRobins);
    EXPECT_TRUE (inst.probeDynamics);

    EXPECT_THROW ((void) batchPlanFromYaml ("not: [valid: yaml"), vstdelayest::io::YamlIOError);
    EXPECT_THROW ((void) batchPlanFromYaml ("- just a list"), vstdelayest::io::YamlIOError);

    const std::string badStatusYaml = R"(
instruments:
  - id: bad
    project_dir: ./p
    status: exploded
)";
    EXPECT_THROW ((void) batchPlanFromYaml (badStatusYaml), vstdelayest::io::YamlIOError);

    // Explicit YAML null fields should safely use defaults rather than throwing.
    const std::string nullFieldsYaml = R"(
name:
output_root: ~
instruments:
  - id: null_test
    project_dir: ./p
    setup_notes:
    last_run_dir: ~
    last_error: null
    velocities:
)";
    const auto nullPlan = batchPlanFromYaml (nullFieldsYaml);
    ASSERT_EQ (nullPlan.instruments.size(), 1u);
    EXPECT_EQ (nullPlan.instruments[0].id, "null_test");
    EXPECT_TRUE (nullPlan.instruments[0].lastError.empty());
    EXPECT_TRUE (nullPlan.instruments[0].velocities.empty());

    // Malformed scalar where a sequence is expected must fail decode.
    const std::string badSeqYaml = R"(
instruments:
  - id: bad_seq
    project_dir: ./p
    velocities: 100
)";
    EXPECT_THROW ((void) batchPlanFromYaml (badSeqYaml), vstdelayest::io::YamlIOError);
}

TEST (BatchPlanSchema, ValidationCatchesErrors)
{
    BatchPlan plan;
    plan.schemaVersion     = 0;
    plan.defaultTimeoutMin = -5;

    BatchInstrument a;
    a.id         = "dup";
    a.projectDir = "p1";
    a.priority   = 5;
    a.velocities = { 0, 128 };
    a.cc1        = { -2 };
    a.cc11       = { 200 };
    plan.instruments.push_back (a);

    BatchInstrument b;
    b.id         = "dup";
    b.projectDir = "";
    b.priority   = 1;
    plan.instruments.push_back (b);

    const auto val = validateBatchPlan (plan);
    EXPECT_FALSE (val.ok);
    EXPECT_GE (val.errors.size(), 8u);
}

// ── InstrumentSummary YAML round-trip ─────────────────────────────────────────

TEST (InstrumentSummarySchema, YamlRoundTrip)
{
    InstrumentSummary sum;
    sum.schemaVersion = 1;
    sum.id            = "css_violins_1";
    sum.library       = "Cinematic Studio Strings";
    sum.instrument    = "Violins I";
    sum.status        = BatchItemStatus::Done;
    sum.runDir        = "/tmp/proj/runs/2026-12-13";
    sum.reportHtml    = "/tmp/proj/runs/2026-12-13/report.html";
    sum.durationSec   = 87.25;
    sum.pluginName    = "Kontakt 8";
    sum.completedUtc  = "2026-12-13T18:10:00Z";

    ArticulationSummary leg;
    leg.name                    = "Legato";
    leg.type                    = ArticulationType::Legato;
    leg.detector                = "targeted_spectral_flux";
    leg.medianMs                = 112.4;
    leg.recommendedTrackDelayMs = -112;
    leg.ciLowMs                 = 108.0;
    leg.ciHighMs                = 117.5;
    leg.iqrMs                   = 14.2;
    leg.nValid                  = 46;
    leg.nTotal                  = 48;
    leg.upDownSpreadMs          = 12.5;
    leg.meanYinConfidence       = 0.91;
    leg.rrCount                 = 4;
    leg.warnings                = { "Legato direction spread: 12.5 ms" };
    sum.articulations.push_back (leg);

    const auto yaml = instrumentSummaryToYaml (sum);
    EXPECT_EQ (instrumentSummaryFromYaml (yaml), sum);

    ScopedTempDir tmp ("vde_inst_sum_");
    const auto file = tmp.dir.getChildFile ("summary.yaml");
    saveInstrumentSummary (file, sum);
    EXPECT_EQ (loadInstrumentSummary (file), sum);
}

// ── SamplingProfileConfig & Articulation Filtering ────────────────────────────

TEST (BatchPlanHelpers, BuiltInAndCustomSamplingProfiles)
{
    Articulation fullArt;
    fullArt.name       = "Legato";
    fullArt.type       = ArticulationType::Legato;
    fullArt.range      = { 55, 91, 3 };
    fullArt.legato     = LegatoConfig { 1000, { 2, 5, 7 }, { LegatoDirection::Up, LegatoDirection::Down } };

    // Full built-in leaves default grid intact and explicitly disables adaptive repetitions
    const auto fullCfg = *getBuiltInSamplingProfile ("full");
    Articulation copyForFull = fullArt;
    applySamplingProfileConfig (copyForFull, fullCfg);
    EXPECT_EQ (copyForFull.adaptiveRepetitions, false);
    copyForFull.adaptiveRepetitions.reset();
    EXPECT_EQ (copyForFull, fullArt);

    // Balanced built-in: 5 notes across span 36 -> step 9, 3 velocities, max 4 reps, 2 legato intervals
    const auto balancedCfg = *getBuiltInSamplingProfile ("balanced");
    Articulation balancedArt = fullArt;
    applySamplingProfileConfig (balancedArt, balancedCfg);
    ASSERT_TRUE (balancedArt.velocitiesOverride.has_value());
    EXPECT_EQ (*balancedArt.velocitiesOverride, (std::vector<int> { 40, 80, 110 }));
    EXPECT_EQ (balancedArt.range.step, 9);  // span 36 / (5 - 1) = 9
    ASSERT_TRUE (balancedArt.repetitionsOverride.has_value());
    EXPECT_EQ (*balancedArt.repetitionsOverride, 4);
    ASSERT_TRUE (balancedArt.warmupRepetitionsOverride.has_value());
    EXPECT_EQ (*balancedArt.warmupRepetitionsOverride, 1);
    ASSERT_TRUE (balancedArt.legato.has_value());
    EXPECT_EQ (balancedArt.legato->intervals, (std::vector<int> { 2, 7 }));

    // Survey built-in: 3 notes across span 36 -> step 18, 2 velocities, max 2 reps
    const auto surveyCfg = *getBuiltInSamplingProfile ("survey");
    Articulation surveyArt = fullArt;
    applySamplingProfileConfig (surveyArt, surveyCfg);
    ASSERT_TRUE (surveyArt.velocitiesOverride.has_value());
    EXPECT_EQ (*surveyArt.velocitiesOverride, (std::vector<int> { 40, 110 }));
    EXPECT_EQ (surveyArt.range.step, 18);  // span 36 / (3 - 1) = 18
    ASSERT_TRUE (surveyArt.repetitionsOverride.has_value());
    EXPECT_EQ (*surveyArt.repetitionsOverride, 2);
    ASSERT_TRUE (surveyArt.warmupRepetitionsOverride.has_value());
    EXPECT_EQ (*surveyArt.warmupRepetitionsOverride, 1);
    ASSERT_TRUE (surveyArt.legato.has_value());
    EXPECT_EQ (surveyArt.legato->intervals, (std::vector<int> { 2, 7 }));

    // Custom profile with noteStep (targetNotes=0), cc1, cc11, maxRepetitions clamping, and locked CC protection
    SamplingProfileConfig custom;
    custom.targetNotes       = 0;
    custom.noteStep          = 6;
    custom.velocities        = { 50, 100 };
    custom.cc1               = { 40, 100 };
    custom.cc11              = { 64, 127 };
    custom.maxRepetitions    = 3;
    custom.warmupRepetitions = 0;
    custom.legatoIntervals   = { 2 };
    custom.legatoDirections  = { LegatoDirection::Up };

    Articulation unlockedArt = fullArt;
    unlockedArt.repetitionsOverride = 8;
    applySamplingProfileConfig (unlockedArt, custom, /*cc1Locked=*/false, /*cc11Locked=*/false);
    EXPECT_EQ (unlockedArt.range.step, 6);
    EXPECT_EQ (unlockedArt.cc1Override, (std::optional<std::vector<int>> { { 40, 100 } }));
    EXPECT_EQ (unlockedArt.cc11Override, (std::optional<std::vector<int>> { { 64, 127 } }));
    EXPECT_EQ (unlockedArt.repetitionsOverride, std::optional<int> (3));  // clamped from 8 -> 3
    EXPECT_EQ (unlockedArt.warmupRepetitionsOverride, std::optional<int> (0));
    EXPECT_EQ (unlockedArt.legato->directions, (std::vector<LegatoDirection> { LegatoDirection::Up }));

    // cc1Locked / cc11Locked must prevent profile from overwriting locked CCs
    Articulation lockedArt = fullArt;
    lockedArt.cc1Override  = std::vector<int> { -1 };
    lockedArt.cc11Override = std::vector<int> { -1 };
    applySamplingProfileConfig (lockedArt, custom, /*cc1Locked=*/true, /*cc11Locked=*/true);
    EXPECT_EQ (lockedArt.cc1Override, (std::optional<std::vector<int>> { { -1 } }));
    EXPECT_EQ (lockedArt.cc11Override, (std::optional<std::vector<int>> { { -1 } }));
}

TEST (BatchPlanSchema, CustomProfilesYamlValidationAndUserFileRoundTrip)
{
    BatchPlan plan;
    plan.name = "Custom Profiles Test";

    SamplingProfileConfig stringsFast;
    stringsFast.targetNotes       = 4;
    stringsFast.velocities        = { 50, 90, 120 };
    stringsFast.cc1               = { 45, 110 };
    stringsFast.cc11              = { 90, 127 };
    stringsFast.maxRepetitions    = 3;
    stringsFast.warmupRepetitions = 1;
    stringsFast.legatoIntervals   = { 2, 5 };
    stringsFast.legatoDirections  = { LegatoDirection::Up };
    plan.profiles["strings_fast"] = stringsFast;

    BatchInstrument inst;
    inst.id              = "vln1";
    inst.projectDir      = "vln1";
    inst.samplingProfile = "strings_fast";
    plan.instruments.push_back (inst);

    const std::string yaml = batchPlanToYaml (plan);
    const auto decoded = batchPlanFromYaml (yaml);
    EXPECT_EQ (decoded, plan);
    EXPECT_TRUE (validateBatchPlan (decoded).ok);

    // Case-insensitive built-in normalization on YAML decode
    const std::string upperBuiltinYaml = R"(
instruments:
  - id: norm_test
    project_dir: ./p
    sampling_profile: BALANCED
)";
    const auto normPlan = batchPlanFromYaml (upperBuiltinYaml);
    ASSERT_EQ (normPlan.instruments.size(), 1u);
    EXPECT_EQ (normPlan.instruments[0].samplingProfile, "balanced");
    EXPECT_TRUE (validateBatchPlan (normPlan).ok);

    // Unknown sampling_profile fails validateBatchPlan
    BatchPlan badPlan = plan;
    badPlan.instruments[0].samplingProfile = "does_not_exist";
    const auto badVal = validateBatchPlan (badPlan);
    EXPECT_FALSE (badVal.ok);

    // Invalid profile config fields fail validateBatchPlan
    BatchPlan badProfPlan = plan;
    badProfPlan.profiles["broken"].targetNotes     = 1;
    badProfPlan.profiles["broken"].velocities      = { 0 };
    badProfPlan.profiles["broken"].cc1             = { -2 };
    badProfPlan.profiles["broken"].cc11            = { 200 };
    badProfPlan.profiles["broken"].legatoIntervals = { 30 };
    const auto badProfVal = validateBatchPlan (badProfPlan);
    EXPECT_FALSE (badProfVal.ok);
    EXPECT_GE (badProfVal.errors.size(), 5u);

    // User profiles.yaml atomic round-trip (missing file -> empty map)
    ScopedTempDir tmp ("vde_user_profiles_");
    const auto profFile = tmp.dir.getChildFile ("profiles.yaml");
    EXPECT_TRUE (loadUserSamplingProfiles (profFile).empty());

    std::map<std::string, SamplingProfileConfig> toSave;
    toSave["strings_fast"] = stringsFast;
    saveUserSamplingProfiles (toSave, profFile);
    const auto reloaded = loadUserSamplingProfiles (profFile);
    EXPECT_EQ (reloaded, toSave);
}

TEST (BatchPlanHelpers, ArticulationIncludeExcludeFiltering)
{
    EXPECT_TRUE (matchesArticulationFilters ("Legato Expressive", {}, {}));
    EXPECT_TRUE (matchesArticulationFilters ("Legato Expressive", { "legato" }, {}));
    EXPECT_FALSE (matchesArticulationFilters ("Spiccato", { "legato", "sustain" }, {}));
    EXPECT_TRUE (matchesArticulationFilters ("Spiccato Short", { "*short" }, {}));
    EXPECT_FALSE (matchesArticulationFilters ("Spiccato FX", { "spiccato" }, { "*fx*" }));
    EXPECT_TRUE (matchesArticulationFilters ("Sustain Vib", { "sustain*" }, { "non-vib" }));
    EXPECT_FALSE (matchesArticulationFilters ("Sustain Non-Vib", { "sustain*" }, { "non-vib" }));
}

// ── CLI Argument Parsing ──────────────────────────────────────────────────────

TEST (CliRunner, ParseArgs)
{
    EXPECT_EQ (parseCliArgs ({}).command, CliCommand::Help);
    EXPECT_EQ (parseCliArgs ({ "--help" }).command, CliCommand::Help);
    EXPECT_EQ (parseCliArgs ({ "help" }).command, CliCommand::Help);

    const auto val = parseCliArgs ({ "validate", "plan.yaml" });
    EXPECT_EQ (val.command, CliCommand::Validate);
    EXPECT_EQ (val.planPath, "plan.yaml");
    EXPECT_EQ (parseCliArgs ({ "validate" }).command, CliCommand::Error);

    const auto r1 = parseCliArgs ({ "run-one", "/tmp/p", "--plan", "b.yaml", "--id", "v1", "--dry-run", "--no-probe" });
    EXPECT_EQ (r1.command, CliCommand::RunOne);
    EXPECT_EQ (r1.projectDir, "/tmp/p");
    EXPECT_EQ (r1.planPath, "b.yaml");
    EXPECT_EQ (r1.instrumentId, "v1");
    EXPECT_TRUE (r1.dryRun);
    EXPECT_TRUE (r1.noProbe);

    // --plan without --id is an error
    EXPECT_EQ (parseCliArgs ({ "run-one", "/tmp/p", "--plan", "b.yaml" }).command, CliCommand::Error);

    const auto rb = parseCliArgs ({ "run-batch", "b.yaml",
                                    "--max-priority", "2",
                                    "--retry-failed",
                                    "--timeout-min", "15",
                                    "--only", "a,b",
                                    "--dry-run",
                                    "--cli-bin", "/usr/local/bin/vstdelayest-cli" });
    EXPECT_EQ (rb.command, CliCommand::RunBatch);
    EXPECT_EQ (rb.planPath, "b.yaml");
    EXPECT_EQ (rb.maxPriority, 2);
    EXPECT_TRUE (rb.retryFailed);
    EXPECT_EQ (rb.timeoutMin, 15);
    EXPECT_EQ (rb.onlyIds, (std::vector<std::string> { "a", "b" }));
    EXPECT_TRUE (rb.dryRun);
    EXPECT_EQ (rb.cliBin, "/usr/local/bin/vstdelayest-cli");

    EXPECT_EQ (parseCliArgs ({ "run-batch", "b.yaml", "--max-priority", "9" }).command, CliCommand::Error);
    EXPECT_EQ (parseCliArgs ({ "run-batch", "b.yaml", "--timeout-min", "0" }).command, CliCommand::Error);
    EXPECT_EQ (parseCliArgs ({ "unknown-cmd" }).command, CliCommand::Error);
}

// ── CLI validate & run-one loader handling ────────────────────────────────────

TEST (CliRunner, ValidateAndLoaderStubs)
{
    ScopedTempDir tmp ("vde_cli_val_");
    const auto planFile = tmp.dir.getChildFile ("batch_plan.yaml");

    BatchPlan plan;
    plan.name = "Loader Stub Test";

    BatchInstrument p1;
    p1.id         = "vst_preset_item";
    p1.projectDir = "proj_vst";
    p1.loader     = BatchLoaderType::VstPreset;
    plan.instruments.push_back (p1);

    BatchInstrument p2;
    p2.id         = "nki_item";
    p2.projectDir = "proj_nki";
    p2.loader     = BatchLoaderType::KontaktNkiDnd;
    plan.instruments.push_back (p2);

    BatchInstrument p3;
    p3.id         = "manual_item";
    p3.projectDir = "proj_manual";
    p3.loader     = BatchLoaderType::NeedsManualPrep;
    p3.status     = BatchItemStatus::NeedsPrep;
    plan.instruments.push_back (p3);

    saveBatchPlan (planFile, plan);

    std::ostringstream out, err;
    EXPECT_EQ (runCli ({ "validate", planFile.getFullPathName().toStdString() }, out, err), 0);
    EXPECT_NE (out.str().find ("Status: VALID"), std::string::npos);

    // vstpreset works in --dry-run (implemented in Phase 2) and reports a clear error
    // when executed without articulations / preset file
    out.str (""); err.str ("");
    EXPECT_EQ (runCli ({ "run-one", tmp.dir.getChildFile ("proj_vst").getFullPathName().toStdString(),
                         "--plan", planFile.getFullPathName().toStdString(),
                         "--id", "vst_preset_item", "--dry-run" }, out, err), 0);
    EXPECT_NE (out.str().find ("vstpreset"), std::string::npos);

    out.str (""); err.str ("");
    EXPECT_NE (runCli ({ "run-one", tmp.dir.getChildFile ("proj_vst").getFullPathName().toStdString(),
                         "--plan", planFile.getFullPathName().toStdString(),
                         "--id", "vst_preset_item" }, out, err), 0);
    EXPECT_EQ (err.str().find ("not yet implemented"), std::string::npos);

    // kontakt_nki_dnd works in --dry-run (implemented in Phase 3) and reports a clear error
    // when executed without articulations / patch file
    out.str (""); err.str ("");
    EXPECT_EQ (runCli ({ "run-one", tmp.dir.getChildFile ("proj_nki").getFullPathName().toStdString(),
                         "--plan", planFile.getFullPathName().toStdString(),
                         "--id", "nki_item", "--dry-run" }, out, err), 0);
    EXPECT_NE (out.str().find ("kontakt_nki_dnd"), std::string::npos);

    out.str (""); err.str ("");
    EXPECT_NE (runCli ({ "run-one", tmp.dir.getChildFile ("proj_nki").getFullPathName().toStdString(),
                         "--plan", planFile.getFullPathName().toStdString(),
                         "--id", "nki_item" }, out, err), 0);
    EXPECT_EQ (err.str().find ("not yet implemented"), std::string::npos);

    // needs_manual_prep skips cleanly with exit 0
    out.str (""); err.str ("");
    EXPECT_EQ (runCli ({ "run-one", tmp.dir.getChildFile ("proj_manual").getFullPathName().toStdString(),
                         "--plan", planFile.getFullPathName().toStdString(),
                         "--id", "manual_item" }, out, err), 0);
    EXPECT_NE (out.str().find ("needs_manual_prep"), std::string::npos);
}

// ── run-batch Subprocess Orchestration, Resumability, & Watchdog Timeout ──────

#if ! JUCE_WINDOWS
TEST (CliRunner, RunBatchOrchestrationResumabilityAndWatchdog)
{
    ScopedTempDir tmp ("vde_cli_batch_");
    const auto planFile = tmp.dir.getChildFile ("batch_plan.yaml");

    // Mock CLI script:
    //   - "ok_p1": succeeds and writes latest_summary.yaml
    //   - "fail_once": fails first time (when marker missing), succeeds on retry
    //   - "hang_item": sleeps 5s so watchdog kills it
    //   - "low_prio_p3": succeeds (only runs when max-priority >= 3)
    const auto markerFile = tmp.dir.getChildFile ("fail_once_ran");
    const juce::String scriptBody =
        "#!/bin/sh\n"
        "PROJ_DIR=\"$2\"\n"
        "ID=\"$6\"\n"
        "mkdir -p \"$PROJ_DIR\"\n"
        "if [ \"$ID\" = \"ok_p1\" ]; then\n"
        "  printf 'schema_version: 1\\nid: ok_p1\\nstatus: done\\nrun_dir: %s/runs/r1\\nduration_sec: 0.1\\narticulations: []\\n' \"$PROJ_DIR\" > \"$PROJ_DIR/latest_summary.yaml\"\n"
        "  exit 0\n"
        "fi\n"
        "if [ \"$ID\" = \"fail_once\" ]; then\n"
        "  if [ ! -f \"" + markerFile.getFullPathName() + "\" ]; then\n"
        "    touch \"" + markerFile.getFullPathName() + "\"\n"
        "    printf 'schema_version: 1\\nid: fail_once\\nstatus: failed\\nerror: Simulated plugin crash\\narticulations: []\\n' > \"$PROJ_DIR/latest_summary.yaml\"\n"
        "    exit 1\n"
        "  fi\n"
        "  exit 0\n"
        "fi\n"
        "if [ \"$ID\" = \"hang_item\" ]; then\n"
        "  sleep 5\n"
        "  exit 0\n"
        "fi\n"
        "exit 0\n";

    const auto mockBin = writeExecutableScript (tmp.dir, "mock_cli.sh", scriptBody);

    BatchPlan plan;
    plan.name       = "Orchestration Test";
    plan.outputRoot = tmp.dir.getChildFile ("projects").getFullPathName().toStdString();

    auto makeInst = [] (const std::string& id, int prio, BatchItemStatus status)
    {
        BatchInstrument bi;
        bi.id         = id;
        bi.projectDir = id;
        bi.priority   = prio;
        bi.status     = status;
        return bi;
    };

    plan.instruments.push_back (makeInst ("already_done", 1, BatchItemStatus::Done));
    plan.instruments.push_back (makeInst ("needs_prep_item", 1, BatchItemStatus::NeedsPrep));
    plan.instruments.push_back (makeInst ("ok_p1", 1, BatchItemStatus::Pending));
    plan.instruments.push_back (makeInst ("fail_once", 2, BatchItemStatus::Pending));
    plan.instruments.push_back (makeInst ("hang_item", 2, BatchItemStatus::Pending));
    plan.instruments.push_back (makeInst ("low_prio_p3", 3, BatchItemStatus::Pending));
    saveBatchPlan (planFile, plan);

    // Pass 1: --max-priority 2 --timeout-sec 0.5
    std::ostringstream out1, err1;
    const int rc1 = runCli ({ "run-batch", planFile.getFullPathName().toStdString(),
                              "--max-priority", "2",
                              "--timeout-sec", "0.5",
                              "--cli-bin", mockBin.getFullPathName().toStdString() },
                            out1, err1);
    EXPECT_NE (rc1, 0);  // fail_once + hang_item failed

    // Summary must list each failure with its reason + actionable timeout hint.
    const std::string out1Str = out1.str();
    const auto failPos = out1Str.find ("\nFailures:\n");
    ASSERT_NE (failPos, std::string::npos);
    const std::string failBlock = out1Str.substr (failPos);
    EXPECT_NE (failBlock.find ("fail_once"), std::string::npos);
    EXPECT_NE (failBlock.find ("Simulated plugin crash"), std::string::npos);
    EXPECT_NE (failBlock.find ("hang_item"), std::string::npos);
    EXPECT_NE (failBlock.find ("Timed out"), std::string::npos);
    EXPECT_NE (failBlock.find ("Hint: increase --timeout-min"), std::string::npos);
    EXPECT_NE (failBlock.find ("--retry-failed"), std::string::npos);

    const auto afterPass1 = loadBatchPlan (planFile);
    ASSERT_EQ (afterPass1.instruments.size(), 6u);
    EXPECT_EQ (afterPass1.instruments[0].status, BatchItemStatus::Done);       // untouched
    EXPECT_EQ (afterPass1.instruments[1].status, BatchItemStatus::NeedsPrep);  // skipped
    EXPECT_EQ (afterPass1.instruments[2].status, BatchItemStatus::Done);       // ok_p1 succeeded
    EXPECT_FALSE (afterPass1.instruments[2].lastRunDir.empty());
    EXPECT_EQ (afterPass1.instruments[3].status, BatchItemStatus::Failed);     // fail_once failed
    EXPECT_EQ (afterPass1.instruments[3].lastError, "Simulated plugin crash");
    EXPECT_EQ (afterPass1.instruments[4].status, BatchItemStatus::Failed);     // hang_item timed out
    EXPECT_NE (afterPass1.instruments[4].lastError.find ("Timed out"), std::string::npos);
    EXPECT_EQ (afterPass1.instruments[5].status, BatchItemStatus::Pending);    // P3 skipped

    // Pass 2: resume with --retry-failed --only fail_once,low_prio_p3
    std::ostringstream out2, err2;
    const int rc2 = runCli ({ "run-batch", planFile.getFullPathName().toStdString(),
                              "--retry-failed",
                              "--only", "fail_once,low_prio_p3",
                              "--cli-bin", mockBin.getFullPathName().toStdString() },
                            out2, err2);
    EXPECT_EQ (rc2, 0);
    EXPECT_EQ (out2.str().find ("\nFailures:\n"), std::string::npos);

    const auto afterPass2 = loadBatchPlan (planFile);
    EXPECT_EQ (afterPass2.instruments[3].status, BatchItemStatus::Done);       // fail_once recovered
    EXPECT_TRUE (afterPass2.instruments[3].lastError.empty());
    EXPECT_EQ (afterPass2.instruments[4].status, BatchItemStatus::Failed);     // hang_item untouched by --only
    EXPECT_EQ (afterPass2.instruments[5].status, BatchItemStatus::Done);       // low_prio_p3 ran
}

TEST (CliRunner, RunBatchSignalCrashVerbosePipeDryRunAndResumeRunning)
{
    ScopedTempDir tmp ("vde_cli_edge_");
    const auto planFile = tmp.dir.getChildFile ("batch_plan.yaml");

    // Mock CLI script:
    //   - "crash_sigabrt": kills itself with SIGABRT (tests WIFSIGNALED crash handling)
    //   - "verbose_ok": writes ~256 KB to stdout & stderr (tests non-blocking pipe draining)
    //   - "was_running": succeeds (tests resuming an item left in "running" after interruption)
    const juce::String scriptBody =
        "#!/bin/sh\n"
        "PROJ_DIR=\"$2\"\n"
        "ID=\"$6\"\n"
        "mkdir -p \"$PROJ_DIR\"\n"
        "if [ \"$ID\" = \"crash_sigabrt\" ]; then\n"
        "  kill -ABRT $$\n"
        "fi\n"
        "if [ \"$ID\" = \"verbose_ok\" ]; then\n"
        "  dd if=/dev/zero bs=4096 count=64 2>/dev/null | tr '\\0' 'A'\n"
        "  printf 'schema_version: 1\\nid: verbose_ok\\nstatus: done\\nrun_dir: %s/runs/v1\\nduration_sec: 0.1\\narticulations: []\\n' \"$PROJ_DIR\" > \"$PROJ_DIR/latest_summary.yaml\"\n"
        "  exit 0\n"
        "fi\n"
        "exit 0\n";

    const auto mockBin = writeExecutableScript (tmp.dir, "mock_edge.sh", scriptBody);

    BatchPlan plan;
    plan.name       = "Edge Cases Test";
    plan.outputRoot = tmp.dir.getChildFile ("projects").getFullPathName().toStdString();

    BatchInstrument crashItem;
    crashItem.id         = "crash_sigabrt";
    crashItem.projectDir = "crash_sigabrt";
    crashItem.priority   = 1;
    crashItem.status     = BatchItemStatus::Pending;

    BatchInstrument verboseItem;
    verboseItem.id         = "verbose_ok";
    verboseItem.projectDir = "verbose_ok";
    verboseItem.priority   = 1;
    verboseItem.status     = BatchItemStatus::Pending;

    BatchInstrument runningItem;
    runningItem.id         = "was_running";
    runningItem.projectDir = "was_running";
    runningItem.priority   = 1;
    runningItem.status     = BatchItemStatus::Running;

    BatchInstrument manualPending;
    manualPending.id         = "manual_pending";
    manualPending.projectDir = "manual_pending";
    manualPending.priority   = 1;
    manualPending.loader     = BatchLoaderType::NeedsManualPrep;
    manualPending.status     = BatchItemStatus::Pending;

    plan.instruments = { crashItem, verboseItem, runningItem, manualPending };
    saveBatchPlan (planFile, plan);

    // Pre-seed a stale latest_summary.yaml in crash_sigabrt to verify it is NOT
    // inherited after the child crashes.
    const auto crashProjDir = tmp.dir.getChildFile ("projects").getChildFile ("crash_sigabrt");
    ASSERT_TRUE (crashProjDir.createDirectory().wasOk());
    InstrumentSummary staleSum;
    staleSum.id     = "crash_sigabrt";
    staleSum.status = BatchItemStatus::Failed;
    staleSum.error  = "STALE ERROR FROM OLD RUN";
    saveInstrumentSummary (crashProjDir.getChildFile ("latest_summary.yaml"), staleSum);

    // 1. --dry-run must NOT mutate batch_plan.yaml.
    std::ostringstream dryOut, dryErr;
    EXPECT_EQ (runCli ({ "run-batch", planFile.getFullPathName().toStdString(),
                         "--dry-run",
                         "--cli-bin", mockBin.getFullPathName().toStdString() },
                       dryOut, dryErr), 0);
    const auto afterDry = loadBatchPlan (planFile);
    EXPECT_EQ (afterDry, plan);

    // 2. Real run: crash_sigabrt must fail with signal error (NOT marked Done, NOT stale error),
    //    verbose_ok must succeed without pipe deadlock, was_running must resume & succeed,
    //    manual_pending must remain Pending (skipped as needs_prep).
    std::ostringstream out, err;
    const int rc = runCli ({ "run-batch", planFile.getFullPathName().toStdString(),
                             "--timeout-sec", "5",
                             "--cli-bin", mockBin.getFullPathName().toStdString() },
                           out, err);
    EXPECT_NE (rc, 0);

    const auto afterRun = loadBatchPlan (planFile);
    ASSERT_EQ (afterRun.instruments.size(), 4u);
    EXPECT_EQ (afterRun.instruments[0].status, BatchItemStatus::Failed);
    EXPECT_NE (afterRun.instruments[0].lastError.find ("crashed (signal"), std::string::npos);
    EXPECT_EQ (afterRun.instruments[0].lastError.find ("STALE"), std::string::npos);

    EXPECT_EQ (afterRun.instruments[1].status, BatchItemStatus::Done);
    EXPECT_FALSE (afterRun.instruments[1].lastRunDir.empty());

    EXPECT_EQ (afterRun.instruments[2].status, BatchItemStatus::Done);

    EXPECT_EQ (afterRun.instruments[3].status, BatchItemStatus::Pending);

    // 3. --only was_running --force re-runs the Done item (dry-run confirms it is NOT skipped).
    const auto parsedForce = parseCliArgs ({ "run-batch", "p.yaml", "--only", "was_running", "--force" });
    EXPECT_EQ (parsedForce.command, CliCommand::RunBatch);
    EXPECT_TRUE (parsedForce.force);

    std::ostringstream forceOut, forceErr;
    EXPECT_EQ (runCli ({ "run-batch", planFile.getFullPathName().toStdString(),
                         "--only", "was_running",
                         "--force",
                         "--dry-run",
                         "--cli-bin", mockBin.getFullPathName().toStdString() },
                       forceOut, forceErr), 0);
    EXPECT_NE (forceOut.str().find ("DRY RUN: would run 'was_running'"), std::string::npos);
}
#endif

TEST (CliSuggest, ParseAndApplySafe)
{
    const auto p1 = parseCliArgs ({ "suggest", "batch_plan.yaml", "--only", "vln1,vla", "--apply-safe" });
    EXPECT_EQ (p1.command, CliCommand::Suggest);
    EXPECT_EQ (p1.planPath, "batch_plan.yaml");
    EXPECT_EQ (p1.onlyIds, (std::vector<std::string> { "vln1", "vla" }));
    EXPECT_TRUE (p1.applySafe);

    const auto pErr = parseCliArgs ({ "suggest" });
    EXPECT_EQ (pErr.command, CliCommand::Error);

    ScopedTempDir tmp ("vstdelayest_suggest_test");
    const auto projDir = tmp.dir.getChildFile ("vln1");
    ASSERT_TRUE (projDir.getChildFile ("articulations").createDirectory().wasOk());

    Project projData;
    projData.name          = "Violins I";
    projData.articulations = { "articulations/perf_legato.yaml" };
    vstdelayest::io::YamlIO::saveAtomic (projDir.getChildFile ("project.yaml"), YAML::Node (projData));

    Articulation art;
    art.name                = "Perf Legato";
    art.type                = ArticulationType::Legato;
    art.repetitionsOverride = 4;
    const auto artFile = projDir.getChildFile ("articulations/perf_legato.yaml");
    vstdelayest::io::YamlIO::saveAtomic (artFile, YAML::Node (art));

    InstrumentSummary sum;
    sum.id         = "vln1";
    sum.library    = "Sinphonica";
    sum.instrument = "Violins I";
    sum.status     = BatchItemStatus::Done;
    ArticulationSummary as;
    as.name = "Perf Legato";
    as.type = ArticulationType::Legato;
    SuggestionSummary sgSafe;
    sgSafe.id             = "reduce_repetitions";
    sgSafe.severity       = "suggest";
    sgSafe.confidence     = "high";
    sgSafe.autoApplicable = true;
    sgSafe.title          = "Repetitions are identical — use 1 repetition";
    sgSafe.detail         = "All 216 groups identical.";
    sgSafe.action         = { { "set.repetitions", "1" } };
    SuggestionSummary sgManual;
    sgManual.id             = "distinct_velocity_zone";
    sgManual.severity       = "warn";
    sgManual.confidence     = "high";
    sgManual.autoApplicable = false;
    sgManual.title          = "Velocity 1–4 behaves like a different articulation";
    as.suggestions          = { sgManual, sgSafe };
    sum.articulations.push_back (as);
    saveInstrumentSummary (projDir.getChildFile ("latest_summary.yaml"), sum);

    BatchPlan plan;
    plan.name = "Suggest Test";
    BatchInstrument inst;
    inst.id         = "vln1";
    inst.library    = "Sinphonica";
    inst.instrument = "Violins I";
    inst.projectDir = "vln1";
    inst.status     = BatchItemStatus::Done;
    plan.instruments.push_back (inst);
    const auto planFile = tmp.dir.getChildFile ("batch_plan.yaml");
    saveBatchPlan (planFile, plan);

    std::ostringstream out, err;
    const int rc = runCli ({ "suggest", planFile.getFullPathName().toStdString(), "--apply-safe" },
                           out, err);
    EXPECT_EQ (rc, 0) << err.str();
    EXPECT_NE (out.str().find ("reduce_repetitions"), std::string::npos);
    EXPECT_NE (out.str().find ("repetitions 4 -> 1"), std::string::npos);
    EXPECT_NE (out.str().find ("applied 1 safe change(s)"), std::string::npos);

    const auto updatedArt = vstdelayest::io::YamlIO::load (artFile).as<Articulation>();
    ASSERT_TRUE (updatedArt.repetitionsOverride.has_value());
    EXPECT_EQ (*updatedArt.repetitionsOverride, 1);
}

TEST (AdaptiveRepetitionsConfig, BuiltInProfilesAndYamlRoundTrip)
{
    const auto fullProf = getBuiltInSamplingProfile ("full");
    const auto balProf  = getBuiltInSamplingProfile ("balanced");
    const auto surProf  = getBuiltInSamplingProfile ("survey");
    ASSERT_TRUE (fullProf.has_value() && balProf.has_value() && surProf.has_value());
    ASSERT_TRUE (fullProf->adaptiveRepetitions.has_value());
    ASSERT_TRUE (balProf->adaptiveRepetitions.has_value());
    ASSERT_TRUE (surProf->adaptiveRepetitions.has_value());
    EXPECT_FALSE (*fullProf->adaptiveRepetitions);
    EXPECT_TRUE  (*balProf->adaptiveRepetitions);
    EXPECT_TRUE  (*surProf->adaptiveRepetitions);

    Articulation art;
    art.name = "Legato";
    art.type = ArticulationType::Legato;
    applySamplingProfileConfig (art, *balProf);
    ASSERT_TRUE (art.adaptiveRepetitions.has_value());
    EXPECT_TRUE (*art.adaptiveRepetitions);

    // Articulation explicit override is preserved by applySamplingProfileConfig
    art.adaptiveRepetitions = false;
    applySamplingProfileConfig (art, *balProf);
    EXPECT_FALSE (*art.adaptiveRepetitions);

    // resetArticulationToProfile resets it to the profile value
    BatchInstrument inst;
    resetArticulationToProfile (art, *balProf, inst);
    ASSERT_TRUE (art.adaptiveRepetitions.has_value());
    EXPECT_TRUE (*art.adaptiveRepetitions);

    // YAML round-trip for Articulation, Project, and SamplingProfileConfig
    const auto artNode = YAML::Node (art);
    EXPECT_TRUE (artNode["adaptive_repetitions"].as<bool>());
    EXPECT_EQ (artNode.as<Articulation>(), art);

    Project proj;
    proj.measurementDefaults.adaptiveRepetitions = true;
    const auto projNode = YAML::Node (proj);
    EXPECT_TRUE (projNode["measurement_defaults"]["adaptive_repetitions"].as<bool>());
    EXPECT_EQ (projNode.as<Project>(), proj);

    BatchPlan plan;
    plan.profiles["custom_adapt"] = *balProf;
    const auto decodedPlan = batchPlanFromYaml (batchPlanToYaml (plan));
    ASSERT_EQ (decodedPlan.profiles.count ("custom_adapt"), 1u);
    EXPECT_EQ (decodedPlan.profiles.at ("custom_adapt").adaptiveRepetitions, true);
}

TEST (CliSync, ParseArgs)
{
    const auto p1 = parseCliArgs ({ "sync", "batch_plan.yaml", "--only", "vln1,vla",
                                    "--dry-run", "--reprobe", "--no-probe", "--timeout-min", "45" });
    EXPECT_EQ (p1.command, CliCommand::Sync);
    EXPECT_EQ (p1.planPath, "batch_plan.yaml");
    EXPECT_EQ (p1.onlyIds, (std::vector<std::string> { "vln1", "vla" }));
    EXPECT_TRUE (p1.dryRun);
    EXPECT_TRUE (p1.reprobe);
    EXPECT_TRUE (p1.noProbe);
    ASSERT_TRUE (p1.timeoutMin.has_value());
    EXPECT_EQ (*p1.timeoutMin, 45);

    const auto p2 = parseCliArgs ({ "run-one", "/tmp/proj", "--sync", "--reprobe", "--dry-run" });
    EXPECT_EQ (p2.command, CliCommand::RunOne);
    EXPECT_TRUE (p2.sync);
    EXPECT_TRUE (p2.reprobe);
    EXPECT_TRUE (p2.dryRun);

    const auto pErr = parseCliArgs ({ "sync" });
    EXPECT_EQ (pErr.command, CliCommand::Error);
}

TEST (CliSync, PruneObsoleteCellsAndRearmWarmups)
{
    ScopedTempDir tmp ("vstdelayest_sync_prune");
    const auto runDir   = tmp.dir.getChildFile ("run1");
    const auto audioDir = runDir.getChildFile ("audio");
    const auto featDir  = runDir.getChildFile ("features");
    ASSERT_TRUE (audioDir.createDirectory().wasOk());
    ASSERT_TRUE (featDir.createDirectory().wasOk());

    auto makeCell = [] (const std::string& art, int note, int vel, int rep, bool warmup)
    {
        vstdelayest::measure::Cell c;
        c.articulationName = art;
        c.midiNote         = note;
        c.velocity         = vel;
        c.cc1              = -1;
        c.cc11             = 127;
        c.repetitionIndex  = rep;
        c.isWarmup         = warmup;
        return c;
    };

    const auto warmupCell   = makeCell ("Spiccato", 60, 80, 0, true);
    const auto keptCell     = makeCell ("Spiccato", 60, 80, 0, false);
    const auto missingWav   = makeCell ("Spiccato", 64, 80, 0, false);
    const auto newCell      = makeCell ("Spiccato", 67, 80, 0, false);
    const auto obsoleteCell = makeCell ("Spiccato", 60, 40, 0, false);

    const auto warmupId   = vstdelayest::measure::cellId (warmupCell);
    const auto keptId     = vstdelayest::measure::cellId (keptCell);
    const auto missingId  = vstdelayest::measure::cellId (missingWav);
    const auto obsoleteId = vstdelayest::measure::cellId (obsoleteCell);

    auto touchFile = [] (const juce::File& f, const std::string& content)
    {
        ASSERT_TRUE (f.replaceWithText (content));
    };

    touchFile (audioDir.getChildFile (warmupId + ".wav"), "wav");
    touchFile (featDir .getChildFile (warmupId + ".yaml"), "metrics: {}\n");
    touchFile (audioDir.getChildFile (keptId + ".wav"), "wav");
    touchFile (featDir .getChildFile (keptId + ".yaml"), "metrics: {}\n");
    // missingWav intentionally has NO audio WAV on disk
    touchFile (featDir .getChildFile (missingId + ".yaml"), "metrics: {}\n");
    touchFile (audioDir.getChildFile (obsoleteId + ".wav"), "wav");
    touchFile (featDir .getChildFile (obsoleteId + ".yaml"), "manual_anchor_ms: 52.0\n");
    // Orphan files not in manifest
    touchFile (audioDir.getChildFile ("orphan__n55__v80__c11_127__r0.wav"), "wav");
    touchFile (featDir .getChildFile ("orphan__n55__v80__c11_127__r0.yaml"), "metrics: {}\n");

    Manifest manifest;
    manifest.cells = {
        { warmupId,   "audio/" + warmupId   + ".wav", "features/" + warmupId   + ".yaml", CellStatus::Done, {} },
        { keptId,     "audio/" + keptId     + ".wav", "features/" + keptId     + ".yaml", CellStatus::Done, {} },
        { missingId,  "audio/" + missingId  + ".wav", "features/" + missingId  + ".yaml", CellStatus::Done, {} },
        { obsoleteId, "audio/" + obsoleteId + ".wav", "features/" + obsoleteId + ".yaml", CellStatus::Done, {} },
    };
    const auto manifestFile = runDir.getChildFile ("manifest.yaml");
    vstdelayest::io::YamlIO::saveAtomic (manifestFile, YAML::convert<Manifest>::encode (manifest));

    const std::vector<vstdelayest::measure::Cell> planned {
        warmupCell, keptCell, missingWav, newCell
    };

    // Dry-run must report exact counts without deleting anything.
    const auto dry = pruneObsoleteCellsInRunDir (runDir, planned, /*dryRun=*/true);
    EXPECT_EQ (dry.prunedManifestCells, 1);
    EXPECT_EQ (dry.prunedOrphanFiles,   2);
    EXPECT_EQ (dry.prunedManualAnchors, 1);
    EXPECT_EQ (dry.missingAudioDropped, 1);
    EXPECT_EQ (dry.missingCells,        2);  // missingWav + newCell
    EXPECT_EQ (dry.rearmedWarmups,      1);  // warmupCell re-armed because Spiccato has missing cells
    EXPECT_EQ (dry.keptCells,           1);  // only keptCell
    EXPECT_TRUE (audioDir.getChildFile (obsoleteId + ".wav").existsAsFile());
    EXPECT_TRUE (audioDir.getChildFile ("orphan__n55__v80__c11_127__r0.wav").existsAsFile());

    // Execute prune.
    const auto exec = pruneObsoleteCellsInRunDir (runDir, planned, /*dryRun=*/false);
    EXPECT_EQ (exec.prunedManifestCells, 1);
    EXPECT_EQ (exec.prunedOrphanFiles,   2);
    EXPECT_EQ (exec.prunedManualAnchors, 1);
    EXPECT_EQ (exec.missingCells,        2);
    EXPECT_EQ (exec.rearmedWarmups,      1);
    EXPECT_EQ (exec.keptCells,           1);

    EXPECT_TRUE  (audioDir.getChildFile (keptId + ".wav").existsAsFile());
    EXPECT_TRUE  (featDir .getChildFile (keptId + ".yaml").existsAsFile());
    EXPECT_FALSE (audioDir.getChildFile (obsoleteId + ".wav").existsAsFile());
    EXPECT_FALSE (featDir .getChildFile (obsoleteId + ".yaml").existsAsFile());
    EXPECT_FALSE (audioDir.getChildFile ("orphan__n55__v80__c11_127__r0.wav").existsAsFile());
    EXPECT_FALSE (featDir .getChildFile ("orphan__n55__v80__c11_127__r0.yaml").existsAsFile());

    const auto reloaded = vstdelayest::io::YamlIO::load (manifestFile).as<Manifest>();
    ASSERT_EQ (reloaded.cells.size(), 1u);
    EXPECT_EQ (reloaded.cells[0].cellId, keptId);
}

TEST (BatchPlanSchema, SmartPruningProfileRoundTripAndPlanExpansionBudget)
{
    BatchPlan plan;
    plan.name = "Smart Pruning Plan";
    SamplingProfileConfig csb;
    csb.noteStep          = 3;
    csb.velocities        = { 35, 80, 115 };
    csb.warmupRepetitions = 1;
    csb.smartPruning      = true;
    plan.profiles["csb_smart"] = csb;

    const std::string yaml = batchPlanToYaml (plan);
    EXPECT_NE (yaml.find ("smart_pruning: true"), std::string::npos);
    const auto decoded = batchPlanFromYaml (yaml);
    ASSERT_EQ (decoded.profiles.count ("csb_smart"), 1u);
    EXPECT_TRUE (decoded.profiles.at ("csb_smart").smartPruning);

    LegatoConfig legCfg;
    legCfg.holdFirstMs  = 1000;
    legCfg.holdSecondMs = 1000;
    legCfg.intervals    = { 2, 5, 7 };
    legCfg.directions   = { LegatoDirection::Up, LegatoDirection::Down };

    // 1. Wide 5-octave legato with RR=11 (like CSB Full Ensemble Legato Marcato Overlay):
    //    reps 11 -> 1 (since uniquePerVel >= 80), warmup untouched, step stays 3.
    MeasurementDefaults defaults;
    Articulation wideLeg;
    wideLeg.name                      = "Legato Marcato Overlay";
    wideLeg.type                      = ArticulationType::Legato;
    wideLeg.range                     = PlayableRange { 26, 88, 3 };
    wideLeg.legato                    = legCfg;
    wideLeg.velocitiesOverride        = std::vector<int> { 64, 107 };
    wideLeg.cc1Override               = std::vector<int> { 38, 101 };
    wideLeg.repetitionsOverride       = 11;
    wideLeg.warmupRepetitionsOverride = 1;

    const auto sp1 = vstdelayest::measure::applySmartPruning (wideLeg, defaults);
    EXPECT_TRUE (sp1.modified);
    EXPECT_EQ   (sp1.oldWarmups, 1);
    EXPECT_EQ   (sp1.newWarmups, 0);
    EXPECT_EQ   (sp1.oldReps, 11);
    EXPECT_EQ   (sp1.newReps, 1);
    EXPECT_EQ   (sp1.newStep, 3);
    EXPECT_LE   (sp1.newCells, 800);
    EXPECT_EQ   (wideLeg.warmupRepetitionsOverride, std::optional<int> (0));
    EXPECT_EQ   (wideLeg.adaptiveRepetitions, std::optional<bool> (true));

    // 2. 4-vel x 3-CC1 legato with RR=6 (like CSS Cellos Legato Espressivo):
    //    caps reps 6 -> 1 AND coarsens step 3 -> 4 to fit <= 800 while keeping >= 10 notes.
    Articulation hugeLeg;
    hugeLeg.name                      = "Legato Espressivo";
    hugeLeg.type                      = ArticulationType::Legato;
    hugeLeg.range                     = PlayableRange { 36, 80, 3 };
    hugeLeg.legato                    = legCfg;
    hugeLeg.velocitiesOverride        = std::vector<int> { 5, 37, 82, 114 };
    hugeLeg.cc1Override               = std::vector<int> { 10, 57, 111 };
    hugeLeg.repetitionsOverride       = 6;
    hugeLeg.warmupRepetitionsOverride = 1;

    const auto sp2 = vstdelayest::measure::applySmartPruning (hugeLeg, defaults);
    EXPECT_TRUE (sp2.modified);
    EXPECT_EQ   (sp2.newReps, 1);
    EXPECT_GT   (sp2.newStep, 3);
    EXPECT_LE   (sp2.newCells, 800);
    EXPECT_GE   ((hugeLeg.range.high - hugeLeg.range.low) / hugeLeg.range.step + 1, 10);
    EXPECT_EQ   (hugeLeg.warmupRepetitionsOverride, std::optional<int> (0));

    // 3. Narrow short articulation with RR=4 stays at reps=4 and step=3.
    Articulation narrowShort;
    narrowShort.name                = "Spiccato";
    narrowShort.type                = ArticulationType::Short;
    narrowShort.range               = PlayableRange { 48, 72, 3 };
    narrowShort.velocitiesOverride  = std::vector<int> { 40, 80, 110 };
    narrowShort.repetitionsOverride = 4;

    const auto sp3 = vstdelayest::measure::applySmartPruning (narrowShort, defaults);
    EXPECT_EQ (sp3.newReps, 4);
    EXPECT_EQ (sp3.newStep, 3);
}

}  // namespace
