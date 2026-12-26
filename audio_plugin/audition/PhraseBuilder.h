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
    /** Note speed (duration of one note step in beats). */
    enum class NoteSpeed
    {
        Eighth,   ///< 0.5 beats (eighth notes)
        Quarter,  ///< 1.0 beat  (quarter notes)
        Half,     ///< 2.0 beats (half notes)
        Whole,    ///< 4.0 beats (whole / full notes)
    };
    NoteSpeed noteSpeed { NoteSpeed::Quarter };

    /** Which notes / pattern the phrase plays. */
    enum class NoteMode
    {
        RangeCentre,    ///< centred on (range.low + range.high) / 2
        SpecificNote,   ///< user-picked single MIDI note
        WalkRange,      ///< walk every note in the playable range, up then back down
        Random,         ///< random sequence of notes within the playable range
        Scale,          ///< non-legato major scale up & down (80% gate, attack notes only)
        ScaleLegato,    ///< legato major scale up & down (note 1 = attack, notes 2-7 = transition)
    };
    NoteMode      noteMode      { NoteMode::RangeCentre };
    int           specificNote  { 60 };
    int           scaleRootNote { 60 };  ///< root MIDI note for Scale / ScaleLegato
    int           velocity      { 100 };
    std::uint32_t randomSeed    { 0 };   ///< deterministic seed for NoteMode::Random

    /** Trill partner interval / direction (used for ArticulationType::Trill). */
    int           legatoInterval    { 2 };
    bool          legatoDirectionUp { true };

    /** Extra ms added to legato transition notes (notes 2-7 of each ScaleLegato
     *  run) on top of the engine's master (attack) delay.  Zero by default. */
    double note2DelayOffsetMs { 0.0 };
};

/** Duration of one note step in beats for @a speed. */
[[nodiscard]] double beatsPerNote (PhraseBuilderOptions::NoteSpeed speed) noexcept;

/** Inclusive [minRoot, maxRoot] range of valid major-scale root MIDI notes so
 *  the full 1-octave scale fits inside @a range. */
[[nodiscard]] std::pair<int, int> validScaleRootRange (const schemas::PlayableRange& range) noexcept;

/** Pick a comfortable default major-scale root note inside @a range (prefers
 *  a C near the middle of the valid root range). */
[[nodiscard]] int defaultScaleRoot (const schemas::PlayableRange& range) noexcept;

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
