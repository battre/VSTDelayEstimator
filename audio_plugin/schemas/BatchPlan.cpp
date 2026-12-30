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
#include "BatchPlan.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "../io/YamlIO.h"

namespace vstdelayest::schemas
{

namespace
{

std::string toLowerAscii (const std::string& s)
{
    std::string out;
    out.reserve (s.size());
    for (const char c : s)
        out.push_back (static_cast<char> (std::tolower (static_cast<unsigned char> (c))));
    return out;
}

bool globMatchLower (const std::string& pattern, const std::string& text)
{
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t starIdx = std::string::npos;
    std::size_t matchIdx = 0;

    while (t < text.size())
    {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t]))
        {
            ++p;
            ++t;
        }
        else if (p < pattern.size() && pattern[p] == '*')
        {
            starIdx = p;
            matchIdx = t;
            ++p;
        }
        else if (starIdx != std::string::npos)
        {
            p = starIdx + 1;
            ++matchIdx;
            t = matchIdx;
        }
        else
        {
            return false;
        }
    }

    while (p < pattern.size() && pattern[p] == '*')
        ++p;

    return p == pattern.size();
}

bool matchesSinglePattern (const std::string& lowerName, const std::string& rawPattern)
{
    if (rawPattern.empty())
        return false;
    if (rawPattern[0] == '=')
        return lowerName == toLowerAscii (rawPattern.substr (1));
    const auto lowerPat = toLowerAscii (rawPattern);
    if (lowerPat.find ('*') != std::string::npos || lowerPat.find ('?') != std::string::npos)
        return globMatchLower (lowerPat, lowerName);
    return lowerName.find (lowerPat) != std::string::npos;
}

}  // namespace

const char* toString (BatchLoaderType t) noexcept
{
    switch (t)
    {
        case BatchLoaderType::SavedPatch:      return "saved_patch";
        case BatchLoaderType::VstPreset:       return "vstpreset";
        case BatchLoaderType::KontaktNkiDnd:   return "kontakt_nki_dnd";
        case BatchLoaderType::OpusOib:         return "opus_oib";
        case BatchLoaderType::NeedsManualPrep: return "needs_manual_prep";
    }
    return "saved_patch";
}

std::optional<BatchLoaderType> batchLoaderTypeFromString (const std::string& s) noexcept
{
    if (s == "saved_patch")       return BatchLoaderType::SavedPatch;
    if (s == "vstpreset")         return BatchLoaderType::VstPreset;
    if (s == "kontakt_nki_dnd")   return BatchLoaderType::KontaktNkiDnd;
    if (s == "opus_oib")          return BatchLoaderType::OpusOib;
    if (s == "needs_manual_prep") return BatchLoaderType::NeedsManualPrep;
    return std::nullopt;
}

const char* toString (BatchItemStatus s) noexcept
{
    switch (s)
    {
        case BatchItemStatus::Pending:   return "pending";
        case BatchItemStatus::NeedsPrep: return "needs_prep";
        case BatchItemStatus::Running:   return "running";
        case BatchItemStatus::Done:      return "done";
        case BatchItemStatus::Failed:    return "failed";
        case BatchItemStatus::Skipped:   return "skipped";
    }
    return "pending";
}

std::optional<BatchItemStatus> batchItemStatusFromString (const std::string& s) noexcept
{
    if (s == "pending")    return BatchItemStatus::Pending;
    if (s == "needs_prep") return BatchItemStatus::NeedsPrep;
    if (s == "running")    return BatchItemStatus::Running;
    if (s == "done")       return BatchItemStatus::Done;
    if (s == "failed")     return BatchItemStatus::Failed;
    if (s == "skipped")    return BatchItemStatus::Skipped;
    return std::nullopt;
}

const std::vector<std::string>& builtInSamplingProfileNames() noexcept
{
    static const std::vector<std::string> kNames { "full", "smart", "balanced", "survey" };
    return kNames;
}

bool isBuiltInSamplingProfile (const std::string& name) noexcept
{
    const auto lower = toLowerAscii (juce::String (name).trim().toStdString());
    return lower == "full" || lower == "smart" || lower == "balanced" || lower == "survey";
}

