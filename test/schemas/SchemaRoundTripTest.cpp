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
// Round-trip coverage for all schemas.
//
// Pattern: construct an instance in code, encode to a YAML::Node, dump to
// a string, parse the string back, decode to a fresh instance, and assert
// the two instances compare equal.  Exercising the YAML::Dump → YAML::Load
// hop catches any encoder that emits something the parser then rejects.

#include <gtest/gtest.h>

#include <audio_plugin/schemas/Plugin.h>
#include <audio_plugin/schemas/Patch.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/schemas/InstrumentSummary.h>
#include <audio_plugin/schemas/Manifest.h>
#include <audio_plugin/schemas/Project.h>

namespace
{

template <typename T>
T roundTrip (const T& original)
{
    YAML::Node     node    = YAML::convert<T>::encode (original);
    const std::string text = YAML::Dump (node);
    YAML::Node     parsed  = YAML::Load (text);
    return parsed.as<T>();
}

}  // namespace

// ── Plugin ───────────────────────────────────────────────────────────────────

TEST (PluginSchema, RoundTrip)
{
    using namespace vstdelayest::schemas;
    Plugin p;
    p.name = "spitfire-bbcso";
    p.path = "/Library/Audio/Plug-Ins/VST3/BBC Symphony Orchestra.vst3";
    p.host = HostSettings { 48000, 64 };

    EXPECT_EQ (roundTrip (p), p);
}

TEST (PluginSchema, DefaultsRoundTrip)
{
    using namespace vstdelayest::schemas;
    Plugin p;  // all defaults; name / path empty
    EXPECT_EQ (roundTrip (p), p);
}

// ── Patch ────────────────────────────────────────────────────────────────────

TEST (PatchSchema, RoundTripWithNotes)
{
    using namespace vstdelayest::schemas;
    Patch patch;
    patch.plugin        = "../plugins/spitfire-bbcso.yaml";
    patch.name          = "bbcso-violins-1";
    patch.capturedAt    = "2026-05-10T14:23:11Z";
    patch.pluginVersion = "1.5.2";
    patch.stateBlob     = "state/bbcso-violins-1.bin";
    patch.micMix        = "close + tree, no ambient";
    patch.userComment   = "Violin 1, Spiccato + Long + Legato keyswitches enabled.";

    EXPECT_EQ (roundTrip (patch), patch);
}

// ── Articulation ─────────────────────────────────────────────────────────────

TEST (ArticulationSchema, FullLegatoWithRecommendations)
{
    using namespace vstdelayest::schemas;

    Articulation art;
    art.patch = "../patches/bbcso-violins-1.yaml";
    art.name  = "bbcso-v1-legato";
    art.type  = ArticulationType::Legato;

    art.prefix.events = {
        CcEvent            { 1, 1, 64,        "" },
        NoteEvent          { 1, 24, 100, 50,  "" },
        ProgramChangeEvent { 1, 7,            "" }
    };
    art.prefix.settleMs = 250;

    art.resetCcs = { ResetCc { 64, 0, "" }, ResetCc { 11, 127, "" } };

    art.range = PlayableRange { 55, 96, 3 };
    art.legato = LegatoConfig { 1000, { 1, 4, 7, 12 },
                                { LegatoDirection::Up, LegatoDirection::Down } };

    art.recommendedTrackDelayMs = -38;
    art.recommendedTrackDelayMsByVelocity = { { 40, -52 }, { 80, -38 }, { 110, -24 } };
    art.chosenTrackDelayMs = -34;

    EXPECT_EQ (roundTrip (art), art);
}

TEST (ArticulationSchema, MinimalSustain)
{
    using namespace vstdelayest::schemas;
    Articulation art;
    art.name = "sustain";
    art.type = ArticulationType::Sustain;
    EXPECT_EQ (roundTrip (art), art);
}

TEST (ArticulationSchema, FromPrefixTypePreserved)
{
    using namespace vstdelayest::schemas;
    Articulation art;
    art.name = "auto";
    art.type = ArticulationType::FromPrefix;
    EXPECT_EQ (roundTrip (art).type, ArticulationType::FromPrefix);
}

