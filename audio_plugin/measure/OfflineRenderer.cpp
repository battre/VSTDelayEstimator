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
#include "OfflineRenderer.h"

#include <algorithm>
#include <atomic>
#include <cmath>

#include "../hosting/KontaktNkiLoader.h"

namespace vstdelayest::measure
{

namespace
{
std::atomic<bool> gPumpMessageLoopBeforeRenders { false };

/** Per-render message-loop slice: long enough to drain plugin callbacks
 *  queued during the previous render, short enough to be negligible across
 *  thousands of cells. */
constexpr int kPerRenderPumpMs = 2;

/** In-render pumping after MIDI events (see render()). */
constexpr double kMidiPumpWindowMs   = 150.0;
constexpr double kMidiPumpIntervalMs = 10.0;
constexpr int    kMidiPumpSliceMs    = 1;

void maybePumpBeforeRender()
{
    if (gPumpMessageLoopBeforeRenders.load (std::memory_order_relaxed))
        OfflineRenderer::pumpMessageLoopIfOnMessageThread (kPerRenderPumpMs);
}
}  // namespace

void OfflineRenderer::setPumpMessageLoopBeforeRenders (bool enabled) noexcept
{
    gPumpMessageLoopBeforeRenders.store (enabled, std::memory_order_relaxed);
}

void OfflineRenderer::pumpMessageLoopIfOnMessageThread (int milliseconds)
{
    if (milliseconds <= 0)
        return;
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    if (mm == nullptr || ! mm->isThisTheMessageThread())
        return;
    hosting::KontaktNkiLoader::pumpDispatchLoopUntil (milliseconds);
}

namespace offline_renderer_detail
{

/** Copy MIDI events whose timestamp falls in [@a startSample, @a endSample)
 *  into @a out, with timestamps remapped to be relative to @a startSample. */
static void sliceMidi (const juce::MidiBuffer& src,
                       int                     startSample,
                       int                     endSample,
                       juce::MidiBuffer&       out)
{
    out.clear();
    for (const auto meta : src)
    {
        const int t = meta.samplePosition;
        if (t < startSample || t >= endSample)
            continue;
        out.addEvent (meta.getMessage(), t - startSample);
    }
}

/** Lightweight synthetic AudioPlayHead attached during offline renders and
 *  tail flushes so tempo-synced libraries (tempo-locked legato, tremolos,
 *  LFOs, KSP scripts reading `$DURATION_QUARTER`) observe a valid, advancing
 *  4/4 transport instead of nullptr / stopped. */
class OfflinePlayHead final : public juce::AudioPlayHead
{
public:
    OfflinePlayHead (double sampleRateIn, double bpmIn) noexcept
        : sampleRate ((std::isfinite (sampleRateIn) && sampleRateIn > 0.0) ? sampleRateIn : 48000.0),
          bpm (std::isfinite (bpmIn) ? std::clamp (bpmIn, 20.0, 400.0) : 120.0)
    {
    }

    void setTimeInSamples (std::int64_t samples) noexcept
    {
        timeInSamples = samples;
    }

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        const double timeInSec     = static_cast<double> (timeInSamples) / sampleRate;
        const double ppq           = timeInSec * bpm / 60.0;
        constexpr double kBarBeats = 4.0;
        const auto   barCount      = static_cast<std::int64_t> (std::floor (ppq / kBarBeats));
        const double lastBarPpq    = static_cast<double> (barCount) * kBarBeats;

        info.setTimeInSamples (timeInSamples);
        info.setTimeInSeconds (timeInSec);
        info.setBpm (bpm);
        info.setTimeSignature (TimeSignature { 4, 4 });
        info.setPpqPosition (ppq);
        info.setBarCount (barCount);
        info.setPpqPositionOfLastBarStart (lastBarPpq);
        info.setFrameRate (FrameRate (FrameRateType::fps30));
        info.setIsPlaying (true);
        info.setIsRecording (false);
        info.setIsLooping (false);
        return info;
    }

private:
    double       sampleRate    { 48000.0 };
    double       bpm           { 120.0 };
    std::int64_t timeInSamples { 0 };
};

/** RAII guard declared after `processLock` and `playHead` so destruction
 *  restores the previous playhead (before `playHead` goes out of scope),
 *  realtime mode, and live SR/BS while we still hold exclusive ownership
 *  of the instance — even on early return or exception. */
struct OfflineRenderGuard
{
    juce::AudioPluginInstance* inst;
    double                     restoreSr;
    int                        restoreBs;
    juce::AudioPlayHead*       restorePlayHead { nullptr };
    bool                       restorePrepare  { false };

