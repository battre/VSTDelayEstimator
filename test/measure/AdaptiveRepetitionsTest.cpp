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

#include <optional>
#include <string>
#include <vector>

#include "measure/AdaptiveRepetitions.h"
#include "measure/Cell.h"

namespace
{

using namespace vstdelayest::measure;

Cell makeCell (const std::string& artName, int burstIdx, int repIdx, bool warmup = false)
{
    Cell c;
    c.articulationName = artName;
    c.midiNote         = 48 + (burstIdx % 40);
    c.velocity         = 40 + (burstIdx / 40) * 30;
    c.cc1              = 80;
    c.cc11             = 127;
    c.repetitionIndex  = repIdx;
    c.isWarmup         = warmup;
    return c;
}

TEST (AdaptiveRepetitions, ReducesAfterIdenticalPilot)
{
    AdaptiveRepetitionParams params;
    params.pilotBursts    = 8;
    params.spotCheckEvery = 10;
    params.identicalTolMs = 0.5;

    AdaptiveRepetitionController ctrl (
        params,
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 4; });

    int rendered = 0;
    int pruned   = 0;

    for (int b = 0; b < 30; ++b)
    {
        const double onset = 60.0 + (b % 5) * 3.0;
        for (int r = 0; r < 4; ++r)
        {
            const auto cell = makeCell ("Perf Legato", b, r);
            const bool keep = ctrl.shouldRender (cell);
            if (b < 8)
            {
                EXPECT_TRUE (keep) << "pilot burst " << b << " rep " << r;
            }
            else
            {
                const int j = b - 8;
                const bool isSpot = (j == 9 || j == 19);
                const bool expected = (r == 0) || (isSpot && r == 1);
                EXPECT_EQ (keep, expected) << "burst " << b << " (j=" << j << ") rep " << r;
            }

            if (keep)
            {
                ++rendered;
                ctrl.recordResult (cell, onset, 50.0 + r * 5.0);
            }
            else
            {
                ++pruned;
            }
        }
    }
    ctrl.finalize();

    EXPECT_EQ (pruned, 22 * 3 - 2);  // 64
    EXPECT_EQ (rendered, 30 * 4 - 64);

    const auto snap = ctrl.snapshot();
    ASSERT_EQ (snap.count ("Perf Legato"), 1u);
    const auto& st = snap.at ("Perf Legato");
    EXPECT_EQ (st.decision, RepDecision::Reduced);
    EXPECT_EQ (st.pilotSeen, 8);
    EXPECT_EQ (st.pilotIdentical, 8);
    EXPECT_EQ (st.spotChecks, 2);
    EXPECT_EQ (st.spotCheckFailures, 0);
    EXPECT_EQ (st.pruned, 64);
    ASSERT_EQ (st.attackSpreadsMs.size(), 2u);
    EXPECT_DOUBLE_EQ (st.attackSpreadsMs[0], 5.0);
    EXPECT_DOUBLE_EQ (*medianAttackSpreadMs (st), 5.0);
}

TEST (AdaptiveRepetitions, KeepsWhenPilotVaries)
{
    AdaptiveRepetitionController ctrl (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 4; });

    for (int b = 0; b < 15; ++b)
    {
        for (int r = 0; r < 4; ++r)
        {
            const auto cell = makeCell ("Sustain", b, r);
            EXPECT_TRUE (ctrl.shouldRender (cell)) << "burst " << b << " rep " << r;
            // Pilot burst 3 varies by 3 ms
            const double val = (b == 3 && r == 2) ? 73.0 : 70.0;
            ctrl.recordResult (cell, val);
        }
    }
    ctrl.finalize();

    const auto st = ctrl.snapshot().at ("Sustain");
    EXPECT_EQ (st.decision, RepDecision::Kept);
    EXPECT_EQ (st.pilotSeen, 8);
    EXPECT_EQ (st.pilotIdentical, 7);
    EXPECT_EQ (st.pruned, 0);
}

TEST (AdaptiveRepetitions, RevertsOnSpotCheckFailure)
{
    AdaptiveRepetitionController ctrl (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 4; });

    for (int b = 0; b < 25; ++b)
    {
        for (int r = 0; r < 4; ++r)
        {
            const auto cell = makeCell ("Legato", b, r);
            const bool keep = ctrl.shouldRender (cell);

            if (b >= 18)  // after j=9 (burst 17) failed spot check
            {
                EXPECT_TRUE (keep) << "post-revert burst " << b << " rep " << r;
            }

            if (keep)
            {
                // Spot check at b=17 (j=9) differs by 5 ms between r=0 and r=1
                const double val = (b == 17 && r == 1) ? 75.0 : 70.0;
                ctrl.recordResult (cell, val);
            }
        }
    }
    ctrl.finalize();

    const auto st = ctrl.snapshot().at ("Legato");
    EXPECT_EQ (st.decision, RepDecision::Reverted);
    EXPECT_EQ (st.spotChecks, 1);
    EXPECT_EQ (st.spotCheckFailures, 1);
    EXPECT_EQ (st.revertedAtBurst, 18);
    EXPECT_EQ (st.pruned, 9 * 3 + 2);  // bursts 8..16 pruned 3 each + burst 17 pruned 2
}

