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

// ── Outlier filtering (MAD Modified Z-score & Tukey IQR fallback) ────────────

TEST (Aggregate, MadOutlierFilterExcludesSingleGlitchFromMedian)
{
    using namespace vstdelayest::analysis;
    // 7 clean samples around 38 ms + 1 stray +200 ms glitch.
    const std::vector<std::pair<int, double>> samples {
        { 80, 36.0 }, { 80, 37.0 }, { 80, 38.0 }, { 80, 38.0 },
        { 80, 39.0 }, { 80, 39.0 }, { 80, 40.0 }, { 80, 238.0 }
    };
    const auto agg = aggregateArticulation (samples);
    ASSERT_EQ (agg.perVelocity.size(), 1u);

    const auto& b = agg.perVelocity[0];
    EXPECT_EQ   (b.n,            8);
    EXPECT_EQ   (b.inlierCount,  7);
    EXPECT_EQ   (b.outlierCount, 1);
    ASSERT_EQ   (b.outlierValues.size(), 1u);
    EXPECT_NEAR (b.outlierValues[0], 238.0, 1e-9);
    // Median of the 7 inliers {36, 37, 38, 38, 39, 39, 40} is exactly 38.0.
    EXPECT_NEAR (b.medianMs, 38.0, 1e-9);

    EXPECT_EQ   (agg.totalN,              8);
    EXPECT_EQ   (agg.overallInlierCount,  7);
    EXPECT_EQ   (agg.overallOutlierCount, 1);
    EXPECT_NEAR (agg.overallMedianMs,     38.0, 1e-9);

    const auto rec = computeRecommendation (agg);
    EXPECT_EQ (rec.recommendedTrackDelayMs, -38);
    EXPECT_EQ (rec.outlierCount, 1);
    ASSERT_FALSE (rec.warnings.empty());
    EXPECT_NE (rec.warnings.front().find ("1 outlier filtered"), std::string::npos);
}

TEST (Aggregate, TukeyAndZeroIqrFallbackHandleZeroMadWithoutOverFiltering)
{
    using namespace vstdelayest::analysis;

    // MAD == 0, IQR > 0: 5 identical values at 38, two near 40, plus one 180 ms glitch.
    // Raw median = 38, absDevs = {0,0,0,0,0,2,2,142} -> MAD = 0, Q1 = 38, Q3 = 40, IQR = 2.
    // 40 is within +/-5 ms and inside [35, 43]; 180 is outside fence and > 5 ms -> flagged.
    {
        const std::vector<std::pair<int, double>> samples {
            { 80, 38.0 }, { 80, 38.0 }, { 80, 38.0 }, { 80, 38.0 },
            { 80, 38.0 }, { 80, 40.0 }, { 80, 40.0 }, { 80, 180.0 }
        };
        const auto agg = aggregateArticulation (samples);
        EXPECT_EQ   (agg.overallOutlierCount, 1);
        EXPECT_EQ   (agg.overallInlierCount,  7);
        EXPECT_NEAR (agg.overallMedianMs,     38.0, 1e-9);
    }

    // MAD == 0 and IQR == 0 with a genuine extreme glitch (> 5 ms): only the glitch is flagged.
    {
        const std::vector<std::pair<int, double>> samples {
            { 80, 38.0 }, { 80, 38.0 }, { 80, 38.0 },
            { 80, 38.0 }, { 80, 38.0 }, { 80, 238.0 }
        };
        const auto agg = aggregateArticulation (samples);
        EXPECT_EQ   (agg.overallOutlierCount, 1);
        EXPECT_EQ   (agg.overallInlierCount,  5);
        EXPECT_NEAR (agg.overallMedianMs,     38.0, 1e-9);
    }

    // MAD == 0 and IQR == 0 with a tiny 3 ms jitter (<= 6 ms): zero points flagged.
    {
        const std::vector<std::pair<int, double>> samples {
            { 80, 38.0 }, { 80, 38.0 }, { 80, 38.0 },
            { 80, 38.0 }, { 80, 38.0 }, { 80, 41.0 }
        };
        const auto agg = aggregateArticulation (samples);
        EXPECT_EQ (agg.overallOutlierCount, 0);
        EXPECT_EQ (agg.overallInlierCount,  6);
    }

    // MAD == 0 and IQR == 0 with STFT-quantized neighboring bins (5.33 ms / 10.67 ms):
    // neighboring quantization bins must NOT be discarded, while a >15 ms glitch is filtered.
    {
        const std::vector<std::pair<int, double>> quantized {
            { 64, 41.333 }, { 64, 41.333 }, { 64, 41.333 }, { 64, 41.333 },
            { 64, 41.333 }, { 64, 41.333 }, { 64, 41.333 }, { 64, 41.333 },
            { 64, 41.333 }, { 64, 41.333 }, { 64, 41.333 }, { 64, 41.333 },
            { 64, 46.667 }, { 64, 36.000 }, { 64, 30.667 }, { 64, 25.333 }
        };
        const auto agg = aggregateArticulation (quantized);
        // 46.667 (+5.33), 36.0 (-5.33), 30.667 (-10.67) stay inliers; 25.333 (-16.0 > 15.0) is flagged.
        EXPECT_EQ (agg.overallOutlierCount, 1);
        EXPECT_EQ (agg.overallInlierCount,  15);
    }
}

