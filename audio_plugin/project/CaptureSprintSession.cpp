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
#include "CaptureSprintSession.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "../io/ExpressionMapIO.h"
#include "../io/YamlIO.h"
#include "../measure/Cell.h"
#include "../measure/MidiBuilders.h"
#include "../schemas/Articulation.h"
#include "../schemas/Plugin.h"
#include "PatchIO.h"
#include "ProjectIO.h"
#include "ProjectScaffold.h"

namespace vstdelayest::project
{

namespace
{

void importExpressionMapIntoProjectIfMissing (Project&                              proj,
                                              const schemas::BatchInstrument&       inst,
                                              const schemas::SamplingProfileConfig& profile,
                                              const juce::File&                     planDir)
{
    if (inst.expressionMapPath.empty() || proj.hasArticulations())
        return;

    const auto exprFile = juce::File::isAbsolutePath (juce::String (inst.expressionMapPath))
                              ? juce::File (juce::String (inst.expressionMapPath))
                              : planDir.getChildFile (juce::String (inst.expressionMapPath));
    if (! exprFile.existsAsFile())
        return;

    const auto parsed = io::ExpressionMapIO::load (exprFile);
    if (! parsed.ok())
        return;

    const auto artsDir = proj.root().getChildFile ("articulations");
    if (! artsDir.exists())
        artsDir.createDirectory();

    std::set<std::string> usedFilenames;
    for (const auto& slot : parsed.slots)
    {
        const std::string slotName = slot.name.toStdString();
        if (! schemas::matchesArticulationFilters (slotName,
                                                   inst.articulationInclude,
                                                   inst.articulationExclude))
            continue;

        schemas::Articulation art;
        art.name   = slotName;
        if (const auto it = inst.articulationTypeOverrides.find (slotName);
            it != inst.articulationTypeOverrides.end())
            art.type = it->second;
        else
            art.type = slot.suggestedType;
        art.prefix = slot.prefix;
        art.patch  = proj.data().patchYaml;

        if (art.type == schemas::ArticulationType::Legato)
            art.legato = schemas::LegatoConfig {};
        else if (art.type == schemas::ArticulationType::Trill)
        {
            schemas::LegatoConfig lc;
            lc.holdFirstMs = 15;
            lc.intervals   = { 2 };
            lc.directions  = { schemas::LegatoDirection::Up };
            art.legato     = lc;
        }

        const bool cc1Locked = measure::prefixSetsController (art.prefix, 1)
                               || (inst.cc1OffForShorts
                                   && art.type == schemas::ArticulationType::Short);
        const bool cc11Locked = measure::prefixSetsController (art.prefix, 11);

        schemas::resetArticulationToProfile (art, profile, inst, cc1Locked, cc11Locked);

        std::string baseKey = measure::sanitiseArticulationKey (art.name);
        if (baseKey.empty())
            baseKey = "articulation";
        std::string fileKey = baseKey;
        int suffix = 2;
        while (! usedFilenames.insert (fileKey).second)
            fileKey = baseKey + "_" + std::to_string (suffix++);

        const auto artFile = artsDir.getChildFile (juce::String (fileKey) + ".yaml");
        io::YamlIO::saveAtomic (artFile, YAML::Node (art));
    }

    proj.refresh();
    ProjectIO::save (proj);
}

constexpr std::size_t kNoPlanIdx = static_cast<std::size_t> (-1);

juce::File resolveRelativePath (const std::string& rawPath, const juce::File& baseDir)
{
    if (rawPath.empty())
        return {};
    const juce::String p (rawPath);
    if (juce::File::isAbsolutePath (p))
        return juce::File (p);
    if (baseDir.getFullPathName().isNotEmpty())
        return baseDir.getChildFile (p);
    return juce::File::getCurrentWorkingDirectory().getChildFile (p);
}

std::string sanitiseIdSlug (const std::string& raw)
{
    std::string out;
    out.reserve (raw.size());
    bool lastWasSep = false;
    for (const char ch : raw)
    {
        const unsigned char uch = static_cast<unsigned char> (ch);
        if (std::isalnum (uch) != 0)
        {
            out.push_back (static_cast<char> (std::tolower (uch)));
            lastWasSep = false;
        }
        else if (! out.empty() && ! lastWasSep)
        {
            out.push_back ('_');
            lastWasSep = true;
        }
    }
    while (! out.empty() && out.back() == '_')
        out.pop_back();
    return out;
}

std::string escapeForDoubleQuotes (const std::string& raw)
{
    std::string out;
    out.reserve (raw.size());
    for (const char ch : raw)
    {
        if (ch == '\\' || ch == '"' || ch == '$' || ch == '`')
            out.push_back ('\\');
        out.push_back (ch);
    }
    return out;
}

schemas::Plugin makePluginSchema (const juce::PluginDescription& desc,
                                  int                            sampleRate,
                                  int                            blockSize)
{
    schemas::Plugin p;
    p.name = desc.name.toStdString();
    p.path = desc.fileOrIdentifier.toStdString();
    p.host = schemas::HostSettings { sampleRate, blockSize };
    if (auto xml = desc.createXml())
        p.descriptionXml = xml->toString().toStdString();
    return p;
}

std::vector<std::string> cleanFilterList (const std::vector<std::string>& raw)
{
    std::vector<std::string> cleaned;
    cleaned.reserve (raw.size());
    for (const auto& entry : raw)
    {
        const auto trimmed = juce::String (entry).trim();
        if (trimmed.isNotEmpty())
            cleaned.push_back (trimmed.toStdString());
    }
    return cleaned;
}

}  // namespace

// ── Construction ─────────────────────────────────────────────────────────────

CaptureSprintSession::CaptureSprintSession (juce::File userProfilesFileOverride)
    : userProfilesFile (std::move (userProfilesFileOverride)),
      userProfiles (schemas::loadUserSamplingProfiles (userProfilesFile))
{
}

void CaptureSprintSession::setUserProfilesFile (const juce::File& file)
{
    userProfilesFile = file;
    userProfiles     = schemas::loadUserSamplingProfiles (userProfilesFile);
}

// ── Static helpers ───────────────────────────────────────────────────────────

bool CaptureSprintSession::needsPrep (const schemas::BatchInstrument& inst) noexcept
{
    if (inst.status == schemas::BatchItemStatus::Skipped)
        return false;
    return inst.status == schemas::BatchItemStatus::NeedsPrep
        || inst.loader == schemas::BatchLoaderType::NeedsManualPrep;
}

std::string CaptureSprintSession::sanitiseStem (const std::string& raw,
                                                const std::string& fallback)
{
    auto safe = juce::File::createLegalFileName (
        juce::String (raw).replaceCharacter (' ', '-')).trim().toLowerCase();
    while (safe.startsWithChar ('.'))
        safe = safe.substring (1);
    while (safe.endsWithChar ('.'))
        safe = safe.dropLastCharacters (1);
    if (safe.isEmpty())
        return fallback;
    return safe.toStdString();
}

std::vector<juce::File> CaptureSprintSession::findExpressionMapFiles (const juce::File& exprMapFolder)
{
    std::vector<juce::File> raw;
    if (! exprMapFolder.isDirectory())
        return raw;

    std::set<std::string> lowerNames;
    for (const auto& entry : juce::RangedDirectoryIterator (exprMapFolder,
                                                            /*isRecursive=*/false,
                                                            "*",
                                                            juce::File::findFiles))
    {
        const auto f   = entry.getFile();
        const auto ext = f.getFileExtension().toLowerCase();
        if (ext == ".expressionmap" || ext == ".plist")
        {
            raw.push_back (f);
            lowerNames.insert (f.getFileName().toLowerCase().toStdString());
        }
    }

    const bool isArtConductorPath = exprMapFolder.getFullPathName().containsIgnoreCase ("Art Conductor");

    auto isCubaseDirectionsDuplicate = [&] (const juce::File& f) -> bool
    {
        if (f.getFileExtension().toLowerCase() != ".expressionmap")
            return false;

        const juce::String stem = f.getFileNameWithoutExtension();
        juce::String baseWithoutD;
        juce::juce_wchar sep = 0;
        if (stem.endsWithIgnoreCase (" D"))       { baseWithoutD = stem.dropLastCharacters (2); sep = ' '; }
        else if (stem.endsWithIgnoreCase ("_D"))  { baseWithoutD = stem.dropLastCharacters (2); sep = '_'; }
        else if (stem.endsWithIgnoreCase ("-D"))  { baseWithoutD = stem.dropLastCharacters (2); sep = '-'; }
        else
            return false;

        if (isArtConductorPath)
            return true;

        // Outside an Art Conductor path, still skip a " D.expressionmap" if a
        // matching " A.expressionmap" sibling is present in the same folder.
        const auto siblingA = (baseWithoutD + juce::String::charToString (sep) + "A.expressionmap")
                                  .toLowerCase()
                                  .toStdString();
        return lowerNames.count (siblingA) > 0;
    };

    std::vector<juce::File> found;
    found.reserve (raw.size());
    for (const auto& f : raw)
    {
        if (! isCubaseDirectionsDuplicate (f))
            found.push_back (f);
    }

    std::sort (found.begin(), found.end(),
               [] (const juce::File& a, const juce::File& b)
               {
                   const auto an = a.getFileName().toLowerCase();
                   const auto bn = b.getFileName().toLowerCase();
                   if (an != bn)
                       return an < bn;
                   return a.getFullPathName() < b.getFullPathName();
               });

    return found;
}

// ── Plan lifecycle ───────────────────────────────────────────────────────────

bool CaptureSprintSession::loadPlan (const juce::File& batchPlanFile, std::string& outError)
{
    outError.clear();
    try
    {
        auto loadedPlan = schemas::loadBatchPlan (batchPlanFile);
        plan            = std::move (loadedPlan);
        planFile        = batchPlanFile;
        loaded          = true;
        rebuildVisibleIndices (kNoPlanIdx, false);
        return true;
    }
    catch (const std::exception& e)
    {
        outError = e.what();
        return false;
    }
}

bool CaptureSprintSession::createFromExpressionMapsFolder (const juce::File&          exprMapFolder,
                                                           const juce::File&          outputRoot,
                                                           const std::string&         libraryName,
                                                           const juce::File&          planOutputFile,
                                                           std::string&               outError,
                                                           const CreateSprintOptions& opts)
{
    outError.clear();

    if (! exprMapFolder.isDirectory())
    {
        outError = "Expression maps folder does not exist: "
                   + exprMapFolder.getFullPathName().toStdString();
        return false;
    }
    if (outputRoot.getFullPathName().isEmpty())
    {
        outError = "Output root folder must not be empty.";
        return false;
    }
    if (planOutputFile.getFullPathName().isEmpty())
    {
        outError = "Plan output file path must not be empty.";
        return false;
    }

    const auto mapFiles = findExpressionMapFiles (exprMapFolder);
    if (mapFiles.empty())
    {
        outError = "No .expressionmap or .plist files found in "
                   + exprMapFolder.getFullPathName().toStdString();
        return false;
    }

    if (! outputRoot.exists())
    {
        if (const auto res = outputRoot.createDirectory(); ! res.wasOk())
        {
            outError = "Could not create output root folder: " + res.getErrorMessage().toStdString();
            return false;
        }
    }

    const std::string effectiveLibrary = libraryName.empty()
                                             ? exprMapFolder.getFileName().toStdString()
                                             : libraryName;
    const std::string libSlug = sanitiseIdSlug (effectiveLibrary);

    const std::string profName = schemas::normalizeSamplingProfileName (opts.samplingProfile);

    const auto planDir = planOutputFile.getParentDirectory();
    auto toPlanRelative = [&planDir] (const juce::File& target) -> std::string
    {
        if (target == planDir)
            return ".";
        if (target.isAChildOf (planDir))
            return target.getRelativePathFrom (planDir).replaceCharacter ('\\', '/').toStdString();
        return target.getFullPathName().toStdString();
    };

    schemas::BatchPlan newPlan;
    newPlan.schemaVersion = 1;
    newPlan.name          = effectiveLibrary + " Capture Sprint";
    newPlan.outputRoot    = toPlanRelative (outputRoot);

    if (! schemas::isBuiltInSamplingProfile (profName))
    {
        if (const auto cfg = getProfileConfig (profName))
            newPlan.profiles[profName] = *cfg;
    }

    std::set<std::string> usedIds;
    std::set<std::string> usedDirs;

    for (const auto& mapFile : mapFiles)
    {
        const std::string instName = mapFile.getFileNameWithoutExtension().toStdString();
        std::string instSlug = sanitiseIdSlug (instName);
        if (instSlug.empty())
            instSlug = "instrument";

        std::string baseId = libSlug.empty() ? instSlug : (libSlug + "_" + instSlug);
        std::string uniqueId = baseId;
        int suffix = 2;
        while (! usedIds.insert (uniqueId).second)
            uniqueId = baseId + "_" + std::to_string (suffix++);

        std::string baseDir = sanitiseStem (instName, "instrument");
        std::string uniqueDir = baseDir;
        int dirSuffix = 2;
        while (! usedDirs.insert (uniqueDir).second)
            uniqueDir = baseDir + "_" + std::to_string (dirSuffix++);

        schemas::BatchInstrument inst;
        inst.id                = uniqueId;
        inst.library           = effectiveLibrary;
        inst.instrument        = instName;
        inst.projectDir        = uniqueDir;
        inst.priority          = 2;
        inst.status            = schemas::BatchItemStatus::NeedsPrep;
        inst.loader            = schemas::BatchLoaderType::NeedsManualPrep;
        inst.expressionMapPath = toPlanRelative (mapFile);
        inst.samplingProfile   = profName;
        inst.cc1OffForShorts   = opts.cc1OffForShorts;

        newPlan.instruments.push_back (std::move (inst));
    }

    try
    {
        schemas::saveBatchPlan (planOutputFile, newPlan);
    }
    catch (const std::exception& e)
    {
        outError = std::string ("Failed to save batch_plan.yaml: ") + e.what();
        return false;
    }

    plan     = std::move (newPlan);
    planFile = planOutputFile;
    loaded   = true;
    rebuildVisibleIndices (kNoPlanIdx, false);
    return true;
}

// ── Filtering & navigation ───────────────────────────────────────────────────

void CaptureSprintSession::setShowAll (bool showAllInstruments)
{
    if (showAll == showAllInstruments)
        return;

    std::size_t currentPlanIdx = kNoPlanIdx;
    if (currentVisibleIdx >= 0 && static_cast<std::size_t> (currentVisibleIdx) < visible.size())
        currentPlanIdx = visible[static_cast<std::size_t> (currentVisibleIdx)];

    showAll = showAllInstruments;
    rebuildVisibleIndices (currentPlanIdx, false);
}

bool CaptureSprintSession::selectIndex (int visibleIdx)
{
    if (visibleIdx < 0 || static_cast<std::size_t> (visibleIdx) >= visible.size())
        return false;
    currentVisibleIdx = visibleIdx;
    return true;
}

bool CaptureSprintSession::previous()
{
    if (currentVisibleIdx <= 0)
        return false;
    --currentVisibleIdx;
    return true;
}

bool CaptureSprintSession::skipCurrent()
{
    if (currentVisibleIdx < 0
        || static_cast<std::size_t> (currentVisibleIdx + 1) >= visible.size())
    {
        return false;
    }
    ++currentVisibleIdx;
    return true;
}

bool CaptureSprintSession::markSkipped (std::string& outError)
{
    outError.clear();
    auto* inst = currentInstrument();
    if (inst == nullptr)
    {
        outError = "No active instrument selected.";
        return false;
    }

    const std::size_t planIdx = visible[static_cast<std::size_t> (currentVisibleIdx)];
    const auto previousInst   = *inst;
    inst->status              = schemas::BatchItemStatus::Skipped;
    inst->lastUpdatedUtc      = juce::Time::getCurrentTime().toISO8601 (true).toStdString();

    try
    {
        schemas::saveBatchPlan (planFile, plan);
    }
    catch (const std::exception& e)
    {
        *inst = previousInst;
        outError = std::string ("Failed to save batch_plan.yaml: ") + e.what();
        return false;
    }

    rebuildVisibleIndices (planIdx, /*preferNextAfterPlanIdx=*/true);
    return true;
}

void CaptureSprintSession::setCurrentSetupNotes (const std::string& notes)
{
    if (auto* inst = currentInstrument())
        inst->setupNotes = notes;
}

bool CaptureSprintSession::setCurrentPriority (int priority, std::string& outError)
{
    outError.clear();
    auto* inst = currentInstrument();
    if (inst == nullptr)
    {
        outError = "No active instrument selected.";
        return false;
    }

    const int clamped = std::clamp (priority, 1, 4);
    if (inst->priority == clamped)
        return true;

    const auto previousInst = *inst;
    inst->priority          = clamped;
    inst->lastUpdatedUtc    = juce::Time::getCurrentTime().toISO8601 (true).toStdString();

    if (loaded && planFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveBatchPlan (planFile, plan);
        }
        catch (const std::exception& e)
        {
            *inst    = previousInst;
            outError = std::string ("Failed to save batch_plan.yaml: ") + e.what();
            return false;
        }
    }
    return true;
}

