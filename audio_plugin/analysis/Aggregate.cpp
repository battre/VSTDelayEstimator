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
#include <map>
#include <sstream>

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
    {
        std::map<std::string, std::vector<double>> cc1Groups;
        for (const auto& s : samples)
            if (s.cc1.has_value())
                cc1Groups["CC1=" + std::to_string (*s.cc1)].push_back (s.ms);

        checkAxisSpread ("cc1", "CC1", cc1Groups, thresholdMs, outWarnings);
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
    double                                 axisSpreadThresholdMs)
{
    ArticulationAggregate out;
    if (samples.empty())
        return out;

    // Bucket by velocity.  std::map keeps velocities in ascending order.
    std::map<int, std::vector<double>> byVel;
    std::vector<double> all;
    std::vector<ArticulationSample> finiteSamples;
    all.reserve (samples.size());
    finiteSamples.reserve (samples.size());
    for (const auto& s : samples)
    {
        if (! std::isfinite (s.ms))
            continue;
        byVel[s.velocity].push_back (s.ms);
        all.push_back (s.ms);
        finiteSamples.push_back (s);
    }
    if (all.empty())
        return out;

    for (auto& [vel, velSamples] : byVel)
    {
        const auto stats = aggregate_detail::computeRobustStats (std::move (velSamples));
        VelocityBucket b;
        b.velocity               = vel;
        b.n                      = stats.totalN;
        b.inlierCount            = stats.inlierCount;
        b.outlierCount           = stats.outlierCount;
        b.outlierValues          = stats.outlierValues;
        b.medianMs               = stats.medianMs;
        b.q1Ms                   = stats.q1Ms;
        b.q3Ms                   = stats.q3Ms;
        b.ci95LowMs              = stats.ci95LowMs;
        b.ci95HighMs             = stats.ci95HighMs;
        b.lowSampleCount         = stats.lowSampleCount;
        b.wideConfidenceInterval = stats.wideConfidenceInterval;
        out.perVelocity.push_back (std::move (b));
    }

    const auto overall = aggregate_detail::computeRobustStats (std::move (all));
    out.totalN                 = overall.totalN;
    out.overallInlierCount     = overall.inlierCount;
    out.overallOutlierCount    = overall.outlierCount;
    out.overallOutlierValues   = overall.outlierValues;
    out.overallMedianMs        = overall.medianMs;
    out.overallQ1Ms            = overall.q1Ms;
    out.overallQ3Ms            = overall.q3Ms;
    out.overallCi95LowMs       = overall.ci95LowMs;
    out.overallCi95HighMs      = overall.ci95HighMs;
    out.lowSampleCount         = overall.lowSampleCount;
    out.wideConfidenceInterval = overall.wideConfidenceInterval;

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
