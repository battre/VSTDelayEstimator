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
#include "DynamicsProber.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "MidiBuilders.h"
#include "OfflineRenderer.h"

namespace vstdelayest::measure::DynamicsProber
{

namespace
{
namespace dynamics_prober_detail
{

struct RenderFeatures
{
    bool   audible    { false };
    double rmsDbfs    { -200.0 };
    double brightness { 0.0 };  ///< high-frequency ratio: RMS(diff) / RMS(signal), gain-invariant
    double onsetMs    { 0.0 };  ///< time from anchor to 50% of peak envelope (ms)
};

RenderFeatures extractFeatures (const juce::AudioBuffer<float>& buf,
                                int startSample,
                                int endSample,
                                int numChannels,
                                int sampleRate)
{
    RenderFeatures f;
    const int s0 = std::clamp (startSample, 0, buf.getNumSamples());
    const int s1 = std::clamp (endSample, s0, buf.getNumSamples());
    const int n  = s1 - s0;
    const int chCount = std::min (numChannels, buf.getNumChannels());
    if (n <= 1 || chCount <= 0)
        return f;

    double sumSq     = 0.0;
    double sumDiffSq = 0.0;
    float  peak      = 0.0f;

    for (int ch = 0; ch < chCount; ++ch)
    {
        const auto* ptr = buf.getReadPointer (ch);
        float prev = ptr[s0];
        for (int i = s0; i < s1; ++i)
        {
            const float x = ptr[i];
            peak   = std::max (peak, std::abs (x));
            sumSq += static_cast<double> (x) * static_cast<double> (x);
            if (i > s0)
            {
                const float d = x - prev;
                sumDiffSq += static_cast<double> (d) * static_cast<double> (d);
            }
            prev = x;
        }
    }

    if (peak <= 1.0e-5f)  // < -100 dBFS -> silent
        return f;

    f.audible = true;
    const double meanSq = sumSq / static_cast<double> (n * chCount);
    const double rms    = std::sqrt (std::max (meanSq, 1.0e-20));
    f.rmsDbfs = 20.0 * std::log10 (rms);

    const double meanDiffSq = sumDiffSq / static_cast<double> ((n - 1) * chCount);
    f.brightness = std::sqrt (std::max (meanDiffSq, 0.0)) / std::max (rms, 1.0e-10);

    // 5 ms RMS envelope for onset time to 50% of peak envelope
    const int winSamples = std::max (1, (5 * sampleRate) / 1000);
    const int hopSamples = std::max (1, winSamples / 2);
    std::vector<double> env;
    double maxEnv = 0.0;
    for (int pos = s0; pos + winSamples <= s1; pos += hopSamples)
    {
        double wSq = 0.0;
        for (int ch = 0; ch < chCount; ++ch)
        {
            const auto* ptr = buf.getReadPointer (ch);
            for (int i = pos; i < pos + winSamples; ++i)
                wSq += static_cast<double> (ptr[i]) * static_cast<double> (ptr[i]);
        }
        const double e = std::sqrt (wSq / static_cast<double> (winSamples * chCount));
        maxEnv = std::max (maxEnv, e);
        env.push_back (e);
    }

    if (maxEnv > 1.0e-6)
    {
        const double thresh = 0.5 * maxEnv;
        for (std::size_t idx = 0; idx < env.size(); ++idx)
        {
            if (env[idx] >= thresh)
            {
                const double sampleOffset = static_cast<double> (idx) * static_cast<double> (hopSamples);
                f.onsetMs = (sampleOffset * 1000.0) / static_cast<double> (sampleRate);
                break;
            }
        }
    }

    return f;
}

double meanOf (const std::vector<double>& v) noexcept
{
    if (v.empty())
        return 0.0;
    return std::accumulate (v.begin(), v.end(), 0.0) / static_cast<double> (v.size());
}

double sampleSd (const std::vector<double>& v, double m) noexcept
{
    if (v.size() < 2)
        return 0.0;
    double sq = 0.0;
    for (const double x : v)
    {
        const double d = x - m;
        sq += d * d;
    }
    return std::sqrt (sq / static_cast<double> (v.size() - 1));
}

bool differsBeyondNoise (const std::vector<double>& lowVals,
                         const std::vector<double>& highVals,
                         double minEffectAbs) noexcept
{
    if (lowVals.empty() || highVals.empty())
        return true;  // conservative: missing data -> keep all

    const double mLow  = meanOf (lowVals);
    const double mHigh = meanOf (highVals);
    const double diff  = std::abs (mHigh - mLow);

    const double sdLow  = sampleSd (lowVals,  mLow);
    const double sdHigh = sampleSd (highVals, mHigh);
    const double pooledSd = std::sqrt (0.5 * (sdLow * sdLow + sdHigh * sdHigh));

    // Must exceed both a practical perceptual floor AND 2.5x pooled RR SD.
    const double threshold = std::max (minEffectAbs, 2.5 * pooledSd);
    return diff > threshold;
}

std::vector<int> pickProbeNotes (const schemas::PlayableRange& range,
                                 const std::set<int>& excluded)
{
    const int lo = std::clamp (std::min (range.low, range.high), 0, 127);
    const int hi = std::clamp (std::max (range.low, range.high), 0, 127);

    std::vector<int> candidates;
    if (lo == hi)
    {
        candidates = { lo };
    }
    else
    {
        const int span = hi - lo;
        candidates = {
            lo + span / 4,
            lo + span / 2,
            lo + (span * 3) / 4
        };
    }

    std::vector<int> notes;
    for (int n : candidates)
    {
        // Nudge away from excluded keyswitch notes if needed
        if (excluded.count (n) > 0)
        {
            for (int off = 1; off <= 6; ++off)
            {
                if (n + off <= hi && excluded.count (n + off) == 0) { n += off; break; }
                if (n - off >= lo && excluded.count (n - off) == 0) { n -= off; break; }
            }
        }
        if (excluded.count (n) == 0
            && std::find (notes.begin(), notes.end(), n) == notes.end())
        {
            notes.push_back (n);
        }
    }
    return notes;
}

}  // namespace dynamics_prober_detail
}  // namespace

Result probe (hosting::HostedPluginManager& manager,
              std::uint32_t                  pluginId,
              const schemas::Articulation&   art,
              const Options&                 opts)
{
    Result result;

    auto* inst = manager.getPluginInstance (pluginId);
    if (inst == nullptr)
        return result;

    const int sampleRate  = std::max (8'000, opts.sampleRate);
    const int blockSize   = std::max (32, opts.blockSize);
    const int numChannels = std::min (2, std::max (1, inst->getTotalNumOutputChannels()));
    const int hitsPerExtreme = std::clamp (opts.roundRobinCount > 0 ? opts.roundRobinCount : 4, 3, 6);

    const auto probeNotes = dynamics_prober_detail::pickProbeNotes (art.range, opts.excludedNotes);
    if (probeNotes.empty())
        return result;

    auto isCancelled = [&] () -> bool
    {
        if (opts.cancelFlag != nullptr && opts.cancelFlag->load (std::memory_order_acquire))
        {
            result.cancelled = true;
            return true;
        }
        return false;
    };

    const bool prefixControlsCc1  = measure::prefixSetsController (art.prefix, 1);
    const bool prefixControlsCc11 = measure::prefixSetsController (art.prefix, 11);

    const int defaultMaxVel = opts.velocities.empty()
                                  ? 110
                                  : *std::max_element (opts.velocities.begin(), opts.velocities.end());
    int defaultMaxCc1 = -1;
    if (! prefixControlsCc1)
    {
        for (const int c : opts.cc1Values)
            if (c >= 0)
                defaultMaxCc1 = std::max (defaultMaxCc1, c);
        if (opts.cc1Values.empty())
            defaultMaxCc1 = 110;
    }

    const int tailCheckSamples = std::max (1, (20 * sampleRate) / 1000);

    auto renderOnce = [&] (int midiNote, int vel, int cc1, bool asLegatoSlur)
        -> dynamics_prober_detail::RenderFeatures
    {
        if (isCancelled())
            return {};

        const int clampedVel  = std::clamp (vel, 1, 127);
        const int effectiveCc1  = prefixControlsCc1  ? -1 : (cc1 < 0 ? -1 : std::clamp (cc1, 0, 127));
        const int effectiveCc11 = prefixControlsCc11 ? -1 : (opts.fixedCc11 < 0 ? -1 : std::clamp (opts.fixedCc11, 0, 127));

        juce::MidiBuffer midi;
        measure::appendPanic (midi, 0, /*resetControllers*/ effectiveCc1 >= 0 && effectiveCc11 >= 0);
        if (effectiveCc1 >= 0)
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 1,  effectiveCc1),  0);
        if (effectiveCc11 >= 0)
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 11, effectiveCc11), 0);

        int cursor = measure::appendPrefix (midi, art, 0, sampleRate);
        const int pdc = std::max (0, inst->getLatencySamples());
        int analysisStart = cursor + pdc;
        int totalSamples  = 0;

        if (asLegatoSlur)
        {
            const int hi = std::max (art.range.low, art.range.high);
            const int lo = std::min (art.range.low, art.range.high);
            int partner  = (midiNote + 2 <= hi) ? (midiNote + 2) : std::max (lo, midiNote - 2);
            if (partner == midiNote)
                partner = std::clamp (midiNote + 2, 0, 127);

            const int firstHold  = std::max (1, (opts.legatoFirstHoldMs  * sampleRate) / 1000);
            const int secondHold = std::max (1, (opts.legatoSecondHoldMs * sampleRate) / 1000);
            const int overlapMs  = std::min (250, std::max (50, opts.legatoSecondHoldMs / 2));
            const int overlap    = std::max (1, (overlapMs * sampleRate) / 1000);
            const int tail       = std::max (1, (opts.probeTailMs * sampleRate) / 1000);

            const int note1On  = cursor;
            const int note2On  = note1On + firstHold;
            const int note1Off = note2On + overlap;
            const int note2Off = note2On + secondHold;

            midi.addEvent (juce::MidiMessage::noteOn  (1, midiNote, static_cast<juce::uint8> (clampedVel)), note1On);
            midi.addEvent (juce::MidiMessage::noteOn  (1, partner,  static_cast<juce::uint8> (clampedVel)), note2On);
            midi.addEvent (juce::MidiMessage::noteOff (1, midiNote), note1Off);
            midi.addEvent (juce::MidiMessage::noteOff (1, partner),  note2Off);

            // Inspect Note 2 transition window
            analysisStart = note2On + pdc;
            totalSamples  = note2Off + tail + pdc;
        }
        else
        {
            const int hold = std::max (1, (opts.probeHoldMs * sampleRate) / 1000);
            const int tail = std::max (1, (opts.probeTailMs * sampleRate) / 1000);

            const int noteOn  = cursor;
            const int noteOff = noteOn + hold;
            midi.addEvent (juce::MidiMessage::noteOn  (1, midiNote, static_cast<juce::uint8> (clampedVel)), noteOn);
            midi.addEvent (juce::MidiMessage::noteOff (1, midiNote), noteOff);
            if (art.type == schemas::ArticulationType::Trill)
            {
                const int hi = std::max (art.range.low, art.range.high);
                const int lo = std::min (art.range.low, art.range.high);
                int partner  = (midiNote + 2 <= hi) ? (midiNote + 2) : std::max (lo, midiNote - 2);
                if (partner == midiNote)
                    partner = std::clamp (midiNote + 2, 0, 127);
                const int note2On = noteOn + std::max (1, (15 * sampleRate) / 1000);
                midi.addEvent (juce::MidiMessage::noteOn  (1, partner, static_cast<juce::uint8> (clampedVel)), note2On);
                midi.addEvent (juce::MidiMessage::noteOff (1, partner), noteOff);
            }

            analysisStart = noteOn + pdc;
            totalSamples  = noteOff + tail + pdc;
        }

        OfflineRenderer::Options renderOpts;
        renderOpts.sampleRate  = static_cast<double> (sampleRate);
        renderOpts.blockSize   = blockSize;
        renderOpts.numChannels = numChannels;

        const auto buf = OfflineRenderer::render (manager, pluginId, midi, totalSamples, renderOpts);
        ++result.probesRun;

        const auto feat = dynamics_prober_detail::extractFeatures (
            buf, analysisStart, totalSamples, numChannels, sampleRate);

        // Briefly flush loud tail so reverb doesn't bleed into the next hit
        const auto tailCheck = dynamics_prober_detail::extractFeatures (
            buf,
            std::max (0, buf.getNumSamples() - tailCheckSamples),
            buf.getNumSamples(),
            numChannels,
            sampleRate);
        if (tailCheck.audible && tailCheck.rmsDbfs > -55.0)
        {
            OfflineRenderer::FlushOptions flushOpts;
            flushOpts.sampleRate    = static_cast<double> (sampleRate);
            flushOpts.blockSize     = blockSize;
            flushOpts.numChannels   = numChannels;
            flushOpts.thresholdDbfs = -65.0f;
            flushOpts.holdMs        = 20.0;
            flushOpts.maxFlushMs    = 350.0;
            OfflineRenderer::flushTail (manager, pluginId, flushOpts);
        }

        return feat;
    };

    auto probeAxis = [&] (int minVal, int maxVal, bool isVelocity, bool asLegatoSlur) -> bool
    {
        if (minVal == maxVal)
            return false;

        int audibleNotesTested = 0;

        for (const int note : probeNotes)
        {
            if (isCancelled())
                return true;  // conservative

            std::vector<double> lowDb, highDb;
            std::vector<double> lowBright, highBright;
            std::vector<double> lowOnset, highOnset;

            for (int h = 0; h < hitsPerExtreme; ++h)
            {
                const int vLow  = isVelocity ? minVal : defaultMaxVel;
                const int cLow  = isVelocity ? defaultMaxCc1 : minVal;
                const auto fLow = renderOnce (note, vLow, cLow, asLegatoSlur);
                if (isCancelled())
                    return true;
                if (fLow.audible)
                {
                    lowDb.push_back (fLow.rmsDbfs);
                    lowBright.push_back (fLow.brightness);
                    lowOnset.push_back (fLow.onsetMs);
                }

                const int vHigh  = isVelocity ? maxVal : defaultMaxVel;
                const int cHigh  = isVelocity ? defaultMaxCc1 : maxVal;
                const auto fHigh = renderOnce (note, vHigh, cHigh, asLegatoSlur);
                if (isCancelled())
                    return true;
                if (fHigh.audible)
                {
                    highDb.push_back (fHigh.rmsDbfs);
                    highBright.push_back (fHigh.brightness);
                    highOnset.push_back (fHigh.onsetMs);
                }
            }

            // If one extreme was audible and the other was completely silent,
            // the axis definitely controls the patch!
            if (lowDb.empty() != highDb.empty())
                return true;
            if (lowDb.empty() && highDb.empty())
                continue;

            ++audibleNotesTested;

            if (dynamics_prober_detail::differsBeyondNoise (lowDb,     highDb,     1.5)
                || dynamics_prober_detail::differsBeyondNoise (lowBright, highBright, 0.06)
                || dynamics_prober_detail::differsBeyondNoise (lowOnset,  highOnset,  10.0))
            {
                return true;
            }
        }

        // Conservative: if none of the notes produced audible sound, don't prune.
        if (audibleNotesTested == 0)
            return true;

        return false;
    };

    // 1. Velocity sensitivity
    if (opts.probeVelocity && opts.velocities.size() > 1)
    {
        const auto [minIt, maxIt] = std::minmax_element (opts.velocities.begin(), opts.velocities.end());
        result.velocityProbed = true;
        const bool isLegato   = (art.type == schemas::ArticulationType::Legato);
        result.velocitySensitive = probeAxis (*minIt, *maxIt, /*isVelocity*/ true, /*asLegatoSlur*/ isLegato);
    }

    if (isCancelled())
        return result;

    // 2. CC1 sensitivity (never sweep CC1 if the articulation's prefix sets CC1
    //    or if CC1 is disabled via -1)
    if (opts.probeCc1 && ! prefixControlsCc1)
    {
        std::vector<int> activeCc1s;
        for (const int c : opts.cc1Values)
            if (c >= 0)
                activeCc1s.push_back (c);
        if (activeCc1s.size() > 1)
        {
            const auto [minIt, maxIt] = std::minmax_element (activeCc1s.begin(), activeCc1s.end());
            result.cc1Probed    = true;
            result.cc1Sensitive = probeAxis (*minIt, *maxIt, /*isVelocity*/ false, /*asLegatoSlur*/ false);
        }
    }

    return result;
}

}  // namespace vstdelayest::measure::DynamicsProber
