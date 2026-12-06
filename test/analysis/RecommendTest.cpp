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
// Tests for Thresholds, Aggregate, and Recommend.
//
// All tests are pure / no-plugin: synthetic per-cell metric tables feed
// the aggregator, the recommender, and the YAML write-back.  Verifies:
// a known-median table → -38 ms recommendation; per-velocity emission
// threshold honoured; chosen_track_delay_ms survives a write-back.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/analysis/Aggregate.h>
#include <audio_plugin/analysis/Recommend.h>
#include <audio_plugin/analysis/Thresholds.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/schemas/Articulation.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_recommend").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }

    [[nodiscard]] juce::File file (const juce::String& name) const
    {
        return dir.getChildFile (name);
    }

private:
    juce::File dir;
};

}  // namespace

// ── Thresholds round-trip ────────────────────────────────────────────────────

TEST (Thresholds, RoundTripPreservesValues)
{
    using namespace vstdelayest::analysis;
    Thresholds t;
    t.velocitySpreadThresholdMs = 7.5f;
    t.silenceFloorDbfs          = -55.0f;

    ScopedTempDir tmp;
    const auto path = tmp.file ("thresholds.yaml");
    saveThresholds (path, t);
    const auto loaded = loadThresholds (path);

    EXPECT_FLOAT_EQ (loaded.velocitySpreadThresholdMs, 7.5f);
    EXPECT_FLOAT_EQ (loaded.silenceFloorDbfs,          -55.0f);
}

// ── Aggregate stats ──────────────────────────────────────────────────────────

TEST (Aggregate, ComputesMedianAndIqrPerVelocity)
{
    using namespace vstdelayest::analysis;
    // Two velocities, three samples each.
    const std::vector<std::pair<int, double>> samples {
        { 80, 36.0 }, { 80, 38.0 }, { 80, 40.0 },
        { 110, 24.0 }, { 110, 25.0 }, { 110, 26.0 }
    };
    const auto agg = aggregateArticulation (samples);
    ASSERT_EQ (agg.perVelocity.size(), 2u);

    EXPECT_EQ (agg.perVelocity[0].velocity, 80);
    EXPECT_EQ (agg.perVelocity[0].n,        3);
    EXPECT_NEAR (agg.perVelocity[0].medianMs, 38.0, 1e-9);

    EXPECT_EQ (agg.perVelocity[1].velocity, 110);
    EXPECT_NEAR (agg.perVelocity[1].medianMs, 25.0, 1e-9);

    EXPECT_EQ (agg.totalN, 6);
    // Overall median of {24,25,26,36,38,40} = (26+36)/2 = 31.0
    EXPECT_NEAR (agg.overallMedianMs, 31.0, 1e-9);
    EXPECT_NEAR (agg.velocitySpreadMs(), 13.0, 1e-9);
}

TEST (Aggregate, EmptyInputReturnsZeroes)
{
    using namespace vstdelayest::analysis;
    const auto agg = aggregateArticulation ({});
    EXPECT_EQ   (agg.totalN, 0);
    EXPECT_EQ   (agg.perVelocity.size(), 0u);
    EXPECT_NEAR (agg.overallMedianMs, 0.0, 1e-9);
}

// ── Recommendation computation ───────────────────────────────────────────────

TEST (Recommend, MedianOf38MsBecomesNegative38Recommendation)
{
    using namespace vstdelayest::analysis;
    // All-80 velocity, median 38 ms exactly.
    const std::vector<std::pair<int, double>> samples {
        { 80, 36.0 }, { 80, 37.0 }, { 80, 38.0 }, { 80, 39.0 }, { 80, 40.0 }
    };
    const auto rec = computeRecommendation (aggregateArticulation (samples));
    EXPECT_EQ (rec.recommendedTrackDelayMs, -38);
    EXPECT_TRUE (rec.recommendedTrackDelayMsByVelocity.empty())
        << "Single-velocity input should not emit per-velocity table";
}

