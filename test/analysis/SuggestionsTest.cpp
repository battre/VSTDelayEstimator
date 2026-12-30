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
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "analysis/Aggregate.h"
#include "analysis/Recommend.h"
#include "analysis/Suggestions.h"
#include "measure/VelocityZoneProber.h"
#include "schemas/Articulation.h"

namespace
{

using namespace vstdelayest::analysis;
using namespace vstdelayest::measure;
using namespace vstdelayest::schemas;

const Suggestion* findById (const std::vector<Suggestion>& list, const std::string& id)
{
    for (const auto& s : list)
        if (s.id == id)
            return &s;
    return nullptr;
}

int countById (const std::vector<Suggestion>& list, const std::string& id)
{
    int c = 0;
    for (const auto& s : list)
        if (s.id == id)
            ++c;
    return c;
}

std::vector<ArticulationSample> makeNormalZoneSamples (int vel, int n, double mean, double sd,
                                                       uint32_t seed, int interval = 2)
{
    std::mt19937 rng (seed);
    std::normal_distribution<double> dist (mean, sd);
    std::vector<ArticulationSample> out;
    out.reserve (static_cast<std::size_t> (n));
    for (int i = 0; i < n; ++i)
    {
        const int note = 55 + (i % 18);
        ArticulationSample s;
        s.velocity      = vel;
        s.ms            = std::max (5.0, dist (rng));
        s.midiNote      = note;
        s.startMidiNote = note - interval;
        s.cc1           = 80;
        s.cc11          = 127;
        s.repetition    = 0;
        s.cellId        = "leg__n" + std::to_string (note) + "from"
                        + std::to_string (note - interval) + "_up__v"
                        + std::to_string (vel) + "__r0";
        out.push_back (s);
    }
    return out;
}

// ── S1: reduce_repetitions ───────────────────────────────────────────────────

TEST (Suggestions, S1ReduceRepetitionsPositiveAndNegative)
{
    Articulation art;
    art.name                = "Perf Legato";
    art.type                = ArticulationType::Legato;
    art.repetitionsOverride = 4;

    // 20 groups x 4 identical repetitions -> emitted, High, auto-applicable
    std::vector<ArticulationSample> samples;
    for (int g = 0; g < 20; ++g)
    {
        const double val = 60.0 + (g % 5) * 4.0;
        for (int r = 0; r < 4; ++r)
        {
            ArticulationSample s;
            s.velocity      = 83;
            s.ms            = val;
            s.midiNote      = 60 + g;
            s.startMidiNote = 58 + g;
            s.cc1           = 80;
            s.cc11          = 127;
            s.repetition    = r;
            s.cellId        = "leg__n" + std::to_string (60 + g) + "from"
                            + std::to_string (58 + g) + "_up__v83__r" + std::to_string (r);
            samples.push_back (s);
        }
    }

    auto agg = aggregateArticulationSamples (samples);
    auto rec = computeRecommendation (agg, {}, art.type, "targeted_spectral_flux");

    SuggestionInput in;
    in.art                     = &art;
    in.isLegatoAttackRow       = false;
    in.activeDetector          = "targeted_spectral_flux";
    in.samples                 = &samples;
    in.agg                     = &agg;
    in.rec                     = &rec;
    in.attackRowIdenticalShare = 0.0;

    auto res = computeSuggestions (in);
    const auto* s1 = findById (res, "reduce_repetitions");
    ASSERT_NE (s1, nullptr);
    EXPECT_EQ (s1->severity, SuggestionSeverity::Suggest);
    EXPECT_EQ (s1->confidence, SuggestionConfidence::High);
    EXPECT_TRUE (s1->autoApplicable);
    EXPECT_EQ (s1->action.at ("set.repetitions"), "1");
    EXPECT_EQ (s1->evidence.at ("renders_saved_per_run"), "60");
    EXPECT_NE (s1->detail.find ("Note-1 attacks do round-robin"), std::string::npos);

    // Legato attack row: never emits S1
    in.isLegatoAttackRow = true;
    EXPECT_EQ (findById (computeSuggestions (in), "reduce_repetitions"), nullptr);
    in.isLegatoAttackRow = false;

    // Suppressed when WP C already reduced repetitions
    in.adaptiveRepetitionsReduced = true;
    EXPECT_EQ (findById (computeSuggestions (in), "reduce_repetitions"), nullptr);
    in.adaptiveRepetitionsReduced = false;

    // Effective repetitions == 1 -> no S1
    art.repetitionsOverride = 1;
    EXPECT_EQ (findById (computeSuggestions (in), "reduce_repetitions"), nullptr);
    art.repetitionsOverride = 4;

    // 19/20 identical -> Medium, NOT auto-applicable
    samples[1].ms += 10.0;  // break group 0
    agg = aggregateArticulationSamples (samples);
    rec = computeRecommendation (agg, {}, art.type, "targeted_spectral_flux");
    res = computeSuggestions (in);
    s1  = findById (res, "reduce_repetitions");
    ASSERT_NE (s1, nullptr);
    EXPECT_EQ (s1->confidence, SuggestionConfidence::Medium);
    EXPECT_FALSE (s1->autoApplicable);
}

// ── S2 & S3: distinct / differing velocity zones ─────────────────────────────

TEST (Suggestions, S2AndS3VelocityZoneClassification)
{
    Articulation art;
    art.name = "Perf Legato";
    art.type = ArticulationType::Legato;

    std::vector<ArticulationSample> samples;
    auto append = [&] (const std::vector<ArticulationSample>& v)
    {
        samples.insert (samples.end(), v.begin(), v.end());
    };
    append (makeNormalZoneSamples (2,  54, 439.0, 88.0, 101));
    append (makeNormalZoneSamples (12, 54, 130.0, 67.0, 102));
    append (makeNormalZoneSamples (29, 54,  79.0, 38.0, 103));
    append (makeNormalZoneSamples (83, 54,  68.0, 20.0, 104));

    const std::vector<VelocityZoneBound> bounds {
        {  1,   4 },
        {  5,  19 },
        { 20,  39 },
        { 40, 127 }
    };
    const auto agg = aggregateArticulationSamples (samples, 10.0, bounds);
    const auto rec = computeRecommendation (agg, {}, art.type, "targeted_spectral_flux");

    SuggestionInput in;
    in.art            = &art;
    in.activeDetector = "targeted_spectral_flux";
    in.samples        = &samples;
    in.agg            = &agg;
    in.rec            = &rec;

    const auto res = computeSuggestions (in);
    EXPECT_EQ (countById (res, "distinct_velocity_zone"), 1);
    EXPECT_EQ (countById (res, "differing_velocity_zone"), 1);

    const auto* s2 = findById (res, "distinct_velocity_zone");
    ASSERT_NE (s2, nullptr);
    EXPECT_EQ (s2->severity, SuggestionSeverity::Warn);
    EXPECT_EQ (s2->confidence, SuggestionConfidence::High);
    EXPECT_FALSE (s2->autoApplicable);
    EXPECT_EQ (s2->evidence.at ("zone"), "1\xe2\x80\x93" "4");

    const auto* s3 = findById (res, "differing_velocity_zone");
    ASSERT_NE (s3, nullptr);
    EXPECT_EQ (s3->severity, SuggestionSeverity::Info);
    EXPECT_EQ (s3->confidence, SuggestionConfidence::Medium);
    EXPECT_EQ (s3->evidence.at ("zone"), "5\xe2\x80\x93" "19");

    // Ordering: Warn (S2) must appear before Info (S3)
    EXPECT_LT (s2 - res.data(), s3 - res.data());
}

// ── S4: consider_detector (positive & negative) ──────────────────────────────

TEST (Suggestions, S4ConsiderDetectorPositiveAndNegative)
{
    Articulation art;
    art.name = "Perf Legato";
    art.type = ArticulationType::Legato;

    // 40 cells across 4 (vel, interval, dir) strata (10 each).
    // Active (targeted_spectral_flux): raw MAD ~ 21 ms, median ~ 68 ms.
    // Candidate (pitch_departure): raw MAD ~ 13 ms (ratio 0.62 <= 0.7), median ~ 52 ms.
    static constexpr double kOffsetsActive[10] = { -35, -26, -22, -20, -10, 10, 20, 22, 26, 35 };
    static constexpr double kOffsetsCand[10]   = { -20, -16, -14, -12,  -6,  6, 12, 14, 16, 20 };

    std::vector<ArticulationSample> samples;
    int idx = 0;
    for (const int interval : { 2, -2, 5, -5 })
    {
        for (int k = 0; k < 10; ++k)
        {
            const int startNote = 60 + k;
            const int note      = startNote + interval;
            ArticulationSample s;
            s.velocity                  = 83;
            s.midiNote                  = note;
            s.startMidiNote             = startNote;
            s.cc1                       = 80;
            s.cc11                      = 127;
            s.repetition                = 0;
            s.postAttackPitchConfidence = 0.98;
            s.ms                        = 68.0 + kOffsetsActive[k];
            s.detectorMs["targeted_spectral_flux"] = s.ms;
            s.detectorMs["pitch_departure"]        = 52.0 + kOffsetsCand[k];
            s.cellId = "leg__c" + std::to_string (idx++);
            samples.push_back (s);
        }
    }

    const auto agg = aggregateArticulationSamples (samples);
    const auto rec = computeRecommendation (agg, {}, art.type, "targeted_spectral_flux");

    SuggestionInput in;
    in.art                   = &art;
    in.activeDetector        = "targeted_spectral_flux";
    in.samples               = &samples;
    in.agg                   = &agg;
    in.rec                   = &rec;
    in.medianPitchConfidence = 0.98;

    const auto res = computeSuggestions (in);
    const auto* s4 = findById (res, "consider_detector");
    ASSERT_NE (s4, nullptr);
    EXPECT_EQ (s4->severity, SuggestionSeverity::Suggest);
    EXPECT_EQ (s4->confidence, SuggestionConfidence::Low);
    EXPECT_FALSE (s4->autoApplicable);
    EXPECT_EQ (s4->evidence.at ("candidate"), "pitch_departure");
    EXPECT_EQ (s4->action.at ("set.legato_onset.kind"), "pitch_departure");
    EXPECT_EQ (std::stoi (s4->evidence.at ("headline_change_ms")), 16);

    // Negative 1: Low YIN confidence (0.7) blocks pitch candidate
    in.medianPitchConfidence = 0.70;
    EXPECT_EQ (findById (computeSuggestions (in), "consider_detector"), nullptr);

    // Negative 2: Consistency ratio 0.8 (> 0.7) -> not emitted
    in.medianPitchConfidence = 0.98;
    for (auto& s : samples)
    {
        const double activeDev = s.ms - 68.0;
        s.detectorMs["pitch_departure"] = 52.0 + 0.80 * activeDev;
    }
    EXPECT_EQ (findById (computeSuggestions (in), "consider_detector"), nullptr);
}

// ── S5: review_cells (constant offset ignored; cell-specific deviation listed) ─

TEST (Suggestions, S5OffsetIgnoredAndDeviationListed)
{
    Articulation art;
    art.name = "Perf Legato";
    art.type = ArticulationType::Legato;

    std::vector<ArticulationSample> samples;
    for (int i = 0; i < 16; ++i)
    {
        ArticulationSample s;
        s.velocity      = 83;
        s.midiNote      = 60 + i;
        s.startMidiNote = 58 + i;
        s.cc1           = 80;
        s.cc11          = 127;
        s.repetition    = 0;
        s.ms            = 180.0 + (i % 3) * 2.0;
        s.detectorMs["targeted_spectral_flux"] = s.ms;
        s.detectorMs["pitch_departure"]        = s.ms - 100.0;  // exact constant +100 ms offset
        s.cellId = "leg__n" + std::to_string (60 + i) + "from"
                 + std::to_string (58 + i) + "_up__v83__r0";
        samples.push_back (s);
    }

    auto agg = aggregateArticulationSamples (samples);
    auto rec = computeRecommendation (agg, {}, art.type, "targeted_spectral_flux");

    SuggestionInput in;
    in.art            = &art;
    in.activeDetector = "targeted_spectral_flux";
    in.samples        = &samples;
    in.agg            = &agg;
    in.rec            = &rec;

    // Constant +100 ms offset and no outliers -> no review cells
    EXPECT_EQ (findById (computeSuggestions (in), "review_cells"), nullptr);

    // Add a cell-specific +80 ms disagreement on cell 5 (keep active ms close to median so it's not an outlier)
    samples[5].detectorMs["pitch_departure"] -= 80.0;
    const auto res = computeSuggestions (in);
    const auto* s5 = findById (res, "review_cells");
    ASSERT_NE (s5, nullptr);
    ASSERT_EQ (s5->cellIds.size(), 1u);
    EXPECT_EQ (s5->cellIds[0], samples[5].cellId);
    const auto evIt = s5->evidence.find (samples[5].cellId);
    ASSERT_NE (evIt, s5->evidence.end());
    EXPECT_NE (evIt->second.find ("active: "), std::string::npos);
    EXPECT_NE (evIt->second.find ("pitch_departure: "), std::string::npos);
    EXPECT_NE (evIt->second.find ("similar cells median: "), std::string::npos);
}

// ── S6: velocity_probe_mismatch ──────────────────────────────────────────────

TEST (Suggestions, S6VelocityProbeMismatch)
{
    Articulation art;
    art.name = "Perf Legato";
    art.type = ArticulationType::Legato;

    // Two zones: v29 ~ 89 ms (MADn ~ 40 -> 3*40 = 120), v83 ~ 68 ms (MADn ~ 15 -> max(50, 45) = 50)
    std::vector<ArticulationSample> samples;
    auto a = makeNormalZoneSamples (29, 30, 89.0, 40.0, 201);
    auto b = makeNormalZoneSamples (83, 30, 68.0, 15.0, 202);
    samples.insert (samples.end(), a.begin(), a.end());
    samples.insert (samples.end(), b.begin(), b.end());

    VelocityZoneProfile probe;
    probe.articulationKey  = "perf_legato";
    probe.articulationName = "Perf Legato";
    probe.startNote        = 60;
    probe.probeNote        = 62;
    probe.zones = {
        { 20,  39, 47.0, 3 },  // |89 - 47| = 42 <= max(50, 3*40) -> NOT mismatch
        { 40, 127,  4.0, 5 },  // |68 - 4|  = 64 >  max(50, 3*15) -> MISMATCH
    };

    const std::vector<VelocityZoneBound> bounds { { 20, 39 }, { 40, 127 } };
    const auto agg = aggregateArticulationSamples (samples, 10.0, bounds);
    const auto rec = computeRecommendation (agg, {}, art.type, "targeted_spectral_flux");

    SuggestionInput in;
    in.art            = &art;
    in.activeDetector = "targeted_spectral_flux";
    in.samples        = &samples;
    in.agg            = &agg;
    in.rec            = &rec;
    in.velocityProbe  = &probe;

    const auto res = computeSuggestions (in);
    const auto* s6 = findById (res, "velocity_probe_mismatch");
    ASSERT_NE (s6, nullptr);
    EXPECT_EQ (s6->severity, SuggestionSeverity::Info);
    EXPECT_EQ (s6->evidence.at ("zone"), "40\xe2\x80\x93" "127");

    // When both probe zones match within threshold -> no S6
    probe.zones[1].medianDelayMs = 62.0;
    EXPECT_EQ (findById (computeSuggestions (in), "velocity_probe_mismatch"), nullptr);
}

// ── S7: interval_scaling ─────────────────────────────────────────────────────

TEST (Suggestions, S7IntervalScaling)
{
    Articulation art;
    art.name = "Perf Legato";
    art.type = ArticulationType::Legato;

    // v2: 2 st ~ 396 ms, 7 st ~ 521 ms (spread 125 > max(40, 2*55) = 110) -> emitted
    // v29: 2 st ~ 63 ms, 7 st ~ 100 ms (spread 37 < max(40, 2*24) = 48) -> NOT emitted
    std::vector<ArticulationSample> samples;
    auto pushStratum = [&] (int vel, int interval, double center, double halfSpan)
    {
        for (int i = 0; i < 10; ++i)
        {
            const double frac = (static_cast<double> (i) - 4.5) / 4.5;  // [-1, 1]
            ArticulationSample s;
            s.velocity      = vel;
            s.midiNote      = 60 + interval + i;
            s.startMidiNote = 60 + i;
            s.cc1           = 80;
            s.cc11          = 127;
            s.repetition    = 0;
            s.ms            = center + frac * halfSpan;
            s.cellId        = "leg__v" + std::to_string (vel) + "_i"
                            + std::to_string (interval) + "_" + std::to_string (i);
            samples.push_back (s);
        }
    };

    pushStratum (2,  2, 396.0, 50.0);
    pushStratum (2,  7, 521.0, 50.0);
    pushStratum (29, 2,  63.0, 28.0);
    pushStratum (29, 7, 100.0, 28.0);

    const auto agg = aggregateArticulationSamples (samples);
    const auto rec = computeRecommendation (agg, {}, art.type, "targeted_spectral_flux");

    SuggestionInput in;
    in.art            = &art;
    in.activeDetector = "targeted_spectral_flux";
    in.samples        = &samples;
    in.agg            = &agg;
    in.rec            = &rec;

    const auto res = computeSuggestions (in);
    EXPECT_EQ (countById (res, "interval_scaling"), 1);
    const auto* s7 = findById (res, "interval_scaling");
    ASSERT_NE (s7, nullptr);
    EXPECT_EQ (s7->evidence.at ("velocity"), "2");
    EXPECT_NE (s7->title.find ("v2"), std::string::npos);
    EXPECT_EQ (s7->severity, SuggestionSeverity::Warn);
}

// ── S8: bimodal_distribution ─────────────────────────────────────────────────

TEST (Suggestions, S8BimodalDistributionWarnsOnTwoClustersAndIgnoresUnimodal)
{
    Articulation art;
    art.name = "Test Sustain";
    art.type = ArticulationType::Sustain;

    auto mk = [] (const std::string& id, int note, double msVal)
    {
        ArticulationSample s;
        s.cellId     = id;
        s.midiNote   = note;
        s.velocity   = 80;
        s.cc1        = 80;
        s.cc11       = 127;
        s.repetition = 0;
        s.ms         = msVal;
        return s;
    };

    // 1. Clear bimodal split: 10 cells around ~20 ms, 14 cells around ~115 ms.
    std::vector<ArticulationSample> bimodal;
    for (int i = 0; i < 10; ++i)
        bimodal.push_back (mk ("c_lo_" + std::to_string (i), 48 + i,
                               18.0 + static_cast<double> (i % 5)));
    for (int i = 0; i < 14; ++i)
        bimodal.push_back (mk ("c_hi_" + std::to_string (i), 60 + i,
                               112.0 + static_cast<double> (i % 6)));

    const auto aggBi = aggregateArticulationSamples (bimodal);
    const auto recBi = computeRecommendation (aggBi, {}, art.type, "early_peak_threshold");
    SuggestionInput inBi;
    inBi.art            = &art;
    inBi.activeDetector = "early_peak_threshold";
    inBi.samples        = &bimodal;
    inBi.agg            = &aggBi;
    inBi.rec            = &recBi;

    const auto resBi = computeSuggestions (inBi);
    const auto* s8   = findById (resBi, "bimodal_distribution");
    ASSERT_NE (s8, nullptr);
    EXPECT_EQ (s8->severity, SuggestionSeverity::Warn);
    EXPECT_NE (s8->title.find ("20 ms"), std::string::npos);
    EXPECT_NE (s8->title.find ("114 ms"), std::string::npos);

    // 2. Smooth uniform ramp (20..120 ms) is NOT bimodal -> no S8.
    std::vector<ArticulationSample> uniform;
    for (int i = 0; i < 24; ++i)
        uniform.push_back (mk ("u_" + std::to_string (i), 48 + i,
                               20.0 + (100.0 * static_cast<double> (i) / 23.0)));

    const auto aggUni = aggregateArticulationSamples (uniform);
    const auto recUni = computeRecommendation (aggUni, {}, art.type, "early_peak_threshold");
    SuggestionInput inUni;
    inUni.art            = &art;
    inUni.activeDetector = "early_peak_threshold";
    inUni.samples        = &uniform;
    inUni.agg            = &aggUni;
    inUni.rec            = &recUni;

    EXPECT_EQ (findById (computeSuggestions (inUni), "bimodal_distribution"), nullptr);
}

}  // namespace
