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
#include "HostedPluginManager.h"

#include <algorithm>

namespace vstdelayest::hosting
{

HostedPluginManager::HostedPluginManager()
{
    formatManager.addFormat (std::make_unique<juce::VST3PluginFormat>());
#if JUCE_PLUGINHOST_AU
    formatManager.addFormat (std::make_unique<juce::AudioUnitPluginFormat>());
#endif
    liveMidiScratch.ensureSize (2048);
}

HostedPluginManager::~HostedPluginManager() = default;

std::uint32_t HostedPluginManager::loadPlugin (const juce::PluginDescription& desc,
                                                const juce::MemoryBlock&        savedState)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());

    if (static_cast<int> (plugins.size()) >= kMaxPlugins)
    {
        juce::Logger::writeToLog ("HostedPluginManager: at capacity ("
                                  + juce::String (kMaxPlugins) + " plugins)");
        return 0;
    }

    const double sampleRate = currentSampleRate.load (std::memory_order_acquire);
    const int    blockSize  = currentBlockSize.load  (std::memory_order_acquire);

    juce::String errorMessage;
    auto instance = formatManager.createPluginInstance (desc,
                                                         sampleRate,
                                                         blockSize,
                                                         errorMessage);
    if (instance == nullptr)
    {
        juce::Logger::writeToLog ("HostedPluginManager: failed to load '"
                                  + desc.name + "': " + errorMessage);
        return 0;
    }

    bool stateRestoreCrashed = false;
    if (! savedState.isEmpty())
    {
        try
        {
            instance->setStateInformation (savedState.getData(),
                                            static_cast<int> (savedState.getSize()));
        }
        catch (const std::exception& e)
        {
            juce::Logger::writeToLog ("HostedPluginManager: setStateInformation threw for '"
                                      + desc.name + "': " + e.what());
            stateRestoreCrashed = true;
        }
        catch (...)
        {
            juce::Logger::writeToLog ("HostedPluginManager: setStateInformation threw (unknown) for '"
                                      + desc.name + "'");
            stateRestoreCrashed = true;
        }
    }

    instance->prepareToPlay (sampleRate, blockSize);

    const auto id = nextId++;

    auto data         = std::make_unique<HostedPlugin>();
    data->id          = id;
    data->name        = desc.name;
    data->description = desc;
    data->savedState  = savedState;
    data->isLoaded    = true;
    data->hasCrashed  = stateRestoreCrashed;

    {
        // processLiveBlock iterates `instances` on the audio thread; the
        // push_back below would otherwise invalidate any iterator it's
        // currently holding and leave a half-constructed AudioProcessor
        // in the vector.  Take the same mutex the audio thread tries to
        // grab — it'll back off cleanly via try_to_lock during this
        // brief window.  Also pre-grow `idleScratch` here so the audio
        // thread does not have to allocate for a higher-channel plugin.
        std::lock_guard<std::mutex> lock (processMutex);
        const int neededCh = std::max ({ 2,
                                         instance->getTotalNumInputChannels(),
                                         instance->getTotalNumOutputChannels(),
                                         idleScratch.getNumChannels() });
        const int neededSamples = std::max ({ currentBlockSize.load (std::memory_order_acquire),
                                              idleScratch.getNumSamples(),
                                              1 });
        if (idleScratch.getNumChannels() < neededCh
            || idleScratch.getNumSamples() < neededSamples)
        {
            idleScratch.setSize (neededCh,
                                 neededSamples,
                                 /*keepExistingContent*/ false,
                                 /*clearExtraSpace*/   true,
                                 /*avoidReallocating*/ false);
        }
        plugins.push_back   (std::move (data));
        instances.push_back (std::move (instance));
    }

    sendChangeMessage();
    return id;
}

void HostedPluginManager::unloadPlugin (std::uint32_t id)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());

    for (std::size_t i = 0; i < plugins.size(); ++i)
    {
        if (plugins[i]->id != id)
            continue;

        // The audio thread iterates `instances` in processLiveBlock and
        // calls processBlock on each entry.  releaseResources + erase
        // MUST happen with processMutex held, otherwise the audio
        // thread can be mid-processBlock on the very instance we're
        // about to destroy (or step into a freed vtable on the next
        // call).  This is what produced the EXC_BAD_ACCESS in
        // getTotalNumOutputChannels when a plugin was swapped while
        // audio was running.
        std::lock_guard<std::mutex> lock (processMutex);

        // releaseResources() before destruction so VST3 plugins flush internal
        // state cleanly (some libraries leak voices otherwise).
        try { instances[i]->releaseResources(); } catch (...) {}

        plugins.erase   (plugins.begin()   + static_cast<std::ptrdiff_t> (i));
        instances.erase (instances.begin() + static_cast<std::ptrdiff_t> (i));

        sendChangeMessage();
        return;
    }
}

