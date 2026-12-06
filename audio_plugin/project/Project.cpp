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
#include "Project.h"

#include <algorithm>

namespace vstdelayest::project
{

Project::Project (juce::File r, schemas::Project s)
    : rootDir (std::move (r)), schema_ (std::move (s))
{
    invalidateNameCache();
}

juce::File Project::projectYamlFile() const
{
    return rootDir.getChildFile ("project.yaml");
}

juce::File Project::resolve (const std::string& relativePath) const
{
    if (relativePath.empty())
        return {};
    return rootDir.getChildFile (juce::String (relativePath));
}

juce::File Project::pluginYamlFile() const { return resolve (schema_.pluginYaml); }
juce::File Project::patchYamlFile()  const { return resolve (schema_.patchYaml);  }
juce::File Project::lastRunDir()     const { return resolve (schema_.lastRunDir); }
juce::File Project::lastReport()     const { return resolve (schema_.lastReport); }

std::vector<juce::File> Project::articulationFiles() const
{
    std::vector<juce::File> out;
    out.reserve (schema_.articulations.size());
    for (const auto& rel : schema_.articulations)
        out.push_back (resolve (rel));
    return out;
}

bool Project::hasPlugin() const
{
    return ! schema_.pluginYaml.empty() && pluginYamlFile().existsAsFile();
}

bool Project::hasPatch() const
{
    return ! schema_.patchYaml.empty() && patchYamlFile().existsAsFile();
}

bool Project::hasRun() const
{
    return ! schema_.lastRunDir.empty() && lastRunDir().isDirectory();
}

bool Project::hasReport() const
{
    return ! schema_.lastReport.empty() && lastReport().existsAsFile();
}

std::vector<std::string> Project::scanYamlsRelative (const juce::String& subdir) const
{
    const auto dir = rootDir.getChildFile (subdir);
    if (! dir.isDirectory())
        return {};

    juce::Array<juce::File> files;
    dir.findChildFiles (files, juce::File::findFiles, false, "*.yaml");

    std::vector<std::string> out;
    out.reserve (static_cast<std::size_t> (files.size()));
    for (const auto& f : files)
        out.emplace_back ((subdir + "/" + f.getFileName()).toStdString());

    std::sort (out.begin(), out.end());
    return out;
}

void Project::refresh()
{
    schema_.articulations = scanYamlsRelative ("articulations");
}

void Project::invalidateNameCache()
{
    cachedName = juce::String (schema_.name);
}

}  // namespace vstdelayest::project
