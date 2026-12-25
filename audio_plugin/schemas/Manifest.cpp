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
#include "Manifest.h"

namespace vstdelayest::schemas
{

const char* toString (CellStatus s) noexcept
{
    switch (s)
    {
        case CellStatus::Pending: return "pending";
        case CellStatus::Done:    return "done";
        case CellStatus::Failed:  return "failed";
        case CellStatus::Skipped: return "skipped";
        case CellStatus::Pruned:  return "pruned";
    }
    return "pending";
}

CellStatus cellStatusFromString (const std::string& s) noexcept
{
    if (s == "done")    return CellStatus::Done;
    if (s == "failed")  return CellStatus::Failed;
    if (s == "skipped") return CellStatus::Skipped;
    if (s == "pruned")  return CellStatus::Pruned;
    return CellStatus::Pending;
}

}  // namespace vstdelayest::schemas

namespace YAML
{

using namespace vstdelayest::schemas;

Node convert<ManifestCell>::encode (const ManifestCell& rhs)
{
    Node node;
    node["cell_id"]       = rhs.cellId;
    node["audio_path"]    = rhs.audioPath;
    node["features_path"] = rhs.featuresPath;
    node["status"]        = std::string (vstdelayest::schemas::toString (rhs.status));
    if (! rhs.errorMessage.empty())
        node["error"] = rhs.errorMessage;
    return node;
}

bool convert<ManifestCell>::decode (const Node& node, ManifestCell& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["cell_id"])       rhs.cellId       = node["cell_id"].as<std::string>();
    if (node["audio_path"])    rhs.audioPath    = node["audio_path"].as<std::string>();
    if (node["features_path"]) rhs.featuresPath = node["features_path"].as<std::string>();
    if (node["status"])
        rhs.status = vstdelayest::schemas::cellStatusFromString (node["status"].as<std::string>());
    if (node["error"]) rhs.errorMessage = node["error"].as<std::string>();
    return true;
}

Node convert<Manifest>::encode (const Manifest& rhs)
{
    Node node;
    node["schema"]         = rhs.schema;
    node["started_at"]     = rhs.startedAt;
    node["finished_at"]    = rhs.finishedAt;
    node["sample_rate"]    = rhs.sampleRate;
    node["block_size"]     = rhs.blockSize;
    node["pdc_samples"]    = rhs.pdcSamples;
    node["plugin_name"]    = rhs.pluginName;
    node["plugin_version"] = rhs.pluginVersion;
    node["plugin_path"]    = rhs.pluginPath;

    Node cells (NodeType::Sequence);
    for (const auto& c : rhs.cells)
        cells.push_back (c);
    node["cells"] = cells;
    return node;
}

bool convert<Manifest>::decode (const Node& node, Manifest& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["schema"])         rhs.schema        = node["schema"].as<std::string>();
    if (node["started_at"])     rhs.startedAt     = node["started_at"].as<std::string>();
    if (node["finished_at"])    rhs.finishedAt    = node["finished_at"].as<std::string>();
    if (node["sample_rate"])    rhs.sampleRate    = node["sample_rate"].as<int>();
    if (node["block_size"])     rhs.blockSize     = node["block_size"].as<int>();
    if (node["pdc_samples"])    rhs.pdcSamples    = node["pdc_samples"].as<int>();
    if (node["plugin_name"])    rhs.pluginName    = node["plugin_name"].as<std::string>();
    if (node["plugin_version"]) rhs.pluginVersion = node["plugin_version"].as<std::string>();
    if (node["plugin_path"])    rhs.pluginPath    = node["plugin_path"].as<std::string>();

    if (const auto cells = node["cells"]; cells && cells.IsSequence())
    {
        rhs.cells.clear();
        rhs.cells.reserve (cells.size());
        for (const auto& c : cells)
            rhs.cells.push_back (c.as<ManifestCell>());
    }
    return true;
}

}  // namespace YAML