std::vector<std::uint32_t> HostedPluginManager::getPluginIds() const
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    std::vector<std::uint32_t> ids;
    ids.reserve (plugins.size());
    for (const auto& p : plugins)
        ids.push_back (p->id);
    return ids;
}

int HostedPluginManager::getPluginCount() const noexcept
{
    return static_cast<int> (plugins.size());
}

juce::String HostedPluginManager::getPluginLabel (std::uint32_t id) const
{
    if (const auto* p = findPlugin (id))
        return p->displayLabel();
    return {};
}

void HostedPluginManager::setPluginLabel (std::uint32_t id, const juce::String& label)
{
    if (auto* p = findPlugin (id))
    {
        p->label = label;
        sendChangeMessage();
    }
}

juce::AudioPluginInstance* HostedPluginManager::getPluginInstance (std::uint32_t id) const
{
    for (std::size_t i = 0; i < plugins.size(); ++i)
        if (plugins[i]->id == id)
            return instances[i].get();
    return nullptr;
}

const HostedPlugin* HostedPluginManager::getPluginData (std::uint32_t id) const
{
    return findPlugin (id);
}

void HostedPluginManager::prepareToPlay (double sampleRate, int blockSize)
{
    previewPlayer.prepareToPlay (sampleRate, blockSize);
    std::lock_guard<std::mutex> lock (processMutex);

    currentSampleRate.store (sampleRate, std::memory_order_release);
    currentBlockSize.store  (blockSize,  std::memory_order_release);

    int maxCh = 2;
    for (auto& inst : instances)
    {
        try { inst->prepareToPlay (sampleRate, blockSize); }
        catch (...)
        {
            juce::Logger::writeToLog ("HostedPluginManager: prepareToPlay threw for "
                                       + inst->getName());
        }
        maxCh = std::max ({ maxCh,
                            inst->getTotalNumInputChannels(),
                            inst->getTotalNumOutputChannels() });
    }

    const int neededSamples = std::max (blockSize, 1);
    idleScratch.setSize (std::max (maxCh, idleScratch.getNumChannels()),
                         std::max (neededSamples, idleScratch.getNumSamples()),
                         /*keepExistingContent*/ false,
                         /*clearExtraSpace*/   true,
                         /*avoidReallocating*/ true);
    liveMidiScratch.ensureSize (2048);
}

void HostedPluginManager::releaseResources()
{
    previewPlayer.releaseResources();
    std::lock_guard<std::mutex> lock (processMutex);

    for (auto& inst : instances)
    {
        try { inst->releaseResources(); }
        catch (...) {}
    }
}

juce::MemoryBlock HostedPluginManager::captureState (std::uint32_t id)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());

    auto* inst = getPluginInstance (id);
    auto* data = findPlugin (id);
    if (inst == nullptr || data == nullptr)
        return {};

    juce::MemoryBlock out;
    try
    {
        inst->getStateInformation (out);
        data->savedState = out;
        return out;
    }
    catch (const std::exception& e)
    {
        juce::Logger::writeToLog ("HostedPluginManager: getStateInformation threw: "
                                   + juce::String (e.what()));
        data->hasCrashed = true;
        sendChangeMessage();
        return {};
    }
    catch (...)
    {
        data->hasCrashed = true;
        sendChangeMessage();
        return {};
    }
}

bool HostedPluginManager::applyState (std::uint32_t id, const juce::MemoryBlock& state)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());

    auto* inst = getPluginInstance (id);
    auto* data = findPlugin (id);
    if (inst == nullptr || data == nullptr)
        return false;

    try
    {
        inst->setStateInformation (state.getData(), static_cast<int> (state.getSize()));
        data->savedState = state;
        return true;
    }
    catch (const std::exception& e)
    {
        juce::Logger::writeToLog ("HostedPluginManager: setStateInformation threw: "
                                   + juce::String (e.what()));
        data->hasCrashed = true;
        sendChangeMessage();
        return false;
    }
    catch (...)
    {
        data->hasCrashed = true;
        sendChangeMessage();
        return false;
    }
}

