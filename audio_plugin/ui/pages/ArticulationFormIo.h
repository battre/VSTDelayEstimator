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

#include <juce_core/juce_core.h>

#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::pages::ArticulationFormIo
{

/** Load @a path into a `schemas::Articulation`.  Thin wrapper around
 *  `io::YamlIO::load(...).as<...>()`.  @throws io::YamlIOError on failure. */
[[nodiscard]] schemas::Articulation load (const juce::File& path);

/** Save @a art to @a path, preserving any non-form fields that may already
 *  exist on disk:
 *    - `patch` (project / Configure page)
 *    - `cc_ramp` (optional dynamic CC1/CC11 hairpin ramp config)
 *    - `round_robin` (Sanity Checks RR-probe report)
 *    - `recommended_track_delay_ms` (Analyze)
 *    - `recommended_track_delay_ms_by_velocity` (Analyze)
 *    - `chosen_track_delay_ms` (Audition)
 *
 *  The form must never overwrite these fields — they are owned by other
 *  pages and write-back paths.  Implementation reloads the on-disk YAML,
 *  replaces the form-editable subset of keys, and re-emits via
 *  `io::YamlIO::saveAtomic`.  If @a path doesn't exist yet (new
 *  articulation), a fresh file is written with no preserved fields. */
void save (const juce::File& path, const schemas::Articulation& art);

/** Rename-aware save: load any non-form fields from @a sourceFile, overlay
 *  the form-editable fields from @a art, atomically write the merged YAML
 *  to @a targetFile, and only then delete @a sourceFile (when it differs
 *  from @a targetFile).  If @a sourceFile equals @a targetFile or does not
 *  exist on disk, delegates to `save (targetFile, art)`. */
void saveRenamed (const juce::File& sourceFile,
                  const juce::File& targetFile,
                  const schemas::Articulation& art);

/** Outcome of `copyRangeAndResetCcsToAll`. */
struct CopyRangeAndResetCcsResult
{
    int updated { 0 };
    int failed  { 0 };
};

/** Copy @a range and @a resetCcs onto every articulation YAML in
 *  @a targetFiles (skipping @a sourceFile if it appears in the list).
 *  Each target is loaded via `load()`, updated with @a range and @a resetCcs,
 *  and written back via `save()`, preserving its own name, type, prefix,
 *  legato config, onset detectors, overrides, and all non-form fields
 *  (`patch`, `round_robin`, `recommended_track_delay_ms`,
 *  `recommended_track_delay_ms_by_velocity`, `chosen_track_delay_ms`). */
CopyRangeAndResetCcsResult copyRangeAndResetCcsToAll (
    const juce::File& sourceFile,
    const std::vector<juce::File>& targetFiles,
    const schemas::PlayableRange& range,
    const std::vector<schemas::ResetCc>& resetCcs);

}  // namespace vstdelayest::ui::pages::ArticulationFormIo