TEST (ArticulationSchema, RoundRobinReportRoundTrip)
{
    using namespace vstdelayest::schemas;
    Articulation art;
    art.name = "sustain";
    art.type = ArticulationType::Sustain;
    RoundRobinReport rr;
    rr.count               = 4;
    rr.ordering            = "cyclic";
    rr.hitsProbed          = 7;
    rr.strikes             = 3;
    rr.hitMaxWithoutStrike = false;
    rr.lastProbedAt        = "2026-05-14T22:00:00Z";
    art.roundRobin = rr;
    const auto reloaded = roundTrip (art);
    ASSERT_TRUE (reloaded.roundRobin.has_value());
    EXPECT_EQ (*reloaded.roundRobin, rr);
}

TEST (ArticulationSchema, RoundRobinTransitionRoundTrip)
{
    using namespace vstdelayest::schemas;
    Articulation art;
    art.name = "Perf Legato";
    art.type = ArticulationType::Legato;

    RoundRobinReport atk;
    atk.count      = 6;
    atk.ordering   = "cyclic";
    atk.hitsProbed = 10;
    atk.strikes    = 4;
    art.roundRobin = atk;

    RoundRobinReport tr;
    tr.count      = 1;
    tr.ordering   = "cyclic";
    tr.hitsProbed = 4;
    tr.strikes    = 3;
    art.roundRobinTransition = tr;

    const auto node = YAML::convert<Articulation>::encode (art);
    ASSERT_TRUE (node["round_robin_transition"]);
    EXPECT_EQ (node["round_robin_transition"]["count"].as<int>(), 1);
    const auto decoded = roundTrip (art);
    EXPECT_EQ (decoded.roundRobinTransition, art.roundRobinTransition);
}

TEST (ArticulationSchema, LegatoOnsetConfigRoundTripsBalanceThreshold)
{
    using namespace vstdelayest::schemas;
    Articulation art;
    art.name = "legato-balance";
    art.type = ArticulationType::Legato;

    LegatoOnsetConfig lo;
    lo.kind                    = "harmonic_energy_balance";
    lo.pitchConfidence         = 0.75f;
    lo.arrivalCentsTolerance   = 15.0f;
    lo.arrivalSustainMs        = 35;
    lo.departureCentsTolerance = 25.0f;
    lo.slopeDtPeakFraction     = 0.4f;
    lo.spectralFftSize         = 4096;
    lo.spectralHopSize         = 512;
    lo.numHarmonics            = 7;
    lo.bandwidthCents          = 40.0f;
    lo.fluxDtPeakFraction      = 0.25f;
    lo.balanceThreshold        = 0.65f;
    art.legatoOnset            = lo;

    const auto node = YAML::convert<Articulation>::encode (art);
    ASSERT_TRUE (node["legato_onset"]["balance_threshold"].IsDefined());
    EXPECT_FLOAT_EQ (node["legato_onset"]["balance_threshold"].as<float>(), 0.65f);

    const auto reloaded = roundTrip (art);
    ASSERT_TRUE (reloaded.legatoOnset.has_value());
    EXPECT_EQ (*reloaded.legatoOnset, lo);

    // Older YAML without balance_threshold defaults cleanly to 0.5f.
    YAML::Node legacy = YAML::Load ("kind: harmonic_energy_balance\nnum_harmonics: 6\n");
    const auto decoded = legacy.as<LegatoOnsetConfig>();
    EXPECT_EQ (decoded.numHarmonics, 6);
    EXPECT_FLOAT_EQ (decoded.balanceThreshold, 0.5f);
}

TEST (ArticulationSchema, CcRampRoundTripsAndIsOmittedWhenAbsent)
{
    using namespace vstdelayest::schemas;

    // Absent ccRamp -> cc_ramp key must not be emitted (100% backward compatible).
    Articulation plain;
    plain.name = "sustain-static";
    plain.type = ArticulationType::Sustain;
    const auto plainNode = YAML::convert<Articulation>::encode (plain);
    EXPECT_FALSE (plainNode["cc_ramp"]);
    EXPECT_FALSE (roundTrip (plain).ccRamp.has_value());

    // Present ccRamp -> round-trips all fields cleanly.
    Articulation swell = plain;
    swell.name = "sustain-hairpin";
    CcRampConfig ramp;
    ramp.ccNumber   = 11;
    ramp.startValue = 15;
    ramp.peakValue  = 120;
    ramp.rampUpMs   = 1200;
    ramp.rampDownMs = 800;
    swell.ccRamp    = ramp;

    const auto swellNode = YAML::convert<Articulation>::encode (swell);
    ASSERT_TRUE (swellNode["cc_ramp"]);
    EXPECT_EQ (swellNode["cc_ramp"]["cc_number"].as<int>(), 11);
    EXPECT_EQ (swellNode["cc_ramp"]["start_value"].as<int>(), 15);
    EXPECT_EQ (swellNode["cc_ramp"]["peak_value"].as<int>(), 120);
    EXPECT_EQ (swellNode["cc_ramp"]["ramp_up_ms"].as<int>(), 1200);
    EXPECT_EQ (swellNode["cc_ramp"]["ramp_down_ms"].as<int>(), 800);

    const auto reloaded = roundTrip (swell);
    ASSERT_TRUE (reloaded.ccRamp.has_value());
    EXPECT_EQ (*reloaded.ccRamp, ramp);
}

