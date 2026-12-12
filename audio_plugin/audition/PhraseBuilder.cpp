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

constexpr int    kClampedLow  = 0;
constexpr int    kClampedHigh = 127;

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

/** The set of notes a phrase should play, in order.  Walk mode returns
 *  the full range up then down (minus the duplicated peak); RangeCentre
 *  returns a single note at the range midpoint; SpecificNote returns the
 *  user's pick clamped to 0..127; Random returns a sequence of random
 *  notes inside the playable range (for two-note slurs, constrained so
 *  both the start note and target note lie within [low, high]). */
std::vector<int> notesForOptions (const schemas::Articulation& art,
                                    const PhraseBuilderOptions& opts,
                                    bool isTwoNoteSlur)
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
            // Walk up then back down — skip the peak's duplicate so the
            // loop boundary doesn't double-trigger the highest note.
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
            if (isTwoNoteSlur)
            {
                const int interval = std::abs (opts.legatoInterval);
                if (opts.legatoDirectionUp)
                    validHi = hi - interval;
                else
                    validLo = lo + interval;
                if (validLo > validHi)
                {
                    // Range is narrower than the requested legato interval;
                    // fall back to full playable range (partner is also
                    // clamped to [lo, hi] in buildSlurPhrase).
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
                // Avoid immediate duplicate start notes when at least two
                // distinct pitches are available.
                if (validHi > validLo && pick == prev)
                    pick = dist (rng);
                notes.push_back (pick);
                prev = pick;
            }
            return notes;
        }

        case Mode::RangeCentre:
        default:
            return { rangeCentre (art.range) };
    }
}

/** Append one staccato hit (note-on + note-off) starting at @a startBeat,
 *  lasting @a holdBeats beats. */
void appendStaccato (Phrase& p, double startBeat, double holdBeats,
                       int note, int velocity)
{
    p.events.push_back ({ startBeat,                    true,  note, velocity });
    p.events.push_back ({ startBeat + holdBeats,        false, note, 0        });
}

Phrase buildShortPhrase (const schemas::Articulation& art,
                           const PhraseBuilderOptions& opts)
{
    Phrase p;
    p.name = "audition-short";
    const auto notes = notesForOptions (art, opts, /*isTwoNoteSlur*/ false);

    // One note per beat, 50 % duty cycle.  The loop wraps tightly at the
    // last note so single-note phrases re-trigger every beat instead of
    // sitting in 3 beats of silence per loop.
    constexpr double kBeatsPerNote = 1.0;
    constexpr double kHoldBeats    = 0.5;
    double t = 0.0;
    for (const auto note : notes)
    {
        appendStaccato (p, t, kHoldBeats, note, opts.velocity);
        t += kBeatsPerNote;
    }
    p.lengthBeats = std::max (1.0, t);
    return p;
}

/** "Single note" phrase — one held note per cell.  Used by both
 *  buildSustainPhrase and buildLegatoPhrase when the user picked
 *  SingleNote (or when there's no slur partner). */
Phrase buildSingleNotePhrase (const std::vector<int>& notes,
                                const PhraseBuilderOptions& opts,
                                const char* name)
{
    Phrase p;
    p.name = name;
    constexpr double kCellBeats = 4.0;
    constexpr double kHoldBeats = 3.0;
    double t = 0.0;
    for (const auto note : notes)
    {
        p.events.push_back ({ t,              true,  note, opts.velocity, 0.0 });
        p.events.push_back ({ t + kHoldBeats, false, note, 0,             0.0 });
        t += kCellBeats;
    }
    p.lengthBeats = std::max (kCellBeats, t);
    return p;
}

/** "Two-note slur" phrase — note A → note A±interval with a half-beat
 *  overlap.  Partner events carry `opts.note2DelayOffsetMs` so the user
 *  can audition different track-delay compensations for each leg of the
 *  slur.  Shared by sustain and legato builders. */
