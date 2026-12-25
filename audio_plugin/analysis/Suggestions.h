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

#include "Aggregate.h"
#include "Recommend.h"
#include "../measure/VelocityZoneProber.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::analysis
{

enum class SuggestionSeverity
{
    Info,
    Suggest,
    Warn
};

enum class SuggestionConfidence
{
    Low,
    Medium,
    High
};

[[nodiscard]] const char* toString (SuggestionSeverity s) noexcept;
[[nodiscard]] const char* toString (SuggestionConfidence c) noexcept;

struct Suggestion
{
    std::string                        id;              ///< stable rule identifier (e.g. "reduce_repetitions")
    SuggestionSeverity                 severity       { SuggestionSeverity::Suggest };
    SuggestionConfidence               confidence     { SuggestionConfidence::Medium };
    bool                               autoApplicable { false };  ///< safe to apply without listening
    std::string                        title;           ///< one line, user-facing
    std::string                        detail;          ///< 1–3 sentences, user-facing, with numbers
    std::map<std::string, std::string> evidence;        ///< machine-readable evidence
    std::map<std::string, std::string> action;          ///< e.g. {"set.repetitions", "1"}
    std::vector<std::string>           cellIds;         ///< cells to inspect (S5)

    friend bool operator== (const Suggestion&, const Suggestion&) = default;
};

struct SuggestionInput
{
    const schemas::Articulation*           art { nullptr };
    bool                                   isLegatoAttackRow { false };
    std::string                            activeDetector;         ///< effective detector id
    const std::vector<ArticulationSample>* samples { nullptr };    ///< incl. detectorMs, repetition, cellId
    const ArticulationAggregate*           agg { nullptr };
    const Recommendation*                  rec { nullptr };
    const measure::VelocityZoneProfile*    velocityProbe { nullptr };   ///< may be null
    std::optional<double>                  medianPitchConfidence;
    std::optional<double>                  attackRowIdenticalShare;     ///< legato only: identical share of attack row
    int                                    defaultRepetitions { 0 };    ///< project default when art->repetitionsOverride unset (0 = infer)
    bool                                   adaptiveRepetitionsReduced { false }; ///< WP C already reduced this articulation
};

/** Pure suggestions engine (rules S1–S7).  Returns suggestions sorted by
 *  severity (Warn > Suggest > Info), then by confidence (High > Medium > Low). */
[[nodiscard]] std::vector<Suggestion> computeSuggestions (const SuggestionInput& in);

}  // namespace vstdelayest::analysis
