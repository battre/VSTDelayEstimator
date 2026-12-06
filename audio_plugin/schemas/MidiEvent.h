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
#include <string>
#include <variant>

namespace vstdelayest::schemas
{

/** A MIDI control-change event in an articulation prefix.
 *  Channels are 1-based to match the YAML on disk.
 *  `comment` is a free-form UTF-8 note shown beside the row in the
 *  articulation editor; persisted to the YAML when non-empty. */
struct CcEvent
{
    int         channel    { 1 };    ///< 1..16
    int         controller { 0 };    ///< 0..127
    int         value      { 0 };    ///< 0..127
    std::string comment;             ///< optional, persisted when non-empty

    friend bool operator== (const CcEvent&, const CcEvent&) = default;
};

/** A MIDI note-on / note-off pair scheduled with a fixed duration.
 *  Used for keyswitches and similar prefix events. */
struct NoteEvent
{
    int         channel     { 1 };   ///< 1..16
    int         note        { 60 };  ///< 0..127
    int         velocity    { 100 }; ///< 1..127
    int         durationMs  { 50 };  ///< > 0
    std::string comment;             ///< optional, persisted when non-empty

    friend bool operator== (const NoteEvent&, const NoteEvent&) = default;
};

/** A MIDI program-change event. */
struct ProgramChangeEvent
{
    int         channel { 1 };       ///< 1..16
    int         program { 0 };       ///< 0..127
    std::string comment;             ///< optional, persisted when non-empty

    friend bool operator== (const ProgramChangeEvent&, const ProgramChangeEvent&) = default;
};

/** Discriminated union of every MIDI event kind that may appear in a prefix. */
using MidiPrefixEvent = std::variant<CcEvent, NoteEvent, ProgramChangeEvent>;

}  // namespace vstdelayest::schemas
