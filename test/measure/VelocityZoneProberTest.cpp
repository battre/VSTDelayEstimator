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

#include <limits>
#include <vector>

#include <audio_plugin/measure/VelocityZoneProber.h>
#include <audio_plugin/schemas/BatchPlan.h>

namespace
{
using namespace vstdelayest::measure;
}  // namespace

TEST (VelocityZoneProber, DetectsCssExpressiveFourZoneCurve)
{
    // Synthetic CSS Expressive 4-zone curve:
    //   Portamento: v10, v20 -> ~410 ms
    //   Slow:       v30, v45, v60 -> ~310 ms
    //   Medium:     v65, v75, v85, v95 -> ~235 ms
    //   Fast:       v101, v115, v127 -> ~150 ms
    const std::vector<VelocityZonePoint> points {
        { 10,  412.0, true },
        { 20,  408.0, true },
        { 30,  312.0, true },
        { 45,  310.0, true },
        { 60,  308.0, true },
        { 65,  237.0, true },
        { 75,  235.0, true },
        { 85,  234.0, true },
        { 95,  236.0, true },
        { 101, 152.0, true },
        { 115, 150.0, true },
        { 127, 148.0, true },
    };

    const auto zones = detectVelocityZones (points, 30.0);
    ASSERT_EQ (zones.size(), 4u);

    // Zone 1: Portamento (midpoint between 20 and 30 -> 25)
    EXPECT_EQ (zones[0].minVelocity, 1);
    EXPECT_EQ (zones[0].maxVelocity, 25);
    EXPECT_NEAR (zones[0].medianDelayMs, 410.0, 0.5);
    EXPECT_EQ (zones[0].sampleCount, 2);

    // Zone 2: Slow (midpoint between 60 and 65 -> 62)
    EXPECT_EQ (zones[1].minVelocity, 26);
    EXPECT_EQ (zones[1].maxVelocity, 62);
    EXPECT_NEAR (zones[1].medianDelayMs, 310.0, 0.5);
    EXPECT_EQ (zones[1].sampleCount, 3);

    // Zone 3: Medium (midpoint between 95 and 101 -> 98)
    EXPECT_EQ (zones[2].minVelocity, 63);
    EXPECT_EQ (zones[2].maxVelocity, 98);
    EXPECT_NEAR (zones[2].medianDelayMs, 235.5, 0.5);
    EXPECT_EQ (zones[2].sampleCount, 4);

    // Zone 4: Fast (extends to 127)
    EXPECT_EQ (zones[3].minVelocity, 99);
    EXPECT_EQ (zones[3].maxVelocity, 127);
    EXPECT_NEAR (zones[3].medianDelayMs, 150.0, 0.5);
    EXPECT_EQ (zones[3].sampleCount, 3);
}

TEST (VelocityZoneProber, FlatCurveCollapsesToSingleZone)
{
    const std::vector<VelocityZonePoint> points {
        { 10,  102.0, true },
        { 20,   98.0, true },
        { 30,  104.0, true },
        { 45,   96.0, true },
        { 60,  101.0, true },
        { 65,   99.0, true },
        { 75,  103.0, true },
        { 85,   97.0, true },
        { 95,  100.0, true },
        { 101, 105.0, true },
        { 115,  95.0, true },
        { 127, 100.0, true },
    };

    const auto zones = detectVelocityZones (points, 30.0);
    ASSERT_EQ (zones.size(), 1u);
    EXPECT_EQ (zones[0].minVelocity, 1);
    EXPECT_EQ (zones[0].maxVelocity, 127);
    EXPECT_NEAR (zones[0].medianDelayMs, 100.0, 1.0);
    EXPECT_EQ (zones[0].sampleCount, 12);
}

