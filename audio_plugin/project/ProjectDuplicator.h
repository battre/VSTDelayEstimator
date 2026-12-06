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

}  // namespace vstdelayest::project::ProjectDuplicator
