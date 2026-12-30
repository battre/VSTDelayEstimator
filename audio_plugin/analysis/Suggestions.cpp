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
#include "Suggestions.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

namespace vstdelayest::analysis
{

const char* toString (SuggestionSeverity s) noexcept
{
    switch (s)
    {
        case SuggestionSeverity::Info:    return "info";
        case SuggestionSeverity::Suggest: return "suggest";
        case SuggestionSeverity::Warn:    return "warn";
    }
    return "info";
}

const char* toString (SuggestionConfidence c) noexcept
{
    switch (c)
    {
        case SuggestionConfidence::Low:    return "low";
        case SuggestionConfidence::Medium: return "medium";
        case SuggestionConfidence::High:   return "high";
    }
    return "medium";
}

namespace
{

std::string fmt0 (double v)
{
    return std::to_string (static_cast<long long> (std::llround (v)));
}

std::string fmt1 (double v)
{
    std::ostringstream os;
    os << std::fixed << std::setprecision (1) << v;
    return os.str();
}

std::string fmt2 (double v)
{
    std::ostringstream os;
    os << std::fixed << std::setprecision (2) << v;
    return os.str();
}

std::string signedInt (int v)
{
    return (v > 0 ? "+" : "") + std::to_string (v);
}

std::string noteName (int midiNote)
{
    return juce::MidiMessage::getMidiNoteName (
        juce::jlimit (0, 127, midiNote), true, true, 4).toStdString();
}

std::string zoneRangeStr (int minV, int maxV, int fallbackVel)
{
    if (minV > 0 && maxV > minV)
        return std::to_string (minV) + "\xe2\x80\x93" + std::to_string (maxV);
    return std::to_string (minV > 0 ? minV : fallbackVel);
}

std::string ciRangeStr (double lo, double hi)
{
    return fmt0 (lo) + "\xe2\x80\x93" + fmt0 (hi) + " ms";
}

double medianOf (std::vector<double> vals)
{
    if (vals.empty())
        return 0.0;
    std::sort (vals.begin(), vals.end());
    const std::size_t n = vals.size();
    if (n % 2 == 1)
        return vals[n / 2];
    return 0.5 * (vals[n / 2 - 1] + vals[n / 2]);
}

double rawMad (const std::vector<double>& vals)
{
    if (vals.empty())
        return 0.0;
    const double med = medianOf (vals);
    std::vector<double> absDev;
    absDev.reserve (vals.size());
    for (const double v : vals)
        absDev.push_back (std::abs (v - med));
    return medianOf (std::move (absDev));
}

using RepGroupKey = std::tuple<int, int, int, int, int>;

RepGroupKey groupKeyOf (const ArticulationSample& s)
{
    return {
        s.midiNote.value_or (-1),
        s.startMidiNote.value_or (-1),
        s.velocity,
        s.cc1.value_or (-1),
        s.cc11.value_or (-1)
    };
}

std::vector<const ArticulationSample*> buildUniqueSamples (
    const std::vector<ArticulationSample>& samples,
    bool                                   deduplicated,
    int&                                   outMaxGroupSize)
{
    outMaxGroupSize = 0;
    std::vector<const ArticulationSample*> finite;
    finite.reserve (samples.size());
    std::map<RepGroupKey, std::vector<const ArticulationSample*>> byGroup;
    for (const auto& s : samples)
    {
        if (! std::isfinite (s.ms))
            continue;
        finite.push_back (&s);
        byGroup[groupKeyOf (s)].push_back (&s);
    }
    for (const auto& [k, grp] : byGroup)
        outMaxGroupSize = std::max (outMaxGroupSize, static_cast<int> (grp.size()));

    if (! deduplicated)
        return finite;

    std::vector<const ArticulationSample*> unique;
    unique.reserve (byGroup.size());
    std::map<RepGroupKey, const ArticulationSample*> chosen;
    for (const auto& [k, grp] : byGroup)
    {
        const ArticulationSample* best = grp.front();
        for (const auto* s : grp)
        {
            if (s->repetition.has_value()
                && (! best->repetition.has_value() || *s->repetition < *best->repetition))
            {
                best = s;
            }
        }
        chosen[k] = best;
    }

    // Preserve original sample ordering while keeping one representative per group.
    std::set<RepGroupKey> emitted;
    for (const auto* s : finite)
    {
        const auto k = groupKeyOf (*s);
        if (emitted.insert (k).second)
            unique.push_back (chosen[k]);
    }
    return unique;
}

std::optional<int> signedIntervalOf (const ArticulationSample& s) noexcept
{
    if (s.legatoInterval.has_value())
        return *s.legatoInterval;
    if (s.midiNote.has_value() && s.startMidiNote.has_value())
        return *s.midiNote - *s.startMidiNote;
    return std::nullopt;
}

const StratumStats* findStratumFor (const ArticulationAggregate& agg,
                                    const ArticulationSample&    s)
{
    const auto sint = signedIntervalOf (s);
    const std::optional<int> absInt = sint.has_value()
                                          ? std::optional<int> (std::abs (*sint))
                                          : std::nullopt;
    const StratumStats* velFallback = nullptr;
    for (const auto& st : agg.strata)
    {
        if (st.velocity != s.velocity)
            continue;
        if (st.absInterval.has_value() && absInt.has_value() && *st.absInterval == *absInt)
            return &st;
        if (st.cc1.has_value() && s.cc1.has_value() && *st.cc1 == *s.cc1)
            return &st;
        if (! st.absInterval.has_value() && ! st.cc1.has_value())
            velFallback = &st;
    }
    return velFallback;
}

bool isPitchCandidate (const std::string& detectorId) noexcept
{
    return detectorId.rfind ("pitch_", 0) == 0 || detectorUsesYin (detectorId);
}

std::vector<std::string> candidateDetectorsFor (const SuggestionInput& in,
                                                bool                   isLegatoTransition,
                                                std::string&           outFamily)
{
    std::vector<std::string> all;
    if (isLegatoTransition)
    {
        outFamily = "legato";
        all = { "pitch_departure", "pitch_slope_peak", "harmonic_energy_balance",
                "targeted_spectral_flux", "template_progress" };
    }
    else if (! in.isLegatoAttackRow && in.art != nullptr
             && in.art->type == schemas::ArticulationType::Short)
    {
        outFamily = "short";
        all = { "early_peak_threshold", "spectral_flux", "rms_derivative",
                "hp_rms_derivative", "peak_relative" };
    }
    else
    {
        outFamily = "sustain";
        all = { "early_peak_threshold", "perceptual_attack_time", "rms_derivative_peak" };
    }

    std::vector<std::string> out;
    out.reserve (all.size());
    for (auto& d : all)
        if (d != in.activeDetector)
            out.push_back (std::move (d));
    return out;
}

int severityRank (SuggestionSeverity s) noexcept
{
    switch (s)
    {
        case SuggestionSeverity::Warn:    return 0;
        case SuggestionSeverity::Suggest: return 1;
        case SuggestionSeverity::Info:    return 2;
    }
    return 3;
}

int confidenceRank (SuggestionConfidence c) noexcept
{
    switch (c)
    {
        case SuggestionConfidence::High:   return 0;
        case SuggestionConfidence::Medium: return 1;
        case SuggestionConfidence::Low:    return 2;
    }
    return 3;
}

}  // namespace

std::vector<Suggestion> computeSuggestions (const SuggestionInput& in)
{
    std::vector<Suggestion> out;
    if (in.agg == nullptr || in.agg->totalN <= 0)
        return out;

    const auto& agg = *in.agg;
    const bool isLegatoTransition =
        ! in.isLegatoAttackRow
        && ((in.art != nullptr && in.art->type == schemas::ArticulationType::Legato)
            || (in.art == nullptr && in.samples != nullptr
                && std::any_of (in.samples->begin(), in.samples->end(),
                                [] (const ArticulationSample& s) { return s.startMidiNote.has_value(); })));

    int maxObservedGroupSize = 0;
    std::vector<const ArticulationSample*> uniqueSamples;
    if (in.samples != nullptr)
        uniqueSamples = buildUniqueSamples (*in.samples, agg.repetitionsDeduplicated, maxObservedGroupSize);

    const int uniqueN = (agg.uniqueN > 0)
                            ? agg.uniqueN
                            : (in.samples != nullptr ? static_cast<int> (uniqueSamples.size()) : agg.totalN);

    // ── S7: interval_scaling (legato transitions only; computed before S2) ───
    std::map<int, std::pair<double, double>> s7RangeByVelocity;
    if (isLegatoTransition)
    {
        std::map<int, std::vector<const StratumStats*>> byVel;
        for (const auto& st : agg.strata)
        {
            if (st.absInterval.has_value() && st.n >= 6)
                byVel[st.velocity].push_back (&st);
        }

        for (const auto& [vel, strata] : byVel)
        {
            if (strata.size() < 2)
                continue;

            const StratumStats* minSt = strata.front();
            const StratumStats* maxSt = strata.front();
            std::vector<double> madns;
            madns.reserve (strata.size());
            for (const auto* st : strata)
            {
                if (st->medianMs < minSt->medianMs) minSt = st;
                if (st->medianMs > maxSt->medianMs) maxSt = st;
                madns.push_back (st->madnMs);
            }

            const double medMadn   = medianOf (std::move (madns));
            const double threshold = std::max (40.0, 2.0 * medMadn);
            const double span      = maxSt->medianMs - minSt->medianMs;

            if (span > threshold)
            {
                s7RangeByVelocity[vel] = { minSt->medianMs, maxSt->medianMs };

                Suggestion s;
                s.id             = "interval_scaling";
                s.severity       = (span >= 50.0) ? SuggestionSeverity::Warn
                                                  : SuggestionSeverity::Info;
                s.confidence     = (span >= 70.0) ? SuggestionConfidence::High
                                                  : SuggestionConfidence::Medium;
                s.autoApplicable = false;
                s.title          = "Transition time depends on interval at v" + std::to_string (vel);
                s.detail         = "Median " + fmt0 (minSt->medianMs) + " ms at "
                                   + std::to_string (*minSt->absInterval) + " st vs "
                                   + fmt0 (maxSt->medianMs) + " ms at "
                                   + std::to_string (*maxSt->absInterval)
                                   + " st \xe2\x80\x94 typical of portamento / glide or scale-run transitions. "
                                     "This is real timing behaviour, not measurement noise"
                                   + (span >= 50.0 ? "; a single track delay will miss one mode." : ".");
                s.evidence["velocity"] = std::to_string (vel);
                for (const auto* st : strata)
                    s.evidence["interval_" + std::to_string (*st->absInterval) + "_st_ms"] = fmt1 (st->medianMs);
                out.push_back (std::move (s));
            }
        }
    }

    // ── S1: reduce_repetitions (primary rows only) ───────────────────────────
    if (! in.isLegatoAttackRow && ! in.adaptiveRepetitionsReduced
        && agg.repetitionGroupCount >= 8)
    {
        int effectiveReps = 0;
        if (in.art != nullptr && in.art->repetitionsOverride.has_value())
            effectiveReps = *in.art->repetitionsOverride;
        else if (in.defaultRepetitions > 0)
            effectiveReps = in.defaultRepetitions;
        else if (maxObservedGroupSize > 0)
            effectiveReps = maxObservedGroupSize;
        else if (agg.uniqueN > 0 && agg.totalN > agg.uniqueN)
            effectiveReps = static_cast<int> (std::llround (
                static_cast<double> (agg.totalN) / static_cast<double> (agg.uniqueN)));

        const bool allIdentical = (agg.identicalRepetitionGroups == agg.repetitionGroupCount);
        const bool mostlyIdentical =
            static_cast<double> (agg.identicalRepetitionGroups)
            >= 0.9 * static_cast<double> (agg.repetitionGroupCount);

        if (effectiveReps > 1 && (allIdentical || mostlyIdentical))
        {
            const int rendersSaved = (effectiveReps - 1) * agg.repetitionGroupCount;
            Suggestion s;
            s.id             = "reduce_repetitions";
            s.severity       = SuggestionSeverity::Suggest;
            s.confidence     = allIdentical ? SuggestionConfidence::High : SuggestionConfidence::Medium;
            s.autoApplicable = allIdentical;
            s.title          = "Repetitions are identical \xe2\x80\x94 use 1 repetition";
            if (allIdentical)
            {
                s.detail = "All " + std::to_string (agg.repetitionGroupCount)
                           + " repetition groups produced identical onsets ("
                           + std::to_string (effectiveReps)
                           + " repetitions each). Setting repetitions to 1 saves "
                           + std::to_string (rendersSaved)
                           + " renders per run without changing results. The round-robin probe "
                             "measures note attacks, not "
                           + (isLegatoTransition ? "transitions." : "this articulation's onset.");
            }
            else
            {
                s.detail = std::to_string (agg.identicalRepetitionGroups) + " of "
                           + std::to_string (agg.repetitionGroupCount)
                           + " repetition groups produced identical onsets ("
                           + std::to_string (effectiveReps)
                           + " repetitions each). Setting repetitions to 1 saves "
                           + std::to_string (rendersSaved)
                           + " renders per run without changing results. The round-robin probe "
                             "measures note attacks, not "
                           + (isLegatoTransition ? "transitions." : "this articulation's onset.");
            }
            if (isLegatoTransition
                && in.attackRowIdenticalShare.has_value()
                && *in.attackRowIdenticalShare < 0.5)
            {
                s.detail += " Note-1 attacks do round-robin; with 1 repetition they are still "
                            "sampled across different cells.";
            }

            s.evidence["identical_groups"]      = std::to_string (agg.identicalRepetitionGroups);
            s.evidence["groups"]                = std::to_string (agg.repetitionGroupCount);
            s.evidence["repetitions"]           = std::to_string (effectiveReps);
            s.evidence["renders_saved_per_run"] = std::to_string (rendersSaved);
            s.action["set.repetitions"]         = "1";
            out.push_back (std::move (s));
        }
    }

    // ── S2 & S3: distinct / differing velocity zones ─────────────────────────
    const VelocityZoneComparison* primaryZone = nullptr;
    for (const auto& zc : agg.zoneComparisons)
    {
        if (zc.isPrimary)
        {
            primaryZone = &zc;
            break;
        }
    }
    if (primaryZone != nullptr)
    {
        const std::string pZone = zoneRangeStr (primaryZone->minVelocity, primaryZone->maxVelocity, primaryZone->velocity);
        const std::string pCi   = ciRangeStr (primaryZone->ci95LowMs, primaryZone->ci95HighMs);

        for (const auto& zc : agg.zoneComparisons)
        {
            if (zc.distinctness == ZoneDistinctness::None)
                continue;

            const std::string zStr = zoneRangeStr (zc.minVelocity, zc.maxVelocity, zc.velocity);
            const std::string zCi  = ciRangeStr (zc.ci95LowMs, zc.ci95HighMs);

            Suggestion s;
            s.evidence["zone"]              = zStr;
            s.evidence["velocity"]          = std::to_string (zc.velocity);
            s.evidence["median_ms"]         = fmt1 (zc.medianMs);
            s.evidence["primary_zone"]      = pZone;
            s.evidence["primary_median_ms"] = fmt1 (primaryZone->medianMs);
            s.evidence["gap_ms"]            = fmt1 (zc.gapToPrimaryMs);
            s.evidence["ci"]                = zCi;
            s.evidence["primary_ci"]        = pCi;
            s.evidence["madn_ms"]           = fmt1 (zc.madnMs);
            s.autoApplicable                = false;

            if (zc.distinctness == ZoneDistinctness::Distinct)
            {
                s.id         = "distinct_velocity_zone";
                s.severity   = SuggestionSeverity::Warn;
                s.confidence = SuggestionConfidence::High;
                s.title      = "Velocity " + zStr + " behaves like a different articulation";
                if (isLegatoTransition)
                {
                    const char* kindHint = (zc.medianMs >= primaryZone->medianMs)
                                               ? "This is typically a slow / portamento transition. "
                                               : "This behaves like a faster transition type. ";
                    s.detail = "Transitions at v" + std::to_string (zc.velocity)
                               + " take " + fmt0 (zc.medianMs) + " ms vs "
                               + fmt0 (primaryZone->medianMs) + " ms in the main zone v"
                               + pZone + " (gap " + fmt0 (zc.gapToPrimaryMs)
                               + " ms; 95 % CIs " + zCi + " vs " + pCi + "). "
                               + kindHint
                               + "It is excluded from the headline delay; use the per-zone delay "
                                 "if you play this zone, or set its timing by ear.";
                }
                else
                {
                    s.detail = "Notes at v" + std::to_string (zc.velocity)
                               + " take " + fmt0 (zc.medianMs) + " ms vs "
                               + fmt0 (primaryZone->medianMs) + " ms in the main zone v"
                               + pZone + " (gap " + fmt0 (zc.gapToPrimaryMs)
                               + " ms; 95 % CIs " + zCi + " vs " + pCi
                               + "). This velocity range triggers a different attack layer and "
                                 "is excluded from the headline delay; use the per-zone delay "
                                 "if you play this zone.";
                }
                if (const auto s7It = s7RangeByVelocity.find (zc.velocity);
                    s7It != s7RangeByVelocity.end())
                {
                    s.detail += " Its timing also scales with interval ("
                                + fmt0 (s7It->second.first) + " \xe2\x86\x92 "
                                + fmt0 (s7It->second.second) + " ms).";
                }
            }
            else  // ZoneDistinctness::Differs
            {
                s.id         = "differing_velocity_zone";
                s.severity   = SuggestionSeverity::Info;
                s.confidence = SuggestionConfidence::Medium;
                s.evidence["primary_madn_ms"] = fmt1 (primaryZone->madnMs);
                const char* dirWord = (zc.medianMs >= primaryZone->medianMs) ? "slower" : "faster";
                const double combinedSpread = zc.madnMs + primaryZone->madnMs;
                s.title      = "Velocity " + zStr + " is " + dirWord + " than the main zone";
                s.detail     = "Median " + fmt0 (zc.medianMs) + " ms vs "
                               + fmt0 (primaryZone->medianMs) + " ms (gap "
                               + fmt0 (zc.gapToPrimaryMs)
                               + " ms), which is within the combined note-to-note spread of both zones ("
                               + fmt0 (zc.madnMs) + " ms + " + fmt0 (primaryZone->madnMs)
                               + " ms = " + fmt0 (combinedSpread)
                               + " ms), so it is not excluded from the headline delay. "
                                 "Consider the per-velocity delays.";
            }
            out.push_back (std::move (s));
        }
    }

    // ── S4: consider_detector ────────────────────────────────────────────────
    std::string familyName;
    const auto candidates = candidateDetectorsFor (in, isLegatoTransition, familyName);
    std::string s4BestCandidate;

    if (uniqueN >= 30 && ! uniqueSamples.empty() && ! in.activeDetector.empty())
    {
        // Build consistency strata on uniqueSamples:
        // Legato: (vel, |interval|, dir); multi-CC1 non-legato: (vel, cc1); else (vel).
        std::set<int> distinctCc1;
        if (! isLegatoTransition)
        {
            for (const auto* s : uniqueSamples)
                if (s->cc1.has_value() && *s->cc1 >= 0)
                    distinctCc1.insert (*s->cc1);
        }
        const bool useCc1Axis = ! isLegatoTransition && distinctCc1.size() >= 2;

        using ConsKey = std::tuple<int, int, int>;
        auto consKeyOf = [&] (const ArticulationSample& s) -> ConsKey
        {
            if (isLegatoTransition)
            {
                const auto sint = signedIntervalOf (s);
                const int absI  = sint.has_value() ? std::abs (*sint) : -1;
                const int dir   = sint.has_value() ? (*sint >= 0 ? 1 : -1) : 0;
                return { s.velocity, absI, dir };
            }
            if (useCc1Axis)
                return { s.velocity, s.cc1.value_or (-1), 0 };
            return { s.velocity, 0, 0 };
        };

        // Determine if activeDetector appears in detectorMs at all.
        bool activeInMap = false;
        for (const auto* s : uniqueSamples)
        {
            if (s->detectorMs.find (in.activeDetector) != s->detectorMs.end())
            {
                activeInMap = true;
                break;
            }
        }

        auto detectorValueFor = [&] (const ArticulationSample& s,
                                     const std::string&        detId,
                                     bool                      isActive) -> std::optional<double>
        {
            if (const auto it = s.detectorMs.find (detId);
                it != s.detectorMs.end() && std::isfinite (it->second))
            {
                return it->second;
            }
            if (isActive && ! activeInMap && std::isfinite (s.ms))
                return s.ms;
            return std::nullopt;
        };

        auto computeConsistency = [&] (const std::string& detId,
                                       bool               isActive,
                                       int&               outMissing) -> std::optional<double>
        {
            outMissing = 0;
            std::map<ConsKey, std::vector<double>> buckets;
            for (const auto* s : uniqueSamples)
            {
                const auto v = detectorValueFor (*s, detId, isActive);
                if (! v.has_value())
                {
                    ++outMissing;
                    continue;
                }
                buckets[consKeyOf (*s)].push_back (*v);
            }
            std::vector<double> mads;
            for (const auto& [k, vals] : buckets)
            {
                if (vals.size() >= 4)
                    mads.push_back (rawMad (vals));
            }
            if (mads.empty())
                return std::nullopt;
            return medianOf (std::move (mads));
        };

        int activeMissing = 0;
        const auto activeConsOpt = computeConsistency (in.activeDetector, true, activeMissing);
        const auto yinConf = in.medianPitchConfidence.has_value()
                                 ? in.medianPitchConfidence
                                 : agg.medianPitchConfidence;

        if (activeConsOpt.has_value())
        {
            const double consA = *activeConsOpt;
            double bestConsD   = std::numeric_limits<double>::infinity();
            const double allowedMissing =
                static_cast<double> (activeMissing)
                + 0.02 * static_cast<double> (uniqueSamples.size());

            for (const auto& cand : candidates)
            {
                if (isPitchCandidate (cand))
                {
                    if (! yinConf.has_value() || *yinConf < 0.9)
                        continue;
                }

                int candMissing = 0;
                const auto candConsOpt = computeConsistency (cand, false, candMissing);
                if (! candConsOpt.has_value())
                    continue;

                if (static_cast<double> (candMissing) > allowedMissing + 1.0e-9)
                    continue;

                const double consD = *candConsOpt;
                if (consD <= 0.7 * consA && (consA - consD) >= 5.0)
                {
                    if (consD < bestConsD)
                    {
                        bestConsD       = consD;
                        s4BestCandidate = cand;
                    }
                }
            }

            if (! s4BestCandidate.empty())
            {
                // Recompute headline on candidate detector to get headline_change_ms.
                std::vector<VelocityZoneBound> zoneBounds;
                if (in.velocityProbe != nullptr && in.velocityProbe->zones.size() >= 2)
                {
                    for (const auto& z : in.velocityProbe->zones)
                        zoneBounds.push_back ({ z.minVelocity, z.maxVelocity });
                }
                else
                {
                    for (const auto& zc : agg.zoneComparisons)
                        if (zc.minVelocity > 0 && zc.maxVelocity > zc.minVelocity)
                            zoneBounds.push_back ({ zc.minVelocity, zc.maxVelocity });
                }

                std::vector<ArticulationSample> candSamples;
                candSamples.reserve (in.samples->size());
                for (const auto& orig : *in.samples)
                {
                    const auto it = orig.detectorMs.find (s4BestCandidate);
                    if (it == orig.detectorMs.end() || ! std::isfinite (it->second))
                        continue;
                    auto copy = orig;
                    copy.ms   = it->second;
                    candSamples.push_back (std::move (copy));
                }

                int headlineChangeMs = 0;
                std::string perZoneMediansClause;
                std::map<std::string, std::string> perZoneEvidence;
                if (! candSamples.empty())
                {
                    const auto candAgg = aggregateArticulationSamples (candSamples, 10.0, zoneBounds);
                    std::optional<schemas::ArticulationType> recType;
                    if (in.isLegatoAttackRow)
                        recType = schemas::ArticulationType::Sustain;
                    else if (in.art != nullptr)
                        recType = in.art->type;

                    const auto candRec = computeRecommendation (candAgg, {}, recType, s4BestCandidate);
                    const int currentHeadline =
                        (in.rec != nullptr)
                            ? in.rec->recommendedTrackDelayMs
                            : -static_cast<int> (std::lround (
                                  agg.hasDistinctZone ? agg.primaryZoneMedianMs : agg.overallMedianMs));
                    headlineChangeMs = candRec.recommendedTrackDelayMs - currentHeadline;

                    if (agg.perVelocity.size() >= 2 && candAgg.perVelocity.size() >= 2)
                    {
                        std::map<int, double> candMedByVel;
                        for (const auto& cvb : candAgg.perVelocity)
                            if (cvb.n > 0)
                                candMedByVel[cvb.velocity] = cvb.medianMs;

                        auto zoneLabelForVel = [&] (int vel) -> std::string
                        {
                            for (const auto& zc : agg.zoneComparisons)
                                if (zc.velocity == vel)
                                    return "v" + zoneRangeStr (zc.minVelocity, zc.maxVelocity, vel);
                            for (const auto& zb : zoneBounds)
                                if (vel >= zb.minVelocity && vel <= zb.maxVelocity)
                                    return "v" + zoneRangeStr (zb.minVelocity, zb.maxVelocity, vel);
                            return "v" + std::to_string (vel);
                        };

                        std::vector<std::string> parts;
                        for (const auto& vb : agg.perVelocity)
                        {
                            if (vb.n <= 0)
                                continue;
                            const auto cIt = candMedByVel.find (vb.velocity);
                            if (cIt == candMedByVel.end())
                                continue;
                            const std::string lbl = zoneLabelForVel (vb.velocity);
                            parts.push_back (lbl + " " + fmt0 (vb.medianMs)
                                             + " \xe2\x86\x92 " + fmt0 (cIt->second) + " ms");
                            perZoneEvidence["median_" + lbl + "_ms"] =
                                fmt1 (vb.medianMs) + " -> " + fmt1 (cIt->second);
                        }
                        if (parts.size() >= 2)
                        {
                            perZoneMediansClause = " Per-zone medians: ";
                            for (std::size_t pi = 0; pi < parts.size(); ++pi)
                            {
                                if (pi > 0)
                                    perZoneMediansClause += ", ";
                                perZoneMediansClause += parts[pi];
                            }
                            perZoneMediansClause += ".";
                        }
                    }
                }

                Suggestion s;
                s.id             = "consider_detector";
                s.severity       = SuggestionSeverity::Suggest;
                s.confidence     = (bestConsD <= 0.5 * consA)
                                       ? SuggestionConfidence::Medium
                                       : SuggestionConfidence::Low;
                s.autoApplicable = false;
                s.title          = "Detector " + s4BestCandidate + " is more consistent for this articulation";
                s.detail         = "Within comparable cells, " + s4BestCandidate + " varies "
                                   + fmt1 (bestConsD) + " ms vs " + fmt1 (consA) + " ms for "
                                   + in.activeDetector + ". Switching would move the delay by "
                                   + signedInt (headlineChangeMs)
                                   + " ms." + perZoneMediansClause
                                   + " Consistency is not correctness \xe2\x80\x94 listen to "
                                     "the cells listed under 'Review these cells' before switching "
                                     "(Analyze tab \xe2\x86\x92 " + familyName + " onset).";

                s.evidence["active"]                   = in.activeDetector;
                s.evidence["active_consistency_ms"]    = fmt1 (consA);
                s.evidence["candidate"]                = s4BestCandidate;
                s.evidence["candidate_consistency_ms"] = fmt1 (bestConsD);
                if (yinConf.has_value())
                    s.evidence["yin_confidence"]       = fmt2 (*yinConf);
                s.evidence["headline_change_ms"]       = std::to_string (headlineChangeMs);
                for (auto& [k, v] : perZoneEvidence)
                    s.evidence[k] = std::move (v);
                s.action["set." + familyName + "_onset.kind"] = s4BestCandidate;
                out.push_back (std::move (s));
            }
        }
    }

    // ── S5: review_cells ─────────────────────────────────────────────────────
    if (uniqueN >= 12 && ! uniqueSamples.empty())
    {
        // Pick reference detector R: S4 candidate if present, else first available non-active candidate.
        std::string refDetector = s4BestCandidate;
        if (refDetector.empty())
        {
            for (const auto& cand : candidates)
            {
                int avail = 0;
                for (const auto* s : uniqueSamples)
                {
                    if (const auto it = s->detectorMs.find (cand);
                        it != s->detectorMs.end() && std::isfinite (it->second))
                    {
                        ++avail;
                    }
                }
                if (avail >= 4)
                {
                    refDetector = cand;
                    break;
                }
            }
        }

        // Compute median(A - R) across unique samples where both A and R exist.
        std::optional<double> offsetAR;
        if (! refDetector.empty())
        {
            std::vector<double> diffs;
            diffs.reserve (uniqueSamples.size());
            for (const auto* s : uniqueSamples)
            {
                const auto itR = s->detectorMs.find (refDetector);
                if (itR == s->detectorMs.end() || ! std::isfinite (itR->second))
                    continue;
                double aVal = s->ms;
                if (! in.activeDetector.empty())
                {
                    if (const auto itA = s->detectorMs.find (in.activeDetector);
                        itA != s->detectorMs.end() && std::isfinite (itA->second))
                    {
                        aVal = itA->second;
                    }
                }
                if (std::isfinite (aVal))
                    diffs.push_back (aVal - itR->second);
            }
            if (! diffs.empty())
                offsetAR = medianOf (std::move (diffs));
        }

        // Build outlier set by cellId AND by group key (so deduped representative matches).
        std::set<std::string> outlierIds (agg.outlierCellIds.begin(), agg.outlierCellIds.end());
        std::set<RepGroupKey> outlierGroups;
        if (in.samples != nullptr && ! outlierIds.empty())
        {
            for (const auto& s : *in.samples)
                if (! s.cellId.empty() && outlierIds.count (s.cellId) > 0)
                    outlierGroups.insert (groupKeyOf (s));
        }

        struct ReviewCand
        {
            const ArticulationSample* sample { nullptr };
            double                    aVal   { 0.0 };
            std::optional<double>     rVal;
            double                    stratumMedian { 0.0 };
            double                    sortKey       { 0.0 };
        };

        std::vector<ReviewCand> outlierCands;
        std::vector<ReviewCand> disagreeCands;

        for (const auto* s : uniqueSamples)
        {
            if (s->cellId.empty())
                continue;

            const auto* st = findStratumFor (agg, *s);
            const double stMed = (st != nullptr) ? st->medianMs : agg.overallMedianMs;

            double aVal = s->ms;
            if (! in.activeDetector.empty())
            {
                if (const auto itA = s->detectorMs.find (in.activeDetector);
                    itA != s->detectorMs.end() && std::isfinite (itA->second))
                {
                    aVal = itA->second;
                }
            }

            std::optional<double> rVal;
            if (! refDetector.empty())
            {
                if (const auto itR = s->detectorMs.find (refDetector);
                    itR != s->detectorMs.end() && std::isfinite (itR->second))
                {
                    rVal = itR->second;
                }
            }

            const bool isOut = (outlierIds.count (s->cellId) > 0)
                               || (outlierGroups.count (groupKeyOf (*s)) > 0);
            if (isOut)
            {
                outlierCands.push_back ({ s, aVal, rVal, stMed, std::abs (s->ms - stMed) });
            }
            else if (offsetAR.has_value() && rVal.has_value())
            {
                const double score = std::abs ((aVal - *rVal) - *offsetAR);
                if (score > 40.0)
                    disagreeCands.push_back ({ s, aVal, rVal, stMed, score });
            }
        }

        auto byScoreDesc = [] (const ReviewCand& a, const ReviewCand& b)
        {
            if (a.sortKey != b.sortKey)
                return a.sortKey > b.sortKey;
            return a.sample->cellId < b.sample->cellId;
        };
        std::sort (outlierCands.begin(), outlierCands.end(), byScoreDesc);
        std::sort (disagreeCands.begin(), disagreeCands.end(), byScoreDesc);

        std::vector<ReviewCand> selected;
        std::set<RepGroupKey> usedGroups;
        auto pushFrom = [&] (const std::vector<ReviewCand>& src)
        {
            for (const auto& c : src)
            {
                if (selected.size() >= 5)
                    break;
                if (usedGroups.insert (groupKeyOf (*c.sample)).second)
                    selected.push_back (c);
            }
        };
        pushFrom (outlierCands);
        pushFrom (disagreeCands);

        if (! selected.empty())
        {
            Suggestion s;
            s.id             = "review_cells";
            s.severity       = SuggestionSeverity::Info;
            s.confidence     = SuggestionConfidence::Medium;
            s.autoApplicable = false;
            s.title          = "Review these " + std::to_string (selected.size()) + " cells";
            s.detail         = "Detectors disagree or the value is far from comparable cells. "
                               "Open them in the Cell Inspector and set manual anchors \xe2\x80\x94 "
                               "anchors on these cells are the most informative for choosing a detector.";
            for (const auto& c : selected)
            {
                s.cellIds.push_back (c.sample->cellId);
                std::string ev = "active: " + fmt1 (c.aVal) + " ms";
                if (c.rVal.has_value() && ! refDetector.empty())
                    ev += " \xc2\xb7 " + refDetector + ": " + fmt1 (*c.rVal) + " ms";
                ev += " \xc2\xb7 similar cells median: " + fmt1 (c.stratumMedian) + " ms";
                s.evidence[c.sample->cellId] = std::move (ev);
            }
            out.push_back (std::move (s));
        }
    }

    // ── S6: velocity_probe_mismatch ──────────────────────────────────────────
    if (! in.isLegatoAttackRow && in.velocityProbe != nullptr && ! in.velocityProbe->zones.empty())
    {
        struct Mismatch
        {
            std::string zoneStr;
            double      probeMs    { 0.0 };
            double      measuredMs { 0.0 };
        };
        std::vector<Mismatch> mismatches;

        auto checkBucket = [&] (int vel, double measuredMed, double madn)
        {
            for (const auto& z : in.velocityProbe->zones)
            {
                if (vel < z.minVelocity || vel > z.maxVelocity)
                    continue;
                const double thresh = std::max (50.0, 3.0 * madn);
                if (std::abs (measuredMed - z.medianDelayMs) > thresh)
                {
                    mismatches.push_back ({
                        zoneRangeStr (z.minVelocity, z.maxVelocity, vel),
                        z.medianDelayMs,
                        measuredMed
                    });
                }
                break;
            }
        };

        if (! agg.zoneComparisons.empty())
        {
            for (const auto& zc : agg.zoneComparisons)
                checkBucket (zc.velocity, zc.medianMs, zc.madnMs);
        }
        else
        {
            for (const auto& vb : agg.perVelocity)
            {
                if (vb.n <= 0)
                    continue;
                std::vector<double> madns;
                for (const auto& st : agg.strata)
                    if (st.velocity == vb.velocity)
                        madns.push_back (st.madnMs);
                const double madn = madns.empty() ? 0.0 : medianOf (std::move (madns));
                checkBucket (vb.velocity, vb.medianMs, madn);
            }
        }

        if (! mismatches.empty())
        {
            const std::string startStr = noteName (in.velocityProbe->startNote);
            const std::string probeStr = noteName (in.velocityProbe->probeNote);

            Suggestion s;
            s.id             = "velocity_probe_mismatch";
            s.severity       = SuggestionSeverity::Info;
            s.confidence     = SuggestionConfidence::Medium;
            s.autoApplicable = false;
            s.title          = "Velocity probe delay disagrees with the measurement";

            if (mismatches.size() == 1)
            {
                const auto& m = mismatches.front();
                s.detail = "The zone probe (one transition " + startStr + "\xe2\x86\x92" + probeStr
                           + ") reported " + fmt0 (m.probeMs) + " ms for v" + m.zoneStr
                           + ", but measured cells in that zone have a median of "
                           + fmt0 (m.measuredMs)
                           + " ms. Zone boundaries are still used; probe delay values are not reliable.";
                s.evidence["zone"]        = m.zoneStr;
                s.evidence["probe_ms"]    = fmt1 (m.probeMs);
                s.evidence["measured_ms"] = fmt1 (m.measuredMs);
            }
            else
            {
                std::string clauses;
                std::string zoneList;
                for (std::size_t i = 0; i < mismatches.size(); ++i)
                {
                    if (i > 0)
                    {
                        clauses  += "; ";
                        zoneList += ", ";
                    }
                    clauses += fmt0 (mismatches[i].probeMs) + " ms vs measured "
                               + fmt0 (mismatches[i].measuredMs) + " ms for v"
                               + mismatches[i].zoneStr;
                    zoneList += mismatches[i].zoneStr;
                }
                s.detail = "The zone probe (one transition " + startStr + "\xe2\x86\x92" + probeStr
                           + ") reported " + clauses
                           + ". Zone boundaries are still used; probe delay values are not reliable.";
                s.evidence["zone"]        = zoneList;
                s.evidence["probe_ms"]    = fmt1 (mismatches.front().probeMs);
                s.evidence["measured_ms"] = fmt1 (mismatches.front().measuredMs);
            }
            s.evidence["probe_note"] = probeStr;
            s.evidence["start_note"] = startStr;
            out.push_back (std::move (s));
        }
    }

    // ── S8: bimodal_distribution ─────────────────────────────────────────────
    // Warn when valid measurements split into two well-separated modes that are
    // not already explained by velocity zones or interval_scaling.
    const bool alreadyExplainedBimodal =
        (in.rec != nullptr && in.rec->velocityTiered)
        || ! s7RangeByVelocity.empty();

    if (! alreadyExplainedBimodal && uniqueSamples.size() >= 16)
    {
        std::vector<double> vals;
        vals.reserve (uniqueSamples.size());
        for (const auto* sp : uniqueSamples)
            if (std::isfinite (sp->ms))
                vals.push_back (sp->ms);

        if (vals.size() >= 16)
        {
            std::sort (vals.begin(), vals.end());
            const std::size_t n       = vals.size();
            const std::size_t minSide = std::max<std::size_t> (4, n / 5);

            std::vector<double> ps (n + 1, 0.0);
            std::vector<double> ps2 (n + 1, 0.0);
            for (std::size_t i = 0; i < n; ++i)
            {
                ps[i + 1]  = ps[i] + vals[i];
                ps2[i + 1] = ps2[i] + vals[i] * vals[i];
            }

            const double totalMean = ps[n] / static_cast<double> (n);
            const double totalSse  = std::max (0.0, ps2[n] - static_cast<double> (n) * totalMean * totalMean);

            if (totalSse > 1.0e-6)
            {
                std::size_t bestSplit = 0;
                double      bestSse   = std::numeric_limits<double>::infinity();
                for (std::size_t k = minSide; k + minSide <= n; ++k)
                {
                    const double n1  = static_cast<double> (k);
                    const double n2  = static_cast<double> (n - k);
                    const double s1  = ps[k];
                    const double s2  = ps[n] - ps[k];
                    const double sse = (ps2[k] - (s1 * s1) / n1)
                                       + ((ps2[n] - ps2[k]) - (s2 * s2) / n2);
                    if (sse < bestSse)
                    {
                        bestSse   = sse;
                        bestSplit = k;
                    }
                }

                const double eta2 = 1.0 - (bestSse / totalSse);
                if (bestSplit >= minSide && eta2 >= 0.72)
                {
                    auto sliceStats = [&] (std::size_t lo, std::size_t hi)
                    {
                        const std::size_t m = hi - lo;
                        const double med = (m % 2 == 1)
                            ? vals[lo + m / 2]
                            : 0.5 * (vals[lo + m / 2 - 1] + vals[lo + m / 2]);
                        const double q1  = vals[lo + m / 4];
                        const double q3  = vals[lo + (3 * m) / 4];
                        return std::pair<double, double> { med, std::max (0.0, q3 - q1) };
                    };

                    const auto [medLo, iqrLo] = sliceStats (0, bestSplit);
                    const auto [medHi, iqrHi] = sliceStats (bestSplit, n);
                    const double gap          = medHi - medLo;
                    const double withinSpread = std::max ({ iqrLo, iqrHi, 10.0 });
                    const double ratio        = gap / withinSpread;

                    if (gap >= 50.0 && ratio >= 2.5)
                    {
                        const int pctLo = static_cast<int> (std::lround (100.0 * static_cast<double> (bestSplit) / static_cast<double> (n)));
                        const int pctHi = 100 - pctLo;

                        Suggestion s;
                        s.id             = "bimodal_distribution";
                        s.severity       = SuggestionSeverity::Warn;
                        s.confidence     = (gap >= 80.0 && ratio >= 3.5)
                                               ? SuggestionConfidence::High
                                               : SuggestionConfidence::Medium;
                        s.autoApplicable = false;
                        s.title          = "Bimodal delay distribution (" + fmt0 (medLo)
                                           + " ms vs " + fmt0 (medHi) + " ms)";
                        s.detail         = "Measurements split into two distinct clusters: ~"
                                           + fmt0 (medLo) + " ms (" + std::to_string (pctLo)
                                           + "%, IQR " + fmt0 (iqrLo) + " ms) and ~"
                                           + fmt0 (medHi) + " ms (" + std::to_string (pctHi)
                                           + "%, IQR " + fmt0 (iqrHi)
                                           + " ms). A single track delay will miss one mode \xe2\x80\x94 "
                                             "inspect the histogram and pitch/CC1/interval breakdown in report.html.";
                        s.evidence["mode_low_ms"]  = fmt1 (medLo);
                        s.evidence["mode_high_ms"] = fmt1 (medHi);
                        s.evidence["mode_low_pct"] = std::to_string (pctLo);
                        s.evidence["mode_high_pct"] = std::to_string (pctHi);
                        s.evidence["gap_ms"]       = fmt1 (gap);
                        out.push_back (std::move (s));
                    }
                }
            }
        }
    }

    // Sort by severity (Warn > Suggest > Info), then confidence (High > Medium > Low).
    std::stable_sort (out.begin(), out.end(),
                      [] (const Suggestion& a, const Suggestion& b)
                      {
                          const int sa = severityRank (a.severity);
                          const int sb = severityRank (b.severity);
                          if (sa != sb)
                              return sa < sb;
                          return confidenceRank (a.confidence) < confidenceRank (b.confidence);
                      });

    return out;
}

}  // namespace vstdelayest::analysis
