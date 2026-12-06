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

#include <juce_core/juce_core.h>

#include "Project.h"

namespace vstdelayest::project::ProjectScaffold
{

/** Create a fresh project at @a dir with the given display @a name.
 *
 *  Writes the standard subdirectory tree (`patches/`, `patches/state/`,
 *  `articulations/`, `plans/`, `runs/`, `checks/`, `reports/`) and a minimal
 *  `project.yaml` whose `created_at` is set to the current UTC time and
 *  whose `plugin_yaml` defaults to `plugin.yaml`.
 *
 *  @param dir   Destination directory.  Created if missing.  Must be empty
 *               of any existing `project.yaml`; otherwise we'd silently
 *               overwrite a real project.
 *  @param name  Human-readable project name.  If empty, falls back to the
 *               directory's leaf name.
 *  @returns     The freshly-loaded `Project` value (post-save).
 *  @throws io::YamlIOError on filesystem / YAML failures or if `project.yaml`
 *          already exists at @a dir. */
Project create (const juce::File& dir, const std::string& name = {});

}  // namespace vstdelayest::project::ProjectScaffold
