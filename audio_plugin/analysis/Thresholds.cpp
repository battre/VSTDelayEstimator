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
#include "Thresholds.h"

#include "../io/YamlIO.h"

namespace vstdelayest::analysis
{

Thresholds loadThresholds (const juce::File& path)
{
    return io::YamlIO::load (path).as<Thresholds>();
}

void saveThresholds (const juce::File& path, const Thresholds& t)
{
    io::YamlIO::saveAtomic (path, YAML::convert<Thresholds>::encode (t));
}

}  // namespace vstdelayest::analysis

namespace YAML
{

using vstdelayest::analysis::Thresholds;

Node convert<Thresholds>::encode (const Thresholds& rhs)
{
    Node node;
    node["schema"]                          = std::string (Thresholds::kSchema);
    node["velocity_spread_threshold_ms"]    = rhs.velocitySpreadThresholdMs;
    node["silence_floor_dbfs"]              = rhs.silenceFloorDbfs;
    return node;
}

bool convert<Thresholds>::decode (const Node& node, Thresholds& rhs)
{
    if (! node.IsMap())
        return false;
    if (node["velocity_spread_threshold_ms"])
        rhs.velocitySpreadThresholdMs = node["velocity_spread_threshold_ms"].as<float>();
    if (node["silence_floor_dbfs"])
        rhs.silenceFloorDbfs = node["silence_floor_dbfs"].as<float>();
    return true;
}

}  // namespace YAML
