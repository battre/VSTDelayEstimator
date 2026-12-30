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
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

namespace vstdelayest::analysis
{

namespace
{
namespace aggregate_detail
{

constexpr int    kMinOutlierSampleCount    = 4;
constexpr double kModifiedZScale           = 0.6745;
constexpr double kModifiedZThreshold       = 3.5;
/** Minimum absolute deviation from the raw median before any sample can be
 *  flagged as an outlier (across MAD, Tukey IQR, and zero-dispersion paths).
 *  Prevents ultra-tight quantized/percussive clusters (e.g. MAD = 1 ms on
 *  Bartok pizzicato) from over-filtering normal ±7–14 ms timing variation
 *  while remaining monotonic with the zero-dispersion threshold. */
constexpr double kMinOutlierDeviationMs    = 15.0;
/** Zero-dispersion fallback (MAD == 0 && IQR == 0): only flag genuine glitches
 *  (>= ~3 STFT hops away) so quantized distributions preserve their true SD/IQR. */
constexpr double kZeroDispersionOutlierMs  = kMinOutlierDeviationMs;
constexpr int    kLowSampleCountThreshold = 5;
constexpr double kWideCiThresholdMs       = 15.0;
constexpr int    kExactBinomialMaxN              = 60;
constexpr double kLowPitchConfidenceThreshold    = 0.65;
constexpr int    kMinVelocityTierBucketN         = 2;
constexpr double kVelocityTieredSpreadThresholdMs = 15.0;
constexpr double kVelocityTieredUnconditionalMs   = 30.0;
constexpr double kOctaveMedianDivergenceMs       = 25.0;
constexpr double kOctaveIqrDivergenceMinMs       = 30.0;
constexpr double kOctaveIqrDivergenceFactor      = 2.0;

// WP A constants
constexpr double kIdenticalRepToleranceMs        = 0.5;
constexpr double kDedupIdenticalShare            = 0.9;
constexpr int    kMinDedupGroups                 = 3;
constexpr int    kMinStratumN                    = 6;
constexpr int    kMinZoneUniqueN                 = 6;
constexpr double kZoneGapMinMs                   = 30.0;
constexpr double kMadnScale                      = 1.4826;

std::optional<int> resolveAbsInterval (const ArticulationSample& s) noexcept
{
    if (s.legatoInterval.has_value())
        return std::abs (*s.legatoInterval);
    if (s.midiNote.has_value() && s.startMidiNote.has_value())
        return std::abs (*s.midiNote - *s.startMidiNote);
    return std::nullopt;
}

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

double computeMadn (const std::vector<double>& sortedInliers)
{
    if (sortedInliers.size() < 2)
        return 0.0;
    const double med = percentile (sortedInliers, 0.5);
    std::vector<double> absDevs;
    absDevs.reserve (sortedInliers.size());
    for (const double v : sortedInliers)
        absDevs.push_back (std::abs (v - med));
    std::sort (absDevs.begin(), absDevs.end());
    return kMadnScale * percentile (absDevs, 0.5);
}

/** Distribution-free 95% binomial order-statistic confidence interval for the
 *  median of @a sorted.
 *
 *  For n <= 60, computes exact cumulative binomial probabilities
 *  P(Bin(n, 0.5) <= L) <= 0.025.  For n > 60, uses the continuity-corrected
 *  normal approximation L = floor((n - 1)/2 - 1.96 * sqrt(n)/2).  Clamps to
 *  [sorted.front(), sorted.back()] for very small n (n < 6) where even
 *  [min, max] has < 95% coverage. */
std::pair<double, double> medianCi95 (const std::vector<double>& sorted)
{
    const auto n = static_cast<int> (sorted.size());
    if (n == 0)
        return { 0.0, 0.0 };
    if (n == 1)
        return { sorted.front(), sorted.front() };

    int loIdx = 0;
    if (n <= kExactBinomialMaxN)
    {
        // Find the largest 0-based index L such that P(Bin(n, 0.5) <= L) <= 0.025.
        // Coverage of [sorted[L], sorted[n - 1 - L]] is 1 - 2 * P(Bin(n, 0.5) <= L).
        double pmf = std::ldexp (1.0, -n);
        double cdf = pmf;
        int bestL = -1;
        const int half = (n - 1) / 2;
        for (int k = 0; k <= half; ++k)
        {
            if (cdf <= 0.025 + 1e-12)
                bestL = k;
            else
                break;
            pmf *= static_cast<double> (n - k) / static_cast<double> (k + 1);
            cdf += pmf;
        }
        loIdx = std::max (0, bestL);
    }
    else
    {
        const double dn = static_cast<double> (n);
        const int approxL = static_cast<int> (
            std::floor (0.5 * (dn - 1.0) - 1.96 * 0.5 * std::sqrt (dn)));
        loIdx = std::clamp (approxL, 0, (n - 1) / 2);
    }

    const int hiIdx = n - 1 - loIdx;
    return { sorted[static_cast<std::size_t> (loIdx)],
             sorted[static_cast<std::size_t> (hiIdx)] };
}

struct RobustStats
{
    int                 totalN                 { 0 };
    int                 inlierCount            { 0 };
    int                 outlierCount           { 0 };
    std::vector<double> outlierValues;
    double              medianMs               { 0.0 };
    double              q1Ms                   { 0.0 };
    double              q3Ms                   { 0.0 };
    double              ci95LowMs              { 0.0 };
    double              ci95HighMs             { 0.0 };
    bool                lowSampleCount         { false };
    bool                wideConfidenceInterval { false };
};

/** Run outlier detection + robust summary on a raw (unsorted) vector of ms
 *  values.
 *
 *  Outlier policy:
 *  - Never rejects outliers when n < 4.
 *  - Never rejects a point within +/- 15 ms of the raw median (prevents
 *    over-filtering tight / quantized clusters).
 *  - Primary rule when MAD > 0: Modified Z-score |0.6745 * (x - med) / MAD| > 3.5.
 *  - Fallback when MAD == 0 and IQR > 0: Tukey 1.5 * IQR fences.
 *  - Fallback when MAD == 0 and IQR == 0: |x - med| > 15.0 ms. */
RobustStats computeRobustStats (std::vector<double> values)
{
    std::erase_if (values, [] (double v) { return ! std::isfinite (v); });
    RobustStats out;
    out.totalN = static_cast<int> (values.size());
    if (values.empty())
        return out;

    std::sort (values.begin(), values.end());

    std::vector<double> inliers;
    inliers.reserve (values.size());

    if (out.totalN < kMinOutlierSampleCount)
    {
        inliers = values;
    }
    else
    {
        const double rawMed = percentile (values, 0.5);
        std::vector<double> absDevs;
        absDevs.reserve (values.size());
        for (const double v : values)
            absDevs.push_back (std::abs (v - rawMed));
        std::sort (absDevs.begin(), absDevs.end());
        const double mad = percentile (absDevs, 0.5);

        const double rawQ1  = percentile (values, 0.25);
        const double rawQ3  = percentile (values, 0.75);
        const double rawIqr = rawQ3 - rawQ1;

        for (const double v : values)
        {
            const double dev = std::abs (v - rawMed);
            bool isOutlier = false;
            if (dev > kMinOutlierDeviationMs)
            {
                if (mad > 1e-12)
                {
                    const double modZ = kModifiedZScale * dev / mad;
                    isOutlier = (modZ > kModifiedZThreshold);
                }
                else if (rawIqr > 1e-12)
                {
                    const double loFence = rawQ1 - 1.5 * rawIqr;
                    const double hiFence = rawQ3 + 1.5 * rawIqr;
                    isOutlier = (v < loFence || v > hiFence);
                }
                else
                {
                    isOutlier = (dev > kZeroDispersionOutlierMs);
                }
            }

            if (isOutlier)
                out.outlierValues.push_back (v);
            else
                inliers.push_back (v);
        }

        // Defensive guard: never leave an empty inlier set.
        if (inliers.empty())
        {
            inliers = values;
            out.outlierValues.clear();
        }
    }

    // `inliers` is already sorted because `values` was sorted.
    out.inlierCount  = static_cast<int> (inliers.size());
    out.outlierCount = static_cast<int> (out.outlierValues.size());
    out.medianMs     = percentile (inliers, 0.5);
    out.q1Ms         = percentile (inliers, 0.25);
    out.q3Ms         = percentile (inliers, 0.75);

    const auto [ciLo, ciHi] = medianCi95 (inliers);
    out.ci95LowMs  = ciLo;
    out.ci95HighMs = ciHi;

    out.lowSampleCount         = (out.inlierCount > 0 && out.inlierCount < kLowSampleCountThreshold);
    out.wideConfidenceInterval = (out.inlierCount > 0 && (out.ci95HighMs - out.ci95LowMs) > kWideCiThresholdMs);
    return out;
}

/** Check a grouped axis map (group label -> raw ms values) and append an
 *  AxisSpreadWarning if >= 2 groups exist and max(median) - min(median) > threshold. */
void checkAxisSpread (const std::string&                                axisId,
                      const std::string&                                axisTitle,
                      const std::map<std::string, std::vector<double>>& groups,
                      double                                            thresholdMs,
                      std::vector<AxisSpreadWarning>&                   outWarnings)
{
    if (groups.size() < 2)
        return;

    std::string minLabel;
    std::string maxLabel;
    double      minMed = 0.0;
    double      maxMed = 0.0;
    bool        first  = true;

    for (const auto& [label, vals] : groups)
    {
        if (vals.empty())
            continue;
        const auto stats = computeRobustStats (vals);
        if (first || stats.medianMs < minMed)
        {
            minMed   = stats.medianMs;
            minLabel = label;
        }
        if (first || stats.medianMs > maxMed)
        {
            maxMed   = stats.medianMs;
            maxLabel = label;
        }
        first = false;
    }

    if (first)
        return;

    const double spread = maxMed - minMed;
    if (spread > thresholdMs)
    {
        AxisSpreadWarning w;
        w.axis             = axisId;
        w.spreadMs         = spread;
        w.minGroupLabel    = minLabel;
        w.minGroupMedianMs = minMed;
        w.maxGroupLabel    = maxLabel;
        w.maxGroupMedianMs = maxMed;

        std::ostringstream os;
        os << axisTitle << " spread: " << std::lround (spread) << " ms ("
           << maxLabel << " " << std::lround (maxMed) << " ms vs "
           << minLabel << " " << std::lround (minMed) << " ms)";
        w.description = os.str();
        outWarnings.push_back (std::move (w));
    }
}

void detectMultiAxisSpread (const std::vector<ArticulationSample>& samples,
                            double                                 thresholdMs,
                            std::vector<AxisSpreadWarning>&        outWarnings)
{
    // 1. Pitch register: Low (< C3 / 48), Mid (C3..B4 / 48..71), High (>= C5 / 72).
    //    If all measured notes fall in a single fixed band but span >= 12 semitones,
    //    fall back to a midpoint split (Low vs High half of the measured range).
    {
        int minNote = 128;
        int maxNote = -1;
        std::map<std::string, std::vector<double>> registerGroups;
        for (const auto& s : samples)
        {
            if (! s.midiNote.has_value())
                continue;
            const int note = *s.midiNote;
            minNote = std::min (minNote, note);
            maxNote = std::max (maxNote, note);
            const char* band = (note < 48) ? "Low" : ((note < 72) ? "Mid" : "High");
            registerGroups[band].push_back (s.ms);
        }

        if (registerGroups.size() < 2 && maxNote >= 0 && (maxNote - minNote) >= 12)
        {
            registerGroups.clear();
            const int midNote = (minNote + maxNote) / 2;
            for (const auto& s : samples)
            {
                if (! s.midiNote.has_value())
                    continue;
                const char* half = (*s.midiNote <= midNote) ? "Low" : "High";
                registerGroups[half].push_back (s.ms);
            }
        }

        checkAxisSpread ("pitch_register", "Pitch register", registerGroups, thresholdMs, outWarnings);
    }

    // 2. Legato direction (Ascending vs Descending) & 3. Legato interval size.
    {
        std::map<std::string, std::vector<double>> dirGroups;
        std::map<std::string, std::vector<double>> intervalGroups;
        for (const auto& s : samples)
        {
            std::optional<int> delta = s.legatoInterval;
            if (! delta.has_value() && s.midiNote.has_value() && s.startMidiNote.has_value())
                delta = *s.midiNote - *s.startMidiNote;

            if (! delta.has_value() || *delta == 0)
                continue;

            dirGroups[*delta > 0 ? "Ascending" : "Descending"].push_back (s.ms);

            const int absSt = std::abs (*delta);
            const char* bucket = (absSt <= 2) ? "Small (1-2 st)"
                                              : ((absSt <= 7) ? "Medium (3-7 st)" : "Wide (8+ st)");
            intervalGroups[bucket].push_back (s.ms);
        }

        checkAxisSpread ("legato_direction", "Legato direction", dirGroups, thresholdMs, outWarnings);
        checkAxisSpread ("legato_interval",  "Legato interval",  intervalGroups, thresholdMs, outWarnings);
    }

    // 4. CC1 (mod wheel).
    // When multiple velocities each have >= 2 CC1 groups, evaluate CC1 spread
    // *within* each velocity tier rather than pooling across a bimodal velocity
    // gap (e.g. slow 223 ms vs medium 132 ms legato), which otherwise fabricates
    // phantom CC1 spreads from minor outlier shifts.  Also require the spread to
    // exceed the average within-group IQR when group sizes are >= 4.
    {
        std::map<int, std::map<int, std::vector<double>>> byVelCc1;
        for (const auto& s : samples)
            if (s.cc1.has_value() && *s.cc1 >= 0)
                byVelCc1[s.velocity][*s.cc1].push_back (s.ms);

        int multiCc1Vels = 0;
        for (const auto& [v, cmap] : byVelCc1)
        {
            (void) v;
            int validGroups = 0;
            for (const auto& [c, vals] : cmap)
            {
                (void) c;
                if (vals.size() >= 2)
                    ++validGroups;
            }
            if (validGroups >= 2)
                ++multiCc1Vels;
        }

        auto evalCc1Map = [&] (const std::map<int, std::vector<double>>& cmap,
                               const std::string& velSuffix) -> std::optional<AxisSpreadWarning>
        {
            double loMed = std::numeric_limits<double>::infinity();
            double hiMed = -std::numeric_limits<double>::infinity();
            int loCc = -1, hiCc = -1;
            double loIqr = 0.0, hiIqr = 0.0;
            std::size_t loN = 0, hiN = 0;
            int validGroups = 0;

            for (const auto& [c, vals] : cmap)
            {
                if (vals.size() < 2)
                    continue;
                ++validGroups;
                auto sorted = vals;
                std::sort (sorted.begin(), sorted.end());
                const double med = percentile (sorted, 0.5);
                const double iqr = percentile (sorted, 0.75) - percentile (sorted, 0.25);
                if (med < loMed) { loMed = med; loCc = c; loIqr = iqr; loN = sorted.size(); }
                if (med > hiMed) { hiMed = med; hiCc = c; hiIqr = iqr; hiN = sorted.size(); }
            }
            if (validGroups < 2)
                return std::nullopt;
            const double spread = hiMed - loMed;
            if (spread <= thresholdMs)
                return std::nullopt;
            if (loN >= 4 && hiN >= 4 && spread <= 0.5 * (loIqr + hiIqr))
                return std::nullopt;

            AxisSpreadWarning w;
            w.axis             = "cc1";
            w.spreadMs         = spread;
            w.minGroupLabel    = "CC1=" + std::to_string (loCc);
            w.maxGroupLabel    = "CC1=" + std::to_string (hiCc);
            w.minGroupMedianMs = loMed;
            w.maxGroupMedianMs = hiMed;
            std::ostringstream oss;
            oss << "CC1 spread: " << static_cast<int> (std::lround (spread)) << " ms ("
                << velSuffix << w.maxGroupLabel << " " << static_cast<int> (std::lround (hiMed))
                << " ms vs " << w.minGroupLabel << " " << static_cast<int> (std::lround (loMed)) << " ms)";
            w.description = oss.str();
            return w;
        };

        if (multiCc1Vels >= 2)
        {
            std::optional<AxisSpreadWarning> worst;
            for (const auto& [v, cmap] : byVelCc1)
            {
                if (auto w = evalCc1Map (cmap, "at v" + std::to_string (v) + ": ");
                    w.has_value() && (! worst.has_value() || w->spreadMs > worst->spreadMs))
                {
                    worst = std::move (w);
                }
            }
            if (worst.has_value())
                outWarnings.push_back (std::move (*worst));
        }
        else
        {
            std::map<int, std::vector<double>> cc1Groups;
            for (const auto& s : samples)
                if (s.cc1.has_value() && *s.cc1 >= 0)
                    cc1Groups[*s.cc1].push_back (s.ms);
            if (auto w = evalCc1Map (cc1Groups, ""); w.has_value())
                outWarnings.push_back (std::move (*w));
        }
    }

    // 5. CC11 (expression).
    {
        std::map<std::string, std::vector<double>> cc11Groups;
        for (const auto& s : samples)
            if (s.cc11.has_value())
                cc11Groups["CC11=" + std::to_string (*s.cc11)].push_back (s.ms);

        checkAxisSpread ("cc11", "CC11", cc11Groups, thresholdMs, outWarnings);
    }
}

}  // namespace aggregate_detail
}  // namespace

const char* toString (ZoneDistinctness d) noexcept
{
    switch (d)
    {
        case ZoneDistinctness::None:     return "none";
        case ZoneDistinctness::Differs:  return "differs";
        case ZoneDistinctness::Distinct: return "distinct";
    }
    return "none";
}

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
    std::vector<ArticulationSample> rich;
    rich.reserve (velocityMsSamples.size());
    for (const auto& [vel, ms] : velocityMsSamples)
    {
        ArticulationSample s;
        s.velocity = vel;
        s.ms       = ms;
        rich.push_back (s);
    }
    return aggregateArticulationSamples (rich);
}

