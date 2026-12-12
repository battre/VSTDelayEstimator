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

#include <juce_audio_basics/juce_audio_basics.h>

#include "../schemas/Articulation.h"
#include "Cell.h"

namespace vstdelayest::measure
{

/** Channel count touched by `appendPanic`.  16 covers everything a single
 *  MIDI port can address; some plugins only listen on channel 1 but extra
 *  events on other channels are harmless. */
constexpr int kPanicChannelCount = 16;

/** Append an all-notes-off + all-sound-off (+ optional all-controllers-off)
 *  burst on every channel, scheduled at @a sampleStart.  Pass
 *  @a resetControllers = false when CC1 or CC11 is set to `-1` ("don't modify")
 *  so the plugin's existing controller state is preserved. */
void appendPanic (juce::MidiBuffer& midi, int sampleStart, bool resetControllers = true);

/** Returns true if @a prefix contains a `CcEvent` targeting @a controller
 *  (e.g. CC1 or CC11 — used to avoid overwriting articulation-switching CCs). */
[[nodiscard]] bool prefixSetsController (const schemas::Prefix& prefix, int controller) noexcept;

/** Append the articulation prefix (reset CCs followed by CC / note keyswitch /
 *  program change events) to @a midi starting at @a sampleStart.
 *
 *  @returns the sample index AFTER the prefix's settle period — the first
 *           sample at which the caller may schedule the *measurement* MIDI
 *           events. */
int appendPrefix (juce::MidiBuffer&             midi,
                   const schemas::Articulation&  art,
                   int                            sampleStart,
                   int                            sampleRate);

/** Append the cell's CC1 (mod wheel) and CC11 (expression) values at
 *  @a sampleStart on channel 1.  Negative values (`-1`) are treated as
 *  "don't modify" and omitted. */
void appendCellCcs (juce::MidiBuffer& midi, const Cell& cell, int sampleStart);

}  // namespace vstdelayest::measure