TEST (Aggregate, TightClustersSmallNAndBimodalDataAreNotOverFiltered)
{
    using namespace vstdelayest::analysis;

    // Tight cluster with tiny MAD (0.1 ms) and one point 1.4 ms away (within +/-15 ms).
    {
        const std::vector<std::pair<int, double>> tight {
            { 80, 38.0 }, { 80, 38.1 }, { 80, 38.2 }, { 80, 38.1 },
            { 80, 38.0 }, { 80, 38.1 }, { 80, 38.2 }, { 80, 39.5 }
        };
        const auto agg = aggregateArticulation (tight);
        EXPECT_EQ (agg.overallOutlierCount, 0);
        EXPECT_EQ (agg.overallInlierCount,  8);
    }

    // Ultra-tight percussive cluster (MAD = 1 ms, like Bartok pizzicato):
    // normal +/-10 ms hits stay inliers; only genuine >15 ms glitches are flagged.
    {
        const std::vector<std::pair<int, double>> bartok {
            { 80, 125.5 }, { 80, 125.5 }, { 80, 125.5 }, { 80, 126.5 },
            { 80, 126.5 }, { 80, 126.5 }, { 80, 118.5 }, { 80, 136.5 },
            { 80, 193.5 }
        };
        const auto agg = aggregateArticulation (bartok);
        EXPECT_EQ   (agg.overallOutlierCount, 1);
        ASSERT_EQ   (agg.overallOutlierValues.size(), 1u);
        EXPECT_NEAR (agg.overallOutlierValues[0], 193.5, 1e-9);
        EXPECT_EQ   (agg.overallInlierCount,  8);
    }

    // Small bucket (n = 3 < 4): never rejects outliers.
    {
        const std::vector<std::pair<int, double>> smallN {
            { 80, 38.0 }, { 80, 39.0 }, { 80, 200.0 }
        };
        const auto agg = aggregateArticulation (smallN);
        EXPECT_EQ (agg.overallOutlierCount, 0);
        EXPECT_EQ (agg.overallInlierCount,  3);
    }

    // Legitimate bimodal data (two velocity layers pooled): zero points flagged.
    {
        const std::vector<std::pair<int, double>> bimodal {
            { 40,  55.0 }, { 40,  55.0 }, { 40,  55.0 }, { 40,  55.0 },
            { 110, 25.0 }, { 110, 25.0 }, { 110, 25.0 }, { 110, 25.0 }
        };
        const auto agg = aggregateArticulation (bimodal);
        EXPECT_EQ (agg.overallOutlierCount, 0);
        EXPECT_EQ (agg.overallInlierCount,  8);
    }
}

// ── Distribution-free 95% median CI & quality flags ──────────────────────────

