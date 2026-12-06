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

namespace vstdelayest::check::MetronomeCheck
{

struct Options
{
    int   sampleRate         { 48'000 };
    int   blockSize          { 64 };
    int   bpm                { 90 };
    int   noteHoldMs         { 250 };  // hold length per note
    float clickAmplitude     { 0.5f };
    float clickFrequencyHz   { 1'000.0f };
    int   clickDurationMs    { 8 };
    int   tailMs             { 800 };  // silence + decay tail after the last note
};

struct Result
{
    /** Stereo render: left = plugin (summed to mono), right = click track.
     *  Always two channels regardless of plugin output count. */
    juce::AudioBuffer<float> audio;

    /** Number of notes scheduled (one per beat across the playable range,
     *  stepping by `articulation.range.step`). */
    int noteCount { 0 };
};

/** Render the articulation's playable range as one note per beat at the
 *  configured BPM, with a click track on the right channel.  Lets the user
 *  hear-test that every key in the range responds and that the keyswitch /
 *  CC prefix selects the intended articulation. */
Result run (hosting::HostedPluginManager& mgr,
             std::uint32_t                  pluginId,
             const schemas::Articulation&   articulation,
             int                            velocity,
             const Options&                 opts = {});

}  // namespace vstdelayest::check::MetronomeCheck
