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

enum class CellStatus
{
    Pending,
    Done,
    Failed,
    Skipped,
    Pruned
};

const char* toString (CellStatus s) noexcept;
CellStatus  cellStatusFromString (const std::string& s) noexcept;

/** One row in a Manifest's per-cell status table. */
struct ManifestCell
{
    std::string  cellId;
    std::string  audioPath;     ///< relative path to the WAV
    std::string  featuresPath;  ///< relative path to the feature CSV
    CellStatus   status { CellStatus::Pending };
    std::string  errorMessage;  ///< populated when status == Failed

    friend bool operator== (const ManifestCell&, const ManifestCell&) = default;
};

/** Schema: vstdelay/manifest/v1
 *
 *  Written by the measurement pipeline and read by the analyze pipeline.
 *  Self-contained: includes articulation snapshots inline so the run
 *  survives later edits to source YAMLs. */
struct Manifest
{
    static constexpr const char* kSchema = "vstdelay/manifest/v1";

    std::string schema { kSchema };
    std::string startedAt;          ///< ISO-8601 UTC
    std::string finishedAt;         ///< ISO-8601 UTC, empty while running

    int    sampleRate { 48000 };
    int    blockSize  { 64 };
    int    pdcSamples { 0 };

    std::string pluginName;
    std::string pluginVersion;
    std::string pluginPath;

    std::vector<ManifestCell> cells;

    friend bool operator== (const Manifest&, const Manifest&) = default;
};

}  // namespace vstdelayest::schemas

namespace YAML
{
template<>
struct convert<vstdelayest::schemas::ManifestCell>
{
    static Node encode (const vstdelayest::schemas::ManifestCell& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::ManifestCell& rhs);
};

template<>
struct convert<vstdelayest::schemas::Manifest>
{
    static Node encode (const vstdelayest::schemas::Manifest& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::Manifest& rhs);
};
}  // namespace YAML
