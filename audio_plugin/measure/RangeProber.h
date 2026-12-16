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

#include <atomic>
#include <cstdint>
#include <set>

#include "../hosting/HostedPluginManager.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::measure::RangeProber
{

struct Options
{
    int   sampleRate           { 48'000 };
    int   blockSize            { 512 };
    int   velocity             { 110 };
    int   cc1                  { 110 };
    int   cc11                 { 127 };
    int   probeHoldMs          { 150 };
    int   probeTailMs          { 50 };
    /** Peak amplitude threshold in dBFS above which a probed note counts as
     *  audible.  Uses peak (not whole-window RMS) so short percussive patches
     *  like Col Legno aren't diluted by a 200 ms averaging window. */
    float silenceThresholdDbfs { -60.0f };

    /** MIDI note numbers that must never be probed (e.g. expression-map
     *  keyswitch pitches). */
    std::set<int> excludedNotes;

    /** Optional cancellation flag polled between renders. */
    std::atomic<bool>* cancelFlag { nullptr };
};

struct Result
{
    bool found                    { false };
    bool cancelled                { false };
    int  low                      { 36 };
    int  high                     { 96 };
    int  step                     { 6 };
    int  probesRun                { 0 };
    int  soundingOffsetSemitones  { 0 };
};

/** Probe the playable MIDI note range of @a art on the loaded plugin @a pluginId
 *  using a coarse scan followed by downward / upward binary search.
 *  Typically completes in ~15–22 short offline renders instead of 128. */
[[nodiscard]] Result probe (hosting::HostedPluginManager& manager,
                            std::uint32_t                  pluginId,
                            const schemas::Articulation&   art,
                            const Options&                 opts = {});

}  // namespace vstdelayest::measure::RangeProber
