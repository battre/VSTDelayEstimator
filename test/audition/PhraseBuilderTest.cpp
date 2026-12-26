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

TEST (PhraseBuilder, NoteSpeedControlsStepLengthAndEightyPercentDutyCycle)
{
    auto art = makeArticulation (ArticulationType::Short, 60, 60, 1);
    using Speed = PhraseBuilderOptions::NoteSpeed;
    const std::pair<Speed, double> cases[] = {
        { Speed::Eighth,  0.5 },
        { Speed::Quarter, 1.0 },
        { Speed::Half,    2.0 },
        { Speed::Whole,   4.0 },
    };
    for (const auto& [spd, expectedStep] : cases)
    {
        PhraseBuilderOptions opts;
        opts.noteMode     = PhraseBuilderOptions::NoteMode::SpecificNote;
        opts.specificNote = 60;
        opts.noteSpeed    = spd;
        const auto p = buildPhrase (art, opts);
        EXPECT_DOUBLE_EQ (p.lengthBeats, expectedStep);
        ASSERT_EQ (p.events.size(), 2u);
        EXPECT_TRUE (p.events[0].noteOn);
        EXPECT_DOUBLE_EQ (p.events[0].beats, 0.0);
        EXPECT_FALSE (p.events[1].noteOn);
        EXPECT_NEAR (p.events[1].beats, expectedStep * 0.80, 1e-6);
    }
}

TEST (PhraseBuilder, ScaleLegatoBuildsUpRestDownRestWithAttackAndTransitionOffsets)
{
    auto art = makeArticulation (ArticulationType::Legato, 48, 84, 1);
    PhraseBuilderOptions opts;
    opts.noteMode           = PhraseBuilderOptions::NoteMode::ScaleLegato;
    opts.scaleRootNote      = 60;  // C4
    opts.noteSpeed          = PhraseBuilderOptions::NoteSpeed::Eighth;  // 0.5 beat/step
    opts.note2DelayOffsetMs = -80.0;

    const auto p = buildPhrase (art, opts);
    // 16 steps * 0.5 beats = 8.0 beats (2 bars of 4/4).
    EXPECT_DOUBLE_EQ (p.lengthBeats, 8.0);

    const std::vector<int> expectedNotes = {
        60, 62, 64, 65, 67, 69, 71, 72,  // C4..C5 (steps 0..7; note 8 has 80% gate)
        72, 71, 69, 67, 65, 64, 62, 60   // C5..C4 (steps 8..15; note 8 has 80% gate)
    };
    const auto notes = noteOnNotes (p);
    EXPECT_EQ (notes, expectedNotes);

    // Check note-on beat positions & attack vs transition delay offsets.
    std::vector<vstdelayest::audition::PhraseEvent> ons;
    for (const auto& e : p.events)
        if (e.noteOn) ons.push_back (e);
    ASSERT_EQ (ons.size(), 16u);

    for (std::size_t i = 0; i < 8; ++i)
    {
        EXPECT_DOUBLE_EQ (ons[i].beats, static_cast<double> (i) * 0.5);
        EXPECT_DOUBLE_EQ (ons[i].delayOffsetMs, (i == 0) ? 0.0 : -80.0);
    }
    for (std::size_t i = 0; i < 8; ++i)
    {
        EXPECT_DOUBLE_EQ (ons[8 + i].beats, static_cast<double> (8 + i) * 0.5);
        EXPECT_DOUBLE_EQ (ons[8 + i].delayOffsetMs, (i == 0) ? 0.0 : -80.0);
    }
}

TEST (PhraseBuilder, ScaleNonLegatoUsesEightyPercentGateAndZeroOffset)
{
    auto art = makeArticulation (ArticulationType::Sustain, 48, 84, 1);
    PhraseBuilderOptions opts;
    opts.noteMode           = PhraseBuilderOptions::NoteMode::Scale;
    opts.scaleRootNote      = 60;
    opts.noteSpeed          = PhraseBuilderOptions::NoteSpeed::Quarter;
    opts.note2DelayOffsetMs = -50.0;  // must be ignored for non-legato scale

    const auto p = buildPhrase (art, opts);
    EXPECT_DOUBLE_EQ (p.lengthBeats, 16.0);
    EXPECT_EQ (noteOnNotes (p).size(), 16u);
    for (const auto& e : p.events)
        EXPECT_DOUBLE_EQ (e.delayOffsetMs, 0.0);
}

TEST (PhraseBuilder, ValidScaleRootRangeAndDefaultRootFitOneOctave)
{
    const PlayableRange r { 55, 84, 1 };  // G3..C6
    const auto [lo, hi] = vstdelayest::audition::validScaleRootRange (r);
    EXPECT_EQ (lo, 55);
    EXPECT_EQ (hi, 72);  // C5 + 12 = C6 (84)
    const int defRoot = vstdelayest::audition::defaultScaleRoot (r);
    EXPECT_GE (defRoot, lo);
    EXPECT_LE (defRoot, hi);
    EXPECT_EQ (defRoot % 12, 0);  // prefers a C (C4 = 60)
}

TEST (PhraseBuilder, LegatoSpecificNoteDropsToAttackOnlyShape)
{
    auto art = makeArticulation (ArticulationType::Legato, 60, 60, 1);
    PhraseBuilderOptions opts;
    opts.noteMode     = PhraseBuilderOptions::NoteMode::SpecificNote;
    opts.specificNote = 60;
    const auto p = buildPhrase (art, opts);
    const auto notes = noteOnNotes (p);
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