TEST (Aggregate, Exact95PercentMedianCiAndFlagsAcrossSampleSizes)
{
    using namespace vstdelayest::analysis;

    auto makeSeq = [] (int count, double step = 1.0, double base = 10.0)
    {
        std::vector<std::pair<int, double>> v;
        v.reserve (static_cast<std::size_t> (count));
        for (int i = 0; i < count; ++i)
            v.emplace_back (80, base + static_cast<double> (i) * step);
        return v;
    };

    // n = 3: [sorted[0], sorted[2]], lowSampleCount = true
    {
        const auto agg = aggregateArticulation (makeSeq (3, 1.0, 30.0));
        EXPECT_NEAR (agg.overallCi95LowMs,  30.0, 1e-9);
        EXPECT_NEAR (agg.overallCi95HighMs, 32.0, 1e-9);
        EXPECT_TRUE  (agg.lowSampleCount);
        EXPECT_FALSE (agg.wideConfidenceInterval);

        const auto rec = computeRecommendation (agg);
        EXPECT_TRUE (rec.lowSampleCount);
        ASSERT_FALSE (rec.warnings.empty());
        EXPECT_EQ (rec.warnings.front(), "low n (3)");
    }

    // n = 5: [sorted[0], sorted[4]], lowSampleCount = false
    {
        const auto agg = aggregateArticulation (makeSeq (5, 1.0, 30.0));
        EXPECT_NEAR  (agg.overallCi95LowMs,  30.0, 1e-9);
        EXPECT_NEAR  (agg.overallCi95HighMs, 34.0, 1e-9);
        EXPECT_FALSE (agg.lowSampleCount);
        EXPECT_FALSE (agg.wideConfidenceInterval);
    }

    // n = 6: P(Bin(6,0.5) <= 0) = 1/64 <= 0.025 -> [sorted[0], sorted[5]]
    {
        const auto agg = aggregateArticulation (makeSeq (6, 1.0, 30.0));
        EXPECT_NEAR  (agg.overallCi95LowMs,  30.0, 1e-9);
        EXPECT_NEAR  (agg.overallCi95HighMs, 35.0, 1e-9);
        EXPECT_FALSE (agg.lowSampleCount);
    }

    // n = 10: P(Bin(10,0.5) <= 1) = 11/1024 <= 0.025 -> [sorted[1], sorted[8]]
    {
        const auto agg = aggregateArticulation (makeSeq (10, 1.0, 30.0));
        EXPECT_NEAR (agg.overallCi95LowMs,  31.0, 1e-9);
        EXPECT_NEAR (agg.overallCi95HighMs, 38.0, 1e-9);
    }

    // n = 30: P(Bin(30,0.5) <= 9) = 0.0214 <= 0.025 -> [sorted[9], sorted[20]]
    {
        const auto agg = aggregateArticulation (makeSeq (30, 0.5, 20.0));
        EXPECT_NEAR (agg.overallCi95LowMs,  20.0 + 9 * 0.5,  1e-9);
        EXPECT_NEAR (agg.overallCi95HighMs, 20.0 + 20 * 0.5, 1e-9);
        EXPECT_NEAR (agg.overallCi95WidthMs(), 5.5, 1e-9);
        EXPECT_FALSE (agg.wideConfidenceInterval);
    }

    // n = 100 (continuity-corrected normal approximation):
    // floor(49.5 - 1.96 * 10 / 2) = floor(39.7) = 39 -> [sorted[39], sorted[60]]
    {
        const auto agg = aggregateArticulation (makeSeq (100, 0.25, 10.0));
        EXPECT_NEAR (agg.overallCi95LowMs,  10.0 + 39 * 0.25, 1e-9);
        EXPECT_NEAR (agg.overallCi95HighMs, 10.0 + 60 * 0.25, 1e-9);
    }

    // Wide CI (> 15 ms): n = 6 spanning 20..44 ms -> CI width = 24 ms -> flagged
    {
        const auto agg = aggregateArticulation (makeSeq (6, 4.8, 20.0));
        EXPECT_NEAR (agg.overallCi95WidthMs(), 24.0, 1e-9);
        EXPECT_TRUE (agg.wideConfidenceInterval);

        const auto rec = computeRecommendation (agg);
        EXPECT_TRUE (rec.wideConfidenceInterval);
        ASSERT_FALSE (rec.warnings.empty());
        EXPECT_NE (rec.warnings.front().find ("wide CI"), std::string::npos);
        EXPECT_NE (rec.warnings.front().find ("12 ms"),   std::string::npos);
    }
}

TEST (Aggregate, SkipsNonFiniteSamplesSafely)
{
    using namespace vstdelayest::analysis;
    const double nanVal = std::numeric_limits<double>::quiet_NaN();
    const double infVal = std::numeric_limits<double>::infinity();

    const std::vector<std::pair<int, double>> samples {
        { 80, 40.0 }, { 80, nanVal }, { 80, 42.0 }, { 80, infVal },
        { 80, 41.0 }, { 80, -infVal }, { 80, 43.0 }, { 80, 44.0 }
    };
    const auto agg = aggregateArticulation (samples);
    EXPECT_EQ (agg.totalN, 5);
    EXPECT_EQ (agg.overallInlierCount, 5);
    EXPECT_NEAR (agg.overallMedianMs, 42.0, 1e-9);
    EXPECT_TRUE (std::isfinite (agg.overallCi95LowMs));
    EXPECT_TRUE (std::isfinite (agg.overallCi95HighMs));

    const auto onlyNonFinite = aggregateArticulation ({ { 80, nanVal }, { 80, infVal } });
    EXPECT_EQ (onlyNonFinite.totalN, 0);
    EXPECT_TRUE (onlyNonFinite.perVelocity.empty());
}