bool CaptureSprintSession::setCurrentSamplingProfile (const std::string& profileName,
                                                      std::string&       outError)
{
    outError.clear();
    auto* inst = currentInstrument();
    if (inst == nullptr)
    {
        outError = "No active instrument selected.";
        return false;
    }

    const std::string normName = schemas::normalizeSamplingProfileName (profileName);
    const auto cfg = getProfileConfig (normName);
    if (! cfg.has_value())
    {
        outError = "Unknown sampling profile '" + normName + "'.";
        return false;
    }

    const bool isCustom = ! schemas::isBuiltInSamplingProfile (normName);
    const bool alreadyEmbedded = ! isCustom
                                 || (plan.profiles.count (normName) > 0
                                     && plan.profiles.at (normName) == *cfg);

    if (inst->samplingProfile == normName && alreadyEmbedded)
        return true;

    const auto previousInst     = *inst;
    const auto previousProfiles = plan.profiles;

    inst->samplingProfile = normName;
    if (isCustom)
        plan.profiles[normName] = *cfg;

    if (inst->status == schemas::BatchItemStatus::Done)
    {
        inst->status = schemas::BatchItemStatus::Pending;
        inst->lastError.clear();
    }
    inst->lastUpdatedUtc = juce::Time::getCurrentTime().toISO8601 (true).toStdString();

    if (loaded && planFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveBatchPlan (planFile, plan);
        }
        catch (const std::exception& e)
        {
            *inst         = previousInst;
            plan.profiles = previousProfiles;
            outError      = std::string ("Failed to save batch_plan.yaml: ") + e.what();
            return false;
        }
    }

    updateInstrumentArticulationsOnDisk (*inst, *cfg);
    return true;
}

