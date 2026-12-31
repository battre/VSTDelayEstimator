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

#include "demonstrator/DemonstratorModel.h"
#include "io/YamlIO.h"

namespace vstdelayest::demonstrator
{
namespace
{

TEST (DemonstratorModelTest, ParseArgsDefaultsAndFlags)
{
    juce::StringArray args {
        "--mode", "2",
        "--repeats", "3",
        "--batch-size", "15",
        "--bpm", "84",
        "--click", "aggregate",
        "--filter", "triplet",
        "--seed", "42",
        "--review-file", "custom_review.yaml",
        "/tmp/dirA", "/tmp/dirB"
    };
    const auto cfg = parseDemonstratorArgs (args);
    EXPECT_TRUE (cfg.parseError.empty());
    EXPECT_FALSE (cfg.showHelp);
    EXPECT_EQ (cfg.mode, DemoMode::ScaleAudition);
    EXPECT_EQ (cfg.repeats, 3);
    EXPECT_EQ (cfg.batchSize, 15);
    EXPECT_DOUBLE_EQ (cfg.bpm, 84.0);
    EXPECT_EQ (cfg.clickSrc, Mode1ClickSource::AggregatedRecommended);
    EXPECT_EQ (cfg.filter, "triplet");
    EXPECT_EQ (cfg.seed, 42u);
    EXPECT_EQ (cfg.reviewFile.getFileName(), "custom_review.yaml");
    ASSERT_EQ (cfg.planInputs.size(), 2u);
}

TEST (DemonstratorModelTest, ParseCellIdSingleAndLegato)
{
    RecordedCellRef r1;
    ASSERT_TRUE (parseCellIdFields ("long__n60__v80__c1_49__c11_127__r2", r1));
    EXPECT_EQ (r1.pitch, 60);
    EXPECT_FALSE (r1.startPitch.has_value());
    EXPECT_EQ (r1.velocity, 80);
    EXPECT_EQ (r1.cc1, 49);
    EXPECT_EQ (r1.cc11, 127);
    EXPECT_EQ (r1.repetition, 2);

    RecordedCellRef r2;
    ASSERT_TRUE (parseCellIdFields ("legslurmax__n67from60_up__v64__c1_80__c11_127__r0", r2));
    EXPECT_EQ (r2.pitch, 67);
    ASSERT_TRUE (r2.startPitch.has_value());
    EXPECT_EQ (*r2.startPitch, 60);
    ASSERT_TRUE (r2.direction.has_value());
    EXPECT_EQ (*r2.direction, "up");
    EXPECT_EQ (r2.velocity, 64);
}

TEST (DemonstratorModelTest, LayerAwareDelayResolution)
{
    schemas::Articulation art;
    art.name = "Long";

    schemas::ArticulationSummary sum;
    sum.recommendedTrackDelayMs = -50;

    // Velocity layers take priority
    schemas::VelocityLayerSummary vLow;
    vLow.velocity = 16; vLow.minVelocity = 1; vLow.maxVelocity = 31; vLow.recommendedTrackDelayMs = -92;
    schemas::VelocityLayerSummary vHigh;
    vHigh.velocity = 88; vHigh.minVelocity = 32; vHigh.maxVelocity = 127; vHigh.recommendedTrackDelayMs = -46;
    sum.velocityLayers = { vLow, vHigh };

    const auto rLow = resolveLayerAwareDelayMs (sum, art, DemoRole::Sustain, 20, 80);
    EXPECT_DOUBLE_EQ (rLow.delayMs, 92.0);
    EXPECT_EQ (rLow.layerLabel, "v1-31");

    const auto rHigh = resolveLayerAwareDelayMs (sum, art, DemoRole::Sustain, 100, 80);
    EXPECT_DOUBLE_EQ (rHigh.delayMs, 46.0);
    EXPECT_EQ (rHigh.layerLabel, "v32-127");

    // CC1 layers when no velocity layers
    sum.velocityLayers.clear();
    schemas::Cc1LayerSummary cLow;
    cLow.cc1 = 26; cLow.minCc1 = 0; cLow.maxCc1 = 51; cLow.recommendedTrackDelayMs = -60;
    schemas::Cc1LayerSummary cHigh;
    cHigh.cc1 = 89; cHigh.minCc1 = 52; cHigh.maxCc1 = 127; cHigh.recommendedTrackDelayMs = -35;
    sum.cc1Layers = { cLow, cHigh };

    const auto rc = resolveLayerAwareDelayMs (sum, art, DemoRole::Sustain, 80, 90);
    EXPECT_DOUBLE_EQ (rc.delayMs, 35.0);
    EXPECT_EQ (rc.layerLabel, "CC1 52-127");
}

TEST (DemonstratorModelTest, SmartNoteSpeedSelection)
{
    using NS = audition::PhraseBuilderOptions::NoteSpeed;
    // At 92 BPM: 1 beat = 652 ms, 2 beats = 1304 ms
    EXPECT_EQ (chooseSmartNoteSpeed (50.0, DemoRole::Short, 92.0), NS::Quarter);
    EXPECT_EQ (chooseSmartNoteSpeed (19.0, DemoRole::Short, 92.0, 950.0), NS::Half);
    EXPECT_EQ (chooseSmartNoteSpeed (19.0, DemoRole::Short, 92.0, 1250.0), NS::Whole);
    EXPECT_EQ (chooseSmartNoteSpeed (49.0, DemoRole::Short, 92.0, 300.0, "Repetitions 1/4 triplet cluster wide"), NS::Half);
    EXPECT_EQ (chooseSmartNoteSpeed (280.0, DemoRole::Sustain, 92.0), NS::Half);
    EXPECT_EQ (chooseSmartNoteSpeed (550.0, DemoRole::Sustain, 92.0), NS::Whole);
    EXPECT_EQ (chooseSmartNoteSpeed (180.0, DemoRole::LegatoTransition, 92.0), NS::Quarter);
    EXPECT_EQ (chooseSmartNoteSpeed (250.0, DemoRole::LegatoTransition, 92.0), NS::Half);
}

TEST (DemonstratorModelTest, BoundedHistoryTenStepsBack)
{
    DemoHistory hist;
    for (int i = 0; i < 15; ++i)
    {
        DemoTuple t;
        t.cellId = "cell_" + std::to_string (i);
        hist.push (t);
    }
    EXPECT_EQ (hist.size(), DemoHistory::kMaxBackSteps + 1);
    EXPECT_EQ (hist.current().cellId, "cell_14");

    int steps = 0;
    while (hist.canGoBack())
    {
        hist.goBack();
        ++steps;
    }
    EXPECT_EQ (steps, static_cast<int> (DemoHistory::kMaxBackSteps));
    EXPECT_EQ (hist.current().cellId, "cell_4");

    EXPECT_TRUE (hist.canGoForward());
    EXPECT_EQ (hist.goForward().cellId, "cell_5");
}

TEST (DemonstratorModelTest, AppendReviewRecordCreatesAndAppendsYaml)
{
    const auto tmpFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("vstdelay_demo_test_review.yaml");
    tmpFile.deleteFile();

    DemoTuple t;
    t.library           = "TestLib";
    t.instrument        = "Solo Horn";
    t.instrumentId      = "solo_horn";
    t.articulation.name = "Legato";
    t.role              = DemoRole::LegatoTransition;
    t.cellId            = "legato__n67from60_up__v80__c1_80__c11_127__r0";
    t.velocity          = 80;
    t.cc1               = 80;
    t.cc11              = 127;
    t.pitch             = 67;
    t.startPitch        = 60;
    t.legatoInterval    = 7;
    t.directionUp       = true;
    t.aggregatedDelayMs = 85.0;
    t.cellDetectedDelayMs = 92.5;

    std::string err;
    ASSERT_TRUE (appendReviewRecord (tmpFile, t, DemoMode::CellViewer, 92.5, "cell_onset", "Feels late", err)) << err;
    ASSERT_TRUE (appendReviewRecord (tmpFile, t, DemoMode::ScaleAudition, 85.0, "beat_grid", "Second note", err)) << err;

    const auto root = io::YamlIO::load (tmpFile);
    ASSERT_TRUE (root.IsSequence());
    ASSERT_EQ (root.size(), 2u);
    EXPECT_EQ (root[0]["library"].as<std::string>(), "TestLib");
    EXPECT_EQ (root[0]["comment"].as<std::string>(), "Feels late");
    EXPECT_EQ (root[1]["mode"].as<std::string>(), "scale_audition");
    EXPECT_EQ (root[1]["comment"].as<std::string>(), "Second note");

    tmpFile.deleteFile();
}

}  // namespace
}  // namespace vstdelayest::demonstrator
