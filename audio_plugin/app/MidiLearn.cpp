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

#include <juce_events/juce_events.h>

namespace vstdelayest::app
{

MidiLearn& MidiLearn::getInstance()
{
    static MidiLearn instance;
    return instance;
}

void MidiLearn::requestLearn (const void* tag, Callback cb)
{
    {
        std::scoped_lock lock (mutex);
        callback = std::move (cb);
        owner    = tag;
    }
    pending.store (callback != nullptr, std::memory_order_release);
}

void MidiLearn::cancelLearn (const void* tag)
{
    std::scoped_lock lock (mutex);
    if (owner != tag)
        return;
    callback = nullptr;
    owner    = nullptr;
    pending.store (false, std::memory_order_release);
}

void MidiLearn::feedNoteOn (int noteNumber)
{
    if (! pending.load (std::memory_order_acquire))
        return;

    Callback cb;
    {
        std::scoped_lock lock (mutex);
        if (callback == nullptr)
            return;
        cb = std::move (callback);
        owner = nullptr;
        pending.store (false, std::memory_order_release);
    }

    juce::MessageManager::callAsync ([callbackForUi = std::move (cb), noteNumber]
    {
        callbackForUi (noteNumber);
    });
}

}  // namespace vstdelayest::app
