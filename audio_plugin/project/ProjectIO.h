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

#include "Project.h"

namespace vstdelayest::project::ProjectIO
{

/** Load `<dir>/project.yaml` into a `Project` value.
 *  @throws io::YamlIOError on missing project.yaml or parse failure. */
Project load (const juce::File& dir);

/** Persist @a project's schema to `<root>/project.yaml` via
 *  `io::YamlIO::saveAtomic`.  Does not call refresh(). */
void save (const Project& project);

}  // namespace vstdelayest::project::ProjectIO