// ── Multi-axis spread detection ──────────────────────────────────────────────

TEST (Aggregate, DetectsPitchRegisterSpreadOver10Ms)
{
    using namespace vstdelayest::analysis;

    std::vector<ArticulationSample> samples;
    // Low register (< C3 / 48) around 92 ms; High register (>= C5 / 72) around 74 ms.
    for (int note : { 36, 40, 44 })
        samples.push_back ({ 80, 92.0, note, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} });
    for (int note : { 72, 76, 80 })
        samples.push_back ({ 80, 74.0, note, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} });

    const auto agg = aggregateArticulationSamples (samples);
    ASSERT_EQ   (agg.axisSpreadWarnings.size(), 1u);
    EXPECT_EQ   (agg.axisSpreadWarnings[0].axis, "pitch_register");
    EXPECT_NEAR (agg.axisSpreadWarnings[0].spreadMs, 18.0, 1e-9);
    EXPECT_NE   (agg.axisSpreadWarnings[0].description.find ("Pitch register spread: 18 ms"),
                 std::string::npos);

    const auto rec = computeRecommendation (agg);
    bool foundWarning = false;
    for (const auto& w : rec.warnings)
        if (w.find ("Pitch register spread") != std::string::npos)
            foundWarning = true;
    EXPECT_TRUE (foundWarning);
}

TEST (Aggregate, DetectsPitchRegisterMidpointFallbackWithinSingleBand)
{
    using namespace vstdelayest::analysis;

    // All notes inside Mid (48..71), spanning 20 semitones (>= 12).
    std::vector<ArticulationSample> samples {
        { 80, 90.0, 48, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },
        { 80, 90.0, 50, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },
        { 80, 72.0, 66, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },
        { 80, 72.0, 68, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },
    };

    const auto agg = aggregateArticulationSamples (samples);
    ASSERT_EQ   (agg.axisSpreadWarnings.size(), 1u);
    EXPECT_EQ   (agg.axisSpreadWarnings[0].axis, "pitch_register");
    EXPECT_NEAR (agg.axisSpreadWarnings[0].spreadMs, 18.0, 1e-9);
}

TEST (Aggregate, DetectsLegatoDirectionAndIntervalSpread)
{
    using namespace vstdelayest::analysis;

    // Ascending small intervals (1-2 st) ~ 74 ms, descending wide intervals (8+ st) ~ 94 ms.
    std::vector<ArticulationSample> samples {
        { 80, 74.0, 62, 60, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },  // +2 st (Asc, Small)
        { 80, 74.0, 61, 60, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },  // +1 st (Asc, Small)
        { 80, 94.0, 50, 60, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },  // -10 st (Desc, Wide)
        { 80, 94.0, 52, 60, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },  // -8 st (Desc, Wide)
    };

    const auto agg = aggregateArticulationSamples (samples);
    bool foundDir = false;
    bool foundInt = false;
    for (const auto& w : agg.axisSpreadWarnings)
    {
        if (w.axis == "legato_direction")
        {
            foundDir = true;
            EXPECT_NEAR (w.spreadMs, 20.0, 1e-9);
        }
        if (w.axis == "legato_interval")
        {
            foundInt = true;
            EXPECT_NEAR (w.spreadMs, 20.0, 1e-9);
        }
    }
    EXPECT_TRUE (foundDir);
    EXPECT_TRUE (foundInt);
}