TEST (VelocityZoneProber, IgnoresInvalidNonFiniteAndUnsortedPoints)
{
    const std::vector<VelocityZonePoint> points {
        { 10,  0.0,                                      false },  // silent v10
        { 115, 150.0,                                    true  },
        { 45,  310.0,                                    true  },
        { 20,  std::numeric_limits<double>::quiet_NaN(), true  },  // non-finite
        { 60,  312.0,                                    true  },
        { 101, 148.0,                                    true  },
        { 0,   500.0,                                    true  },  // invalid velocity < 1
        { 128, 50.0,                                     true  },  // invalid velocity > 127
        { 30,  308.0,                                    true  },
    };

    const auto zones = detectVelocityZones (points, 30.0);
    ASSERT_EQ (zones.size(), 2u);

    EXPECT_EQ (zones[0].minVelocity, 1);
    EXPECT_EQ (zones[0].maxVelocity, 80);  // (60 + 101) / 2 = 80
    EXPECT_NEAR (zones[0].medianDelayMs, 310.0, 0.5);
    EXPECT_EQ (zones[0].sampleCount, 3);

    EXPECT_EQ (zones[1].minVelocity, 81);
    EXPECT_EQ (zones[1].maxVelocity, 127);
    EXPECT_NEAR (zones[1].medianDelayMs, 149.0, 0.5);
    EXPECT_EQ (zones[1].sampleCount, 2);
}

TEST (VelocityZoneProber, SuppressesCyclicRoundRobinSawtoothWhilePreservingRealEdgeZones)
{
    // Exact cyclic 2-RR alternation pattern seen on CSS Legato Marcato (~95 ms / ~148 ms):
    const std::vector<VelocityZonePoint> sawtooth {
        {  10, 100.0, true },
        {  20, 148.0, true },
        {  30,  95.0, true },
        {  45, 148.0, true },
        {  60,  95.0, true },
        {  65, 148.0, true },
        {  75,  95.0, true },
        {  85,  95.0, true },
        {  95,  95.0, true },
        { 101,  95.0, true },
        { 115,  95.0, true },
        { 127,  95.0, true },
    };
    const auto collapsed = detectVelocityZones (sawtooth, 30.0);
    ASSERT_EQ (collapsed.size(), 1u);
    EXPECT_EQ (collapsed[0].minVelocity, 1);
    EXPECT_EQ (collapsed[0].maxVelocity, 127);

    // Genuine monotonic single-point Portamento edge (v10=410) followed by Slow (310) & Med (235)
    // must still be preserved:
    const std::vector<VelocityZonePoint> realPortamento {
        {  10, 410.0, true },
        {  20, 310.0, true },
        {  30, 312.0, true },
        {  45, 308.0, true },
        {  60, 311.0, true },
        {  65, 235.0, true },
        {  85, 232.0, true },
        { 127, 236.0, true },
    };
    const auto preserved = detectVelocityZones (realPortamento, 30.0);
    ASSERT_EQ (preserved.size(), 3u);
    EXPECT_NEAR (preserved[0].medianDelayMs, 410.0, 0.5);
    EXPECT_NEAR (preserved[1].medianDelayMs, 310.5, 0.5);
    EXPECT_NEAR (preserved[2].medianDelayMs, 235.0, 0.5);
}

