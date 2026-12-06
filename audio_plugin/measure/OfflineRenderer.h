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
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

#include "../hosting/HostedPluginManager.h"

namespace vstdelayest::measure
{

/** Thrown when offline rendering fails (no plugin instance, prepare failed,
 *  or processBlock raised an exception). */
class OfflineRenderError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

/** Renders audio from a hosted AudioPluginInstance synchronously and faster
 *  than realtime, by driving processBlock() in a `setNonRealtime(true)` loop
 *  with sample-accurate MIDI buffers.  Used by measurement, sanity checks,
 *  and audition phrase rendering.
 *
 *  Threading: must be called on a thread that owns the message-thread guarantee
 *  for the target HostedPluginManager (i.e. either the message thread itself,
 *  or a worker thread that holds a barrier preventing the manager from
 *  unloading the instance underneath us). */
class OfflineRenderer
{
public:
    struct Options
    {
        /** Sample rate used for prepareToPlay; should match the plugin YAML. */
        double sampleRate { 48000.0 };

        /** Block size used for prepareToPlay and the inner render loop. */
        int    blockSize  { 64 };

        /** Number of output channels to allocate.  Plugins with more outputs
         *  have their extra channels clamped to fit; plugins with fewer have
         *  the remainder zero-filled. */
        int    numChannels { 2 };
    };

    /** Render @a midi through the plugin identified by @a pluginId for
     *  @a totalSamples sample frames.  Returns the rendered audio.
     *
     *  PDC subtraction: callers should subtract `instance->getLatencySamples()`
     *  from any sample-index outputs they derive from the returned buffer.
     *  This function does NOT shift the buffer for them — leaving raw output
     *  is the right default since some callers (audition phrase + click mix)
     *  need to compensate at a different layer.
     *
     *  On exception during processBlock, marks the plugin as crashed via
     *  HostedPluginManager::markCrashed and throws OfflineRenderError. */
    static juce::AudioBuffer<float> render (
        hosting::HostedPluginManager& manager,
        std::uint32_t                  pluginId,
        const juce::MidiBuffer&        midi,
        int                            totalSamples,
        const Options&                 options);
};

}  // namespace vstdelayest::measure
