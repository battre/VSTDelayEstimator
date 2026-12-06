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

#include <juce_core/juce_core.h>

#include "../schemas/Project.h"

namespace vstdelayest::project
{

/** In-memory model of an open project.
 *
 *  Wraps `schemas::Project` (the raw on-disk shape) with the project root
 *  directory and convenience accessors that resolve every relative path
 *  against that root.  The schema itself stays string-typed so it can be
 *  emitted unchanged through `io::YamlIO::saveAtomic`.
 *
 *  Message thread only.  Forms mutate the schema in place and call `save()`. */
class Project
{
public:
    /** Construct from an empty schema sitting at @a rootDir.  The project is
     *  not auto-saved; call `save()` to persist. */
    Project (juce::File rootDir, schemas::Project schema);

    // ── Identity / persistence ────────────────────────────────────────────────

    [[nodiscard]] const juce::File&        root()   const noexcept { return rootDir; }
    [[nodiscard]] const schemas::Project&  data()   const noexcept { return schema_; }
    [[nodiscard]] schemas::Project&        data()   noexcept       { return schema_; }
    [[nodiscard]] const juce::String&      name()   const noexcept { return cachedName; }

    /** Path to the on-disk project.yaml (always `<root>/project.yaml`). */
    [[nodiscard]] juce::File projectYamlFile() const;

    // ── Resolved paths ────────────────────────────────────────────────────────

    /** `<root>/<schema.plugin_yaml>`; returns a non-existent juce::File if
     *  the schema field is empty. */
    [[nodiscard]] juce::File pluginYamlFile() const;
    [[nodiscard]] juce::File patchYamlFile()  const;

    [[nodiscard]] std::vector<juce::File> articulationFiles() const;

    [[nodiscard]] juce::File lastRunDir()  const;
    [[nodiscard]] juce::File lastReport()  const;

    // ── Mutation ──────────────────────────────────────────────────────────────

    /** Re-scan `articulations/` and `plans/` on disk, replacing the schema
     *  lists with whatever .yaml files are physically present (alphabetical).
     *  Lets the user drop YAMLs into the project tree by hand and have them
     *  show up after refresh.  Does not save automatically. */
    void refresh();

    /** Refresh the cached display name from `schema_.name`.  Call after
     *  mutating `data().name` directly. */
    void invalidateNameCache();

    // ── Step completion ───────────────────────────────────────────────────────

    [[nodiscard]] bool hasPlugin()        const;
    [[nodiscard]] bool hasPatch()         const;
    [[nodiscard]] bool hasArticulations() const noexcept { return ! schema_.articulations.empty(); }
    [[nodiscard]] bool hasRun()           const;
    [[nodiscard]] bool hasReport()        const;

private:
    juce::File          rootDir;
    schemas::Project    schema_;
    juce::String        cachedName;

    [[nodiscard]] juce::File resolve (const std::string& relativePath) const;

    /** List `*.yaml` files inside `<root>/<subdir>/`, sorted alphabetically.
     *  Returns relative paths (e.g. "articulations/sustain.yaml") so they can
     *  be written straight back into the schema. */
    [[nodiscard]] std::vector<std::string> scanYamlsRelative (const juce::String& subdir) const;
};

}  // namespace vstdelayest::project