std::vector<std::string> CaptureSprintSession::availableProfileNames() const
{
    std::vector<std::string> names = schemas::builtInSamplingProfileNames();
    std::set<std::string> custom;
    for (const auto& [k, _] : plan.profiles)
    {
        if (! k.empty() && ! schemas::isBuiltInSamplingProfile (k))
            custom.insert (k);
    }
    for (const auto& [k, _] : userProfiles)
    {
        if (! k.empty() && ! schemas::isBuiltInSamplingProfile (k))
            custom.insert (k);
    }
    for (const auto& k : custom)
        names.push_back (k);
    return names;
}

std::optional<schemas::SamplingProfileConfig> CaptureSprintSession::getProfileConfig (
    const std::string& name) const
{
    return schemas::resolveSamplingProfile (plan, name, &userProfiles);
}

bool CaptureSprintSession::saveCustomProfile (const std::string&                    name,
                                              const schemas::SamplingProfileConfig& cfg,
                                              std::string&                          outError)
{
    outError.clear();
    const std::string trimmed = juce::String (name).trim().toStdString();
    if (trimmed.empty())
    {
        outError = "Profile name must not be empty.";
        return false;
    }
    if (schemas::isBuiltInSamplingProfile (trimmed))
    {
        outError = "Cannot overwrite built-in profile '" + trimmed + "'. Use Duplicate to create a custom copy.";
        return false;
    }

    std::vector<std::string> valErrors;
    if (! schemas::validateSamplingProfileConfig (cfg, "profile '" + trimmed + "'", valErrors))
    {
        outError = valErrors.empty() ? "Invalid profile configuration." : valErrors.front();
        return false;
    }

    const auto previousUserProfiles = userProfiles;
    userProfiles[trimmed] = cfg;

    if (userProfilesFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveUserSamplingProfiles (userProfiles, userProfilesFile);
        }
        catch (const std::exception& e)
        {
            userProfiles = previousUserProfiles;
            outError     = std::string ("Failed to save profiles.yaml: ") + e.what();
            return false;
        }
    }

    // Update plan.profiles if the active plan already defines or references this profile.
    bool planReferencesProfile = plan.profiles.count (trimmed) > 0;
    if (! planReferencesProfile)
    {
        for (const auto& inst : plan.instruments)
        {
            if (inst.samplingProfile == trimmed)
            {
                planReferencesProfile = true;
                break;
            }
        }
    }

    if (planReferencesProfile)
    {
        const auto previousPlanProfiles = plan.profiles;
        plan.profiles[trimmed] = cfg;
        if (loaded && planFile.getFullPathName().isNotEmpty())
        {
            try
            {
                schemas::saveBatchPlan (planFile, plan);
            }
            catch (const std::exception& e)
            {
                plan.profiles = previousPlanProfiles;
                outError      = std::string ("Saved user profile, but failed to update batch_plan.yaml: ") + e.what();
                return false;
            }
        }
        for (const auto& inst : plan.instruments)
        {
            if (inst.samplingProfile == trimmed)
                updateInstrumentArticulationsOnDisk (inst, cfg);
        }
    }

    return true;
}

