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
#include <vector>

#include "Cell.h"
#include "../schemas/Articulation.h"
#include "../schemas/Project.h"

namespace vstdelayest::measure
{

/** Pre-run estimate for one or more articulations: exact cell count
 *  (including warmup cells) and estimated rendered audio / wall-clock
 *  duration in seconds. */
struct RunEstimate
{
    int    totalCells       { 0 };
    int    warmupCells      { 0 };
    int    measurementCells { 0 };
    double renderedAudioSec { 0.0 };
    double estimatedWallSec { 0.0 };
};

/** Default offline-render speed multiplier used when converting total
 *  rendered audio seconds into a pre-run wall-clock ETA.  Modern sample
 *  engines (Kontakt, SINE, Synchron) typically render offline at ~50–100×
 *  realtime, and adaptive early-stop trims silent tails further. */
inline constexpr double kDefaultOfflineSpeedFactor = 60.0;

/** Expand the selected @a articulations into the full sequence of cells the
 *  pipeline will render, resolving per-articulation overrides against the
 *  project-level @a defaults.
 *
 *  Per articulation:
 *    notes (low..high in `step`) × velocities × repetitions.
 *  Plus @c warmup_repetitions warmup cells per `(note × velocity)` combination
 *  immediately preceding the measurement cells.
 *
 *  Each articulation independently inherits or overrides the three
 *  measurement parameters:
 *    - `velocities` from the articulation, or @a defaults.velocities;
 *    - `repetitions` from the articulation, or @a defaults.repetitions;
 *    - `warmup_repetitions` from the articulation, or @a defaults.warmupRepetitions.
 *
 *  Legato articulations expand additionally over the legato `intervals` ×
 *  `directions`: for each (interval, direction) we emit one (warmups +
 *  measurements) burst whose `previousNote` is `note ∓ interval` (subtract
 *  for `up`, add for `down`). */
[[nodiscard]] std::vector<Cell> expandArticulations (
    const std::vector<schemas::Articulation>& articulations,
    const schemas::MeasurementDefaults&       defaults);

/** Estimate exact cell count and rendered/wall-clock duration for a single
 *  articulation given project measurement defaults. */
[[nodiscard]] RunEstimate estimateArticulationRun (
    const schemas::Articulation&        articulation,
    const schemas::MeasurementDefaults& defaults,
    double                              offlineSpeedFactor = kDefaultOfflineSpeedFactor);

/** Estimate exact cell count and rendered/wall-clock duration across a list
 *  of articulations. */
[[nodiscard]] RunEstimate estimateRun (
    const std::vector<schemas::Articulation>& articulations,
    const schemas::MeasurementDefaults&       defaults,
    double                                    offlineSpeedFactor = kDefaultOfflineSpeedFactor);

/** Format a duration in seconds as a compact human-readable string
 *  (e.g. "0s", "<1s", "45s", "1m 20s", "1h 5m"). */
[[nodiscard]] std::string formatDurationEstimate (double seconds);

/** Decrease @a articulation.range.step (down to 1) when the articulation
 *  would otherwise collect fewer than @a minTargetSamples measurement cells
 *  (e.g. RR = 1 sustains or narrow-range patches).
 *
 *  Picks the largest step in [1, currentStep] whose exact measurement-cell
 *  count (via @ref estimateArticulationRun) is >= @a minTargetSamples, or 1
 *  if even step = 1 yields fewer than @a minTargetSamples.
 *
 *  @return true if @a articulation.range.step was decreased. */
bool densifyRangeStepForMinSamples (schemas::Articulation&              articulation,
                                    const schemas::MeasurementDefaults& defaults,
                                    int                                 minTargetSamples = 50);

/** Outcome summary of @ref applySmartPruning. */
struct SmartPruningResult
{
    bool modified           { false };
    bool enabledAdaptiveRep { false };
    int  oldWarmups         { 0 };
    int  newWarmups         { 0 };
    int  oldReps            { 0 };
    int  newReps            { 0 };
    int  oldStep            { 0 };
    int  newStep            { 0 };
    int  oldCells           { 0 };
    int  newCells           { 0 };
};

/** Apply fidelity-preserving smart pruning to @a articulation (used when a
 *  sampling profile enables `smart_pruning: true`):
 *    1. Drops per-cell warmups (`warmup_repetitions = 0`); Pipeline still runs
 *       1 warmup hit per articulation plus a silent-cell retry guard.
 *    2. Enables `adaptive_repetitions` when @a allowAdaptiveRep is true.
 *    3. Caps repetitions using unique (pitch × interval × dir × CC1) cells per
 *       velocity zone: max 4 unconditionally, max 2 when >= 30 unique cells per
 *       velocity, and max 1 when >= 80 unique cells per velocity.
 *    4. If measurement cells still exceed @a maxTargetCells and
 *       @a allowStepCoarsen is true, increments `range.step` gently while
 *       preserving at least @a minAnchorNotes pitches across the range. */
SmartPruningResult applySmartPruning (schemas::Articulation&              articulation,
                                      const schemas::MeasurementDefaults& defaults,
                                      bool                                allowAdaptiveRep = true,
                                      bool                                allowStepCoarsen = true,
                                      int                                 maxTargetCells   = 800,
                                      int                                 minAnchorNotes   = 10);

}  // namespace vstdelayest::measure
