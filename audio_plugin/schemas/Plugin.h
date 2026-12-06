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

/** Host-side rendering settings for the target plugin. */
struct HostSettings
{
    int sampleRate { 48000 };
    int blockSize  { 64 };

    friend bool operator== (const HostSettings&, const HostSettings&) = default;
};

/** Schema: vstdelay/plugin/v1
 *
 *  Identifies a VST3/AU binary on disk plus the host settings to render it
 *  with.  Persisted as plugin.yaml inside a project directory. */
struct Plugin
{
    static constexpr const char* kSchema = "vstdelay/plugin/v1";

    std::string  schema { kSchema };
    std::string  name;             ///< human-readable identifier
    std::string  path;             ///< absolute path to the plugin binary
    HostSettings host  {};

    /** Full `juce::PluginDescription` serialised as XML (createXml /
     *  loadFromXml).  Optional — when empty, callers fall back to a
     *  fresh scan of `path`.  Populated by the configure step's save so
     *  re-opening a project doesn't require rescanning the plugin. */
    std::string  descriptionXml;

    friend bool operator== (const Plugin&, const Plugin&) = default;
};

}  // namespace vstdelayest::schemas

namespace YAML
{
template<>
struct convert<vstdelayest::schemas::HostSettings>
{
    static Node encode (const vstdelayest::schemas::HostSettings& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::HostSettings& rhs);
};

template<>
struct convert<vstdelayest::schemas::Plugin>
{
    static Node encode (const vstdelayest::schemas::Plugin& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::Plugin& rhs);
};
}  // namespace YAML
