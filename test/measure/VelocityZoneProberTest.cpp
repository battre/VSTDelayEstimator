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
