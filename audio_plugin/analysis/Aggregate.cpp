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
#include "Aggregate.h"

#include <algorithm>
#include <map>

namespace vstdelayest::analysis
{

namespace
{

/** Linear-interpolated percentile of @a sorted at quantile @a q in [0, 1].
 *  Returns 0 for an empty input. */
double percentile (const std::vector<double>& sorted, double q)
{
    if (sorted.empty())
        return 0.0;
    if (sorted.size() == 1)
        return sorted.front();
    const double pos = q * static_cast<double> (sorted.size() - 1);
    const auto   lo  = static_cast<std::size_t> (std::floor (pos));
    const auto   hi  = static_cast<std::size_t> (std::ceil  (pos));
    const double fr  = pos - static_cast<double> (lo);
    return sorted[lo] + fr * (sorted[hi] - sorted[lo]);
}

}  // namespace

double ArticulationAggregate::velocitySpreadMs() const noexcept
{
    if (perVelocity.size() < 2)
        return 0.0;
    double lo = perVelocity.front().medianMs;
    double hi = lo;
    for (const auto& b : perVelocity)
    {
        lo = std::min (lo, b.medianMs);
        hi = std::max (hi, b.medianMs);
    }
    return hi - lo;
}

ArticulationAggregate aggregateArticulation (
    const std::vector<std::pair<int, double>>& velocityMsSamples)
{
    ArticulationAggregate out;

    // Bucket by velocity.  std::map keeps velocities in ascending order.
    std::map<int, std::vector<double>> byVel;
    std::vector<double> all;
    all.reserve (velocityMsSamples.size());
    for (const auto& [vel, ms] : velocityMsSamples)
    {
        byVel[vel].push_back (ms);
        all.push_back (ms);
    }

    for (auto& [vel, samples] : byVel)
    {
        std::sort (samples.begin(), samples.end());
        VelocityBucket b;
        b.velocity = vel;
        b.n        = static_cast<int> (samples.size());
        b.medianMs = percentile (samples, 0.5);
        b.q1Ms     = percentile (samples, 0.25);
        b.q3Ms     = percentile (samples, 0.75);
        out.perVelocity.push_back (b);
    }

    std::sort (all.begin(), all.end());
    out.totalN          = static_cast<int> (all.size());
    out.overallMedianMs = percentile (all, 0.5);
    out.overallQ1Ms     = percentile (all, 0.25);
    out.overallQ3Ms     = percentile (all, 0.75);
    return out;
}

}  // namespace vstdelayest::analysis
