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
#include "RangeProber.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../io/AudioIO.h"
#include "LegatoOnsetDetector.h"
#include "MidiBuilders.h"
#include "OfflineRenderer.h"

namespace vstdelayest::measure::RangeProber
{

namespace
{
namespace range_prober_detail
{

float computePeakDbfs (const juce::AudioBuffer<float>& buf,
                       int                             startSample,
                       int                             endSample,
                       int                             numChannels)
{
    const int clampedStart = std::clamp (startSample, 0, buf.getNumSamples());
    const int clampedEnd   = std::clamp (endSample, clampedStart, buf.getNumSamples());
    const int n            = clampedEnd - clampedStart;
    const int chCount      = std::min (numChannels, buf.getNumChannels());
    if (n <= 0 || chCount <= 0)
        return -200.0f;

    float peak = 0.0f;
    for (int ch = 0; ch < chCount; ++ch)
    {
        const auto* ptr = buf.getReadPointer (ch);
        for (int i = clampedStart; i < clampedEnd; ++i)
            peak = std::max (peak, std::abs (ptr[i]));
    }
    if (peak <= 1.0e-10f)
        return -200.0f;
    return 20.0f * std::log10 (peak);
}

int chooseStepForSpan (int span) noexcept
{
    if (span <= 24) return 4;
    if (span <= 42) return 6;
    return 7;
}

}  // namespace range_prober_detail
}  // namespace

int refineLowBoundary (const std::vector<int>&          candidates,
                       const std::function<bool (int)>& isAudible)
{
    if (candidates.empty())
        return -1;
    const int n = static_cast<int> (candidates.size());
    if (n <= kLinearRefineMaxCandidates)
    {
        // Linear scan from the bottom: robust against sparse key mappings
        // where a binary search could land on an unmapped key and collapse
        // the range onto the seed.
        for (int i = 0; i < n - 1; ++i)
            if (isAudible (candidates[static_cast<std::size_t> (i)]))
                return candidates[static_cast<std::size_t> (i)];
        return candidates.back();
    }
    int lo = 0;
    int hi = n - 1;
    while (lo < hi)
    {
        const int mid = lo + (hi - lo) / 2;
        if (isAudible (candidates[static_cast<std::size_t> (mid)]))
            hi = mid;
        else
            lo = mid + 1;
    }
    return candidates[static_cast<std::size_t> (hi)];
}

int refineHighBoundary (const std::vector<int>&          candidates,
                        const std::function<bool (int)>& isAudible)
{
    if (candidates.empty())
        return -1;
    const int n = static_cast<int> (candidates.size());
    if (n <= kLinearRefineMaxCandidates)
    {
        for (int i = n - 1; i > 0; --i)
            if (isAudible (candidates[static_cast<std::size_t> (i)]))
                return candidates[static_cast<std::size_t> (i)];
        return candidates.front();
    }
    int lo = 0;
    int hi = n - 1;
    while (lo < hi)
    {
        const int mid = lo + (hi - lo + 1) / 2;
        if (isAudible (candidates[static_cast<std::size_t> (mid)]))
            lo = mid;
        else
            hi = mid - 1;
    }
    return candidates[static_cast<std::size_t> (lo)];
}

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
    const int velocity    = std::clamp (opts.velocity, 1, 127);
    const int holdSamples = std::max (1, (opts.probeHoldMs * sampleRate) / 1000);
    const int tailSamples = std::max (1, (opts.probeTailMs * sampleRate) / 1000);
    const int tailCheckSamples = std::max (1, (20 * sampleRate) / 1000);

    auto isCancelled = [&] () -> bool
    {
        if (opts.cancelFlag != nullptr && opts.cancelFlag->load (std::memory_order_acquire))
        {
            result.cancelled = true;
            return true;
        }
        return false;
    };

