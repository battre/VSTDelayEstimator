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

#include <juce_audio_basics/juce_audio_basics.h>

namespace vstdelayest::hosting
{

/** Thread-safe, host-routed audio preview player mixed into
 *  `PluginProcessor::processBlock`.
 *
 *  Replaces the private `juce::AudioDeviceManager` instances that
 *  `ChecksPage` and `CellInspectorWindow` previously opened, which fail
 *  silently under exclusive ASIO / WASAPI when running as a DAW VST3.
 *
 *  Threading:
 *    - `playBuffer`, `stop`, `setPositionSeconds`: message thread.
 *    - `prepareToPlay`, `releaseResources`: host audio lifecycle.
 *    - `processBlock`: audio thread (try-lock only, zero heap allocation,
 *      zero heap deallocation — retired clips are freed on the message thread).
 *    - `isPlaying`, `getPositionSeconds`: lock-free, safe from any thread. */
class PreviewAudioPlayer
{
public:
    struct PlayOptions
    {
        double sampleRate       { 48000.0 };
        double startSeconds     { 0.0 };
        bool   loop             { false };
        /** Optional sub-region loop in source seconds.  Honoured when
         *  `loop == true` and `loopEndSeconds > loopStartSeconds`;
         *  otherwise loops the entire clip `[0, length)`. */
        double loopStartSeconds { 0.0 };
        double loopEndSeconds   { 0.0 };
    };

    PreviewAudioPlayer() = default;
    ~PreviewAudioPlayer() = default;

    // ── Host audio-lifecycle callbacks ──────────────────────────────────────
    void prepareToPlay (double sampleRate, int /*blockSize*/) noexcept
    {
        if (sampleRate > 0.0)
            hostSampleRate.store (sampleRate, std::memory_order_release);
    }

    void releaseResources() noexcept {}

    [[nodiscard]] double getHostSampleRate() const noexcept
    {
        return hostSampleRate.load (std::memory_order_acquire);
    }

    // ── Message-thread controls ─────────────────────────────────────────────

    /** Start playing a copy of @a buffer attributed to @a ownerTag, replacing
     *  any previously playing clip. */
    void playBuffer (const void*                     ownerTag,
                     const juce::AudioBuffer<float>& buffer,
                     const PlayOptions&              options);

    /** Stop playback if @a ownerTag matches the active owner, or
     *  unconditionally when @a ownerTag is nullptr. */
    void stop (const void* ownerTag = nullptr);

    /** Seek within the active clip if @a ownerTag matches the active owner. */
    void setPositionSeconds (const void* ownerTag, double seconds);

    [[nodiscard]] bool   isPlaying          (const void* ownerTag) const noexcept;
    [[nodiscard]] double getPositionSeconds (const void* ownerTag) const noexcept;

    // ── Audio-thread entry ──────────────────────────────────────────────────

    /** Additively mix active preview audio into @a outBuffer, linearly
     *  resampling whenever the clip's sample rate differs from the host's. */
    void processBlock (juce::AudioBuffer<float>& outBuffer);

private:
    struct Clip
    {
        const void*              owner            { nullptr };
        juce::AudioBuffer<float> buffer;
        double                   sourceSampleRate { 48000.0 };
        bool                     loop             { false };
        double                   loopStartSample  { 0.0 };
        double                   loopEndSample    { 0.0 };
        std::uint64_t            generation       { 0 };
    };

    void reclaimRetiredLocked();

    std::atomic<double>      hostSampleRate { 48000.0 };
    std::atomic<const void*> currentOwner   { nullptr };
    std::atomic<bool>        playing        { false };
    std::atomic<double>      positionSec    { 0.0 };
    std::atomic<double>      pendingSeekSec { -1.0 };

    std::mutex                              clipMutex;
    std::shared_ptr<const Clip>             publishedClip;
    std::vector<std::shared_ptr<const Clip>> retiredClips;
    std::uint64_t                           nextGeneration { 1 };

    // Audio-thread-only state (only touched in processBlock).
    std::shared_ptr<const Clip> activeClip;
    std::uint64_t               lastGenerationSeen { 0 };
    double                      readPosSamples     { 0.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreviewAudioPlayer)
};

}  // namespace vstdelayest::hosting
