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
#include "MidiLearn.h"

namespace vstdelayest::app
{

namespace
{
constexpr int kMidiLearnPollMs = 15;
}  // namespace

MidiLearn::~MidiLearn()
{
    if (isTimerRunning())
        stopTimer();
}

MidiLearn& MidiLearn::getInstance()
{
    static MidiLearn instance;
    return instance;
}

void MidiLearn::requestLearn (const void* tag, Callback cb)
{
    const bool hasCallback = (cb != nullptr);
    {
        std::scoped_lock lock (mutex);
        // Disarm first so an in-flight note-on can't race with replacing
        // the callback.
        learnState.store (kIdle, std::memory_order_release);
        callback = std::move (cb);
        owner    = hasCallback ? tag : nullptr;
        if (hasCallback)
            learnState.store (kArmed, std::memory_order_release);
    }

    if (juce::MessageManager::existsAndIsCurrentThread())
    {
        if (hasCallback)
            startTimer (kMidiLearnPollMs);
        else
            stopTimer();
    }
}

void MidiLearn::cancelLearn (const void* tag)
{
    bool cancelled = false;
    {
        std::scoped_lock lock (mutex);
        if (owner != tag)
            return;
        learnState.store (kIdle, std::memory_order_release);
        callback  = nullptr;
        owner     = nullptr;
        cancelled = true;
    }

    if (cancelled && juce::MessageManager::existsAndIsCurrentThread())
        stopTimer();
}

void MidiLearn::feedNoteOn (int noteNumber) noexcept
{
    if (noteNumber < 0 || noteNumber > 127)
        return;

    // Single atomic CAS: succeeds only if currently armed, atomically
    // transitioning kArmed -> noteNumber with zero locks and zero heap
    // allocations.
    int expected = kArmed;
    learnState.compare_exchange_strong (expected, noteNumber,
                                        std::memory_order_acq_rel,
                                        std::memory_order_acquire);
}

void MidiLearn::timerCallback()
{
    dispatchPending();
}

void MidiLearn::dispatchPending()
{
    const int state = learnState.load (std::memory_order_acquire);
    if (state == kArmed)
        return;

    if (state == kIdle)
    {
        stopTimer();
        return;
    }

    // state holds a captured MIDI note (0..127).  Atomically reset to kIdle
    // only if it still holds `state` (so a concurrent requestLearn is never
    // clobbered).
    int expected = state;
    if (! learnState.compare_exchange_strong (expected, kIdle,
                                              std::memory_order_acq_rel,
                                              std::memory_order_acquire))
        return;

    stopTimer();

    Callback cb;
    {
        std::scoped_lock lock (mutex);
        cb    = std::move (callback);
        owner = nullptr;
    }

    if (cb != nullptr)
        cb (state);
}

}  // namespace vstdelayest::app
