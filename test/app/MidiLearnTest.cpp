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
#include <gtest/gtest.h>

#include <atomic>
#include <thread>

#include <juce_events/juce_events.h>

#include <audio_plugin/app/MidiLearn.h>

using vstdelayest::app::MidiLearn;

TEST (MidiLearn, AudioThreadFeedNoteOnDeliversOnceOnMessageThread)
{
    auto& learn = MidiLearn::getInstance();
    int tag = 0;

    int  capturedNote  = -1;
    int  callbackCount = 0;
    bool onMessageThread = false;

    learn.requestLearn (&tag, [&] (int note)
    {
        capturedNote    = note;
        ++callbackCount;
        onMessageThread = juce::MessageManager::existsAndIsCurrentThread();
    });

    EXPECT_TRUE (learn.hasPendingLearn());

    // Simulate audio thread feeding multiple note-ons; only the first wins.
    std::thread audioThread ([&learn]
    {
        learn.feedNoteOn (64);
        learn.feedNoteOn (67);
    });
    audioThread.join();

    // Disarmed immediately on the audio thread.
    EXPECT_FALSE (learn.hasPendingLearn());

    // Deliver the captured note on the message thread (same path as timerCallback).
    learn.dispatchPending();
    learn.dispatchPending();  // idempotent second call must not re-fire

    EXPECT_EQ (callbackCount, 1);
    EXPECT_EQ (capturedNote, 64);
    EXPECT_TRUE (onMessageThread);
}

TEST (MidiLearn, CancelLearnHonoursTagAndSuppressesDelivery)
{
    auto& learn = MidiLearn::getInstance();
    int ownerTag = 0;
    int otherTag = 0;
    int callbackCount = 0;

    learn.requestLearn (&ownerTag, [&] (int) { ++callbackCount; });
    EXPECT_TRUE (learn.hasPendingLearn());

    // Wrong tag must not cancel.
    learn.cancelLearn (&otherTag);
    EXPECT_TRUE (learn.hasPendingLearn());

    // Matching tag cancels cleanly.
    learn.cancelLearn (&ownerTag);
    EXPECT_FALSE (learn.hasPendingLearn());

    learn.feedNoteOn (60);
    learn.dispatchPending();

    EXPECT_EQ (callbackCount, 0);
}
