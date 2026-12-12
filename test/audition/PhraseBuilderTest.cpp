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
// Coverage for PhraseBuilder — the audition page's bridge between
// per-session UI selections and the absolute-note phrase the engine
// plays back.  The audition engine no longer transposes phrases at
// playback time, so any positioning bug here will surface as wrong
// notes hitting the hosted plugin.

#include <algorithm>
#include <set>

#include <gtest/gtest.h>

#include <audio_plugin/audition/PhraseBuilder.h>
#include <audio_plugin/audition/Phrases.h>
#include <audio_plugin/schemas/Articulation.h>

using vstdelayest::audition::PhraseBuilderOptions;
using vstdelayest::audition::buildPhrase;
using vstdelayest::audition::suggestedBpmFor;
using vstdelayest::schemas::Articulation;
using vstdelayest::schemas::ArticulationType;
using vstdelayest::schemas::LegatoConfig;
using vstdelayest::schemas::PlayableRange;

namespace
{

/** Collect every note-on event in the phrase, in source order. */
std::vector<int> noteOnNotes (const vstdelayest::audition::Phrase& p)
{
    std::vector<int> out;
    for (const auto& e : p.events)
        if (e.noteOn)
            out.push_back (e.note);
    return out;
}

Articulation makeArticulation (ArticulationType type,
                                  int low = 60, int high = 84, int step = 3)
{
    Articulation a;
    a.name = "test";
    a.type = type;
    a.range = PlayableRange { low, high, step };
    return a;
}

}  // namespace

TEST (PhraseBuilder, RangeCentreModePlacesEverythingAtRangeCentre)
{
    const auto art = makeArticulation (ArticulationType::Short, 60, 84, 3);
    PhraseBuilderOptions opts;  // defaults to RangeCentre
    const auto p = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);
    ASSERT_FALSE (notes.empty());
    for (const auto n : notes)
        EXPECT_EQ (n, 72);  // (60 + 84) / 2
}

TEST (PhraseBuilder, SpecificNoteHonoursPickedNoteForShort)
{
    const auto art = makeArticulation (ArticulationType::Short, 48, 96, 2);
    PhraseBuilderOptions opts;
    opts.noteMode     = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote = 67;
    const auto p = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);
    ASSERT_FALSE (notes.empty());
    for (const auto n : notes)
        EXPECT_EQ (n, 67);
}

TEST (PhraseBuilder, WalkRangeShortVisitsEveryStepUpAndDown)
{
    const auto art = makeArticulation (ArticulationType::Short, 60, 72, 3);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::WalkRange;
    const auto p = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);

    // Up: 60,63,66,69,72.  Down (excluding repeated peak): 69,66,63,60.
    const std::vector<int> expected { 60, 63, 66, 69, 72, 69, 66, 63, 60 };
    EXPECT_EQ (notes, expected);
}

TEST (PhraseBuilder, WalkRangeSustainHasOneHeldNotePerStep)
{
    const auto art = makeArticulation (ArticulationType::Sustain, 60, 66, 3);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::WalkRange;
    const auto p = buildPhrase (art, opts);

    // Up: 60, 63, 66.  Down (excluding peak): 63, 60.  Each note has
    // exactly one note-on + one note-off, held for 3 of every 4 beats.
    const auto notes = noteOnNotes (p);
    EXPECT_EQ (notes, (std::vector<int> { 60, 63, 66, 63, 60 }));
    int noteOffs = 0;
    for (const auto& e : p.events)
        if (! e.noteOn) ++noteOffs;
    EXPECT_EQ (noteOffs, static_cast<int> (notes.size()));
}

TEST (PhraseBuilder, LegatoTwoNoteSlurUpUsesIntervalAndDirection)
{
    auto art = makeArticulation (ArticulationType::Legato, 60, 60, 1);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote = 60;
    opts.legatoPattern    = PhraseBuilderOptions::LegatoPattern::TwoNoteSlur;
    opts.legatoInterval   = 5;
    opts.legatoDirectionUp = true;
    const auto p = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);
    ASSERT_EQ (notes.size(), 2u);
    EXPECT_EQ (notes[0], 60);
    EXPECT_EQ (notes[1], 65);
}

TEST (PhraseBuilder, LegatoTwoNoteSlurDownNegatesInterval)
{
    auto art = makeArticulation (ArticulationType::Legato, 60, 60, 1);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote = 60;
    opts.legatoPattern    = PhraseBuilderOptions::LegatoPattern::TwoNoteSlur;
    opts.legatoInterval   = 5;
    opts.legatoDirectionUp = false;
    const auto p = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);
    ASSERT_EQ (notes.size(), 2u);
    EXPECT_EQ (notes[0], 60);
    EXPECT_EQ (notes[1], 55);
}

