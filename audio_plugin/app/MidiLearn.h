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
#include <functional>
#include <mutex>

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

namespace vstdelayest::app
{

/** Process-wide one-shot MIDI Learn coordinator.
 *
 *  UI widgets call `requestLearn(callback)` when the user clicks a Learn
 *  button.  PluginProcessor::processBlock calls `feedNoteOn(note)` for
 *  every note-on it sees; the first one atomically captures the note with
 *  zero locks and zero heap allocations on the audio thread, and a
 *  message-thread timer delivers it to the callback exactly once.
 *
 *  A singleton because there is only ever one user, and threading the
 *  registry through every page → widget would force an intrusive refactor
 *  for a UI affordance that lives on a single picker. */
class MidiLearn : private juce::Timer
{
public:
    static MidiLearn& getInstance();

    using Callback = std::function<void (int /*noteNumber*/)>;

    /** Register @a cb to fire on the next note-on, replacing any previous
     *  pending request.  @a tag identifies the requester so the same widget
     *  can call `cancelLearn(tag)` without stomping on another widget's
     *  pending request. */
    void requestLearn (const void* tag, Callback cb);

    /** Drop the pending callback if and only if it was registered with
     *  @a tag.  Safe to call from any thread; the actual fire still happens
     *  on the message thread. */
    void cancelLearn (const void* tag);

    /** Audio-thread entry point.  Lock-free and allocation-free: atomically
     *  captures the first note-on while armed so the message-thread timer
     *  can invoke the callback once. */
    void feedNoteOn (int noteNumber) noexcept;

    [[nodiscard]] bool hasPendingLearn() const noexcept
    {
        return learnState.load (std::memory_order_acquire) == kArmed;
    }

    /** Deliver any audio-thread-captured note to the registered callback on
     *  the message thread.  Called periodically by the internal timer while
     *  armed; also callable directly on the message thread (e.g. in tests). */
    void dispatchPending();

private:
    static constexpr int kIdle  = -2;
    static constexpr int kArmed = -1;

    MidiLearn() = default;
    ~MidiLearn() override;

    void timerCallback() override;

    /** Single-atomic state machine touched by both audio and message threads:
     *    kIdle (-2)   : not armed, no note captured
     *    kArmed (-1)  : armed, waiting for the next audio-thread note-on
     *    0 .. 127     : captured note number awaiting message-thread delivery */
    std::atomic<int> learnState { kIdle };

    /** Message-/non-audio-thread-only guard for `callback` and `owner`.
     *  NEVER locked on the audio thread. */
    std::mutex  mutex;
    Callback    callback;
    const void* owner { nullptr };
};

}  // namespace vstdelayest::app
