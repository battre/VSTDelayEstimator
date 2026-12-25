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
#include "AdaptiveRepetitions.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "../io/YamlIO.h"

namespace vstdelayest::measure
{

const char* toString (RepDecision d) noexcept
{
    switch (d)
    {
        case RepDecision::Pilot:    return "pilot";
        case RepDecision::Kept:     return "kept";
        case RepDecision::Reduced:  return "reduced";
        case RepDecision::Reverted: return "reverted";
        case RepDecision::Disabled: return "disabled";
    }
    return "disabled";
}

std::optional<RepDecision> repDecisionFromString (const std::string& s) noexcept
{
    if (s == "pilot")    return RepDecision::Pilot;
    if (s == "kept")     return RepDecision::Kept;
    if (s == "reduced")  return RepDecision::Reduced;
    if (s == "reverted") return RepDecision::Reverted;
    if (s == "disabled") return RepDecision::Disabled;
    return std::nullopt;
}

AdaptiveRepetitionController::AdaptiveRepetitionController (
    AdaptiveRepetitionParams                         p,
    std::function<bool (const std::string& artName)> isEnabled,
    std::function<int  (const std::string& artName)> effectiveReps)
    : params (p),
      isEnabledFn (std::move (isEnabled)),
      effectiveRepsFn (std::move (effectiveReps))
{
}

AdaptiveRepetitionController::BurstKey
AdaptiveRepetitionController::burstKeyOf (const Cell& cell) noexcept
{
    return {
        cell.midiNote,
        cell.previousNote.value_or (-1),
        cell.velocity,
        cell.cc1,
        cell.cc11
    };
}

AdaptiveRepetitionController::InternalState&
AdaptiveRepetitionController::ensureInit (const std::string& artName)
{
    auto& st = states[artName];
    if (! st.initialised)
    {
        st.initialised            = true;
        st.effReps                = effectiveRepsFn ? std::max (1, effectiveRepsFn (artName)) : 1;
        st.pub.plannedRepetitions = st.effReps;
        const bool enabled        = isEnabledFn ? isEnabledFn (artName) : false;
        if (! enabled || st.effReps <= 1)
            st.pub.decision = RepDecision::Disabled;
        else
            st.pub.decision = RepDecision::Pilot;
    }
    return st;
}

void AdaptiveRepetitionController::closeOpenBurst (InternalState& st)
{
    if (! st.hasOpenBurst || st.openBurstClosed)
        return;

    st.openBurstClosed = true;
    st.closedBursts.insert (st.openBurstKey);
    ++totalClosedBursts;

    std::vector<double> validVals;
    validVals.reserve (st.openBurstPrimary.size());
    for (const auto& v : st.openBurstPrimary)
        if (v.has_value() && std::isfinite (*v))
            validVals.push_back (*v);

    if (st.openBurstDecision == RepDecision::Pilot && st.pub.decision == RepDecision::Pilot)
    {
        if (validVals.empty())
        {
            // All values nullopt (silent) -> ignore burst; does not count toward K.
            return;
        }

        ++st.pub.pilotSeen;
        bool identical = false;
        if (validVals.size() >= 2)
        {
            const auto [mn, mx] = std::minmax_element (validVals.begin(), validVals.end());
            identical = ((*mx - *mn) < params.identicalTolMs);
        }
        // Exactly one valid value -> non-identical (conservative).
        if (identical)
            ++st.pub.pilotIdentical;

        if (st.pub.pilotSeen >= params.pilotBursts)
        {
            if (st.pub.pilotIdentical == st.pub.pilotSeen)
                st.pub.decision = RepDecision::Reduced;
            else
                st.pub.decision = RepDecision::Kept;
        }
    }
    else if (st.openBurstDecision == RepDecision::Reduced && st.openBurstIsSpotCheck)
    {
        if (st.openBurstAttackRep0.has_value() && st.openBurstAttackRep1.has_value()
            && std::isfinite (*st.openBurstAttackRep0) && std::isfinite (*st.openBurstAttackRep1))
        {
            st.pub.attackSpreadsMs.push_back (
                std::abs (*st.openBurstAttackRep1 - *st.openBurstAttackRep0));
        }

        if (validVals.size() >= 2)
        {
            ++st.pub.spotChecks;
            const auto [mn, mx] = std::minmax_element (validVals.begin(), validVals.end());
            if ((*mx - *mn) >= params.identicalTolMs)
            {
                ++st.pub.spotCheckFailures;
                st.pub.decision        = RepDecision::Reverted;
                st.pub.revertedAtBurst = st.pub.pilotSeen + st.pub.burstsSinceReduction;
            }
        }
    }
}

bool AdaptiveRepetitionController::shouldRender (const Cell& cell)
{
    if (cell.isWarmup)
        return true;

    auto& st = ensureInit (cell.articulationName);
    if (st.pub.decision == RepDecision::Disabled)
        return true;

    const auto key = burstKeyOf (cell);
    const bool isNewBurst = ! st.hasOpenBurst
                            || key != st.openBurstKey
                            || cell.repetitionIndex == 0;

    if (isNewBurst)
    {
        if (st.hasOpenBurst && ! st.openBurstClosed)
            closeOpenBurst (st);

        // Bursts are contiguous by construction in PlanExpansion.cpp.
        jassert (st.closedBursts.count (key) == 0);

        st.hasOpenBurst         = true;
        st.openBurstClosed      = false;
        st.openBurstKey         = key;
        st.openBurstDecision    = st.pub.decision;
        st.openBurstIsSpotCheck = false;
        st.openBurstRepsSeen    = 0;
        st.openBurstPrimary.clear();
        st.openBurstAttackRep0.reset();
        st.openBurstAttackRep1.reset();

        if (st.pub.decision == RepDecision::Reduced)
        {
            const int j = st.pub.burstsSinceReduction;
            ++st.pub.burstsSinceReduction;
            if (params.spotCheckEvery > 0
                && (j % params.spotCheckEvery) == (params.spotCheckEvery - 1))
            {
                st.openBurstIsSpotCheck = true;
            }
        }
    }

    if (st.openBurstDecision == RepDecision::Reduced)
    {
        const bool keep = (cell.repetitionIndex == 0)
                          || (st.openBurstIsSpotCheck && cell.repetitionIndex == 1);
        if (! keep)
        {
            ++st.pub.pruned;
            return false;
        }
    }

    return true;
}

void AdaptiveRepetitionController::recordResult (const Cell&           cell,
                                                 std::optional<double> primaryMs,
                                                 std::optional<double> attackMs)
{
    if (cell.isWarmup)
        return;

    auto& st = ensureInit (cell.articulationName);
    if (st.pub.decision == RepDecision::Disabled || ! st.hasOpenBurst)
        return;

    if (burstKeyOf (cell) != st.openBurstKey)
        return;

    st.openBurstPrimary.push_back (primaryMs);
    ++st.openBurstRepsSeen;

    if (cell.repetitionIndex == 0 && attackMs.has_value())
        st.openBurstAttackRep0 = attackMs;
    else if (cell.repetitionIndex == 1 && attackMs.has_value())
        st.openBurstAttackRep1 = attackMs;

    // Close immediately when we have seen all expected reps for this burst so
    // snapshot() is accurate even on the final burst of an articulation.
    const int expectedReps = (st.openBurstDecision == RepDecision::Reduced)
                                 ? (st.openBurstIsSpotCheck ? 2 : 1)
                                 : st.effReps;
    if (st.openBurstRepsSeen >= expectedReps)
        closeOpenBurst (st);
}

void AdaptiveRepetitionController::finalize()
{
    for (auto& [name, st] : states)
    {
        if (st.hasOpenBurst && ! st.openBurstClosed)
            closeOpenBurst (st);
    }
}

void AdaptiveRepetitionController::markDisabled (const std::string& artName)
{
    auto& st = states[artName];
    st.initialised  = true;
    st.effReps      = effectiveRepsFn ? std::max (1, effectiveRepsFn (artName)) : 1;
    st.pub.decision = RepDecision::Disabled;
    st.pub.plannedRepetitions = st.effReps;
}

std::map<std::string, AdaptiveRepetitionController::ArticulationState>
AdaptiveRepetitionController::snapshot() const
{
    std::map<std::string, ArticulationState> out;
    for (const auto& [name, st] : states)
        out.emplace (name, st.pub);
    return out;
}

void AdaptiveRepetitionController::restore (
    const std::map<std::string, ArticulationState>& restored)
{
    states.clear();
    for (const auto& [name, pub] : restored)
    {
        InternalState st;
        st.pub         = pub;
        st.initialised = true;
        st.effReps     = effectiveRepsFn ? std::max (1, effectiveRepsFn (name))
                                         : std::max (1, pub.plannedRepetitions);
        if (st.pub.plannedRepetitions <= 0)
            st.pub.plannedRepetitions = st.effReps;
        states.emplace (name, std::move (st));
    }
}

std::optional<double> medianAttackSpreadMs (
    const AdaptiveRepetitionController::ArticulationState& st)
{
    if (st.attackSpreadsMs.empty())
        return std::nullopt;
    auto vals = st.attackSpreadsMs;
    std::sort (vals.begin(), vals.end());
    const std::size_t n = vals.size();
    if (n % 2 == 1)
        return vals[n / 2];
    return 0.5 * (vals[n / 2 - 1] + vals[n / 2]);
}

void saveAdaptiveRepetitionsFile (
    const juce::File&                                                             file,
    const std::map<std::string, AdaptiveRepetitionController::ArticulationState>& states)
{
    YAML::Node root (YAML::NodeType::Map);
    root["schema"] = "vstdelay/adaptive-repetitions/v1";
    YAML::Node arts (YAML::NodeType::Map);
    for (const auto& [name, st] : states)
    {
        YAML::Node n (YAML::NodeType::Map);
        n["decision"]               = std::string (toString (st.decision));
        n["pilot_bursts"]           = st.pilotSeen;
        n["pilot_identical"]        = st.pilotIdentical;
        n["spot_checks"]            = st.spotChecks;
        n["spot_check_failures"]    = st.spotCheckFailures;
        n["pruned_cells"]           = st.pruned;
        n["bursts_since_reduction"] = st.burstsSinceReduction;
        if (st.revertedAtBurst > 0)
            n["reverted_at_burst"]  = st.revertedAtBurst;
        if (st.plannedRepetitions > 0)
            n["planned_repetitions"] = st.plannedRepetitions;
        if (! st.attackSpreadsMs.empty())
        {
            YAML::Node seq (YAML::NodeType::Sequence);
            seq.SetStyle (YAML::EmitterStyle::Flow);
            for (const double v : st.attackSpreadsMs)
                seq.push_back (v);
            n["attack_spreads_ms"] = seq;
        }
        arts[name] = n;
    }
    root["articulations"] = arts;
    io::YamlIO::saveAtomic (file, root);
}

std::map<std::string, AdaptiveRepetitionController::ArticulationState>
loadAdaptiveRepetitionsFile (const juce::File& file)
{
    std::map<std::string, AdaptiveRepetitionController::ArticulationState> out;
    if (! file.existsAsFile())
        return out;

    try
    {
        const auto root = io::YamlIO::load (file);
        const auto arts = root["articulations"];
        if (! arts || ! arts.IsMap())
            return out;

        for (const auto& kv : arts)
        {
            if (! kv.first.IsScalar() || ! kv.second.IsMap())
                continue;
            const auto name = kv.first.as<std::string>();
            const auto& n   = kv.second;
            AdaptiveRepetitionController::ArticulationState st;
            if (n["decision"])
            {
                if (const auto d = repDecisionFromString (n["decision"].as<std::string>()))
                    st.decision = *d;
            }
            if (n["pilot_bursts"])           st.pilotSeen            = n["pilot_bursts"].as<int>();
            if (n["pilot_identical"])        st.pilotIdentical       = n["pilot_identical"].as<int>();
            if (n["spot_checks"])            st.spotChecks           = n["spot_checks"].as<int>();
            if (n["spot_check_failures"])    st.spotCheckFailures    = n["spot_check_failures"].as<int>();
            if (n["pruned_cells"])           st.pruned               = n["pruned_cells"].as<int>();
            if (n["bursts_since_reduction"]) st.burstsSinceReduction = n["bursts_since_reduction"].as<int>();
            if (n["reverted_at_burst"])      st.revertedAtBurst      = n["reverted_at_burst"].as<int>();
            if (n["planned_repetitions"])    st.plannedRepetitions   = n["planned_repetitions"].as<int>();
            if (const auto seq = n["attack_spreads_ms"]; seq && seq.IsSequence())
            {
                st.attackSpreadsMs.reserve (seq.size());
                for (const auto& v : seq)
                    st.attackSpreadsMs.push_back (v.as<double>());
            }
            out.emplace (name, std::move (st));
        }
    }
    catch (...)
    {
        out.clear();
    }
    return out;
}

}  // namespace vstdelayest::measure
