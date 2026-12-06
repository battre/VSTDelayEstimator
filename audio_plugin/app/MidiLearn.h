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

namespace vstdelayest::app
{

/** Process-wide one-shot MIDI Learn coordinator.
 *
 *  UI widgets call `requestLearn(callback)` when the user clicks a Learn
 *  button.  PluginProcessor::processBlock calls `feedNoteOn(note)` for
 *  every note-on it sees; the first one consumes the pending callback,
 *  invokes it on the message thread, and clears the request.
 *
 *  A singleton because there is only ever one user, and threading the
 *  registry through every page → widget would force an intrusive refactor
 *  for a UI affordance that lives on a single picker. */
class MidiLearn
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

    /** Audio-thread entry point.  Stashes the note number and posts a
     *  message-thread call that runs the callback exactly once. */
    void feedNoteOn (int noteNumber);

    [[nodiscard]] bool hasPendingLearn() const noexcept
    {
        return pending.load (std::memory_order_acquire);
    }

private:
    MidiLearn() = default;

    std::atomic<bool> pending { false };
    std::mutex        mutex;
    Callback          callback;
    const void*       owner { nullptr };
};

}  // namespace vstdelayest::app