    // Flush any lingering reverb / release tail from earlier probes or
    // articulations before starting the coarse scan so note 24 cannot trip
    // on a decaying tail.
    {
        OfflineRenderer::FlushOptions initFlush;
        initFlush.sampleRate    = static_cast<double> (sampleRate);
        initFlush.blockSize     = blockSize;
        initFlush.numChannels   = numChannels;
        initFlush.thresholdDbfs = std::min (opts.silenceThresholdDbfs - 5.0f, -65.0f);
        initFlush.holdMs        = 30.0;
        initFlush.maxFlushMs    = 3000.0;
        OfflineRenderer::flushTail (manager, pluginId, initFlush);
    }

    std::map<int, bool> cache;
    std::map<int, int>  octaveVotes;
    int                 totalOctaveVotes = 0;

    auto isNoteAudible = [&] (int midiNote) -> bool
    {
        if (isCancelled())
            return false;
        if (midiNote < 0 || midiNote > 127 || opts.excludedNotes.count (midiNote) > 0)
            return false;

        if (const auto it = cache.find (midiNote); it != cache.end())
            return it->second;

        auto probeWithPartner = [&] (int partnerNote) -> bool
        {
            const bool emitCc1  = (opts.cc1  >= 0 && ! measure::prefixSetsController (art.prefix, 1));
            const bool emitCc11 = (opts.cc11 >= 0 && ! measure::prefixSetsController (art.prefix, 11));
            juce::MidiBuffer midi;
            measure::appendPanic (midi, 0, /*resetControllers*/ opts.cc1 >= 0 && opts.cc11 >= 0);
            if (emitCc1)
                midi.addEvent (juce::MidiMessage::controllerEvent (1, 1,  std::clamp (opts.cc1,  0, 127)), 0);
            if (emitCc11)
                midi.addEvent (juce::MidiMessage::controllerEvent (1, 11, std::clamp (opts.cc11, 0, 127)), 0);

            const int noteOnSample  = measure::appendPrefix (midi, art, 0, sampleRate);
            const int noteOffSample = noteOnSample + holdSamples;
            midi.addEvent (juce::MidiMessage::noteOn  (1, midiNote, static_cast<juce::uint8> (velocity)), noteOnSample);
            midi.addEvent (juce::MidiMessage::noteOff (1, midiNote), noteOffSample);
            if (partnerNote >= 0)
            {
                const int note2On = noteOnSample + std::max (1, (15 * sampleRate) / 1000);
                midi.addEvent (juce::MidiMessage::noteOn  (1, partnerNote, static_cast<juce::uint8> (velocity)), note2On);
                midi.addEvent (juce::MidiMessage::noteOff (1, partnerNote), noteOffSample);
            }

            const int pdcBefore    = std::max (0, inst->getLatencySamples());
            const int totalSamples = noteOffSample + tailSamples + pdcBefore;

            OfflineRenderer::Options renderOpts;
            renderOpts.sampleRate  = static_cast<double> (sampleRate);
            renderOpts.blockSize   = blockSize;
            renderOpts.numChannels = numChannels;

            const auto buf = OfflineRenderer::render (manager, pluginId, midi, totalSamples, renderOpts);
            ++result.probesRun;

            const int pdcAfter  = std::max (0, inst->getLatencySamples());
            const int evalStart = noteOnSample + pdcAfter;
            const int evalEnd   = noteOffSample + pdcAfter + tailSamples;
            const float peakDb  = range_prober_detail::computePeakDbfs (buf, evalStart, evalEnd, numChannels);

            // Reject decaying residual reverb/release tails: if audio strictly
            // before the block containing noteOn is already near or above the
            // silence threshold, require the test note to add at least +6 dB
            // of new energy.  (Stopping `blockSize` samples before `evalStart`
            // avoids false rejections when plugins quantize MIDI events to
            // block boundaries.)
            bool ok = (peakDb > opts.silenceThresholdDbfs);
            const int preEnd = evalStart - blockSize;
            if (ok && preEnd > 0)
            {
                const int preCheckSamples = std::max (blockSize, (20 * sampleRate) / 1000);
                const int preStart        = std::max (0, preEnd - preCheckSamples);
                const float prePeakDb     = range_prober_detail::computePeakDbfs (buf, preStart, preEnd, numChannels);
                if (prePeakDb > opts.silenceThresholdDbfs - 6.0f
                    && peakDb <= prePeakDb + 6.0f)
                {
                    ok = false;
                }
            }

            if (ok && partnerNote < 0 && evalEnd > evalStart)
            {
                const int detected = detectSoundingOctaveOffsetSemitones (
                    buf, midiNote, evalStart, evalEnd - evalStart, sampleRate);
                ++octaveVotes[detected];
                ++totalOctaveVotes;
            }

            const float tailEndDb = range_prober_detail::computePeakDbfs (
                buf, buf.getNumSamples() - tailCheckSamples, buf.getNumSamples(), numChannels);
            if (tailEndDb > opts.silenceThresholdDbfs)
            {
                OfflineRenderer::FlushOptions flushOpts;
                flushOpts.sampleRate    = static_cast<double> (sampleRate);
                flushOpts.blockSize     = blockSize;
                flushOpts.numChannels   = numChannels;
                flushOpts.thresholdDbfs = std::min (opts.silenceThresholdDbfs - 5.0f, -65.0f);
                flushOpts.holdMs        = 20.0;
                flushOpts.maxFlushMs    = 1500.0;
                OfflineRenderer::flushTail (manager, pluginId, flushOpts);
            }
            return ok;
        };

        bool audible = false;
        if (art.type == schemas::ArticulationType::Trill)
        {
            const int upPartner   = (midiNote + 2 <= 127 && opts.excludedNotes.count (midiNote + 2) == 0)
                                        ? (midiNote + 2) : -1;
            const int downPartner = (midiNote - 2 >= 0 && opts.excludedNotes.count (midiNote - 2) == 0)
                                        ? (midiNote - 2) : -1;
            if (upPartner >= 0)
                audible = probeWithPartner (upPartner);
            if (! audible && downPartner >= 0 && ! isCancelled())
                audible = probeWithPartner (downPartner);
        }
        else
        {
            audible = probeWithPartner (-1);
        }

        cache[midiNote] = audible;
        return audible;
    };