TEST (Recommend, EmitsPerVelocityWhenSpreadExceedsThreshold)
{
    using namespace vstdelayest::analysis;
    const std::vector<std::pair<int, double>> samples {
        { 40,  52.0 }, { 40,  52.0 },
        { 80,  38.0 }, { 80,  38.0 },
        { 110, 24.0 }, { 110, 24.0 }
    };
    Thresholds t;
    t.velocitySpreadThresholdMs = 10.0f;  // spread is 28; well over the threshold

    const auto rec = computeRecommendation (aggregateArticulation (samples), t);
    ASSERT_EQ (rec.recommendedTrackDelayMsByVelocity.size(), 3u);
    EXPECT_EQ (rec.recommendedTrackDelayMsByVelocity.at (40),  -52);
    EXPECT_EQ (rec.recommendedTrackDelayMsByVelocity.at (80),  -38);
    EXPECT_EQ (rec.recommendedTrackDelayMsByVelocity.at (110), -24);
}

TEST (Recommend, OmitsPerVelocityWhenSpreadBelowThreshold)
{
    using namespace vstdelayest::analysis;
    const std::vector<std::pair<int, double>> samples {
        { 40,  39.0 }, { 80, 38.0 }, { 110, 37.0 }   // spread = 2 ms
    };
    Thresholds t;
    t.velocitySpreadThresholdMs = 10.0f;
    const auto rec = computeRecommendation (aggregateArticulation (samples), t);
    EXPECT_TRUE (rec.recommendedTrackDelayMsByVelocity.empty());
}

TEST (Recommend, EmptyAggregateProducesZeroRecommendation)
{
    using namespace vstdelayest::analysis;
    const auto rec = computeRecommendation (aggregateArticulation ({}));
    EXPECT_EQ  (rec.recommendedTrackDelayMs, 0);
    EXPECT_TRUE (rec.recommendedTrackDelayMsByVelocity.empty());
}

// ── Write-back into articulation YAML ────────────────────────────────────────

TEST (Recommend, WriteBackPreservesUserAndChosenFields)
{
    using namespace vstdelayest;
    using namespace vstdelayest::analysis;

    ScopedTempDir tmp;
    const auto path = tmp.file ("articulation.yaml");

    schemas::Articulation art;
    art.name              = "user-edited";
    art.type              = schemas::ArticulationType::Legato;
    art.range             = schemas::PlayableRange { 60, 84, 2 };
    art.chosenTrackDelayMs = -34;  // ear-tuned value the user must keep
    io::YamlIO::saveAtomic (path, YAML::convert<schemas::Articulation>::encode (art));

    Recommendation rec;
    rec.recommendedTrackDelayMs = -38;
    rec.recommendedTrackDelayMsByVelocity = { { 40, -52 }, { 80, -38 }, { 110, -24 } };
    writeBackRecommendation (path, rec);

    const auto reloaded = io::YamlIO::load (path).as<schemas::Articulation>();
    EXPECT_EQ (reloaded.name,                                 "user-edited");
    EXPECT_EQ (reloaded.type,                                 schemas::ArticulationType::Legato);
    EXPECT_EQ (reloaded.range.low,                            60);
    EXPECT_EQ (reloaded.range.high,                           84);
    EXPECT_EQ (reloaded.chosenTrackDelayMs.value_or (0),      -34);
    EXPECT_EQ (reloaded.recommendedTrackDelayMs.value_or (0), -38);
    ASSERT_EQ (reloaded.recommendedTrackDelayMsByVelocity.size(), 3u);
    EXPECT_EQ (reloaded.recommendedTrackDelayMsByVelocity.at (80), -38);
}

TEST (Recommend, WriteBackClearsStalePerVelocityWhenSpreadDrops)
{
    using namespace vstdelayest;
    using namespace vstdelayest::analysis;

    ScopedTempDir tmp;
    const auto path = tmp.file ("articulation.yaml");

    schemas::Articulation art;
    art.name = "needs-clearing";
    art.type = schemas::ArticulationType::Sustain;
    art.recommendedTrackDelayMsByVelocity = { { 40, -52 }, { 110, -24 } };  // stale
    io::YamlIO::saveAtomic (path, YAML::convert<schemas::Articulation>::encode (art));

    // Re-analysis with a tight spread should drop the per-velocity table.
    Recommendation rec;
    rec.recommendedTrackDelayMs = -36;
    writeBackRecommendation (path, rec);

    const auto reloaded = io::YamlIO::load (path).as<schemas::Articulation>();
    EXPECT_EQ   (reloaded.recommendedTrackDelayMs.value_or (0), -36);
    EXPECT_TRUE (reloaded.recommendedTrackDelayMsByVelocity.empty())
        << "Stale per-velocity entries should be cleared on re-analysis";
}