bool CaptureSprintSession::deleteCustomProfile (const std::string& name, std::string& outError)
{
    outError.clear();
    const std::string trimmed = juce::String (name).trim().toStdString();
    if (trimmed.empty())
    {
        outError = "Profile name must not be empty.";
        return false;
    }
    if (schemas::isBuiltInSamplingProfile (trimmed))
    {
        outError = "Cannot delete built-in profile '" + trimmed + "'.";
        return false;
    }

    const auto previousUserProfiles = userProfiles;
    const bool removedFromUser = userProfiles.erase (trimmed) > 0;
    if (removedFromUser && userProfilesFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveUserSamplingProfiles (userProfiles, userProfilesFile);
        }
        catch (const std::exception& e)
        {
            userProfiles = previousUserProfiles;
            outError     = std::string ("Failed to update profiles.yaml: ") + e.what();
            return false;
        }
    }

    const auto previousPlan = plan;
    bool planChanged = plan.profiles.erase (trimmed) > 0;
    std::vector<std::size_t> resetIndices;
    for (std::size_t i = 0; i < plan.instruments.size(); ++i)
    {
        if (plan.instruments[i].samplingProfile == trimmed)
        {
            plan.instruments[i].samplingProfile = "full";
            plan.instruments[i].lastUpdatedUtc  = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
            resetIndices.push_back (i);
            planChanged = true;
        }
    }

    if (planChanged && loaded && planFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveBatchPlan (planFile, plan);
        }
        catch (const std::exception& e)
        {
            plan     = previousPlan;
            outError = std::string ("Failed to save batch_plan.yaml: ") + e.what();
            return false;
        }
    }

    if (! resetIndices.empty())
    {
        const auto fullCfg = *schemas::getBuiltInSamplingProfile ("full");
        for (const std::size_t idx : resetIndices)
            updateInstrumentArticulationsOnDisk (plan.instruments[idx], fullCfg);
    }

    return true;
}

