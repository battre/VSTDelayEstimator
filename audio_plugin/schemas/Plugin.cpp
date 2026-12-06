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
#include "Plugin.h"

namespace YAML
{

using vstdelayest::schemas::HostSettings;
using vstdelayest::schemas::Plugin;

Node convert<HostSettings>::encode (const HostSettings& rhs)
{
    Node node;
    node["sample_rate"] = rhs.sampleRate;
    node["block_size"]  = rhs.blockSize;
    return node;
}

bool convert<HostSettings>::decode (const Node& node, HostSettings& rhs)
{
    if (! node.IsMap())
        return false;

    if (node["sample_rate"]) rhs.sampleRate = node["sample_rate"].as<int>();
    if (node["block_size"])  rhs.blockSize  = node["block_size"].as<int>();
    return true;
}

Node convert<Plugin>::encode (const Plugin& rhs)
{
    Node node;
    node["schema"] = rhs.schema;
    node["name"]   = rhs.name;
    node["path"]   = rhs.path;
    node["host"]   = rhs.host;
    if (! rhs.descriptionXml.empty())
        node["description_xml"] = rhs.descriptionXml;
    return node;
}

bool convert<Plugin>::decode (const Node& node, Plugin& rhs)
{
    if (! node.IsMap())
        return false;

    if (node["schema"])         rhs.schema         = node["schema"].as<std::string>();
    if (node["name"])           rhs.name           = node["name"].as<std::string>();
    if (node["path"])           rhs.path           = node["path"].as<std::string>();
    if (node["host"])           rhs.host           = node["host"].as<HostSettings>();
    if (node["description_xml"]) rhs.descriptionXml = node["description_xml"].as<std::string>();
    return true;
}

}  // namespace YAML