void HostedPluginManager::processLiveBlock (juce::AudioBuffer<float>& outBuffer,
                                              const juce::MidiBuffer&   midi)
{
    const int numSamples = outBuffer.getNumSamples();
    if (numSamples <= 0)
        return;

    if (liveOutputMuted.load (std::memory_order_acquire))
        return;  // user asked for silence — don't drive the plugin live

    std::unique_lock<std::mutex> lock (processMutex, std::try_to_lock);
    if (! lock.owns_lock())
        return;  // OfflineRenderer is mid-render — back off this block

    if (instances.empty())
        return;

    const int outChannels = outBuffer.getNumChannels();
    if (outChannels <= 0)
        return;

    for (auto& inst : instances)
    {
        const int numCh = std::max ({ 2,
                                      inst->getTotalNumInputChannels(),
                                      inst->getTotalNumOutputChannels() });
        if (idleScratch.getNumChannels() < numCh
            || idleScratch.getNumSamples() < numSamples)
        {
            idleScratch.setSize (std::max (numCh, idleScratch.getNumChannels()),
                                 std::max (numSamples, idleScratch.getNumSamples()),
                                 /*keepExistingContent*/ false,
                                 /*clearExtraSpace*/   true,
                                 /*avoidReallocating*/ false);
        }

        // Hand the plugin a non-owning sub-view sized to exactly (numCh, numSamples)
        // so smaller host blocks never process stale tail samples in idleScratch.
        juce::AudioBuffer<float> blockView (idleScratch.getArrayOfWritePointers(),
                                            numCh,
                                            numSamples);
        blockView.clear();

        // processBlock mutates the MIDI buffer, so reuse our pre-allocated
        // scratch buffer instead of allocating a fresh MidiBuffer every block.
        liveMidiScratch.clear();
        for (const auto meta : midi)
            liveMidiScratch.addEvent (meta.data, meta.numBytes, meta.samplePosition);
        try
        {
            inst->processBlock (blockView, liveMidiScratch);
        }
        catch (...)
        {
            // Swallow — markCrashed is message-thread-only; PluginProcessor
            // doesn't need to react here.  Worst case: a crashed plugin
            // throws every block until the user removes it.
            continue;
        }

        // Honor the channel mask so a split-monitor audition can route
        // the plugin to one channel only.  Bits set in the mask name the
        // host output channels the plugin should reach (bit 0 = L,
        // bit 1 = R).  When exactly one bit is set, the plugin's two
        // outputs are summed to mono at unity gain (L + R, or +3 dB for
        // mono) so single-channel loudness matches dual-channel Overlay
        // playback, with a peak guard so hot correlated samples never clip.
        const int srcCh = std::min (blockView.getNumChannels(), 2);
        const int mask  = liveChannelMask.load (std::memory_order_acquire);
        const bool toL  = (mask & 0b01) != 0;
        const bool toR  = (mask & 0b10) != 0;
        const bool mixToMono = toL != toR;  // exactly one of L or R

        const float monoGain = srcCh > 1 ? 1.0f : 1.41421356f;
        for (int dst = 0; dst < outChannels; ++dst)
        {
            if (dst < 2 && ((mask >> dst) & 1) == 0)
                continue;

            if (mixToMono)
            {
                for (int src = 0; src < srcCh; ++src)
                    outBuffer.addFrom (dst, 0, blockView, src, 0,
                                          numSamples, monoGain);
                const float peak = outBuffer.getMagnitude (dst, 0, numSamples);
                if (peak > 0.98f)
                    outBuffer.applyGain (dst, 0, numSamples, 0.98f / peak);
            }
            else
            {
                const int src = std::min (dst, srcCh - 1);
                outBuffer.addFrom (dst, 0, blockView, src, 0, numSamples);
            }
        }
    }
}

void HostedPluginManager::markCrashed (std::uint32_t id)
{
    if (auto* p = findPlugin (id); p != nullptr && ! p->hasCrashed)
    {
        p->hasCrashed = true;
        sendChangeMessage();
    }
}

HostedPlugin* HostedPluginManager::findPlugin (std::uint32_t id)
{
    for (auto& p : plugins)
        if (p->id == id)
            return p.get();
    return nullptr;
}

const HostedPlugin* HostedPluginManager::findPlugin (std::uint32_t id) const
{
    for (const auto& p : plugins)
        if (p->id == id)
            return p.get();
    return nullptr;
}

}  // namespace vstdelayest::hosting
