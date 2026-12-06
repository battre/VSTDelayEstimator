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

#include <juce_core/juce_core.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include "../schemas/Patch.h"

namespace vstdelayest::project::PatchIO
{

/** Persist a hosted plugin's saved state as a binary sidecar at @a stateBinPath
 *  and emit a `patch.yaml` at @a patchYamlPath that points at it.
 *
 *  Behaviour:
 *    - Both files are written atomically (`AudioIO::writeWav`-style: write to
 *      a sibling .tmp, then rename).
 *    - The patch YAML's `state_blob` field stores the *relative* path of the
 *      sidecar with respect to the patch YAML's directory, so a project
 *      tree can be moved without breaking the link.
 *    - `captured_at` is filled with the current UTC ISO-8601 timestamp.
 *
 *  @throws io::YamlIOError on any I/O failure. */
void writePatch (const juce::File&                 patchYamlPath,
                  const juce::File&                 stateBinPath,
                  const juce::PluginDescription&    desc,
                  const juce::MemoryBlock&          state,
                  const std::string&                name);

/** Load the binary state blob referenced by @a patch.  Resolves
 *  `patch.state_blob` relative to @a patchYamlPath's directory.
 *  Returns an empty MemoryBlock if the sidecar is missing. */
[[nodiscard]] juce::MemoryBlock loadStateBlob (const juce::File&            patchYamlPath,
                                                const schemas::Patch&        patch);

/** Verify that a captured state round-trips: re-instantiate the plugin in a
 *  hidden test instance, apply @a state, render a short probe phrase, render
 *  the same probe with the saved state, compare RMS within 0.5 dB.
 *
 *  Returns true if the round-trip is acceptable.  On false, callers should
 *  warn the user and offer to re-snapshot.
 *
 *  Currently returns true unconditionally; full RMS verification requires
 *  coupling PatchIO to the measure layer (OfflineRenderer). */
[[nodiscard]] bool verifyStateRoundTrip (const juce::PluginDescription&  desc,
                                            const juce::MemoryBlock&         state,
                                            int sampleRate = 48'000,
                                            int blockSize  = 64);

}  // namespace vstdelayest::project::PatchIO
