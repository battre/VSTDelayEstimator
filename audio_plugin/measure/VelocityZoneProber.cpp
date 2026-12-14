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

#include <algorithm>
#include <cmath>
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
        std::vector<int>    velocities;
        std::vector<double> delays;
    };

    std::vector<Cluster> clusters;
    for (const auto& p : valid)
    {
        if (clusters.empty())
        {
            clusters.push_back (Cluster { { p.velocity }, { p.delayMs } });
            continue;
        }

        auto& cur = clusters.back();
        const double prevDelay   = cur.delays.back();
        const double runningMed  = velocity_zone_detail::computeMedian (cur.delays);
        const bool   stepFromPrev = std::abs (p.delayMs - prevDelay) >= threshold;
        const bool   stepFromMed  = std::abs (p.delayMs - runningMed) >= threshold;

        if (stepFromPrev || stepFromMed)
        {
            clusters.push_back (Cluster { { p.velocity }, { p.delayMs } });
        }
        else
        {
            cur.velocities.push_back (p.velocity);
            cur.delays.push_back (p.delayMs);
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
            if (runs.empty())
            {
                runs.push_back (Cluster { { v }, { d } });
                runMin = runMax = d;
                continue;
            }

            const double candMin = std::min (runMin, d);
            const double candMax = std::max (runMax, d);
            if (candMax - candMin <= kMaxPlateauSpreadMs)
            {
                runs.back().velocities.push_back (v);
                runs.back().delays.push_back (d);
                runMin = candMin;
                runMax = candMax;
            }
            else
            {
                runs.push_back (Cluster { { v }, { d } });
                runMin = runMax = d;
            }
        }

        if (runs.size() < 2)
        {
            refined.push_back (std::move (c));
            continue;
        }

        // Only split at boundaries where BOTH adjacent runs are multi-point
        // plateaus (size >= 2) AND both the direct boundary jump and the
        // run-to-run median shift are >= plateauStepThreshold.
        std::vector<Cluster> subClusters;
        subClusters.push_back (runs[0]);
        for (std::size_t r = 1; r < runs.size(); ++r)
        {
            const auto&       prevRun      = runs[r - 1];
            const auto&       curRun       = runs[r];
            const double      prevRunMed   = velocity_zone_detail::computeMedian (prevRun.delays);
            const double      curRunMed    = velocity_zone_detail::computeMedian (curRun.delays);
            const double      boundaryStep = std::abs (curRun.delays.front() - prevRun.delays.back());

            if (prevRun.delays.size() >= 2 && curRun.delays.size() >= 2
                && boundaryStep >= plateauStepThreshold
                && std::abs (curRunMed - prevRunMed) >= plateauStepThreshold)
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

    const auto [startNote, probeNote] = velocity_zone_detail::pickProbeNotes (art, opts.excludedNotes);
    profile.startNote = startNote;
    profile.probeNote = probeNote;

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
        velocities = { 10, 20, 30, 45, 60, 65, 75, 85, 95, 101, 115, 127 };

    profile.points.reserve (velocities.size());

    const int repsPerVel = std::clamp (opts.repetitionsPerVelocity, 1, 5);

    auto probeSingleVelocity = [&] (int rawVel) -> VelocityZonePoint
    {
        const int vel = std::clamp (rawVel, 1, 127);
        std::vector<double> repDelays;
        repDelays.reserve (static_cast<std::size_t> (repsPerVel));

        for (int rep = 0; rep < repsPerVel; ++rep)
        {
            if (isCancelled())
                break;

            Cell cell;
            cell.articulationName = art.name;
            cell.midiNote         = probeNote;
            cell.velocity         = vel;
            cell.cc1              = effectiveCc1;
            cell.cc11             = effectiveCc11;
            if (art.type == schemas::ArticulationType::Legato)
            {
                cell.previousNote = startNote;
                cell.direction    = (probeNote >= startNote)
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
            const auto metricsRead = velocity_zone_detail::toMetricsRead (metrics);

            if (! analysis::isSilentCell (metricsRead))
            {
                if (const auto delayMs = analysis::pickPrimaryMetric (art, metricsRead);
                    delayMs.has_value() && std::isfinite (*delayMs))
                {
                    repDelays.push_back (*delayMs);
                }
            }
        }

        VelocityZonePoint pt;
        pt.velocity = vel;
        if (! repDelays.empty())
        {
            pt.delayMs = velocity_zone_detail::computeMedian (repDelays);
            pt.valid   = true;
        }
        return pt;
    };

    for (const int rawVel : velocities)
    {
        if (isCancelled())
            break;

        profile.points.push_back (probeSingleVelocity (rawVel));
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
    return profile;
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
    return true;
}

}  // namespace YAML