TEST (VelocityZoneProber, DetectsCleanSub30MsPlateausWithoutOverfitting)
{
    // 1. Clean 2-zone low-latency legato curve (~10.7 ms step right at 60 | 65):
    const std::vector<VelocityZonePoint> twoZoneLowLatency {
        {  10, 73.33, true }, {  20, 73.33, true }, {  30, 73.33, true },
        {  45, 73.33, true }, {  60, 73.33, true },
        {  65, 62.67, true }, {  75, 62.67, true }, {  85, 62.67, true },
        {  95, 62.67, true }, { 101, 62.67, true }, { 115, 62.67, true },
        { 127, 62.67, true },
    };
    const auto zLow = detectVelocityZones (twoZoneLowLatency, 30.0);
    ASSERT_EQ (zLow.size(), 2u);
    EXPECT_EQ (zLow[0].minVelocity, 1);
    EXPECT_EQ (zLow[0].maxVelocity, 62);
    EXPECT_NEAR (zLow[0].medianDelayMs, 73.33, 0.05);
    EXPECT_EQ (zLow[1].minVelocity, 63);
    EXPECT_EQ (zLow[1].maxVelocity, 127);
    EXPECT_NEAR (zLow[1].medianDelayMs, 62.67, 0.05);

    // 2. Three-zone curve where the 2nd->3rd step is 21.3 ms (< 30 ms):
    const std::vector<VelocityZonePoint> threeZoneMediumStep {
        {  10, 212.0,  true }, {  20, 206.67, true }, {  30, 206.67, true },
        {  45, 206.67, true }, {  60, 206.67, true },
        {  65, 164.0,  true }, {  75, 164.0,  true }, {  85, 164.0,  true },
        {  95, 164.0,  true },
        { 101, 142.67, true }, { 115, 142.67, true }, { 127, 142.67, true },
    };
    const auto zThree = detectVelocityZones (threeZoneMediumStep, 30.0);
    ASSERT_EQ (zThree.size(), 3u);
    EXPECT_EQ (zThree[0].maxVelocity, 62);
    EXPECT_EQ (zThree[1].maxVelocity, 98);
    EXPECT_EQ (zThree[2].maxVelocity, 127);
    EXPECT_NEAR (zThree[2].medianDelayMs, 142.67, 0.05);

    // 3. Single-point edge offset (~10.7 ms) must NOT split off a 1-point zone:
    const std::vector<VelocityZonePoint> singleEdgeJitter {
        {  10, 308.0,  true }, {  20, 297.33, true }, {  30, 297.33, true },
        {  45, 297.33, true }, {  60, 297.33, true },
        {  65, 222.67, true }, {  75, 222.67, true }, {  85, 222.67, true },
        {  95, 222.67, true },
        { 101, 132.0,  true }, { 115, 132.0,  true }, { 127, 132.0,  true },
    };
    const auto zEdge = detectVelocityZones (singleEdgeJitter, 30.0);
    ASSERT_EQ (zEdge.size(), 3u);
    EXPECT_EQ (zEdge[0].minVelocity, 1);
    EXPECT_EQ (zEdge[0].maxVelocity, 62);
    EXPECT_EQ (zEdge[0].sampleCount, 5);

    // 4. Single STFT-hop (5.33 ms) shift between plateaus must NOT split:
    const std::vector<VelocityZonePoint> oneHopShift {
        {  10, 62.67, true }, {  20, 62.67, true }, {  30, 62.67, true },
        {  45, 62.67, true }, {  60, 62.67, true },
        {  65, 20.0,  true }, {  75, 20.0,  true }, {  85, 20.0,  true },
        {  95, 20.0,  true }, { 101, 25.33, true }, { 115, 25.33, true },
        { 127, 25.33, true },
    };
    const auto zHop = detectVelocityZones (oneHopShift, 30.0);
    ASSERT_EQ (zHop.size(), 2u);
    EXPECT_EQ (zHop[0].maxVelocity, 62);
    EXPECT_EQ (zHop[1].maxVelocity, 127);

    // 5. Smooth linear ramp (4 ms per step) must NOT falsely staircase:
    const std::vector<VelocityZonePoint> smoothRamp {
        {  10, 100.0, true }, {  20, 96.0, true }, {  30, 92.0, true },
        {  45,  88.0, true }, {  60, 84.0, true }, {  65, 80.0, true },
        {  75,  76.0, true }, {  85, 72.0, true }, {  95, 68.0, true },
        { 101,  64.0, true }, { 115, 60.0, true }, { 127, 56.0, true },
    };
    const auto zRamp = detectVelocityZones (smoothRamp, 30.0);
    EXPECT_EQ (zRamp.size(), 1u);
}

