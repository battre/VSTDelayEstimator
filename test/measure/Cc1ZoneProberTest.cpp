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

#include <audio_plugin/measure/Cc1ZoneProber.h>
#include <audio_plugin/schemas/InstrumentSummary.h>

namespace
{

using vstdelayest::measure::Cc1ZoneBand;
using vstdelayest::measure::Cc1ZonePoint;
using vstdelayest::measure::Cc1ZoneProfile;
using vstdelayest::measure::Cc1ZoneProber::Cc1ModelKind;
using vstdelayest::measure::Cc1ZoneProber::classifyCc1Curve;

TEST (Cc1ZoneProber, ClassifiesDiscreteTwoZoneSwitch)
{
    // Simulates Sinphonica Perf. Short: 23 ms for CC1 <= 63, 42 ms for CC1 >= 64
    const std::vector<Cc1ZonePoint> pts = {
        {   1, 23.0, true },
        {  12, 23.5, true },
        {  24, 22.8, true },
        {  36, 23.2, true },
        {  48, 23.1, true },
        {  60, 23.4, true },
        {  72, 42.0, true },
        {  84, 41.5, true },
        {  96, 42.2, true },
        { 110, 41.8, true },
        { 127, 42.1, true },
    };

    const auto res = classifyCc1Curve (pts, 10.0);
    EXPECT_EQ (res.kind, Cc1ModelKind::Zones);
    ASSERT_EQ (res.zones.size(), 2u);
    EXPECT_EQ (res.zones[0].minCc1, 0);
    EXPECT_GE (res.zones[0].maxCc1, 60);
    EXPECT_LE (res.zones[0].maxCc1, 71);
    EXPECT_EQ (res.zones[1].minCc1, res.zones[0].maxCc1 + 1);
    EXPECT_EQ (res.zones[1].maxCc1, 127);

    const auto reps = vstdelayest::measure::representativeCc1ValuesForZones (res.zones);
    ASSERT_EQ (reps.size(), 2u);
    EXPECT_GT (reps[0], 0);
    EXPECT_LT (reps[0], res.zones[0].maxCc1);
    EXPECT_GT (reps[1], res.zones[1].minCc1);
}

TEST (Cc1ZoneProber, ClassifiesFlatCurveAndLinearRamp)
{
    const std::vector<Cc1ZonePoint> flat = {
        { 1, 30.0, true }, { 24, 31.0, true }, { 48, 29.5, true },
        { 72, 30.5, true }, { 96, 30.0, true }, { 127, 31.0, true },
    };
    EXPECT_EQ (classifyCc1Curve (flat, 10.0).kind, Cc1ModelKind::Flat);

    const std::vector<Cc1ZonePoint> ramp = {
        {   1, 100.0, true },
        {  12,  95.0, true },
        {  24,  89.0, true },
        {  36,  83.0, true },
        {  48,  77.0, true },
        {  60,  71.0, true },
        {  72,  65.0, true },
        {  84,  59.0, true },
        {  96,  53.0, true },
        { 110,  46.0, true },
        { 127,  38.0, true },
    };
    const auto rampRes = classifyCc1Curve (ramp, 10.0);
    EXPECT_EQ (rampRes.kind, Cc1ModelKind::LinearRamp);
    EXPECT_LT (rampRes.linearSlopeMsPerCc1, -0.3);
}

TEST (Cc1ZoneProber, YamlPersistenceRoundTrip)
{
    Cc1ZoneProfile prof;
    prof.articulationKey  = "perfshort";
    prof.articulationName = "Perf. Short";
    prof.probeNote        = 60;
    prof.startNote        = 60;
    prof.points           = { { 1, 24.0, true }, { 64, 45.0, true }, { 127, 45.5, true } };
    prof.zones            = { { 0, 63, 24.0, 6 }, { 64, 127, 45.2, 5 } };

    const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("cc1_zone_prober_test.yaml");
    tmp.deleteFile();
    vstdelayest::measure::saveCc1ZonesFile (tmp, { prof });
    const auto loaded = vstdelayest::measure::loadCc1ZonesFile (tmp);
    tmp.deleteFile();

    ASSERT_EQ (loaded.size(), 1u);
    EXPECT_EQ (loaded[0], prof);
}

TEST (Cc1ZoneProber, InstrumentSummaryCc1LayersYamlRoundTrip)
{
    vstdelayest::schemas::InstrumentSummary sum;
    sum.id         = "test_inst";
    sum.instrument = "Test Strings";
    vstdelayest::schemas::ArticulationSummary art;
    art.name = "Perf. Short";
    art.type = vstdelayest::schemas::ArticulationType::Short;
    art.cc1Layers = {
        { 32,  0,  63, -24, 24.0, 21.0, 27.0, 8.0, 60 },
        { 96, 64, 127, -45, 45.0, 42.0, 48.0, 9.0, 60 },
    };
    sum.articulations.push_back (art);

    const YAML::Node node (sum);
    const auto decoded = node.as<vstdelayest::schemas::InstrumentSummary>();
    ASSERT_EQ (decoded.articulations.size(), 1u);
    EXPECT_EQ (decoded.articulations[0].cc1Layers, art.cc1Layers);
}

}  // namespace
