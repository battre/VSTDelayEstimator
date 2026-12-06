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

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

#include "HostedPlugin.h"
#include "PreviewAudioPlayer.h"

namespace vstdelayest::hosting
{

/** Owns the active set of hosted AudioPluginInstance objects.
 *
 *  Up to kMaxPlugins=4 instances (this app rarely needs more than 1–2:
 *  one for measurement, one for audition).  All public methods are
 *  message-thread only.
 *
 *  Crash isolation: every hosted call we make on behalf of callers is wrapped
 *  in a try/catch that sets HostedPlugin::hasCrashed.  Callers that touch
 *  processBlock directly (OfflineRenderer) must do their own try/catch and
 *  call markCrashed(id) when it fires. */
class HostedPluginManager : public juce::ChangeBroadcaster
{
public:
    static constexpr int kMaxPlugins = 4;

    HostedPluginManager();
    ~HostedPluginManager() override;

    // ── Plugin lifecycle ──────────────────────────────────────────────────────

    /** Load a plugin from @a desc, optionally restoring @a savedState.  The
     *  instance is constructed at the manager's current sample rate / block
     *  size and prepareToPlay() is called.
     *  @returns the new plugin's stable ID, or 0 on failure (logs the
     *           underlying error). */
    std::uint32_t loadPlugin (const juce::PluginDescription& desc,
                              const juce::MemoryBlock&        savedState = {});

    /** Unload the plugin with @a id.  No-op if not found. */
    void unloadPlugin (std::uint32_t id);

    // ── Queries ───────────────────────────────────────────────────────────────

    [[nodiscard]] std::vector<std::uint32_t> getPluginIds() const;
    [[nodiscard]] int                        getPluginCount() const noexcept;

    [[nodiscard]] juce::String getPluginLabel (std::uint32_t id) const;
    void                       setPluginLabel (std::uint32_t id, const juce::String& label);

    /** Non-owning pointer; nullptr if @a id is unknown. */
    [[nodiscard]] juce::AudioPluginInstance* getPluginInstance (std::uint32_t id) const;

    /** Read-only view of the metadata struct; nullptr if @a id is unknown. */
    [[nodiscard]] const HostedPlugin* getPluginData (std::uint32_t id) const;

    [[nodiscard]] juce::KnownPluginList&          getKnownPluginList() noexcept { return knownList; }
    [[nodiscard]] juce::AudioPluginFormatManager& getFormatManager()   noexcept { return formatManager; }

    // ── Prepare / release ─────────────────────────────────────────────────────

    /** Update the sample rate / block size used for subsequent loads and
     *  re-prepare every currently-loaded instance. */
    void prepareToPlay (double sampleRate, int blockSize);

    /** Stop all loaded instances. */
    void releaseResources();

    [[nodiscard]] double getCurrentSampleRate() const noexcept { return currentSampleRate.load (std::memory_order_acquire); }
    [[nodiscard]] int    getCurrentBlockSize()  const noexcept { return currentBlockSize.load  (std::memory_order_acquire); }

    // ── State save / restore ──────────────────────────────────────────────────

    /** Capture state from the live instance.  Wrapped in try/catch; on
     *  exception, marks the plugin as crashed and returns an empty MemoryBlock. */
    [[nodiscard]] juce::MemoryBlock captureState (std::uint32_t id);

    /** Apply @a state to the live instance.  Wrapped in try/catch.
     *  @returns true on success. */
    bool applyState (std::uint32_t id, const juce::MemoryBlock& state);

    /** Set when callers (e.g. OfflineRenderer) catch an exception from
     *  processBlock on the given instance.  Idempotent; safe from any
     *  thread that already owns the message-thread guarantee for this id. */
    void markCrashed (std::uint32_t id);