TEST (VelocityZoneProber, BinarySearchRefinesExactIntegerBoundaries)
{
    const std::vector<int> coarseVels { 10, 20, 30, 45, 60, 65, 75, 85, 95, 101, 115, 127 };

    // 1. 4-zone curve with exact boundaries at 20|21, 64|65, 100|101:
    auto evalFourZone = [] (int v) -> VelocityZonePoint
    {
        if (v <= 20)  return { v, 410.0, true };
        if (v <= 64)  return { v, 297.33, true };
        if (v <= 100) return { v, 222.67, true };
        return { v, 132.0, true };
    };

    std::vector<VelocityZonePoint> pts4;
    for (const int v : coarseVels)
        pts4.push_back (evalFourZone (v));

    int probeCalls4 = 0;
    const auto refined4 = refineVelocityZoneBoundaries (
        pts4,
        [&] (int v) { ++probeCalls4; return evalFourZone (v); },
        30.0);

    ASSERT_EQ (refined4.size(), 4u);
    EXPECT_EQ (refined4[0].minVelocity, 1);
    EXPECT_EQ (refined4[0].maxVelocity, 20);
    EXPECT_EQ (refined4[1].minVelocity, 21);
    EXPECT_EQ (refined4[1].maxVelocity, 64);
    EXPECT_EQ (refined4[2].minVelocity, 65);
    EXPECT_EQ (refined4[2].maxVelocity, 100);
    EXPECT_EQ (refined4[3].minVelocity, 101);
    EXPECT_EQ (refined4[3].maxVelocity, 127);
    // 3 boundaries with gaps 10, 5, 6 -> <= 12 extra probes total
    EXPECT_GT (probeCalls4, 0);
    EXPECT_LE (probeCalls4, 12);
    // Points remain strictly sorted by velocity
    for (std::size_t i = 1; i < pts4.size(); ++i)
        EXPECT_LT (pts4[i - 1].velocity, pts4[i].velocity);

    // 2. Low-latency 2-zone sub-30ms plateau with exact boundary at 64|65:
    auto evalTwoZone = [] (int v) -> VelocityZonePoint
    {
        return { v, (v <= 64) ? 73.33 : 62.67, true };
    };
    std::vector<VelocityZonePoint> pts2;
    for (const int v : coarseVels)
        pts2.push_back (evalTwoZone (v));

    int probeCalls2 = 0;
    const auto refined2 = refineVelocityZoneBoundaries (
        pts2,
        [&] (int v) { ++probeCalls2; return evalTwoZone (v); },
        30.0);

    ASSERT_EQ (refined2.size(), 2u);
    EXPECT_EQ (refined2[0].minVelocity, 1);
    EXPECT_EQ (refined2[0].maxVelocity, 64);
    EXPECT_EQ (refined2[1].minVelocity, 65);
    EXPECT_EQ (refined2[1].maxVelocity, 127);
    EXPECT_LE (probeCalls2, 4);

    // 3. Flat 1-zone curve triggers ZERO extra probes:
    std::vector<VelocityZonePoint> ptsFlat;
    for (const int v : coarseVels)
        ptsFlat.push_back ({ v, 100.0, true });

    int probeCallsFlat = 0;
    const auto refinedFlat = refineVelocityZoneBoundaries (
        ptsFlat,
        [&] (int v) { ++probeCallsFlat; return VelocityZonePoint { v, 100.0, true }; },
        30.0);
    ASSERT_EQ (refinedFlat.size(), 1u);
    EXPECT_EQ (probeCallsFlat, 0);
}

TEST (VelocityZoneProber, RepresentativeVelocitiesMatchDetectedZones)
{
    // Empty & over-cap (> 5 zones) return empty so caller keeps defaults:
    EXPECT_TRUE (representativeVelocitiesForZones ({}).empty());
    EXPECT_TRUE (representativeVelocitiesForZones (std::vector<VelocityZoneBand> (6)).empty());

    // 1 zone (1..127) -> single midpoint [64]:
    const auto v1 = representativeVelocitiesForZones ({ { 1, 127, 46.7, 12 } });
    EXPECT_EQ (v1, (std::vector<int> { 64 }));

    // 2 zones (1..64, 65..127) -> [32, 96]:
    const auto v2 = representativeVelocitiesForZones ({
        {  1,  64, 73.3, 5 },
        { 65, 127, 62.7, 7 },
    });
    EXPECT_EQ (v2, (std::vector<int> { 32, 96 }));

    // 4 zones (1..20, 21..64, 65..100, 101..127) -> [10, 42, 82, 114]:
    const auto v4 = representativeVelocitiesForZones ({
        {   1,  20, 410.0, 2 },
        {  21,  64, 297.3, 4 },
        {  65, 100, 222.7, 4 },
        { 101, 127, 132.0, 3 },
    });
    EXPECT_EQ (v4, (std::vector<int> { 10, 42, 82, 114 }));
}

TEST (VelocityZoneProber, EmptyOrAllInvalidReturnsEmpty)
{
    EXPECT_TRUE (detectVelocityZones ({}).empty());
    EXPECT_TRUE (detectVelocityZones ({ { 10, 0.0, false }, { 64, 0.0, false } }).empty());
}