std::optional<SamplingProfileConfig> getBuiltInSamplingProfile (const std::string& name)
{
    const auto lower = toLowerAscii (juce::String (name).trim().toStdString());
    if (lower == "full")
    {
        SamplingProfileConfig cfg;
        cfg.targetNotes         = 0;
        cfg.noteStep            = 3;
        cfg.maxRepetitions      = 0;
        cfg.warmupRepetitions   = -1;
        cfg.adaptiveRepetitions = false;
        cfg.smartPruning        = false;
        return cfg;
    }
    if (lower == "smart")
    {
        SamplingProfileConfig cfg;
        cfg.targetNotes         = 0;
        cfg.noteStep            = 3;
        cfg.maxRepetitions      = 0;
        cfg.warmupRepetitions   = 0;
        cfg.adaptiveRepetitions = true;
        cfg.smartPruning        = true;
        return cfg;
    }
    if (lower == "balanced")
    {
        SamplingProfileConfig cfg;
        cfg.targetNotes         = 5;
        cfg.noteStep            = 0;
        cfg.velocities          = { 40, 80, 110 };
        cfg.maxRepetitions      = 4;
        cfg.warmupRepetitions   = 1;
        cfg.legatoIntervals     = { 2, 7 };
        cfg.legatoDirections    = { LegatoDirection::Up, LegatoDirection::Down };
        cfg.adaptiveRepetitions = true;
        return cfg;
    }
    if (lower == "survey")
    {
        SamplingProfileConfig cfg;
        cfg.targetNotes         = 3;
        cfg.noteStep            = 0;
        cfg.velocities          = { 40, 110 };
        cfg.maxRepetitions      = 2;
        cfg.warmupRepetitions   = 1;
        cfg.legatoIntervals     = { 2, 7 };
        cfg.legatoDirections    = { LegatoDirection::Up, LegatoDirection::Down };
        cfg.adaptiveRepetitions = true;
        return cfg;
    }
    return std::nullopt;
}

std::string normalizeSamplingProfileName (const std::string& name)
{
    const std::string trimmed = juce::String (name).trim().toStdString();
    if (trimmed.empty())
        return "full";
    const std::string lower = toLowerAscii (trimmed);
    if (lower == "full" || lower == "smart" || lower == "balanced" || lower == "survey")
        return lower;
    return trimmed;
}

bool validateSamplingProfileConfig (const SamplingProfileConfig& cfg,
                                    const std::string&           label,
                                    std::vector<std::string>&    outErrors)
{
    bool ok = true;
    if (cfg.targetNotes != 0 && cfg.targetNotes < 2)
    {
        ok = false;
        outErrors.push_back (label + ": target_notes must be 0 or >= 2 (got "
                             + std::to_string (cfg.targetNotes) + ")");
    }
    if (cfg.noteStep < 0)
    {
        ok = false;
        outErrors.push_back (label + ": note_step must be >= 0 (got "
                             + std::to_string (cfg.noteStep) + ")");
    }
    if (cfg.maxRepetitions < 0)
    {
        ok = false;
        outErrors.push_back (label + ": max_repetitions must be >= 0 (got "
                             + std::to_string (cfg.maxRepetitions) + ")");
    }
    for (const int v : cfg.velocities)
    {
        if (v < 1 || v > 127)
        {
            ok = false;
            outErrors.push_back (label + ": velocity must be in 1..127 (got "
                                 + std::to_string (v) + ")");
            break;
        }
    }
    for (const int v : cfg.cc1)
    {
        if (v < -1 || v > 127)
        {
            ok = false;
            outErrors.push_back (label + ": cc1 must be in -1..127 (got "
                                 + std::to_string (v) + ")");
            break;
        }
    }
    for (const int v : cfg.cc11)
    {
        if (v < -1 || v > 127)
        {
            ok = false;
            outErrors.push_back (label + ": cc11 must be in -1..127 (got "
                                 + std::to_string (v) + ")");
            break;
        }
    }
    for (const int iv : cfg.legatoIntervals)
    {
        if (iv < 1 || iv > 24)
        {
            ok = false;
            outErrors.push_back (label + ": legato_intervals must be in 1..24 (got "
                                 + std::to_string (iv) + ")");
            break;
        }
    }
    return ok;
}