// ── Manifest ─────────────────────────────────────────────────────────────────

TEST (ManifestSchema, RoundTripWithCells)
{
    using namespace vstdelayest::schemas;
    Manifest m;
    m.startedAt     = "2026-05-10T17:30:00Z";
    m.finishedAt    = "2026-05-10T17:42:11Z";
    m.sampleRate    = 48000;
    m.blockSize     = 64;
    m.pdcSamples    = 128;
    m.pluginName    = "BBC Symphony Orchestra";
    m.pluginVersion = "1.5.2";
    m.pluginPath    = "/Library/Audio/Plug-Ins/VST3/BBC Symphony Orchestra.vst3";

    m.cells = {
        ManifestCell { "sus__n60__v80__r0", "audio/sus_n60_v80_r0.wav",
                       "features/sus_n60_v80_r0.csv", CellStatus::Done, "" },
        ManifestCell { "sus__n60__v80__r1", "audio/sus_n60_v80_r1.wav",
                       "features/sus_n60_v80_r1.csv", CellStatus::Failed,
                       "render_fault" },
        ManifestCell { "sus__n60__v80__r2", "", "", CellStatus::Pruned,
                       "adaptive_repetitions" }
    };
    EXPECT_EQ (cellStatusFromString ("pruned"), CellStatus::Pruned);
    EXPECT_STREQ (toString (CellStatus::Pruned), "pruned");
    EXPECT_EQ (roundTrip (m), m);
}

// ── Project ──────────────────────────────────────────────────────────────────

TEST (ProjectSchema, RoundTripWithLastRun)
{
    using namespace vstdelayest::schemas;
    Project p;
    p.name          = "vital-default";
    p.createdAt     = "2026-05-10T15:30:00Z";
    p.pluginYaml    = "plugin.yaml";
    p.patchYaml     = "patch.yaml";
    p.articulations = { "articulations/sustain.yaml", "articulations/legato.yaml" };
    p.measurementDefaults.velocities        = { 60, 90, 120 };
    p.measurementDefaults.repetitions       = 8;
    p.measurementDefaults.warmupRepetitions = 2;
    p.measureSelection = { "sustain" };
    p.lastRunDir    = "runs/2026-05-10T17-30";
    p.lastReport    = "reports/2026-05-10.html";
    p.notes         = "Initial sweep.";
    EXPECT_EQ (roundTrip (p), p);
}

TEST (ProjectSchema, EmptyOptionalFieldsOmitted)
{
    using namespace vstdelayest::schemas;
    Project p;
    p.name       = "fresh";
    p.pluginYaml = "plugin.yaml";

    YAML::Node n = YAML::convert<Project>::encode (p);
    EXPECT_FALSE (n["last_run_dir"]);
    EXPECT_FALSE (n["last_report"]);
    EXPECT_FALSE (n["patch_yaml"]);

    EXPECT_EQ (roundTrip (p), p);
}

// ── InstrumentSummary (WP A fields) ──────────────────────────────────────────

