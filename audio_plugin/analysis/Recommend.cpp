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
#include "Recommend.h"

#include <cmath>

#include "../io/YamlIO.h"

namespace vstdelayest::analysis
{

namespace
{

int negateAndRoundToMs (double ms) noexcept
{
    return -static_cast<int> (std::lround (ms));
}

}  // namespace

Recommendation computeRecommendation (const ArticulationAggregate& agg,
                                        const Thresholds&            t)
{
    Recommendation rec;
    if (agg.totalN == 0)
        return rec;

    rec.recommendedTrackDelayMs = negateAndRoundToMs (agg.overallMedianMs);

    if (agg.velocitySpreadMs() > t.velocitySpreadThresholdMs)
    {
        for (const auto& b : agg.perVelocity)
            rec.recommendedTrackDelayMsByVelocity.emplace (
                b.velocity, negateAndRoundToMs (b.medianMs));
    }
    return rec;
}

void writeBackRecommendation (const juce::File& path, const Recommendation& rec)
{
    io::YamlIO::mutate (path, [&] (YAML::Node& n)
    {
        n["recommended_track_delay_ms"] = rec.recommendedTrackDelayMs;

        // Always rewrite the per-velocity field so re-analyses with a small
        // spread clear stale entries from a previous high-spread run.
        if (rec.recommendedTrackDelayMsByVelocity.empty())
        {
            n.remove ("recommended_track_delay_ms_by_velocity");
        }
        else
        {
            YAML::Node m (YAML::NodeType::Map);
            for (const auto& [vel, delay] : rec.recommendedTrackDelayMsByVelocity)
                m[vel] = delay;
            n["recommended_track_delay_ms_by_velocity"] = m;
        }
    });
}

}  // namespace vstdelayest::analysis