TEST (Aggregate, DetectsCc1AndCc11SpreadAndSuppressesWhenBelowThreshold)
{
    using namespace vstdelayest::analysis;

    // CC1 spread = 15 ms, CC11 spread = 12 ms -> both warned.
    {
        std::vector<ArticulationSample> samples {
            { 80, 95.0, 60, std::nullopt, std::nullopt,  40,  64, std::nullopt, std::nullopt, std::nullopt, {}, {} },
            { 80, 95.0, 60, std::nullopt, std::nullopt,  40,  64, std::nullopt, std::nullopt, std::nullopt, {}, {} },
            { 80, 80.0, 60, std::nullopt, std::nullopt, 120, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} },
            { 80, 80.0, 60, std::nullopt, std::nullopt, 120, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} },
        };
        const auto agg = aggregateArticulationSamples (samples);
        bool foundCc1  = false;
        bool foundCc11 = false;
        for (const auto& w : agg.axisSpreadWarnings)
        {
            if (w.axis == "cc1")  foundCc1  = true;
            if (w.axis == "cc11") foundCc11 = true;
        }
        EXPECT_TRUE (foundCc1);
        EXPECT_TRUE (foundCc11);
    }

    // Spread <= 10 ms across all axes -> zero warnings.
    {
        std::vector<ArticulationSample> samples {
            { 80, 80.0, 40, 38, std::nullopt,  40,  64, std::nullopt, std::nullopt, std::nullopt, {}, {} },  // Low, Asc, Small, CC1=40, CC11=64
            { 80, 84.0, 42, 40, std::nullopt,  40,  64, std::nullopt, std::nullopt, std::nullopt, {}, {} },
            { 80, 88.0, 76, 86, std::nullopt, 120, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} },  // High, Desc, Wide, CC1=120, CC11=127
            { 80, 90.0, 78, 88, std::nullopt, 120, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} },
        };
        // Max spread between groups is 89 - 82 = 7 ms <= 10 ms.
        const auto agg = aggregateArticulationSamples (samples);
        EXPECT_TRUE (agg.axisSpreadWarnings.empty());
        EXPECT_FALSE (agg.hasDistinctCc1);
    }

    // Velocity-tiered legato (models CSW Solo Oboe): v32 sits around ~220 ms
    // and v96 sits around ~130 ms, while CC1=28 vs CC1=91 only differ by
    // ~10 ms within each tier (smaller than the ~16-20 ms within-group IQR).
    // Must NOT fabricate a pooled CC1 spread warning or set hasDistinctCc1.
    {
        std::vector<ArticulationSample> samples;
        const std::vector<double> jitter { -10.0, -8.0, -5.0, 0.0, 5.0, 8.0, 10.0, 12.0 };
        for (double j : jitter)
        {
            samples.push_back ({ 32, 217.0 + j, 60, 58, 2, 28, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} });
            samples.push_back ({ 32, 227.0 + j, 60, 58, 2, 91, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} });
            samples.push_back ({ 96, 127.0 + j, 60, 58, 2, 28, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} });
            samples.push_back ({ 96, 137.0 + j, 60, 58, 2, 91, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} });
        }
        const auto agg = aggregateArticulationSamples (samples);
        EXPECT_FALSE (agg.hasDistinctCc1);
        for (const auto& w : agg.axisSpreadWarnings)
            EXPECT_NE (w.axis, "cc1");
    }

    // Genuine distinct CC1 layers (models Sinphonica Perf. Short: 23 ms vs
    // 42 ms, tight ~4 ms IQR, disjoint 95% CIs) -> hasDistinctCc1 MUST be true.
    {
        std::vector<ArticulationSample> samples;
        for (double j : { -2.0, -1.0, 0.0, 0.0, 1.0, 2.0 })
        {
            samples.push_back ({ 80, 23.0 + j, 60, std::nullopt, std::nullopt, 32, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} });
            samples.push_back ({ 80, 42.0 + j, 60, std::nullopt, std::nullopt, 96, 127, std::nullopt, std::nullopt, std::nullopt, {}, {} });
        }
        const auto agg = aggregateArticulationSamples (samples);
        EXPECT_TRUE (agg.hasDistinctCc1);
    }
}

// ── Proposal 3.8: Pitch confidence health check & timeToSilenceMs ────────────