void CaptureSprintSession::updateInstrumentArticulationsOnDisk (
    const schemas::BatchInstrument&       inst,
    const schemas::SamplingProfileConfig& cfg) const
{
    const auto projDir = resolveInstrumentProjectDir (inst);
    if (! projDir.getChildFile ("project.yaml").existsAsFile())
        return;

    try
    {
        const auto proj = ProjectIO::load (projDir);
        for (const auto& artFile : proj.articulationFiles())
        {
            auto art = io::YamlIO::load (artFile).as<schemas::Articulation>();
            const bool cc1Locked = measure::prefixSetsController (art.prefix, 1)
                                   || (inst.cc1OffForShorts
                                       && art.type == schemas::ArticulationType::Short);
            const bool cc11Locked = measure::prefixSetsController (art.prefix, 11);
            schemas::resetArticulationToProfile (art, cfg, inst, cc1Locked, cc11Locked);
            io::YamlIO::saveAtomic (artFile, YAML::Node (art));
        }
    }
    catch (...)
    {
        // Non-fatal: batch_plan.yaml is already saved; individual articulation errors
        // will surface on run.
    }
}

bool CaptureSprintSession::setCurrentCc1OffForShorts (bool enabled, std::string& outError)
{
    outError.clear();
    auto* inst = currentInstrument();
    if (inst == nullptr)
    {
        outError = "No active instrument selected.";
        return false;
    }

    if (inst->cc1OffForShorts == enabled)
        return true;

    const auto previousInst = *inst;
    inst->cc1OffForShorts   = enabled;
    if (inst->status == schemas::BatchItemStatus::Done)
    {
        inst->status = schemas::BatchItemStatus::Pending;
        inst->lastError.clear();
    }
    inst->lastUpdatedUtc = juce::Time::getCurrentTime().toISO8601 (true).toStdString();

    if (loaded && planFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveBatchPlan (planFile, plan);
        }
        catch (const std::exception& e)
        {
            *inst    = previousInst;
            outError = std::string ("Failed to save batch_plan.yaml: ") + e.what();
            return false;
        }
    }

    // Propagate CC1-on-Shorts change to existing Short articulation YAMLs on disk
    // (unless the articulation prefix itself sends CC1).
    const auto projDir = resolveInstrumentProjectDir (*inst);
    if (projDir.getChildFile ("project.yaml").existsAsFile())
    {
        try
        {
            const auto proj = ProjectIO::load (projDir);
            for (const auto& artFile : proj.articulationFiles())
            {
                auto art = io::YamlIO::load (artFile).as<schemas::Articulation>();
                if (art.type != schemas::ArticulationType::Short)
                    continue;
                if (measure::prefixSetsController (art.prefix, 1))
                    continue;

                if (enabled)
                    art.cc1Override = std::vector<int> { -1 };
                else if (! inst->cc1.empty())
                    art.cc1Override = inst->cc1;
                else if (const auto profCfg = getProfileConfig (inst->samplingProfile);
                         profCfg.has_value() && ! profCfg->cc1.empty())
                    art.cc1Override = profCfg->cc1;
                else
                    art.cc1Override.reset();

                io::YamlIO::saveAtomic (artFile, YAML::Node (art));
            }
        }
        catch (...)
        {
            // Non-fatal: batch_plan.yaml is already saved.
        }
    }

    return true;
}

bool CaptureSprintSession::setCurrentArticulationFilters (std::vector<std::string> include,
                                                          std::vector<std::string> exclude,
                                                          std::string&             outError)
{
    outError.clear();
    auto* inst = currentInstrument();
    if (inst == nullptr)
    {
        outError = "No active instrument selected.";
        return false;
    }

    auto cleanInc = cleanFilterList (include);
    auto cleanExc = cleanFilterList (exclude);
    if (inst->articulationInclude == cleanInc && inst->articulationExclude == cleanExc)
        return true;

    const auto previousInst   = *inst;
    inst->articulationInclude = std::move (cleanInc);
    inst->articulationExclude = std::move (cleanExc);
    if (inst->status == schemas::BatchItemStatus::Done)
    {
        inst->status = schemas::BatchItemStatus::Pending;
        inst->lastError.clear();
    }
    inst->lastUpdatedUtc = juce::Time::getCurrentTime().toISO8601 (true).toStdString();

    if (loaded && planFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveBatchPlan (planFile, plan);
        }
        catch (const std::exception& e)
        {
            *inst    = previousInst;
            outError = std::string ("Failed to save batch_plan.yaml: ") + e.what();
            return false;
        }
    }
    return true;
}

std::vector<SprintArticulationRow> CaptureSprintSession::currentArticulationRows() const
{
    std::vector<SprintArticulationRow> rows;
    const auto* inst = currentInstrument();
    if (inst == nullptr)
        return rows;

    // Load any existing on-disk articulation types for this project so manual
    // edits made outside Capture Sprint are preserved.
    std::map<std::string, schemas::ArticulationType> onDiskTypes;
    std::vector<schemas::Articulation> onDiskArts;
    const auto projDir = resolveInstrumentProjectDir (*inst);
    if (projDir.getChildFile ("project.yaml").existsAsFile())
    {
        try
        {
            const auto proj = ProjectIO::load (projDir);
            for (const auto& artFile : proj.articulationFiles())
            {
                auto art = io::YamlIO::load (artFile).as<schemas::Articulation>();
                onDiskTypes[art.name] = art.type;
                onDiskArts.push_back (std::move (art));
            }
        }
        catch (...)
        {
        }
    }

    const auto planDir = planFile.getParentDirectory();
    const auto exprFile = resolveRelativePath (inst->expressionMapPath, planDir);
    if (exprFile.existsAsFile())
    {
        const auto parsed = io::ExpressionMapIO::load (exprFile);
        if (parsed.ok())
        {
            rows.reserve (parsed.slots.size());
            for (const auto& slot : parsed.slots)
            {
                SprintArticulationRow row;
                row.name = slot.name.toStdString();
                if (const auto it = inst->articulationTypeOverrides.find (row.name);
                    it != inst->articulationTypeOverrides.end())
                    row.type = it->second;
                else if (const auto itDisk = onDiskTypes.find (row.name);
                         itDisk != onDiskTypes.end())
                    row.type = itDisk->second;
                else
                    row.type = slot.suggestedType;

                row.measure = schemas::matchesArticulationFilters (
                    row.name, inst->articulationInclude, inst->articulationExclude);
                rows.push_back (std::move (row));
            }
            return rows;
        }
    }

    // Fallback: no expression map — list existing project articulations if any.
    rows.reserve (onDiskArts.size());
    for (const auto& art : onDiskArts)
    {
        SprintArticulationRow row;
        row.name = art.name;
        if (const auto it = inst->articulationTypeOverrides.find (row.name);
            it != inst->articulationTypeOverrides.end())
            row.type = it->second;
        else
            row.type = art.type;
        row.measure = schemas::matchesArticulationFilters (
            row.name, inst->articulationInclude, inst->articulationExclude);
        rows.push_back (std::move (row));
    }
    return rows;
}

