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

#include <juce_core/juce_core.h>

#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::pages::ArticulationFormIo
{

/** Load @a path into a `schemas::Articulation`.  Thin wrapper around
 *  `io::YamlIO::load(...).as<...>()`.  @throws io::YamlIOError on failure. */
[[nodiscard]] schemas::Articulation load (const juce::File& path);

/** Save @a art to @a path, preserving any analyze / audition fields that
 *  may already exist on disk:
 *    - `recommended_track_delay_ms`
 *    - `recommended_track_delay_ms_by_velocity`
 *    - `chosen_track_delay_ms`
 *
 *  The form must never overwrite these fields — they are owned by the
 *  analyze and audition write-back paths.  Implementation reloads the
 *  on-disk YAML, replaces the form-editable subset of keys, and re-emits
 *  via `io::YamlIO::saveAtomic`.  If @a path doesn't exist yet (new
 *  articulation), a fresh file is written with no analyze fields. */
void save (const juce::File& path, const schemas::Articulation& art);

}  // namespace vstdelayest::ui::pages::ArticulationFormIo
