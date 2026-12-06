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

#include "../io/YamlInclude.h"

namespace vstdelayest::analysis
{

/** Tunable thresholds the analyze pipeline consults when deriving aggregates
 *  and recommendations.  Loadable from an optional `thresholds.yaml`
 *  alongside a project; users can override per-run from the analyze page. */
struct Thresholds
{
    static constexpr const char* kSchema = "vstdelay/thresholds/v1";

    /** When the per-velocity median of the recommendation metric varies by
     *  more than this amount (in milliseconds), `recommendVelocityBuckets`
     *  emits a per-velocity recommendation table alongside the headline
     *  scalar. */
    float velocitySpreadThresholdMs { 10.0f };

    /** Generic silence floor used for `firstSampleAbove` etc. when callers
     *  don't supply an articulation-specific value.  Default −60 dBFS. */
    float silenceFloorDbfs { -60.0f };
};

/** Load thresholds from a YAML file.  Missing fields fall back to defaults;
 *  unknown fields are ignored.  @throws io::YamlIOError on parse failure. */
[[nodiscard]] Thresholds loadThresholds (const juce::File& path);

/** Save thresholds to a YAML file via `io::YamlIO::saveAtomic`. */
void saveThresholds (const juce::File& path, const Thresholds& t);

}  // namespace vstdelayest::analysis

namespace YAML
{
template<>
struct convert<vstdelayest::analysis::Thresholds>
{
    static Node encode (const vstdelayest::analysis::Thresholds& rhs);
    static bool decode (const Node& node, vstdelayest::analysis::Thresholds& rhs);
};
}  // namespace YAML