bool CaptureSprintSession::setCurrentArticulationConfig (
    const std::vector<SprintArticulationRow>& rows,
    std::string&                              outError)
{
    outError.clear();
    auto* inst = currentInstrument();
    if (inst == nullptr)
    {
        outError = "No active instrument selected.";
        return false;
    }

    // Build exact include/exclude lists from Measure booleans.
    std::vector<std::string> newInc;
    std::vector<std::string> newExc;
    bool allIncluded = true;
    bool anyIncluded = false;
    for (const auto& r : rows)
    {
        if (r.measure)
            anyIncluded = true;
        else
            allIncluded = false;
    }

    if (! allIncluded)
    {
        if (! anyIncluded)
        {
            newExc.push_back ("*");
        }
        else
        {
            for (const auto& r : rows)
            {
                if (r.measure)
                    newInc.push_back ("=" + r.name);
                else
                    newExc.push_back ("=" + r.name);
            }
        }
    }

    // Compare types against expression map suggested defaults so only actual
    // overrides are persisted in batch_plan.yaml.
    std::map<std::string, schemas::ArticulationType> suggestedByName;
    const auto exprFile = resolveRelativePath (inst->expressionMapPath, planFile.getParentDirectory());
    if (exprFile.existsAsFile())
    {
        const auto parsed = io::ExpressionMapIO::load (exprFile);
        if (parsed.ok())
        {
            for (const auto& slot : parsed.slots)
                suggestedByName[slot.name.toStdString()] = slot.suggestedType;
        }
    }

    std::map<std::string, schemas::ArticulationType> newOverrides;
    for (const auto& r : rows)
    {
        const auto it = suggestedByName.find (r.name);
        if (it == suggestedByName.end() || it->second != r.type)
            newOverrides[r.name] = r.type;
    }

    if (inst->articulationInclude == newInc
        && inst->articulationExclude == newExc
        && inst->articulationTypeOverrides == newOverrides)
    {
        return true;
    }

    const auto previousInst         = *inst;
    inst->articulationInclude       = std::move (newInc);
    inst->articulationExclude       = std::move (newExc);
    inst->articulationTypeOverrides = std::move (newOverrides);
    if (inst->status == schemas::BatchItemStatus::Done)
    {
        inst->status = schemas::BatchItemStatus::Pending;
        inst->lastError.clear();
    }
    inst->lastUpdatedUtc = juce::Time::getCurrentTime().toISO8601 (true).toStdString();

    if (loaded && planFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveBatchPlan (planFile, plan);
        }
        catch (const std::exception& e)
        {
            *inst    = previousInst;
            outError = std::string ("Failed to save batch_plan.yaml: ") + e.what();
            return false;
        }
    }

    // If the project was already captured on disk, re-sync its articulations
    // directory so Measure and Type edits take effect immediately.
    const auto projDir = resolveInstrumentProjectDir (*inst);
    if (projDir.getChildFile ("project.yaml").existsAsFile())
    {
        try
        {
            auto proj = ProjectIO::load (projDir);
            const auto profCfg = getProfileConfig (inst->samplingProfile)
                                     .value_or (*schemas::getBuiltInSamplingProfile ("full"));
            if (exprFile.existsAsFile())
            {
                for (const auto& f : proj.articulationFiles())
                    f.deleteFile();
                proj.refresh();
                importExpressionMapIntoProjectIfMissing (proj, *inst, profCfg, planFile.getParentDirectory());
            }
            else
            {
                for (const auto& artFile : proj.articulationFiles())
                {
                    auto art = io::YamlIO::load (artFile).as<schemas::Articulation>();
                    if (! schemas::matchesArticulationFilters (
                            art.name, inst->articulationInclude, inst->articulationExclude))
                    {
                        artFile.deleteFile();
                        continue;
                    }
                    if (const auto it = inst->articulationTypeOverrides.find (art.name);
                        it != inst->articulationTypeOverrides.end() && art.type != it->second)
                    {
                        art.type = it->second;
                        if (art.type == schemas::ArticulationType::Legato && ! art.legato.has_value())
                            art.legato = schemas::LegatoConfig {};
                        else if (art.type == schemas::ArticulationType::Trill)
                        {
                            schemas::LegatoConfig lc;
                            lc.holdFirstMs = 15;
                            lc.intervals   = { 2 };
                            lc.directions  = { schemas::LegatoDirection::Up };
                            art.legato     = lc;
                        }
                        else if (art.type != schemas::ArticulationType::Legato)
                        {
                            art.legato.reset();
                        }
                        const bool cc1Locked = measure::prefixSetsController (art.prefix, 1)
                                               || (inst->cc1OffForShorts
                                                   && art.type == schemas::ArticulationType::Short);
                        const bool cc11Locked = measure::prefixSetsController (art.prefix, 11);
                        schemas::resetArticulationToProfile (art, profCfg, *inst, cc1Locked, cc11Locked);
                        io::YamlIO::saveAtomic (artFile, YAML::Node (art));
                    }
                }
                proj.refresh();
                ProjectIO::save (proj);
            }
        }
        catch (...)
        {
        }
    }

    return true;
}

