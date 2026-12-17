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

#include <cstddef>
#include <string>

#include <juce_core/juce_core.h>

#include "VstPresetLoader.h"

namespace vstdelayest::hosting
{

/** Options controlling how an EastWest Opus `.oib` instrument is wrapped into
 *  a VST3 `Performance` state chunk. */
struct OpusOibOptions
{
    /** When true (default), bypass reverb FX buses, convolution/algorithmic
     *  reverb inserts, and reverb sends in the instrument's `mixer` JSON so
     *  long hall tails do not smear onset / release measurements. */
    bool disableReverb { true };
};

/** Diagnostic summary returned alongside a parsed `.oib` preset. */
struct OpusOibInfo
{
    std::string instrumentName;
    std::string locator;
    int         reverbNodesDisabled { 0 };
};

/** Parse an EastWest Opus `.oib` binary buffer (20-byte header + GZIP JSON
 *  `Instrument`) and wrap it into a VST3 `Performance` component state inside
 *  @a out (ready for `applyVstPresetToPlugin`).
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool parseOpusOibBytes (const void*           data,
                                      std::size_t           size,
                                      VstPresetData&        out,
                                      std::string&          errorOut,
                                      const OpusOibOptions& options = {},
                                      OpusOibInfo*          infoOut = nullptr);

/** Read and wrap an EastWest Opus `.oib` file from disk into @a out.
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool loadOpusOibFile (const juce::File&     file,
                                    VstPresetData&        out,
                                    std::string&          errorOut,
                                    const OpusOibOptions& options = {},
                                    OpusOibInfo*          infoOut = nullptr);

}  // namespace vstdelayest::hosting