TEST (InstrumentSummarySchema, RoundTripWithWpAFields)
{
    using namespace vstdelayest::schemas;
    InstrumentSummary sum;
    sum.id         = "sinph_vln1";
    sum.library    = "Sinphonica";
    sum.instrument = "Violins I - Main";
    sum.status     = BatchItemStatus::Done;

    ArticulationSummary leg;
    leg.name                           = "Perf. Legato";
    leg.type                           = ArticulationType::Legato;
    leg.typeLabel                      = "Legato Transition";
    leg.detector                       = "targeted_spectral_flux";
    leg.medianMs                       = 68.0;
    leg.recommendedTrackDelayMs        = -68;
    leg.ciLowMs                        = 63.0;
    leg.ciHighMs                       = 73.0;
    leg.iqrMs                          = 20.0;
    leg.velocityTiered                 = true;
    leg.withinVelocityIqrMs            = 35.0;
    leg.pooledMedianMs                 = 121.0;
    leg.pooledTrackDelayMs             = -121;
    leg.headlineBasis                  = "velocity_zone";
    leg.headlineZoneMin                = 40;
    leg.headlineZoneMax                = 127;
    leg.uniqueN                        = 216;
    leg.repetitionGroups               = 216;
    leg.identicalRepetitionGroups      = 216;
    leg.stratification                 = "velocity \xc3\x97 interval";
    leg.pooledOutlierCountForReference = 15;
    leg.nValid                         = 864;
    leg.nTotal                         = 864;

    VelocityLayerSummary vl1;
    vl1.velocity = 2; vl1.minVelocity = 1; vl1.maxVelocity = 4;
    vl1.recommendedTrackDelayMs = -439; vl1.medianMs = 439.0;
    vl1.ciLowMs = 399.0; vl1.ciHighMs = 484.0; vl1.iqrMs = 90.0; vl1.nValid = 54;
    vl1.distinctness = "distinct"; vl1.isPrimary = false;
    VelocityLayerSummary vl2;
    vl2.velocity = 83; vl2.minVelocity = 40; vl2.maxVelocity = 127;
    vl2.recommendedTrackDelayMs = -68; vl2.medianMs = 68.0;
    vl2.ciLowMs = 63.0; vl2.ciHighMs = 73.0; vl2.iqrMs = 20.0; vl2.nValid = 54;
    vl2.distinctness = "none"; vl2.isPrimary = true;
    leg.velocityLayers = { vl1, vl2 };

    SuggestionSummary sg1;
    sg1.id             = "reduce_repetitions";
    sg1.severity       = "suggest";
    sg1.confidence     = "high";
    sg1.autoApplicable = true;
    sg1.title          = "Repetitions are identical \xe2\x80\x94 use 1 repetition";
    sg1.detail         = "All 216 repetition groups produced identical onsets.";
    sg1.evidence       = { { "groups", "216" }, { "identical_groups", "216" }, { "repetitions", "4" } };
    sg1.action         = { { "set.repetitions", "1" } };

    SuggestionSummary sg2;
    sg2.id             = "review_cells";
    sg2.severity       = "info";
    sg2.confidence     = "medium";
    sg2.autoApplicable = false;
    sg2.title          = "Review these 2 cells";
    sg2.detail         = "Detectors disagree.";
    sg2.cells          = { "perflegato__n95from97_down__v12__c1_20__c11_127__r0",
                           "perflegato__n55from57_down__v83__c1_80__c11_127__r0" };
    leg.suggestions = { sg1, sg2 };

    AdaptiveRepetitionsSummary ar;
    ar.decision             = "reduced";
    ar.pilotBursts          = 8;
    ar.pilotIdentical       = 8;
    ar.spotChecks           = 20;
    ar.spotCheckFailures    = 0;
    ar.prunedCells          = 624;
    ar.attackSpreadMedianMs = 5.6;
    leg.adaptiveRepetitions = ar;

    sum.articulations.push_back (leg);

    const auto yaml = instrumentSummaryToYaml (sum);
    EXPECT_NE (yaml.find ("headline_basis: velocity_zone"), std::string::npos);
    EXPECT_NE (yaml.find ("headline_zone: [40, 127]"), std::string::npos);
    EXPECT_NE (yaml.find ("unique_n: 216"), std::string::npos);
    EXPECT_NE (yaml.find ("distinctness: distinct"), std::string::npos);
    EXPECT_NE (yaml.find ("primary: true"), std::string::npos);
    EXPECT_NE (yaml.find ("id: reduce_repetitions"), std::string::npos);
    EXPECT_NE (yaml.find ("auto_applicable: true"), std::string::npos);
    EXPECT_NE (yaml.find ("id: review_cells"), std::string::npos);
    EXPECT_NE (yaml.find ("adaptive_repetitions:"), std::string::npos);
    EXPECT_NE (yaml.find ("decision: reduced"), std::string::npos);
    EXPECT_NE (yaml.find ("pruned_cells: 624"), std::string::npos);

    const auto decoded = instrumentSummaryFromYaml (yaml);
    EXPECT_EQ (decoded, sum);
}
