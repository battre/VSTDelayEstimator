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
        case BatchLoaderType::NeedsManualPrep: return "needs_manual_prep";
    }
    return "saved_patch";
}

std::optional<BatchLoaderType> batchLoaderTypeFromString (const std::string& s) noexcept
{
    if (s == "saved_patch")       return BatchLoaderType::SavedPatch;
    if (s == "vstpreset")         return BatchLoaderType::VstPreset;
    if (s == "kontakt_nki_dnd")   return BatchLoaderType::KontaktNkiDnd;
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

const char* toString (SamplingProfile p) noexcept
{
    switch (p)
    {
        case SamplingProfile::Full:   return "full";
        case SamplingProfile::Survey: return "survey";
    }
    return "full";
}

std::optional<SamplingProfile> samplingProfileFromString (const std::string& s) noexcept
{
    if (s == "full")   return SamplingProfile::Full;
    if (s == "survey") return SamplingProfile::Survey;
    return std::nullopt;
}

void applySamplingProfile (Articulation& art, SamplingProfile profile)
{
    if (profile == SamplingProfile::Full)
        return;

    // Fast-pass survey grid:
    // 1. Velocities: 2–3 points (default { 40, 110 } if unset; downsample if > 3).
    if (! art.velocitiesOverride.has_value() || art.velocitiesOverride->empty())
    {
        art.velocitiesOverride = std::vector<int> { 40, 110 };
    }
    else if (art.velocitiesOverride->size() > 3)
    {
        const auto& v = *art.velocitiesOverride;
        art.velocitiesOverride = std::vector<int> {
            v.front(),
            v[v.size() / 2],
            v.back()
        };
    }

    // 2. Notes across range: ~3 notes spanning [low, high].
    const int span = std::max (0, art.range.high - art.range.low);
    if (span > 0)
        art.range.step = std::max (1, span / 2);
    else
        art.range.step = 1;

    // 3. Repetitions: cap to 2–3 RR repeats (2 by default when unset).
    if (! art.repetitionsOverride.has_value())
        art.repetitionsOverride = 2;
    else
        art.repetitionsOverride = std::clamp (*art.repetitionsOverride, 1, 3);

    // 4. Warmup repetitions: cap to at most 1.
    if (! art.warmupRepetitionsOverride.has_value() || *art.warmupRepetitionsOverride > 1)
        art.warmupRepetitionsOverride = 1;

    // 5. Legato intervals: keep at most 2 representative intervals.
    if (art.legato.has_value() && art.legato->intervals.size() > 2)
    {
        const auto& iv = art.legato->intervals;
        art.legato->intervals = std::vector<int> { iv.front(), iv.back() };
    }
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
using vstdelayest::schemas::SamplingProfile;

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

    node["sampling_profile"]   = std::string (vstdelayest::schemas::toString (rhs.samplingProfile));
    node["probe_range"]        = rhs.probeRange;
    node["probe_round_robins"] = rhs.probeRoundRobins;
    node["probe_dynamics"]     = rhs.probeDynamics;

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
    {
        const auto parsed = vstdelayest::schemas::samplingProfileFromString (n.as<std::string>());
        if (! parsed.has_value())
            return false;
        rhs.samplingProfile = *parsed;
    }

    if (const auto n = present ("probe_range"))        rhs.probeRange       = n.as<bool>();
    if (const auto n = present ("probe_round_robins")) rhs.probeRoundRobins = n.as<bool>();
    if (const auto n = present ("probe_dynamics"))     rhs.probeDynamics    = n.as<bool>();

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
