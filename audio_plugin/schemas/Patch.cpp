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
#include "Patch.h"

namespace YAML
{

using vstdelayest::schemas::Patch;

Node convert<Patch>::encode (const Patch& rhs)
{
    Node node;
    node["schema"]         = rhs.schema;
    node["plugin"]         = rhs.plugin;
    node["name"]           = rhs.name;
    node["captured_at"]    = rhs.capturedAt;
    node["plugin_version"] = rhs.pluginVersion;
    node["state_blob"]     = rhs.stateBlob;

    Node notes;
    notes["mic_mix"]      = rhs.micMix;
    notes["user_comment"] = rhs.userComment;
    node["notes"] = notes;
    return node;
}

bool convert<Patch>::decode (const Node& node, Patch& rhs)
{
    if (! node.IsMap())
        return false;

    if (node["schema"])         rhs.schema        = node["schema"].as<std::string>();
    if (node["plugin"])         rhs.plugin        = node["plugin"].as<std::string>();
    if (node["name"])           rhs.name          = node["name"].as<std::string>();
    if (node["captured_at"])    rhs.capturedAt    = node["captured_at"].as<std::string>();
    if (node["plugin_version"]) rhs.pluginVersion = node["plugin_version"].as<std::string>();
    if (node["state_blob"])     rhs.stateBlob     = node["state_blob"].as<std::string>();

    if (const auto notes = node["notes"]; notes && notes.IsMap())
    {
        if (notes["mic_mix"])      rhs.micMix      = notes["mic_mix"].as<std::string>();
        if (notes["user_comment"]) rhs.userComment = notes["user_comment"].as<std::string>();
    }
    return true;
}

}  // namespace YAML