void applySamplingProfileConfig (Articulation&                art,
                                 const SamplingProfileConfig& cfg,
                                 bool                         cc1Locked,
                                 bool                         cc11Locked)
{
    if (! cfg.velocities.empty())
        art.velocitiesOverride = cfg.velocities;

    if (! cc1Locked && ! cfg.cc1.empty())
        art.cc1Override = cfg.cc1;

    if (! cc11Locked && ! cfg.cc11.empty())
        art.cc11Override = cfg.cc11;

    if (cfg.targetNotes >= 2)
    {
        const int span = std::max (0, art.range.high - art.range.low);
        art.range.step = (span > 0) ? std::max (1, span / (cfg.targetNotes - 1)) : 1;
    }
    else if (cfg.noteStep > 0)
    {
        art.range.step = cfg.noteStep;
    }

    if (cfg.maxRepetitions > 0)
    {
        if (! art.repetitionsOverride.has_value())
            art.repetitionsOverride = cfg.maxRepetitions;
        else
            art.repetitionsOverride = std::clamp (*art.repetitionsOverride, 1, cfg.maxRepetitions);
    }

    if (cfg.warmupRepetitions >= 0)
        art.warmupRepetitionsOverride = cfg.warmupRepetitions;

    if (cfg.adaptiveRepetitions.has_value() && ! art.adaptiveRepetitions.has_value())
        art.adaptiveRepetitions = *cfg.adaptiveRepetitions;

    if (art.type == ArticulationType::Legato && art.legato.has_value())
    {
        if (! cfg.legatoIntervals.empty())
            art.legato->intervals = cfg.legatoIntervals;
        if (! cfg.legatoDirections.empty())
            art.legato->directions = cfg.legatoDirections;
    }
}

void resetArticulationToProfile (Articulation&                art,
                                 const SamplingProfileConfig& cfg,
                                 const BatchInstrument&       inst,
                                 bool                         cc1Locked,
                                 bool                         cc11Locked)
{
    art.velocitiesOverride.reset();
    if (cc1Locked)
        art.cc1Override = std::vector<int> { -1 };
    else
        art.cc1Override.reset();

    if (cc11Locked)
        art.cc11Override = std::vector<int> { -1 };
    else
        art.cc11Override.reset();

    art.repetitionsOverride.reset();
    art.warmupRepetitionsOverride.reset();
    art.adaptiveRepetitions.reset();
    art.range.step = 3;

    if (art.type == ArticulationType::Legato && art.legato.has_value())
    {
        const LegatoConfig defLeg;
        art.legato->intervals  = defLeg.intervals;
        art.legato->directions = defLeg.directions;
    }

    applySamplingProfileConfig (art, cfg, cc1Locked, cc11Locked);

    if (! inst.velocities.empty())
        art.velocitiesOverride = inst.velocities;
    if (! cc1Locked && ! inst.cc1.empty())
        art.cc1Override = inst.cc1;
    if (! cc11Locked && ! inst.cc11.empty())
        art.cc11Override = inst.cc11;
    if (inst.stepOverride > 0)
        art.range.step = inst.stepOverride;
}

std::optional<SamplingProfileConfig> resolveSamplingProfile (
    const BatchPlan&                                    plan,
    const std::string&                                  name,
    const std::map<std::string, SamplingProfileConfig>* userProfiles)
{
    const std::string norm = normalizeSamplingProfileName (name);

    if (const auto it = plan.profiles.find (norm); it != plan.profiles.end())
        return it->second;

    if (userProfiles != nullptr)
    {
        if (const auto it = userProfiles->find (norm); it != userProfiles->end())
            return it->second;
    }

    return getBuiltInSamplingProfile (norm);
}

juce::File defaultUserProfilesFile()
{
#if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory)
        .getChildFile ("Library/VSTDelayEstimator/profiles.yaml");
#else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("VSTDelayEstimator/profiles.yaml");
#endif
}

std::map<std::string, SamplingProfileConfig> loadUserSamplingProfiles (const juce::File& file)
{
    std::map<std::string, SamplingProfileConfig> result;
    if (! file.existsAsFile())
        return result;

    try
    {
        const auto root = io::YamlIO::load (file);
        if (! root || ! root.IsMap())
            return result;

        const YAML::Node profNode = (root["profiles"] && root["profiles"].IsMap())
                                        ? root["profiles"]
                                        : root;
        for (const auto& kv : profNode)
        {
            if (! kv.first.IsScalar() || ! kv.second.IsMap())
                continue;
            const std::string key = juce::String (kv.first.as<std::string>()).trim().toStdString();
            if (key.empty() || isBuiltInSamplingProfile (key))
                continue;
            result[key] = kv.second.as<SamplingProfileConfig>();
        }
    }
    catch (...)
    {
        // Return any profiles decoded before error (or empty on malformed file).
    }
    return result;
}