bool CaptureSprintSession::resetCurrentToPending (std::string& outError)
{
    outError.clear();
    auto* inst = currentInstrument();
    if (inst == nullptr)
    {
        outError = "No active instrument selected.";
        return false;
    }
    if (inst->loader == schemas::BatchLoaderType::NeedsManualPrep)
    {
        outError = "Capture a patch first before queuing this instrument.";
        return false;
    }
    if (inst->status == schemas::BatchItemStatus::Pending)
        return true;

    const auto previousInst = *inst;
    inst->status            = schemas::BatchItemStatus::Pending;
    inst->lastError.clear();
    inst->lastUpdatedUtc    = juce::Time::getCurrentTime().toISO8601 (true).toStdString();

    if (loaded && planFile.getFullPathName().isNotEmpty())
    {
        try
        {
            schemas::saveBatchPlan (planFile, plan);
        }
        catch (const std::exception& e)
        {
            *inst    = previousInst;
            outError = std::string ("Failed to save batch_plan.yaml: ") + e.what();
            return false;
        }
    }
    return true;
}

// ── Capture ──────────────────────────────────────────────────────────────────

bool CaptureSprintSession::captureCurrent (const juce::PluginDescription& pluginDesc,
                                           const juce::MemoryBlock&       state,
                                           int                            sampleRate,
                                           int                            blockSize,
                                           std::string&                   outError)
{
    outError.clear();

    auto* inst = currentInstrument();
    if (inst == nullptr)
    {
        outError = "No active instrument selected.";
        return false;
    }
    if (state.getSize() == 0)
    {
        outError = "Plugin returned an empty state blob.";
        return false;
    }
    if (planFile.getFullPathName().isEmpty())
    {
        outError = "No batch_plan.yaml path is associated with this session.";
        return false;
    }

    const std::size_t capturedPlanIdx = visible[static_cast<std::size_t> (currentVisibleIdx)];
    const auto        previousInst    = *inst;
    const juce::File  projectDir      = resolveInstrumentProjectDir (*inst);
    if (projectDir.getFullPathName().isEmpty())
    {
        outError = "Could not resolve project_dir for instrument '" + inst->id + "'.";
        return false;
    }

    try
    {
        // 1. Load or scaffold <project_dir>
        Project proj = projectDir.getChildFile ("project.yaml").existsAsFile()
                           ? ProjectIO::load (projectDir)
                           : ProjectScaffold::create (
                                 projectDir,
                                 inst->instrument.empty() ? inst->id : inst->instrument);

        // 2. Write <project_dir>/plugin.yaml
        const auto pluginSchema = makePluginSchema (pluginDesc, sampleRate, blockSize);
        io::YamlIO::saveAtomic (projectDir.getChildFile ("plugin.yaml"),
                                YAML::convert<schemas::Plugin>::encode (pluginSchema));

        // 3. Write <project_dir>/patches/<sanitized_name>.yaml + state sidecar
        const std::string stem = sanitiseStem (
            inst->instrument.empty() ? inst->id : inst->instrument, "patch");
        const auto patchYamlPath = projectDir.getChildFile ("patches")
                                             .getChildFile (juce::String (stem) + ".yaml");
        const auto stateBinPath  = projectDir.getChildFile ("patches/state")
                                             .getChildFile (juce::String (stem) + ".bin");

        PatchIO::writePatch (patchYamlPath, stateBinPath, pluginDesc, state, stem);

        // 4. Update project.yaml
        const std::string relPatchPath = patchYamlPath.getRelativePathFrom (projectDir)
                                                      .replaceCharacter ('\\', '/')
                                                      .toStdString();
        proj.data().pluginYaml = "plugin.yaml";
        proj.data().patchYaml  = relPatchPath;
        if (proj.data().notes.empty() && ! inst->setupNotes.empty())
            proj.data().notes = inst->setupNotes;
        ProjectIO::save (proj);

        // 4b. Import expression map articulations into <project_dir>/articulations/*.yaml
        //     so both GUI "Run Ready in Batch Queue…" and opening the project directly work
        //     immediately without a separate import step.
        const auto activeProfile = getProfileConfig (inst->samplingProfile)
                                       .value_or (*schemas::getBuiltInSamplingProfile ("full"));
        importExpressionMapIntoProjectIfMissing (proj, *inst, activeProfile, planFile.getParentDirectory());

        // 5. Update BatchInstrument and atomically save batch_plan.yaml
        inst->loader         = schemas::BatchLoaderType::SavedPatch;
        inst->patchPath      = relPatchPath;
        inst->status         = schemas::BatchItemStatus::Pending;
        inst->pluginName     = pluginDesc.name.toStdString();
        inst->pluginFormat   = pluginDesc.pluginFormatName.toStdString();
        inst->pluginPath     = pluginDesc.fileOrIdentifier.toStdString();
        inst->lastError.clear();
        inst->lastUpdatedUtc = juce::Time::getCurrentTime().toISO8601 (true).toStdString();

        schemas::saveBatchPlan (planFile, plan);
    }
    catch (const std::exception& e)
    {
        *inst = previousInst;
        outError = e.what();
        return false;
    }

    // 6. Advance automatically to the next uncaptured item
    rebuildVisibleIndices (capturedPlanIdx, /*preferNextAfterPlanIdx=*/true);
    return true;
}

// ── Queries ──────────────────────────────────────────────────────────────────

const schemas::BatchInstrument* CaptureSprintSession::currentInstrument() const noexcept
{
    if (currentVisibleIdx < 0 || static_cast<std::size_t> (currentVisibleIdx) >= visible.size())
        return nullptr;
    const std::size_t idx = visible[static_cast<std::size_t> (currentVisibleIdx)];
    if (idx >= plan.instruments.size())
        return nullptr;
    return &plan.instruments[idx];
}

