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
#pragma once

#include <vector>

namespace vstdelayest::analysis
{

/** Aggregate statistics for one (articulation × velocity) bucket. */
struct VelocityBucket
{
    int    velocity      { 0 };
    int    n             { 0 };
    double medianMs      { 0.0 };
    double q1Ms          { 0.0 };
    double q3Ms          { 0.0 };

    [[nodiscard]] double iqrMs() const noexcept { return q3Ms - q1Ms; }
};

/** Aggregate over all cells of one articulation. */
struct ArticulationAggregate
{
    /** One entry per distinct velocity, sorted ascending. */
    std::vector<VelocityBucket> perVelocity;

    int    totalN          { 0 };
    double overallMedianMs { 0.0 };
    double overallQ1Ms     { 0.0 };
    double overallQ3Ms     { 0.0 };

    [[nodiscard]] double overallIqrMs() const noexcept { return overallQ3Ms - overallQ1Ms; }

    /** max(per-velocity median) − min(per-velocity median), in ms.
     *  0 if there's only one (or zero) velocity bucket. */
    [[nodiscard]] double velocitySpreadMs() const noexcept;
};

/** Compute aggregates from a flat list of `(velocity, metric_ms)` samples.
 *  Buckets samples by velocity, computes per-bucket and overall median +
 *  IQR via rank-based percentiles. */
[[nodiscard]] ArticulationAggregate aggregateArticulation (
    const std::vector<std::pair<int, double>>& velocityMsSamples);

}  // namespace vstdelayest::analysis