Phrase buildSlurPhrase (const std::vector<int>& notes,
                          const schemas::PlayableRange& range,
                          const PhraseBuilderOptions& opts,
                          const char* name)
{
    Phrase p;
    p.name = name;
    constexpr double kCellBeats   = 4.0;
    constexpr double kFirstHold   = 2.5;   // note-1 off at +2.5
    constexpr double kSecondStart = 2.0;   // note-2 on at +2.0 — 0.5-beat overlap
    constexpr double kSecondHold  = 1.5;   // note-2 off at +3.5

    const int interval = std::abs (opts.legatoInterval);
    const int delta    = opts.legatoDirectionUp ? interval : -interval;
    const double offs   = opts.note2DelayOffsetMs;

    const bool clampToRange = (opts.noteMode == PhraseBuilderOptions::NoteMode::Random);
    const int partnerLow    = clampToRange
                                  ? juce::jlimit (kClampedLow, kClampedHigh,
                                                  std::min (range.low, range.high))
                                  : kClampedLow;
    const int partnerHigh   = clampToRange
                                  ? juce::jlimit (kClampedLow, kClampedHigh,
                                                  std::max (range.low, range.high))
                                  : kClampedHigh;

    double t = 0.0;
    for (const auto note : notes)
    {
        const int partner = juce::jlimit (partnerLow, partnerHigh, note + delta);
        // Note 1 turns on at `t` (using master / Note-1 delay).
        // Note 2 turns on at `t + kSecondStart` shifted by `offs` (Note-2 delay).
        // Note 1's note-off ALSO carries `offs` so it is guaranteed to land
        // `kFirstHold - kSecondStart` (0.5 beats) AFTER Note 2's note-on
        // regardless of the relative Note-1 / Note-2 delay offsets or BPM —
        // ensuring the hosted instrument always sees a true legato overlap.
        p.events.push_back ({ t,                  true,  note,    opts.velocity, 0.0  });
        p.events.push_back ({ t + kSecondStart,   true,  partner, opts.velocity, offs });
        p.events.push_back ({ t + kFirstHold,     false, note,    0,             offs });
        p.events.push_back ({ t + kSecondStart + kSecondHold, false, partner, 0, offs });
        t += kCellBeats;
    }
    p.lengthBeats = std::max (kCellBeats, t);
    return p;
}

Phrase buildSustainPhrase (const schemas::Articulation& art,
                             const PhraseBuilderOptions& opts)
{
    using Pattern = PhraseBuilderOptions::LegatoPattern;
    const bool isSlur = (opts.legatoPattern == Pattern::TwoNoteSlur);
    const auto notes  = notesForOptions (art, opts, isSlur);
    if (isSlur)
        return buildSlurPhrase (notes, art.range, opts, "audition-sustain-slur");
    return buildSingleNotePhrase (notes, opts, "audition-sustain");
}

Phrase buildTrillPhrase (const schemas::Articulation& art,
                           const PhraseBuilderOptions& opts)
{
    Phrase p;
    p.name = "audition-trill";
    constexpr double kCellBeats   = 4.0;
    constexpr double kSecondDelay = 0.025;  // ~15 ms at 92 BPM
    constexpr double kHoldBeats   = 3.0;

    const auto notes   = notesForOptions (art, opts, /*isTwoNoteSlur*/ true);
    const int interval = std::abs (opts.legatoInterval);
    const int delta    = opts.legatoDirectionUp ? interval : -interval;

    const bool clampToRange = (opts.noteMode == PhraseBuilderOptions::NoteMode::Random);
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
        const int partner = juce::jlimit (partnerLow, partnerHigh, note + delta);
        p.events.push_back ({ t,                true,  note,    opts.velocity, 0.0 });
        p.events.push_back ({ t + kSecondDelay, true,  partner, opts.velocity, 0.0 });
        p.events.push_back ({ t + kHoldBeats,   false, note,    0,             0.0 });
        p.events.push_back ({ t + kHoldBeats,   false, partner, 0,             0.0 });
        t += kCellBeats;
    }
    p.lengthBeats = std::max (kCellBeats, t);
    return p;
}

Phrase buildLegatoPhrase (const schemas::Articulation& art,
                            const PhraseBuilderOptions& opts)
{
    using Pattern = PhraseBuilderOptions::LegatoPattern;
    const bool isSlur = (opts.legatoPattern != Pattern::SingleNote);
    const auto notes  = notesForOptions (art, opts, isSlur);
    if (! isSlur)
        return buildSingleNotePhrase (notes, opts, "audition-legato-single");
    return buildSlurPhrase (notes, art.range, opts, "audition-legato-slur");
}

}  // namespace

Phrase buildPhrase (const schemas::Articulation& art,
                     const PhraseBuilderOptions&  opts)
{
    using T = schemas::ArticulationType;
    switch (art.type)
    {
        case T::Short:      return buildShortPhrase   (art, opts);
        case T::Legato:     return buildLegatoPhrase  (art, opts);
        case T::Trill:      return buildTrillPhrase   (art, opts);
        case T::Sustain:
        case T::FromPrefix:
        default:            return buildSustainPhrase (art, opts);
    }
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