schemas::BatchInstrument* CaptureSprintSession::currentInstrument() noexcept
{
    if (currentVisibleIdx < 0 || static_cast<std::size_t> (currentVisibleIdx) >= visible.size())
        return nullptr;
    const std::size_t idx = visible[static_cast<std::size_t> (currentVisibleIdx)];
    if (idx >= plan.instruments.size())
        return nullptr;
    return &plan.instruments[idx];
}

int CaptureSprintSession::capturedCount() const noexcept
{
    int count = 0;
    for (const auto& inst : plan.instruments)
    {
        if (inst.loader == schemas::BatchLoaderType::SavedPatch
            && (inst.status == schemas::BatchItemStatus::Pending
                || inst.status == schemas::BatchItemStatus::Done))
        {
            ++count;
        }
    }
    return count;
}

int CaptureSprintSession::needsPrepCount() const noexcept
{
    int count = 0;
    for (const auto& inst : plan.instruments)
    {
        if (needsPrep (inst))
            ++count;
    }
    return count;
}

juce::File CaptureSprintSession::resolveInstrumentProjectDir (const schemas::BatchInstrument& inst) const
{
    if (inst.projectDir.empty())
        return {};
    const juce::String raw (inst.projectDir);
    if (juce::File::isAbsolutePath (raw))
        return juce::File (raw);

    const auto planDir = planFile.getParentDirectory();
    if (! plan.outputRoot.empty())
    {
        const auto root = resolveRelativePath (plan.outputRoot, planDir);
        return root.getChildFile (raw);
    }
    return planDir.getChildFile (raw);
}

void CaptureSprintSession::ensureReadyProjectsHaveArticulations() const
{
    if (! loaded)
        return;

    const auto planDir = planFile.getParentDirectory();
    for (const auto& inst : plan.instruments)
    {
        if (inst.loader != schemas::BatchLoaderType::SavedPatch
            || (inst.status != schemas::BatchItemStatus::Pending
                && inst.status != schemas::BatchItemStatus::Done))
        {
            continue;
        }
        const auto dir = resolveInstrumentProjectDir (inst);
        if (! dir.getChildFile ("project.yaml").existsAsFile())
            continue;

        try
        {
            auto proj = ProjectIO::load (dir);
            const auto activeProfile = getProfileConfig (inst.samplingProfile)
                                           .value_or (*schemas::getBuiltInSamplingProfile ("full"));
            importExpressionMapIntoProjectIfMissing (proj, inst, activeProfile, planDir);
        }
        catch (...)
        {
            // Best-effort backfill; individual project errors are surfaced by BatchRunner.
        }
    }
}

std::vector<juce::File> CaptureSprintSession::readyProjectDirs() const
{
    std::vector<juce::File> dirs;
    if (! loaded)
        return dirs;

    for (const auto& inst : plan.instruments)
    {
        if (inst.loader == schemas::BatchLoaderType::SavedPatch
            && (inst.status == schemas::BatchItemStatus::Pending
                || inst.status == schemas::BatchItemStatus::Running))
        {
            const auto dir = resolveInstrumentProjectDir (inst);
            if (dir.getChildFile ("project.yaml").existsAsFile())
                dirs.push_back (dir);
        }
    }
    return dirs;
}

std::string CaptureSprintSession::cliCommand() const
{
    if (planFile.getFullPathName().isEmpty())
        return "./vstdelayest-cli run-batch \"<batch_plan.yaml>\"";
    return "./vstdelayest-cli run-batch \""
           + escapeForDoubleQuotes (planFile.getFullPathName().toStdString()) + "\"";
}

// ── Private helpers ──────────────────────────────────────────────────────────

void CaptureSprintSession::rebuildVisibleIndices (std::size_t preferredPlanIdx,
                                                  bool        preferNextAfterPlanIdx)
{
    visible.clear();
    for (std::size_t i = 0; i < plan.instruments.size(); ++i)
    {
        if (showAll || needsPrep (plan.instruments[i]))
            visible.push_back (i);
    }

    if (visible.empty())
    {
        currentVisibleIdx = -1;
        return;
    }

    if (preferNextAfterPlanIdx && preferredPlanIdx != kNoPlanIdx)
    {
        // Prefer the next item needing prep after preferredPlanIdx (wrapping around).
        for (std::size_t vi = 0; vi < visible.size(); ++vi)
        {
            if (visible[vi] > preferredPlanIdx && needsPrep (plan.instruments[visible[vi]]))
            {
                currentVisibleIdx = static_cast<int> (vi);
                return;
            }
        }
        for (std::size_t vi = 0; vi < visible.size(); ++vi)
        {
            if (needsPrep (plan.instruments[visible[vi]]))
            {
                currentVisibleIdx = static_cast<int> (vi);
                return;
            }
        }
        // If no items need prep anymore (e.g. showAll == true), advance to next item.
        for (std::size_t vi = 0; vi < visible.size(); ++vi)
        {
            if (visible[vi] > preferredPlanIdx)
            {
                currentVisibleIdx = static_cast<int> (vi);
                return;
            }
        }
        currentVisibleIdx = static_cast<int> (visible.size()) - 1;
        return;
    }

    if (preferredPlanIdx != kNoPlanIdx)
    {
        for (std::size_t vi = 0; vi < visible.size(); ++vi)
        {
            if (visible[vi] == preferredPlanIdx)
            {
                currentVisibleIdx = static_cast<int> (vi);
                return;
            }
        }
    }

    currentVisibleIdx = 0;
}

std::vector<std::string> cleanFilterList (const std::vector<std::string>& raw)
{
    std::vector<std::string> cleaned;
    cleaned.reserve (raw.size());
    for (const auto& entry : raw)
    {
        const auto trimmed = juce::String (entry).trim();
        if (trimmed.isNotEmpty())
            cleaned.push_back (trimmed.toStdString());
    }
    return cleaned;
}

}  // namespace vstdelayest::project