TEST (AggregateAndRecommend, PitchConfidenceHealthCheckWarnsBelowThreshold)
{
    using namespace vstdelayest::analysis;
    using AT = vstdelayest::schemas::ArticulationType;

    // 1. Clean harmonic cells (> 0.85) -> no lowPitchConfidence warning.
    {
        std::vector<ArticulationSample> clean;
        for (double conf : { 0.91, 0.93, 0.95, 0.92, 0.94 })
        {
            ArticulationSample s;
            s.velocity                  = 80;
            s.ms                        = 45.0;
            s.postAttackPitchConfidence = conf;
            clean.push_back (s);
        }
        const auto agg = aggregateArticulationSamples (clean);
        ASSERT_TRUE (agg.medianPitchConfidence.has_value());
        EXPECT_NEAR (*agg.medianPitchConfidence, 0.93, 1e-9);
        EXPECT_FALSE (agg.lowPitchConfidence);

        const auto rec = computeRecommendation (agg, {}, AT::Sustain);
        EXPECT_FALSE (rec.lowPitchConfidence);
        for (const auto& w : rec.warnings)
            EXPECT_EQ (w.find ("Low YIN pitch confidence"), std::string::npos);
    }

    // 2. Detuned ensemble cells (< 0.65) -> lowPitchConfidence == true and
    //    type-specific spectral detector recommendation in warnings.
    {
        std::vector<ArticulationSample> detuned;
        for (double conf : { 0.42, 0.48, 0.51, 0.45, 0.49 })
        {
            ArticulationSample s;
            s.velocity                  = 80;
            s.ms                        = 60.0;
            s.postAttackPitchConfidence = conf;
            detuned.push_back (s);
        }
        const auto agg = aggregateArticulationSamples (detuned);
        ASSERT_TRUE (agg.medianPitchConfidence.has_value());
        EXPECT_NEAR (*agg.medianPitchConfidence, 0.48, 1e-9);
        EXPECT_TRUE (agg.lowPitchConfidence);

        const auto recLegato = computeRecommendation (agg, {}, AT::Legato);
        EXPECT_TRUE (recLegato.lowPitchConfidence);
        bool foundLegatoHint = false;
        for (const auto& w : recLegato.warnings)
            if (w.find ("Low YIN pitch confidence (0.48)") != std::string::npos
                && w.find ("HarmonicEnergyBalance") != std::string::npos
                && w.find ("TargetedSpectralFlux") != std::string::npos)
                foundLegatoHint = true;
        EXPECT_TRUE (foundLegatoHint);

        const auto recSustain = computeRecommendation (agg, {}, AT::Sustain);
        EXPECT_TRUE (recSustain.lowPitchConfidence);
        bool foundSustainHint = false;
        for (const auto& w : recSustain.warnings)
            if (w.find ("Low YIN pitch confidence (0.48)") != std::string::npos
                && w.find ("PerceptualAttackTime") != std::string::npos
                && w.find ("SpectralFluxPeak") != std::string::npos)
                foundSustainHint = true;
        EXPECT_TRUE (foundSustainHint);

        // Non-YIN active detectors must NOT emit a "Low YIN — try PerceptualAttackTime" warning:
        const auto recPat = computeRecommendation (agg, {}, AT::Sustain, "perceptual_attack_time");
        for (const auto& w : recPat.warnings)
            EXPECT_EQ (w.find ("Low YIN pitch confidence"), std::string::npos);

        const auto recTsf = computeRecommendation (agg, {}, AT::Legato, "targeted_spectral_flux");
        for (const auto& w : recTsf.warnings)
            EXPECT_EQ (w.find ("Low YIN pitch confidence"), std::string::npos);

        // YIN-based active detector still emits the warning:
        const auto recPitch = computeRecommendation (agg, {}, AT::Legato, "pitch_transition");
        bool foundPitchWarn = false;
        for (const auto& w : recPitch.warnings)
            if (w.find ("Low YIN pitch confidence") != std::string::npos)
                foundPitchWarn = true;
        EXPECT_TRUE (foundPitchWarn);
    }
}

TEST (Recommend, FlagsNonMonotonicLegatoVelocityDelays)
{
    using namespace vstdelayest::analysis;
    using AT = vstdelayest::schemas::ArticulationType;

    // 1. Normal monotonic legato (slower at low velocity, faster at high velocity) -> no warning:
    {
        const std::vector<std::pair<int, double>> mono {
            {  32, 220.0 }, {  32, 222.0 }, {  32, 218.0 },
            {  82, 130.0 }, {  82, 132.0 }, {  82, 128.0 },
            { 114,  90.0 }, { 114,  92.0 }, { 114,  88.0 },
        };
        const auto rec = computeRecommendation (aggregateArticulation (mono), {}, AT::Legato, "targeted_spectral_flux");
        for (const auto& w : rec.warnings)
            EXPECT_EQ (w.find ("Non-monotonic legato velocity"), std::string::npos);
    }

    // 2. Inverted legato (v32 faster than v96 by 60 ms > 15 ms) -> flagged for ear-check:
    {
        const std::vector<std::pair<int, double>> inverted {
            { 32,  65.0 }, { 32,  66.0 }, { 32,  64.0 },
            { 96, 125.0 }, { 96, 126.0 }, { 96, 124.0 },
        };
        const auto rec = computeRecommendation (aggregateArticulation (inverted), {}, AT::Legato, "targeted_spectral_flux");
        bool found = false;
        for (const auto& w : rec.warnings)
            if (w.find ("Non-monotonic legato velocity delays (v32 -65 ms faster than v96 -125 ms)") != std::string::npos)
                found = true;
        EXPECT_TRUE (found);
    }
}