TEST (VelocityZoneProber, YamlPersistenceRoundTrip)
{
    const auto tmpDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("vstdelayest_vz_test_"
                                           + juce::String (juce::Random::getSystemRandom().nextInt64()));
    tmpDir.createDirectory();
    const auto yamlFile = tmpDir.getChildFile ("velocity_zones.yaml");

    // Missing file returns empty cleanly
    EXPECT_TRUE (loadVelocityZonesFile (yamlFile).empty());

    VelocityZoneProfile p;
    p.articulationKey  = "legato_espressivo";
    p.articulationName = "Legato Espressivo";
    p.probeNote        = 62;
    p.startNote        = 60;
    p.points = {
        { 10, 410.0, true },
        { 20, 405.0, true },
        { 60, 310.0, true },
        { 65, 235.0, true },
        { 127, 150.0, true },
    };
    p.zones = detectVelocityZones (p.points, 30.0);

    const std::vector<VelocityZoneProfile> saved { p };
    saveVelocityZonesFile (yamlFile, saved);
    ASSERT_TRUE (yamlFile.existsAsFile());

    const auto loaded = loadVelocityZonesFile (yamlFile);
    EXPECT_EQ (loaded, saved);

    tmpDir.deleteRecursively();
}

TEST (VelocityZoneProber, BatchInstrumentProbeVelocityZonesYamlRoundTrip)
{
    vstdelayest::schemas::BatchPlan plan;
    plan.name = "Test";
    vstdelayest::schemas::BatchInstrument inst;
    inst.id                 = "vln1";
    inst.projectDir         = "vln1";
    inst.probeVelocityZones = false;
    plan.instruments.push_back (inst);

    const auto yamlText = vstdelayest::schemas::batchPlanToYaml (plan);
    EXPECT_NE (yamlText.find ("probe_velocity_zones: false"), std::string::npos);

    const auto decoded = vstdelayest::schemas::batchPlanFromYaml (yamlText);
    ASSERT_EQ (decoded.instruments.size(), 1u);
    EXPECT_FALSE (decoded.instruments[0].probeVelocityZones);
}

TEST (VelocityZoneProber, AdaptiveClassifierDistinguishesFlatRampAndDiscreteZones)
{
    using vstdelayest::measure::VelocityZoneProber::VelocityModelKind;
    using vstdelayest::measure::VelocityZoneProber::classifyVelocityCurve;

    // 1. Flat / jittery curve -> Flat
    {
        const std::vector<VelocityZonePoint> pts {
            { 10, 68.0, true }, { 22, 74.0, true }, { 35, 69.0, true }, { 48, 76.0, true },
            { 60, 71.0, true }, { 72, 66.0, true }, { 85, 73.0, true }, { 98, 70.0, true },
            { 110, 75.0, true }, { 122, 69.0, true },
        };
        const auto m = classifyVelocityCurve (pts, 15.0);
        EXPECT_EQ (m.kind, VelocityModelKind::Flat);
    }

    // 2. Smooth linear ramp (y = 110 - 0.4 * v, 45 ms span) -> LinearRamp
    {
        const std::vector<VelocityZonePoint> pts {
            { 10, 106.0, true }, { 22, 101.2, true }, { 35, 96.0, true }, { 48, 90.8, true },
            { 60, 86.0, true },  { 72, 81.2, true },  { 85, 76.0, true }, { 98, 70.8, true },
            { 110, 66.0, true }, { 122, 61.2, true },
        };
        const auto m = classifyVelocityCurve (pts, 15.0);
        EXPECT_EQ (m.kind, VelocityModelKind::LinearRamp);
        EXPECT_NEAR (m.linearSlopeMsPerVel, -0.4, 0.02);
    }

    // 3. Sharp 2-zone step (16 ms jump between v72 and v85) -> Zones (2)
    {
        const std::vector<VelocityZonePoint> pts {
            { 10, 72.5, true }, { 22, 72.5, true }, { 35, 72.5, true }, { 48, 72.5, true },
            { 60, 72.5, true }, { 72, 71.5, true }, { 85, 56.5, true }, { 98, 56.5, true },
            { 110, 56.5, true }, { 122, 56.5, true },
        };
        const auto m = classifyVelocityCurve (pts, 15.0);
        EXPECT_EQ (m.kind, VelocityModelKind::Zones);
        ASSERT_EQ (m.zones.size(), 2u);
        EXPECT_EQ (m.zones[0].minVelocity, 1);
        EXPECT_EQ (m.zones[0].maxVelocity, 78);
        EXPECT_EQ (m.zones[1].minVelocity, 79);
        EXPECT_EQ (m.zones[1].maxVelocity, 127);
    }

    // 4. Sharp 3-zone step (120 ms / 90 ms / 60 ms) -> Zones (3)
    {
        const std::vector<VelocityZonePoint> pts {
            { 10, 120.0, true }, { 22, 121.0, true }, { 35, 119.5, true },
            { 48, 90.0, true },  { 60, 89.5, true },  { 72, 90.5, true },
            { 85, 60.0, true },  { 98, 60.5, true },  { 110, 59.5, true }, { 122, 60.0, true },
        };
        const auto m = classifyVelocityCurve (pts, 15.0);
        EXPECT_EQ (m.kind, VelocityModelKind::Zones);
        ASSERT_EQ (m.zones.size(), 3u);
    }
}

