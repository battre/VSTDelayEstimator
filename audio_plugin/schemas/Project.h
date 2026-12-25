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
#include <vector>

#include "../io/YamlInclude.h"

namespace vstdelayest::schemas
{

/** Project-level measurement defaults.  Each articulation inherits these
 *  unless it specifies its own override in its own YAML.  Lives directly
 *  on @ref Project so opening a project loads one block; the Configure
 *  tab edits this struct. */
struct MeasurementDefaults
{
    std::vector<int> velocities         { 40, 80, 110 };
    /** CC1 (mod wheel) values measured for every articulation by default.
     *  Each value in the list spawns a parallel set of cells, so the
     *  total cell count is the product of velocities × cc1 × cc11. */
    std::vector<int> cc1Values          { 80 };
    /** CC11 (expression) values — same multiplicative behaviour. */
    std::vector<int> cc11Values         { 127 };
    int              repetitions         { 6 };
    int              warmupRepetitions   { 1 };
    bool             adaptiveRepetitions { false };

    friend bool operator== (const MeasurementDefaults&, const MeasurementDefaults&) = default;
};

/** Schema: vstdelay/project/v1
 *
 *  Raw on-disk shape of project.yaml.  All paths are stored relative to the
 *  project directory; `vstdelayest::project::Project` wraps this struct
 *  with the project root and resolves paths on demand. */
struct Project
{
    static constexpr const char* kSchema = "vstdelay/project/v1";

    std::string              schema     { kSchema };
    std::string              name;
    std::string              createdAt;          ///< ISO-8601 UTC
    std::string              pluginYaml;         ///< relative path
    std::string              patchYaml;          ///< relative path (may be empty)
    std::vector<std::string> articulations;      ///< relative paths
    std::string              lastRunDir;         ///< relative path (may be empty)
    std::string              lastReport;         ///< relative path (may be empty)
    std::string              notes;
    /** Project-level measurement defaults — see @ref MeasurementDefaults. */
    MeasurementDefaults      measurementDefaults {};
    /** Subset of articulations the Measure tab should run.  Each entry is
     *  an articulation `name` (matching the value inside an articulation's
     *  YAML).  Empty = first-time use; Measure tab treats that as
     *  "everything selected." */
    std::vector<std::string> measureSelection    {};

    friend bool operator== (const Project&, const Project&) = default;
};

}  // namespace vstdelayest::schemas

namespace YAML
{
template<>
struct convert<vstdelayest::schemas::Project>
{
    static Node encode (const vstdelayest::schemas::Project& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::Project& rhs);
};
}  // namespace YAML
