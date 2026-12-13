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

/** Parsed contents of a Steinberg VST3 `.vstpreset` binary file. */
struct VstPresetData
{
    int                       version { 0 };
    std::string               classId;          ///< 32-char ASCII hex FUID
    std::vector<std::uint8_t> componentState;   ///< "Comp" chunk bytes
    std::vector<std::uint8_t> controllerState;  ///< optional "Cont" chunk bytes
    std::string               infoXml;          ///< optional "Info" metadata XML
};

/** Parse a Steinberg VST3 `.vstpreset` binary buffer into @a out.
 *  Validates header magic, version, chunk list, and all chunk offsets/sizes
 *  against @a size without integer overflow.  Requires a `"Comp"` chunk.
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool parseVstPresetBytes (const void*    data,
                                        std::size_t    size,
                                        VstPresetData& out,
                                        std::string&   errorOut);

/** Read and parse a Steinberg VST3 `.vstpreset` file from disk.
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool loadVstPresetFile (const juce::File& file,
                                      VstPresetData&    out,
                                      std::string&      errorOut);

/** Encode @a preset's `Comp` and optional `Cont` chunks into the exact
 *  `<VST3PluginState>` XML binary format expected by JUCE's
 *  `VST3PluginInstance::setStateInformation()` (`AudioProcessor::copyXmlToBinary`
 *  with `<IComponent>` and `<IEditController>` Base64-encoded via
 *  `juce::MemoryBlock::toBase64Encoding()`). */
[[nodiscard]] juce::MemoryBlock buildJuceVst3StateBlob (const VstPresetData& preset);

/** Apply a parsed `.vstpreset` to a hosted `juce::AudioPluginInstance` via
 *  `setStateInformation()` using JUCE's `<VST3PluginState>` wrapper format.
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool applyVstPresetToPlugin (juce::AudioPluginInstance& plugin,
                                           const VstPresetData&       preset,
                                           std::string&               errorOut);

}  // namespace vstdelayest::hosting
