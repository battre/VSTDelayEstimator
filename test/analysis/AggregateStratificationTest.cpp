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
#include "measure/Cell.h"

namespace
{

using namespace vstdelayest::analysis;
using namespace vstdelayest::measure;
using namespace vstdelayest::schemas;

std::vector<ArticulationSample> buildSinphonicaLikeSamples()
{
    std::mt19937 rng (42);
    std::vector<ArticulationSample> samples;

    struct VelSpec { int vel; double med2; double med7; double sd; };
    const std::vector<VelSpec> specs = {
        {  2, 396.0, 521.0, 60.0 },
        { 12, 110.0, 150.0, 67.0 },
        { 29,  63.0, 100.0, 35.0 },
        { 83,  68.0,  65.0, 16.0 },
    };

    for (const auto& sp : specs)
    {
        std::normal_distribution<double> d2 (sp.med2, sp.sd);
        std::normal_distribution<double> d7 (sp.med7, sp.sd);
        for (int i = 0; i < 27; ++i)
        {
            const int note = 55 + (i % 9) * 3;
            const int cc1  = (i / 9 == 0) ? 20 : ((i / 9 == 1) ? 64 : 110);
            {
                ArticulationSample s;
                s.velocity       = sp.vel;
                s.midiNote       = note;
                s.startMidiNote  = note - 2;
                s.legatoInterval = 2;
                s.cc1            = cc1;
                s.cc11           = 127;
                s.repetition     = 0;
                s.ms             = std::max (10.0, d2 (rng));
                s.cellId         = "perf__n" + std::to_string (note) + "from" + std::to_string (note - 2)
                                 + "_up__v" + std::to_string (sp.vel) + "__c1_" + std::to_string (cc1) + "__r0";
                samples.push_back (s);
            }
            {
                ArticulationSample s;
                s.velocity       = sp.vel;
                s.midiNote       = note;
                s.startMidiNote  = note - 7;
                s.legatoInterval = 7;
                s.cc1            = cc1;
                s.cc11           = 127;
                s.repetition     = 0;
                s.ms             = std::max (10.0, d7 (rng));
                s.cellId         = "perf__n" + std::to_string (note) + "from" + std::to_string (note - 7)
                                 + "_up__v" + std::to_string (sp.vel) + "__c1_" + std::to_string (cc1) + "__r0";
                samples.push_back (s);
            }
        }
    }
    return samples;
}

TEST (AggregateStratification, DedupCollapsesIdenticalRepetitions)
{
    std::vector<ArticulationSample> repeated;
    std::vector<ArticulationSample> uniqueOnly;
    for (int g = 0; g < 20; ++g)
    {
        const double val = 60.0 + static_cast<double> (g) * 2.0;
        for (int r = 0; r < 4; ++r)
        {
            ArticulationSample s;
            s.velocity   = 80;
            s.midiNote   = 50 + g;
            s.cc1        = 64;
            s.cc11       = 127;
            s.repetition = r;
            s.ms         = val;
            s.cellId     = "art__n" + std::to_string (50 + g) + "__v80__r" + std::to_string (r);
            repeated.push_back (s);
            if (r == 0)
                uniqueOnly.push_back (s);
        }
    }

    const auto aggRep = aggregateArticulationSamples (repeated);
    const auto aggUni = aggregateArticulationSamples (uniqueOnly);

    EXPECT_TRUE (aggRep.repetitionsDeduplicated);
    EXPECT_EQ (aggRep.repetitionGroupCount, 20);
    EXPECT_EQ (aggRep.identicalRepetitionGroups, 20);
    EXPECT_EQ (aggRep.uniqueN, 20);
    EXPECT_EQ (aggRep.totalN, 80);
    EXPECT_NEAR (aggRep.overallCi95LowMs, aggUni.overallCi95LowMs, 1e-6);
    EXPECT_NEAR (aggRep.overallCi95HighMs, aggUni.overallCi95HighMs, 1e-6);
}

TEST (AggregateStratification, DedupNotAppliedBelow90Percent)
{
    std::vector<ArticulationSample> samples;
    for (int g = 0; g < 20; ++g)
    {
        const double base = 60.0 + static_cast<double> (g);
        for (int r = 0; r < 4; ++r)
        {
            ArticulationSample s;
            s.velocity   = 80;
            s.midiNote   = 50 + g;
            s.cc1        = 64;
            s.cc11       = 127;
            s.repetition = r;
            s.ms         = (g < 16) ? base : (base + static_cast<double> (r) * 10.0);
            samples.push_back (s);
        }
    }

    const auto agg = aggregateArticulationSamples (samples);
    EXPECT_FALSE (agg.repetitionsDeduplicated);
    EXPECT_EQ (agg.repetitionGroupCount, 20);
    EXPECT_EQ (agg.identicalRepetitionGroups, 16);
    EXPECT_EQ (agg.uniqueN, 80);
    EXPECT_EQ (agg.totalN, 80);
}

TEST (AggregateStratification, StratifiedOutliersIgnoreOtherZones)
{
    std::mt19937 rng (12345);
    std::normal_distribution<double> a2 (400.0, 20.0);
    std::normal_distribution<double> a7 (520.0, 20.0);
    std::normal_distribution<double> bDist (68.0, 8.0);

    std::vector<ArticulationSample> samples;
    for (int i = 0; i < 30; ++i)
    {
        ArticulationSample s;
        s.velocity = 2; s.midiNote = 60 + (i % 10); s.startMidiNote = s.midiNote.value() - 2;
        s.legatoInterval = 2; s.ms = a2 (rng);
        s.cellId = "a2_" + std::to_string (i);
        samples.push_back (s);
    }
    for (int i = 0; i < 24; ++i)
    {
        ArticulationSample s;
        s.velocity = 2; s.midiNote = 60 + (i % 10); s.startMidiNote = s.midiNote.value() - 7;
        s.legatoInterval = 7; s.ms = a7 (rng);
        s.cellId = "a7_" + std::to_string (i);
        samples.push_back (s);
    }
    for (int i = 0; i < 80; ++i)
    {
        ArticulationSample s;
        s.velocity = 83; s.midiNote = 60 + (i % 10); s.startMidiNote = s.midiNote.value() - 2;
        s.legatoInterval = 2; s.ms = bDist (rng);
        s.cellId = "b_" + std::to_string (i);
        samples.push_back (s);
    }
    // Single genuine detector misfire inside Velocity B
    {
        ArticulationSample outlier;
        outlier.velocity = 83; outlier.midiNote = 65; outlier.startMidiNote = 63;
        outlier.legatoInterval = 2; outlier.ms = 132.0;
        outlier.cellId = "b_misfire";
        samples.push_back (outlier);
    }

    const auto agg = aggregateArticulationSamples (samples);
    EXPECT_GT (agg.pooledOutlierCountForReference, 5);
    EXPECT_EQ (agg.overallOutlierCount, 1);
    ASSERT_EQ (agg.outlierCellIds.size(), 1u);
    EXPECT_EQ (agg.outlierCellIds.front(), "b_misfire");
}

TEST (AggregateStratification, DistinctZoneClassification)
{
    const auto samples = buildSinphonicaLikeSamples();
    const std::vector<VelocityZoneBound> bounds = {
        {  1,   4 },
        {  5,  19 },
        { 20,  39 },
        { 40, 127 },
    };

    const auto agg = aggregateArticulationSamples (samples, 10.0, bounds);
    ASSERT_EQ (agg.zoneComparisons.size(), 4u);
    ASSERT_TRUE (agg.primaryVelocity.has_value());
    EXPECT_EQ (*agg.primaryVelocity, 83);
    EXPECT_TRUE (agg.hasDistinctZone);
    EXPECT_TRUE (agg.hasDifferingZone);

    auto findZone = [&] (int v) -> const VelocityZoneComparison&
    {
        for (const auto& z : agg.zoneComparisons)
            if (z.velocity == v)
                return z;
        ADD_FAILURE() << "Missing zone for v" << v;
        return agg.zoneComparisons.front();
    };

    EXPECT_TRUE (findZone (83).isPrimary);
    EXPECT_EQ (findZone (2).distinctness,  ZoneDistinctness::Distinct);
    EXPECT_EQ (findZone (12).distinctness, ZoneDistinctness::Differs);
    EXPECT_EQ (findZone (29).distinctness, ZoneDistinctness::None);
}

TEST (AggregateStratification, AsymmetricSpreadPortamentoIsDistinct)
{
    // Models Areia Performance Legato: tight primary zone (median ~137 ms,
    // spread ~24 ms) vs wide portamento zone (median ~276 ms, spread ~74 ms).
    // Gap (~139 ms) > madn_p + madn_b (~98 ms), so typical ranges don't overlap
    // and the portamento zone is classified Distinct (while an overlapping
    // noisy zone stays Differs).
    std::vector<ArticulationSample> samples;
    const std::vector<double> tightOffsets = { -30, -22, -16, -10, -4, 0, 4, 10, 16, 22, 30, 0 };
    const std::vector<double> wideOffsets  = { -90, -70, -55, -35, -15, 0, 15, 35, 55, 70, 90, 0 };

    for (std::size_t i = 0; i < tightOffsets.size(); ++i)
    {
        ArticulationSample primary;
        primary.velocity = 32; primary.midiNote = 60 + static_cast<int> (i);
        primary.ms = 137.0 + tightOffsets[i];
        samples.push_back (primary);

        ArticulationSample portamento;
        portamento.velocity = 121; portamento.midiNote = 60 + static_cast<int> (i);
        portamento.ms = 276.0 + wideOffsets[i];
        samples.push_back (portamento);

        ArticulationSample overlapping;
        overlapping.velocity = 90; overlapping.midiNote = 60 + static_cast<int> (i);
        overlapping.ms = 210.0 + wideOffsets[i];  // gap 73 ms < madn_p + madn_b (~98 ms)
        samples.push_back (overlapping);
    }

    const std::vector<VelocityZoneBound> bounds = {
        {   1,  64 },
        {  65, 115 },
        { 116, 127 },
    };

    const auto agg = aggregateArticulationSamples (samples, 10.0, bounds);
    ASSERT_TRUE (agg.primaryVelocity.has_value());
    EXPECT_EQ (*agg.primaryVelocity, 32);

    auto findZone = [&] (int v) -> const VelocityZoneComparison&
    {
        for (const auto& z : agg.zoneComparisons)
            if (z.velocity == v)
                return z;
        ADD_FAILURE() << "Missing zone for v" << v;
        return agg.zoneComparisons.front();
    };

    EXPECT_EQ (findZone (121).distinctness, ZoneDistinctness::Distinct);
    EXPECT_EQ (findZone (90).distinctness,  ZoneDistinctness::Differs);
}

TEST (AggregateStratification, MergesVelocitiesInSameZoneAndBreaksHalfSplitTieTowardV80)
{
    // Models CSS Legato Attack: 2 probed zones (v1-64 and v65-127), with 3
    // sampled velocities (v32 in 1-64; v82 and v114 both in 65-127).
    // 1) v82 and v114 must merge into a single v65-127 zone (2 rows total).
    // 2) Because spans are nearly equal (63 vs 62), v65-127 (containing v80)
    //    must win primary over v1-64.
    std::vector<ArticulationSample> samples;
    for (int i = 0; i < 12; ++i)
    {
        ArticulationSample low;
        low.velocity = 32; low.midiNote = 60 + i;
        low.ms = 41.0 + static_cast<double> ((i % 5) - 2) * 5.0;
        samples.push_back (low);

        ArticulationSample mid;
        mid.velocity = 82; mid.midiNote = 60 + i;
        mid.ms = 75.0 + static_cast<double> ((i % 3) - 1) * 3.0;
        samples.push_back (mid);

        ArticulationSample hi;
        hi.velocity = 114; hi.midiNote = 60 + i;
        hi.ms = 74.0 + static_cast<double> ((i % 3) - 1) * 3.0;
        samples.push_back (hi);
    }

    const std::vector<VelocityZoneBound> bounds = {
        {  1,  64 },
        { 65, 127 },
    };

    const auto agg = aggregateArticulationSamples (samples, 10.0, bounds);
    ASSERT_EQ (agg.zoneComparisons.size(), 2u);
    EXPECT_EQ (agg.zoneComparisons[0].minVelocity, 1);
    EXPECT_EQ (agg.zoneComparisons[0].maxVelocity, 64);
    EXPECT_FALSE (agg.zoneComparisons[0].isPrimary);
    EXPECT_EQ (agg.zoneComparisons[0].distinctness, ZoneDistinctness::Distinct);

    EXPECT_EQ (agg.zoneComparisons[1].minVelocity, 65);
    EXPECT_EQ (agg.zoneComparisons[1].maxVelocity, 127);
    EXPECT_EQ (agg.zoneComparisons[1].sampledVelocities, (std::vector<int> { 82, 114 }));
    EXPECT_TRUE (agg.zoneComparisons[1].isPrimary);
}

TEST (AggregateStratification, PrimaryZoneWithoutBounds)
{
    const auto samples = buildSinphonicaLikeSamples();
    const auto agg = aggregateArticulationSamples (samples, 10.0, {});
    ASSERT_TRUE (agg.primaryVelocity.has_value());
    EXPECT_EQ (*agg.primaryVelocity, 83);  // closest to 80 with equal uniqueN
}

TEST (AggregateStratification, HeadlineUsesPrimaryZoneWhenDistinct)
{
    const auto samples = buildSinphonicaLikeSamples();
    const std::vector<VelocityZoneBound> bounds = {
        {  1,   4 },
        {  5,  19 },
        { 20,  39 },
        { 40, 127 },
    };

    const auto agg = aggregateArticulationSamples (samples, 10.0, bounds);
    const auto rec = computeRecommendation (agg, {}, ArticulationType::Legato, "targeted_spectral_flux");

    EXPECT_EQ (rec.headlineBasis, HeadlineBasis::PrimaryVelocityZone);
    EXPECT_NEAR (rec.recommendedTrackDelayMs, -68, 5);
    ASSERT_TRUE (rec.headlineZoneMinVelocity.has_value());
    ASSERT_TRUE (rec.headlineZoneMaxVelocity.has_value());
    EXPECT_EQ (*rec.headlineZoneMinVelocity, 40);
    EXPECT_EQ (*rec.headlineZoneMaxVelocity, 127);
    EXPECT_EQ (rec.pooledTrackDelayMs, -static_cast<int> (std::lround (agg.pooledMedianMs)));
    EXPECT_NE (rec.recommendedTrackDelayMs, rec.pooledTrackDelayMs);

    const bool hasHeadlineWarn = std::any_of (rec.warnings.begin(), rec.warnings.end(),
                                              [] (const std::string& w)
                                              { return w.rfind ("Headline uses velocity zone", 0) == 0; });
    EXPECT_TRUE (hasHeadlineWarn);
}

TEST (AggregateStratification, HeadlineUnchangedWithoutDistinctZone)
{
    std::vector<ArticulationSample> samples;
    for (int i = 0; i < 12; ++i)
    {
        ArticulationSample s1;
        s1.velocity = 40; s1.midiNote = 55 + i; s1.ms = 70.0 + (i % 3);
        samples.push_back (s1);

        ArticulationSample s2;
        s2.velocity = 100; s2.midiNote = 55 + i; s2.ms = 80.0 + (i % 3);
        samples.push_back (s2);
    }

    const auto agg = aggregateArticulationSamples (samples);
    const auto rec = computeRecommendation (agg, {}, ArticulationType::Sustain);
    EXPECT_FALSE (agg.hasDistinctZone);
    EXPECT_EQ (rec.headlineBasis, HeadlineBasis::Pooled);
    EXPECT_EQ (rec.recommendedTrackDelayMs, rec.pooledTrackDelayMs);
}

TEST (AggregateStratification, ParseCellIdRepetition)
{
    const auto p1 = parseCellId ("x__n60__v80__c1_64__c11_127__r3");
    ASSERT_TRUE (p1.has_value());
    EXPECT_EQ (p1->repetition, 3);

    const auto p2 = parseCellId ("perflegato__n67from60_up__v83__c1_20__c11_127__r2");
    ASSERT_TRUE (p2.has_value());
    EXPECT_EQ (p2->repetition, 2);
}

}  // namespace
