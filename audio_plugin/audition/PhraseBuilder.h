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

#include <cstdint>

#include "Phrases.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::audition
{

/** Per-session UI selections that turn an articulation into a phrase.
 *  None of this is persisted — the audition tab is a scratchpad, not
 *  the analyzer's source of truth. */
struct PhraseBuilderOptions
{
    /** Which notes the phrase plays. */
    enum class NoteMode
    {
        RangeCentre,    ///< centred on (range.low + range.high) / 2
        SpecificNote,   ///< user-picked single MIDI note
        WalkRange,      ///< walk every note in the playable range, up then back down
        Random,         ///< random sequence of notes within the playable range
    };
    NoteMode      noteMode      { NoteMode::RangeCentre };
    int           specificNote  { 60 };
    int           velocity      { 100 };
    std::uint32_t randomSeed    { 0 };   ///< deterministic seed for NoteMode::Random

    /** Two-note pattern selector — applies to both Legato and Sustain
     *  articulations.  Short ignores this (it always plays staccato hits). */
    enum class LegatoPattern
    {
        SingleNote,     ///< one held note per cell (sustain shape)
        TwoNoteSlur,    ///< note → note ± interval with a half-beat overlap
    };
    LegatoPattern legatoPattern     { LegatoPattern::SingleNote };
    int           legatoInterval    { 2 };       ///< semitones; absolute magnitude used with direction
    bool          legatoDirectionUp { true };

    /** Extra ms added to the partner (note-2) events in a two-note slur.
     *  Lets the user audition different track-delay compensations for
     *  each leg of the slur (note 1 uses the engine's master delay
     *  directly; note 2 gets master + this offset).  Zero by default. */
    double note2DelayOffsetMs { 0.0 };
};

/** Build a loopable phrase for @a art using @a opts.  All notes come
 *  out as absolute MIDI numbers (clamped to 0..127); the engine plays
 *  them as-is and does not transpose. */
[[nodiscard]] Phrase buildPhrase (const schemas::Articulation& art,
                                    const PhraseBuilderOptions&  opts);

/** Tempo default that suits the time scales each articulation cares
 *  about: shorts at 120 BPM are crisp; sustains need slow tempos so a
 *  three-beat held note actually lasts long enough to settle; legato
 *  slurs need slow tempos so the half-beat overlap is audible. */
[[nodiscard]] double suggestedBpmFor (schemas::ArticulationType type) noexcept;

}  // namespace vstdelayest::audition
