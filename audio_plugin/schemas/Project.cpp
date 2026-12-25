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

namespace YAML
{

using vstdelayest::schemas::Project;

Node convert<Project>::encode (const Project& rhs)
{
    Node node;
    node["schema"]      = rhs.schema;
    node["name"]        = rhs.name;
    node["created_at"]  = rhs.createdAt;
    node["plugin_yaml"] = rhs.pluginYaml;
    if (! rhs.patchYaml.empty())
        node["patch_yaml"] = rhs.patchYaml;

    Node arts (NodeType::Sequence);
    for (const auto& a : rhs.articulations)
        arts.push_back (a);
    node["articulations"] = arts;

    // measurement_defaults block (velocities, repetitions, warmup).
    Node defaults (NodeType::Map);
    Node vels (NodeType::Sequence);
    vels.SetStyle (EmitterStyle::Flow);
    for (const auto v : rhs.measurementDefaults.velocities)
        vels.push_back (v);
    defaults["velocities"]         = vels;
    Node cc1Vals (NodeType::Sequence);
    cc1Vals.SetStyle (EmitterStyle::Flow);
    for (const auto v : rhs.measurementDefaults.cc1Values)
        cc1Vals.push_back (v);
    defaults["cc1"]                = cc1Vals;
    Node cc11Vals (NodeType::Sequence);
    cc11Vals.SetStyle (EmitterStyle::Flow);
    for (const auto v : rhs.measurementDefaults.cc11Values)
        cc11Vals.push_back (v);
    defaults["cc11"]               = cc11Vals;
    defaults["repetitions"]        = rhs.measurementDefaults.repetitions;
    defaults["warmup_repetitions"] = rhs.measurementDefaults.warmupRepetitions;
    if (rhs.measurementDefaults.adaptiveRepetitions)
        defaults["adaptive_repetitions"] = true;
    node["measurement_defaults"]   = defaults;

    if (! rhs.measureSelection.empty())
    {
        Node sel (NodeType::Sequence);
        for (const auto& s : rhs.measureSelection)
            sel.push_back (s);
        node["measure_selection"] = sel;
    }

    if (! rhs.lastRunDir.empty()) node["last_run_dir"] = rhs.lastRunDir;
    if (! rhs.lastReport.empty()) node["last_report"]  = rhs.lastReport;
    node["notes"] = rhs.notes;
    return node;
}

bool convert<Project>::decode (const Node& node, Project& rhs)
{
    if (! node.IsMap())
        return false;

    if (node["schema"])      rhs.schema     = node["schema"].as<std::string>();
    if (node["name"])        rhs.name       = node["name"].as<std::string>();
    if (node["created_at"])  rhs.createdAt  = node["created_at"].as<std::string>();
    if (node["plugin_yaml"]) rhs.pluginYaml = node["plugin_yaml"].as<std::string>();
    if (node["patch_yaml"])  rhs.patchYaml  = node["patch_yaml"].as<std::string>();

    if (const auto arts = node["articulations"]; arts && arts.IsSequence())
    {
        rhs.articulations.clear();
        rhs.articulations.reserve (arts.size());
        for (const auto& a : arts)
            rhs.articulations.push_back (a.as<std::string>());
    }

    if (const auto defaults = node["measurement_defaults"]; defaults && defaults.IsMap())
    {
        if (const auto vels = defaults["velocities"]; vels && vels.IsSequence())
        {
            rhs.measurementDefaults.velocities.clear();
            rhs.measurementDefaults.velocities.reserve (vels.size());
            for (const auto& v : vels)
                rhs.measurementDefaults.velocities.push_back (v.as<int>());
        }
        if (const auto cc1s = defaults["cc1"]; cc1s && cc1s.IsSequence())
        {
            rhs.measurementDefaults.cc1Values.clear();
            rhs.measurementDefaults.cc1Values.reserve (cc1s.size());
            for (const auto& v : cc1s)
                rhs.measurementDefaults.cc1Values.push_back (v.as<int>());
        }
        if (const auto cc11s = defaults["cc11"]; cc11s && cc11s.IsSequence())
        {
            rhs.measurementDefaults.cc11Values.clear();
            rhs.measurementDefaults.cc11Values.reserve (cc11s.size());
            for (const auto& v : cc11s)
                rhs.measurementDefaults.cc11Values.push_back (v.as<int>());
        }
        if (defaults["repetitions"])
            rhs.measurementDefaults.repetitions = defaults["repetitions"].as<int>();
        if (defaults["warmup_repetitions"])
            rhs.measurementDefaults.warmupRepetitions = defaults["warmup_repetitions"].as<int>();
        if (defaults["adaptive_repetitions"])
            rhs.measurementDefaults.adaptiveRepetitions = defaults["adaptive_repetitions"].as<bool>();
    }

    if (const auto sel = node["measure_selection"]; sel && sel.IsSequence())
    {
        rhs.measureSelection.clear();
        rhs.measureSelection.reserve (sel.size());
        for (const auto& s : sel)
            rhs.measureSelection.push_back (s.as<std::string>());
    }

    if (node["last_run_dir"]) rhs.lastRunDir = node["last_run_dir"].as<std::string>();
    if (node["last_report"])  rhs.lastReport = node["last_report"].as<std::string>();
    if (node["notes"])        rhs.notes      = node["notes"].as<std::string>();
    return true;
}

}  // namespace YAML
