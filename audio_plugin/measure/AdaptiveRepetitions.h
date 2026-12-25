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

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <juce_core/juce_core.h>

#include "Cell.h"

namespace vstdelayest::measure
{

struct AdaptiveRepetitionParams
{
    int    pilotBursts    { 8 };    ///< K: counted pilot bursts before decision
    int    spotCheckEvery { 10 };   ///< after reduction, every Nth burst renders reps 0 and 1
    double identicalTolMs { 0.5 };  ///< max - min < tol => identical burst
};

enum class RepDecision
{
    Pilot,
    Kept,
    Reduced,
    Reverted,
    Disabled
};

[[nodiscard]] const char* toString (RepDecision d) noexcept;
[[nodiscard]] std::optional<RepDecision> repDecisionFromString (const std::string& s) noexcept;

/** Pure in-run adaptive repetition controller (WP C).
 *  Watches repetition bursts as the Pipeline steps through cells; after K
 *  all-identical pilot bursts, prunes repetitions > 0 except for periodic
 *  2-rep spot checks, and reverts to full repetitions if a spot check varies. */
class AdaptiveRepetitionController
{
public:
    AdaptiveRepetitionController (AdaptiveRepetitionParams                         params,
                                  std::function<bool (const std::string& artName)> isEnabled,
                                  std::function<int  (const std::string& artName)> effectiveReps);

    /** Before rendering a non-warmup cell.  Returns false to prune it. */
    [[nodiscard]] bool shouldRender (const Cell& cell);

    /** After a non-warmup cell was rendered.  primaryMs = pickPrimaryMetric
     *  (nullopt if silent / undetected); attackMs = pickLegatoAttackMetric for
     *  legato (else nullopt). */
    void recordResult (const Cell&           cell,
                       std::optional<double> primaryMs,
                       std::optional<double> attackMs = std::nullopt);

    /** Close any in-flight burst (e.g. at end of run). */
    void finalize();

    /** Explicitly mark an articulation as Disabled (e.g. legacy resume). */
    void markDisabled (const std::string& artName);

    /** Monotonic count of bursts closed across all articulations (for throttled saving). */
    [[nodiscard]] int closedBurstCount() const noexcept { return totalClosedBursts; }

    struct ArticulationState
    {
        RepDecision         decision             { RepDecision::Pilot };
        int                 pilotSeen            { 0 };
        int                 pilotIdentical       { 0 };
        int                 spotChecks           { 0 };
        int                 spotCheckFailures    { 0 };
        int                 pruned               { 0 };
        int                 burstsSinceReduction { 0 };
        int                 revertedAtBurst      { 0 };  ///< 1-based burst index where revert triggered
        int                 plannedRepetitions   { 0 };
        std::vector<double> attackSpreadsMs;             ///< legato: per spot-check burst, |attack r1 - attack r0|

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
        friend bool operator== (const ArticulationState&, const ArticulationState&) = default;
#pragma clang diagnostic pop
    };

    [[nodiscard]] std::map<std::string, ArticulationState> snapshot() const;
    void restore (const std::map<std::string, ArticulationState>& states);

private:
    using BurstKey = std::tuple<int, int, int, int, int>;

    struct InternalState
    {
        ArticulationState                pub;
        bool                             initialised          { false };
        int                              effReps              { 1 };
        bool                             hasOpenBurst         { false };
        bool                             openBurstClosed      { false };
        BurstKey                         openBurstKey         { 0, -1, 0, -1, -1 };
        RepDecision                      openBurstDecision    { RepDecision::Pilot };
        bool                             openBurstIsSpotCheck { false };
        int                              openBurstRepsSeen    { 0 };
        std::vector<std::optional<double>> openBurstPrimary;
        std::optional<double>            openBurstAttackRep0;
        std::optional<double>            openBurstAttackRep1;
        std::set<BurstKey>               closedBursts;
    };

    static BurstKey burstKeyOf (const Cell& cell) noexcept;
    InternalState&  ensureInit (const std::string& artName);
    void            closeOpenBurst (InternalState& st);

    AdaptiveRepetitionParams                         params;
    std::function<bool (const std::string& artName)> isEnabledFn;
    std::function<int  (const std::string& artName)> effectiveRepsFn;
    std::map<std::string, InternalState>             states;
    int                                              totalClosedBursts { 0 };
};

/** Compute median of `attackSpreadsMs`, or nullopt if empty. */
[[nodiscard]] std::optional<double> medianAttackSpreadMs (
    const AdaptiveRepetitionController::ArticulationState& st);

/** Atomically persist adaptive repetition state to `<runDir>/adaptive_repetitions.yaml`. */
void saveAdaptiveRepetitionsFile (
    const juce::File&                                                      file,
    const std::map<std::string, AdaptiveRepetitionController::ArticulationState>& states);

/** Load adaptive repetition state from `<runDir>/adaptive_repetitions.yaml`.
 *  Returns empty map if missing or unreadable. */
[[nodiscard]] std::map<std::string, AdaptiveRepetitionController::ArticulationState>
loadAdaptiveRepetitionsFile (const juce::File& file);

}  // namespace vstdelayest::measure