ArticulationAggregate aggregateArticulationSamples (
    const std::vector<ArticulationSample>& samples,
    double                                 axisSpreadThresholdMs,
    const std::vector<VelocityZoneBound>&  zoneBounds)
{
    ArticulationAggregate out;
    if (samples.empty())
        return out;

    std::vector<ArticulationSample> finiteSamples;
    finiteSamples.reserve (samples.size());
    for (const auto& s : samples)
        if (std::isfinite (s.ms))
            finiteSamples.push_back (s);

    if (finiteSamples.empty())
        return out;

    out.totalN = static_cast<int> (finiteSamples.size());

    // ── Step 1: Repetition deduplication ──────────────────────────────────────
    using GroupKey = std::tuple<int, int, int, int, int>;
    std::map<GroupKey, std::vector<std::size_t>> repGroups;
    bool hasNoteIdentity = false;
    for (const auto& s : finiteSamples)
    {
        if (s.midiNote.has_value() || s.startMidiNote.has_value())
        {
            hasNoteIdentity = true;
            break;
        }
    }

    if (hasNoteIdentity)
    {
        for (std::size_t idx = 0; idx < finiteSamples.size(); ++idx)
        {
            const auto& s = finiteSamples[idx];
            const GroupKey gk {
                s.midiNote.value_or (-1),
                s.startMidiNote.value_or (-1),
                s.velocity,
                s.cc1.value_or (-1),
                s.cc11.value_or (-1)
            };
            repGroups[gk].push_back (idx);
        }

        for (const auto& [gk, idxs] : repGroups)
        {
            if (idxs.size() < 2)
                continue;
            ++out.repetitionGroupCount;
            double lo = finiteSamples[idxs.front()].ms;
            double hi = lo;
            for (const std::size_t i : idxs)
            {
                lo = std::min (lo, finiteSamples[i].ms);
                hi = std::max (hi, finiteSamples[i].ms);
            }
            if ((hi - lo) < aggregate_detail::kIdenticalRepToleranceMs)
                ++out.identicalRepetitionGroups;
        }
    }

    std::vector<ArticulationSample> workingSamples;
    if (out.repetitionGroupCount >= aggregate_detail::kMinDedupGroups
        && static_cast<double> (out.identicalRepetitionGroups)
               >= aggregate_detail::kDedupIdenticalShare * static_cast<double> (out.repetitionGroupCount))
    {
        out.repetitionsDeduplicated = true;
        workingSamples.reserve (repGroups.size());
        for (const auto& [gk, idxs] : repGroups)
        {
            std::size_t bestIdx = idxs.front();
            for (const std::size_t i : idxs)
            {
                const auto& cur  = finiteSamples[i];
                const auto& best = finiteSamples[bestIdx];
                if (cur.repetition.has_value())
                {
                    if (! best.repetition.has_value() || *cur.repetition < *best.repetition)
                        bestIdx = i;
                }
            }
            workingSamples.push_back (finiteSamples[bestIdx]);
        }
    }
    else
    {
        workingSamples = finiteSamples;
    }

    out.uniqueN = static_cast<int> (workingSamples.size());

    // ── Step 2: Stratification for outlier filtering ──────────────────────────
    bool isLegatoTransition = false;
    std::set<int> distinctVels;
    std::set<int> distinctCc1s;
    for (const auto& s : workingSamples)
    {
        distinctVels.insert (s.velocity);
        if (s.startMidiNote.has_value() || s.legatoInterval.has_value())
            isLegatoTransition = true;
        if (s.cc1.has_value() && *s.cc1 >= 0)
            distinctCc1s.insert (*s.cc1);
    }

    const bool useIntervalAxis = isLegatoTransition;
    const bool useCc1Axis      = ! useIntervalAxis && distinctCc1s.size() >= 2;

    // Key: (velocity, hasSecondAxis ? secondVal : -1)
    // Merge any stratum with < kMinStratumN samples into (velocity, -1).
    struct StratumKey
    {
        int                velocity { 0 };
        std::optional<int> absInterval;
        std::optional<int> cc1;

        bool operator< (const StratumKey& o) const noexcept
        {
            return std::tie (velocity, absInterval, cc1)
                   < std::tie (o.velocity, o.absInterval, o.cc1);
        }
    };

    std::map<StratumKey, std::vector<std::size_t>> rawStrata;
    for (std::size_t idx = 0; idx < workingSamples.size(); ++idx)
    {
        const auto& s = workingSamples[idx];
        StratumKey sk;
        sk.velocity = s.velocity;
        if (useIntervalAxis)
            sk.absInterval = aggregate_detail::resolveAbsInterval (s);
        else if (useCc1Axis && s.cc1.has_value() && *s.cc1 >= 0)
            sk.cc1 = *s.cc1;
        rawStrata[sk].push_back (idx);
    }

    std::map<StratumKey, std::vector<std::size_t>> mergedStrata;
    for (auto& [sk, idxs] : rawStrata)
    {
        if ((sk.absInterval.has_value() || sk.cc1.has_value())
            && static_cast<int> (idxs.size()) < aggregate_detail::kMinStratumN)
        {
            StratumKey velOnly { sk.velocity, std::nullopt, std::nullopt };
            auto& dst = mergedStrata[velOnly];
            dst.insert (dst.end(), idxs.begin(), idxs.end());
        }
        else
        {
            auto& dst = mergedStrata[sk];
            dst.insert (dst.end(), idxs.begin(), idxs.end());
        }
    }

    bool anyIntervalStratum = false;
    bool anyCc1Stratum      = false;
    for (const auto& [sk, _] : mergedStrata)
    {
        if (sk.absInterval.has_value()) anyIntervalStratum = true;
        if (sk.cc1.has_value())         anyCc1Stratum      = true;
    }
    if (anyIntervalStratum)
        out.stratificationLabel = "velocity \xc3\x97 interval";
    else if (anyCc1Stratum)
        out.stratificationLabel = "velocity \xc3\x97 CC1";
    else if (distinctVels.size() >= 2)
        out.stratificationLabel = "velocity";
    else
        out.stratificationLabel = "pooled";

    // ── Step 3: Robust statistics per stratum ─────────────────────────────────
    std::vector<bool> sampleIsOutlier (workingSamples.size(), false);
    std::map<int, std::vector<double>> velInliers;
    std::map<int, std::vector<double>> velOutliers;
    std::map<int, std::vector<double>> velStratumMadns;
    std::vector<double> overallInliers;
    overallInliers.reserve (workingSamples.size());

    for (const auto& [sk, idxs] : mergedStrata)
    {
        std::vector<double> vals;
        vals.reserve (idxs.size());
        for (const std::size_t i : idxs)
            vals.push_back (workingSamples[i].ms);

        const auto st = aggregate_detail::computeRobustStats (vals);

        // Identify exact outlier indices within this stratum
        std::vector<double> remOutliers = st.outlierValues;
        std::vector<double> stratumInliers;
        stratumInliers.reserve (static_cast<std::size_t> (st.inlierCount));
        for (const std::size_t i : idxs)
        {
            const double v = workingSamples[i].ms;
            auto it = std::find_if (remOutliers.begin(), remOutliers.end(),
                                    [v] (double ov) { return std::abs (ov - v) < 1e-9; });
            if (it != remOutliers.end())
            {
                sampleIsOutlier[i] = true;
                remOutliers.erase (it);
                velOutliers[sk.velocity].push_back (v);
                out.overallOutlierValues.push_back (v);
                if (! workingSamples[i].cellId.empty())
                    out.outlierCellIds.push_back (workingSamples[i].cellId);
            }
            else
            {
                stratumInliers.push_back (v);
                velInliers[sk.velocity].push_back (v);
                overallInliers.push_back (v);
            }
        }
        std::sort (stratumInliers.begin(), stratumInliers.end());

        StratumStats ss;
        ss.velocity     = sk.velocity;
        ss.absInterval  = sk.absInterval;
        ss.cc1          = sk.cc1;
        ss.n            = st.totalN;
        ss.inlierCount  = st.inlierCount;
        ss.outlierCount = st.outlierCount;
        ss.medianMs     = st.medianMs;
        ss.madnMs       = aggregate_detail::computeMadn (stratumInliers);
        ss.ci95LowMs    = st.ci95LowMs;
        ss.ci95HighMs   = st.ci95HighMs;

        if (sk.absInterval.has_value())
            ss.label = "v" + std::to_string (sk.velocity) + " \xc2\xb7 " + std::to_string (*sk.absInterval) + " st";
        else if (sk.cc1.has_value())
            ss.label = "v" + std::to_string (sk.velocity) + " \xc2\xb7 CC1=" + std::to_string (*sk.cc1);
        else
            ss.label = "v" + std::to_string (sk.velocity);

        if (st.inlierCount >= 2)
            velStratumMadns[sk.velocity].push_back (ss.madnMs);
        out.strata.push_back (std::move (ss));
    }

    // Reference pooled outlier count on working (deduped) set
    {
        std::vector<double> allWorking;
        allWorking.reserve (workingSamples.size());
        for (const auto& s : workingSamples)
            allWorking.push_back (s.ms);
        const auto pooledRef = aggregate_detail::computeRobustStats (std::move (allWorking));
        out.pooledOutlierCountForReference = pooledRef.outlierCount;
    }

    // ── Step 4: Velocity buckets and overall stats from stratum inliers ───────
    for (const int vel : distinctVels)
    {
        auto& inl = velInliers[vel];
        auto& outl = velOutliers[vel];
        std::sort (inl.begin(), inl.end());

        VelocityBucket b;
        b.velocity      = vel;
        b.inlierCount   = static_cast<int> (inl.size());
        b.outlierCount  = static_cast<int> (outl.size());
        b.n             = b.inlierCount + b.outlierCount;
        b.outlierValues = outl;
        if (! inl.empty())
        {
            b.medianMs = aggregate_detail::percentile (inl, 0.5);
            b.q1Ms     = aggregate_detail::percentile (inl, 0.25);
            b.q3Ms     = aggregate_detail::percentile (inl, 0.75);
            const auto [ciLo, ciHi] = aggregate_detail::medianCi95 (inl);
            b.ci95LowMs  = ciLo;
            b.ci95HighMs = ciHi;
            b.lowSampleCount         = (b.inlierCount < aggregate_detail::kLowSampleCountThreshold);
            b.wideConfidenceInterval = ((b.ci95HighMs - b.ci95LowMs) > aggregate_detail::kWideCiThresholdMs);
        }
        out.perVelocity.push_back (std::move (b));
    }

    std::sort (overallInliers.begin(), overallInliers.end());
    out.overallInlierCount  = static_cast<int> (overallInliers.size());
    out.overallOutlierCount = static_cast<int> (out.overallOutlierValues.size());
    if (! overallInliers.empty())
    {
        out.overallMedianMs = aggregate_detail::percentile (overallInliers, 0.5);
        out.overallQ1Ms     = aggregate_detail::percentile (overallInliers, 0.25);
        out.overallQ3Ms     = aggregate_detail::percentile (overallInliers, 0.75);
        const auto [ciLo, ciHi] = aggregate_detail::medianCi95 (overallInliers);
        out.overallCi95LowMs  = ciLo;
        out.overallCi95HighMs = ciHi;
        out.lowSampleCount         = (out.overallInlierCount < aggregate_detail::kLowSampleCountThreshold);
        out.wideConfidenceInterval = ((out.overallCi95HighMs - out.overallCi95LowMs) > aggregate_detail::kWideCiThresholdMs);
    }
    out.pooledMedianMs = out.overallMedianMs;

    // ── Step 5: Velocity-zone comparison ──────────────────────────────────────
    {
        // Group sampled velocities that fall into the same probed zone
        // (e.g. Legato Attack with v82 and v114 both inside v65-127) so each
        // probed velocity zone produces a single VelocityZoneComparison entry.
        struct ZoneAccum
        {
            int                 minVel { 0 };
            int                 maxVel { 0 };
            std::vector<int>    velocities;
            std::vector<double> inliers;
            std::vector<double> stratumMadns;
        };
        std::map<std::pair<int, int>, ZoneAccum> byZone;

        for (const auto& b : out.perVelocity)
        {
            int zMin = b.velocity;
            int zMax = b.velocity;
            for (const auto& zb : zoneBounds)
            {
                if (b.velocity >= zb.minVelocity && b.velocity <= zb.maxVelocity)
                {
                    zMin = zb.minVelocity;
                    zMax = zb.maxVelocity;
                    break;
                }
            }
            auto& acc = byZone[{ zMin, zMax }];
            acc.minVel = zMin;
            acc.maxVel = zMax;
            acc.velocities.push_back (b.velocity);
            if (const auto inIt = velInliers.find (b.velocity); inIt != velInliers.end())
                acc.inliers.insert (acc.inliers.end(), inIt->second.begin(), inIt->second.end());
            if (const auto madIt = velStratumMadns.find (b.velocity); madIt != velStratumMadns.end())
                acc.stratumMadns.insert (acc.stratumMadns.end(), madIt->second.begin(), madIt->second.end());
        }

        std::vector<VelocityZoneComparison> eligible;
        for (auto& [zKey, acc] : byZone)
        {
            (void) zKey;
            if (acc.inliers.empty())
                continue;

            std::set<int> velSet (acc.velocities.begin(), acc.velocities.end());
            std::set<GroupKey> velGroups;
            std::set<std::pair<int, int>> velNotes;
            bool velHasNote = false;
            int  velSampleCnt = 0;
            for (const auto& s : workingSamples)
            {
                if (velSet.count (s.velocity) == 0)
                    continue;
                ++velSampleCnt;
                if (s.midiNote.has_value() || s.startMidiNote.has_value())
                {
                    velHasNote = true;
                    velGroups.insert ({
                        s.midiNote.value_or (-1),
                        s.startMidiNote.value_or (-1),
                        s.velocity,
                        s.cc1.value_or (-1),
                        s.cc11.value_or (-1)
                    });
                    velNotes.insert ({ s.midiNote.value_or (-1), s.startMidiNote.value_or (-1) });
                }
            }
            const int bucketUniqueN = velHasNote ? static_cast<int> (velGroups.size()) : velSampleCnt;
            const int bucketNotes   = velHasNote ? static_cast<int> (velNotes.size())  : bucketUniqueN;
            if (bucketUniqueN < aggregate_detail::kMinZoneUniqueN)
                continue;

            std::sort (acc.velocities.begin(), acc.velocities.end());
            acc.velocities.erase (std::unique (acc.velocities.begin(), acc.velocities.end()),
                                  acc.velocities.end());

            // Pick the sampled velocity closest to the zone midpoint as the
            // representative velocity for this zone.
            const int midVel = (acc.minVel + acc.maxVel) / 2;
            int repVel = acc.velocities.front();
            for (const int v : acc.velocities)
            {
                if (std::abs (v - midVel) < std::abs (repVel - midVel))
                    repVel = v;
            }

            std::sort (acc.inliers.begin(), acc.inliers.end());
            const auto [ciLo, ciHi] = aggregate_detail::medianCi95 (acc.inliers);

            VelocityZoneComparison zc;
            zc.velocity          = repVel;
            zc.sampledVelocities = acc.velocities;
            zc.minVelocity       = acc.minVel;
            zc.maxVelocity       = acc.maxVel;
            zc.medianMs      = aggregate_detail::percentile (acc.inliers, 0.5);
            zc.ci95LowMs     = ciLo;
            zc.ci95HighMs    = ciHi;
            zc.uniqueN       = bucketUniqueN;
            zc.distinctNotes = bucketNotes;

            if (! acc.stratumMadns.empty())
            {
                std::sort (acc.stratumMadns.begin(), acc.stratumMadns.end());
                zc.madnMs = aggregate_detail::percentile (acc.stratumMadns, 0.5);
            }
            else
            {
                zc.madnMs = aggregate_detail::computeMadn (acc.inliers);
            }
            eligible.push_back (zc);
        }

        if (eligible.size() >= 2)
        {
            const bool boundsKnown = std::any_of (eligible.begin(), eligible.end(),
                                                  [] (const VelocityZoneComparison& z)
                                                  { return z.maxVelocity > z.minVelocity; });
            const bool anyMultiNote = std::any_of (eligible.begin(), eligible.end(),
                                                   [] (const VelocityZoneComparison& z)
                                                   { return z.distinctNotes >= 2; });

            std::size_t primaryIdx = 0;
            bool hasBest = false;
            for (std::size_t i = 0; i < eligible.size(); ++i)
            {
                if (anyMultiNote && eligible[i].distinctNotes < 2)
                    continue;
                if (! hasBest)
                {
                    primaryIdx = i;
                    hasBest    = true;
                    continue;
                }
                const auto& cur  = eligible[i];
                const auto& best = eligible[primaryIdx];
                bool better = false;
                if (boundsKnown)
                {
                    const int curSpan  = cur.maxVelocity - cur.minVelocity;
                    const int bestSpan = best.maxVelocity - best.minVelocity;
                    if (std::abs (curSpan - bestSpan) > 5)
                    {
                        better = (curSpan > bestSpan);
                    }
                    else
                    {
                        // Nearly-equal spans (e.g. 50/50 split v1-64 vs v65-127):
                        // prefer the zone containing normal playing velocity (v80).
                        const bool curHas80  = (cur.minVelocity <= 80 && cur.maxVelocity >= 80);
                        const bool bestHas80 = (best.minVelocity <= 80 && best.maxVelocity >= 80);
                        if (curHas80 != bestHas80)
                            better = curHas80;
                        else if (cur.uniqueN != best.uniqueN)
                            better = (cur.uniqueN > best.uniqueN);
                        else
                            better = (cur.velocity > best.velocity);
                    }
                }
                else
                {
                    if (cur.uniqueN != best.uniqueN)
                        better = (cur.uniqueN > best.uniqueN);
                    else
                    {
                        const int curDist  = std::abs (cur.velocity - 80);
                        const int bestDist = std::abs (best.velocity - 80);
                        if (curDist != bestDist)
                            better = (curDist < bestDist);
                        else
                            better = (cur.velocity > best.velocity);
                    }
                }
                if (better)
                    primaryIdx = i;
            }

            eligible[primaryIdx].isPrimary = true;
            const auto& p = eligible[primaryIdx];
            out.primaryVelocity       = p.velocity;
            out.primaryZoneMedianMs   = p.medianMs;
            out.primaryZoneCi95LowMs  = p.ci95LowMs;
            out.primaryZoneCi95HighMs = p.ci95HighMs;

            for (std::size_t i = 0; i < eligible.size(); ++i)
            {
                if (i == primaryIdx)
                    continue;
                auto& b = eligible[i];
                const double gap = std::abs (b.medianMs - p.medianMs);
                b.gapToPrimaryMs = gap;
                const bool ciDisjoint = (b.ci95HighMs < p.ci95LowMs)
                                     || (p.ci95HighMs < b.ci95LowMs);
                // Distinct iff typical ranges [median - madn, median + madn]
                // do not overlap (gap > madn_b + madn_p, i.e. 2 * avg spread)
                // and exceed the 30 ms minimum gap floor.
                const double distinctThresh = std::max (
                    aggregate_detail::kZoneGapMinMs,
                    b.madnMs + p.madnMs);
                if (ciDisjoint && gap > distinctThresh && b.distinctNotes >= 2)
                {
                    b.distinctness      = ZoneDistinctness::Distinct;
                    out.hasDistinctZone = true;
                }
                else if (ciDisjoint && gap > aggregate_detail::kZoneGapMinMs)
                {
                    b.distinctness       = ZoneDistinctness::Differs;
                    out.hasDifferingZone = true;
                }
                else
                {
                    b.distinctness = ZoneDistinctness::None;
                }
            }
            out.zoneComparisons = std::move (eligible);
        }
    }

    // Existing multi-axis, velocity-tiered, octave-divergence, pitch confidence,
    // and release-time diagnostics run on the deduplicated finite samples.
    finiteSamples = std::move (workingSamples);

    aggregate_detail::detectMultiAxisSpread (finiteSamples, axisSpreadThresholdMs, out.axisSpreadWarnings);

    // Velocity-tiered detection and within-velocity IQR precision.
    {
        std::vector<double> validVelMedians;
        std::vector<double> validVelIqrs;
        validVelMedians.reserve (out.perVelocity.size());
        validVelIqrs.reserve (out.perVelocity.size());
        for (const auto& b : out.perVelocity)
        {
            if (b.n >= aggregate_detail::kMinVelocityTierBucketN)
            {
                validVelMedians.push_back (b.medianMs);
                validVelIqrs.push_back (b.iqrMs());
            }
        }
        if (validVelMedians.size() >= 2)
        {
            const auto [minIt, maxIt] = std::minmax_element (validVelMedians.begin(), validVelMedians.end());
            const double spreadMs = *maxIt - *minIt;
            bool isTiered = (spreadMs > aggregate_detail::kVelocityTieredSpreadThresholdMs);

            // For moderate spreads (15..30 ms), verify cross-pitch sign consistency
            // when >= 3 pitches were measured at both the fastest and slowest
            // velocities, preventing noisy/non-monotonic jitter from false-triggering.
            if (isTiered && spreadMs <= aggregate_detail::kVelocityTieredUnconditionalMs)
            {
                int minVel = -1, maxVel = -1;
                double minMed = std::numeric_limits<double>::infinity();
                double maxMed = -std::numeric_limits<double>::infinity();
                for (const auto& b : out.perVelocity)
                {
                    if (b.n < aggregate_detail::kMinVelocityTierBucketN)
                        continue;
                    if (b.medianMs < minMed) { minMed = b.medianMs; minVel = b.velocity; }
                    if (b.medianMs > maxMed) { maxMed = b.medianMs; maxVel = b.velocity; }
                }

                if (minVel >= 0 && maxVel >= 0 && minVel != maxVel)
                {
                    std::map<int, std::pair<std::vector<double>, std::vector<double>>> byPitch;
                    for (const auto& s : finiteSamples)
                    {
                        if (! s.midiNote.has_value())
                            continue;
                        if (s.velocity == minVel)
                            byPitch[*s.midiNote].first.push_back (s.ms);
                        else if (s.velocity == maxVel)
                            byPitch[*s.midiNote].second.push_back (s.ms);
                    }

                    int pairedPitches = 0;
                    int agreeingPitches = 0;
                    for (auto& [note, pairVecs] : byPitch)
                    {
                        if (pairVecs.first.empty() || pairVecs.second.empty())
                            continue;
                        ++pairedPitches;
                        std::sort (pairVecs.first.begin(), pairVecs.first.end());
                        std::sort (pairVecs.second.begin(), pairVecs.second.end());
                        const double medLo = aggregate_detail::percentile (pairVecs.first, 0.5);
                        const double medHi = aggregate_detail::percentile (pairVecs.second, 0.5);
                        if (medHi > medLo)
                            ++agreeingPitches;
                    }

                    if (pairedPitches >= 3)
                    {
                        const double consistency = static_cast<double> (agreeingPitches)
                                                   / static_cast<double> (pairedPitches);
                        if (consistency < 0.67)
                            isTiered = false;
                    }
                }
            }

            out.velocityTiered = isTiered;

            std::sort (validVelIqrs.begin(), validVelIqrs.end());
            out.withinVelocityIqrMs = aggregate_detail::percentile (validVelIqrs, 0.5);
        }
    }

    // Distinct CC1-layer detection (symmetrical with velocity zones):
    // require disjoint 95% CIs, median gap >= 15 ms, and gap > average IQR
    // (non-overlapping [median - halfIqr, median + halfIqr]), evaluated
    // within each velocity tier when multiple velocities are present.
    {
        auto hasDistinctPair = [] (const std::map<int, std::vector<double>>& cmap,
                                   std::size_t                                minGroupN) -> bool
        {
            struct Cc1Stats
            {
                double med;
                double iqr;
                double ciLo;
                double ciHi;
            };
            std::vector<Cc1Stats> stats;
            for (const auto& [c, vals] : cmap)
            {
                (void) c;
                if (vals.size() < minGroupN)
                    continue;
                auto sorted = vals;
                std::sort (sorted.begin(), sorted.end());
                const double med = aggregate_detail::percentile (sorted, 0.5);
                const double iqr = aggregate_detail::percentile (sorted, 0.75)
                                   - aggregate_detail::percentile (sorted, 0.25);
                const auto [ciLo, ciHi] = aggregate_detail::medianCi95 (sorted);
                stats.push_back ({ med, iqr, ciLo, ciHi });
            }
            for (std::size_t a = 0; a < stats.size(); ++a)
            {
                for (std::size_t b = a + 1; b < stats.size(); ++b)
                {
                    const double gap = std::abs (stats[b].med - stats[a].med);
                    const bool ciDisjoint = (stats[a].ciHi < stats[b].ciLo)
                                         || (stats[b].ciHi < stats[a].ciLo);
                    const double minSep = std::max (
                        aggregate_detail::kVelocityTieredSpreadThresholdMs,
                        0.5 * (stats[a].iqr + stats[b].iqr));
                    if (ciDisjoint && gap >= minSep)
                        return true;
                }
            }
            return false;
        };

        std::map<int, std::map<int, std::vector<double>>> byVelCc1;
        for (const auto& s : finiteSamples)
            if (s.cc1.has_value() && *s.cc1 >= 0)
                byVelCc1[s.velocity][*s.cc1].push_back (s.ms);

        int multiCc1VelsN2 = 0;
        int multiCc1VelsN1 = 0;
        for (const auto& [v, cmap] : byVelCc1)
        {
            (void) v;
            int g2 = 0, g1 = 0;
            for (const auto& [c, vals] : cmap)
            {
                (void) c;
                if (vals.size() >= 2) ++g2;
                if (! vals.empty())   ++g1;
            }
            if (g2 >= 2) ++multiCc1VelsN2;
            if (g1 >= 2) ++multiCc1VelsN1;
        }

        if (multiCc1VelsN2 >= 2)
        {
            for (const auto& [v, cmap] : byVelCc1)
            {
                (void) v;
                if (hasDistinctPair (cmap, 2))
                {
                    out.hasDistinctCc1 = true;
                    break;
                }
            }
        }
        else if (multiCc1VelsN1 >= 2)
        {
            // Small multi-velocity slice (e.g. 1 sample per vel x CC1): require
            // every velocity slice with >= 2 CC1 values to show a distinct gap.
            bool allDistinct = true;
            for (const auto& [v, cmap] : byVelCc1)
            {
                (void) v;
                if (cmap.size() >= 2 && ! hasDistinctPair (cmap, 1))
                {
                    allDistinct = false;
                    break;
                }
            }
            out.hasDistinctCc1 = allDistinct;
        }
        else
        {
            std::map<int, std::vector<double>> pooledCc1;
            for (const auto& s : finiteSamples)
                if (s.cc1.has_value() && *s.cc1 >= 0)
                    pooledCc1[*s.cc1].push_back (s.ms);
            out.hasDistinctCc1 = hasDistinctPair (pooledCc1, 2);
        }
    }

    // Octave (12 st) legato divergence detection.
    {
        std::vector<double> octaveSamples;
        std::vector<double> nonOctaveSamples;
        for (const auto& s : finiteSamples)
        {
            std::optional<int> delta = s.legatoInterval;
            if (! delta.has_value() && s.midiNote.has_value() && s.startMidiNote.has_value())
                delta = *s.midiNote - *s.startMidiNote;
            if (! delta.has_value() || *delta == 0)
                continue;

            if (std::abs (*delta) == 12)
                octaveSamples.push_back (s.ms);
            else
                nonOctaveSamples.push_back (s.ms);
        }

        if (! octaveSamples.empty() && ! nonOctaveSamples.empty())
        {
            const auto octStats    = aggregate_detail::computeRobustStats (std::move (octaveSamples));
            const auto nonOctStats = aggregate_detail::computeRobustStats (std::move (nonOctaveSamples));
            const double octIqr    = octStats.q3Ms - octStats.q1Ms;
            const double nonOctIqr = nonOctStats.q3Ms - nonOctStats.q1Ms;

            const bool medianDiverges =
                std::abs (octStats.medianMs - nonOctStats.medianMs) > aggregate_detail::kOctaveMedianDivergenceMs;
            const bool iqrDiverges =
                (octIqr > aggregate_detail::kOctaveIqrDivergenceMinMs)
                && (octIqr > aggregate_detail::kOctaveIqrDivergenceFactor * nonOctIqr);

            if (medianDiverges || iqrDiverges)
            {
                out.octaveDivergenceDetected = true;
                out.nonOctaveMedianMs        = nonOctStats.medianMs;
            }
        }
    }

    // Aggregate post-attack YIN pitch confidence across cells that reported it.
    std::vector<double> pitchConfs;
    std::vector<double> releaseTimes;
    pitchConfs.reserve (finiteSamples.size());
    releaseTimes.reserve (finiteSamples.size());
    for (const auto& s : finiteSamples)
    {
        if (s.postAttackPitchConfidence.has_value()
            && std::isfinite (*s.postAttackPitchConfidence))
            pitchConfs.push_back (*s.postAttackPitchConfidence);
        if (s.timeToSilenceMs.has_value()
            && std::isfinite (*s.timeToSilenceMs))
            releaseTimes.push_back (*s.timeToSilenceMs);
    }

    if (! pitchConfs.empty())
    {
        std::sort (pitchConfs.begin(), pitchConfs.end());
        out.medianPitchConfidence = aggregate_detail::percentile (pitchConfs, 0.5);
        out.lowPitchConfidence    = (*out.medianPitchConfidence < aggregate_detail::kLowPitchConfidenceThreshold);
    }

    if (! releaseTimes.empty())
    {
        const auto relStats = aggregate_detail::computeRobustStats (std::move (releaseTimes));
        if (relStats.inlierCount > 0)
            out.medianTimeToSilenceMs = relStats.medianMs;
    }

    return out;
}

}  // namespace vstdelayest::analysis