void saveUserSamplingProfiles (const std::map<std::string, SamplingProfileConfig>& profiles,
                               const juce::File&                                   file)
{
    const auto parent = file.getParentDirectory();
    if (! parent.exists())
        parent.createDirectory();

    YAML::Node root (YAML::NodeType::Map);
    root["schema_version"] = 1;
    YAML::Node profs (YAML::NodeType::Map);
    for (const auto& [name, cfg] : profiles)
    {
        if (! name.empty() && ! isBuiltInSamplingProfile (name))
            profs[name] = cfg;
    }
    root["profiles"] = profs;
    io::YamlIO::saveAtomic (file, root);
}

bool matchesArticulationFilters (const std::string&              name,
                                 const std::vector<std::string>& includePatterns,
                                 const std::vector<std::string>& excludePatterns)
{
    const auto lowerName = toLowerAscii (name);

    if (! includePatterns.empty())
    {
        bool included = false;
        for (const auto& pat : includePatterns)
        {
            if (matchesSinglePattern (lowerName, pat))
            {
                included = true;
                break;
            }
        }
        if (! included)
            return false;
    }

    for (const auto& pat : excludePatterns)
    {
        if (matchesSinglePattern (lowerName, pat))
            return false;
    }

    return true;
}

BatchPlanValidation validateBatchPlan (const BatchPlan& plan)
{
    BatchPlanValidation result;

    if (plan.schemaVersion < 1)
    {
        result.ok = false;
        result.errors.push_back ("schema_version must be >= 1");
    }

    if (plan.defaultTimeoutMin <= 0)
    {
        result.ok = false;
        result.errors.push_back ("default_timeout_min must be > 0");
    }

    for (const auto& [profName, profCfg] : plan.profiles)
    {
        if (profName.empty())
        {
            result.ok = false;
            result.errors.push_back ("profiles: profile name must not be empty");
            continue;
        }
        const std::string profLabel = "profile '" + profName + "'";
        if (! validateSamplingProfileConfig (profCfg, profLabel, result.errors))
            result.ok = false;
    }

    if (plan.instruments.empty())
        result.warnings.push_back ("Plan contains no instruments.");

    std::set<std::string> seenIds;
    for (std::size_t i = 0; i < plan.instruments.size(); ++i)
    {
        const auto& inst = plan.instruments[i];
        const std::string label = inst.id.empty()
                                      ? ("instrument[" + std::to_string (i) + "]")
                                      : ("instrument '" + inst.id + "'");

        if (inst.id.empty())
        {
            result.ok = false;
            result.errors.push_back (label + ": id is required");
        }
        else if (! seenIds.insert (inst.id).second)
        {
            result.ok = false;
            result.errors.push_back ("Duplicate instrument id: '" + inst.id + "'");
        }

        if (inst.projectDir.empty())
        {
            result.ok = false;
            result.errors.push_back (label + ": project_dir is required");
        }

        if (inst.priority < 1 || inst.priority > 4)
        {
            result.ok = false;
            result.errors.push_back (label + ": priority must be in 1..4 (got "
                                     + std::to_string (inst.priority) + ")");
        }

        if (inst.stepOverride < 0)
        {
            result.ok = false;
            result.errors.push_back (label + ": step_override must be >= 0");
        }

        for (const int v : inst.velocities)
        {
            if (v < 1 || v > 127)
            {
                result.ok = false;
                result.errors.push_back (label + ": velocity must be in 1..127 (got "
                                         + std::to_string (v) + ")");
                break;
            }
        }
        for (const int v : inst.cc1)
        {
            if (v < -1 || v > 127)
            {
                result.ok = false;
                result.errors.push_back (label + ": cc1 must be in -1..127 (got "
                                         + std::to_string (v) + ")");
                break;
            }
        }
        for (const int v : inst.cc11)
        {
            if (v < -1 || v > 127)
            {
                result.ok = false;
                result.errors.push_back (label + ": cc11 must be in -1..127 (got "
                                         + std::to_string (v) + ")");
                break;
            }
        }

        const std::string profName = normalizeSamplingProfileName (inst.samplingProfile);
        if (! resolveSamplingProfile (plan, profName).has_value())
        {
            result.ok = false;
            result.errors.push_back (label + ": unknown sampling_profile '" + profName + "'");
        }

        if (inst.loader == BatchLoaderType::NeedsManualPrep
            && inst.status == BatchItemStatus::Pending)
        {
            result.warnings.push_back (label + ": loader is needs_manual_prep but status is pending");
        }
    }

    return result;
}

