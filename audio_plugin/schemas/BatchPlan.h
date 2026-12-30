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

#include <map>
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
    OpusOib,          ///< "opus_oib" — EastWest Opus .oib headless GZIP/JSON wrapper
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

/** Configurable measurement grid density profile.
 *  Empty vectors / 0 / -1 sentinel values inherit project or articulation defaults. */
struct SamplingProfileConfig
{
    int                          targetNotes       { 0 };   ///< 0 = use noteStep / default; >= 2 computes step across range
    int                          noteStep          { 0 };   ///< 0 = leave default (3) unless targetNotes >= 2
    std::vector<int>             velocities;                ///< empty = inherit project default {40, 80, 110}
    std::vector<int>             cc1;                       ///< empty = inherit project default {80}
    std::vector<int>             cc11;                      ///< empty = inherit project default {127}
    int                          maxRepetitions    { 0 };   ///< 0 = uncapped (default 6 or full RR probe); > 0 caps repetitions
    int                          warmupRepetitions { -1 };  ///< < 0 = inherit default (1); >= 0 sets warmupRepetitionsOverride
    std::vector<int>             legatoIntervals;           ///< empty = inherit default {2, 5, 7, 12}
    std::vector<LegatoDirection> legatoDirections;          ///< empty = inherit default {Up, Down}
    std::optional<bool>          adaptiveRepetitions;       ///< nullopt = inherit project default
    bool                         smartPruning      { false }; ///< true = smart rep-capping + gentle step coarsening above cell budget

    friend bool operator== (const SamplingProfileConfig&, const SamplingProfileConfig&) = default;
};

/** Ordered names of built-in sampling profiles: {"full", "smart", "balanced", "survey"}. */
[[nodiscard]] const std::vector<std::string>& builtInSamplingProfileNames() noexcept;

/** True when @a name matches a built-in sampling profile (case-insensitive). */
[[nodiscard]] bool isBuiltInSamplingProfile (const std::string& name) noexcept;

/** Look up a built-in sampling profile by name (case-insensitive). */
[[nodiscard]] std::optional<SamplingProfileConfig> getBuiltInSamplingProfile (const std::string& name);

/** Normalize a profile name: trims whitespace, maps empty -> "full", and
 *  lowercases built-in names ("Full"/"FULL" -> "full") while preserving custom names. */
[[nodiscard]] std::string normalizeSamplingProfileName (const std::string& name);

/** Validate a SamplingProfileConfig and append any error messages to @a outErrors. */
[[nodiscard]] bool validateSamplingProfileConfig (const SamplingProfileConfig& cfg,
                                                  const std::string&           label,
                                                  std::vector<std::string>&    outErrors);

/** Apply @a cfg to @a art in-place.
 *  - @a cc1Locked prevents modifying `art.cc1Override` (e.g. prefix sets CC1 or Short CC1-off).
 *  - @a cc11Locked prevents modifying `art.cc11Override` (e.g. prefix sets CC11). */
void applySamplingProfileConfig (Articulation&                art,
                                 const SamplingProfileConfig& cfg,
                                 bool                         cc1Locked  = false,
                                 bool                         cc11Locked = false);

struct BatchInstrument;

/** Cleanly reset profile-controlled fields on @a art, apply @a cfg, and then
 *  re-apply explicit per-instrument overrides from @a inst. */
void resetArticulationToProfile (Articulation&                art,
                                 const SamplingProfileConfig& cfg,
                                 const BatchInstrument&       inst,
                                 bool                         cc1Locked  = false,
                                 bool                         cc11Locked = false);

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

    BatchLoaderType loader        { BatchLoaderType::SavedPatch };
    std::string     patchPath;
    std::string     snapshotPath;            ///< Optional Kontakt .nksn snapshot dropped after patchPath (.nki)
    bool            disableReverb { true };  ///< For loaders that support it (e.g. opus_oib), bypass built-in reverb

    std::string                                     expressionMapPath;
    std::vector<std::string>                        articulationInclude;
    std::vector<std::string>                        articulationExclude;
    std::map<std::string, ArticulationType>         articulationTypeOverrides;
    bool                                            cc1OffForShorts { true };

    // Optional measurement overrides (empty / 0 = inherit defaults)
    std::vector<int> velocities;
    std::vector<int> cc1;
    std::vector<int> cc11;
    int              stepOverride    { 0 };  ///< 0 = auto
    std::string      samplingProfile { "full" };
    bool             probeRange         { true };
    bool             probeRoundRobins   { true };
    bool             probeDynamics      { true };
    bool             probeVelocityZones { true };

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
    int                                         schemaVersion     { 1 };
    std::string                                 name;
    std::string                                 outputRoot;
    int                                         defaultTimeoutMin { 120 };
    std::map<std::string, SamplingProfileConfig> profiles;
    std::vector<BatchInstrument>                instruments;

    friend bool operator== (const BatchPlan&, const BatchPlan&) = default;
};

/** Resolve @a name in order: `plan.profiles` -> @a userProfiles (if non-null) -> built-ins. */
[[nodiscard]] std::optional<SamplingProfileConfig> resolveSamplingProfile (
    const BatchPlan&                                    plan,
    const std::string&                                  name,
    const std::map<std::string, SamplingProfileConfig>* userProfiles = nullptr);

/** Default user-global sampling profiles file path. */
[[nodiscard]] juce::File defaultUserProfilesFile();

/** Load user-global sampling profiles from disk (returns empty map if file does not exist). */
[[nodiscard]] std::map<std::string, SamplingProfileConfig> loadUserSamplingProfiles (
    const juce::File& file = defaultUserProfilesFile());

/** Atomically save user-global sampling profiles to disk via `io::YamlIO::saveAtomic`. */
void saveUserSamplingProfiles (const std::map<std::string, SamplingProfileConfig>& profiles,
                               const juce::File&                                   file = defaultUserProfilesFile());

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
struct convert<vstdelayest::schemas::SamplingProfileConfig>
{
    static Node encode (const vstdelayest::schemas::SamplingProfileConfig& rhs);
    static bool decode (const Node& node, vstdelayest::schemas::SamplingProfileConfig& rhs);
};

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
