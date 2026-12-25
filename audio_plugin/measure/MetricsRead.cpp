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
#include "MetricsRead.h"

namespace vstdelayest::measure
{

analysis::CellMetricsRead toMetricsRead (const CellMetrics& m)
{
    analysis::CellMetricsRead r;
    r.threshold                 = m.timeToThresholdMs;
    r.peak                      = m.timeToPeakMs;
    r.ninetyPct                 = m.timeToNinetyPctSustainMs;
    r.pitch                     = m.timeToPitchArrivalMs;
    r.onsetByDetector           = m.onsetMsByDetector;
    r.legatoOnsetByDetector     = m.legatoOnsetMsByDetector;
    r.sustainOnsetByDetector    = m.sustainOnsetMsByDetector;
    if (m.sustainLevelDbfs.has_value())
        r.sustainLevelDbfs = static_cast<double> (*m.sustainLevelDbfs);
    if (m.peakDbfs.has_value())
        r.peakDbfs = static_cast<double> (*m.peakDbfs);
    r.timeToSilenceMs           = m.timeToSilenceMs;
    r.postAttackPitchConfidence = m.postAttackPitchConfidence;
    return r;
}

}  // namespace vstdelayest::measure