    ~OfflineRenderGuard() noexcept
    {
        if (inst == nullptr)
            return;
        try { inst->setPlayHead (restorePlayHead); } catch (...) {}
        try { inst->setNonRealtime (false); } catch (...) {}
        if (restorePrepare && restoreSr > 0.0 && restoreBs > 0)
        {
            try { inst->prepareToPlay (restoreSr, restoreBs); } catch (...) {}
        }
    }
};

static double dbfsToLinearSq (float dbfs) noexcept
{
    if (dbfs <= -200.0f)
        return 0.0;
    const double lin = std::pow (10.0, static_cast<double> (dbfs) / 20.0);
    return lin * lin;
}

static double blockMeanSquare (const juce::AudioBuffer<float>& buf,
                               int                             numChannels,
                               int                             startSample,
                               int                             numSamples) noexcept
{
    if (numChannels <= 0 || numSamples <= 0)
        return 0.0;
    const int chCount = std::min (numChannels, buf.getNumChannels());
    double sumSq = 0.0;
    for (int ch = 0; ch < chCount; ++ch)
    {
        const float* data = buf.getReadPointer (ch, startSample);
        for (int i = 0; i < numSamples; ++i)
        {
            const double s = static_cast<double> (data[i]);
            sumSq += s * s;
        }
    }
    return sumSq / (static_cast<double> (chCount) * static_cast<double> (numSamples));
}

}  // namespace offline_renderer_detail

