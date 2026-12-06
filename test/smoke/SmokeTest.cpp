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
// Smoke test.
//
// Confirms the test executable links against the audio_plugin module
// (transitively pulling in JUCE + yaml-cpp), the JUCE GUI initialiser in
// test/main.cpp boots cleanly, and trivial JUCE / yaml-cpp / std calls
// work end-to-end.

#include <gtest/gtest.h>

#include <audio_plugin/audio_plugin.h>

TEST (Smoke, JuceStringRoundTrip)
{
    const juce::String s { "VST Delay Estimator" };
    EXPECT_EQ (s.length(), 19);
    EXPECT_TRUE (s.startsWith ("VST"));
}

TEST (Smoke, YamlCppRoundTrip)
{
    YAML::Node node;
    node["schema"] = "vstdelay/smoke/v1";
    node["count"]  = 42;

    const std::string emitted = YAML::Dump (node);
    const YAML::Node  parsed  = YAML::Load (emitted);

    EXPECT_EQ (parsed["schema"].as<std::string>(), "vstdelay/smoke/v1");
    EXPECT_EQ (parsed["count"].as<int>(),          42);
}
