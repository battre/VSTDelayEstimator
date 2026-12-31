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

        /** Synthetic transport tempo in BPM exposed to the plugin via a
         *  lightweight AudioPlayHead during rendering (clamped to [20, 400]). */
        double bpm { 120.0 };

        /** Adaptive early-stop silence detection (disabled by default when
         *  `earlyStopHoldSamples <= 0`, keeping raw callers fixed-length and
         *  deterministic).
         *
         *  Once at least `earlyStopMinSample` samples have been rendered
         *  (adjusted upward automatically if the plugin increases its PDC
         *  mid-render), rendering stops early as soon as consecutive rendered
         *  blocks stay below `earlyStopThresholdDbfs` (RMS across the output
         *  channels) for at least `earlyStopHoldSamples` samples, trimming
         *  the returned buffer to the actual rendered sample count. */
        int    earlyStopMinSample     { 0 };
        float  earlyStopThresholdDbfs { -70.0f };
        int    earlyStopHoldSamples   { 0 };
    };

    struct FlushOptions
    {
        /** Sample rate used for prepareToPlay; should match the plugin YAML. */
        double sampleRate    { 48000.0 };

        /** Block size used for prepareToPlay and the flush loop. */
        int    blockSize     { 64 };

        /** Number of main output channels inspected for residual energy. */
        int    numChannels   { 2 };

        /** RMS silence threshold in dBFS. */
        float  thresholdDbfs { -70.0f };

        /** Consecutive duration below `thresholdDbfs` (ms) required before
         *  declaring the tail flushed. */
        double holdMs        { 50.0 };

        /** Hard upper bound (ms) so droning or noisy plugins never hang. */
        double maxFlushMs    { 3000.0 };

        /** Synthetic transport tempo in BPM exposed to the plugin via a
         *  lightweight AudioPlayHead during flushing (clamped to [20, 400]). */
        double bpm           { 120.0 };
    };

    /** Render @a midi through the plugin identified by @a pluginId for
     *  up to @a totalSamples sample frames.  Returns the rendered audio
     *  (trimmed to the actual rendered sample count if early-stop triggers).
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

    /** Send All Notes Off (CC 123), All Sound Off (CC 120), and Sustain Pedal
     *  Off (CC 64 = 0) on all 16 MIDI channels, then render silent blocks
     *  in-place (reusing a single scratch block, zero large buffer allocation)
     *  until the main output RMS stays below `options.thresholdDbfs` for at
     *  least `options.holdMs` ms, capped at `options.maxFlushMs` ms.
     *
     *  Returns the total number of samples flushed.
     *  On exception during prepareToPlay or processBlock, marks the plugin as
     *  crashed via HostedPluginManager::markCrashed and throws
     *  OfflineRenderError. */
    static int flushTail (
        hosting::HostedPluginManager& manager,
        std::uint32_t                  pluginId,
        const FlushOptions&            options);

    /** Headless hosts (vstdelayest-cli) render on the message thread and never
     *  run a JUCE dispatch loop, so plugins that apply state asynchronously
     *  on the message thread (e.g. EastWest Opus script parameters such as
     *  TRUE LEGATO / mono mode on a CC32 articulation switch) would never see
     *  those updates.  When enabled, `render()` / `flushTail()` drain pending
     *  message-thread work (non-blocking) before each render and periodically
     *  for ~150 ms of audio after every MIDI event, if (and only if) they are
     *  called on the message thread.
     *  Off by default so the GUI (which renders on a worker thread while the
     *  real message loop runs) is unaffected. */
    static void setPumpMessageLoopBeforeRenders (bool enabled) noexcept;

    /** Pump the JUCE / Cocoa message loop for @a milliseconds if called on
     *  the message thread; no-op otherwise. */
    static void pumpMessageLoopIfOnMessageThread (int milliseconds);
};

}  // namespace vstdelayest::measure
