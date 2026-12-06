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

#include <vector>

#include "Cell.h"
#include "../schemas/Articulation.h"
#include "../schemas/Project.h"

namespace vstdelayest::measure
{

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

}  // namespace vstdelayest::measure