TEST (VelocityZoneProber, PairDelaysMsYamlRoundTrip)
{
    const auto tmpDir = juce::File::createTempFile ("vstdelayest_vz_pairdelays");
    tmpDir.deleteFile();
    ASSERT_TRUE (tmpDir.createDirectory().wasOk());
    const auto yamlFile = tmpDir.getChildFile ("velocity_zones.yaml");

    VelocityZoneProfile prof;
    prof.articulationKey  = "perf_legato";
    prof.articulationName = "Perf. Legato";
    prof.startNote        = 70;
    prof.probeNote        = 72;
    prof.points = {
        VelocityZonePoint { 2,  410.0, true, { 395.0, 410.0, 425.0 } },
        VelocityZonePoint { 83,  68.0, true, {  62.0,  68.0,  74.0 } },
        VelocityZonePoint { 127, 65.0, true }  // empty pairDelaysMs omitted cleanly
    };
    prof.zones = detectVelocityZones (prof.points, 30.0);

    saveVelocityZonesFile (yamlFile, { prof });
    const auto raw = yamlFile.loadFileAsString().toStdString();
    EXPECT_NE (raw.find ("pair_delays_ms"), std::string::npos);

    const auto loaded = loadVelocityZonesFile (yamlFile);
    ASSERT_EQ (loaded.size(), 1u);
    EXPECT_EQ (loaded[0], prof);
    EXPECT_EQ (loaded[0].points[0].pairDelaysMs, (std::vector<double> { 395.0, 410.0, 425.0 }));
    EXPECT_TRUE (loaded[0].points[2].pairDelaysMs.empty());

    tmpDir.deleteRecursively();
}

TEST (VelocityZoneProber, AttackZonesYamlRoundTrip)
{
    const auto tmpDir = juce::File::createTempFile ("vstdelayest_vz_attackzones");
    tmpDir.deleteFile();
    ASSERT_TRUE (tmpDir.createDirectory().wasOk());
    const auto yamlFile = tmpDir.getChildFile ("velocity_zones.yaml");

    VelocityZoneProfile prof;
    prof.articulationKey  = "legato_espressivo";
    prof.articulationName = "Legato Espressivo";
    prof.startNote        = 74;
    prof.probeNote        = 76;
    prof.points = {
        { 3, 233.0, true }, { 10, 233.0, true }, { 11, 324.0, true },
        { 64, 324.0, true }, { 65, 249.0, true }, { 100, 249.0, true },
        { 101, 159.0, true }, { 127, 159.0, true }
    };
    prof.zones = detectVelocityZones (prof.points, 30.0);
    prof.attackPoints = {
        { 3, 93.0, true }, { 37, 93.0, true }, { 64, 93.0, true },
        { 65, 62.0, true }, { 100, 62.0, true }, { 127, 57.0, true }
    };
    prof.attackZones = detectVelocityZones (prof.attackPoints, 15.0);

    ASSERT_EQ (prof.attackZones.size(), 2u);
    EXPECT_EQ (prof.attackZones[0].minVelocity, 1);
    EXPECT_EQ (prof.attackZones[0].maxVelocity, 64);
    EXPECT_EQ (prof.attackZones[1].minVelocity, 65);
    EXPECT_EQ (prof.attackZones[1].maxVelocity, 127);

    saveVelocityZonesFile (yamlFile, { prof });
    const auto raw = yamlFile.loadFileAsString().toStdString();
    EXPECT_NE (raw.find ("attack_points"), std::string::npos);
    EXPECT_NE (raw.find ("attack_zones"), std::string::npos);

    const auto loaded = loadVelocityZonesFile (yamlFile);
    ASSERT_EQ (loaded.size(), 1u);
    EXPECT_EQ (loaded[0], prof);

    tmpDir.deleteRecursively();
}