    // 1. Coarse scan: C1 (24) to C8 (108) stepping by 6 semitones.
    // Pick the longest contiguous audible run (bridging at most 1 silent coarse
    // step) so an isolated false positive (e.g. a stray glitch at C1) cannot
    // pull seedLow across a wide silent gulf.
    int seedLow                 = -1;
    int seedHigh                = -1;
    int prevSilentBelowSeedLow  = -1;
    int nextSilentAboveSeedHigh = -1;

    struct CoarseSample
    {
        int  note;
        bool audible;
    };
    auto selectBestRun = [&] (const std::vector<CoarseSample>& samples)
    {
        seedLow                 = -1;
        seedHigh                = -1;
        prevSilentBelowSeedLow  = -1;
        nextSilentAboveSeedHigh = -1;

        int bestCount = 0;
        std::size_t i = 0;
        while (i < samples.size())
        {
            if (! samples[i].audible)
            {
                ++i;
                continue;
            }
            const std::size_t runStart = i;
            std::size_t runEnd = i;
            int audibleCount   = 1;
            int silentStreak   = 0;
            ++i;
            while (i < samples.size())
            {
                if (samples[i].audible)
                {
                    runEnd       = i;
                    ++audibleCount;
                    silentStreak = 0;
                }
                else
                {
                    ++silentStreak;
                    if (silentStreak >= 2)
                        break;
                }
                ++i;
            }

            if (audibleCount > bestCount)
            {
                bestCount = audibleCount;
                seedLow   = samples[runStart].note;
                seedHigh  = samples[runEnd].note;
                prevSilentBelowSeedLow = -1;
                for (std::size_t k = runStart; k > 0; --k)
                {
                    if (! samples[k - 1].audible)
                    {
                        prevSilentBelowSeedLow = samples[k - 1].note;
                        break;
                    }
                }
                nextSilentAboveSeedHigh = -1;
                for (std::size_t k = runEnd + 1; k < samples.size(); ++k)
                {
                    if (! samples[k].audible)
                    {
                        nextSilentAboveSeedHigh = samples[k].note;
                        break;
                    }
                }
            }
        }
    };

