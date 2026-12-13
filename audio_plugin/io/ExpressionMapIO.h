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

#include <set>
#include <vector>

#include <juce_core/juce_core.h>

#include "../schemas/Articulation.h"

namespace vstdelayest::io
{

/** One parsed articulation slot from a Cubase `.expressionmap` or Logic Pro `.plist` file. */
struct ExpressionMapSlot
{
    juce::String              name;
    schemas::ArticulationType suggestedType { schemas::ArticulationType::Sustain };
    schemas::Prefix           prefix;
    int                       midiChannel   { -1 };  ///< -1 = unchanged / ch 1; 0..15 = explicit 0-based channel
};

/** Result of parsing a Cubase `.expressionmap` or Logic Pro Articulation Set `.plist` file. */
struct ParsedExpressionMap
{
    juce::String                    mapName;
    std::vector<ExpressionMapSlot>  slots;
    /** All MIDI note numbers used as keyswitches (`status 0x90` / `"Note On"`) anywhere in
     *  the expression map or articulation set.  Passed to RangeProber as excluded pitches so
     *  keyswitch notes are never mistaken for playable notes. */
    std::set<int>                   keyswitchNotes;
    /** True when the map targets more than one distinct explicit MIDI channel
     *  (`channel >= 0`), e.g. Babylon Waves `-MC` multi-channel maps. */
    bool                            hasMultiChannel { false };
    /** Non-empty when XML parsing or validation failed. */
    juce::String                    errorMessage;

    [[nodiscard]] bool ok() const noexcept { return errorMessage.isEmpty(); }
};

namespace ExpressionMapIO
{

/** Auto-detect and parse a Cubase `<InstrumentMap>` or Logic Pro XML `<plist>` document. */
[[nodiscard]] ParsedExpressionMap parseXml (const juce::String& xmlText);

/** Read and parse a Cubase `.expressionmap` or Logic Pro `.plist` file from disk. */
[[nodiscard]] ParsedExpressionMap load (const juce::File& file);

/** Heuristically classify an articulation name into Short / Sustain / Legato.
 *  Tailored for Babylon Waves Art Conductor and standard orchestral naming. */
[[nodiscard]] schemas::ArticulationType classifyArticulationName (const juce::String& name);

/** Format a prefix's MIDI events as a compact human-readable summary, e.g.
 *  `"Note C0 (24) v1, Note B0 (35) v1, CC58=81"`. */
[[nodiscard]] juce::String formatPrefixSummary (const schemas::Prefix& prefix);

}  // namespace ExpressionMapIO

}  // namespace vstdelayest::io