TEST (VelocityZoneProber, DisambiguateRampVsZonesSeparatesStepFromTrueRamp)
{
    using vstdelayest::measure::VelocityZoneProber::VelocityModelKind;
    using vstdelayest::measure::VelocityZoneProber::classifyVelocityCurve;
    using vstdelayest::measure::VelocityZoneProber::disambiguateRampVsZones;

    // 1. Stepped CSS Long-like patch (1-64: ~106 ms, 65-100: ~66 ms, 101-127: ~57 ms)
    //    with slight noise so coarse 11-point BIC initially picks LinearRamp.
    {
        auto trueStep = [] (int v) -> VelocityZonePoint
        {
            const double d = (v <= 64) ? 106.0 : ((v <= 100) ? 66.0 : 57.0);
            return VelocityZonePoint { v, d, true };
        };

        std::vector<VelocityZonePoint> pts {
            { 3, 114.0, true }, { 10, 109.0, true }, { 22, 104.0, true }, { 35, 98.0, true },
            { 48, 93.0, true }, { 60, 88.0, true },  { 72, 70.0, true },  { 85, 66.0, true },
            { 98, 62.0, true }, { 110, 57.0, true }, { 122, 53.0, true },
        };
        const auto coarse = classifyVelocityCurve (pts, 15.0);
        EXPECT_EQ (coarse.kind, VelocityModelKind::LinearRamp);

        int probeCalls = 0;
        const auto refined = disambiguateRampVsZones (
            pts,
            [&] (int v) { ++probeCalls; return trueStep (v); },
            15.0);

        EXPECT_GT (probeCalls, 0);
        EXPECT_LE (probeCalls, 4);
        EXPECT_EQ (refined.kind, VelocityModelKind::Zones);
        ASSERT_GE (refined.zones.size(), 2u);
        EXPECT_EQ (refined.zones[0].minVelocity, 1);
        EXPECT_EQ (refined.zones[0].maxVelocity, 64);
    }

    // 2. True continuous linear ramp stays LinearRamp after disambiguation.
    {
        auto trueRamp = [] (int v) -> VelocityZonePoint
        {
            return VelocityZonePoint { v, 110.0 - 0.4 * static_cast<double> (v), true };
        };

        std::vector<VelocityZonePoint> pts;
        for (const int v : { 3, 10, 22, 35, 48, 60, 72, 85, 98, 110, 122 })
            pts.push_back (trueRamp (v));

        const auto refined = disambiguateRampVsZones (pts, trueRamp, 15.0);
        EXPECT_EQ (refined.kind, VelocityModelKind::LinearRamp);
    }
}

