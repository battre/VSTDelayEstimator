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
#include <cstdint>
#include <string>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

namespace vstdelayest::hosting
{

/** Parsed contents of a Native Instruments NKS preset (`.nksn` / `.nksf`)
 *  RIFF `"NIKS"` container. */
struct NksPresetData
{
    std::uint32_t             pchkVersion { 0 };  ///< Version field from `"PCHK"` chunk (typically 1)
    std::vector<std::uint8_t> pluginState;        ///< Raw plugin state payload following the 4-byte version
    std::vector<std::uint8_t> nisiMetadata;       ///< Optional raw `"NISI"` chunk bytes (if present)
    std::vector<std::uint8_t> nicaMetadata;       ///< Optional raw `"NICA"` chunk bytes (if present)
};

/** Parse an NKS RIFF `"NIKS"` binary buffer into @a out.
 *  Validates RIFF header, form type `"NIKS"`, sub-chunk sizes, RIFF even-byte
 *  word-alignment padding, and requires a `"PCHK"` chunk with at least 4 version
 *  bytes.  All arithmetic is overflow-safe.
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool parseNksPresetBytes (const void*    data,
                                        std::size_t    size,
                                        NksPresetData& out,
                                        std::string&   errorOut);

/** Read and parse an NKS `.nksn` / `.nksf` file from disk.
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool loadNksPresetFile (const juce::File& file,
                                      NksPresetData&    out,
                                      std::string&      errorOut);

/** Apply a parsed NKS preset's `PCHK` plugin state to a hosted
 *  `juce::AudioPluginInstance` via `setStateInformation()`.
 *  For VST3 plugins, wraps raw component state into JUCE's `<VST3PluginState>`
 *  binary XML format (unless it already starts with JUCE's binary XML magic
 *  `0x21324356`).  For other formats, passes the raw `PCHK` state bytes directly.
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool applyNksPresetToPlugin (juce::AudioPluginInstance& plugin,
                                           const NksPresetData&       preset,
                                           std::string&               errorOut);

}  // namespace vstdelayest::hosting
