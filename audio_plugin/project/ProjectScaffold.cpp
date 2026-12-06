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
#include "ProjectScaffold.h"

#include "../io/YamlIO.h"

namespace vstdelayest::project::ProjectScaffold
{

namespace
{

constexpr const char* kStandardSubdirs[] = {
    "patches",
    "patches/state",
    "articulations",
    "plans",
    "runs",
    "checks",
    "reports",
};

}  // namespace

Project create (const juce::File& dir, const std::string& name)
{
    const auto projectYaml = dir.getChildFile ("project.yaml");
    if (projectYaml.exists())
        throw io::YamlIOError ("ProjectScaffold::create: project.yaml already exists at "
                               + dir.getFullPathName().toStdString());

    if (! dir.exists())
    {
        if (const auto r = dir.createDirectory(); ! r.wasOk())
            throw io::YamlIOError ("ProjectScaffold::create: could not create project directory: "
                                   + r.getErrorMessage().toStdString());
    }

    for (const char* sub : kStandardSubdirs)
    {
        const auto child = dir.getChildFile (sub);
        if (! child.exists())
        {
            if (const auto r = child.createDirectory(); ! r.wasOk())
                throw io::YamlIOError ("ProjectScaffold::create: could not create "
                                       + child.getFullPathName().toStdString() + ": "
                                       + r.getErrorMessage().toStdString());
        }
    }

    schemas::Project schema;
    schema.name        = name.empty() ? dir.getFileName().toStdString() : name;
    schema.createdAt   = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
    schema.pluginYaml  = "plugin.yaml";
    // patchYaml / articulations / plans intentionally left empty: they're
    // populated as the user advances through configure / articulations.

    Project project (dir, std::move (schema));
    io::YamlIO::saveAtomic (project.projectYamlFile(),
                            YAML::convert<schemas::Project>::encode (project.data()));
    return project;
}

}  // namespace vstdelayest::project::ProjectScaffold