    std::vector<CoarseSample> coarseSamples;
    for (int note = 24; note <= 108; note += 6)
    {
        if (isCancelled())
            return result;
        if (opts.excludedNotes.count (note) > 0)
            continue;
        coarseSamples.push_back ({ note, isNoteAudible (note) });
    }
    selectBestRun (coarseSamples);

    // Fallback scan if coarse step-6 missed a narrow range: [12..120] step 3.
    if (seedLow < 0 && ! result.cancelled)
    {
        coarseSamples.clear();
        for (int note = 12; note <= 120; note += 3)
        {
            if (isCancelled())
                return result;
            if (opts.excludedNotes.count (note) > 0)
                continue;
            coarseSamples.push_back ({ note, isNoteAudible (note) });
        }
        selectBestRun (coarseSamples);
    }

    // Slow-swell fallback (e.g. Wave Motions / long crescendos that stay
    // below -60 dBFS for 400-600 ms after note-on): retry with an 800 ms hold
    // before declaring silence or falling back to 2-note trill probing.
    if (seedLow < 0 && ! result.cancelled
        && art.type != schemas::ArticulationType::Short
        && opts.probeHoldMs < 800)
    {
        Options slowOpts     = opts;
        slowOpts.probeHoldMs = 800;
        slowOpts.probeTailMs = std::max (opts.probeTailMs, 100);
        auto slowRes = probe (manager, pluginId, art, slowOpts);
        slowRes.probesRun += result.probesRun;
        return slowRes;
    }

    if (seedLow < 0 || result.cancelled)
        return result;

    // 2. Refine downward in [searchLowStart, seedLow] skipping excluded notes.
    const int searchLowStart = (prevSilentBelowSeedLow >= 0) ? (prevSilentBelowSeedLow + 1) : 0;
    std::vector<int> lowCandidates;
    for (int n = searchLowStart; n <= seedLow; ++n)
    {
        if (opts.excludedNotes.count (n) == 0)
            lowCandidates.push_back (n);
    }

    int lowNote = seedLow;
    if (const int refined = refineLowBoundary (lowCandidates, isNoteAudible); refined >= 0)
        lowNote = refined;
    if (isCancelled())
        return result;

    // 3. Refine upward in [seedHigh, searchHighEnd] skipping excluded notes.
    const int searchHighEnd = (nextSilentAboveSeedHigh >= 0) ? (nextSilentAboveSeedHigh - 1) : 127;
    std::vector<int> highCandidates;
    for (int n = seedHigh; n <= searchHighEnd; ++n)
    {
        if (opts.excludedNotes.count (n) == 0)
            highCandidates.push_back (n);
    }

    int highNote = seedHigh;
    if (const int refined = refineHighBoundary (highCandidates, isNoteAudible); refined >= 0)
        highNote = refined;

    if (result.cancelled)
        return result;

    result.found = true;
    result.low   = lowNote;
    result.high  = highNote;
    result.step  = range_prober_detail::chooseStepForSpan (highNote - lowNote);
    if (totalOctaveVotes > 0)
    {
        for (const auto& [offset, votes] : octaveVotes)
        {
            if (offset != 0 && votes * 2 > totalOctaveVotes
                && (votes >= 2 || totalOctaveVotes == 1))
            {
                result.soundingOffsetSemitones = offset;
                break;
            }
        }
    }
    return result;
}

