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
#include "Cc1ZoneProber.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <vector>

#include "../analysis/AnalyzeSession.h"
#include "../io/YamlIO.h"
#include "Features.h"
#include "MidiBuilders.h"
#include "OfflineRenderer.h"
#include "Strategies.h"

namespace vstdelayest::measure
{

namespace
{
namespace cc1_zone_detail
{

constexpr int    kSchemaVersion          = 1;
constexpr int    kPanicSettleMs          = 30;
constexpr int    kCcSettleMs             = 20;
constexpr float  kEarlyStopThresholdDbfs = -70.0f;
constexpr int    kEarlyStopHoldMs        = 80;
constexpr int    kEarlyStopMinTailMs     = 120;
constexpr double kFlushHoldMs            = 40.0;
constexpr double kFlushMaxMs             = 3'000.0;

int msToSamples (int ms, int sampleRate) noexcept
{
    return static_cast<int> (std::llround (static_cast<double> (ms)
                                           * static_cast<double> (sampleRate) / 1000.0));
}

double computeMedian (std::vector<double> vals)
{
    if (vals.empty())
        return 0.0;
    std::sort (vals.begin(), vals.end());
    const std::size_t n = vals.size();
    return (n % 2 == 1) ? vals[n / 2] : 0.5 * (vals[n / 2 - 1] + vals[n / 2]);
}

juce::AudioBuffer<float> sliceMainStereoBus (const juce::AudioBuffer<float>& full,
                                             int startSample,
                                             int numSamples)
{
    const int avail = std::max (0, full.getNumSamples() - startSample);
    const int count = std::min (numSamples, avail);
    const int chs   = std::min (2, full.getNumChannels());
    juce::AudioBuffer<float> out (std::max (1, chs), std::max (1, count));
    out.clear();
    for (int ch = 0; ch < chs; ++ch)
        if (count > 0)
            out.copyFrom (ch, 0, full, ch, startSample, count);
    return out;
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

std::vector<int> pickSpacedPitches (const schemas::Articulation& art,
                                    const std::set<int>&         excluded,
                                    int                          desiredCount,
                                    int                          minCount)
{
    const int lo = std::clamp (std::min (art.range.low, art.range.high), 0, 127);
    const int hi = std::clamp (std::max (art.range.low, art.range.high), 0, 127);
    const int count = std::max (1, desiredCount);

    std::vector<int> out;
    std::set<int> used;
    const int span = hi - lo;
    const int innerLo = (span >= 12) ? (lo + span / 6) : lo;
    const int innerHi = (span >= 12) ? (hi - span / 6) : hi;

    for (int i = 0; i < count; ++i)
    {
        const int raw = (count == 1)
                            ? ((innerLo + innerHi) / 2)
                            : (innerLo + static_cast<int> (std::lround (
                                  static_cast<double> (i) * static_cast<double> (innerHi - innerLo)
                                  / static_cast<double> (count - 1))));
        int chosen = -1;
        for (int off = 0; off <= 6; ++off)
        {
            for (const int cand : { raw + off, raw - off })
            {
                if (cand >= lo && cand <= hi && excluded.count (cand) == 0 && used.count (cand) == 0)
                {
                    chosen = cand;
                    break;
                }
            }
            if (chosen >= 0)
                break;
        }
        if (chosen >= 0)
        {
            used.insert (chosen);
            out.push_back (chosen);
        }
    }

    if (static_cast<int> (out.size()) < minCount)
    {
        for (int n = lo; n <= hi && static_cast<int> (out.size()) < minCount; ++n)
        {
            if (excluded.count (n) == 0 && used.count (n) == 0)
            {
                used.insert (n);
                out.push_back (n);
            }
        }
    }
    return out;
}

}  // namespace cc1_zone_detail
}  // namespace

std::vector<int> representativeCc1ValuesForZones (
    const std::vector<Cc1ZoneBand>& zones,
    std::size_t                     maxZones)
{
    if (zones.empty() || zones.size() > maxZones)
        return {};

    std::vector<int> vals;
    vals.reserve (zones.size());
    for (const auto& z : zones)
    {
        // Avoid CC1=0 (which mutes Niente patches); clamp lower bound to 1.
        const int lo  = std::clamp (z.minCc1, 1, 127);
        const int hi  = std::clamp (z.maxCc1, lo, 127);
        const int mid = std::clamp ((lo + hi) / 2, 1, 127);
        if (vals.empty() || mid > vals.back())
            vals.push_back (mid);
    }
    return vals;
}

void saveCc1ZonesFile (const juce::File&                  file,
                       const std::vector<Cc1ZoneProfile>& profiles)
{
    YAML::Node root;
    root["schema_version"] = cc1_zone_detail::kSchemaVersion;
    YAML::Node list (YAML::NodeType::Sequence);
    for (const auto& p : profiles)
        list.push_back (YAML::Node (p));
    root["profiles"] = list;
    io::YamlIO::saveAtomic (file, root);
}

std::vector<Cc1ZoneProfile> loadCc1ZonesFile (const juce::File& file)
{
    if (! file.existsAsFile())
        return {};
    try
    {
        const auto root = io::YamlIO::load (file);
        if (! root.IsMap() || ! root["profiles"] || ! root["profiles"].IsSequence())
            return {};
        std::vector<Cc1ZoneProfile> out;
        for (const auto& item : root["profiles"])
            out.push_back (item.as<Cc1ZoneProfile>());
        return out;
    }
    catch (...)
    {
        return {};
    }
}

namespace Cc1ZoneProber
{

AdaptiveCc1ModelResult classifyCc1Curve (
    const std::vector<Cc1ZonePoint>& points,
    double                           minStepMs)
{
    std::vector<VelocityZonePoint> vpts;
    vpts.reserve (points.size());
    for (const auto& p : points)
    {
        VelocityZonePoint vp;
        vp.velocity = std::clamp (p.cc1, 1, 127);
        vp.delayMs  = p.delayMs;
        vp.valid    = p.valid;
        vpts.push_back (vp);
    }

    const auto vm = VelocityZoneProber::classifyVelocityCurve (vpts, minStepMs);

    AdaptiveCc1ModelResult res;
    res.kind                = vm.kind;
    res.linearSlopeMsPerCc1 = vm.linearSlopeMsPerVel;
    res.linearInterceptMs   = vm.linearInterceptMs;
    res.flatRmseMs          = vm.flatRmseMs;
    res.linearRmseMs        = vm.linearRmseMs;
    res.step2RmseMs         = vm.step2RmseMs;
    res.step3RmseMs         = vm.step3RmseMs;
    res.flatBic             = vm.flatBic;
    res.linearBic           = vm.linearBic;
    res.step2Bic            = vm.step2Bic;
    res.step3Bic            = vm.step3Bic;
    res.rSquared            = vm.rSquared;

    res.zones.reserve (vm.zones.size());
    for (std::size_t i = 0; i < vm.zones.size(); ++i)
    {
        Cc1ZoneBand b;
        b.minCc1        = (i == 0) ? 0 : vm.zones[i].minVelocity;
        b.maxCc1        = (i + 1 == vm.zones.size()) ? 127 : vm.zones[i].maxVelocity;
        b.medianDelayMs = vm.zones[i].medianDelayMs;
        b.sampleCount   = vm.zones[i].sampleCount;
        res.zones.push_back (b);
    }
    return res;
}

AdaptiveCc1ProbeResult probeAdaptive (
    hosting::HostedPluginManager& manager,
    std::uint32_t                 pluginId,
    const schemas::Articulation&  art,
    const AdaptiveOptions&        opts)
{
    const auto tStart = std::chrono::steady_clock::now();
    AdaptiveCc1ProbeResult out;

    auto isCancelled = [&]() noexcept
    {
        return opts.cancelFlag != nullptr && opts.cancelFlag->load (std::memory_order_relaxed);
    };

    auto* inst = manager.getPluginInstance (pluginId);
    if (inst == nullptr)
    {
        out.gateReason = "Plugin instance unavailable.";
        return out;
    }

    const int sampleRate = std::max (8'000, opts.sampleRate);
    const int blockSize  = std::max (64, opts.blockSize);
    const int fixedVel   = std::clamp (opts.fixedVelocity, 1, 127);

    const bool prefixControlsCc11 = measure::prefixSetsController (art.prefix, 11);
    const bool artDisablesCc11    = art.cc11Override.has_value()
                                    && art.cc11Override->size() == 1
                                    && art.cc11Override->front() < 0;
    const int effectiveCc11 = (prefixControlsCc11 || artDisablesCc11 || opts.fixedCc11 < 0)
                                  ? -1 : std::clamp (opts.fixedCc11, 0, 127);

    auto strategy = makeStrategy (art.type);

    struct SingleHitResult
    {
        bool   valid    { false };
        double delayMs  { 0.0 };
        double peakDbfs { -200.0 };
    };

    auto probeNoteAtCc1 = [&] (int note, int rawCc1, int reps) -> SingleHitResult
    {
        const int cc1 = std::clamp (rawCc1, 0, 127);
        std::vector<double> delays;
        std::vector<double> peaks;
        delays.reserve (static_cast<std::size_t> (reps));
        peaks.reserve (static_cast<std::size_t> (reps));

        int startNote = note;
        if (art.type == schemas::ArticulationType::Legato)
        {
            const int lo = std::clamp (std::min (art.range.low, art.range.high), 0, 127);
            const int hi = std::clamp (std::max (art.range.low, art.range.high), 0, 127);
            if (note - 2 >= lo && opts.excludedNotes.count (note - 2) == 0)
                startNote = note - 2;
            else if (note + 2 <= hi && opts.excludedNotes.count (note + 2) == 0)
                startNote = note + 2;
        }

        for (int r = 0; r < reps; ++r)
        {
            if (isCancelled())
                break;

            Cell cell;
            cell.articulationName = art.name;
            cell.midiNote         = note;
            if (art.type == schemas::ArticulationType::Legato)
                cell.previousNote = startNote;
            cell.velocity         = fixedVel;
            cell.cc1              = cc1;
            cell.cc11             = effectiveCc11;

            StrategyConfig cfg;
            cfg.articulation = art;
            cfg.sampleRate   = sampleRate;
            cfg.pdcSamples   = std::max (0, inst->getLatencySamples());

            const auto strategyOut = strategy->prepare (cell, cfg);
            const bool resetControllers = (cell.cc1 >= 0 && cell.cc11 >= 0);

            juce::MidiBuffer fullMidi;
            appendPanic (fullMidi, 0, resetControllers);
            const int ccStart      = cc1_zone_detail::msToSamples (cc1_zone_detail::kPanicSettleMs, sampleRate);
            appendCellCcs (fullMidi, cell, ccStart);
            const int prefixStart  = ccStart + cc1_zone_detail::msToSamples (cc1_zone_detail::kCcSettleMs, sampleRate);
            const int measureStart = appendPrefix (fullMidi, art, prefixStart, sampleRate);
            for (const auto meta : strategyOut.midi)
                fullMidi.addEvent (meta.getMessage(), measureStart + meta.samplePosition);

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
                                                + cc1_zone_detail::msToSamples (
                                                      cc1_zone_detail::kEarlyStopMinTailMs, sampleRate);
            renderOpts.earlyStopThresholdDbfs = cc1_zone_detail::kEarlyStopThresholdDbfs;
            renderOpts.earlyStopHoldSamples   = cc1_zone_detail::msToSamples (
                                                    cc1_zone_detail::kEarlyStopHoldMs, sampleRate);

            const auto fullAudio = OfflineRenderer::render (manager, pluginId, fullMidi, totalSamples, renderOpts);
            if (fullAudio.getNumSamples() >= totalSamples)
            {
                const int tailCheckSamples = std::min (
                    fullAudio.getNumSamples(),
                    cc1_zone_detail::msToSamples (static_cast<int> (cc1_zone_detail::kFlushHoldMs), sampleRate));
                const int tailCheckStart = std::max (0, fullAudio.getNumSamples() - tailCheckSamples);
                const float tailDbfs = features::linearToDbfs (
                    features::rms (fullAudio, tailCheckStart, tailCheckSamples));
                if (tailDbfs >= cc1_zone_detail::kEarlyStopThresholdDbfs)
                {
                    OfflineRenderer::FlushOptions flushOpts;
                    flushOpts.sampleRate    = static_cast<double> (sampleRate);
                    flushOpts.blockSize     = blockSize;
                    flushOpts.numChannels   = 2;
                    flushOpts.thresholdDbfs = cc1_zone_detail::kEarlyStopThresholdDbfs;
                    flushOpts.holdMs        = cc1_zone_detail::kFlushHoldMs;
                    flushOpts.maxFlushMs    = cc1_zone_detail::kFlushMaxMs;
                    OfflineRenderer::flushTail (manager, pluginId, flushOpts);
                }
            }

            StrategyConfig extractCfg = cfg;
            extractCfg.pdcSamples     = std::max (0, inst->getLatencySamples());
            const int sliceLen        = fullAudio.getNumSamples() - measureStart;
            const auto stereoAudio    = cc1_zone_detail::sliceMainStereoBus (fullAudio, measureStart, sliceLen);
            const auto metrics        = strategy->extract (stereoAudio, strategyOut, extractCfg);
            const auto metricsRead    = cc1_zone_detail::toMetricsRead (metrics);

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
            hr.delayMs  = cc1_zone_detail::computeMedian (delays);
            hr.peakDbfs = cc1_zone_detail::computeMedian (peaks);
        }
        return hr;
    };

    // ── Stage 0: Full-RR-cycle paired per-pitch gate ────────────────────────
    const int rr   = opts.roundRobinCount > 0 ? opts.roundRobinCount : 2;
    const int reps = std::clamp (rr, 1, 5);
    const int numGatePitches = std::clamp (static_cast<int> (std::lround (15.0 / static_cast<double> (reps))), 3, 5);
    const auto gatePitches = cc1_zone_detail::pickSpacedPitches (art, opts.excludedNotes, numGatePitches, 3);

    out.gatePitchesProbed = static_cast<int> (gatePitches.size());
    out.gateRepsPerCc1    = reps;

    static constexpr int kGateCc1[3] = { 20, 64, 110 };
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
        for (int ci = 0; ci < 3; ++ci)
        {
            const auto hr = probeNoteAtCc1 (p, kGateCc1[ci], reps);
            if (! hr.valid || hr.peakDbfs < opts.minPeakDbfs)
            {
                row.ok = false;
                if (hr.valid)
                {
                    rowMinPeak = (ci == 0) ? hr.peakDbfs : std::min (rowMinPeak, hr.peakDbfs);
                    globalMinPeak = haveAnyPeak ? std::min (globalMinPeak, hr.peakDbfs) : hr.peakDbfs;
                    haveAnyPeak = true;
                }
                break;
            }
            row.d[ci] = hr.delayMs;
            rowMinPeak = (ci == 0) ? hr.peakDbfs : std::min (rowMinPeak, hr.peakDbfs);
            globalMinPeak = haveAnyPeak ? std::min (globalMinPeak, hr.peakDbfs) : hr.peakDbfs;
            haveAnyPeak = true;
        }
        row.minPeakDbfs = rowMinPeak;
        if (row.ok)
            validRows.push_back (row);
    }

    out.gateMinPeakDbfs = haveAnyPeak ? globalMinPeak : -200.0;

    if (validRows.size() < 2)
    {
        out.gatePassed = false;
        out.gateReason = "Too few loud/valid pitches (" + std::to_string (validRows.size())
                         + " >= " + std::to_string (static_cast<int> (opts.minPeakDbfs)) + " dBFS).";
    }
    else
    {
        static constexpr std::pair<int, int> kPairs[3] = { { 0, 2 }, { 0, 1 }, { 1, 2 } };
        double bestAbsMed  = -1.0;
        double bestMed     = 0.0;
        double bestCons    = 0.0;
        int    bestStrong  = 0;
        bool   bestOpposed = false;

        for (const auto [a, b] : kPairs)
        {
            std::vector<double> deltas;
            deltas.reserve (validRows.size());
            for (const auto& r : validRows)
                deltas.push_back (r.d[b] - r.d[a]);
            const double med  = cc1_zone_detail::computeMedian (deltas);
            const double sign = (med >= 0.0) ? 1.0 : -1.0;
            int agree = 0, strong = 0;
            bool opposed = false;
            for (const double del : deltas)
            {
                if (del * sign > 0.0)
                    ++agree;
                if (del * sign >= 8.0)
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
            out.gateReason = "Passed paired-pitch CC1 gate.";
        }
        else if (! spreadOk)
        {
            out.gatePassed = false;
            out.gateReason = "Paired CC1 median shift below threshold.";
        }
        else
        {
            out.gatePassed = false;
            out.gateReason = "Inconsistent CC1 shift direction across pitches (likely RR/note jitter).";
        }
    }

    if (! out.gatePassed && ! opts.forceFullSweep)
    {
        out.elapsedSec = std::chrono::duration<double> (std::chrono::steady_clock::now() - tStart).count();
        return out;
    }

    // ── Stage 1: Multi-pitch coarse 11-point CC1 sweep ──────────────────────
    const int desiredSweepPitches = (rr <= 1) ? 3 : (rr <= 2 ? 2 : 1);
    std::vector<int> sweepPitches;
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
        sweepPitches = cc1_zone_detail::pickSpacedPitches (art, opts.excludedNotes, desiredSweepPitches, 3);
    }
    out.sweepPitches = sweepPitches;

    static const std::vector<int> kCoarseCc1 = { 1, 12, 24, 36, 48, 60, 72, 84, 96, 110, 127 };
    const std::size_t P = sweepPitches.size();
    const std::size_t C = kCoarseCc1.size();

    std::vector<std::vector<SingleHitResult>> grid (P, std::vector<SingleHitResult> (C));
    std::vector<double> pitchMedians (P, 0.0);
    std::vector<double> allValidDelays;

    for (std::size_t pi = 0; pi < P; ++pi)
    {
        std::vector<double> pVals;
        for (std::size_t ci = 0; ci < C; ++ci)
        {
            if (isCancelled())
                break;
            grid[pi][ci] = probeNoteAtCc1 (sweepPitches[pi], kCoarseCc1[ci], reps);
            if (grid[pi][ci].valid && grid[pi][ci].peakDbfs >= opts.minPeakDbfs)
            {
                pVals.push_back (grid[pi][ci].delayMs);
                allValidDelays.push_back (grid[pi][ci].delayMs);
            }
        }
        if (! pVals.empty())
            pitchMedians[pi] = cc1_zone_detail::computeMedian (pVals);
    }

    const double grandMed = allValidDelays.empty() ? 0.0 : cc1_zone_detail::computeMedian (allValidDelays);

    out.sweepPoints.reserve (C);
    for (std::size_t ci = 0; ci < C; ++ci)
    {
        std::vector<double> aligned;
        for (std::size_t pi = 0; pi < P; ++pi)
        {
            if (grid[pi][ci].valid && grid[pi][ci].peakDbfs >= opts.minPeakDbfs)
                aligned.push_back (grid[pi][ci].delayMs - pitchMedians[pi] + grandMed);
        }
        Cc1ZonePoint pt;
        pt.cc1 = kCoarseCc1[ci];
        if (! aligned.empty())
        {
            pt.delayMs = cc1_zone_detail::computeMedian (aligned);
            pt.valid   = true;
        }
        out.sweepPoints.push_back (pt);
    }

    // ── Stage 2: Model Selection (Flat vs LinearRamp vs 2/3-Zone Steps) ─────
    out.model = classifyCc1Curve (out.sweepPoints, opts.minStepMs);

    // ── Stage 3: Binary-search boundary refinement if Zones won ─────────────
    if (opts.refineBoundaries && out.model.kind == Cc1ModelKind::Zones
        && out.model.zones.size() >= 2 && ! isCancelled())
    {
        auto probeAlignedCc1 = [&] (int rawCc1) -> Cc1ZonePoint
        {
            std::vector<double> aligned;
            for (std::size_t pi = 0; pi < P; ++pi)
            {
                const auto hr = probeNoteAtCc1 (sweepPitches[pi], rawCc1, reps);
                if (hr.valid && hr.peakDbfs >= opts.minPeakDbfs)
                    aligned.push_back (hr.delayMs - pitchMedians[pi] + grandMed);
            }
            Cc1ZonePoint pt;
            pt.cc1 = std::clamp (rawCc1, 0, 127);
            if (! aligned.empty())
            {
                pt.delayMs = cc1_zone_detail::computeMedian (aligned);
                pt.valid   = true;
            }
            return pt;
        };

        for (std::size_t zi = 0; zi + 1 < out.model.zones.size(); ++zi)
        {
            const double leftLevel  = out.model.zones[zi].medianDelayMs;
            const double rightLevel = out.model.zones[zi + 1].medianDelayMs;

            int loC = 0, hiC = 127;
            for (const auto& pt : out.sweepPoints)
            {
                if (! pt.valid) continue;
                if (pt.cc1 <= out.model.zones[zi].maxCc1)
                    loC = std::max (loC, pt.cc1);
                else if (hiC == 127)
                    hiC = pt.cc1;
            }

            for (int iter = 0; iter < 4 && (hiC - loC) > 1 && ! isCancelled(); ++iter)
            {
                const int midC = (loC + hiC) / 2;
                const auto pt  = probeAlignedCc1 (midC);
                out.sweepPoints.push_back (pt);
                if (! pt.valid)
                    break;

                const bool belongsLeft = (std::abs (pt.delayMs - leftLevel)
                                          <= std::abs (pt.delayMs - rightLevel));
                if (belongsLeft)
                    loC = midC;
                else
                    hiC = midC;
            }

            out.model.zones[zi].maxCc1     = loC;
            out.model.zones[zi + 1].minCc1 = std::min (127, loC + 1);
        }

        std::sort (out.sweepPoints.begin(), out.sweepPoints.end(),
                   [] (const Cc1ZonePoint& a, const Cc1ZonePoint& b) { return a.cc1 < b.cc1; });
    }

    out.elapsedSec = std::chrono::duration<double> (std::chrono::steady_clock::now() - tStart).count();
    return out;
}

}  // namespace Cc1ZoneProber

}  // namespace vstdelayest::measure

namespace YAML
{

Node convert<vstdelayest::measure::Cc1ZonePoint>::encode (
    const vstdelayest::measure::Cc1ZonePoint& rhs)
{
    Node n (NodeType::Map);
    n.SetStyle (EmitterStyle::Flow);
    n["cc1"]      = rhs.cc1;
    n["delay_ms"] = rhs.delayMs;
    n["valid"]    = rhs.valid;
    return n;
}

bool convert<vstdelayest::measure::Cc1ZonePoint>::decode (
    const Node& node, vstdelayest::measure::Cc1ZonePoint& rhs)
{
    if (! node.IsMap())
        return false;
    rhs.cc1     = node["cc1"] ? node["cc1"].as<int>() : 0;
    rhs.delayMs = node["delay_ms"] ? node["delay_ms"].as<double>() : 0.0;
    rhs.valid   = node["valid"] ? node["valid"].as<bool>() : false;
    return true;
}

Node convert<vstdelayest::measure::Cc1ZoneBand>::encode (
    const vstdelayest::measure::Cc1ZoneBand& rhs)
{
    Node n (NodeType::Map);
    n.SetStyle (EmitterStyle::Flow);
    n["min_cc1"]         = rhs.minCc1;
    n["max_cc1"]         = rhs.maxCc1;
    n["median_delay_ms"] = rhs.medianDelayMs;
    n["sample_count"]    = rhs.sampleCount;
    return n;
}

bool convert<vstdelayest::measure::Cc1ZoneBand>::decode (
    const Node& node, vstdelayest::measure::Cc1ZoneBand& rhs)
{
    if (! node.IsMap())
        return false;
    rhs.minCc1        = node["min_cc1"] ? node["min_cc1"].as<int>() : 0;
    rhs.maxCc1        = node["max_cc1"] ? node["max_cc1"].as<int>() : 127;
    rhs.medianDelayMs = node["median_delay_ms"] ? node["median_delay_ms"].as<double>() : 0.0;
    rhs.sampleCount   = node["sample_count"] ? node["sample_count"].as<int>() : 0;
    return true;
}

Node convert<vstdelayest::measure::Cc1ZoneProfile>::encode (
    const vstdelayest::measure::Cc1ZoneProfile& rhs)
{
    Node n (NodeType::Map);
    n["articulation_key"]  = rhs.articulationKey;
    n["articulation_name"] = rhs.articulationName;
    n["probe_note"]        = rhs.probeNote;
    n["start_note"]        = rhs.startNote;
    Node pts (NodeType::Sequence);
    for (const auto& p : rhs.points)
        pts.push_back (Node (p));
    n["points"] = pts;
    Node zs (NodeType::Sequence);
    for (const auto& z : rhs.zones)
        zs.push_back (Node (z));
    n["zones"] = zs;
    return n;
}

bool convert<vstdelayest::measure::Cc1ZoneProfile>::decode (
    const Node& node, vstdelayest::measure::Cc1ZoneProfile& rhs)
{
    if (! node.IsMap())
        return false;
    rhs.articulationKey  = node["articulation_key"] ? node["articulation_key"].as<std::string>() : "";
    rhs.articulationName = node["articulation_name"] ? node["articulation_name"].as<std::string>() : "";
    rhs.probeNote        = node["probe_note"] ? node["probe_note"].as<int>() : 60;
    rhs.startNote        = node["start_note"] ? node["start_note"].as<int>() : 58;
    rhs.points.clear();
    if (node["points"] && node["points"].IsSequence())
        for (const auto& p : node["points"])
            rhs.points.push_back (p.as<vstdelayest::measure::Cc1ZonePoint>());
    rhs.zones.clear();
    if (node["zones"] && node["zones"].IsSequence())
        for (const auto& z : node["zones"])
            rhs.zones.push_back (z.as<vstdelayest::measure::Cc1ZoneBand>());
    return true;
}

}  // namespace YAML
