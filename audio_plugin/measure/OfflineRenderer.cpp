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
#include <cmath>

namespace vstdelayest::measure
{

namespace
{

/** Copy MIDI events whose timestamp falls in [@a startSample, @a endSample)
 *  into @a out, with timestamps remapped to be relative to @a startSample. */
void sliceMidi (const juce::MidiBuffer& src,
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

}  // namespace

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

    // Lock out the audio-thread idle drive so we own the instance for the
    // whole render — without this, PluginProcessor::processBlock would race
    // us on the same instance and the rendered audio would be corrupted.
    auto processLock = manager.acquireProcessLock();

    const auto previousSr = manager.getCurrentSampleRate();
    const auto previousBs = manager.getCurrentBlockSize();

    // RAII guard declared *after* processLock so destruction restores both
    // realtime mode and live SR/BS while we still hold exclusive ownership
    // of the instance — even on early return or exception.
    struct OfflineRenderGuard
    {
        juce::AudioPluginInstance* inst;
        double                     restoreSr;
        int                        restoreBs;
        bool                       restorePrepare { false };

        ~OfflineRenderGuard() noexcept
        {
            if (inst == nullptr)
                return;
            try { inst->setNonRealtime (false); } catch (...) {}
            if (restorePrepare && restoreSr > 0.0 && restoreBs > 0)
            {
                try { inst->prepareToPlay (restoreSr, restoreBs); } catch (...) {}
            }
        }
    };

    // setNonRealtime tells the plugin to skip any "I'm running live" optimisations
    // (background streaming throttles, etc.) and to render every sample we ask for.
    instance->setNonRealtime (true);
    OfflineRenderGuard stateGuard { instance, previousSr, previousBs, false };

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

    for (int sampleStart = 0; sampleStart < totalSamples; sampleStart += options.blockSize)
    {
        const int n = std::min (options.blockSize, totalSamples - sampleStart);

        scratch.clear();
        // processBlock can only handle full block-size buffers safely on some
        // plugins (Kontakt etc.).  We always pass blockSize samples of scratch
        // and copy the leading `n` samples out, padding the input MIDI window
        // accordingly.  In the common case n == blockSize and there's no waste.
        sliceMidi (midi, sampleStart, sampleStart + n, blockMidi);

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
    }

    return output;
}

}  // namespace vstdelayest::measure
