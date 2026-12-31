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

#include <set>
#include <vector>

#include <audio_plugin/measure/RangeProber.h>

using namespace vstdelayest::measure::RangeProber;

namespace
{
std::vector<int> span (int lo, int hi)
{
    std::vector<int> v;
    for (int n = lo; n <= hi; ++n)
        v.push_back (n);
    return v;
}
}  // namespace

TEST (RangeProberRefine, ContiguousRangeFindsEdges)
{
    const auto audible = [] (int n) { return n >= 45 && n <= 51; };
    EXPECT_EQ (refineLowBoundary (span (43, 48), audible), 45);
    EXPECT_EQ (refineHighBoundary (span (48, 53), audible), 51);
}

TEST (RangeProberRefine, SparseMappingDoesNotCollapseOntoSeed)
{
    // Phrase patch with only white keys mapped above the seed (48 = C3):
    // 49, 51 silent; 50, 52, 53 audible.  A binary search over 48..53 probes
    // 51 first, sees silence and collapses the range to 48.
    const std::set<int> mapped { 48, 50, 52, 53 };
    const auto audible = [&] (int n) { return mapped.count (n) > 0; };
    EXPECT_EQ (refineHighBoundary (span (48, 53), audible), 53);

    const std::set<int> mappedLow { 43, 45, 47, 48 };
    const auto audibleLow = [&] (int n) { return mappedLow.count (n) > 0; };
    EXPECT_EQ (refineLowBoundary (span (43, 48), audibleLow), 43);
}

TEST (RangeProberRefine, SeedOnlyWhenNothingElseAudible)
{
    const auto audible = [] (int n) { return n == 48; };
    EXPECT_EQ (refineHighBoundary (span (48, 53), audible), 48);
    EXPECT_EQ (refineLowBoundary (span (43, 48), audible), 48);
}

TEST (RangeProberRefine, LongGapsStillUseBinarySearch)
{
    int probes = 0;
    const auto audible = [&] (int n) { ++probes; return n >= 10; };
    EXPECT_EQ (refineLowBoundary (span (0, 24), audible), 10);
    EXPECT_LE (probes, 6);
}

TEST (RangeProberRefine, EmptyCandidates)
{
    const auto audible = [] (int) { return true; };
    EXPECT_EQ (refineLowBoundary ({}, audible), -1);
    EXPECT_EQ (refineHighBoundary ({}, audible), -1);
}