std::string batchPlanToYaml (const BatchPlan& plan)
{
    YAML::Emitter emitter;
    emitter << YAML::Node (plan);
    if (! emitter.good())
        throw io::YamlIOError ("batchPlanToYaml: emitter failed: " + emitter.GetLastError());
    return std::string (emitter.c_str(), emitter.size());
}

BatchPlan batchPlanFromYaml (const std::string& yamlText)
{
    try
    {
        const auto node = YAML::Load (yamlText);
        if (! node || ! node.IsMap())
            throw io::YamlIOError ("batchPlanFromYaml: root node must be a YAML map");
        return node.as<BatchPlan>();
    }
    catch (const io::YamlIOError&)
    {
        throw;
    }
    catch (const YAML::Exception& e)
    {
        throw io::YamlIOError (std::string ("batchPlanFromYaml: parse error: ") + e.what());
    }
}

BatchPlan loadBatchPlan (const juce::File& file)
{
    const auto node = io::YamlIO::load (file);
    try
    {
        if (! node || ! node.IsMap())
            throw io::YamlIOError ("loadBatchPlan: root node must be a YAML map in "
                                   + file.getFullPathName().toStdString());
        return node.as<BatchPlan>();
    }
    catch (const io::YamlIOError&)
    {
        throw;
    }
    catch (const YAML::Exception& e)
    {
        throw io::YamlIOError ("loadBatchPlan: decode error in "
                               + file.getFullPathName().toStdString() + ": " + e.what());
    }
}

void saveBatchPlan (const juce::File& file, const BatchPlan& plan)
{
    io::YamlIO::saveAtomic (file, YAML::Node (plan));
}

}  // namespace vstdelayest::schemas

namespace YAML
{

using vstdelayest::schemas::BatchInstrument;
using vstdelayest::schemas::BatchItemStatus;
using vstdelayest::schemas::BatchLoaderType;
using vstdelayest::schemas::BatchPlan;
using vstdelayest::schemas::LegatoDirection;
using vstdelayest::schemas::SamplingProfileConfig;

Node convert<SamplingProfileConfig>::encode (const SamplingProfileConfig& rhs)
{
    Node node (NodeType::Map);
    if (rhs.targetNotes != 0)
        node["target_notes"] = rhs.targetNotes;
    if (rhs.noteStep != 0)
        node["note_step"] = rhs.noteStep;

    if (! rhs.velocities.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const int v : rhs.velocities)
            seq.push_back (v);
        node["velocities"] = seq;
    }
    if (! rhs.cc1.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const int v : rhs.cc1)
            seq.push_back (v);
        node["cc1"] = seq;
    }
    if (! rhs.cc11.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const int v : rhs.cc11)
            seq.push_back (v);
        node["cc11"] = seq;
    }
    if (rhs.maxRepetitions != 0)
        node["max_repetitions"] = rhs.maxRepetitions;
    if (rhs.warmupRepetitions >= 0)
        node["warmup_repetitions"] = rhs.warmupRepetitions;

    if (! rhs.legatoIntervals.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const int iv : rhs.legatoIntervals)
            seq.push_back (iv);
        node["legato_intervals"] = seq;
    }
    if (! rhs.legatoDirections.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const auto d : rhs.legatoDirections)
            seq.push_back (std::string (vstdelayest::schemas::toString (d)));
        node["legato_directions"] = seq;
    }
    if (rhs.adaptiveRepetitions.has_value())
        node["adaptive_repetitions"] = *rhs.adaptiveRepetitions;
    if (rhs.smartPruning)
        node["smart_pruning"] = true;

    return node;
}

