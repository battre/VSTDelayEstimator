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
#include <functional>
#include <set>
#include <vector>

#include <juce_core/juce_core.h>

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

    /** Optional WAV path to dump the held-note polyphony probe audio when
     *  polyphony is detected (useful for manual listening/inspection). */
    juce::File polyphonyDumpWavFile;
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
 *  using a coarse scan followed by downward / upward boundary refinement.
 *  Typically completes in ~15–25 short offline renders instead of 128. */
[[nodiscard]] Result probe (hosting::HostedPluginManager& manager,
                            std::uint32_t                  pluginId,
                            const schemas::Articulation&   art,
                            const Options&                 opts = {});

/** Gaps of at most this many candidate notes are refined by a linear scan
 *  instead of a binary search, so sparse key mappings (e.g. phrase patches
 *  that only use some keys) are not collapsed onto the coarse seed note. */
inline constexpr int kLinearRefineMaxCandidates = 8;

/** Lowest audible note among ascending @a candidates (whose last entry is the
 *  known-audible coarse seed).  Linear scan for short gaps, binary search for
 *  long ones.  Returns -1 when @a candidates is empty. */
[[nodiscard]] int refineLowBoundary (const std::vector<int>&         candidates,
                                     const std::function<bool (int)>& isAudible);

/** Highest audible note among ascending @a candidates (whose first entry is
 *  the known-audible coarse seed).  Linear scan for short gaps, binary search
 *  for long ones.  Returns -1 when @a candidates is empty. */
[[nodiscard]] int refineHighBoundary (const std::vector<int>&         candidates,
                                      const std::function<bool (int)>& isAudible);

struct PolyphonyProbeResult
{
    bool  probed         { false };
    bool  isPolyphonic   { false };
    int   note1          { 0 };
    int   note2          { 0 };
    float note1Retention { 0.0f };
    float note2Ratio     { 0.0f };
};

/** Single-render held-note polyphony check for `type: legato` articulations.
 *  Holds Note 1 continuously for 2,300 ms while triggering Note 2 (a tritone
 *  away) at +900 ms; if Note 1 remains sustained and non-decaying at >= 55 %
 *  amplitude in the late window (+1,050..+1,300 ms after Note 2 begins) while
 *  Note 2 is also sounding, the patch is polyphonic (not monophonic legato)
 *  and should be classified as `type: sustain`. */
[[nodiscard]] PolyphonyProbeResult probeLegatoPolyphony (
    hosting::HostedPluginManager& manager,
    std::uint32_t                 pluginId,
    const schemas::Articulation&  art,
    const Options&                opts = {});

}  // namespace vstdelayest::measure::RangeProber
