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

#include <optional>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "../io/YamlInclude.h"
#include "Articulation.h"

namespace vstdelayest::schemas
{

/** How a batch instrument's plugin patch is loaded prior to measurement. */
enum class BatchLoaderType
{
    SavedPatch,       ///< "saved_patch" — existing project plugin.yaml + patch.yaml
    VstPreset,        ///< "vstpreset" — Steinberg .vstpreset file (Phase 2)
    KontaktNkiDnd,    ///< "kontakt_nki_dnd" — Kontakt .nki drag-and-drop (Phase 3)
    NeedsManualPrep   ///< "needs_manual_prep" — requires manual patch capture first
};

[[nodiscard]] const char* toString (BatchLoaderType t) noexcept;
[[nodiscard]] std::optional<BatchLoaderType> batchLoaderTypeFromString (const std::string& s) noexcept;

/** Lifecycle state of one instrument entry in batch_plan.yaml. */
enum class BatchItemStatus
{
    Pending,    ///< "pending"
    NeedsPrep,  ///< "needs_prep"
    Running,    ///< "running"
    Done,       ///< "done"
    Failed,     ///< "failed"
    Skipped     ///< "skipped"
};

[[nodiscard]] const char* toString (BatchItemStatus s) noexcept;
[[nodiscard]] std::optional<BatchItemStatus> batchItemStatusFromString (const std::string& s) noexcept;

/** Measurement grid density preset. */
enum class SamplingProfile
{
    Full,    ///< "full" — complete configured / default measurement grid
    Survey   ///< "survey" — fast-pass grid (2–3 velocities, ~3 notes across range, 2–3 RR repeats)
};

[[nodiscard]] const char* toString (SamplingProfile p) noexcept;
[[nodiscard]] std::optional<SamplingProfile> samplingProfileFromString (const std::string& s) noexcept;

/** Apply a sampling profile to @a art in-place.
 *  - `Full`: leaves @a art unchanged.
 *  - `Survey`: downsamples velocities to 2–3 points, adjusts `range.step` to
 *    sample ~3 notes across `[low, high]`, caps repetitions to 2–3, caps
 *    warmup repetitions to 1, and trims legato intervals to at most 2. */
void applySamplingProfile (Articulation& art, SamplingProfile profile);

/** Case-insensitive substring / glob (`*` and `?`) filter matching used for
 *  `articulation_include` and `articulation_exclude`.
 *  - If @a includePatterns is non-empty, @a name must match at least one.
 *  - If @a excludePatterns is non-empty, @a name must match none of them. */
[[nodiscard]] bool matchesArticulationFilters (const std::string&              name,
                                               const std::vector<std::string>& includePatterns,
                                               const std::vector<std::string>& excludePatterns);

/** One instrument entry in `batch_plan.yaml`. */
struct BatchInstrument
{
    std::string     id;
    std::string     library;
    std::string     instrument;
    std::string     projectDir;
    int             priority { 2 };  ///< 1 (highest) .. 4 (lowest)
    BatchItemStatus status   { BatchItemStatus::Pending };

    std::string     pluginName;
    std::string     pluginFormat;
    std::string     pluginPath;

    BatchLoaderType loader { BatchLoaderType::SavedPatch };
    std::string     patchPath;

    std::string              expressionMapPath;
    std::vector<std::string> articulationInclude;
    std::vector<std::string> articulationExclude;
    bool                     cc1OffForShorts { true };

    // Optional measurement overrides (empty / 0 = inherit defaults)
    std::vector<int> velocities;
    std::vector<int> cc1;
    std::vector<int> cc11;
    int              stepOverride    { 0 };  ///< 0 = auto
    SamplingProfile  samplingProfile { SamplingProfile::Full };
    bool             probeRange       { true };
    bool             probeRoundRobins { true };
    bool             probeDynamics    { true };

    /** Human-readable setup checklist (e.g. from Art Conductor / vendor manuals). */
    std::string setupNotes;

    // Execution metadata updated atomically by vstdelayest-cli
    std::string lastRunDir;
    std::string lastError;
    double      lastDurationSec { 0.0 };
    std::string lastUpdatedUtc;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
    friend bool operator== (const BatchInstrument&, const BatchInstrument&) = default;
#pragma clang diagnostic pop
};

/** Declarative multi-instrument batch measurement plan (`batch_plan.yaml`). */
struct BatchPlan
{
    int                          schemaVersion     { 1 };
    std::string                  name;
    std::string                  outputRoot;
    int                          defaultTimeoutMin { 30 };
    std::vector<BatchInstrument> instruments;

    friend bool operator== (const BatchPlan&, const BatchPlan&) = default;
};

/** Validation result for a BatchPlan. */
struct BatchPlanValidation
{
    bool                     ok { true };
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
};

[[nodiscard]] BatchPlanValidation validateBatchPlan (const BatchPlan& plan);

/** Serialise @a plan to a YAML string. */
[[nodiscard]] std::string batchPlanToYaml (const BatchPlan& plan);

/** Parse a BatchPlan from a YAML string.
 *  @throws io::YamlIOError on malformed YAML or invalid schema fields. */
[[nodiscard]] BatchPlan batchPlanFromYaml (const std::string& yamlText);

/** Load a BatchPlan from disk.
 *  @throws io::YamlIOError on missing file, I/O error, or parse failure. */
[[nodiscard]] BatchPlan loadBatchPlan (const juce::File& file);

/** Atomically write @a plan to @a file via `io::YamlIO::saveAtomic`.
 *  @throws io::YamlIOError on emit / I/O failure. */
void saveBatchPlan (const juce::File& file, const BatchPlan& plan);

}  // namespace vstdelayest::schemas

namespace YAML
{
template<>
struct convert<vstdelayest::schemas::BatchInstrument>
{
    static Node encode (const vstdelayest::schemas::BatchInstrument& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::BatchInstrument& rhs);
};

template<>
struct convert<vstdelayest::schemas::BatchPlan>
{
    static Node encode (const vstdelayest::schemas::BatchPlan& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::BatchPlan& rhs);
};
}  // namespace YAML