bool convert<SamplingProfileConfig>::decode (const Node& node, SamplingProfileConfig& rhs)
{
    if (! node.IsMap())
        return false;

    rhs = {};

    auto present = [&] (const char* key) -> Node
    {
        auto n = node[key];
        return (n && ! n.IsNull()) ? n : Node (NodeType::Undefined);
    };

    if (const auto n = present ("target_notes"))
    {
        const int v = n.as<int>();
        if (v != 0 && v < 2)
            return false;
        rhs.targetNotes = v;
    }
    if (const auto n = present ("note_step"))
    {
        const int v = n.as<int>();
        if (v < 0)
            return false;
        rhs.noteStep = v;
    }

    if (const auto vels = present ("velocities"))
    {
        if (! vels.IsSequence())
            return false;
        rhs.velocities.reserve (vels.size());
        for (const auto& item : vels)
        {
            const int v = item.as<int>();
            if (v < 1 || v > 127)
                return false;
            rhs.velocities.push_back (v);
        }
    }
    if (const auto cc1s = present ("cc1"))
    {
        if (! cc1s.IsSequence())
            return false;
        rhs.cc1.reserve (cc1s.size());
        for (const auto& item : cc1s)
        {
            const int v = item.as<int>();
            if (v < -1 || v > 127)
                return false;
            rhs.cc1.push_back (v);
        }
    }
    if (const auto cc11s = present ("cc11"))
    {
        if (! cc11s.IsSequence())
            return false;
        rhs.cc11.reserve (cc11s.size());
        for (const auto& item : cc11s)
        {
            const int v = item.as<int>();
            if (v < -1 || v > 127)
                return false;
            rhs.cc11.push_back (v);
        }
    }

    if (const auto n = present ("max_repetitions"))
    {
        const int v = n.as<int>();
        if (v < 0)
            return false;
        rhs.maxRepetitions = v;
    }
    if (const auto n = present ("warmup_repetitions"))
        rhs.warmupRepetitions = n.as<int>();

    if (const auto ivs = present ("legato_intervals"))
    {
        if (! ivs.IsSequence())
            return false;
        rhs.legatoIntervals.reserve (ivs.size());
        for (const auto& item : ivs)
        {
            const int iv = item.as<int>();
            if (iv < 1 || iv > 24)
                return false;
            rhs.legatoIntervals.push_back (iv);
        }
    }
    if (const auto dirs = present ("legato_directions"))
    {
        if (! dirs.IsSequence())
            return false;
        rhs.legatoDirections.reserve (dirs.size());
        for (const auto& item : dirs)
        {
            const auto parsed = vstdelayest::schemas::legatoDirectionFromString (item.as<std::string>());
            if (! parsed.has_value())
                return false;
            rhs.legatoDirections.push_back (*parsed);
        }
    }
    if (const auto n = present ("adaptive_repetitions"))
        rhs.adaptiveRepetitions = n.as<bool>();
    if (const auto n = present ("smart_pruning"))
        rhs.smartPruning = n.as<bool>();

    return true;
}

Node convert<BatchInstrument>::encode (const BatchInstrument& rhs)
{
    Node node (NodeType::Map);
    node["id"]          = rhs.id;
    if (! rhs.library.empty())      node["library"]       = rhs.library;
    if (! rhs.instrument.empty())   node["instrument"]    = rhs.instrument;
    node["project_dir"] = rhs.projectDir;
    node["priority"]    = rhs.priority;
    node["status"]      = std::string (vstdelayest::schemas::toString (rhs.status));

    if (! rhs.pluginName.empty())   node["plugin_name"]   = rhs.pluginName;
    if (! rhs.pluginFormat.empty()) node["plugin_format"] = rhs.pluginFormat;
    if (! rhs.pluginPath.empty())   node["plugin_path"]   = rhs.pluginPath;

    node["loader"] = std::string (vstdelayest::schemas::toString (rhs.loader));
    if (! rhs.patchPath.empty())         node["patch_path"]     = rhs.patchPath;
    if (! rhs.snapshotPath.empty())      node["snapshot_path"]  = rhs.snapshotPath;
    if (! rhs.disableReverb)             node["disable_reverb"] = false;
    if (! rhs.expressionMapPath.empty()) node["expression_map"] = rhs.expressionMapPath;

    if (! rhs.articulationInclude.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const auto& s : rhs.articulationInclude)
            seq.push_back (s);
        node["articulation_include"] = seq;
    }
    if (! rhs.articulationExclude.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const auto& s : rhs.articulationExclude)
            seq.push_back (s);
        node["articulation_exclude"] = seq;
    }
    if (! rhs.articulationTypeOverrides.empty())
    {
        Node m (NodeType::Map);
        for (const auto& [name, type] : rhs.articulationTypeOverrides)
            m[name] = vstdelayest::schemas::toString (type);
        node["articulation_type_overrides"] = m;
    }
    node["cc1_off_for_shorts"] = rhs.cc1OffForShorts;

    if (! rhs.velocities.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const int v : rhs.velocities)
            seq.push_back (v);
        node["velocities"] = seq;
    }
    if (! rhs.cc1.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const int v : rhs.cc1)
            seq.push_back (v);
        node["cc1"] = seq;
    }
    if (! rhs.cc11.empty())
    {
        Node seq (NodeType::Sequence);
        seq.SetStyle (EmitterStyle::Flow);
        for (const int v : rhs.cc11)
            seq.push_back (v);
        node["cc11"] = seq;
    }
    if (rhs.stepOverride != 0)
        node["step_override"] = rhs.stepOverride;

    node["sampling_profile"]   = rhs.samplingProfile.empty()
                                     ? std::string ("full")
                                     : rhs.samplingProfile;
    node["probe_range"]          = rhs.probeRange;
    node["probe_round_robins"]   = rhs.probeRoundRobins;
    node["probe_dynamics"]       = rhs.probeDynamics;
    node["probe_velocity_zones"] = rhs.probeVelocityZones;

    if (! rhs.setupNotes.empty())     node["setup_notes"]       = rhs.setupNotes;
    if (! rhs.lastRunDir.empty())     node["last_run_dir"]      = rhs.lastRunDir;
    if (! rhs.lastError.empty())      node["last_error"]        = rhs.lastError;
    if (rhs.lastDurationSec > 0.0)    node["last_duration_sec"] = rhs.lastDurationSec;
    if (! rhs.lastUpdatedUtc.empty()) node["last_updated_utc"]  = rhs.lastUpdatedUtc;

    return node;
}