TEST (AggregateAndRecommend, TimeToSilenceMsAggregatesRobustMedianAndNulloptWhenAbsent)
{
    using namespace vstdelayest::analysis;

    // 1. Absent -> std::nullopt on both aggregate and recommendation.
    {
        std::vector<ArticulationSample> noRelease {
            { 80, 40.0, 60, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },
            { 80, 42.0, 62, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, {} },
        };
        const auto agg = aggregateArticulationSamples (noRelease);
        EXPECT_FALSE (agg.medianTimeToSilenceMs.has_value());
        const auto rec = computeRecommendation (agg);
        EXPECT_FALSE (rec.medianTimeToSilenceMs.has_value());
    }

    // 2. Present with an extreme outlier -> robust median ignores the outlier.
    {
        std::vector<ArticulationSample> withRelease;
        for (double rel : { 410.0, 420.0, 418.0, 422.0, 415.0, 2900.0 })
        {
            ArticulationSample s;
            s.velocity        = 80;
            s.ms              = 50.0;
            s.timeToSilenceMs = rel;
            withRelease.push_back (s);
        }
        const auto agg = aggregateArticulationSamples (withRelease);
        ASSERT_TRUE (agg.medianTimeToSilenceMs.has_value());
        EXPECT_NEAR (*agg.medianTimeToSilenceMs, 418.0, 2.0);

        const auto rec = computeRecommendation (agg);
        ASSERT_TRUE (rec.medianTimeToSilenceMs.has_value());
        EXPECT_NEAR (*rec.medianTimeToSilenceMs, 418.0, 2.0);
    }
}

TEST (AggregateAndRecommend, VelocityTieredDetectionAndWithinVelocityIqr)
{
    using namespace vstdelayest::analysis;

    auto makeSample = [] (int vel, double ms)
    {
        ArticulationSample s;
        s.velocity = vel;
        s.ms       = ms;
        return s;
    };

    // 1. Velocity-tiered legato: v40 ~ 311 ms, v80 ~ 236 ms, v110 ~ 155 ms,
    //    each with tight within-velocity IQR (~3 ms) despite huge pooled IQR.
    {
        std::vector<ArticulationSample> tiered;
        for (double v : { 308.0, 310.0, 312.0, 314.0 })
            tiered.push_back (makeSample (40, v));
        for (double v : { 233.0, 235.0, 237.0, 239.0 })
            tiered.push_back (makeSample (80, v));
        for (double v : { 152.0, 154.0, 156.0, 158.0 })
            tiered.push_back (makeSample (110, v));

        const auto agg = aggregateArticulationSamples (tiered);
        EXPECT_TRUE (agg.velocityTiered);
        EXPECT_GT   (agg.velocitySpreadMs(), 150.0);
        EXPECT_GT   (agg.overallIqrMs(), 70.0);
        EXPECT_LT   (agg.withinVelocityIqrMs, 5.0);
        EXPECT_GT   (agg.withinVelocityIqrMs, 0.0);

        const auto rec = computeRecommendation (agg, {}, vstdelayest::schemas::ArticulationType::Legato);
        EXPECT_TRUE (rec.velocityTiered);
        EXPECT_NEAR (rec.withinVelocityIqrMs, agg.withinVelocityIqrMs, 1e-9);
        ASSERT_EQ   (rec.recommendedTrackDelayMsByVelocity.size(), 3u);
        EXPECT_EQ   (rec.recommendedTrackDelayMsByVelocity.at (40),  -311);
        EXPECT_EQ   (rec.recommendedTrackDelayMsByVelocity.at (80),  -236);
        EXPECT_EQ   (rec.recommendedTrackDelayMsByVelocity.at (110), -155);
    }

    // 2. Small velocity spread (10 ms < 15 ms threshold) -> NOT velocity-tiered.
    {
        std::vector<ArticulationSample> smallSpread;
        for (double v : { 99.0, 100.0, 101.0 })
            smallSpread.push_back (makeSample (40, v));
        for (double v : { 109.0, 110.0, 111.0 })
            smallSpread.push_back (makeSample (110, v));

        const auto agg = aggregateArticulationSamples (smallSpread);
        EXPECT_FALSE (agg.velocityTiered);
        EXPECT_NEAR  (agg.velocitySpreadMs(), 10.0, 1e-9);
        EXPECT_NEAR  (agg.withinVelocityIqrMs, 1.0, 1e-9);
    }

    // 3. Single-sample velocity buckets (n < 2) do not trigger velocityTiered.
    {
        std::vector<ArticulationSample> sparse {
            makeSample (40,  310.0),
            makeSample (110, 150.0),
        };
        const auto agg = aggregateArticulationSamples (sparse);
        EXPECT_FALSE (agg.velocityTiered);
    }
}

