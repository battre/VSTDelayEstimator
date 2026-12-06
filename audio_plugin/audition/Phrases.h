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

#include <string>
#include <vector>

#include "../schemas/Articulation.h"

namespace vstdelayest::audition
{

/** One MIDI event inside a Phrase, scheduled in beats relative to the
 *  phrase's start.  All notes are absolute MIDI note numbers; tying
 *  phrase notes to the articulation's range happens at playback time
 *  in `Phrase::transposed()`. */
struct PhraseEvent
{
    double beats          { 0.0 };
    bool   noteOn         { true };
    int    note           { 60 };
    int    velocity       { 100 };

    /** Extra millisecond offset added to this event's scheduled sample
     *  on top of the engine's master `delayMs`.  Used by two-note slurs
     *  to give the partner note a different track-delay than the first
     *  note so the user can audition each leg's compensation separately.
     *  Zero for non-partner events. */
    double delayOffsetMs  { 0.0 };
};

/** A short loopable phrase used to audition one articulation against a
 *  metronome click.  All times are in beats; the audition engine
 *  converts to samples using the current BPM.
 *
 *  Phrase notes are written around C4 (note 60).  The audition engine
 *  transposes the whole pattern to land inside the articulation's
 *  playable range. */
struct Phrase
{
    std::string                  name;
    double                       lengthBeats { 4.0 };
    std::vector<PhraseEvent>     events;

    /** Return a copy of this phrase shifted so its notes land at or near
     *  @a centreNote.  Useful for fitting the phrase into an articulation's
     *  playable range. */
    [[nodiscard]] Phrase transposed (int centreNote) const;
};

/** Pick a sensible built-in phrase for @a type.  Phrases are designed to
 *  exercise the metric the analyzer cares about for each articulation:
 *
 *    Short      — repeated single notes on every beat
 *    Sustain    — held notes spanning two beats with a one-beat gap
 *    Legato     — pairs of overlapping notes simulating a slur
 *    FromPrefix — same as Sustain (the prefix is what differs in the
 *                  articulation, not the phrase shape) */
[[nodiscard]] Phrase defaultPhraseFor (schemas::ArticulationType type);

}  // namespace vstdelayest::audition
