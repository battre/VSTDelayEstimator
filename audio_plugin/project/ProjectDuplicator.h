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

#include <functional>
#include <stdexcept>
#include <string>

#include <juce_core/juce_core.h>

namespace vstdelayest::project::ProjectDuplicator
{

struct Options
{
    /** Optional override for the duplicate's display `name:` in
     *  project.yaml.  Defaults to the destination directory's leaf name. */
    std::string newName;

    /** When false (default), `runs/` and `checks/` are excluded from the
     *  copy and the duplicate's `last_run_dir` / `last_report` are
     *  cleared.  When true, everything is copied verbatim. */
    bool includeRunsAndChecks { false };
};

/** Recursive deep-copy of @a source into @a destination, then patches
 *  `project.yaml` to reflect the duplicate's new identity.
 *
 *  @a destination must not contain a `project.yaml` already — refusing
 *  to merge keeps users from accidentally clobbering a real project.
 *  If the destination directory doesn't exist it is created.  On error
 *  any partially-written destination is removed before rethrowing.
 *
 *  @a onProgress is invoked from the worker doing the copy with values
 *  in [0.0, 1.0] for UI progress bars.  Optional.
 *  Throws `DuplicationError` on any failure. */
class DuplicationError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

void duplicate (const juce::File& source,
                  const juce::File& destination,
                  const Options&    opts        = {},
                  std::function<void (double)> onProgress = {});

/** Clone @a source into @a destination for measuring a new patch with the
 *  same plugin and articulation definitions.
 *
 *  Copies `project.yaml`, `plugin.yaml`, and all YAML files in `articulations/`
 *  (and any other non-excluded project files) while skipping `runs/`, `checks/`,
 *  and `patches/`.  In the cloned project:
 *  - `project.yaml` keeps `plugin_yaml` and `measurement_defaults`, updates
 *    `name` (defaulting to @a destination's leaf name), and clears
 *    `patch_yaml`, `last_run_dir`, and `last_report`.
 *  - Every cloned articulation YAML under `articulations/` preserves all
 *    authoring fields (`name`, `type`, `range`, `prefix`, `reset_ccs`,
 *    `legato`, onset detector configs, and measurement overrides) while
 *    clearing patch-specific state (`patch`, `round_robin`,
 *    `recommended_track_delay_ms`, `recommended_track_delay_ms_by_velocity`,
 *    `chosen_track_delay_ms`).
 *
 *  Applies the same source/destination safety checks as `duplicate` (refuses
 *  non-project sources, destinations that already contain `project.yaml`,
 *  and destinations equal to or inside @a source).  Throws `DuplicationError`
 *  on any failure, cleaning up newly created directories. */
void cloneForNextPatch (const juce::File&            source,
                        const juce::File&            destination,
                        const std::string&           newName    = {},
                        std::function<void (double)> onProgress = {});

}  // namespace vstdelayest::project::ProjectDuplicator
