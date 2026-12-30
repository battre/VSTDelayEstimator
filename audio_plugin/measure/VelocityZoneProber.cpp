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
#include "VelocityZoneProber.h"
#include "MetricsRead.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../analysis/AnalyzeSession.h"
#include "../io/YamlIO.h"
#include "Cell.h"
#include "Features.h"
#include "MidiBuilders.h"
#include "OfflineRenderer.h"
#include "Strategies.h"

namespace vstdelayest::measure
{

namespace
{
namespace velocity_zone_detail
{

constexpr int    kPanicSettleMs          = 100;
constexpr int    kCcSettleMs             = 100;
constexpr int    kEarlyStopMinTailMs     = 200;
constexpr int    kEarlyStopHoldMs        = 200;
constexpr float  kEarlyStopThresholdDbfs = -70.0f;
constexpr double kFlushHoldMs            = 50.0;
constexpr double kFlushMaxMs             = 1500.0;

int msToSamples (int ms, int sampleRate) noexcept
{
    return static_cast<int> ((static_cast<std::int64_t> (ms) * sampleRate) / 1000);
}

double computeMedian (std::vector<double> values) noexcept
{
    if (values.empty())
        return 0.0;
    std::sort (values.begin(), values.end());
    const std::size_t n = values.size();
    if (n % 2 == 1)
        return values[n / 2];
    return 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

juce::AudioBuffer<float> sliceMainStereoBus (const juce::AudioBuffer<float>& source,
                                             int                             startSample,
                                             int                             numSamples)
{
    const int clampedStart = std::clamp (startSample, 0, source.getNumSamples());
    const int available    = source.getNumSamples() - clampedStart;
    const int sliceLen     = std::clamp (numSamples, 0, available);
    const int inChannels   = source.getNumChannels();
    const int outChannels  = std::min (2, inChannels);

    juce::AudioBuffer<float> stereo (std::max (1, outChannels), sliceLen);
    stereo.clear();
    for (int ch = 0; ch < outChannels; ++ch)
        stereo.copyFrom (ch, 0, source, ch, clampedStart, sliceLen);
    return stereo;
}

std::pair<int, int> pickProbeNotes (const schemas::Articulation& art,
                                    const std::set<int>&         excluded)
{
    const int lo  = std::clamp (std::min (art.range.low, art.range.high), 0, 127);
    const int hi  = std::clamp (std::max (art.range.low, art.range.high), 0, 127);
    const int mid = (lo + hi) / 2;

    if (art.type == schemas::ArticulationType::Legato)
    {
        // Prefer a +2 semitone upward transition (startNote -> probeNote) inside [lo, hi]
        // avoiding excluded keyswitch notes.
        const int maxSpan = std::max (hi - mid, mid - lo);
        for (int off = 0; off <= maxSpan; ++off)
        {
            const int candidates[2] = { mid + off, mid - off };
            for (const int probeNote : candidates)
            {
                const int startNote = probeNote - 2;
                if (startNote >= lo && probeNote <= hi
                    && excluded.count (probeNote) == 0
                    && excluded.count (startNote) == 0)
                {
                    return { startNote, probeNote };
                }
            }
        }
    }

    // Fallback (or non-Legato): pick closest non-excluded note to mid in [lo, hi].
    int chosen = mid;
    if (excluded.count (chosen) > 0)
    {
        const int maxSpan = std::max (hi - mid, mid - lo);
        for (int off = 1; off <= maxSpan; ++off)
        {
            if (mid + off <= hi && excluded.count (mid + off) == 0) { chosen = mid + off; break; }
            if (mid - off >= lo && excluded.count (mid - off) == 0) { chosen = mid - off; break; }
        }
    }

    if (art.type == schemas::ArticulationType::Legato)
    {
        int startNote = (chosen - 2 >= 0) ? (chosen - 2) : std::min (127, chosen + 2);
        return { startNote, chosen };
    }
    return { chosen, chosen };
}

/** Pick up to 3 (startNote, probeNote) pairs across the low, mid, and high
 *  thirds of a legato articulation's playable range (WP E), each using a +2 st
 *  upward step (`startNote = probeNote - 2`) and avoiding excluded keyswitches. */
std::vector<std::pair<int, int>> pickLegatoProbePairs (
    const schemas::Articulation& art,
    const std::set<int>&         excluded)
{
    const int lo = std::clamp (std::min (art.range.low, art.range.high), 0, 127);
    const int hi = std::clamp (std::max (art.range.low, art.range.high), 0, 127);
    const int span = hi - lo;

    // Targets at 1/6, 3/6 (mid), and 5/6 of the range (centers of low/mid/high thirds).
    const int targets[3] = {
        lo + static_cast<int> (std::lround (span * (1.0 / 6.0))),
        lo + static_cast<int> (std::lround (span * (3.0 / 6.0))),
        lo + static_cast<int> (std::lround (span * (5.0 / 6.0)))
    };

    std::vector<std::pair<int, int>> pairs;
    std::set<int> usedProbes;
    for (const int target : targets)
    {
        const int maxOff = std::max (hi - target, target - lo);
        for (int off = 0; off <= maxOff; ++off)
        {
            const int cands[2] = { target + off, target - off };
            bool found = false;
            for (const int probeNote : cands)
            {
                const int startNote = probeNote - 2;
                if (startNote >= lo && probeNote <= hi
                    && excluded.count (probeNote) == 0
                    && excluded.count (startNote) == 0
                    && usedProbes.count (probeNote) == 0)
                {
                    pairs.emplace_back (startNote, probeNote);
                    usedProbes.insert (probeNote);
                    found = true;
                    break;
                }
            }
            if (found)
                break;
        }
    }

    if (pairs.empty())
        pairs.push_back (pickProbeNotes (art, excluded));
    return pairs;
}

}  // namespace velocity_zone_detail
}  // namespace

std::vector<VelocityZoneBand> detectVelocityZones (
    const std::vector<VelocityZonePoint>& points,
    double                                stepThresholdMs)
{
    std::vector<VelocityZonePoint> valid;
    valid.reserve (points.size());
    for (const auto& p : points)
    {
        if (p.valid && std::isfinite (p.delayMs) && p.velocity >= 1 && p.velocity <= 127)
            valid.push_back (p);
    }
    if (valid.empty())
        return {};

    std::sort (valid.begin(), valid.end(),
               [] (const VelocityZonePoint& a, const VelocityZonePoint& b)
               {
                   return a.velocity < b.velocity;
               });

    const double threshold = std::max (1.0e-6, stepThresholdMs);

    struct Cluster
    {
        std::vector<int>                 velocities;
        std::vector<double>              delays;
        std::vector<std::vector<double>> pairDelays;
    };

    std::vector<Cluster> clusters;
    for (const auto& p : valid)
    {
        if (clusters.empty())
        {
            clusters.push_back (Cluster { { p.velocity }, { p.delayMs }, { p.pairDelaysMs } });
            continue;
        }

        auto& cur = clusters.back();
        const double prevDelay   = cur.delays.back();
        const double runningMed  = velocity_zone_detail::computeMedian (cur.delays);
        const bool   stepFromPrev = std::abs (p.delayMs - prevDelay) >= threshold;
        const bool   stepFromMed  = std::abs (p.delayMs - runningMed) >= threshold;

        if (stepFromPrev || stepFromMed)
        {
            clusters.push_back (Cluster { { p.velocity }, { p.delayMs }, { p.pairDelaysMs } });
        }
        else
        {
            cur.velocities.push_back (p.velocity);
            cur.delays.push_back (p.delayMs);
            cur.pairDelays.push_back (p.pairDelaysMs);
        }
    }

    // Sawtooth / single-point RR oscillation suppression:
    // Merge any single-point cluster whose neighbours return to the same delay
    // plateau (within threshold), preventing cyclic round-robin jitter
    // (e.g. 100, 148, 95, 148, 95) from overfitting into spurious zones while
    // preserving genuine monotonic edge zones (e.g. Portamento at v<=20).
    auto mergeClusterRange = [&] (std::size_t first, std::size_t lastInclusive)
    {
        auto& dst = clusters[first];
        for (std::size_t k = first + 1; k <= lastInclusive; ++k)
        {
            dst.velocities.insert (dst.velocities.end(),
                                   clusters[k].velocities.begin(),
                                   clusters[k].velocities.end());
            dst.delays.insert (dst.delays.end(),
                               clusters[k].delays.begin(),
                               clusters[k].delays.end());
            dst.pairDelays.insert (dst.pairDelays.end(),
                                   clusters[k].pairDelays.begin(),
                                   clusters[k].pairDelays.end());
        }
        clusters.erase (clusters.begin() + static_cast<std::ptrdiff_t> (first + 1),
                        clusters.begin() + static_cast<std::ptrdiff_t> (lastInclusive + 1));
    };

    bool mergedAny = true;
    while (mergedAny && clusters.size() >= 2)
    {
        mergedAny = false;

        // 1. Interior single-point spike that immediately returns to the prior level.
        for (std::size_t i = 1; i + 1 < clusters.size(); ++i)
        {
            if (clusters[i].delays.size() == 1)
            {
                const double leftMed  = velocity_zone_detail::computeMedian (clusters[i - 1].delays);
                const double rightMed = velocity_zone_detail::computeMedian (clusters[i + 1].delays);
                if (std::abs (leftMed - rightMed) < threshold)
                {
                    mergeClusterRange (i - 1, i + 1);
                    mergedAny = true;
                    break;
                }
            }
        }
        if (mergedAny)
            continue;

        // 2. Alternating sawtooth starting/ending at an edge single-point cluster.
        if (clusters.size() >= 3 && clusters[0].delays.size() == 1)
        {
            const double m0 = velocity_zone_detail::computeMedian (clusters[0].delays);
            const double m2 = velocity_zone_detail::computeMedian (clusters[2].delays);
            if (std::abs (m0 - m2) < threshold)
            {
                mergeClusterRange (0, 2);
                mergedAny = true;
                continue;
            }
        }
        if (clusters.size() >= 3 && clusters.back().delays.size() == 1)
        {
            const std::size_t n = clusters.size();
            const double mLast  = velocity_zone_detail::computeMedian (clusters[n - 1].delays);
            const double mPrev2 = velocity_zone_detail::computeMedian (clusters[n - 3].delays);
            if (std::abs (mLast - mPrev2) < threshold)
            {
                mergeClusterRange (n - 3, n - 1);
                mergedAny = true;
                continue;
            }
        }

        // 3. Adjacent clusters whose medians are now within threshold after a merge.
        for (std::size_t i = 0; i + 1 < clusters.size(); ++i)
        {
            const double mA = velocity_zone_detail::computeMedian (clusters[i].delays);
            const double mB = velocity_zone_detail::computeMedian (clusters[i + 1].delays);
            if (std::abs (mA - mB) < threshold)
            {
                mergeClusterRange (i, i + 1);
                mergedAny = true;
                break;
            }
        }
    }

    // 4. Plateau-aware refinement for clean low-latency velocity zones:
    //    Some legato modes have tightly quantized multi-point plateaus separated
    //    by 10..29 ms (below the 30 ms general threshold).  Within any cluster of
    //    >= 4 points, partition into contiguous tight runs (within-run range <=
    //    5.5 ms, i.e. <= 1 STFT hop at 48 kHz / 256 smp) and split ONLY at
    //    boundaries between two adjacent multi-point plateaus (size >= 2 on both
    //    sides) separated by >= min(threshold, 10.0) ms (>= 2 STFT hops).
    //    This recovers clean 10..29 ms step zones while ignoring single-point
    //    edge jitter, 1-hop (5.33 ms) quantization shifts, smooth ramps, and
    //    oscillating round-robin noise.
    constexpr double kMaxPlateauSpreadMs  = 5.5;
    const double     plateauStepThreshold = std::min (threshold, 10.0);

    std::vector<Cluster> refined;
    refined.reserve (clusters.size());
    for (auto& c : clusters)
    {
        if (c.delays.size() < 4 || plateauStepThreshold >= threshold)
        {
            refined.push_back (std::move (c));
            continue;
        }

        // Partition c into contiguous tight runs with max - min <= kMaxPlateauSpreadMs.
        std::vector<Cluster> runs;
        double runMin = 0.0;
        double runMax = 0.0;
        for (std::size_t k = 0; k < c.delays.size(); ++k)
        {
            const double d = c.delays[k];
            const int    v = c.velocities[k];
            const auto&  pd = c.pairDelays[k];
            if (runs.empty())
            {
                runs.push_back (Cluster { { v }, { d }, { pd } });
                runMin = runMax = d;
                continue;
            }

            const double candMin = std::min (runMin, d);
            const double candMax = std::max (runMax, d);
            if (candMax - candMin <= kMaxPlateauSpreadMs)
            {
                runs.back().velocities.push_back (v);
                runs.back().delays.push_back (d);
                runs.back().pairDelays.push_back (pd);
                runMin = candMin;
                runMax = candMax;
            }
            else
            {
                runs.push_back (Cluster { { v }, { d }, { pd } });
                runMin = runMax = d;
            }
        }

        if (runs.size() < 2)
        {
            refined.push_back (std::move (c));
            continue;
        }

        // Cross-pair consistency check: when per-pair delays are available
        // (numPairs >= 2), require either:
        //   (a) a strict majority of probed pitch pairs to shift by
        //       >= plateauStepThreshold in the same direction, OR
        //   (b) both runs are near-zero-jitter plateaus (span <= 2 ms) AND
        //       every valid pair strictly shifts in dirSign by >= 4 ms
        //       (~1 STFT hop, rejecting completely flat 0 ms pairs) with at
        //       least one pair shifting by >= plateauStepThreshold.
        // Prevents a single jittery pitch pair from creating a phantom
        // sub-30 ms zone while still catching clean deterministic zones
        // where some pitch pairs shift by 1 STFT hop (~5.3 ms).
        auto pairsAgreeOnStep = [plateauStepThreshold] (const Cluster& a,
                                                        const Cluster& b,
                                                        double         dirSign) -> bool
        {
            std::size_t numPairs = 0;
            for (const auto& v : a.pairDelays)
                if (v.size() >= 2)
                    numPairs = (numPairs == 0) ? v.size() : std::min (numPairs, v.size());
            for (const auto& v : b.pairDelays)
                if (v.size() >= 2)
                    numPairs = (numPairs == 0) ? v.size() : std::min (numPairs, v.size());
            if (numPairs < 2)
                return true;  // no multi-pair telemetry available

            auto runSpan = [] (const std::vector<double>& d) -> double
            {
                if (d.empty()) return 0.0;
                const auto [mn, mx] = std::minmax_element (d.begin(), d.end());
                return *mx - *mn;
            };
            const bool deterministicPlateaus = (runSpan (a.delays) <= 2.0 && runSpan (b.delays) <= 2.0);
            constexpr double kMinUnanimousShiftMs = 4.0;

            std::size_t agreeing = 0;
            std::size_t unanimousMoving = 0;
            std::size_t validPairs = 0;
            for (std::size_t pIdx = 0; pIdx < numPairs; ++pIdx)
            {
                std::vector<double> aVals;
                std::vector<double> bVals;
                for (const auto& v : a.pairDelays)
                    if (pIdx < v.size() && std::isfinite (v[pIdx]))
                        aVals.push_back (v[pIdx]);
                for (const auto& v : b.pairDelays)
                    if (pIdx < v.size() && std::isfinite (v[pIdx]))
                        bVals.push_back (v[pIdx]);
                if (aVals.empty() || bVals.empty())
                    continue;
                ++validPairs;
                const double diff = velocity_zone_detail::computeMedian (bVals)
                                    - velocity_zone_detail::computeMedian (aVals);
                if (diff * dirSign >= plateauStepThreshold)
                    ++agreeing;
                if (diff * dirSign >= kMinUnanimousShiftMs)
                    ++unanimousMoving;
            }
            if (validPairs < 2 || (agreeing * 2 > validPairs))
                return true;
            return deterministicPlateaus && (unanimousMoving == validPairs) && (agreeing >= 1);
        };

        // Only split at boundaries where BOTH adjacent runs are multi-point
        // plateaus (size >= 2), both the direct boundary jump and the
        // run-to-run median shift are >= plateauStepThreshold, AND a majority
        // of probed pitch pairs agree on the step.
        std::vector<Cluster> subClusters;
        subClusters.push_back (runs[0]);
        for (std::size_t r = 1; r < runs.size(); ++r)
        {
            const auto&       prevRun      = runs[r - 1];
            const auto&       curRun       = runs[r];
            const double      prevRunMed   = velocity_zone_detail::computeMedian (prevRun.delays);
            const double      curRunMed    = velocity_zone_detail::computeMedian (curRun.delays);
            const double      boundaryStep = std::abs (curRun.delays.front() - prevRun.delays.back());
            const double      dirSign      = (curRunMed >= prevRunMed) ? 1.0 : -1.0;

            if (prevRun.delays.size() >= 2 && curRun.delays.size() >= 2
                && boundaryStep >= plateauStepThreshold
                && std::abs (curRunMed - prevRunMed) >= plateauStepThreshold
                && pairsAgreeOnStep (prevRun, curRun, dirSign))
            {
                subClusters.push_back (curRun);
            }
            else
            {
                auto& dst = subClusters.back();
                dst.velocities.insert (dst.velocities.end(),
                                       curRun.velocities.begin(),
                                       curRun.velocities.end());
                dst.delays.insert (dst.delays.end(),
                                   curRun.delays.begin(),
                                   curRun.delays.end());
                dst.pairDelays.insert (dst.pairDelays.end(),
                                       curRun.pairDelays.begin(),
                                       curRun.pairDelays.end());
            }
        }

        for (auto& sc : subClusters)
            refined.push_back (std::move (sc));
    }
    clusters = std::move (refined);

    std::vector<VelocityZoneBand> bands;
    bands.reserve (clusters.size());
    for (std::size_t i = 0; i < clusters.size(); ++i)
    {
        VelocityZoneBand band;
        band.medianDelayMs = velocity_zone_detail::computeMedian (clusters[i].delays);
        band.sampleCount   = static_cast<int> (clusters[i].delays.size());
        band.minVelocity   = (i == 0) ? 1 : bands.back().maxVelocity + 1;

        if (i + 1 < clusters.size())
        {
            const int prevMaxVel  = clusters[i].velocities.back();
            const int nextMinVel  = clusters[i + 1].velocities.front();
            const int midBoundary = (prevMaxVel + nextMinVel) / 2;
            band.maxVelocity = std::clamp (midBoundary, band.minVelocity, 127);
        }
        else
        {
            band.maxVelocity = 127;
        }

        if (band.minVelocity > band.maxVelocity)
            band.minVelocity = band.maxVelocity;

        bands.push_back (band);
    }

    return bands;
}

std::vector<VelocityZoneBand> refineVelocityZoneBoundaries (
    std::vector<VelocityZonePoint>&                   points,
    const std::function<VelocityZonePoint (int vel)>& probeFn,
    double                                            stepThresholdMs,
    std::atomic<bool>*                                cancelFlag)
{
    auto zones = detectVelocityZones (points, stepThresholdMs);
    if (zones.size() < 2 || ! probeFn)
        return zones;

    auto isCancelled = [&] () -> bool
    {
        return cancelFlag != nullptr && cancelFlag->load (std::memory_order_acquire);
    };

    std::set<int> probedVelocities;
    std::vector<int> validVelocities;
    for (const auto& p : points)
    {
        if (p.velocity >= 1 && p.velocity <= 127)
            probedVelocities.insert (p.velocity);
        if (p.valid && std::isfinite (p.delayMs) && p.velocity >= 1 && p.velocity <= 127)
            validVelocities.push_back (p.velocity);
    }
    std::sort (validVelocities.begin(), validVelocities.end());

    bool addedAny = false;
    for (std::size_t b = 0; b + 1 < zones.size(); ++b)
    {
        if (isCancelled())
            break;

        const auto& leftZone  = zones[b];
        const auto& rightZone = zones[b + 1];

        // Find the outermost valid coarse points bracketing this boundary.
        int loVel = -1;
        int hiVel = -1;
        for (const int v : validVelocities)
        {
            if (v <= leftZone.maxVelocity)
                loVel = v;
            if (v >= rightZone.minVelocity && hiVel < 0)
                hiVel = v;
        }
        if (loVel < 1 || hiVel <= loVel)
            continue;

        const double leftMed  = leftZone.medianDelayMs;
        const double rightMed = rightZone.medianDelayMs;

        while (hiVel - loVel > 1)
        {
            if (isCancelled())
                break;

            const int midVel = loVel + (hiVel - loVel) / 2;
            if (probedVelocities.count (midVel) > 0)
                break;

            const auto pt = probeFn (midVel);
            probedVelocities.insert (midVel);
            points.push_back (pt);
            addedAny = true;

            if (! pt.valid || ! std::isfinite (pt.delayMs))
                break;

            if (std::abs (pt.delayMs - leftMed) <= std::abs (pt.delayMs - rightMed))
                loVel = midVel;
            else
                hiVel = midVel;
        }
    }

    if (! addedAny)
        return zones;

    std::sort (points.begin(), points.end(),
               [] (const VelocityZonePoint& a, const VelocityZonePoint& b)
               {
                   return a.velocity < b.velocity;
               });

    return detectVelocityZones (points, stepThresholdMs);
}

std::vector<int> representativeVelocitiesForZones (
    const std::vector<VelocityZoneBand>& zones,
    std::size_t                          maxZones)
{
    if (zones.empty() || zones.size() > maxZones)
        return {};

    std::vector<int> vels;
    vels.reserve (zones.size());
    for (const auto& z : zones)
    {
        const int lo  = std::clamp (z.minVelocity, 1, 127);
        const int hi  = std::clamp (z.maxVelocity, lo, 127);
        const int mid = std::clamp ((lo + hi) / 2, 1, 127);
        if (vels.empty() || mid > vels.back())
            vels.push_back (mid);
    }
    return vels;
}

void saveVelocityZonesFile (const juce::File&                       file,
                            const std::vector<VelocityZoneProfile>& profiles)
{
    const auto parent = file.getParentDirectory();
    if (! parent.exists())
        parent.createDirectory();

    YAML::Node root (YAML::NodeType::Map);
    root["schema_version"] = 1;
    YAML::Node seq (YAML::NodeType::Sequence);
    for (const auto& prof : profiles)
        seq.push_back (prof);
    root["profiles"] = seq;
    io::YamlIO::saveAtomic (file, root);
}

std::vector<VelocityZoneProfile> loadVelocityZonesFile (const juce::File& file)
{
    std::vector<VelocityZoneProfile> out;
    if (! file.existsAsFile())
        return out;

    try
    {
        const auto root = io::YamlIO::load (file);
        if (! root)
            return out;

        YAML::Node seq;
        if (root.IsMap() && root["profiles"] && root["profiles"].IsSequence())
            seq = root["profiles"];
        else if (root.IsSequence())
            seq = root;
        else
            return out;

        out.reserve (seq.size());
        for (const auto& item : seq)
            out.push_back (item.as<VelocityZoneProfile>());
    }
    catch (...)
    {
        return {};
    }
    return out;
}

namespace VelocityZoneProber
{

VelocityZoneProfile probe (hosting::HostedPluginManager& manager,
                           std::uint32_t                 pluginId,
                           const schemas::Articulation&  art,
                           const Options&                opts)
{
    VelocityZoneProfile profile;
    profile.articulationKey  = sanitiseArticulationKey (art.name);
    profile.articulationName = art.name;

    auto* inst = manager.getPluginInstance (pluginId);
    if (inst == nullptr)
        return profile;

    std::vector<std::pair<int, int>> probePairs;
    if (art.type == schemas::ArticulationType::Legato)
    {
        probePairs = velocity_zone_detail::pickLegatoProbePairs (art, opts.excludedNotes);
        const auto& midPair = probePairs[probePairs.size() / 2];
        profile.startNote = midPair.first;
        profile.probeNote = midPair.second;
    }
    else
    {
        const auto singlePair = velocity_zone_detail::pickProbeNotes (art, opts.excludedNotes);
        probePairs.push_back (singlePair);
        profile.startNote = singlePair.first;
        profile.probeNote = singlePair.second;
    }

    const int sampleRate = std::max (8'000, opts.sampleRate);
    const int blockSize  = std::max (32, opts.blockSize);

    auto isCancelled = [&] () -> bool
    {
        return opts.cancelFlag != nullptr && opts.cancelFlag->load (std::memory_order_acquire);
    };

    const bool prefixControlsCc1  = prefixSetsController (art.prefix, 1);
    const bool prefixControlsCc11 = prefixSetsController (art.prefix, 11);
    const bool artDisablesCc1     = art.cc1Override.has_value()
                                    && art.cc1Override->size() == 1
                                    && art.cc1Override->front() < 0;
    const bool artDisablesCc11    = art.cc11Override.has_value()
                                    && art.cc11Override->size() == 1
                                    && art.cc11Override->front() < 0;

    const int effectiveCc1  = (prefixControlsCc1 || artDisablesCc1 || opts.fixedCc1 < 0)
                                  ? -1 : std::clamp (opts.fixedCc1, 0, 127);
    const int effectiveCc11 = (prefixControlsCc11 || artDisablesCc11 || opts.fixedCc11 < 0)
                                  ? -1 : std::clamp (opts.fixedCc11, 0, 127);

    auto strategy = makeStrategy (art.type);

    std::vector<int> velocities = opts.velocities;
    if (velocities.empty())
        velocities = { 3, 10, 20, 30, 45, 60, 65, 75, 85, 95, 101, 115, 127 };

    profile.points.reserve (velocities.size());

    const int repsPerVel = std::clamp (opts.repetitionsPerVelocity, 1, 5);
    const bool isLegato  = (art.type == schemas::ArticulationType::Legato);

    struct DualProbeResult
    {
        VelocityZonePoint primary;
        VelocityZonePoint attack;
    };
    std::map<int, DualProbeResult> probeCache;

    auto probeBothAtVelocity = [&] (int rawVel) -> DualProbeResult
    {
        const int vel = std::clamp (rawVel, 1, 127);
        if (const auto it = probeCache.find (vel); it != probeCache.end())
            return it->second;

        const bool multiPair = (isLegato && probePairs.size() >= 2);
        std::vector<double> pairMedians;
        std::vector<double> attackPairMedians;
        pairMedians.reserve (probePairs.size());
        if (isLegato)
            attackPairMedians.reserve (probePairs.size());

        for (const auto& [pairStartNote, pairProbeNote] : probePairs)
        {
            if (isCancelled())
                break;

            std::vector<double> repDelays;
            std::vector<double> repAttackDelays;
            repDelays.reserve (static_cast<std::size_t> (repsPerVel));
            if (isLegato)
                repAttackDelays.reserve (static_cast<std::size_t> (repsPerVel));

            for (int rep = 0; rep < repsPerVel; ++rep)
            {
                if (isCancelled())
                    break;

                Cell cell;
                cell.articulationName = art.name;
                cell.midiNote         = pairProbeNote;
                cell.velocity         = vel;
                cell.cc1              = effectiveCc1;
                cell.cc11             = effectiveCc11;
                if (isLegato)
                {
                    cell.previousNote = pairStartNote;
                    cell.direction    = (pairProbeNote >= pairStartNote)
                                            ? schemas::LegatoDirection::Up
                                            : schemas::LegatoDirection::Down;
                }

                StrategyConfig cfg;
                cfg.articulation = art;
                cfg.sampleRate   = sampleRate;
                cfg.pdcSamples   = std::max (0, inst->getLatencySamples());

                const auto strategyOut = strategy->prepare (cell, cfg);

                const bool resetControllers = (cell.cc1 >= 0 && cell.cc11 >= 0);
                juce::MidiBuffer fullMidi;
                appendPanic (fullMidi, 0, resetControllers);

                const int ccStart      = velocity_zone_detail::msToSamples (velocity_zone_detail::kPanicSettleMs, sampleRate);
                appendCellCcs (fullMidi, cell, ccStart);

                const int prefixStart  = ccStart + velocity_zone_detail::msToSamples (velocity_zone_detail::kCcSettleMs, sampleRate);
                const int measureStart = appendPrefix (fullMidi, art, prefixStart, sampleRate);

                for (const auto m : strategyOut.midi)
                    fullMidi.addEvent (m.getMessage(), m.samplePosition + measureStart);

                const int totalSamples = measureStart + strategyOut.totalSamples;
                const int lastMidiSample = std::max ({
                    measureStart + strategyOut.measurementNoteOnSample,
                    measureStart + strategyOut.measurementNoteOffSample,
                    fullMidi.isEmpty() ? 0 : fullMidi.getLastEventTime()
                });

                OfflineRenderer::Options renderOpts;
                renderOpts.sampleRate             = static_cast<double> (sampleRate);
                renderOpts.blockSize              = blockSize;
                renderOpts.numChannels            = 2;
                renderOpts.earlyStopMinSample     = lastMidiSample + std::max (0, cfg.pdcSamples)
                                                    + velocity_zone_detail::msToSamples (
                                                          velocity_zone_detail::kEarlyStopMinTailMs, sampleRate);
                renderOpts.earlyStopThresholdDbfs = velocity_zone_detail::kEarlyStopThresholdDbfs;
                renderOpts.earlyStopHoldSamples   = velocity_zone_detail::msToSamples (
                                                        velocity_zone_detail::kEarlyStopHoldMs, sampleRate);

                const auto fullAudio = OfflineRenderer::render (manager, pluginId, fullMidi, totalSamples, renderOpts);

                // Flush residual reverb tail if render did not early-stop on silence.
                if (fullAudio.getNumSamples() >= totalSamples)
                {
                    const int tailCheckSamples = std::min (
                        fullAudio.getNumSamples(),
                        velocity_zone_detail::msToSamples (static_cast<int> (velocity_zone_detail::kFlushHoldMs), sampleRate));
                    const int tailCheckStart = std::max (0, fullAudio.getNumSamples() - tailCheckSamples);
                    const float tailDbfs = features::linearToDbfs (
                        features::rms (fullAudio, tailCheckStart, tailCheckSamples));
                    if (tailDbfs >= velocity_zone_detail::kEarlyStopThresholdDbfs)
                    {
                        OfflineRenderer::FlushOptions flushOpts;
                        flushOpts.sampleRate    = static_cast<double> (sampleRate);
                        flushOpts.blockSize     = blockSize;
                        flushOpts.numChannels   = 2;
                        flushOpts.thresholdDbfs = velocity_zone_detail::kEarlyStopThresholdDbfs;
                        flushOpts.holdMs        = velocity_zone_detail::kFlushHoldMs;
                        flushOpts.maxFlushMs    = velocity_zone_detail::kFlushMaxMs;
                        OfflineRenderer::flushTail (manager, pluginId, flushOpts);
                    }
                }

                StrategyConfig extractCfg = cfg;
                extractCfg.pdcSamples     = std::max (0, inst->getLatencySamples());

                const int sliceLen     = fullAudio.getNumSamples() - measureStart;
                const auto stereoAudio = velocity_zone_detail::sliceMainStereoBus (fullAudio, measureStart, sliceLen);
                const auto metrics     = strategy->extract (stereoAudio, strategyOut, extractCfg);
                const auto metricsRead = toMetricsRead (metrics);

                if (! analysis::isSilentCell (metricsRead))
                {
                    if (const auto delayMs = analysis::pickPrimaryMetric (art, metricsRead);
                        delayMs.has_value() && std::isfinite (*delayMs))
                    {
                        repDelays.push_back (*delayMs);
                    }
                    if (isLegato)
                    {
                        if (const auto atkMs = analysis::pickLegatoAttackMetric (art, metricsRead);
                            atkMs.has_value() && std::isfinite (*atkMs))
                        {
                            repAttackDelays.push_back (*atkMs);
                        }
                    }
                }
            }

            if (! repDelays.empty())
                pairMedians.push_back (velocity_zone_detail::computeMedian (repDelays));
            if (! repAttackDelays.empty())
                attackPairMedians.push_back (velocity_zone_detail::computeMedian (repAttackDelays));
        }

        DualProbeResult res;
        res.primary.velocity = vel;
        if (! pairMedians.empty())
        {
            res.primary.delayMs = velocity_zone_detail::computeMedian (pairMedians);
            res.primary.valid   = true;
            if (multiPair)
                res.primary.pairDelaysMs = std::move (pairMedians);
        }
        res.attack.velocity = vel;
        if (! attackPairMedians.empty())
        {
            res.attack.delayMs = velocity_zone_detail::computeMedian (attackPairMedians);
            res.attack.valid   = true;
            if (multiPair)
                res.attack.pairDelaysMs = std::move (attackPairMedians);
        }

        probeCache[vel] = res;
        return res;
    };

    auto probeSingleVelocity = [&] (int rawVel) -> VelocityZonePoint
    {
        return probeBothAtVelocity (rawVel).primary;
    };

    for (const int rawVel : velocities)
    {
        if (isCancelled())
            break;

        const auto both = probeBothAtVelocity (rawVel);
        profile.points.push_back (both.primary);
    }

    if (opts.refineBoundaries && ! isCancelled())
    {
        profile.zones = refineVelocityZoneBoundaries (
            profile.points, probeSingleVelocity, opts.stepThresholdMs, opts.cancelFlag);
    }
    else
    {
        profile.zones = detectVelocityZones (profile.points, opts.stepThresholdMs);
    }

    // For Legato articulations, also build Note-1 attack velocity zones from the
    // cached probe points (0 extra renders for coarse points & shared boundaries;
    // only attack-only boundaries issue extra binary-search renders).
    if (isLegato && ! isCancelled())
    {
        profile.attackPoints.reserve (probeCache.size());
        for (const auto& [vel, both] : probeCache)
        {
            (void) vel;
            profile.attackPoints.push_back (both.attack);
        }

        auto probeAttackVelocity = [&] (int rawVel) -> VelocityZonePoint
        {
            return probeBothAtVelocity (rawVel).attack;
        };

        const double atkStepMs = std::max (1.0, opts.attackStepThresholdMs);
        if (opts.refineBoundaries && ! isCancelled())
        {
            profile.attackZones = refineVelocityZoneBoundaries (
                profile.attackPoints, probeAttackVelocity, atkStepMs, opts.cancelFlag);
        }
        else
        {
            profile.attackZones = detectVelocityZones (profile.attackPoints, atkStepMs);
        }
    }
    return profile;
}

namespace
{

double computeMad (const std::vector<double>& vals, double med) noexcept
{
    if (vals.empty())
        return 0.0;
    std::vector<double> dev;
    dev.reserve (vals.size());
    for (const double v : vals)
        dev.push_back (std::abs (v - med));
    return velocity_zone_detail::computeMedian (std::move (dev));
}

double computeMean (const std::vector<double>& vals, std::size_t begin, std::size_t end) noexcept
{
    if (end <= begin)
        return 0.0;
    double s = 0.0;
    for (std::size_t i = begin; i < end; ++i)
        s += vals[i];
    return s / static_cast<double> (end - begin);
}

double computeRssConstant (const std::vector<double>& vals, std::size_t begin, std::size_t end, double c) noexcept
{
    double rss = 0.0;
    for (std::size_t i = begin; i < end; ++i)
    {
        const double d = vals[i] - c;
        rss += d * d;
    }
    return rss;
}

double computeBic (double rss, std::size_t n, int numParams) noexcept
{
    constexpr double kNoiseFloorSq = 4.0;  // sigma_min = 2.0 ms
    const double mse = std::max (rss / static_cast<double> (n), kNoiseFloorSq);
    return static_cast<double> (n) * std::log (mse)
           + static_cast<double> (numParams) * std::log (static_cast<double> (n));
}

std::vector<int> pickSpacedPitches (const schemas::Articulation& art,
                                    const std::set<int>&         excluded,
                                    int                          desiredCount,
                                    int                          minSemitoneSpacing = 3)
{
    const int lo = std::clamp (std::min (art.range.low, art.range.high), 0, 127);
    const int hi = std::clamp (std::max (art.range.low, art.range.high), 0, 127);
    std::vector<int> candidates;
    for (int n = lo; n <= hi; ++n)
    {
        if (excluded.count (n) == 0)
            candidates.push_back (n);
    }
    if (candidates.empty())
        return { std::clamp ((lo + hi) / 2, 0, 127) };

    const int target = std::max (1, desiredCount);
    std::vector<int> chosen;
    if (target == 1)
    {
        chosen.push_back (candidates[candidates.size() / 2]);
        return chosen;
    }

    // Evenly sample across the inner 80% of the range first (avoiding extreme
    // quiet/noisy top & bottom edge notes) while respecting minSemitoneSpacing.
    const std::size_t margin = candidates.size() >= 8 ? candidates.size() / 10 : 0;
    const std::size_t iLo    = margin;
    const std::size_t iHi    = candidates.size() - 1 - margin;

    for (int k = 0; k < target; ++k)
    {
        const double frac = (target == 1) ? 0.5 : static_cast<double> (k) / static_cast<double> (target - 1);
        const std::size_t idx = iLo + static_cast<std::size_t> (std::lround (frac * static_cast<double> (iHi - iLo)));
        const int note = candidates[std::min (idx, candidates.size() - 1)];
        bool tooClose = false;
        for (const int prev : chosen)
        {
            if (std::abs (note - prev) < minSemitoneSpacing)
            {
                tooClose = true;
                break;
            }
        }
        if (! tooClose)
            chosen.push_back (note);
    }

    if (chosen.empty())
        chosen.push_back (candidates[candidates.size() / 2]);
    return chosen;
}

}  // namespace

AdaptiveVelocityModelResult classifyVelocityCurve (
    const std::vector<VelocityZonePoint>& points,
    double                                minStepMs)
{
    AdaptiveVelocityModelResult res;

    std::vector<VelocityZonePoint> valid;
    for (const auto& p : points)
    {
        if (p.valid && std::isfinite (p.delayMs) && p.velocity >= 1 && p.velocity <= 127)
            valid.push_back (p);
    }
    if (valid.size() < 4)
        return res;

    std::sort (valid.begin(), valid.end(), [] (const VelocityZonePoint& a, const VelocityZonePoint& b)
    {
        return a.velocity < b.velocity;
    });

    const std::size_t n = valid.size();
    std::vector<double> vs (n), ys (n);
    for (std::size_t i = 0; i < n; ++i)
    {
        vs[i] = static_cast<double> (valid[i].velocity);
        ys[i] = valid[i].delayMs;
    }

    // 1. Flat model (k = 1)
    const double flatMean = computeMean (ys, 0, n);
    const double flatRss  = computeRssConstant (ys, 0, n, flatMean);
    res.flatRmseMs = std::sqrt (flatRss / static_cast<double> (n));
    res.flatBic    = computeBic (flatRss, n, 1);

    VelocityZoneBand singleBand;
    singleBand.minVelocity   = 1;
    singleBand.maxVelocity   = 127;
    singleBand.medianDelayMs = velocity_zone_detail::computeMedian (ys);
    singleBand.sampleCount   = static_cast<int> (n);
    res.zones = { singleBand };

    if (flatRss <= 1.0e-9)
        return res;

    // 2. Continuous Linear Ramp model (k = 2)
    const double vMean = computeMean (vs, 0, n);
    double sxx = 0.0, sxy = 0.0;
    for (std::size_t i = 0; i < n; ++i)
    {
        const double dv = vs[i] - vMean;
        sxx += dv * dv;
        sxy += dv * (ys[i] - flatMean);
    }
    const double slope     = (sxx > 1.0e-9) ? (sxy / sxx) : 0.0;
    const double intercept = flatMean - slope * vMean;
    double linRss = 0.0;
    for (std::size_t i = 0; i < n; ++i)
    {
        const double err = ys[i] - (intercept + slope * vs[i]);
        linRss += err * err;
    }
    res.linearSlopeMsPerVel = slope;
    res.linearInterceptMs   = intercept;
    res.linearRmseMs        = std::sqrt (linRss / static_cast<double> (n));
    res.linearBic           = computeBic (linRss, n, 2);

    const double linearSpanMs = std::abs (slope * (vs.back() - vs.front()));
    const double linearR2     = 1.0 - (linRss / flatRss);
    const bool   linearEligible = (linearSpanMs >= minStepMs)
                                  && (linearR2 >= 0.60)
                                  && (res.flatRmseMs - res.linearRmseMs >= 3.0)
                                  && (res.flatBic - res.linearBic >= 4.0);

    // 3. 2-Zone Piecewise-Constant Step model (k = 3: 2 levels + 1 split)
    double bestStep2Rss = std::numeric_limits<double>::infinity();
    std::size_t bestSplit2 = 0;
    for (std::size_t s = 2; s + 2 <= n; ++s)
    {
        const double m1 = computeMean (ys, 0, s);
        const double m2 = computeMean (ys, s, n);
        std::vector<double> y1 (ys.begin(), ys.begin() + static_cast<std::ptrdiff_t> (s));
        std::vector<double> y2 (ys.begin() + static_cast<std::ptrdiff_t> (s), ys.end());
        const double med1 = velocity_zone_detail::computeMedian (y1);
        const double med2 = velocity_zone_detail::computeMedian (y2);
        const double mad1 = computeMad (y1, med1);
        const double mad2 = computeMad (y2, med2);
        const double jump = std::abs (med2 - med1);
        if (jump < minStepMs || jump < 2.0 * std::max ({ mad1, mad2, 1.0 }))
            continue;

        const double rss = computeRssConstant (ys, 0, s, m1) + computeRssConstant (ys, s, n, m2);
        if (rss < bestStep2Rss)
        {
            bestStep2Rss = rss;
            bestSplit2   = s;
        }
    }
    bool step2Eligible = false;
    if (std::isfinite (bestStep2Rss))
    {
        res.step2RmseMs = std::sqrt (bestStep2Rss / static_cast<double> (n));
        res.step2Bic    = computeBic (bestStep2Rss, n, 3);
        const double r2 = 1.0 - (bestStep2Rss / flatRss);
        step2Eligible   = (r2 >= 0.60)
                          && (res.flatRmseMs - res.step2RmseMs >= 3.0)
                          && (res.flatBic - res.step2Bic >= 4.0);
    }

    // 4. 3-Zone Piecewise-Constant Step model (k = 5: 3 levels + 2 splits)
    double bestStep3Rss = std::numeric_limits<double>::infinity();
    std::size_t bestSplit3a = 0, bestSplit3b = 0;
    if (n >= 6)
    {
        for (std::size_t s1 = 2; s1 + 4 <= n; ++s1)
        {
            for (std::size_t s2 = s1 + 2; s2 + 2 <= n; ++s2)
            {
                std::vector<double> y1 (ys.begin(), ys.begin() + static_cast<std::ptrdiff_t> (s1));
                std::vector<double> y2 (ys.begin() + static_cast<std::ptrdiff_t> (s1),
                                        ys.begin() + static_cast<std::ptrdiff_t> (s2));
                std::vector<double> y3 (ys.begin() + static_cast<std::ptrdiff_t> (s2), ys.end());
                const double med1 = velocity_zone_detail::computeMedian (y1);
                const double med2 = velocity_zone_detail::computeMedian (y2);
                const double med3 = velocity_zone_detail::computeMedian (y3);
                const double mad1 = computeMad (y1, med1);
                const double mad2 = computeMad (y2, med2);
                const double mad3 = computeMad (y3, med3);
                const double j12  = std::abs (med2 - med1);
                const double j23  = std::abs (med3 - med2);
                if (j12 < minStepMs || j23 < minStepMs)
                    continue;
                if (j12 < 2.0 * std::max ({ mad1, mad2, 1.0 })
                    || j23 < 2.0 * std::max ({ mad2, mad3, 1.0 }))
                    continue;

                const double rss = computeRssConstant (ys, 0, s1, computeMean (ys, 0, s1))
                                   + computeRssConstant (ys, s1, s2, computeMean (ys, s1, s2))
                                   + computeRssConstant (ys, s2, n, computeMean (ys, s2, n));
                if (rss < bestStep3Rss)
                {
                    bestStep3Rss = rss;
                    bestSplit3a  = s1;
                    bestSplit3b  = s2;
                }
            }
        }
    }
    bool step3Eligible = false;
    if (std::isfinite (bestStep3Rss))
    {
        res.step3RmseMs = std::sqrt (bestStep3Rss / static_cast<double> (n));
        res.step3Bic    = computeBic (bestStep3Rss, n, 5);
        const double r2 = 1.0 - (bestStep3Rss / flatRss);
        step3Eligible   = (r2 >= 0.60)
                          && (res.flatRmseMs - res.step3RmseMs >= 3.0)
                          && (res.flatBic - res.step3Bic >= 4.0);
    }

    auto makeBandsFromSplits = [&] (const std::vector<std::size_t>& splits) -> std::vector<VelocityZoneBand>
    {
        std::vector<std::size_t> bounds = { 0 };
        for (const auto s : splits)
            bounds.push_back (s);
        bounds.push_back (n);

        std::vector<VelocityZoneBand> bands;
        for (std::size_t b = 0; b + 1 < bounds.size(); ++b)
        {
            const std::size_t loIdx = bounds[b];
            const std::size_t hiIdx = bounds[b + 1];
            std::vector<double> sub (ys.begin() + static_cast<std::ptrdiff_t> (loIdx),
                                     ys.begin() + static_cast<std::ptrdiff_t> (hiIdx));
            VelocityZoneBand band;
            band.medianDelayMs = velocity_zone_detail::computeMedian (sub);
            band.sampleCount   = static_cast<int> (hiIdx - loIdx);
            band.minVelocity   = (b == 0) ? 1 : bands.back().maxVelocity + 1;
            if (b + 2 < bounds.size())
            {
                const int mid = (valid[hiIdx - 1].velocity + valid[hiIdx].velocity) / 2;
                band.maxVelocity = std::clamp (mid, band.minVelocity, 127);
            }
            else
            {
                band.maxVelocity = 127;
            }
            bands.push_back (band);
        }
        return bands;
    };

    // Pick lowest BIC among eligible non-flat models.
    double bestBic = res.flatBic;
    if (linearEligible && res.linearBic < bestBic)
    {
        bestBic      = res.linearBic;
        res.kind     = VelocityModelKind::LinearRamp;
        res.rSquared = linearR2;
    }
    if (step2Eligible && res.step2Bic < bestBic)
    {
        bestBic      = res.step2Bic;
        res.kind     = VelocityModelKind::Zones;
        res.rSquared = 1.0 - (bestStep2Rss / flatRss);
        res.zones    = makeBandsFromSplits ({ bestSplit2 });
    }
    if (step3Eligible && res.step3Bic < bestBic)
    {
        bestBic      = res.step3Bic;
        res.kind     = VelocityModelKind::Zones;
        res.rSquared = 1.0 - (bestStep3Rss / flatRss);
        res.zones    = makeBandsFromSplits ({ bestSplit3a, bestSplit3b });
    }

    return res;
}

AdaptiveVelocityModelResult disambiguateRampVsZones (
    std::vector<VelocityZonePoint>&                   points,
    const std::function<VelocityZonePoint (int vel)>& probeFn,
    double                                            minStepMs,
    std::atomic<bool>*                                cancelFlag)
{
    auto res = classifyVelocityCurve (points, minStepMs);
    if (res.kind != VelocityModelKind::LinearRamp || ! probeFn)
        return res;

    auto isCancelled = [&] () noexcept -> bool
    {
        return cancelFlag != nullptr && cancelFlag->load (std::memory_order_relaxed);
    };

    std::vector<VelocityZonePoint> valid;
    std::set<int> existingVels;
    for (const auto& p : points)
    {
        if (p.valid && std::isfinite (p.delayMs) && p.velocity >= 1 && p.velocity <= 127)
        {
            valid.push_back (p);
            existingVels.insert (p.velocity);
        }
    }
    if (valid.size() < 4)
        return res;

    std::sort (valid.begin(), valid.end(), [] (const VelocityZonePoint& a, const VelocityZonePoint& b)
    {
        return a.velocity < b.velocity;
    });

    // Find the steepest adjacent coarse interval with room to bisect.
    std::size_t bestIdx   = 0;
    double      bestJump  = -1.0;
    for (std::size_t i = 0; i + 1 < valid.size(); ++i)
    {
        if (valid[i + 1].velocity - valid[i].velocity <= 1)
            continue;
        const double jump = std::abs (valid[i + 1].delayMs - valid[i].delayMs);
        if (jump > bestJump)
        {
            bestJump = jump;
            bestIdx  = i;
        }
    }
    if (bestJump < 0.0)
        return res;

    // Guide the 4-step binary search using plateau medians left/right of the steepest jump.
    std::vector<double> leftVals, rightVals;
    for (std::size_t i = 0; i <= bestIdx; ++i)
        leftVals.push_back (valid[i].delayMs);
    for (std::size_t i = bestIdx + 1; i < valid.size(); ++i)
        rightVals.push_back (valid[i].delayMs);
    const double leftLevel  = velocity_zone_detail::computeMedian (leftVals);
    const double rightLevel = velocity_zone_detail::computeMedian (rightVals);

    int loV = valid[bestIdx].velocity;
    int hiV = valid[bestIdx + 1].velocity;
    bool addedAny = false;

    for (int iter = 0; iter < 4 && (hiV - loV) > 1 && ! isCancelled(); ++iter)
    {
        const int midV = (loV + hiV) / 2;
        if (existingVels.count (midV) > 0)
            break;
        const auto pt = probeFn (midV);
        existingVels.insert (midV);
        points.push_back (pt);
        addedAny = true;
        if (! pt.valid || ! std::isfinite (pt.delayMs))
            break;

        const bool belongsLeft = (std::abs (pt.delayMs - leftLevel)
                                  <= std::abs (pt.delayMs - rightLevel));
        if (belongsLeft)
            loV = midV;
        else
            hiV = midV;
    }

    if (! addedAny)
        return res;

    std::sort (points.begin(), points.end(), [] (const VelocityZonePoint& a, const VelocityZonePoint& b)
    {
        return a.velocity < b.velocity;
    });
    return classifyVelocityCurve (points, minStepMs);
}

AdaptiveVelocityProbeResult probeAdaptive (
    hosting::HostedPluginManager& manager,
    std::uint32_t                 pluginId,
    const schemas::Articulation&  art,
    const AdaptiveOptions&        opts)
{
    const auto tStart = std::chrono::steady_clock::now();
    AdaptiveVelocityProbeResult out;

    auto isCancelled = [&] () noexcept -> bool
    {
        return opts.cancelFlag != nullptr && opts.cancelFlag->load (std::memory_order_relaxed);
    };

    auto* inst = manager.getPluginInstance (pluginId);
    if (inst == nullptr)
    {
        out.gateReason = "No plugin instance loaded.";
        return out;
    }

    const int sampleRate    = std::max (8000, opts.sampleRate);
    const int blockSize     = std::max (64, opts.blockSize);
    const int effectiveCc1  = art.cc1Override.has_value() && ! art.cc1Override->empty()
                                  ? art.cc1Override->front()
                                  : opts.fixedCc1;
    const int effectiveCc11 = art.cc11Override.has_value() && ! art.cc11Override->empty()
                                  ? art.cc11Override->front()
                                  : opts.fixedCc11;

    auto strategy = makeStrategy (art.type);

    struct SingleHitResult
    {
        bool   valid    { false };
        double delayMs  { 0.0 };
        double peakDbfs { -200.0 };
    };

    auto probeNoteAtVel = [&] (int note, int rawVel, int reps) -> SingleHitResult
    {
        const int vel = std::clamp (rawVel, 1, 127);
        std::vector<double> delays;
        std::vector<double> peaks;
        delays.reserve (static_cast<std::size_t> (reps));
        peaks.reserve (static_cast<std::size_t> (reps));

        for (int rep = 0; rep < reps; ++rep)
        {
            if (isCancelled())
                break;

            Cell cell;
            cell.articulationName = art.name;
            cell.midiNote         = note;
            cell.velocity         = vel;
            cell.cc1              = effectiveCc1;
            cell.cc11             = effectiveCc11;

            StrategyConfig cfg;
            cfg.articulation = art;
            cfg.sampleRate   = sampleRate;
            cfg.pdcSamples   = std::max (0, inst->getLatencySamples());

            const auto strategyOut = strategy->prepare (cell, cfg);
            const bool resetControllers = (cell.cc1 >= 0 && cell.cc11 >= 0);
            juce::MidiBuffer fullMidi;
            appendPanic (fullMidi, 0, resetControllers);

            const int ccStart      = velocity_zone_detail::msToSamples (velocity_zone_detail::kPanicSettleMs, sampleRate);
            appendCellCcs (fullMidi, cell, ccStart);
            const int prefixStart  = ccStart + velocity_zone_detail::msToSamples (velocity_zone_detail::kCcSettleMs, sampleRate);
            const int measureStart = appendPrefix (fullMidi, art, prefixStart, sampleRate);
            for (const auto m : strategyOut.midi)
                fullMidi.addEvent (m.getMessage(), m.samplePosition + measureStart);

            const int totalSamples = measureStart + strategyOut.totalSamples;
            const int lastMidiSample = std::max ({
                measureStart + strategyOut.measurementNoteOnSample,
                measureStart + strategyOut.measurementNoteOffSample,
                fullMidi.isEmpty() ? 0 : fullMidi.getLastEventTime()
            });

            OfflineRenderer::Options renderOpts;
            renderOpts.sampleRate             = static_cast<double> (sampleRate);
            renderOpts.blockSize              = blockSize;
            renderOpts.numChannels            = 2;
            renderOpts.earlyStopMinSample     = lastMidiSample + std::max (0, cfg.pdcSamples)
                                                + velocity_zone_detail::msToSamples (
                                                      velocity_zone_detail::kEarlyStopMinTailMs, sampleRate);
            renderOpts.earlyStopThresholdDbfs = velocity_zone_detail::kEarlyStopThresholdDbfs;
            renderOpts.earlyStopHoldSamples   = velocity_zone_detail::msToSamples (
                                                    velocity_zone_detail::kEarlyStopHoldMs, sampleRate);

            const auto fullAudio = OfflineRenderer::render (manager, pluginId, fullMidi, totalSamples, renderOpts);
            if (fullAudio.getNumSamples() >= totalSamples)
            {
                const int tailCheckSamples = std::min (
                    fullAudio.getNumSamples(),
                    velocity_zone_detail::msToSamples (static_cast<int> (velocity_zone_detail::kFlushHoldMs), sampleRate));
                const int tailCheckStart = std::max (0, fullAudio.getNumSamples() - tailCheckSamples);
                const float tailDbfs = features::linearToDbfs (
                    features::rms (fullAudio, tailCheckStart, tailCheckSamples));
                if (tailDbfs >= velocity_zone_detail::kEarlyStopThresholdDbfs)
                {
                    OfflineRenderer::FlushOptions flushOpts;
                    flushOpts.sampleRate    = static_cast<double> (sampleRate);
                    flushOpts.blockSize     = blockSize;
                    flushOpts.numChannels   = 2;
                    flushOpts.thresholdDbfs = velocity_zone_detail::kEarlyStopThresholdDbfs;
                    flushOpts.holdMs        = velocity_zone_detail::kFlushHoldMs;
                    flushOpts.maxFlushMs    = velocity_zone_detail::kFlushMaxMs;
                    OfflineRenderer::flushTail (manager, pluginId, flushOpts);
                }
            }

            StrategyConfig extractCfg = cfg;
            extractCfg.pdcSamples     = std::max (0, inst->getLatencySamples());
            const int sliceLen        = fullAudio.getNumSamples() - measureStart;
            const auto stereoAudio    = velocity_zone_detail::sliceMainStereoBus (fullAudio, measureStart, sliceLen);
            const auto metrics        = strategy->extract (stereoAudio, strategyOut, extractCfg);
            const auto metricsRead    = toMetricsRead (metrics);

            if (! analysis::isSilentCell (metricsRead))
            {
                if (const auto d = analysis::pickPrimaryMetric (art, metricsRead);
                    d.has_value() && std::isfinite (*d))
                {
                    delays.push_back (*d);
                    peaks.push_back (static_cast<double> (metrics.peakDbfs.value_or (-200.0f)));
                }
            }
        }

        SingleHitResult hr;
        if (! delays.empty())
        {
            hr.valid    = true;
            hr.delayMs  = velocity_zone_detail::computeMedian (delays);
            hr.peakDbfs = velocity_zone_detail::computeMedian (peaks);
        }
        return hr;
    };

    // ── Stage 0: Constant-budget paired per-pitch gate ──────────────────────
    const int rr = opts.roundRobinCount > 0 ? opts.roundRobinCount : 2;
    const int reps = std::clamp (rr, 1, 4);
    const int numGatePitches = std::clamp (static_cast<int> (std::lround (12.0 / static_cast<double> (reps))), 3, 7);
    const auto gatePitches = pickSpacedPitches (art, opts.excludedNotes, numGatePitches, 3);

    out.gatePitchesProbed = static_cast<int> (gatePitches.size());
    out.gateRepsPerVel    = reps;

    static constexpr int kGateVels[3] = { 40, 80, 110 };
    struct PitchRow
    {
        int    note { 60 };
        double d[3] { 0.0, 0.0, 0.0 };
        double minPeakDbfs { -200.0 };
        bool   ok { false };
    };

    std::vector<PitchRow> validRows;
    double globalMinPeak = 0.0;
    bool   haveAnyPeak   = false;

    for (const int p : gatePitches)
    {
        if (isCancelled())
            break;

        PitchRow row;
        row.note = p;
        row.ok   = true;
        double rowMinPeak = 0.0;
        for (int vi = 0; vi < 3; ++vi)
        {
            const auto hr = probeNoteAtVel (p, kGateVels[vi], reps);
            if (! hr.valid || hr.peakDbfs < opts.minPeakDbfs)
            {
                row.ok = false;
                if (hr.valid)
                {
                    rowMinPeak = (vi == 0) ? hr.peakDbfs : std::min (rowMinPeak, hr.peakDbfs);
                    globalMinPeak = haveAnyPeak ? std::min (globalMinPeak, hr.peakDbfs) : hr.peakDbfs;
                    haveAnyPeak = true;
                }
                break;
            }
            row.d[vi] = hr.delayMs;
            rowMinPeak = (vi == 0) ? hr.peakDbfs : std::min (rowMinPeak, hr.peakDbfs);
            globalMinPeak = haveAnyPeak ? std::min (globalMinPeak, hr.peakDbfs) : hr.peakDbfs;
            haveAnyPeak = true;
        }
        row.minPeakDbfs = rowMinPeak;
        if (row.ok)
            validRows.push_back (row);
    }

    out.gateMinPeakDbfs = haveAnyPeak ? globalMinPeak : -200.0;

    // Check best velocity pair (among 40/80, 80/110, 40/110) for paired shift & sign consistency.
    if (validRows.size() < 2)
    {
        out.gatePassed = false;
        out.gateReason = "Too few loud/valid pitches (" + std::to_string (validRows.size())
                         + " >= " + std::to_string (static_cast<int> (opts.minPeakDbfs)) + " dBFS).";
    }
    else
    {
        static constexpr std::pair<int, int> kPairs[3] = { { 0, 2 }, { 0, 1 }, { 1, 2 } };
        double bestAbsMed = -1.0;
        double bestMed    = 0.0;
        double bestCons   = 0.0;
        int    bestStrong = 0;
        bool   bestOpposed = false;

        for (const auto [a, b] : kPairs)
        {
            std::vector<double> deltas;
            deltas.reserve (validRows.size());
            for (const auto& r : validRows)
                deltas.push_back (r.d[b] - r.d[a]);
            const double med = velocity_zone_detail::computeMedian (deltas);
            const double sign = (med >= 0.0) ? 1.0 : -1.0;
            int agree = 0, strong = 0;
            bool opposed = false;
            for (const double del : deltas)
            {
                if (del * sign > 0.0)
                    ++agree;
                if (del * sign >= 12.0)
                    ++strong;
                if (del * sign < -5.0)
                    opposed = true;
            }
            const double cons = static_cast<double> (agree) / static_cast<double> (deltas.size());
            if (std::abs (med) > bestAbsMed)
            {
                bestAbsMed  = std::abs (med);
                bestMed     = med;
                bestCons    = cons;
                bestStrong  = strong;
                bestOpposed = opposed;
            }
        }

        out.gateMedianDeltaMs   = bestMed;
        out.gateSignConsistency = bestCons;

        const bool spreadOk = (bestAbsMed >= opts.minStepMs);
        const bool consOk   = (validRows.size() == 3)
                                  ? (bestStrong >= 2 && ! bestOpposed)
                                  : (bestCons >= 0.70);
        if (spreadOk && consOk)
        {
            out.gatePassed = true;
            out.gateReason = "Passed paired-pitch gate.";
        }
        else if (! spreadOk)
        {
            out.gatePassed = false;
            out.gateReason = "Paired median shift below threshold.";
        }
        else
        {
            out.gatePassed = false;
            out.gateReason = "Inconsistent shift direction across pitches (likely per-note/RR noise).";
        }
    }

    if (! out.gatePassed && ! opts.forceFullSweep)
    {
        out.elapsedSec = std::chrono::duration<double> (std::chrono::steady_clock::now() - tStart).count();
        return out;
    }

    // ── Stage 1: Multi-pitch coarse 10-point sweep ──────────────────────────
    const int desiredSweepPitches = (rr <= 1) ? 3 : (rr == 2 ? 2 : 1);
    std::vector<int> sweepPitches;
    // Prefer loudest valid pitches from Stage 0, spread across the list.
    if (! validRows.empty())
    {
        const std::size_t m = validRows.size();
        const int count = std::min (desiredSweepPitches, static_cast<int> (m));
        for (int k = 0; k < count; ++k)
        {
            const std::size_t idx = (count == 1)
                                        ? (m / 2)
                                        : static_cast<std::size_t> (std::lround (
                                              static_cast<double> (k) * static_cast<double> (m - 1)
                                              / static_cast<double> (count - 1)));
            sweepPitches.push_back (validRows[idx].note);
        }
    }
    else
    {
        sweepPitches = pickSpacedPitches (art, opts.excludedNotes, desiredSweepPitches, 3);
    }
    out.sweepPitches = sweepPitches;

    static const std::vector<int> kCoarseVels = { 3, 10, 22, 35, 48, 60, 72, 85, 98, 110, 122 };
    const std::size_t P = sweepPitches.size();
    const std::size_t V = kCoarseVels.size();

    std::vector<std::vector<SingleHitResult>> grid (P, std::vector<SingleHitResult> (V));
    std::vector<double> pitchMedians (P, 0.0);
    std::vector<double> allValidDelays;

    for (std::size_t pi = 0; pi < P; ++pi)
    {
        std::vector<double> pVals;
        for (std::size_t vi = 0; vi < V; ++vi)
        {
            if (isCancelled())
                break;
            grid[pi][vi] = probeNoteAtVel (sweepPitches[pi], kCoarseVels[vi], reps);
            if (grid[pi][vi].valid && grid[pi][vi].peakDbfs >= opts.minPeakDbfs)
            {
                pVals.push_back (grid[pi][vi].delayMs);
                allValidDelays.push_back (grid[pi][vi].delayMs);
            }
        }
        if (! pVals.empty())
            pitchMedians[pi] = velocity_zone_detail::computeMedian (pVals);
    }

    const double grandMed = allValidDelays.empty() ? 0.0 : velocity_zone_detail::computeMedian (allValidDelays);

    out.sweepPoints.reserve (V);
    for (std::size_t vi = 0; vi < V; ++vi)
    {
        std::vector<double> aligned;
        for (std::size_t pi = 0; pi < P; ++pi)
        {
            if (grid[pi][vi].valid && grid[pi][vi].peakDbfs >= opts.minPeakDbfs)
                aligned.push_back (grid[pi][vi].delayMs - pitchMedians[pi] + grandMed);
        }
        VelocityZonePoint pt;
        pt.velocity = kCoarseVels[vi];
        if (! aligned.empty())
        {
            pt.delayMs = velocity_zone_detail::computeMedian (aligned);
            pt.valid   = true;
        }
        out.sweepPoints.push_back (pt);
    }

    // ── Stage 2: Model Selection (Flat vs LinearRamp vs 2/3-Zone Steps) ─────
    auto probeAlignedVel = [&] (int rawVel) -> VelocityZonePoint
    {
        std::vector<double> aligned;
        for (std::size_t pi = 0; pi < P; ++pi)
        {
            const auto hr = probeNoteAtVel (sweepPitches[pi], rawVel, reps);
            if (hr.valid && hr.peakDbfs >= opts.minPeakDbfs)
                aligned.push_back (hr.delayMs - pitchMedians[pi] + grandMed);
        }
        VelocityZonePoint pt;
        pt.velocity = std::clamp (rawVel, 1, 127);
        if (! aligned.empty())
        {
            pt.delayMs = velocity_zone_detail::computeMedian (aligned);
            pt.valid   = true;
        }
        return pt;
    };

    if (opts.refineBoundaries && ! isCancelled())
        out.model = disambiguateRampVsZones (out.sweepPoints, probeAlignedVel, opts.minStepMs, opts.cancelFlag);
    else
        out.model = classifyVelocityCurve (out.sweepPoints, opts.minStepMs);

    // ── Stage 3: Binary-search boundary refinement if Zones won ─────────────
    if (opts.refineBoundaries && out.model.kind == VelocityModelKind::Zones
        && out.model.zones.size() >= 2 && ! isCancelled())
    {

        // Refine each zone boundary via 4-step binary search between adjacent coarse points.
        for (std::size_t zi = 0; zi + 1 < out.model.zones.size(); ++zi)
        {
            const double leftLevel  = out.model.zones[zi].medianDelayMs;
            const double rightLevel = out.model.zones[zi + 1].medianDelayMs;
            const double midLevel   = 0.5 * (leftLevel + rightLevel);

            // Bracket: last sweep point <= maxVelocity, first sweep point > maxVelocity
            int loV = 1, hiV = 127;
            for (const auto& pt : out.sweepPoints)
            {
                if (! pt.valid) continue;
                if (pt.velocity <= out.model.zones[zi].maxVelocity)
                    loV = std::max (loV, pt.velocity);
                else if (hiV == 127)
                    hiV = pt.velocity;
            }

            for (int iter = 0; iter < 4 && (hiV - loV) > 1 && ! isCancelled(); ++iter)
            {
                const int midV = (loV + hiV) / 2;
                const auto pt  = probeAlignedVel (midV);
                out.sweepPoints.push_back (pt);
                if (! pt.valid)
                    break;

                const bool belongsLeft = (std::abs (pt.delayMs - leftLevel)
                                          <= std::abs (pt.delayMs - rightLevel));
                if (belongsLeft)
                    loV = midV;
                else
                    hiV = midV;
                (void) midLevel;
            }

            out.model.zones[zi].maxVelocity     = loV;
            out.model.zones[zi + 1].minVelocity = std::min (127, loV + 1);
        }

        std::sort (out.sweepPoints.begin(), out.sweepPoints.end(),
                   [] (const VelocityZonePoint& a, const VelocityZonePoint& b) { return a.velocity < b.velocity; });
    }

    out.elapsedSec = std::chrono::duration<double> (std::chrono::steady_clock::now() - tStart).count();
    return out;
}

}  // namespace VelocityZoneProber

}  // namespace vstdelayest::measure

namespace YAML
{

using vstdelayest::measure::VelocityZoneBand;
using vstdelayest::measure::VelocityZonePoint;
using vstdelayest::measure::VelocityZoneProfile;

Node convert<VelocityZonePoint>::encode (const VelocityZonePoint& rhs)
{
    Node node (NodeType::Map);
    node.SetStyle (EmitterStyle::Flow);
    node["velocity"] = rhs.velocity;
    node["delay_ms"] = rhs.delayMs;
    node["valid"]    = rhs.valid;
    if (! rhs.pairDelaysMs.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const double d : rhs.pairDelaysMs)
            seq.push_back (d);
        node["pair_delays_ms"] = seq;
    }
    return node;
}

bool convert<VelocityZonePoint>::decode (const Node& node, VelocityZonePoint& rhs)
{
    if (! node.IsMap())
        return false;
    rhs = {};
    if (node["velocity"]) rhs.velocity = node["velocity"].as<int>();
    if (node["delay_ms"]) rhs.delayMs  = node["delay_ms"].as<double>();
    if (node["valid"])    rhs.valid    = node["valid"].as<bool>();
    if (const auto pd = node["pair_delays_ms"]; pd && pd.IsSequence())
    {
        rhs.pairDelaysMs.reserve (pd.size());
        for (const auto& item : pd)
            rhs.pairDelaysMs.push_back (item.as<double>());
    }
    return true;
}

Node convert<VelocityZoneBand>::encode (const VelocityZoneBand& rhs)
{
    Node node (NodeType::Map);
    node.SetStyle (EmitterStyle::Flow);
    node["min_velocity"]    = rhs.minVelocity;
    node["max_velocity"]    = rhs.maxVelocity;
    node["median_delay_ms"] = rhs.medianDelayMs;
    node["sample_count"]    = rhs.sampleCount;
    return node;
}

bool convert<VelocityZoneBand>::decode (const Node& node, VelocityZoneBand& rhs)
{
    if (! node.IsMap())
        return false;
    rhs = {};
    if (node["min_velocity"])    rhs.minVelocity   = node["min_velocity"].as<int>();
    if (node["max_velocity"])    rhs.maxVelocity   = node["max_velocity"].as<int>();
    if (node["median_delay_ms"]) rhs.medianDelayMs = node["median_delay_ms"].as<double>();
    if (node["sample_count"])    rhs.sampleCount   = node["sample_count"].as<int>();
    return true;
}

Node convert<VelocityZoneProfile>::encode (const VelocityZoneProfile& rhs)
{
    Node node (NodeType::Map);
    node["articulation_key"]  = rhs.articulationKey;
    node["articulation_name"] = rhs.articulationName;
    node["probe_note"]        = rhs.probeNote;
    node["start_note"]        = rhs.startNote;

    Node pts (NodeType::Sequence);
    for (const auto& p : rhs.points)
        pts.push_back (p);
    node["points"] = pts;

    Node zs (NodeType::Sequence);
    for (const auto& z : rhs.zones)
        zs.push_back (z);
    node["zones"] = zs;

    if (! rhs.attackPoints.empty())
    {
        Node apts (NodeType::Sequence);
        for (const auto& p : rhs.attackPoints)
            apts.push_back (p);
        node["attack_points"] = apts;
    }

    if (! rhs.attackZones.empty())
    {
        Node azs (NodeType::Sequence);
        for (const auto& z : rhs.attackZones)
            azs.push_back (z);
        node["attack_zones"] = azs;
    }

    return node;
}

bool convert<VelocityZoneProfile>::decode (const Node& node, VelocityZoneProfile& rhs)
{
    if (! node.IsMap())
        return false;
    rhs = {};
    if (node["articulation_key"])  rhs.articulationKey  = node["articulation_key"].as<std::string>();
    if (node["articulation_name"]) rhs.articulationName = node["articulation_name"].as<std::string>();
    if (node["probe_note"])        rhs.probeNote        = node["probe_note"].as<int>();
    if (node["start_note"])        rhs.startNote        = node["start_note"].as<int>();
    if (node["points"] && node["points"].IsSequence())
    {
        rhs.points.reserve (node["points"].size());
        for (const auto& item : node["points"])
            rhs.points.push_back (item.as<VelocityZonePoint>());
    }
    if (node["zones"] && node["zones"].IsSequence())
    {
        rhs.zones.reserve (node["zones"].size());
        for (const auto& item : node["zones"])
            rhs.zones.push_back (item.as<VelocityZoneBand>());
    }
    if (node["attack_points"] && node["attack_points"].IsSequence())
    {
        rhs.attackPoints.reserve (node["attack_points"].size());
        for (const auto& item : node["attack_points"])
            rhs.attackPoints.push_back (item.as<VelocityZonePoint>());
    }
    if (node["attack_zones"] && node["attack_zones"].IsSequence())
    {
        rhs.attackZones.reserve (node["attack_zones"].size());
        for (const auto& item : node["attack_zones"])
            rhs.attackZones.push_back (item.as<VelocityZoneBand>());
    }
    return true;
}

}  // namespace YAML
