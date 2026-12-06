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
#pragma once

#include <string>

#include "../io/YamlInclude.h"

namespace vstdelayest::schemas
{

/** Schema: vstdelay/patch/v1
 *
 *  A snapshot of a hosted plugin's state.  The opaque state blob is stored as
 *  a binary sidecar file (`stateBlob` is the relative path).  Persisted as
 *  patch.yaml inside a project directory. */
struct Patch
{
    static constexpr const char* kSchema = "vstdelay/patch/v1";

    std::string schema         { kSchema };
    std::string plugin;            ///< relative path to plugin.yaml
    std::string name;
    std::string capturedAt;        ///< ISO-8601 UTC string
    std::string pluginVersion;     ///< from PluginDescription::version
    std::string stateBlob;         ///< relative path to the binary state sidecar

    /** Free-form notes / metadata.  Encoded as a YAML map of string→string. */
    std::string micMix;
    std::string userComment;

    friend bool operator== (const Patch&, const Patch&) = default;
};

}  // namespace vstdelayest::schemas

namespace YAML
{
template<>
struct convert<vstdelayest::schemas::Patch>
{
    static Node encode (const vstdelayest::schemas::Patch& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::Patch& rhs);
};
}  // namespace YAML
