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
#include "ProjectIO.h"
#include "../hosting/KontaktNkiLoader.h"
#include "../hosting/NksPresetLoader.h"
#include "../hosting/OpusPresetLoader.h"
#include "../hosting/PluginScanner.h"
#include "../hosting/VstPresetLoader.h"
#include "../io/YamlIO.h"
#include "../schemas/BatchPlan.h"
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

juce::File resolveBatchPath (const std::string& raw, const juce::File& baseDir)
{
    if (raw.empty())
        return {};
    const juce::String s (raw);
    if (s == "~")
        return juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    if (s.startsWith ("~/"))
        return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (s.substring (2));
    if (juce::File::isAbsolutePath (s))
        return juce::File (s);
    return baseDir.getChildFile (s);
}

bool tryApplyFromSiblingBatchPlan (Project&                   project,
                                   juce::AudioPluginInstance& instance,
                                   juce::String&              errorOut)
{
    const auto planDir  = project.root().getParentDirectory();
    const auto planFile = planDir.getChildFile ("batch_plan.yaml");
    if (! planFile.existsAsFile())
        return false;

    schemas::BatchPlan plan;
    try
    {
        plan = schemas::loadBatchPlan (planFile);
    }
    catch (...)
    {
        return false;
    }

    const auto outputRoot = plan.outputRoot.empty()
                                ? planDir
                                : resolveBatchPath (plan.outputRoot, planDir);

    const schemas::BatchInstrument* matched = nullptr;
    for (const auto& inst : plan.instruments)
    {
        const auto resolved = resolveBatchPath (inst.projectDir, outputRoot);
        if (resolved == project.root())
        {
            matched = &inst;
            break;
        }
    }
    if (matched == nullptr || matched->patchPath.empty())
        return false;

    const auto patchFile = resolveBatchPath (matched->patchPath, planDir);
    if (! patchFile.existsAsFile())
        return false;

    std::string err;
    if (matched->loader == schemas::BatchLoaderType::OpusOib)
    {
        hosting::VstPresetData preset;
        hosting::OpusOibOptions opts;
        opts.disableReverb = matched->disableReverb;
        if (hosting::loadOpusOibFile (patchFile, preset, err, opts)
            && hosting::applyVstPresetToPlugin (instance, preset, err))
            return true;
        if (! err.empty())
            errorOut = "Batch plan opus_oib fallback failed: " + juce::String (err);
        return false;
    }

    if (matched->loader == schemas::BatchLoaderType::VstPreset)
    {
        hosting::VstPresetData preset;
        if (hosting::loadVstPresetFile (patchFile, preset, err)
            && hosting::applyVstPresetToPlugin (instance, preset, err))
            return true;
        if (! err.empty())
            errorOut = "Batch plan vstpreset fallback failed: " + juce::String (err);
        return false;
    }

    if (matched->loader == schemas::BatchLoaderType::KontaktNkiDnd)
    {
        const auto ext = patchFile.getFileExtension().toLowerCase();
        if (ext == ".nksn" || ext == ".nksf")
        {
            hosting::NksPresetData nks;
            if (hosting::loadNksPresetFile (patchFile, nks, err)
                && hosting::applyNksPresetToPlugin (instance, nks, err))
                return true;
            if (! err.empty())
                errorOut = "Batch plan NKS fallback failed: " + juce::String (err);
            return false;
        }

        const auto snapFile = matched->snapshotPath.empty()
                                  ? juce::File{}
                                  : resolveBatchPath (matched->snapshotPath, planDir);
        if (hosting::loadKontaktNkiIntoPlugin (instance, patchFile, 30000, err, 15000, snapFile))
            return true;
        if (! err.empty())
            errorOut = "Batch plan Kontakt drop fallback failed: " + juce::String (err);
        return false;
    }

    return false;
}

}  // namespace

RestoreResult restorePluginAndPatch (Project&                      project,
                                       hosting::HostedPluginManager& manager,
                                       bool                          allowBatchPlanFallback)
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

    if (! r.patchApplied && allowBatchPlanFallback)
    {
        if (auto* instance = manager.getPluginInstance (r.pluginId))
        {
            juce::String fallbackErr;
            if (tryApplyFromSiblingBatchPlan (project, *instance, fallbackErr))
            {
                r.patchApplied = true;

                // Cache the restored plugin state as patches/patch.yaml so
                // future opens skip the slow batch-plan loader (e.g. Kontakt DnD).
                try
                {
                    juce::MemoryBlock capturedState;
                    instance->getStateInformation (capturedState);
                    if (! capturedState.isEmpty())
                    {
                        const auto patchYaml = project.root().getChildFile ("patches").getChildFile ("patch.yaml");
                        const auto stateBin  = project.root().getChildFile ("patches").getChildFile ("state").getChildFile ("patch.bin");
                        const std::string patchName = ! project.data().name.empty()
                                                          ? project.data().name
                                                          : project.root().getFileName().toStdString();
                        PatchIO::writePatch (patchYaml, stateBin, r.description, capturedState, patchName);
                        project.data().patchYaml = "patches/patch.yaml";
                        ProjectIO::save (project);
                    }
                }
                catch (...)
                {
                    // Non-fatal: the patch is already loaded in the live plugin.
                }
            }
            else if (fallbackErr.isNotEmpty() && r.errorMessage.isEmpty())
            {
                r.errorMessage = fallbackErr;
            }
        }
    }
    return r;
}

}  // namespace vstdelayest::project::PluginLoader