bool convert<BatchInstrument>::decode (const Node& node, BatchInstrument& rhs)
{
    if (! node.IsMap())
        return false;

    rhs = {};

    auto present = [&] (const char* key) -> Node
    {
        auto n = node[key];
        return (n && ! n.IsNull()) ? n : Node (NodeType::Undefined);
    };

    if (const auto n = present ("id"))            rhs.id            = n.as<std::string>();
    if (const auto n = present ("library"))       rhs.library       = n.as<std::string>();
    if (const auto n = present ("instrument"))    rhs.instrument    = n.as<std::string>();
    if (const auto n = present ("project_dir"))   rhs.projectDir    = n.as<std::string>();
    if (const auto n = present ("priority"))      rhs.priority      = n.as<int>();

    if (const auto n = present ("status"))
    {
        const auto parsed = vstdelayest::schemas::batchItemStatusFromString (n.as<std::string>());
        if (! parsed.has_value())
            return false;
        rhs.status = *parsed;
    }

    if (const auto n = present ("plugin_name"))   rhs.pluginName   = n.as<std::string>();
    if (const auto n = present ("plugin_format")) rhs.pluginFormat = n.as<std::string>();
    if (const auto n = present ("plugin_path"))   rhs.pluginPath   = n.as<std::string>();

    if (const auto n = present ("loader"))
    {
        const auto parsed = vstdelayest::schemas::batchLoaderTypeFromString (n.as<std::string>());
        if (! parsed.has_value())
            return false;
        rhs.loader = *parsed;
    }

    if (const auto n = present ("patch_path"))     rhs.patchPath         = n.as<std::string>();
    if (const auto n = present ("snapshot_path"))  rhs.snapshotPath      = n.as<std::string>();
    if (const auto n = present ("disable_reverb")) rhs.disableReverb     = n.as<bool>();
    if (const auto n = present ("expression_map")) rhs.expressionMapPath = n.as<std::string>();

    if (const auto inc = present ("articulation_include"))
    {
        if (! inc.IsSequence())
            return false;
        rhs.articulationInclude.reserve (inc.size());
        for (const auto& s : inc)
            rhs.articulationInclude.push_back (s.as<std::string>());
    }
    if (const auto exc = present ("articulation_exclude"))
    {
        if (! exc.IsSequence())
            return false;
        rhs.articulationExclude.reserve (exc.size());
        for (const auto& s : exc)
            rhs.articulationExclude.push_back (s.as<std::string>());
    }
    if (const auto ov = present ("articulation_type_overrides"))
    {
        if (! ov.IsMap())
            return false;
        for (const auto& kv : ov)
        {
            if (! kv.first.IsScalar() || ! kv.second.IsScalar())
                return false;
            const auto parsedType = vstdelayest::schemas::articulationTypeFromString (
                kv.second.as<std::string>());
            if (! parsedType.has_value())
                return false;
            rhs.articulationTypeOverrides[kv.first.as<std::string>()] = *parsedType;
        }
    }
    if (const auto n = present ("cc1_off_for_shorts"))
        rhs.cc1OffForShorts = n.as<bool>();

    if (const auto vels = present ("velocities"))
    {
        if (! vels.IsSequence())
            return false;
        rhs.velocities.reserve (vels.size());
        for (const auto& v : vels)
            rhs.velocities.push_back (v.as<int>());
    }
    if (const auto cc1s = present ("cc1"))
    {
        if (! cc1s.IsSequence())
            return false;
        rhs.cc1.reserve (cc1s.size());
        for (const auto& v : cc1s)
            rhs.cc1.push_back (v.as<int>());
    }
    if (const auto cc11s = present ("cc11"))
    {
        if (! cc11s.IsSequence())
            return false;
        rhs.cc11.reserve (cc11s.size());
        for (const auto& v : cc11s)
            rhs.cc11.push_back (v.as<int>());
    }
    if (const auto n = present ("step_override"))
        rhs.stepOverride = n.as<int>();

    if (const auto n = present ("sampling_profile"))
        rhs.samplingProfile = vstdelayest::schemas::normalizeSamplingProfileName (n.as<std::string>());

    if (const auto n = present ("probe_range"))          rhs.probeRange         = n.as<bool>();
    if (const auto n = present ("probe_round_robins"))   rhs.probeRoundRobins   = n.as<bool>();
    if (const auto n = present ("probe_dynamics"))       rhs.probeDynamics      = n.as<bool>();
    if (const auto n = present ("probe_velocity_zones")) rhs.probeVelocityZones = n.as<bool>();

    if (const auto n = present ("setup_notes"))       rhs.setupNotes      = n.as<std::string>();
    if (const auto n = present ("last_run_dir"))      rhs.lastRunDir      = n.as<std::string>();
    if (const auto n = present ("last_error"))        rhs.lastError       = n.as<std::string>();
    if (const auto n = present ("last_duration_sec")) rhs.lastDurationSec = n.as<double>();
    if (const auto n = present ("last_updated_utc"))  rhs.lastUpdatedUtc  = n.as<std::string>();

    return true;
}

