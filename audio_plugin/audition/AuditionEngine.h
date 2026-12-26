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
#include <optional>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Phrases.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::audition
{

/** Audio-thread sample-accurate phrase + click generator.
 *
 *  Message-thread setters update an `AuditionState` snapshot (under mutex);
 *  the audio thread reads a const reference each block, advances its sample
 *  counter, and emits two streams:
 *
 *    - MIDI: appended to the caller-supplied buffer with sample offsets
 *      inside the current block.  Forwarded to the hosted plugin by
 *      PluginProcessor::processBlock.
 *    - Click: a short sine burst summed into the caller-supplied audio
 *      output buffer at every beat boundary.
 *
 *  The applied `delayMs` shifts plugin MIDI relative to the click: a
 *  negative delay means the plugin's note-on lands earlier than the
 *  click (so on the user's DAW the track-delay slider compensates for
 *  the plugin's intrinsic latency). */
class AuditionEngine
{
public:
    /** How the engine's click + the hosted plugin map onto the two
     *  monitor channels.  PluginProcessor reads `monitorMode` every
     *  block to derive the channel mask handed to the hosted plugin's
     *  live-output mixer; the engine itself reads it to decide which
     *  channel(s) receive the click. */
    enum class MonitorMode
    {
        Overlay,                 ///< click + plugin both on L and R
        ClickLeftInstrumentRight,
        ClickRightInstrumentLeft,
    };

    AuditionEngine();

    // ── Message-thread setters ──────────────────────────────────────────────
    void setArticulation (const schemas::Articulation& art);
    void setPhrase       (Phrase phrase);
    void setBpm          (double bpm);
    void setDelayMs      (double delayMs);
    void setCountInBeats (int beats) noexcept
    {
        countInBeats.store (std::max (0, beats), std::memory_order_release);
    }
    [[nodiscard]] int getCountInBeats() const noexcept
    {
        return countInBeats.load (std::memory_order_acquire);
    }
    void setMonitorMode  (MonitorMode m) noexcept
    {
        monitorMode.store (m, std::memory_order_release);
    }
    [[nodiscard]] MonitorMode getMonitorMode() const noexcept
    {
        return monitorMode.load (std::memory_order_acquire);
    }
    void play            ();
    void pause           ();
    void rewind          ();

    /** Queue a panic (all-notes-off + all-sound-off + sustain-off on every
     *  MIDI channel) to be emitted on the next processBlock.  Used by the
     *  Audition page's Stop button so notes the patch was still holding
     *  release immediately instead of ringing on. */
    void allNotesOff     ();

    [[nodiscard]] bool   isPlaying() const noexcept { return playing.load (std::memory_order_acquire); }
    [[nodiscard]] double getDelayMs() const noexcept { return delayMs.load (std::memory_order_acquire); }
    [[nodiscard]] double getBpm()     const noexcept { return bpm    .load (std::memory_order_acquire); }

    // ── Audio-thread entry ──────────────────────────────────────────────────
    void processBlock (juce::AudioBuffer<float>& outBuffer,
                        juce::MidiBuffer&         midiOut,
                        double                    sampleRate);

private:
    // Atomic playback controls (read every block on the audio thread).
    std::atomic<bool>   playing       { false };
    std::atomic<double>     bpm           { 92.0 };
    std::atomic<double>     delayMs       { 0.0 };
    std::atomic<int>        countInBeats  { 4 };
    std::atomic<MonitorMode> monitorMode  { MonitorMode::Overlay };
    /** One-shot panic flag: set by `allNotesOff()`, cleared by the audio
     *  thread once the panic events have been emitted. */
    std::atomic<bool>   panicPending  { false };
    /** One-shot rewind flag: set by `rewind()`, cleared by the audio thread
     *  to reset loop position + re-arm prefix emission without allocating. */
    std::atomic<bool>   rewindPending { false };

    /** Immutable snapshot published from the message thread and read on the
     *  audio thread without copying vectors or strings.  Old snapshots stay
     *  alive in `retiredSnapshots` until the message thread observes
     *  `use_count() == 1`, guaranteeing the audio thread never frees memory. */
    struct Snapshot
    {
        Phrase                                phrase;
        std::vector<schemas::MidiPrefixEvent> prefixEvents;
        std::vector<schemas::ResetCc>         resetCcs;
        double                                settleMs               { 0.0 };
        std::int64_t                          generation             { 0 };
        std::int64_t                          articulationGeneration { 0 };
    };

    // Message-thread state & snapshot handoff (protected by stateMutex).
    std::mutex                                  stateMutex;
    Phrase                                      stagedPhrase;
    std::vector<schemas::MidiPrefixEvent>       stagedPrefixEvents;
    std::vector<schemas::ResetCc>               stagedResetCcs;
    double                                      stagedSettleMs             { 0.0 };
    std::int64_t                                nextGeneration             { 1 };
    std::int64_t                                nextArticulationGeneration { 1 };
    std::shared_ptr<const Snapshot>             publishedSnapshot;
    std::vector<std::shared_ptr<const Snapshot>> retiredSnapshots;

    // Audio-thread state (only touched in processBlock).
    std::int64_t                    lastGenerationSeen             { 0 };
    std::int64_t                    lastArticulationGenerationSeen { 0 };
    std::shared_ptr<const Snapshot> activeSnapshot;
    bool                            prefixEmitted      { false };

    /** Sample position within the current phrase loop.  Starts at
     *  `-countInBeats * samplesPerBeat` when armed so the user hears a
     *  4-beat count-in before beat 0 of the phrase (and negative track
     *  delays on beat 0 fire cleanly inside beat 4 of the count-in). */
    std::int64_t samplePosInLoop { 0 };
    /** Monotonic sample position used for bar-1 accented click tracking
     *  across phrase loops (independent of phrase loop length). */
    std::int64_t clickSamplePos  { 0 };
    /** Armed on construction, rewind, or articulation/length change so the
     *  next playback block initializes `samplePosInLoop` to `-countIn`. */
    bool         countInArmed    { true };
    /** True once the phrase has completed at least one full loop so
     *  negative-delay wrap from `iteration = -1` is active. */
    bool         hasLoopedOnce   { false };

    /** Number of samples to wait after the prefix has been emitted before
     *  the phrase starts playing.  Set to activeSnapshot->settleMs * sr
     *  the first time we leave the prefix branch. */
    std::int64_t settleSamplesRemaining { 0 };

    // ── Click synthesis ────────────────────────────────────────────────────
    int   clickRemainingSamples { 0 };
    int   clickPhase            { 0 };
    float clickFreqHz           { 1000.0f };
    float clickAmpScale         { 1.0f };

    void publishSnapshotLocked();
    void emitClick   (juce::AudioBuffer<float>& outBuffer,
                       int offsetInBlock,
                       int numSamples,
                       double sampleRate);
    void emitNote    (juce::MidiBuffer& midiOut, int sampleOffset, const PhraseEvent& e);
    void emitPrefix  (juce::MidiBuffer& midiOut, int sampleOffset, int numSamples, const Snapshot& snap);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AuditionEngine)
};

}  // namespace vstdelayest::audition