TEST (PhraseBuilder, LegatoSingleNoteDropsToSustainShape)
{
    auto art = makeArticulation (ArticulationType::Legato, 60, 60, 1);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote = 60;
    opts.legatoPattern = PhraseBuilderOptions::LegatoPattern::SingleNote;
    const auto p = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);
    // One note, one note-off — no slur partner.
    ASSERT_EQ (notes.size(), 1u);
    EXPECT_EQ (notes[0], 60);
    int noteOffs = 0;
    for (const auto& e : p.events)
        if (! e.noteOn) ++noteOffs;
    EXPECT_EQ (noteOffs, 1);
}

TEST (PhraseBuilder, VelocityFlowsThroughToEveryEvent)
{
    const auto art = makeArticulation (ArticulationType::Short, 60, 66, 3);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::WalkRange;
    opts.velocity = 42;
    const auto p = buildPhrase (art, opts);
    int countedOns = 0;
    for (const auto& e : p.events)
    {
        if (e.noteOn)
        {
            EXPECT_EQ (e.velocity, 42);
            ++countedOns;
        }
    }
    EXPECT_GT (countedOns, 0);
}

TEST (PhraseBuilder, ClampsNotesToZeroOneTwentySeven)
{
    Articulation a;
    a.name = "edge";
    a.type = ArticulationType::Short;
    a.range = PlayableRange { -10, 140, 5 };
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::WalkRange;
    const auto p = buildPhrase (a, opts);
    for (const auto& e : p.events)
    {
        EXPECT_GE (e.note, 0);
        EXPECT_LE (e.note, 127);
    }
}

TEST (PhraseBuilder, SuggestedBpmIsNinetyTwoForEveryType)
{
    EXPECT_DOUBLE_EQ (suggestedBpmFor (ArticulationType::Short),      92.0);
    EXPECT_DOUBLE_EQ (suggestedBpmFor (ArticulationType::Sustain),    92.0);
    EXPECT_DOUBLE_EQ (suggestedBpmFor (ArticulationType::FromPrefix), 92.0);
    EXPECT_DOUBLE_EQ (suggestedBpmFor (ArticulationType::Legato),     92.0);
}

TEST (PhraseBuilder, SustainTwoNoteSlurEmitsPartnerWithInterval)
{
    auto art = makeArticulation (ArticulationType::Sustain, 60, 60, 1);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote = 60;
    opts.legatoPattern    = PhraseBuilderOptions::LegatoPattern::TwoNoteSlur;
    opts.legatoInterval   = 1;
    opts.legatoDirectionUp = true;
    const auto p = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);
    ASSERT_EQ (notes.size(), 2u);
    EXPECT_EQ (notes[0], 60);
    EXPECT_EQ (notes[1], 61);  // 1 semitone up from the sustain note
}

TEST (PhraseBuilder, TwoNoteSlurAppliesPerEventDelayOffsetToPartner)
{
    auto art = makeArticulation (ArticulationType::Legato, 60, 60, 1);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote = 60;
    opts.legatoPattern   = PhraseBuilderOptions::LegatoPattern::TwoNoteSlur;
    opts.legatoInterval  = 2;
    opts.legatoDirectionUp = true;
    opts.note2DelayOffsetMs = 17.0;
    const auto p = buildPhrase (art, opts);

    // Note 1's note-on keeps delayOffsetMs == 0; Note 1's note-off and Note 2's
    // note-on/note-off all carry the Note-2 offset so Note 1 always overlaps
    // Note 2 by 0.5 beats to trigger a true legato transition regardless of
    // relative Note-1 / Note-2 delay offsets.
    for (const auto& e : p.events)
    {
        if (e.note == 60 && e.noteOn)
            EXPECT_DOUBLE_EQ (e.delayOffsetMs, 0.0);
        else if (e.note == 60 && ! e.noteOn)
            EXPECT_DOUBLE_EQ (e.delayOffsetMs, 17.0);
        else if (e.note == 62)
            EXPECT_DOUBLE_EQ (e.delayOffsetMs, 17.0);
    }
}