Node convert<BatchPlan>::encode (const BatchPlan& rhs)
{
    Node node (NodeType::Map);
    node["schema_version"]      = rhs.schemaVersion;
    if (! rhs.name.empty())       node["name"]        = rhs.name;
    if (! rhs.outputRoot.empty()) node["output_root"] = rhs.outputRoot;
    node["default_timeout_min"] = rhs.defaultTimeoutMin;

    if (! rhs.profiles.empty())
    {
        Node profs (NodeType::Map);
        for (const auto& [name, cfg] : rhs.profiles)
            profs[name] = cfg;
        node["profiles"] = profs;
    }

    Node items (NodeType::Sequence);
    for (const auto& inst : rhs.instruments)
        items.push_back (inst);
    node["instruments"] = items;

    return node;
}

bool convert<BatchPlan>::decode (const Node& node, BatchPlan& rhs)
{
    if (! node.IsMap())
        return false;

    rhs = {};

    auto present = [&] (const char* key) -> Node
    {
        auto n = node[key];
        return (n && ! n.IsNull()) ? n : Node (NodeType::Undefined);
    };

    if (const auto n = present ("schema_version"))      rhs.schemaVersion     = n.as<int>();
    if (const auto n = present ("name"))                rhs.name              = n.as<std::string>();
    if (const auto n = present ("output_root"))         rhs.outputRoot        = n.as<std::string>();
    if (const auto n = present ("default_timeout_min")) rhs.defaultTimeoutMin = n.as<int>();

    if (const auto profs = present ("profiles"))
    {
        if (! profs.IsMap())
            return false;
        for (const auto& kv : profs)
        {
            if (! kv.first.IsScalar())
                return false;
            const std::string key = kv.first.as<std::string>();
            rhs.profiles[key] = kv.second.as<SamplingProfileConfig>();
        }
    }

    if (const auto items = present ("instruments"))
    {
        if (! items.IsSequence())
            return false;
        rhs.instruments.reserve (items.size());
        for (const auto& item : items)
            rhs.instruments.push_back (item.as<BatchInstrument>());
    }

    return true;
}

}  // namespace YAML
