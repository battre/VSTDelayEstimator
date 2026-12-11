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
#include <vector>

#include "../hosting/HostedPluginManager.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::measure::DynamicsProber
{

struct Options
{
    int sampleRate   { 48'000 };
    int blockSize    { 512 };
    int probeHoldMs  { 250 };
    int probeTailMs  { 60 };
    /** For Legato velocity probing, render a 2-note overlapping slur so
     *  velocity-to-legato-speed / portamento patches are detected even when
     *  single-note loudness is driven solely by CC1. */
    int legatoFirstHoldMs  { 350 };
    int legatoSecondHoldMs { 300 };

    /** Known round-robin count (0 = unknown, defaults to 4 hits per extreme). */
    int roundRobinCount { 0 };

    /** Candidate lists to evaluate (axis is only probed when size > 1). */
    std::vector<int> velocities { 40, 80, 110 };
    std::vector<int> cc1Values  { 80 };
    int              fixedCc11  { 127 };

    bool probeVelocity { true };
    bool probeCc1      { true };

    /** MIDI notes to avoid (e.g. expression-map keyswitches). */
    std::set<int> excludedNotes;

    /** Optional cancellation flag polled between renders. */
    std::atomic<bool>* cancelFlag { nullptr };
};

struct Result
{
    bool cancelled         { false };
    /** Conservative defaults: true ("keep all") when not probed or in doubt. */
    bool velocityProbed    { false };
    bool velocitySensitive { true };
    bool cc1Probed         { false };
    bool cc1Sensitive      { true };
    int  probesRun         { 0 };
};

/** Probe whether Velocity and/or CC1 materially affect the audio output of
 *  @a art on @a pluginId across up to 3 notes in `art.range`, using repeated
 *  hits to separate round-robin variance from genuine parameter sensitivity.
 *  Biased conservatively: when in doubt, reports sensitive = true. */
[[nodiscard]] Result probe (hosting::HostedPluginManager& manager,
                            std::uint32_t                  pluginId,
                            const schemas::Articulation&   art,
                            const Options&                 opts = {});

}  // namespace vstdelayest::measure::DynamicsProber
