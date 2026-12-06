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
#include "ProjectIO.h"

#include "../io/YamlIO.h"

namespace vstdelayest::project::ProjectIO
{

Project load (const juce::File& dir)
{
    const auto path = dir.getChildFile ("project.yaml");
    auto schema = io::YamlIO::load (path).as<schemas::Project>();
    return Project (dir, std::move (schema));
}

void save (const Project& project)
{
    io::YamlIO::saveAtomic (project.projectYamlFile(),
                            YAML::convert<schemas::Project>::encode (project.data()));
}

}  // namespace vstdelayest::project::ProjectIO