TEST (AdaptiveRepetitions, SilentBurstsIgnored)
{
    AdaptiveRepetitionController ctrl (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 3; });

    // First 3 bursts are silent (all nullopt) -> must NOT count toward K=8.
    // Next 8 bursts (b=3..10) are identical -> triggers Reduced at b=11.
    for (int b = 0; b < 13; ++b)
    {
        for (int r = 0; r < 3; ++r)
        {
            const auto cell = makeCell ("Art", b, r);
            const bool keep = ctrl.shouldRender (cell);
            if (b < 11)
                EXPECT_TRUE (keep) << "burst " << b << " rep " << r;
            else
                EXPECT_EQ (keep, r == 0) << "burst " << b << " rep " << r;

            if (keep)
            {
                if (b < 3)
                    ctrl.recordResult (cell, std::nullopt);
                else
                    ctrl.recordResult (cell, 55.0);
            }
        }
    }
    ctrl.finalize();

    const auto st = ctrl.snapshot().at ("Art");
    EXPECT_EQ (st.decision, RepDecision::Reduced);
    EXPECT_EQ (st.pilotSeen, 8);
    EXPECT_EQ (st.pilotIdentical, 8);
    EXPECT_EQ (st.pruned, 4);
}

TEST (AdaptiveRepetitions, WarmupsAlwaysRendered)
{
    AdaptiveRepetitionController ctrl (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 3; });

    for (int b = 0; b < 12; ++b)
    {
        const auto warmup = makeCell ("Art", b, 0, /*warmup*/ true);
        EXPECT_TRUE (ctrl.shouldRender (warmup));
        ctrl.recordResult (warmup, 999.0);  // ignored

        for (int r = 0; r < 3; ++r)
        {
            const auto cell = makeCell ("Art", b, r);
            if (ctrl.shouldRender (cell))
                ctrl.recordResult (cell, 50.0);
        }
    }
    ctrl.finalize();

    // Even after Reduced, warmups are always rendered.
    EXPECT_TRUE (ctrl.shouldRender (makeCell ("Art", 20, 2, /*warmup*/ true)));
    EXPECT_EQ (ctrl.snapshot().at ("Art").decision, RepDecision::Reduced);
}

TEST (AdaptiveRepetitions, DisabledWhenRepsIsOneOrByConfig)
{
    AdaptiveRepetitionController oneRep (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 1; });

    for (int b = 0; b < 12; ++b)
    {
        const auto cell = makeCell ("OneRep", b, 0);
        EXPECT_TRUE (oneRep.shouldRender (cell));
        oneRep.recordResult (cell, 50.0);
    }
    EXPECT_EQ (oneRep.snapshot().at ("OneRep").decision, RepDecision::Disabled);

    AdaptiveRepetitionController disabledCfg (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return false; },
        [] (const std::string&) { return 4; });

    for (int b = 0; b < 12; ++b)
    {
        for (int r = 0; r < 4; ++r)
        {
            const auto cell = makeCell ("Off", b, r);
            EXPECT_TRUE (disabledCfg.shouldRender (cell));
            disabledCfg.recordResult (cell, 50.0);
        }
    }
    EXPECT_EQ (disabledCfg.snapshot().at ("Off").decision, RepDecision::Disabled);
    EXPECT_EQ (disabledCfg.snapshot().at ("Off").pruned, 0);
}

TEST (AdaptiveRepetitions, RestoreResumesState)
{
    AdaptiveRepetitionController ctrl1 (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 4; });

    // Run 12 bursts on ctrl1 (8 pilot + 4 reduced)
    for (int b = 0; b < 12; ++b)
    {
        for (int r = 0; r < 4; ++r)
        {
            const auto cell = makeCell ("Legato", b, r);
            if (ctrl1.shouldRender (cell))
                ctrl1.recordResult (cell, 60.0);
        }
    }
    ctrl1.finalize();
    const auto snap = ctrl1.snapshot();

    // Round-trip through YAML file on disk as well
    const auto tmpFile = juce::File::createTempFile ("vstdelayest_adaptive_reps.yaml");
    saveAdaptiveRepetitionsFile (tmpFile, snap);
    const auto loaded = loadAdaptiveRepetitionsFile (tmpFile);
    tmpFile.deleteFile();
    EXPECT_EQ (loaded, snap);

    // Restore into ctrl2 and run bursts 12..29; compare against a fresh uninterrupted ctrlRef
    AdaptiveRepetitionController ctrl2 (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 4; });
    ctrl2.restore (loaded);

    AdaptiveRepetitionController ctrlRef (
        AdaptiveRepetitionParams {},
        [] (const std::string&) { return true; },
        [] (const std::string&) { return 4; });

    for (int b = 0; b < 30; ++b)
    {
        for (int r = 0; r < 4; ++r)
        {
            const auto cell = makeCell ("Legato", b, r);
            const bool keepRef = ctrlRef.shouldRender (cell);
            if (keepRef)
                ctrlRef.recordResult (cell, 60.0);

            if (b >= 12)
            {
                const bool keep2 = ctrl2.shouldRender (cell);
                EXPECT_EQ (keep2, keepRef) << "burst " << b << " rep " << r;
                if (keep2)
                    ctrl2.recordResult (cell, 60.0);
            }
        }
    }
    ctrl2.finalize();
    ctrlRef.finalize();
    EXPECT_EQ (ctrl2.snapshot(), ctrlRef.snapshot());
}

}  // namespace
