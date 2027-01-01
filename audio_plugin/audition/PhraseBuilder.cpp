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
#include "PhraseBuilder.h"

#include <algorithm>
#include <random>

#include <juce_audio_basics/juce_audio_basics.h>

namespace vstdelayest::audition
{

namespace
{

constexpr int    kClampedLow     = 0;
constexpr int    kClampedHigh    = 127;
constexpr double kNonLegatoDuty  = 0.80;

// Full 8-note major scale runs (16 steps total = exact 4/4 bar alignment for all speeds):
//   Ascending:  C  D  E  F  G  A  B  C' -> offsets 0, 2, 4, 5, 7, 9, 11, 12
//   Descending: C' B  A  G  F  E  D  C  -> offsets 12, 11, 9, 7, 5, 4, 2, 0
// The 8th note of each run uses an 80% gate so the 1st note of the next run
// triggers cleanly as a fresh attack on beat 1.
constexpr int kAscScaleOffsets[8]  = { 0, 2, 4, 5, 7, 9, 11, 12 };
constexpr int kDescScaleOffsets[8] = { 12, 11, 9, 7, 5, 4, 2, 0 };

/** Walk the range from low to high in `step` increments, returning each
 *  MIDI note clamped to 0..127.  Always returns at least one note; if
 *  `step <= 0` we treat the range as a single point at `low`. */
std::vector<int> expandRange (const schemas::PlayableRange& r)
{
    std::vector<int> notes;
    const int lo = std::min (r.low, r.high);
    const int hi = std::max (r.low, r.high);
    const int step = r.step > 0 ? r.step : 1;
    for (int n = lo; n <= hi; n += step)
        notes.push_back (juce::jlimit (kClampedLow, kClampedHigh, n));
    if (notes.empty())
        notes.push_back (juce::jlimit (kClampedLow, kClampedHigh, r.low));
    return notes;
}

int rangeCentre (const schemas::PlayableRange& r) noexcept
{
    return juce::jlimit (kClampedLow, kClampedHigh, (r.low + r.high) / 2);
}

/** The set of notes a non-scale phrase should play, in order. */
std::vector<int> notesForOptions (const schemas::Articulation& art,
                                    const PhraseBuilderOptions& opts,
                                    bool constrainForTrillPartner)
{
    using Mode = PhraseBuilderOptions::NoteMode;
    switch (opts.noteMode)
    {
        case Mode::SpecificNote:
            return { juce::jlimit (kClampedLow, kClampedHigh, opts.specificNote) };

        case Mode::WalkRange:
        {
            auto up = expandRange (art.range);
            if (up.size() <= 1)
                return up;
            std::vector<int> trip = up;
            trip.reserve (up.size() * 2 - 1);
            for (auto it = up.rbegin() + 1; it != up.rend(); ++it)
                trip.push_back (*it);
            return trip;
        }

        case Mode::Random:
        {
            const int lo = juce::jlimit (kClampedLow, kClampedHigh,
                                         std::min (art.range.low, art.range.high));
            const int hi = juce::jlimit (kClampedLow, kClampedHigh,
                                         std::max (art.range.low, art.range.high));
            int validLo = lo;
            int validHi = hi;
            if (constrainForTrillPartner)
            {
                const int interval = std::abs (opts.legatoInterval);
                if (opts.legatoDirectionUp)
                    validHi = hi - interval;
                else
                    validLo = lo + interval;
                if (validLo > validHi)
                {
                    validLo = lo;
                    validHi = hi;
                }
            }

            constexpr int kRandomNoteCount = 32;
            const std::uint32_t seed = opts.randomSeed != 0 ? opts.randomSeed : 0x9e3779b9u;
            std::mt19937 rng (seed);
            std::uniform_int_distribution<int> dist (validLo, validHi);

            std::vector<int> notes;
            notes.reserve (kRandomNoteCount);
            int prev = -1;
            for (int i = 0; i < kRandomNoteCount; ++i)
            {
                int pick = dist (rng);
                if (validHi > validLo && pick == prev)
                    pick = dist (rng);
                notes.push_back (pick);
                prev = pick;
            }
            return notes;
        }

        case Mode::RangeCentre:
        case Mode::Scale:
        case Mode::ScaleLegato:
        default:
            return { rangeCentre (art.range) };
    }
}

int clampScaleNote (int note, const schemas::PlayableRange& range) noexcept
{
    const int lo = juce::jlimit (kClampedLow, kClampedHigh, std::min (range.low, range.high));
    const int hi = juce::jlimit (kClampedLow, kClampedHigh, std::max (range.low, range.high));
    return juce::jlimit (lo, hi, note);
}

/** Non-legato major scale: 8 notes up (C..C') + 8 notes down (C'..C),
 *  each note lasting 80% of the step so every note is an attack note. */
Phrase buildScaleNonLegatoPhrase (const schemas::Articulation& art,
                                    const PhraseBuilderOptions& opts,
                                    double stepBeats,
                                    const char* name)
{
    Phrase p;
    p.name = name;
    const auto [minRoot, maxRoot] = validScaleRootRange (art.range);
    const int root = juce::jlimit (minRoot, maxRoot, opts.scaleRootNote);
    // On Half/Whole non-legato scales (slow sustains / legato attacks), leave
    // a wider 30% release gap so orchestral release tails clear before the
    // next attack instead of bleeding into the following beat.
    const double duty      = (stepBeats >= 2.0) ? 0.70 : kNonLegatoDuty;
    const double holdBeats = stepBeats * duty;

    for (int i = 0; i < 8; ++i)
    {
        const double t = static_cast<double> (i) * stepBeats;
        const int note = clampScaleNote (root + kAscScaleOffsets[i], art.range);
        p.events.push_back ({ t,              true,  note, opts.velocity, 0.0 });
        p.events.push_back ({ t + holdBeats,  false, note, 0,             0.0 });
    }
    for (int i = 0; i < 8; ++i)
    {
        const double t = static_cast<double> (8 + i) * stepBeats;
        const int note = clampScaleNote (root + kDescScaleOffsets[i], art.range);
        p.events.push_back ({ t,              true,  note, opts.velocity, 0.0 });
        p.events.push_back ({ t + holdBeats,  false, note, 0,             0.0 });
    }
    p.lengthBeats = 16.0 * stepBeats;
    return p;
}

/** Legato major scale: 8 notes up (C..C') + 8 notes down (C'..C).
 *  Note 1 of each 8-note run uses Attack delay (`delayOffsetMs = 0`);
 *  notes 2-8 use Transition delay (`delayOffsetMs = opts.note2DelayOffsetMs`),
 *  with notes 1-7 overlapping into the next note and note 8 using an 80% gate
 *  so note 1 of the next run triggers as a fresh attack on beat 1. */
Phrase buildScaleLegatoPhrase (const schemas::Articulation& art,
                                 const PhraseBuilderOptions& opts,
                                 double stepBeats)
{
    Phrase p;
    p.name = "audition-legato-scale";
    const auto [minRoot, maxRoot] = validScaleRootRange (art.range);
    const int root = juce::jlimit (minRoot, maxRoot, opts.scaleRootNote);
    const double overlapBeats = std::min (0.15, 0.15 * stepBeats);
    const double offs         = opts.note2DelayOffsetMs;

    auto emitRun = [&] (const int (&offsets)[8], int startStep)
    {
        for (int i = 0; i < 8; ++i)
        {
            const double tStart = static_cast<double> (startStep + i) * stepBeats;
            const int note = clampScaleNote (root + offsets[i], art.range);
            const double onOffs = (i == 0) ? 0.0 : offs;
            p.events.push_back ({ tStart, true, note, opts.velocity, onOffs });

            if (i < 7)
            {
                // Release slightly after the next note-on (with the same offset
                // as the next note-on) to guarantee legato overlap regardless
                // of Attack vs. Transition delay difference.
                const double tNext = static_cast<double> (startStep + i + 1) * stepBeats;
                p.events.push_back ({ tNext + overlapBeats, false, note, 0, offs });
            }
            else
            {
                // 8th note: 80% gate so note 1 of the next run lands as a fresh
                // attack note on beat 1.
                p.events.push_back ({ tStart + stepBeats * kNonLegatoDuty, false, note, 0, offs });
            }
        }
    };

    emitRun (kAscScaleOffsets,  0);
    emitRun (kDescScaleOffsets, 8);
    p.lengthBeats = 16.0 * stepBeats;
    return p;
}

/** Non-legato attack phrase (80% duty cycle) at @a stepBeats per note. */
Phrase buildAttackSequencePhrase (const std::vector<int>& notes,
                                    const PhraseBuilderOptions& opts,
                                    double stepBeats,
                                    const char* name)
{
    Phrase p;
    p.name = name;
    const double holdBeats = stepBeats * kNonLegatoDuty;
    double t = 0.0;
    for (const auto note : notes)
    {
        p.events.push_back ({ t,             true,  note, opts.velocity, 0.0 });
        p.events.push_back ({ t + holdBeats, false, note, 0,             0.0 });
        t += stepBeats;
    }
    p.lengthBeats = std::max (stepBeats, t);
    return p;
}

Phrase buildTrillPhrase (const schemas::Articulation& art,
                           const PhraseBuilderOptions& opts,
                           double stepBeats)
{
    Phrase p;
    p.name = "audition-trill";
    const double kSecondDelay = std::min (0.025, 0.1 * stepBeats);
    const double duty         = (stepBeats >= 2.0) ? 0.70 : kNonLegatoDuty;
    const double holdBeats    = stepBeats * duty;

    const int interval = std::abs (opts.legatoInterval);
    const int delta    = opts.legatoDirectionUp ? interval : -interval;

    std::vector<int> notes;
    if (opts.noteMode == PhraseBuilderOptions::NoteMode::Scale
        || opts.noteMode == PhraseBuilderOptions::NoteMode::ScaleLegato)
    {
        const auto [minRoot, maxRoot] = validScaleRootRange (art.range);
        const int root = juce::jlimit (minRoot, maxRoot, opts.scaleRootNote);
        notes.reserve (16);
        for (int i = 0; i < 8; ++i)
            notes.push_back (clampScaleNote (root + kAscScaleOffsets[i], art.range));
        for (int i = 0; i < 8; ++i)
            notes.push_back (clampScaleNote (root + kDescScaleOffsets[i], art.range));
    }
    else
    {
        notes = notesForOptions (art, opts, /*constrainForTrillPartner*/ true);
    }

    const bool clampToRange = (opts.noteMode == PhraseBuilderOptions::NoteMode::Random
                               || opts.noteMode == PhraseBuilderOptions::NoteMode::Scale
                               || opts.noteMode == PhraseBuilderOptions::NoteMode::ScaleLegato);
    const int partnerLow    = clampToRange
                                  ? juce::jlimit (kClampedLow, kClampedHigh,
                                                  std::min (art.range.low, art.range.high))
                                  : kClampedLow;
    const int partnerHigh   = clampToRange
                                  ? juce::jlimit (kClampedLow, kClampedHigh,
                                                  std::max (art.range.low, art.range.high))
                                  : kClampedHigh;

    double t = 0.0;
    for (const auto note : notes)
    {
        int partner = juce::jlimit (partnerLow, partnerHigh, note + delta);
        if (partner == note)
            partner = juce::jlimit (partnerLow, partnerHigh, note - delta);
        p.events.push_back ({ t,                true,  note,    opts.velocity, 0.0 });
        p.events.push_back ({ t + kSecondDelay, true,  partner, opts.velocity, 0.0 });
        p.events.push_back ({ t + holdBeats,    false, note,    0,             0.0 });
        p.events.push_back ({ t + holdBeats,    false, partner, 0,             0.0 });
        t += stepBeats;
    }
    p.lengthBeats = std::max (stepBeats, t);
    return p;
}

}  // namespace

double beatsPerNote (PhraseBuilderOptions::NoteSpeed speed) noexcept
{
    using S = PhraseBuilderOptions::NoteSpeed;
    switch (speed)
    {
        case S::Eighth:  return 0.5;
        case S::Quarter: return 1.0;
        case S::Half:    return 2.0;
        case S::Whole:   return 4.0;
    }
    return 1.0;
}

std::pair<int, int> validScaleRootRange (const schemas::PlayableRange& range) noexcept
{
    const int lo = juce::jlimit (kClampedLow, kClampedHigh, std::min (range.low, range.high));
    const int hi = juce::jlimit (kClampedLow, kClampedHigh, std::max (range.low, range.high));
    const int maxRoot = std::max (lo, hi - 12);
    return { lo, maxRoot };
}

int defaultScaleRoot (const schemas::PlayableRange& range) noexcept
{
    const auto [minRoot, maxRoot] = validScaleRootRange (range);
    const int mid = (minRoot + maxRoot) / 2;
    int bestC = -1;
    int bestDist = 1000;
    for (int n = minRoot; n <= maxRoot; ++n)
    {
        if (n % 12 == 0)
        {
            const int d = std::abs (n - mid);
            if (d < bestDist)
            {
                bestDist = d;
                bestC    = n;
            }
        }
    }
    return bestC >= 0 ? bestC : mid;
}

Phrase buildPhrase (const schemas::Articulation& art,
                     const PhraseBuilderOptions&  opts)
{
    using T = schemas::ArticulationType;
    using M = PhraseBuilderOptions::NoteMode;
    const double stepBeats = beatsPerNote (opts.noteSpeed);

    if (art.type == T::Trill)
        return buildTrillPhrase (art, opts, stepBeats);

    if (art.type == T::Legato && opts.noteMode == M::ScaleLegato)
        return buildScaleLegatoPhrase (art, opts, stepBeats);

    if (opts.noteMode == M::Scale || opts.noteMode == M::ScaleLegato)
    {
        const char* name = (art.type == T::Short)
                               ? "audition-short-scale"
                               : (art.type == T::Legato ? "audition-legato-scale-detached"
                                                        : "audition-sustain-scale");
        return buildScaleNonLegatoPhrase (art, opts, stepBeats, name);
    }

    const auto notes = notesForOptions (art, opts, /*constrainForTrillPartner*/ false);
    const char* name = (art.type == T::Short)
                           ? "audition-short"
                           : (art.type == T::Legato ? "audition-legato-attack"
                                                    : "audition-sustain");
    return buildAttackSequencePhrase (notes, opts, stepBeats, name);
}

double suggestedBpmFor (schemas::ArticulationType /*type*/) noexcept
{
    // Same default for every articulation — auditioning at one tempo
    // makes it easier to compare timing across articulations.  The
    // AuditionPage only seeds the slider with this on first construction;
    // switching articulation does not overwrite the user's pick.
    return 92.0;
}

}  // namespace vstdelayest::audition