TEST (PhraseBuilder, SingleNotePatternIgnoresNote2DelayOffset)
{
    auto art = makeArticulation (ArticulationType::Sustain, 60, 60, 1);
    PhraseBuilderOptions opts;
    opts.noteMode = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote = 60;
    opts.legatoPattern = PhraseBuilderOptions::LegatoPattern::SingleNote;
    opts.note2DelayOffsetMs = 17.0;  // should not surface anywhere
    const auto p = buildPhrase (art, opts);
    for (const auto& e : p.events)
        EXPECT_DOUBLE_EQ (e.delayOffsetMs, 0.0);
}

TEST (PhraseBuilder, RandomModeStaysWithinPlayableRangeAndIsDeterministicForSeed)
{
    const auto art = makeArticulation (ArticulationType::Short, 55, 79, 6);
    PhraseBuilderOptions opts;
    opts.noteMode   = PhraseBuilderOptions::NoteMode::Random;
    opts.randomSeed = 12345u;

    const auto p1 = buildPhrase (art, opts);
    const auto p2 = buildPhrase (art, opts);

    const auto notes1 = noteOnNotes (p1);
    const auto notes2 = noteOnNotes (p2);
    ASSERT_GT (notes1.size(), 8u);
    EXPECT_EQ (notes1, notes2);

    std::set<int> uniqueNotes (notes1.begin(), notes1.end());
    EXPECT_GT (uniqueNotes.size(), 4u);
    for (const int n : notes1)
    {
        EXPECT_GE (n, 55);
        EXPECT_LE (n, 79);
    }
}

TEST (PhraseBuilder, RandomLegatoKeepsBothStartAndTargetWithinPlayableRange)
{
    const auto art = makeArticulation (ArticulationType::Legato, 55, 67, 6);

    for (const bool dirUp : { true, false })
    {
        PhraseBuilderOptions opts;
        opts.noteMode          = PhraseBuilderOptions::NoteMode::Random;
        opts.legatoPattern     = PhraseBuilderOptions::LegatoPattern::TwoNoteSlur;
        opts.legatoInterval    = 5;
        opts.legatoDirectionUp = dirUp;
        opts.randomSeed        = dirUp ? 42u : 99u;

        const auto p     = buildPhrase (art, opts);
        const auto notes = noteOnNotes (p);
        ASSERT_GE (notes.size(), 16u);
        ASSERT_EQ (notes.size() % 2u, 0u);

        const int expectedDelta = dirUp ? 5 : -5;
        for (std::size_t i = 0; i < notes.size(); i += 2)
        {
            const int start  = notes[i];
            const int target = notes[i + 1];
            EXPECT_GE (start,  55);
            EXPECT_LE (start,  67);
            EXPECT_GE (target, 55);
            EXPECT_LE (target, 67);
            EXPECT_EQ (target - start, expectedDelta);
        }
    }
}

TEST (PhraseBuilder, RandomLegatoClampsTargetWhenIntervalExceedsRange)
{
    const auto art = makeArticulation (ArticulationType::Legato, 60, 62, 1);
    PhraseBuilderOptions opts;
    opts.noteMode          = PhraseBuilderOptions::NoteMode::Random;
    opts.legatoPattern     = PhraseBuilderOptions::LegatoPattern::TwoNoteSlur;
    opts.legatoInterval    = 7;
    opts.legatoDirectionUp = true;
    opts.randomSeed        = 7u;

    const auto p     = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);
    ASSERT_GT (notes.size(), 0u);
    for (const int n : notes)
    {
        EXPECT_GE (n, 60);
        EXPECT_LE (n, 62);
    }
}

TEST (PhraseBuilder, TrillPressesTwoNotesInQuickSuccession)
{
    const auto art = makeArticulation (ArticulationType::Trill, 60, 72, 2);
    PhraseBuilderOptions opts;
    opts.noteMode          = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote      = 72;  // C5
    opts.legatoInterval    = 2;   // whole step -> D5 (74)
    opts.legatoDirectionUp = true;

    const auto p = buildPhrase (art, opts);
    ASSERT_EQ (p.events.size(), 4u);
    EXPECT_TRUE  (p.events[0].noteOn);
    EXPECT_EQ    (p.events[0].note, 72);
    EXPECT_DOUBLE_EQ (p.events[0].beats, 0.0);

    EXPECT_TRUE  (p.events[1].noteOn);
    EXPECT_EQ    (p.events[1].note, 74);
    EXPECT_GT    (p.events[1].beats, 0.0);
    EXPECT_LT    (p.events[1].beats, 0.1);  // pressed almost immediately after Note 1

    EXPECT_FALSE (p.events[2].noteOn);
    EXPECT_FALSE (p.events[3].noteOn);
    EXPECT_DOUBLE_EQ (p.events[2].beats, p.events[3].beats);
}