PolyphonyProbeResult probeLegatoPolyphony (
    hosting::HostedPluginManager& manager,
    std::uint32_t                 pluginId,
    const schemas::Articulation&  art,
    const Options&                opts)
{
    PolyphonyProbeResult out;
    auto* inst = manager.getPluginInstance (pluginId);
    if (inst == nullptr)
        return out;

    const int sampleRate  = std::max (8'000, opts.sampleRate);
    const int blockSize   = std::max (32, opts.blockSize);
    const int numChannels = std::min (2, std::max (1, inst->getTotalNumOutputChannels()));
    const int velocity    = std::clamp (opts.velocity, 1, 127);

    const int lo = std::clamp (art.range.low, 12, 115);
    const int hi = std::clamp (art.range.high, lo, 120);
    if (hi - lo < 5)
        return out;

    // Pick a mid-range tritone (6 semitones — zero shared low harmonics).
    const int mid   = (lo + hi) / 2;
    const int note1 = (mid + 6 <= hi) ? mid : std::max (lo, hi - 6);
    const int note2 = std::min (hi, note1 + 6);
    if (note2 == note1 || opts.excludedNotes.count (note1) > 0 || opts.excludedNotes.count (note2) > 0)
        return out;

    const bool emitCc1  = (opts.cc1  >= 0 && ! measure::prefixSetsController (art.prefix, 1));
    const bool emitCc11 = (opts.cc11 >= 0 && ! measure::prefixSetsController (art.prefix, 11));
    juce::MidiBuffer midi;
    measure::appendPanic (midi, 0, /*resetControllers*/ opts.cc1 >= 0 && opts.cc11 >= 0);

    const int ccStart     = (20 * sampleRate) / 1000;
    if (emitCc1)
        midi.addEvent (juce::MidiMessage::controllerEvent (1, 1,  std::clamp (opts.cc1,  0, 127)), ccStart);
    if (emitCc11)
        midi.addEvent (juce::MidiMessage::controllerEvent (1, 11, std::clamp (opts.cc11, 0, 127)), ccStart);

    const int prefixStart = ccStart + (20 * sampleRate) / 1000;
    const int note1On     = measure::appendPrefix (midi, art, prefixStart, sampleRate)
                            + (50 * sampleRate) / 1000;
    const int note2On     = note1On + (900 * sampleRate) / 1000;
    const int bothOff     = note2On + (1'400 * sampleRate) / 1000;
    const int pdcBefore   = std::max (0, inst->getLatencySamples());
    const int totalSamples = bothOff + (100 * sampleRate) / 1000 + pdcBefore;

    midi.addEvent (juce::MidiMessage::noteOn  (1, note1, static_cast<juce::uint8> (velocity)), note1On);
    midi.addEvent (juce::MidiMessage::noteOn  (1, note2, static_cast<juce::uint8> (velocity)), note2On);
    midi.addEvent (juce::MidiMessage::noteOff (1, note1), bothOff);
    midi.addEvent (juce::MidiMessage::noteOff (1, note2), bothOff);

    OfflineRenderer::Options renderOpts;
    renderOpts.sampleRate  = static_cast<double> (sampleRate);
    renderOpts.blockSize   = blockSize;
    renderOpts.numChannels = numChannels;

    const auto buf = OfflineRenderer::render (manager, pluginId, midi, totalSamples, renderOpts);
    const int pdcAfter = std::max (0, inst->getLatencySamples());
    const int sounding1 = std::clamp (note1 + art.soundingOffsetSemitones, 0, 127);
    const int sounding2 = std::clamp (note2 + art.soundingOffsetSemitones, 0, 127);
    const auto analyzed = analyzeHeldNotePolyphony (
        buf, sounding1, sounding2, note1On + pdcAfter, note2On + pdcAfter, sampleRate);

    out.probed         = analyzed.audible;
    out.isPolyphonic   = analyzed.isPolyphonic;
    out.note1          = note1;
    out.note2          = note2;
    out.note1Retention = analyzed.note1Retention;
    out.note2Ratio     = analyzed.note2Ratio;

    if (analyzed.isPolyphonic && opts.polyphonyDumpWavFile != juce::File())
    {
        try
        {
            io::AudioIO::writeWav (opts.polyphonyDumpWavFile, buf, static_cast<double> (sampleRate));
        }
        catch (...)
        {
        }
    }

    OfflineRenderer::FlushOptions flushOpts;
    flushOpts.sampleRate    = static_cast<double> (sampleRate);
    flushOpts.blockSize     = blockSize;
    flushOpts.numChannels   = numChannels;
    flushOpts.thresholdDbfs = std::min (opts.silenceThresholdDbfs - 5.0f, -65.0f);
    flushOpts.holdMs        = 20.0;
    flushOpts.maxFlushMs    = 1500.0;
    OfflineRenderer::flushTail (manager, pluginId, flushOpts);

    return out;
}

}  // namespace vstdelayest::measure::RangeProber