TEST (AggregateAndRecommend, OctaveDivergenceDetectionAndWarning)
{
    using namespace vstdelayest::analysis;

    auto makeLegato = [] (int vel, double ms, int destNote, int startNote)
    {
        ArticulationSample s;
        s.velocity      = vel;
        s.ms            = ms;
        s.midiNote      = destNote;
        s.startMidiNote = startNote;
        return s;
    };

    // 1. Median divergence: non-octave ~ 90 ms, 12 st ~ 150 ms (|diff| = 60 > 25 ms).
    {
        std::vector<ArticulationSample> samples {
            makeLegato (80,  89.0, 62, 60),   // +2 st
            makeLegato (80,  90.0, 58, 60),   // -2 st
            makeLegato (80,  90.0, 65, 60),   // +5 st
            makeLegato (80,  91.0, 67, 60),   // +7 st
            makeLegato (80, 148.0, 72, 60),   // +12 st
            makeLegato (80, 150.0, 48, 60),   // -12 st
            makeLegato (80, 152.0, 72, 60),   // +12 st
        };
        const auto agg = aggregateArticulationSamples (samples);
        EXPECT_TRUE (agg.octaveDivergenceDetected);
        ASSERT_TRUE (agg.nonOctaveMedianMs.has_value());
        EXPECT_NEAR (*agg.nonOctaveMedianMs, 90.0, 1e-9);

        const auto rec = computeRecommendation (agg, {}, vstdelayest::schemas::ArticulationType::Legato);
        EXPECT_TRUE (rec.octaveDivergenceDetected);
        ASSERT_TRUE (rec.nonOctaveMedianMs.has_value());
        EXPECT_NEAR (*rec.nonOctaveMedianMs, 90.0, 1e-9);

        bool foundWarning = false;
        for (const auto& w : rec.warnings)
            if (w.find ("Octave (12 st)") != std::string::npos
                && w.find ("90 ms") != std::string::npos)
                foundWarning = true;
        EXPECT_TRUE (foundWarning);
    }

    // 2. IQR divergence: same median (~100 ms), but octave IQR = 100 ms > 30 ms and > 2 * non-octave IQR.
    {
        std::vector<ArticulationSample> samples {
            makeLegato (80,  99.0, 62, 60),
            makeLegato (80, 100.0, 65, 60),
            makeLegato (80, 100.0, 67, 60),
            makeLegato (80, 101.0, 58, 60),
            makeLegato (80,  50.0, 72, 60),
            makeLegato (80,  50.0, 48, 60),
            makeLegato (80, 150.0, 72, 60),
            makeLegato (80, 150.0, 48, 60),
        };
        const auto agg = aggregateArticulationSamples (samples);
        EXPECT_TRUE (agg.octaveDivergenceDetected);
        ASSERT_TRUE (agg.nonOctaveMedianMs.has_value());
        EXPECT_NEAR (*agg.nonOctaveMedianMs, 100.0, 1e-9);
    }

    // 3. Consistent octave interval -> no divergence warning.
    {
        std::vector<ArticulationSample> samples {
            makeLegato (80, 90.0, 62, 60),
            makeLegato (80, 91.0, 65, 60),
            makeLegato (80, 92.0, 67, 60),
            makeLegato (80, 94.0, 72, 60),
            makeLegato (80, 95.0, 48, 60),
        };
        const auto agg = aggregateArticulationSamples (samples);
        EXPECT_FALSE (agg.octaveDivergenceDetected);
        EXPECT_FALSE (agg.nonOctaveMedianMs.has_value());
    }
}