    /** Drive every hosted plugin's processBlock and mix the first two
     *  output channels into @a outBuffer so the user can hear what the
     *  plugin is doing.  @a midi is forwarded as-is so live MIDI input
     *  reaches the plugin.  Called from PluginProcessor::processBlock —
     *  also keeps scripted libraries (Kontakt + CSS Strings et al.)
     *  ticking their UI state machines, without which they leak old
     *  view pixels onto new ones.  No-op if the offline renderer holds
     *  the process lock. */
    void processLiveBlock (juce::AudioBuffer<float>& outBuffer,
                            const juce::MidiBuffer&   midi);

    /** RAII lock that the offline measurement path holds while it owns
     *  the hosted instances exclusively.  Suppresses the audio-thread
     *  idle drive for the duration. */
    [[nodiscard]] std::unique_lock<std::mutex> acquireProcessLock()
    {
        return std::unique_lock<std::mutex> (processMutex);
    }

    /** When true, `processLiveBlock` becomes a no-op so the audio device
     *  hears nothing from the hosted plugin.  Used by MeasurePage's
     *  "Mute output" toggle so the user can run measurements in silence
     *  while still letting the offline renderer drive the plugin. */
    void setLiveOutputMuted (bool muted) noexcept
    {
        liveOutputMuted.store (muted, std::memory_order_release);
    }

    [[nodiscard]] bool isLiveOutputMuted() const noexcept
    {
        return liveOutputMuted.load (std::memory_order_acquire);
    }

    /** Bit mask of host output channels that should receive the hosted
     *  plugin's signal in `processLiveBlock`.  Bit 0 = left, bit 1 =
     *  right; default 0b11 (both).  Used by the Audition page's
     *  split-monitor modes to route the plugin away from the channel
     *  the click is on. */
    void setLiveOutputChannelMask (int mask) noexcept
    {
        liveChannelMask.store (mask, std::memory_order_release);
    }

    /** Shared host-routed preview player for ChecksPage and CellInspectorWindow.
     *  Mixed into the host output by PluginProcessor::processBlock so preview
     *  audio never opens a conflicting AudioDeviceManager under ASIO/WASAPI. */
    [[nodiscard]] PreviewAudioPlayer&       getPreviewPlayer() noexcept       { return previewPlayer; }
    [[nodiscard]] const PreviewAudioPlayer& getPreviewPlayer() const noexcept { return previewPlayer; }

private:
    [[nodiscard]] HostedPlugin*       findPlugin (std::uint32_t id);
    [[nodiscard]] const HostedPlugin* findPlugin (std::uint32_t id) const;

    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList          knownList;

    std::vector<std::unique_ptr<HostedPlugin>>              plugins;
    std::vector<std::unique_ptr<juce::AudioPluginInstance>> instances;

    std::atomic<double> currentSampleRate { 48000.0 };
    std::atomic<int>    currentBlockSize  { 64 };

    std::uint32_t nextId { 1 };

    /** Serialises calls into hosted instances' processBlock / prepareToPlay /
     *  releaseResources between the audio thread (idle drive from
     *  PluginProcessor), host prepare/release callbacks, plugin load/unload,
     *  and the offline measurement renderer. */
    std::mutex processMutex;
    juce::AudioBuffer<float> idleScratch;
    juce::MidiBuffer         liveMidiScratch;

    /** When set, `processLiveBlock` skips driving the hosted plugin — used
     *  by MeasurePage while a measurement run is active and the user has
     *  "Mute output" enabled.  Default: false (unmuted) so hosted plugins
     *  like Kontakt receive processBlock() callbacks and initialize cleanly
     *  on load, and live audition/monitoring works out of the box. */
    std::atomic<bool> liveOutputMuted { false };

    /** Bit mask of host output channels to receive the plugin signal;
     *  see setLiveOutputChannelMask. */
    std::atomic<int>  liveChannelMask { 0b11 };

    PreviewAudioPlayer previewPlayer;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HostedPluginManager)
};

}  // namespace vstdelayest::hosting
