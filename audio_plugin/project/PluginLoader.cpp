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
#include "../hosting/PluginScanner.h"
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
bool buildDescription (const schemas::Plugin&        p,
                       hosting::HostedPluginManager& manager,
                       juce::PluginDescription&      outDesc)
{
    if (! p.descriptionXml.empty())
    {
        if (auto xml = juce::parseXML (juce::String (p.descriptionXml)))
            if (outDesc.loadFromXml (*xml))
                return true;
    }

    const juce::String targetPath (p.path);
    const juce::String targetName (p.name);

    // 1. Check the persisted plugin scan cache first (< 1 ms, avoids rescanning
    //    bundles and provides the exact uniqueId/deprecatedUid required by JUCE's
    //    VST3PluginFormat::createPluginInstance).
    if (targetPath.isNotEmpty() || targetName.isNotEmpty())
    {
        juce::KnownPluginList cached;
        hosting::PluginScanner::loadCacheFromDiskInto (cached);
        const auto types = cached.getTypes();
        const juce::PluginDescription* best = nullptr;
        for (const auto& t : types)
        {
            const bool pathMatch = targetPath.isNotEmpty() && t.fileOrIdentifier == targetPath;
            const bool nameMatch = targetName.isNotEmpty() && t.name.equalsIgnoreCase (targetName);
            if (pathMatch && nameMatch)
            {
                outDesc = t;
                return true;
            }
            if (pathMatch && best == nullptr)
                best = &t;
        }
        if (best != nullptr)
        {
            outDesc = *best;
            return true;
        }
    }

    // 2. Scan the single plugin bundle directly via the format manager so
    //    VST3/AU class UIDs are populated even on a fresh machine with no cache.
    if (targetPath.isNotEmpty())
    {
        auto& fm = manager.getFormatManager();
        for (int i = 0; i < fm.getNumFormats(); ++i)
        {
            auto* fmt = fm.getFormat (i);
            if (fmt == nullptr || ! fmt->fileMightContainThisPluginType (targetPath))
                continue;

            juce::OwnedArray<juce::PluginDescription> found;
            fmt->findAllTypesForFile (found, targetPath);
            if (! found.isEmpty())
            {
                const juce::PluginDescription* chosen = found.getFirst();
                for (const auto* d : found)
                {
                    if (targetName.isNotEmpty() && d->name.equalsIgnoreCase (targetName))
                    {
                        chosen = d;
                        break;
                    }
                    if (d->isInstrument && ! chosen->isInstrument)
                        chosen = d;
                }
                outDesc = *chosen;
                return true;
            }
        }
    }

    // 3. Final fallback: minimal description.
    outDesc                   = {};
    outDesc.name              = targetName;
    outDesc.fileOrIdentifier  = targetPath;
    outDesc.pluginFormatName  = "VST3";  // best guess; AU paths usually end in .component
    if (juce::File (targetPath).hasFileExtension ("component"))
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

    if (! buildDescription (pluginSchema, manager, r.description))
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
        r.errorMessage = "manager.loadPlugin returned 0 (see log for the underlying reason).";
        return r;
    }
    r.pluginLoaded = true;
    r.patchApplied = ! state.isEmpty();
    return r;
}

}  // namespace vstdelayest::project::PluginLoader
