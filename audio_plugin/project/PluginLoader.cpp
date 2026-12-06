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
#include "PluginLoader.h"

#include "PatchIO.h"
#include "../io/YamlIO.h"
#include "../schemas/Plugin.h"
#include "../schemas/Patch.h"

namespace vstdelayest::project::PluginLoader
{

namespace
{

/** Build a juce::PluginDescription from the persisted plugin.yaml.
 *  Prefers the full createXml() round-trip stored in `description_xml`;
 *  falls back to a hand-built description using the path + name when the
 *  XML wasn't captured (e.g. projects authored before that field
 *  existed). */
bool buildDescription (const schemas::Plugin& p, juce::PluginDescription& outDesc)
{
    if (! p.descriptionXml.empty())
    {
        if (auto xml = juce::parseXML (juce::String (p.descriptionXml)))
            if (outDesc.loadFromXml (*xml))
                return true;
    }

    // Fallback: minimal description.  Will work for VST3 instantiation since
    // JUCE keys off `fileOrIdentifier`; the format manager re-discovers the
    // rest when it actually loads the binary.
    outDesc                   = {};
    outDesc.name              = juce::String (p.name);
    outDesc.fileOrIdentifier  = juce::String (p.path);
    outDesc.pluginFormatName  = "VST3";  // best guess; AU paths usually end in .component
    if (juce::File (juce::String (p.path)).hasFileExtension ("component"))
        outDesc.pluginFormatName = "AudioUnit";
    return ! outDesc.fileOrIdentifier.isEmpty();
}

}  // namespace

RestoreResult restorePluginAndPatch (Project&                      project,
                                       hosting::HostedPluginManager& manager)
{
    RestoreResult r;

    if (! project.hasPlugin())
    {
        r.errorMessage = "Project has no plugin.yaml.";
        return r;
    }

    schemas::Plugin pluginSchema;
    try
    {
        pluginSchema = io::YamlIO::load (project.pluginYamlFile())
                            .as<schemas::Plugin>();
    }
    catch (const std::exception& e)
    {
        r.errorMessage = juce::String ("plugin.yaml load failed: ") + e.what();
        return r;
    }

    if (! buildDescription (pluginSchema, r.description))
    {
        r.errorMessage = "plugin.yaml is missing both description_xml and a usable path.";
        return r;
    }

    // Don't keep stale instances around if the user re-opens a project.
    for (const auto existingId : manager.getPluginIds())
        manager.unloadPlugin (existingId);

    juce::MemoryBlock state;
    if (project.hasPatch())
    {
        try
        {
            const auto patch = io::YamlIO::load (project.patchYamlFile())
                                    .as<schemas::Patch>();
            state = PatchIO::loadStateBlob (project.patchYamlFile(), patch);
        }
        catch (const std::exception& e)
        {
            r.errorMessage = juce::String ("patch.yaml load failed: ") + e.what();
            // Continue: we can still load the plugin without state.
        }
    }

    r.pluginId = manager.loadPlugin (r.description, state);
    if (r.pluginId == 0)
    {
        r.errorMessage = "manager.loadPlugin returned 0 — see log for the underlying reason.";
        return r;
    }
    r.pluginLoaded = true;
    r.patchApplied = ! state.isEmpty();
    return r;
}

}  // namespace vstdelayest::project::PluginLoader
