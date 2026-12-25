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

#include <optional>
#include <string>

#include "../schemas/Articulation.h"

namespace vstdelayest::measure
{

/** One unit of work for the measurement pipeline.  A Cell identifies *what*
 *  to render: which articulation, which note + velocity + repetition, plus
 *  legato-specific details (the previously-held note + direction).
 *
 *  Cells are produced by `expandPlan()` (see PlanExpansion.h) and consumed
 *  by `Strategy::prepare()` (see Strategies.h). */
struct Cell
{
    /** Articulation display name; used in `cellId()` and for grouping in the
     *  manifest.  The pipeline matches this against the loaded articulation
     *  list to fetch the full schema. */
    std::string articulationName;

    /** Primary note under measurement (the *transitioning* note for legato). */
    int midiNote { 60 };

    int velocity { 100 };

    /** CC1 (mod wheel) value sent before the note-on for this cell. */
    int cc1      { 80 };
    /** CC11 (expression) value sent before the note-on for this cell. */
    int cc11     { 127 };

    /** For legato cells: the note held before the transition.  std::nullopt
     *  for short / sustain. */
    std::optional<int>                       previousNote;

    /** Informational; populated for legato cells so the cell ID encodes
     *  approach direction.  Implied by previousNote vs midiNote, but kept
     *  explicit so plans that randomise direction round-trip cleanly. */
    std::optional<schemas::LegatoDirection>  direction;

    /** Index in [0, repetitions) for measurement cells, or [0, warmupRepetitions)
     *  for warmup cells. */
    int  repetitionIndex { 0 };

    /** True for cells whose audio + features are kept but excluded from the
     *  headline aggregate.  Their delays are recorded as `cold_*` metrics
     *  per PRD F4.3. */
    bool isWarmup { false };
};

/** Sanitise an articulation display name into the filesystem-safe, lower-case
 *  prefix token used by `cellId()`.  Consecutive underscores are collapsed to
 *  a single `_` and trailing underscores are stripped so `"__"` (the field
 *  delimiter in `cellId()`) can never appear inside or at the end of the key. */
[[nodiscard]] std::string sanitiseArticulationKey (const std::string& s);

/** Format a stable cell identifier suitable for filenames and manifest rows.
 *
 *  Examples:
 *    "sustain__n60__v80__r0"
 *    "sustain__n60__v80__r0__warmup"
 *    "legato__n60from55_up__v80__r2"
 *
 *  The articulation name is lower-cased and stripped of slashes / spaces so
 *  it is safe across all filesystems. */
[[nodiscard]] std::string cellId (const Cell& c);

/** Structured fields parsed back out of a `cellId()` string. */
struct ParsedCellId
{
    std::string                articulationKey;  ///< sanitised articulation prefix
    int                        note     { 0 };   ///< destination MIDI note
    std::optional<int>         startNote;        ///< held (previous) note for legato
    int                        velocity { 0 };
    std::optional<int>         cc1;
    std::optional<int>         cc11;
    std::optional<std::string> direction;        ///< "up" / "down" for legato cells
    int                        repetition { 0 }; ///< parsed from "__r<digits>"
    bool                       warmup     { false };
};

/** Parse a `cellId()` string into its structured fields, or std::nullopt if
 *  malformed. */
[[nodiscard]] std::optional<ParsedCellId> parseCellId (const std::string& id);

}  // namespace vstdelayest::measure