TEST (VelocityZoneProber, PlateauRefinementRequiresCrossPairAgreement)
{
    // Exact Audio Imperia Solo Violin case: v1..63 is Rebowed (all 3 pairs at
    // ~110..127 ms), v64..127 is Slurred where 2 of 3 pairs stay completely
    // flat (158.7 and 217.3 ms) while only pair 0 shifts (148 -> 185 ms).
    // Must produce 2 zones (v1-63 and v64-127), NOT a phantom v64-70 split.
    const std::vector<VelocityZonePoint> soloViolin {
        {   3, 121.3, true, { 121.3, 126.7, 110.7 } },
        {  30, 121.3, true, { 121.3, 126.7, 110.7 } },
        {  60, 121.3, true, { 121.3, 126.7, 110.7 } },
        {  62, 121.3, true, { 121.3, 126.7, 110.7 } },
        {  63, 121.3, true, { 121.3, 126.7, 110.7 } },
        {  64, 158.7, true, { 148.0, 158.7, 217.3 } },
        {  65, 158.7, true, { 148.0, 158.7, 217.3 } },
        {  75, 190.7, true, { 190.7, 158.7, 217.3 } },
        {  85, 185.3, true, { 185.3, 158.7, 217.3 } },
        {  95, 185.3, true, { 185.3, 158.7, 217.3 } },
        { 115, 185.3, true, { 185.3, 158.7, 217.3 } },
        { 127, 185.3, true, { 185.3, 158.7, 217.3 } },
    };

    const auto zones = detectVelocityZones (soloViolin, 30.0);
    ASSERT_EQ (zones.size(), 2u);
    EXPECT_EQ (zones[0].minVelocity, 1);
    EXPECT_EQ (zones[0].maxVelocity, 63);
    EXPECT_EQ (zones[1].minVelocity, 64);
    EXPECT_EQ (zones[1].maxVelocity, 127);

    // Conversely, when >= 2 of 3 pairs genuinely shift by >= 10 ms in the same
    // direction, the sub-30 ms plateau split MUST still fire.
    const std::vector<VelocityZonePoint> realThreeZones {
        {   3, 121.3, true, { 121.3, 126.7, 110.7 } },
        {  63, 121.3, true, { 121.3, 126.7, 110.7 } },
        {  64, 158.7, true, { 148.0, 158.7, 190.0 } },
        {  65, 158.7, true, { 148.0, 158.7, 190.0 } },
        {  85, 185.3, true, { 185.3, 180.0, 217.3 } },
        { 115, 185.3, true, { 185.3, 180.0, 217.3 } },
    };
    const auto zones3 = detectVelocityZones (realThreeZones, 30.0);
    ASSERT_EQ (zones3.size(), 3u);
    EXPECT_EQ (zones3[0].maxVelocity, 63);
    EXPECT_EQ (zones3[1].minVelocity, 64);
    EXPECT_EQ (zones3[2].maxVelocity, 127);
}

TEST (VelocityZoneProber, DeterministicUnanimousPairShiftSplitsSub30MsPlateau)
{
    // Exact CSW Solo Flute Legato Expressive case: three 0-jitter plateaus
    // where v1..64 -> v65..100 shifts by +21.3 ms overall and ALL 3 pitch
    // pairs shift in the same direction ([+26.7, +5.3, +5.3] ms) even though
    // two pairs move by only 1 STFT hop (~5.3 ms).
    const std::vector<VelocityZonePoint> cswSoloFlute {
        {   3, 116.0, true, { 110.7, 116.0, 137.3 } },
        {  20, 116.0, true, { 110.7, 116.0, 137.3 } },
        {  45, 116.0, true, { 110.7, 116.0, 137.3 } },
        {  60, 116.0, true, { 110.7, 116.0, 137.3 } },
        {  65, 137.3, true, { 137.3, 121.3, 142.7 } },
        {  75, 137.3, true, { 137.3, 121.3, 142.7 } },
        {  85, 137.3, true, { 137.3, 121.3, 142.7 } },
        { 100, 137.3, true, { 137.3, 121.3, 142.7 } },
        { 101,  94.7, true, {  94.7,  84.0, 100.0 } },
        { 115,  94.7, true, {  94.7,  84.0, 100.0 } },
        { 127,  94.7, true, {  94.7,  84.0, 100.0 } },
    };

    const auto zones = detectVelocityZones (cswSoloFlute, 30.0);
    ASSERT_EQ (zones.size(), 3u);
    EXPECT_EQ (zones[0].minVelocity,   1);
    EXPECT_EQ (zones[0].maxVelocity,  62);  // coarse midpoint of 60..65 before binary refinement
    EXPECT_EQ (zones[1].minVelocity,  63);
    EXPECT_EQ (zones[1].maxVelocity, 100);
    EXPECT_EQ (zones[2].minVelocity, 101);
    EXPECT_EQ (zones[2].maxVelocity, 127);
}
