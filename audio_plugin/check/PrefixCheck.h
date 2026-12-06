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

#include <juce_audio_basics/juce_audio_basics.h>

#include "../hosting/HostedPluginManager.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::check::PrefixCheck
{

struct Result
{
    /** Peak |sample| of the rendered prefix-only buffer, in dBFS. */
    float peakDbfs { -200.0f };

    /** True when the peak stays below the silence floor (default −60 dBFS):
     *  the prefix produced no audible output, which is the expected case
     *  for a clean keyswitch / CC-only prefix. */
    bool silent { true };

    /** The raw prefix-only render, kept so the UI can offer a "play this"
     *  button.  Stereo if the plugin has at least two outputs, mono if not. */
    juce::AudioBuffer<float> audio;
};

struct Options
{
    int   sampleRate         { 48'000 };
    int   blockSize          { 64 };
    int   tailMs             { 200 };
    float silenceFloorDbfs   { -60.0f };
};

/** Render @a articulation's prefix only, plus a short tail.  No measurement
 *  notes are sent; the goal is to detect prefixes that produce unintended
 *  audio (e.g. a stuck keyswitch, a CC opening a layer that should be off).
 *  @throws std::runtime_error if the plugin is not loaded or rendering
 *  fails. */
Result run (hosting::HostedPluginManager& mgr,
             std::uint32_t                  pluginId,
             const schemas::Articulation&   articulation,
             const Options&                 opts = {});

}  // namespace vstdelayest::check::PrefixCheck
