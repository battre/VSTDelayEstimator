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
#include <iomanip>
#include <sstream>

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

bool detectorUsesYin (std::string_view detectorId) noexcept
{
    if (detectorId.empty())
        return true;

    auto containsIgnoreCase = [] (std::string_view hay, std::string_view needle) noexcept -> bool
    {
        if (needle.size() > hay.size())
            return false;
        for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i)
        {
            bool match = true;
            for (std::size_t j = 0; j < needle.size(); ++j)
            {
                const char a = hay[i + j];
                const char b = needle[j];
                const char la = (a >= 'A' && a <= 'Z') ? static_cast<char> (a - 'A' + 'a') : a;
                const char lb = (b >= 'A' && b <= 'Z') ? static_cast<char> (b - 'A' + 'a') : b;
                if (la != lb)
                {
                    match = false;
                    break;
                }
            }
            if (match)
                return true;
        }
        return false;
    };

    return containsIgnoreCase (detectorId, "pitch")
           || containsIgnoreCase (detectorId, "yin");
}

Recommendation computeRecommendation (const ArticulationAggregate&             agg,
                                        const Thresholds&                        t,
                                        std::optional<schemas::ArticulationType> articulationType,
                                        std::string_view                         activeDetector)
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

    rec.ci95LowMs                = agg.overallCi95LowMs;
    rec.ci95HighMs               = agg.overallCi95HighMs;
    rec.outlierCount             = agg.overallOutlierCount;
    rec.lowSampleCount           = agg.lowSampleCount;
    rec.wideConfidenceInterval   = agg.wideConfidenceInterval;
    rec.medianPitchConfidence    = agg.medianPitchConfidence;
    rec.lowPitchConfidence       = agg.lowPitchConfidence;
    rec.medianTimeToSilenceMs    = agg.medianTimeToSilenceMs;
    rec.velocityTiered           = agg.velocityTiered;
    rec.withinVelocityIqrMs      = agg.withinVelocityIqrMs;
    rec.octaveDivergenceDetected = agg.octaveDivergenceDetected;
    rec.nonOctaveMedianMs        = agg.nonOctaveMedianMs;

    if (agg.lowSampleCount)
        rec.warnings.push_back ("low n (" + std::to_string (agg.overallInlierCount) + ")");

    if (agg.wideConfidenceInterval)
    {
        const long halfWidth = std::lround (agg.overallCi95WidthMs() * 0.5);
        rec.warnings.push_back ("wide CI (\xc2\xb1" + std::to_string (halfWidth) + " ms)");
    }

    if (agg.overallOutlierCount > 0)
    {
        rec.warnings.push_back (
            std::to_string (agg.overallOutlierCount)
            + (agg.overallOutlierCount == 1 ? " outlier filtered" : " outliers filtered"));
    }

    if (agg.lowPitchConfidence && agg.medianPitchConfidence.has_value()
        && detectorUsesYin (activeDetector))
    {
        std::ostringstream os;
        os << std::fixed << std::setprecision (2) << *agg.medianPitchConfidence;
        const bool isLegato = articulationType.has_value()
                                  && *articulationType == schemas::ArticulationType::Legato;
        rec.warnings.push_back (
            "Low YIN pitch confidence (" + os.str() + ") \xe2\x80\x94 try "
            + (isLegato ? "HarmonicEnergyBalance or TargetedSpectralFlux"
                        : "PerceptualAttackTime or SpectralFluxPeak"));
    }

    if (agg.octaveDivergenceDetected && agg.nonOctaveMedianMs.has_value())
    {
        rec.warnings.push_back (
            "Octave (12 st) interval diverges sharply from non-octave intervals (non-octave median: "
            + std::to_string (std::lround (*agg.nonOctaveMedianMs)) + " ms)");
    }

    // Flag non-monotonic legato velocity delays (lower velocity faster than a
    // higher velocity by > 15 ms), which warrants a quick ear-check in Audition.
    if (articulationType.has_value()
        && *articulationType == schemas::ArticulationType::Legato
        && agg.perVelocity.size() >= 2)
    {
        constexpr double kNonMonotonicInversionMs = 15.0;
        double worstInversion = 0.0;
        int    fastLowVel     = 0;
        int    fastLowDelay   = 0;
        int    slowHighVel    = 0;
        int    slowHighDelay  = 0;

        for (std::size_t i = 0; i < agg.perVelocity.size(); ++i)
        {
            const auto& lo = agg.perVelocity[i];
            if (lo.n < 2)
                continue;
            for (std::size_t j = i + 1; j < agg.perVelocity.size(); ++j)
            {
                const auto& hi = agg.perVelocity[j];
                if (hi.n < 2)
                    continue;
                if (lo.velocity < hi.velocity)
                {
                    const double inversion = hi.medianMs - lo.medianMs;
                    if (inversion > kNonMonotonicInversionMs && inversion > worstInversion)
                    {
                        worstInversion = inversion;
                        fastLowVel     = lo.velocity;
                        fastLowDelay   = negateAndRoundToMs (lo.medianMs);
                        slowHighVel    = hi.velocity;
                        slowHighDelay  = negateAndRoundToMs (hi.medianMs);
                    }
                }
            }
        }
        if (worstInversion > kNonMonotonicInversionMs)
        {
            rec.warnings.push_back (
                "Non-monotonic legato velocity delays (v" + std::to_string (fastLowVel)
                + " " + std::to_string (fastLowDelay) + " ms faster than v"
                + std::to_string (slowHighVel) + " " + std::to_string (slowHighDelay)
                + " ms) \xe2\x80\x94 ear-check recommended");
        }
    }

    for (const auto& w : agg.axisSpreadWarnings)
        rec.warnings.push_back (w.description);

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

void writeBackAttackRecommendation (const juce::File& path, const Recommendation& rec)
{
    io::YamlIO::mutate (path, [&] (YAML::Node& n)
    {
        n["recommended_attack_delay_ms"] = rec.recommendedTrackDelayMs;

        if (rec.recommendedTrackDelayMsByVelocity.empty())
        {
            n.remove ("recommended_attack_delay_ms_by_velocity");
        }
        else
        {
            YAML::Node m (YAML::NodeType::Map);
            for (const auto& [vel, delay] : rec.recommendedTrackDelayMsByVelocity)
                m[vel] = delay;
            n["recommended_attack_delay_ms_by_velocity"] = m;
        }
    });
}

}  // namespace vstdelayest::analysis