juce::AudioBuffer<float> OfflineRenderer::render (hosting::HostedPluginManager& manager,
                                                    std::uint32_t                  pluginId,
                                                    const juce::MidiBuffer&        midi,
                                                    int                            totalSamples,
                                                    const Options&                 options)
{
    auto* instance = manager.getPluginInstance (pluginId);
    if (instance == nullptr)
        throw OfflineRenderError ("OfflineRenderer::render: unknown plugin id "
                                  + std::to_string (pluginId));

    if (totalSamples <= 0)
        throw OfflineRenderError ("OfflineRenderer::render: totalSamples must be > 0");

    if (options.blockSize <= 0)
        throw OfflineRenderError ("OfflineRenderer::render: blockSize must be > 0");

    maybePumpBeforeRender();

    // Lock out the audio-thread idle drive so we own the instance for the
    // whole render — without this, PluginProcessor::processBlock would race
    // us on the same instance and the rendered audio would be corrupted.
    auto processLock = manager.acquireProcessLock();

    const auto previousSr        = manager.getCurrentSampleRate();
    const auto previousBs        = manager.getCurrentBlockSize();
    auto* const previousPlayHead = instance->getPlayHead();

    // Declared before stateGuard so stateGuard restores the previous playhead
    // before `playHead` is destroyed (and while processLock is still held).
    offline_renderer_detail::OfflinePlayHead playHead (options.sampleRate, options.bpm);
    offline_renderer_detail::OfflineRenderGuard stateGuard {
        instance, previousSr, previousBs, previousPlayHead, false
    };

    // setNonRealtime tells the plugin to skip any "I'm running live" optimisations
    // (background streaming throttles, etc.) and to render every sample we ask for.
    instance->setNonRealtime (true);
    instance->setPlayHead (&playHead);

    // Only re-prepare if the requested SR/BS actually differ from what the
    // manager last set — some plugins (Kontakt notably) treat prepareToPlay
    // as a reinitialisation and surface a "please restart" dialog whenever
    // they see one, even with identical values.  Compare sample rates with
    // a small tolerance because the manager's value comes back as a double
    // from JUCE.
    const auto requestedSr = static_cast<double> (options.sampleRate);
    const bool needsReprepare =
           std::abs (requestedSr - previousSr) > 0.5
        || options.blockSize != previousBs;

    if (needsReprepare)
    {
        try
        {
            instance->prepareToPlay (options.sampleRate, options.blockSize);
        }
        catch (...)
        {
            manager.markCrashed (pluginId);
            throw OfflineRenderError ("OfflineRenderer::render: prepareToPlay threw");
        }
        stateGuard.restorePrepare = (previousSr > 0.0 && previousBs > 0);
    }

    const int outChannels = std::max (1, options.numChannels);
    juce::AudioBuffer<float> output (outChannels, totalSamples);
    output.clear();

    // Plugin may have more output channels than we want; allocate a wider scratch
    // buffer so processBlock has room for them, then copy the first outChannels
    // into the result.  AudioPluginInstance::getTotalNumOutputChannels() reports
    // the full count after prepareToPlay.
    const int instanceOuts   = std::max (outChannels, instance->getTotalNumOutputChannels());
    juce::AudioBuffer<float> scratch (instanceOuts, options.blockSize);

    juce::MidiBuffer blockMidi;

    const bool   earlyStopEnabled = options.earlyStopHoldSamples > 0;
    const int    earlyStopMinBase = std::max (0, options.earlyStopMinSample);
    const int    initialPdc       = std::max (0, instance->getLatencySamples());
    const double thresholdSq      = offline_renderer_detail::dbfsToLinearSq (options.earlyStopThresholdDbfs);
    int          quietSamples     = 0;
    int          renderedSamples  = 0;

    // Headless message-thread pumping (CLI only): after any block carrying
    // MIDI, give the plugin's message thread a few short slices over the next
    // ~150 ms of audio so asynchronous handlers (e.g. Opus switching its
    // TRUE LEGATO / mono mode on a CC32 articulation change) run before the
    // following notes, as they would in real time in the GUI.
    const bool pumpDuringRender =
        gPumpMessageLoopBeforeRenders.load (std::memory_order_relaxed)
        && juce::MessageManager::getInstanceWithoutCreating() != nullptr
        && juce::MessageManager::getInstanceWithoutCreating()->isThisTheMessageThread();
    const int pumpWindowSamples   = static_cast<int> (options.sampleRate * kMidiPumpWindowMs / 1000.0);
    const int pumpIntervalSamples = std::max (1, static_cast<int> (options.sampleRate * kMidiPumpIntervalMs / 1000.0));
    int       pumpWindowEnd       = -1;
    int       nextPumpAt          = 0;

    for (int sampleStart = 0; sampleStart < totalSamples; sampleStart += options.blockSize)
    {
        const int n = std::min (options.blockSize, totalSamples - sampleStart);

        scratch.clear();
        // processBlock can only handle full block-size buffers safely on some
        // plugins (Kontakt etc.).  We always pass blockSize samples of scratch
        // and copy the leading `n` samples out, padding the input MIDI window
        // accordingly.  In the common case n == blockSize and there's no waste.
        offline_renderer_detail::sliceMidi (midi, sampleStart, sampleStart + n, blockMidi);
        playHead.setTimeInSamples (static_cast<std::int64_t> (sampleStart));

        try
        {
            instance->processBlock (scratch, blockMidi);
        }
        catch (const std::exception& e)
        {
            manager.markCrashed (pluginId);
            throw OfflineRenderError (std::string { "OfflineRenderer::render: processBlock threw: " } + e.what());
        }
        catch (...)
        {
            manager.markCrashed (pluginId);
            throw OfflineRenderError ("OfflineRenderer::render: processBlock threw (unknown)");
        }

        for (int ch = 0; ch < outChannels; ++ch)
            output.copyFrom (ch, sampleStart,
                             scratch, std::min (ch, scratch.getNumChannels() - 1),
                             0, n);

        renderedSamples = sampleStart + n;

        if (pumpDuringRender)
        {
            if (! blockMidi.isEmpty())
            {
                pumpWindowEnd = renderedSamples + pumpWindowSamples;
                nextPumpAt    = renderedSamples;
            }
            if (renderedSamples <= pumpWindowEnd && renderedSamples >= nextPumpAt)
            {
                hosting::KontaktNkiLoader::pumpDispatchLoopUntil (kMidiPumpSliceMs);
                nextPumpAt = renderedSamples + pumpIntervalSamples;
            }
        }

        if (earlyStopEnabled)
        {
            // If a keyswitch increases PDC mid-render, push the minimum
            // early-stop sample forward by the growth so delayed audio is
            // never truncated.
            const int pdcGrowth    = std::max (0, instance->getLatencySamples() - initialPdc);
            const int effectiveMin = earlyStopMinBase + pdcGrowth;
            if (renderedSamples > effectiveMin)
            {
                const int checkStart = std::max (0, effectiveMin - sampleStart);
                const int checkLen   = n - checkStart;
                const double meanSq  = offline_renderer_detail::blockMeanSquare (
                    output, outChannels, sampleStart + checkStart, checkLen);
                if (meanSq < thresholdSq)
                {
                    quietSamples += checkLen;
                    if (quietSamples >= options.earlyStopHoldSamples)
                        break;
                }
                else
                {
                    quietSamples = 0;
                }
            }
            else
            {
                quietSamples = 0;
            }
        }
    }

    if (renderedSamples < totalSamples)
        output.setSize (outChannels, renderedSamples,
                        /*keepExistingContent*/ true,
                        /*clearExtraSpace*/     false,
                        /*avoidReallocating*/   true);

    return output;
}

int OfflineRenderer::flushTail (hosting::HostedPluginManager& manager,
                                std::uint32_t                  pluginId,
                                const FlushOptions&            options)
{
    auto* instance = manager.getPluginInstance (pluginId);
    if (instance == nullptr)
        throw OfflineRenderError ("OfflineRenderer::flushTail: unknown plugin id "
                                  + std::to_string (pluginId));

    if (options.sampleRate <= 0.0)
        throw OfflineRenderError ("OfflineRenderer::flushTail: sampleRate must be > 0");

    if (options.blockSize <= 0)
        throw OfflineRenderError ("OfflineRenderer::flushTail: blockSize must be > 0");

    maybePumpBeforeRender();

    auto processLock = manager.acquireProcessLock();

    const auto previousSr        = manager.getCurrentSampleRate();
    const auto previousBs        = manager.getCurrentBlockSize();
    auto* const previousPlayHead = instance->getPlayHead();

    offline_renderer_detail::OfflinePlayHead playHead (options.sampleRate, options.bpm);
    offline_renderer_detail::OfflineRenderGuard stateGuard {
        instance, previousSr, previousBs, previousPlayHead, false
    };

    instance->setNonRealtime (true);
    instance->setPlayHead (&playHead);

    const bool needsReprepare =
           std::abs (options.sampleRate - previousSr) > 0.5
        || options.blockSize != previousBs;

    if (needsReprepare)
    {
        try
        {
            instance->prepareToPlay (options.sampleRate, options.blockSize);
        }
        catch (...)
        {
            manager.markCrashed (pluginId);
            throw OfflineRenderError ("OfflineRenderer::flushTail: prepareToPlay threw");
        }
        stateGuard.restorePrepare = (previousSr > 0.0 && previousBs > 0);
    }

    const int outChannels  = std::max (1, options.numChannels);
    const int instanceOuts = std::max (outChannels, instance->getTotalNumOutputChannels());
    juce::AudioBuffer<float> scratch (instanceOuts, options.blockSize);

    const int holdSamples = std::max (
        1, static_cast<int> (std::lround (options.holdMs * options.sampleRate / 1000.0)));
    const int maxSamples  = std::max (
        options.blockSize,
        static_cast<int> (std::lround (options.maxFlushMs * options.sampleRate / 1000.0)));
    const double thresholdSq = offline_renderer_detail::dbfsToLinearSq (options.thresholdDbfs);

    juce::MidiBuffer blockMidi;
    for (int ch = 1; ch <= 16; ++ch)
    {
        blockMidi.addEvent (juce::MidiMessage::allNotesOff     (ch),       0);
        blockMidi.addEvent (juce::MidiMessage::allSoundOff     (ch),       0);
        blockMidi.addEvent (juce::MidiMessage::controllerEvent (ch, 64, 0), 0);
    }

    int flushedSamples = 0;
    int quietSamples   = 0;

    while (flushedSamples < maxSamples)
    {
        scratch.clear();
        if (flushedSamples > 0)
            blockMidi.clear();
        playHead.setTimeInSamples (static_cast<std::int64_t> (flushedSamples));

        try
        {
            instance->processBlock (scratch, blockMidi);
        }
        catch (const std::exception& e)
        {
            manager.markCrashed (pluginId);
            throw OfflineRenderError (std::string { "OfflineRenderer::flushTail: processBlock threw: " } + e.what());
        }
        catch (...)
        {
            manager.markCrashed (pluginId);
            throw OfflineRenderError ("OfflineRenderer::flushTail: processBlock threw (unknown)");
        }

        flushedSamples += options.blockSize;

        const double meanSq = offline_renderer_detail::blockMeanSquare (
            scratch, outChannels, 0, options.blockSize);
        if (meanSq < thresholdSq)
        {
            quietSamples += options.blockSize;
            if (quietSamples >= holdSamples)
                break;
        }
        else
        {
            quietSamples = 0;
        }
    }

    return flushedSamples;
}

}  // namespace vstdelayest::measure
