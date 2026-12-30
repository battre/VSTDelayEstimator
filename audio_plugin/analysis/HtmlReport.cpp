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
#include "HtmlReport.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Aggregate.h"
#include "AnalyzeSession.h"
#include "Recommend.h"
#include "Suggestions.h"
#include "../io/YamlIO.h"
#include "../measure/AdaptiveRepetitions.h"
#include "../measure/Cell.h"
#include "../measure/Cc1ZoneProber.h"
#include "../measure/VelocityZoneProber.h"
#include "../schemas/Articulation.h"
#include "../schemas/Manifest.h"
#include "../schemas/Plugin.h"

namespace vstdelayest::analysis
{

namespace
{
namespace html_report_detail
{

struct CellObservation
{
    std::string                cellId;
    int                        note      { 0 };
    std::optional<int>         startNote;
    int                        velocity  { 0 };
    std::optional<int>         cc1;
    std::optional<int>         cc11;
    std::optional<std::string> direction;
    double                     ms        { 0.0 };
    std::optional<double>      manualAnchorMs;
    std::optional<double>         pitchConfidence;
    std::optional<double>         timeToSilenceMs;
    std::optional<int>            repetition;
    std::map<std::string, double> detectorMs;
    bool                          isOutlier { false };
};

struct BasicStats
{
    int    n        { 0 };
    double mean     { 0.0 };
    double sd       { 0.0 };
    double minVal   { 0.0 };
    double p10      { 0.0 };
    double q1       { 0.0 };
    double median   { 0.0 };
    double q3       { 0.0 };
    double p90      { 0.0 };
    double maxVal   { 0.0 };

    [[nodiscard]] double iqr() const noexcept { return q3 - q1; }
};

double percentileSorted (const std::vector<double>& sorted, double p) noexcept
{
    if (sorted.empty())
        return 0.0;
    if (sorted.size() == 1)
        return sorted.front();
    const double pos = p * static_cast<double> (sorted.size() - 1);
    const auto   lo  = static_cast<std::size_t> (std::floor (pos));
    const auto   hi  = static_cast<std::size_t> (std::ceil (pos));
    const double frac = pos - static_cast<double> (lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

BasicStats computeBasicStats (const std::vector<double>& values)
{
    BasicStats s;
    if (values.empty())
        return s;

    std::vector<double> sorted = values;
    std::sort (sorted.begin(), sorted.end());

    s.n      = static_cast<int> (sorted.size());
    s.minVal = sorted.front();
    s.p10    = percentileSorted (sorted, 0.10);
    s.q1     = percentileSorted (sorted, 0.25);
    s.median = percentileSorted (sorted, 0.50);
    s.q3     = percentileSorted (sorted, 0.75);
    s.p90    = percentileSorted (sorted, 0.90);
    s.maxVal = sorted.back();

    const double sum = std::accumulate (sorted.begin(), sorted.end(), 0.0);
    s.mean = sum / static_cast<double> (s.n);

    if (s.n >= 2)
    {
        double sqSum = 0.0;
        for (const double v : sorted)
        {
            const double d = v - s.mean;
            sqSum += d * d;
        }
        s.sd = std::sqrt (sqSum / static_cast<double> (s.n - 1));
    }
    return s;
}

struct ArticulationReportRow
{
    std::string               name;
    std::string               typeLabel;   ///< "Short", "Sustain", "Legato Attack", "Legato Transition"
    schemas::ArticulationType type         { schemas::ArticulationType::Sustain };
    bool                      isLegatoAttack { false };
    schemas::Articulation     art;
    std::string               detectorLabel;
    std::string               activeDetectorId;
    std::vector<CellObservation> observations;
    std::vector<ArticulationSample> samples;
    ArticulationAggregate     aggregate;
    Recommendation            recommendation;
    std::vector<Suggestion>   suggestions;
    BasicStats                stats;          ///< computed over all valid observations (inliers)
    std::optional<int>        chosenDelayMs;
    int                       manualAnchorCount { 0 };
    std::optional<double>     manualAnchorMeanMs;
    std::optional<double>     rrMedianIqrMs;
    std::optional<double>     rrMedianSdMs;
    int                       rrGroupCount { 0 };
};

juce::String escapeHtml (const juce::String& s)
{
    juce::String out;
    out.preallocateBytes (static_cast<size_t> (s.getNumBytesAsUTF8()) + 16);
    for (auto p = s.getCharPointer(); ! p.isEmpty(); ++p)
    {
        const auto c = *p;
        switch (c)
        {
            case '&':  out << "&amp;";  break;
            case '<':  out << "&lt;";   break;
            case '>':  out << "&gt;";   break;
            case '"':  out << "&quot;"; break;
            case '\'': out << "&#39;";  break;
            default:   out << juce::String::charToString (c); break;
        }
    }
    return out;
}

juce::String escapeHtmlStd (const std::string& s)
{
    return escapeHtml (juce::String::fromUTF8 (s.c_str()));
}

/** Escape a UTF-8 string as a JSON string literal safe for embedding inside
 *  an HTML <script> block (escapes <, >, & as Unicode escapes so </script>
 *  or HTML entities can never appear verbatim). */
juce::String escapeJsonString (const std::string& s)
{
    const auto js = juce::String::fromUTF8 (s.c_str());
    juce::String out;
    out.preallocateBytes (s.size() + 16);
    out << "\"";
    for (auto p = js.getCharPointer(); ! p.isEmpty(); ++p)
    {
        const auto c = *p;
        switch (c)
        {
            case '"':  out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b";  break;
            case '\f': out << "\\f";  break;
            case '\n': out << "\\n";  break;
            case '\r': out << "\\r";  break;
            case '\t': out << "\\t";  break;
            case '<':  out << "\\u003c"; break;
            case '>':  out << "\\u003e"; break;
            case '&':  out << "\\u0026"; break;
            default:
                if (c < 0x20)
                    out << juce::String::formatted ("\\u%04x", static_cast<unsigned int> (c));
                else
                    out << juce::String::charToString (c);
                break;
        }
    }
    out << "\"";
    return out;
}

/** Escape a text value for CSV with formula-injection protection (prefixes
 *  leading =, +, -, @, \t, \r with a single quote so spreadsheet apps never
 *  execute it as a formula). */
std::string sanitizeCsvText (const std::string& s)
{
    if (s.empty())
        return s;
    const char c = s.front();
    if (c == '=' || c == '+' || c == '-' || c == '@' || c == '\t' || c == '\r')
        return "'" + s;
    return s;
}

bool isConSordinoName (const std::string& name)
{
    const auto lower = juce::String::fromUTF8 (name.c_str()).toLowerCase();
    return lower.endsWith (" cs")
           || lower.contains (" cs ")
           || lower.contains ("(cs)")
           || lower.contains ("-cs")
           || lower.contains ("con sordino");
}

std::string fmtDelayNoUnit (int ms)
{
    if (ms > 0)
        return "+" + std::to_string (ms);
    return std::to_string (ms);
}

std::string formatInlineVelocityDelays (const ArticulationReportRow& r)
{
    std::vector<std::pair<int, int>> pairs;
    if (! r.recommendation.recommendedTrackDelayMsByVelocity.empty())
    {
        for (const auto& [v, d] : r.recommendation.recommendedTrackDelayMsByVelocity)
            pairs.emplace_back (v, d);
    }
    else
    {
        for (const auto& b : r.aggregate.perVelocity)
            if (b.n > 0)
                pairs.emplace_back (b.velocity, -static_cast<int> (std::lround (b.medianMs)));
    }
    if (pairs.empty())
        return {};

    std::string out;
    for (std::size_t k = 0; k < pairs.size(); ++k)
    {
        if (k > 0)
            out += " \xc2\xb7 ";  // middle dot
        out += "v" + std::to_string (pairs[k].first) + ": " + fmtDelayNoUnit (pairs[k].second);
    }
    out += " ms";
    return out;
}

juce::String noteName (int midiNote)
{
    return juce::MidiMessage::getMidiNoteName (
        juce::jlimit (0, 127, midiNote), true, true, 4);
}

juce::String fmt1 (double v)
{
    return juce::String::formatted ("%.1f", v);
}

juce::String fmtDelay (int ms)
{
    if (ms > 0)
        return "+" + juce::String (ms) + " ms";
    return juce::String (ms) + " ms";
}

std::string formatShortDetector (const schemas::ShortOnsetConfig& cfg,
                                 const std::string& overrideKind)
{
    const std::string k = overrideKind.empty() ? cfg.kind : overrideKind;
    if (k == "absolute_threshold")
        return juce::String::formatted ("Absolute (%g dBFS)",
                                        static_cast<double> (cfg.absoluteDbfs)).toStdString();
    if (k == "peak_relative")
        return juce::String::formatted ("Peak Relative (%g dB)",
                                        static_cast<double> (cfg.peakRelativeDbBelowPeak)).toStdString();
    if (k == "rms_derivative")
        return juce::String::formatted ("RMS Derivative (%.0f%%, %d ms)",
                                        cfg.rmsDtPeakFraction * 100.0, cfg.rmsWindowMs).toStdString();
    if (k == "spectral_flux")
        return juce::String::formatted ("Spectral Flux (x%g)",
                                        cfg.spectralFluxRiseFactor).toStdString();
    if (k == "hfc")
        return juce::String::formatted ("HFC (x%g)", cfg.hfcRiseFactor).toStdString();
    if (k == "hp_rms_derivative")
        return juce::String::formatted ("HP-RMS Deriv (%g Hz, %.0f%%)",
                                        cfg.highPassCutoffHz,
                                        cfg.rmsDtPeakFraction * 100.0).toStdString();
    if (k == "perceptual_attack_time")
        return juce::String::formatted ("Perceptual Attack Time (%d ms)",
                                        cfg.rmsWindowMs).toStdString();
    if (k == "early_peak_threshold")
        return juce::String::formatted ("Early-Peak Threshold (%g dB, %d ms)",
                                        static_cast<double> (cfg.earlyPeakDbBelow),
                                        cfg.earlyPeakWindowMs).toStdString();
    return k.empty() ? std::string (schemas::kDefaultShortOnsetDetector) : k;
}

std::string formatSustainDetector (const schemas::SustainOnsetConfig& cfg,
                                   const std::string& overrideKind)
{
    const std::string k = overrideKind.empty() ? cfg.kind : overrideKind;
    if (k == "percent_of_sustain")
        return juce::String::formatted ("Percent of Sustain (%.0f%%)",
                                        cfg.sustainPercent * 100.0).toStdString();
    if (k == "rms_derivative_peak")
        return juce::String::formatted ("RMS Deriv Peak (%.0f%%, %d ms)",
                                        cfg.rmsDtPeakFraction * 100.0, cfg.rmsWindowMs).toStdString();
    if (k == "pitch_arrival")
        return juce::String::formatted ("Pitch Arrival (+/-%g c, %d ms)",
                                        cfg.arrivalCentsTolerance, cfg.arrivalSustainMs).toStdString();
    if (k == "spectral_flux_peak")
        return juce::String::formatted ("Spectral Flux Peak (%.0f%%)",
                                        cfg.fluxDtPeakFraction * 100.0).toStdString();
    if (k == "perceptual_attack_time")
        return juce::String::formatted ("Perceptual Attack Time (%g dB)",
                                        static_cast<double> (cfg.rmsPeakFloorDb)).toStdString();
    if (k == "early_peak_threshold")
        return juce::String::formatted ("Early Peak Threshold (%g dB, %d ms)",
                                        static_cast<double> (cfg.earlyPeakDbBelow),
                                        cfg.earlyPeakWindowMs).toStdString();
    return k.empty() ? std::string (schemas::kDefaultSustainOnsetDetector) : k;
}

std::string formatLegatoDetector (const schemas::LegatoOnsetConfig& cfg,
                                  const std::string& overrideKind)
{
    const std::string k = overrideKind.empty() ? cfg.kind : overrideKind;
    if (k == "pitch_arrival")
        return juce::String::formatted ("Pitch Arrival (+/-%g c, %d ms)",
                                        cfg.arrivalCentsTolerance, cfg.arrivalSustainMs).toStdString();
    if (k == "pitch_departure")
        return juce::String::formatted ("Pitch Departure (+/-%g c)",
                                        cfg.departureCentsTolerance).toStdString();
    if (k == "pitch_midpoint_crossing")
        return "Pitch Midpoint Crossing";
    if (k == "pitch_slope_peak")
        return juce::String::formatted ("Pitch Slope Peak (%.0f%%)",
                                        cfg.slopeDtPeakFraction * 100.0).toStdString();
    if (k == "targeted_spectral_flux")
        return juce::String::formatted ("Targeted Spectral Flux (%d harm., %.0f%%)",
                                        cfg.numHarmonics,
                                        cfg.fluxDtPeakFraction * 100.0).toStdString();
    if (k == "harmonic_energy_balance")
        return juce::String::formatted ("Harmonic Energy Balance (%d harm., %.0f%%)",
                                        cfg.numHarmonics,
                                        static_cast<double> (cfg.balanceThreshold) * 100.0).toStdString();
    return k.empty() ? std::string (schemas::kDefaultLegatoOnsetDetector) : k;
}

using ReadCellFeatures = CellMetricsRead;

std::optional<ReadCellFeatures> loadCellFeatures (const juce::File& file)
{
    return readCellFeatures (file);
}

std::optional<double> pickMetric (const schemas::Articulation& art,
                                  bool isLegatoAttack,
                                  const ReadCellFeatures& f,
                                  const HtmlReportOptions& opts)
{
    if (isSilentCell (f))
        return std::nullopt;

    if (isLegatoAttack)
        return pickLegatoAttackMetric (art, f, opts.sustainDetectorOverride);

    return pickPrimaryMetric (art, f,
                              opts.shortDetectorOverride,
                              opts.legatoDetectorOverride,
                              opts.sustainDetectorOverride);
}

void finalizeRow (ArticulationReportRow&              row,
                  const std::vector<VelocityZoneBound>& zoneBounds = {})
{
    std::vector<ArticulationSample> samples;
    samples.reserve (row.observations.size());
    double manualSum = 0.0;
    for (const auto& obs : row.observations)
    {
        ArticulationSample s;
        s.velocity                  = obs.velocity;
        s.ms                        = obs.ms;
        s.midiNote                  = obs.note;
        s.startMidiNote             = obs.startNote;
        s.cc1                       = obs.cc1;
        s.cc11                      = obs.cc11;
        s.postAttackPitchConfidence = obs.pitchConfidence;
        s.timeToSilenceMs           = obs.timeToSilenceMs;
        s.repetition                = obs.repetition;
        s.cellId                    = obs.cellId;
        s.detectorMs                = obs.detectorMs;
        if (obs.startNote.has_value())
            s.legatoInterval = obs.note - *obs.startNote;
        samples.push_back (s);

        if (obs.manualAnchorMs.has_value())
        {
            manualSum += *obs.manualAnchorMs;
            ++row.manualAnchorCount;
        }
    }
    if (row.manualAnchorCount > 0)
        row.manualAnchorMeanMs = manualSum / static_cast<double> (row.manualAnchorCount);

    row.samples        = std::move (samples);
    row.aggregate      = aggregateArticulationSamples (row.samples, 10.0, zoneBounds);
    row.recommendation = computeRecommendation (
        row.aggregate,
        Thresholds {},
        row.isLegatoAttack ? schemas::ArticulationType::Sustain : row.type,
        ! row.activeDetectorId.empty() ? row.activeDetectorId : row.detectorLabel);

    // Mark observations flagged as outliers by stratified aggregation.
    using CellGroupKey = std::tuple<int, int, int, int, int>;
    auto groupKeyOf = [] (const CellObservation& o) -> CellGroupKey
    {
        return { o.note, o.startNote.value_or (-1), o.velocity,
                 o.cc1.value_or (-1), o.cc11.value_or (-1) };
    };

    if (! row.aggregate.outlierCellIds.empty())
    {
        std::set<std::string> outIds (row.aggregate.outlierCellIds.begin(),
                                      row.aggregate.outlierCellIds.end());
        std::set<CellGroupKey> outGroups;
        for (const auto& obs : row.observations)
            if (outIds.count (obs.cellId) > 0)
                outGroups.insert (groupKeyOf (obs));
        for (auto& obs : row.observations)
        {
            if (outIds.count (obs.cellId) > 0
                || (row.aggregate.repetitionsDeduplicated && outGroups.count (groupKeyOf (obs)) > 0))
                obs.isOutlier = true;
        }
    }
    else
    {
        std::vector<double> remainingOutliers = row.aggregate.overallOutlierValues;
        for (auto& obs : row.observations)
        {
            auto it = std::find_if (remainingOutliers.begin(), remainingOutliers.end(),
                                    [&] (double v) { return std::abs (v - obs.ms) < 1e-6; });
            if (it != remainingOutliers.end())
            {
                obs.isOutlier = true;
                remainingOutliers.erase (it);
            }
        }
    }

    std::vector<double> inlierValues;
    inlierValues.reserve (row.observations.size());
    if (row.aggregate.repetitionsDeduplicated)
    {
        std::set<CellGroupKey> seenGroups;
        for (const auto& obs : row.observations)
        {
            if (obs.isOutlier)
                continue;
            if (seenGroups.insert (groupKeyOf (obs)).second)
                inlierValues.push_back (obs.ms);
        }
    }
    else
    {
        for (const auto& obs : row.observations)
            if (! obs.isOutlier)
                inlierValues.push_back (obs.ms);
    }
    row.stats = computeBasicStats (inlierValues.empty()
                                       ? std::vector<double> {}
                                       : inlierValues);

    // Compute within-cell round-robin jitter (same note/startNote/vel/cc1/cc11).
    std::map<CellGroupKey, std::vector<double>> rrGroups;
    for (const auto& obs : row.observations)
    {
        if (obs.isOutlier)
            continue;
        const CellGroupKey key {
            obs.note,
            obs.startNote.value_or (-1),
            obs.velocity,
            obs.cc1.value_or (-1),
            obs.cc11.value_or (-1)
        };
        rrGroups[key].push_back (obs.ms);
    }
    std::vector<double> groupIqrs;
    std::vector<double> groupSds;
    for (const auto& [k, vals] : rrGroups)
    {
        if (vals.size() < 2)
            continue;
        const auto st = computeBasicStats (vals);
        groupIqrs.push_back (st.iqr());
        groupSds.push_back (st.sd);
    }
    if (! groupIqrs.empty())
    {
        row.rrGroupCount  = static_cast<int> (groupIqrs.size());
        row.rrMedianIqrMs = computeBasicStats (groupIqrs).median;
        row.rrMedianSdMs  = computeBasicStats (groupSds).median;
    }
}

struct OverviewVelLayer
{
    std::string label;
    BasicStats  stats;
    int         outliers   { 0 };
    int         recDelayMs { 0 };
};

/** Format a velocity label as `v<min>–<max>` when @a zones contains a
 *  multi-velocity band covering @a vel, otherwise `v<vel>`.
 *  When @a disambiguateWithSampled is true (e.g. multiple sampled velocities
 *  share the same zone), formats as `v<min>–<max>@<vel>`. */
std::string formatVelocityLabel (
    int                                           vel,
    const std::vector<measure::VelocityZoneBand>* zones,
    bool                                          disambiguateWithSampled = false)
{
    if (zones != nullptr && zones->size() >= 2)
    {
        for (const auto& z : *zones)
        {
            if (vel >= z.minVelocity && vel <= z.maxVelocity && z.maxVelocity > z.minVelocity)
            {
                std::string lbl = "v" + std::to_string (z.minVelocity)
                                  + "\xe2\x80\x93" + std::to_string (z.maxVelocity);
                if (disambiguateWithSampled)
                    lbl += "@" + std::to_string (vel);
                return lbl;
            }
        }
    }
    return "v" + std::to_string (vel);
}

/** Build an explanatory hover tooltip for a sampled velocity label. */
std::string formatVelocityTooltip (
    int                                           vel,
    const std::vector<measure::VelocityZoneBand>* zones,
    bool                                          multiInZone)
{
    if (zones != nullptr && zones->size() >= 2)
    {
        for (const auto& z : *zones)
        {
            if (vel >= z.minVelocity && vel <= z.maxVelocity && z.maxVelocity > z.minVelocity)
            {
                std::string tip = "Measured at MIDI velocity " + std::to_string (vel)
                                  + " inside detected velocity zone v"
                                  + std::to_string (z.minVelocity) + "-"
                                  + std::to_string (z.maxVelocity);
                if (multiInZone)
                    tip += " (multiple velocities were sampled in this zone)";
                tip += ".";
                return tip;
            }
        }
    }
    return "Measured at MIDI velocity " + std::to_string (vel) + ".";
}

/** Collect per-velocity-layer stats for any Legato Transition or velocity-tiered
 *  articulation row (2+ layers), labeling each layer as e.g. `v1–64` when
 *  detected velocity-zone bounds are available. */
std::vector<OverviewVelLayer> collectLegatoVelocityLayers (
    const ArticulationReportRow&                  r,
    const std::vector<measure::VelocityZoneBand>* zones)
{
    std::vector<OverviewVelLayer> layers;
    if (r.stats.n <= 0)
        return layers;

    // Gate velocity sub-rows on full-scale velocityTiered (matching Short,
    // Sustain, Legato Attack, and CC1).  Allow a narrow fallback for tiny
    // single-sample-per-velocity runs (where velocityTiered could not evaluate
    // because n < 2 per bucket) only when >= 2 probed zones exist and their
    // observed medians actually diverge (> 15 ms).
    int eligibleVelBuckets = 0;
    for (const auto& b : r.aggregate.perVelocity)
        if (b.n >= 2)
            ++eligibleVelBuckets;
    const bool isLegatoTransition = (r.type == schemas::ArticulationType::Legato && ! r.isLegatoAttack);
    const bool allowSmallNProbeFallback =
        ! r.recommendation.velocityTiered
        && isLegatoTransition
        && eligibleVelBuckets < 2
        && zones != nullptr && zones->size() >= 2;

    if (! r.recommendation.velocityTiered && ! allowSmallNProbeFallback)
        return layers;

    if (zones != nullptr && zones->size() >= 2)
    {
        for (const auto& z : *zones)
        {
            std::vector<double> vals;
            int outCnt = 0;
            for (const auto& obs : r.observations)
            {
                if (obs.velocity < z.minVelocity || obs.velocity > z.maxVelocity)
                    continue;
                if (obs.isOutlier)
                    ++outCnt;
                else
                    vals.push_back (obs.ms);
            }
            if (vals.empty())
                continue;
            const auto st = computeBasicStats (vals);
            std::string rangeStr = std::to_string (z.minVelocity);
            if (z.maxVelocity != z.minVelocity)
                rangeStr += "\xe2\x80\x93" + std::to_string (z.maxVelocity);
            std::string lbl = "v" + rangeStr;
            layers.push_back ({ std::move (lbl), st, outCnt,
                                -static_cast<int> (std::lround (st.median)) });
        }
    }

    if (allowSmallNProbeFallback)
    {
        if (layers.size() < 2)
            return {};
        double minMed = layers.front().stats.median;
        double maxMed = minMed;
        for (const auto& lv : layers)
        {
            minMed = std::min (minMed, lv.stats.median);
            maxMed = std::max (maxMed, lv.stats.median);
        }
        if ((maxMed - minMed) <= 15.0)
            return {};
        return layers;
    }

    if (layers.size() < 2 && r.aggregate.perVelocity.size() >= 2)
    {
        layers.clear();
        for (const auto& b : r.aggregate.perVelocity)
        {
            std::vector<double> vals;
            int outCnt = 0;
            for (const auto& obs : r.observations)
            {
                if (obs.velocity != b.velocity)
                    continue;
                if (obs.isOutlier)
                    ++outCnt;
                else
                    vals.push_back (obs.ms);
            }
            if (vals.empty())
                continue;
            const auto st = computeBasicStats (vals);
            layers.push_back ({ "v" + std::to_string (b.velocity), st, outCnt,
                                -static_cast<int> (std::lround (st.median)) });
        }
    }

    if (layers.size() < 2)
        layers.clear();
    return layers;
}

juce::String renderVelocityLinesHtml (const std::vector<OverviewVelLayer>& layers)
{
    if (layers.empty())
        return {};
    juce::String out;
    out << "<span class=\"sub vel-inline\">";
    for (const auto& lv : layers)
        out << "<span class=\"vel-line\">" << escapeHtmlStd (lv.label) << ": "
            << escapeHtml (fmtDelay (lv.recDelayMs)) << "</span>";
    out << "</span>";
    return out;
}

/** Format a CC1 label as `CC1 <min>–<max>` when @a czProf contains a
 *  multi-value band covering @a cc1, otherwise `CC1=<cc1>`. */
std::string formatCc1Label (int                            cc1,
                            const measure::Cc1ZoneProfile* czProf)
{
    if (czProf != nullptr && czProf->zones.size() >= 2)
    {
        for (const auto& z : czProf->zones)
        {
            if (cc1 >= z.minCc1 && cc1 <= z.maxCc1 && z.maxCc1 > z.minCc1)
                return "CC1 " + std::to_string (z.minCc1) + "\xe2\x80\x93" + std::to_string (z.maxCc1);
        }
    }
    return "CC1=" + std::to_string (cc1);
}

std::vector<OverviewVelLayer> collectCc1Layers (const ArticulationReportRow& r,
                                                const measure::Cc1ZoneProfile* czProf = nullptr)
{
    std::map<int, std::vector<double>> valsByCc1;
    std::map<int, int>                 outByCc1;
    for (const auto& obs : r.observations)
    {
        if (! obs.cc1.has_value() || *obs.cc1 < 0)
            continue;
        if (obs.isOutlier)
            ++outByCc1[*obs.cc1];
        else
            valsByCc1[*obs.cc1].push_back (obs.ms);
    }

    std::vector<OverviewVelLayer> layers;
    if (czProf != nullptr && czProf->zones.size() >= 2)
    {
        for (const auto& z : czProf->zones)
        {
            std::vector<double> vals;
            int outCnt = 0;
            std::set<int> zoneCc1s;
            for (const auto& obs : r.observations)
            {
                if (! obs.cc1.has_value() || *obs.cc1 < z.minCc1 || *obs.cc1 > z.maxCc1)
                    continue;
                zoneCc1s.insert (*obs.cc1);
                if (obs.isOutlier)
                    ++outCnt;
                else
                    vals.push_back (obs.ms);
            }
            if (vals.empty())
                continue;
            const auto st = computeBasicStats (vals);
            std::string rangeStr = std::to_string (z.minCc1);
            if (z.maxCc1 != z.minCc1)
                rangeStr += "\xe2\x80\x93" + std::to_string (z.maxCc1);
            std::string lbl = "CC1 " + rangeStr;
            layers.push_back ({ std::move (lbl), st, outCnt,
                                -static_cast<int> (std::lround (st.median)) });
        }
    }

    if (layers.size() < 2)
    {
        layers.clear();
        for (const auto& [ccVal, vals] : valsByCc1)
        {
            if (vals.empty())
                continue;
            const auto st = computeBasicStats (vals);
            layers.push_back ({ "CC1=" + std::to_string (ccVal), st, outByCc1[ccVal],
                                -static_cast<int> (std::lround (st.median)) });
        }
    }
    if (layers.size() < 2)
        layers.clear();
    return layers;
}

juce::String renderCc1LinesHtml (const ArticulationReportRow& r,
                                 const measure::Cc1ZoneProfile* czProf = nullptr)
{
    return renderVelocityLinesHtml (collectCc1Layers (r, czProf));
}

juce::String renderVelocityZoneStepSvg (const measure::VelocityZoneProfile& prof);

juce::String renderCc1ZoneStepSvg (const measure::Cc1ZoneProfile& prof)
{
    measure::VelocityZoneProfile vp;
    vp.articulationKey  = prof.articulationKey;
    vp.articulationName = prof.articulationName;
    vp.probeNote        = prof.probeNote;
    vp.startNote        = prof.startNote;
    for (const auto& p : prof.points)
        vp.points.push_back ({ p.cc1, p.delayMs, p.valid });
    for (const auto& z : prof.zones)
        vp.zones.push_back ({ z.minCc1, z.maxCc1, z.medianDelayMs, z.sampleCount });
    auto svg = renderVelocityZoneStepSvg (vp);
    return svg.replace ("MIDI Velocity", "MIDI CC1")
              .replace ("v0", "CC1=0")
              .replace (">v", ">CC1=");
}

/** Render an inline SVG forest / range plot comparing all articulation rows. */
template <typename FindVzFn>
juce::String renderOverviewForestSvg (const std::vector<ArticulationReportRow>& rows,
                                      FindVzFn&& findVz)
{
    if (rows.empty())
        return {};

    struct PlotRow
    {
        bool               isSub       { false };
        std::size_t        parentIndex { 0 };
        juce::String       label;
        BasicStats         stats;
        std::optional<int> chosenDelayMs;
        int                headlineDelayMs { 0 };
    };

    std::vector<PlotRow> plotRows;
    plotRows.reserve (rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto& r = rows[i];
        juce::String label = juce::String::fromUTF8 (r.name.c_str());
        if (r.type == schemas::ArticulationType::Legato)
            label += r.isLegatoAttack ? " (Attack)" : " (Trans.)";
        if (label.length() > 30)
            label = label.substring (0, 29) + juce::String::fromUTF8 ("\xe2\x80\xa6");

        plotRows.push_back ({ false, i, label, r.stats, r.chosenDelayMs,
                              r.chosenDelayMs.value_or (r.recommendation.recommendedTrackDelayMs) });

        const auto layers = collectLegatoVelocityLayers (r, findVz (r));
        for (const auto& lv : layers)
        {
            const juce::String subLabel = juce::String::fromUTF8 ("\xe2\x86\xb3 ")
                                        + juce::String::fromUTF8 (lv.label.c_str());
            plotRows.push_back ({ true, i, subLabel, lv.stats, std::nullopt, lv.recDelayMs });
        }
    }

    double maxMs = 50.0;
    for (const auto& pr : plotRows)
    {
        if (pr.stats.n <= 0)
            continue;
        maxMs = std::max (maxMs, pr.stats.p90);
        if (pr.chosenDelayMs.has_value())
            maxMs = std::max (maxMs, static_cast<double> (std::abs (*pr.chosenDelayMs)));
    }
    // Round axis ceiling up to a clean multiple of 25 or 50 ms.
    const double step = (maxMs <= 150.0) ? 25.0 : 50.0;
    const double axisMax = std::ceil ((maxMs * 1.08) / step) * step;

    const int leftPad  = 220;
    const int rightPad = 90;
    const int topPad   = 26;
    const int rowH     = 28;
    const int subRowH  = 22;
    const int botPad   = 32;
    const int width    = 860;
    const int plotW    = width - leftPad - rightPad;

    int totalRowsH = 0;
    for (const auto& pr : plotRows)
        totalRowsH += pr.isSub ? subRowH : rowH;
    const int height = topPad + totalRowsH + botPad;

    auto xFor = [&] (double ms)
    {
        const double clamped = juce::jlimit (0.0, axisMax, ms);
        return static_cast<double> (leftPad) + (clamped / axisMax) * static_cast<double> (plotW);
    };

    juce::String svg;
    svg << "<svg class=\"chart-svg\" viewBox=\"0 0 " << width << " " << height
        << "\" width=\"100%\" role=\"img\" aria-label=\"Articulation delay comparison\">\n";

    // Vertical gridlines + tick labels
    for (double tick = 0.0; tick <= axisMax + 0.01; tick += step)
    {
        const double x = xFor (tick);
        svg << "  <line x1=\"" << fmt1 (x) << "\" y1=\"" << topPad
            << "\" x2=\"" << fmt1 (x) << "\" y2=\"" << (height - botPad)
            << "\" class=\"grid-line\"/>\n";
        svg << "  <text x=\"" << fmt1 (x) << "\" y=\"" << (height - botPad + 16)
            << "\" text-anchor=\"middle\" class=\"axis-text\">-"
            << static_cast<int> (std::round (tick)) << " ms</text>\n";
    }

    // Rows
    bool hasAnyChosen = false;
    int cursorY = topPad;
    for (const auto& pr : plotRows)
    {
        const int    h = pr.isSub ? subRowH : rowH;
        const double y = static_cast<double> (cursorY) + 0.5 * static_cast<double> (h);

        if (pr.parentIndex % 2 == 1)
        {
            svg << "  <rect x=\"0\" y=\"" << cursorY
                << "\" width=\"" << width << "\" height=\"" << h
                << "\" class=\"row-stripe\"/>\n";
        }

        svg << "  <text x=\"" << (leftPad - 10) << "\" y=\"" << fmt1 (y + (pr.isSub ? 3.5 : 4.0))
            << "\" text-anchor=\"end\" class=\"" << (pr.isSub ? "row-label-sub" : "row-label") << "\">"
            << escapeHtml (pr.label) << "</text>\n";

        if (pr.stats.n > 0)
        {
            const double xP10 = xFor (pr.stats.p10);
            const double xP90 = xFor (pr.stats.p90);
            const double xQ1  = xFor (pr.stats.q1);
            const double xQ3  = xFor (pr.stats.q3);
            const double xMed = xFor (pr.stats.median);

            // p10..p90 whisker
            svg << "  <line x1=\"" << fmt1 (xP10) << "\" y1=\"" << fmt1 (y)
                << "\" x2=\"" << fmt1 (xP90) << "\" y2=\"" << fmt1 (y)
                << "\" class=\"whisker\"/>\n";
            // IQR box
            const double boxW = std::max (2.0, xQ3 - xQ1);
            const double boxH = pr.isSub ? 9.0 : 12.0;
            svg << "  <rect x=\"" << fmt1 (xQ1) << "\" y=\"" << fmt1 (y - 0.5 * boxH)
                << "\" width=\"" << fmt1 (boxW) << "\" height=\"" << fmt1 (boxH)
                << "\" rx=\"2\" class=\"" << (pr.isSub ? "iqr-box-sub" : "iqr-box") << "\"/>\n";
            // Median dot
            svg << "  <circle cx=\"" << fmt1 (xMed) << "\" cy=\"" << fmt1 (y)
                << "\" r=\"" << (pr.isSub ? "3.2" : "4") << "\" class=\"median-dot\"/>\n";

            // Chosen delay diamond (if set)
            if (pr.chosenDelayMs.has_value())
            {
                hasAnyChosen = true;
                const double xCh = xFor (static_cast<double> (std::abs (*pr.chosenDelayMs)));
                svg << "  <polygon points=\""
                    << fmt1 (xCh) << "," << fmt1 (y - 6.0) << " "
                    << fmt1 (xCh + 5.5) << "," << fmt1 (y) << " "
                    << fmt1 (xCh) << "," << fmt1 (y + 6.0) << " "
                    << fmt1 (xCh - 5.5) << "," << fmt1 (y)
                    << "\" class=\"chosen-diamond\"/>\n";
            }

            svg << "  <text x=\"" << (width - rightPad + 10) << "\" y=\"" << fmt1 (y + (pr.isSub ? 3.5 : 4.0))
                << "\" class=\"" << (pr.isSub ? "val-label-sub" : "val-label") << "\">"
                << escapeHtml (fmtDelay (pr.headlineDelayMs)) << "</text>\n";
        }

        cursorY += h;
    }

    // Legend
    svg << "  <g transform=\"translate(" << leftPad << ", 14)\" class=\"legend\">\n"
        << "    <line x1=\"0\" y1=\"-3\" x2=\"18\" y2=\"-3\" class=\"whisker\"/>\n"
        << "    <text x=\"22\" y=\"0\" class=\"axis-text\">p10&#8211;p90</text>\n"
        << "    <rect x=\"84\" y=\"-8\" width=\"14\" height=\"10\" rx=\"2\" class=\"iqr-box\"/>\n"
        << "    <text x=\"102\" y=\"0\" class=\"axis-text\">IQR (p25&#8211;p75)</text>\n"
        << "    <circle cx=\"206\" cy=\"-3\" r=\"4\" class=\"median-dot\"/>\n"
        << "    <text x=\"214\" y=\"0\" class=\"axis-text\">Median</text>\n";
    if (hasAnyChosen)
    {
        svg << "    <polygon points=\"274,-8 279,-3 274,2 269,-3\" class=\"chosen-diamond\"/>\n"
            << "    <text x=\"284\" y=\"0\" class=\"axis-text\">Chosen</text>\n";
    }
    svg << "  </g>\n"
        << "</svg>\n";
    return svg;
}

/** Render a compact inline SVG line/range plot for a grouped breakdown (pitch or velocity). */
juce::String renderGroupedSvg (const std::vector<std::pair<juce::String, BasicStats>>& groups,
                               const juce::String& ariaLabel)
{
    if (groups.size() < 2)
        return {};

    double minY = groups.front().second.q1;
    double maxY = groups.front().second.q3;
    for (const auto& [lbl, st] : groups)
    {
        minY = std::min (minY, st.p10);
        maxY = std::max (maxY, st.p90);
    }
    const double pad = std::max (5.0, (maxY - minY) * 0.15);
    minY = std::max (0.0, std::floor ((minY - pad) / 5.0) * 5.0);
    maxY = std::ceil ((maxY + pad) / 5.0) * 5.0;
    if (maxY - minY < 10.0)
        maxY = minY + 10.0;

    const int width    = 560;
    const int height   = 175;
    const int leftPad  = 52;
    const int rightPad = 18;
    const int topPad   = 14;
    const int botPad   = 28;
    const int plotW    = width - leftPad - rightPad;
    const int plotH    = height - topPad - botPad;

    auto xFor = [&] (std::size_t idx)
    {
        return static_cast<double> (leftPad)
               + (static_cast<double> (idx) / static_cast<double> (groups.size() - 1))
                     * static_cast<double> (plotW);
    };
    auto yFor = [&] (double v)
    {
        const double norm = (v - minY) / (maxY - minY);
        return static_cast<double> (topPad + plotH) - norm * static_cast<double> (plotH);
    };

    juce::String svg;
    svg << "<svg class=\"mini-svg\" viewBox=\"0 0 " << width << " " << height
        << "\" width=\"100%\" role=\"img\" aria-label=\"" << escapeHtml (ariaLabel) << "\">\n";

    // Horizontal gridlines (3 levels: min, mid, max)
    for (int gi = 0; gi <= 2; ++gi)
    {
        const double v = minY + (maxY - minY) * (static_cast<double> (gi) / 2.0);
        const double y = yFor (v);
        svg << "  <line x1=\"" << leftPad << "\" y1=\"" << fmt1 (y)
            << "\" x2=\"" << (width - rightPad) << "\" y2=\"" << fmt1 (y)
            << "\" class=\"grid-line\"/>\n";
        svg << "  <text x=\"" << (leftPad - 6) << "\" y=\"" << fmt1 (y + 3.5)
            << "\" text-anchor=\"end\" class=\"axis-text\">"
            << static_cast<int> (std::round (v)) << " ms</text>\n";
    }

    // IQR error bars + median polyline
    juce::String polyPoints;
    const std::size_t labelStride = std::max<std::size_t> (1, groups.size() / 10);
    for (std::size_t i = 0; i < groups.size(); ++i)
    {
        const auto& [lbl, st] = groups[i];
        const double x    = xFor (i);
        const double yQ1  = yFor (st.q1);
        const double yQ3  = yFor (st.q3);
        const double yMed = yFor (st.median);

        svg << "  <line x1=\"" << fmt1 (x) << "\" y1=\"" << fmt1 (yQ1)
            << "\" x2=\"" << fmt1 (x) << "\" y2=\"" << fmt1 (yQ3)
            << "\" class=\"iqr-bar\"/>\n";

        if (i > 0)
            polyPoints << " ";
        polyPoints << fmt1 (x) << "," << fmt1 (yMed);

        if (i % labelStride == 0 || i + 1 == groups.size())
        {
            svg << "  <text x=\"" << fmt1 (x) << "\" y=\"" << (height - 8)
                << "\" text-anchor=\"middle\" class=\"axis-text\">"
                << escapeHtml (lbl) << "</text>\n";
        }
    }

    svg << "  <polyline fill=\"none\" points=\"" << polyPoints << "\" class=\"trend-line\"/>\n";
    for (std::size_t i = 0; i < groups.size(); ++i)
    {
        const double x    = xFor (i);
        const double yMed = yFor (groups[i].second.median);
        svg << "  <circle cx=\"" << fmt1 (x) << "\" cy=\"" << fmt1 (yMed)
            << "\" r=\"3.5\" class=\"median-dot\"/>\n";
    }

    svg << "</svg>\n";
    return svg;
}

/** Render an inline SVG velocity-zone step chart (Velocity 1..127 vs Delay ms). */
juce::String renderVelocityZoneStepSvg (const measure::VelocityZoneProfile& prof)
{
    std::vector<measure::VelocityZonePoint> validPts;
    validPts.reserve (prof.points.size());
    for (const auto& p : prof.points)
    {
        if (p.valid && std::isfinite (p.delayMs) && p.velocity >= 1 && p.velocity <= 127)
            validPts.push_back (p);
    }
    if (validPts.empty() && prof.zones.empty())
        return {};

    double minY = 1.0e9;
    double maxY = -1.0e9;
    for (const auto& p : validPts)
    {
        minY = std::min (minY, p.delayMs);
        maxY = std::max (maxY, p.delayMs);
    }
    for (const auto& z : prof.zones)
    {
        minY = std::min (minY, z.medianDelayMs);
        maxY = std::max (maxY, z.medianDelayMs);
    }

    const double pad = std::max (10.0, (maxY - minY) * 0.15);
    minY = std::max (0.0, std::floor ((minY - pad) / 10.0) * 10.0);
    maxY = std::ceil ((maxY + pad) / 10.0) * 10.0;
    if (maxY - minY < 20.0)
        maxY = minY + 20.0;

    const int width    = 560;
    const int height   = 205;
    const int leftPad  = 56;
    const int rightPad = 18;
    const int topPad   = 24;
    const int botPad   = 30;
    const int plotW    = width - leftPad - rightPad;
    const int plotH    = height - topPad - botPad;

    auto xForVel = [&] (double vel)
    {
        const double clamped = juce::jlimit (1.0, 127.0, vel);
        return static_cast<double> (leftPad)
               + ((clamped - 1.0) / 126.0) * static_cast<double> (plotW);
    };
    auto yForMs = [&] (double ms)
    {
        const double norm = (ms - minY) / (maxY - minY);
        return static_cast<double> (topPad + plotH) - norm * static_cast<double> (plotH);
    };

    juce::String svg;
    svg << "<svg class=\"mini-svg velocity-zone-svg\" viewBox=\"0 0 " << width << " " << height
        << "\" width=\"100%\" role=\"img\" aria-label=\"Velocity-zone delay step chart\">\n";

    // Shaded zone bands
    for (std::size_t i = 0; i < prof.zones.size(); ++i)
    {
        const auto& z = prof.zones[i];
        const double v0 = (i == 0) ? 1.0 : (static_cast<double> (z.minVelocity) - 0.5);
        const double v1 = (i + 1 == prof.zones.size()) ? 127.0 : (static_cast<double> (z.maxVelocity) + 0.5);
        const double x0 = xForVel (v0);
        const double x1 = xForVel (v1);
        const double w  = std::max (1.0, x1 - x0);
        svg << "  <rect x=\"" << fmt1 (x0) << "\" y=\"" << topPad
            << "\" width=\"" << fmt1 (w) << "\" height=\"" << plotH
            << "\" class=\"" << ((i % 2 == 0) ? "vz-band" : "vz-band-alt") << "\"/>\n";
    }

    // Horizontal gridlines (3 levels: min, mid, max)
    for (int gi = 0; gi <= 2; ++gi)
    {
        const double v = minY + (maxY - minY) * (static_cast<double> (gi) / 2.0);
        const double y = yForMs (v);
        svg << "  <line x1=\"" << leftPad << "\" y1=\"" << fmt1 (y)
            << "\" x2=\"" << (width - rightPad) << "\" y2=\"" << fmt1 (y)
            << "\" class=\"grid-line\"/>\n";
        svg << "  <text x=\"" << (leftPad - 6) << "\" y=\"" << fmt1 (y + 3.5)
            << "\" text-anchor=\"end\" class=\"axis-text\">"
            << static_cast<int> (std::round (v)) << " ms</text>\n";
    }

    // X-axis velocity ticks
    for (const int tick : { 1, 32, 64, 96, 127 })
    {
        const double x = xForVel (static_cast<double> (tick));
        svg << "  <text x=\"" << fmt1 (x) << "\" y=\"" << (height - 8)
            << "\" text-anchor=\"middle\" class=\"axis-text\">v" << tick << "</text>\n";
    }

    // Vertical dashed boundary lines + transition velocity labels
    for (std::size_t i = 0; i + 1 < prof.zones.size(); ++i)
    {
        const auto& z = prof.zones[i];
        const double x = xForVel (static_cast<double> (z.maxVelocity) + 0.5);
        svg << "  <line x1=\"" << fmt1 (x) << "\" y1=\"" << topPad
            << "\" x2=\"" << fmt1 (x) << "\" y2=\"" << (topPad + plotH)
            << "\" class=\"vz-boundary\"/>\n";
        svg << "  <text x=\"" << fmt1 (x) << "\" y=\"" << (topPad - 6)
            << "\" text-anchor=\"middle\" class=\"vz-boundary-label\">v"
            << z.maxVelocity << "</text>\n";
    }

    // Stepped zone median polyline
    if (! prof.zones.empty())
    {
        juce::String stepPoints;
        for (std::size_t i = 0; i < prof.zones.size(); ++i)
        {
            const auto& z = prof.zones[i];
            const double v0 = (i == 0) ? 1.0 : (static_cast<double> (z.minVelocity) - 0.5);
            const double v1 = (i + 1 == prof.zones.size()) ? 127.0 : (static_cast<double> (z.maxVelocity) + 0.5);
            const double x0 = xForVel (v0);
            const double x1 = xForVel (v1);
            const double y  = yForMs (z.medianDelayMs);
            if (i > 0)
                stepPoints << " ";
            stepPoints << fmt1 (x0) << "," << fmt1 (y) << " " << fmt1 (x1) << "," << fmt1 (y);
        }
        svg << "  <polyline fill=\"none\" points=\"" << stepPoints << "\" class=\"vz-step-line\"/>\n";
    }

    // Individual probed points
    for (const auto& p : validPts)
    {
        const double x = xForVel (static_cast<double> (p.velocity));
        const double y = yForMs (p.delayMs);
        svg << "  <circle cx=\"" << fmt1 (x) << "\" cy=\"" << fmt1 (y)
            << "\" r=\"3.5\" class=\"vz-point\"><title>v" << p.velocity
            << ": " << fmt1 (p.delayMs) << " ms</title></circle>\n";
    }

    svg << "</svg>\n";
    return svg;
}

juce::String consistencyBadge (double iqrMs, bool velocityTiered = false, double withinVelocityIqrMs = 0.0)
{
    if (velocityTiered)
    {
        return "<span class=\"badge badge-type\">Velocity-tiered</span>"
               "<span class=\"sub\">within-vel IQR: " + fmt1 (withinVelocityIqrMs) + " ms</span>";
    }
    if (iqrMs <= 15.0)
        return "<span class=\"badge badge-tight\">Tight</span>";
    if (iqrMs <= 35.0)
        return "<span class=\"badge badge-mod\">Moderate</span>";
    return "<span class=\"badge badge-wide\">Wide</span>";
}

juce::String renderCss()
{
    return R"CSS(
:root {
  --bg: #12151c;
  --surface: #1b202b;
  --surface-alt: #212736;
  --border: #2c3446;
  --text: #e6ebf5;
  --text-dim: #9aa5ba;
  --accent: #5aa9ff;
  --accent-soft: rgba(90, 169, 255, 0.28);
  --gold: #f5b942;
  --ok: #38c172;
  --warn: #f0ad4e;
  --bad: #e85d5d;
}
* { box-sizing: border-box; }
body {
  margin: 0;
  padding: 28px 24px 64px;
  font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
  background: var(--bg);
  color: var(--text);
  line-height: 1.5;
  font-size: 14px;
}
.container { max-width: 1320px; margin: 0 auto; }
h1 { margin: 0 0 6px; font-size: 26px; font-weight: 700; letter-spacing: -0.01em; }
h2 { margin: 28px 0 12px; font-size: 18px; font-weight: 600; border-bottom: 1px solid var(--border); padding-bottom: 6px; }
h3 { margin: 16px 0 8px; font-size: 14px; font-weight: 600; color: var(--accent); }
.subtitle { color: var(--text-dim); margin: 0 0 18px; }
.meta-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(170px, 1fr));
  gap: 10px;
  margin-bottom: 22px;
}
.meta-card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 8px;
  padding: 10px 14px;
}
.meta-card .k { font-size: 11px; text-transform: uppercase; letter-spacing: 0.05em; color: var(--text-dim); }
.meta-card .v { font-size: 15px; font-weight: 600; margin-top: 2px; font-variant-numeric: tabular-nums; }
.panel {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 8px;
  padding: 14px 16px;
  margin-bottom: 16px;
  overflow-x: auto;
}
table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }
th, td { padding: 8px 8px; text-align: left; border-bottom: 1px solid var(--border); }
th[title] { cursor: help; text-decoration: underline dotted var(--text-dim); text-underline-offset: 3px; }
th { font-size: 11px; text-transform: uppercase; letter-spacing: 0.04em; color: var(--text-dim); white-space: nowrap; }
td.num, th.num { text-align: right; white-space: nowrap; }
tr:last-child td { border-bottom: none; }
tbody tr:hover { background: var(--surface-alt); }
a { color: var(--accent); text-decoration: none; }
a:hover { text-decoration: underline; }
.sub { display: block; font-size: 11px; color: var(--text-dim); font-weight: 400; }
.delay-val { font-weight: 700; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; }
.delay-chosen { color: var(--gold); font-weight: 700; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; }
.badge {
  display: inline-block;
  padding: 2px 7px;
  border-radius: 999px;
  font-size: 11px;
  font-weight: 600;
  white-space: nowrap;
}
.badge-tight { background: rgba(56, 193, 114, 0.18); color: #6ee7a0; }
.badge-mod   { background: rgba(240, 173, 78, 0.20); color: #f6c978; }
.badge-wide  { background: rgba(232, 93, 93, 0.20);  color: #f48b8b; }
.badge-type  { background: rgba(90, 169, 255, 0.16); color: #8ec5ff; }
.badge-out   { background: rgba(232, 93, 93, 0.16);  color: #f48b8b; margin-left: 4px; }
.badge-zone  { background: rgba(90, 169, 255, 0.18); color: var(--accent); margin-left: 4px; }
.pooled-ref  { font-size: 12px; color: var(--text-dim); font-weight: 400; margin-left: 4px; }
tr.zone-distinct { background: rgba(240, 173, 78, 0.12); }
.zone-card   { margin: 10px 0 12px; padding: 10px 12px; background: var(--surface-alt); border: 1px solid var(--border); border-radius: 6px; }
.zone-card h3 { margin: 0 0 8px; }
details.drilldown {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 8px;
  margin-bottom: 10px;
}
details.drilldown > summary {
  cursor: pointer;
  padding: 12px 16px;
  font-weight: 600;
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 10px;
  list-style: none;
}
details.drilldown > summary::-webkit-details-marker { display: none; }
details.drilldown > summary::before {
  content: "\25B6";
  font-size: 10px;
  color: var(--text-dim);
  transition: transform 0.15s ease;
}
details.drilldown[open] > summary::before { transform: rotate(90deg); }
.drill-body { padding: 0 16px 16px; border-top: 1px solid var(--border); }
.summary-spacer { margin-left: auto; color: var(--text-dim); font-weight: 400; font-size: 12px; }
.stats-strip {
  display: flex;
  flex-wrap: wrap;
  gap: 14px;
  padding: 10px 0;
  font-size: 12px;
  color: var(--text-dim);
}
.stats-strip strong { color: var(--text); }
.drill-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(380px, 1fr));
  gap: 16px;
  margin-top: 8px;
}
.drill-grid > div { min-width: 0; overflow-x: auto; }
.drill-grid > div.drill-full { grid-column: 1 / -1; }
.drill-grid td:first-child { overflow-wrap: anywhere; }
.drill-grid > div.drill-full td:first-child { overflow-wrap: normal; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 12px; }
.warn-list { margin: 8px 0; padding-left: 18px; color: var(--warn); font-size: 12px; }
.group-card {
  background: var(--surface-alt);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 10px 14px;
  margin-bottom: 8px;
}
/* Cheatsheet & Action Buttons */
.section-header {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  margin: 28px 0 12px;
  border-bottom: 1px solid var(--border);
  padding-bottom: 6px;
}
.section-header h2 { margin: 0; border-bottom: none; padding-bottom: 0; }
.cheatsheet-actions { display: flex; flex-wrap: wrap; gap: 8px; }
.btn {
  appearance: none;
  background: var(--surface-alt);
  color: var(--text);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 5px 11px;
  font-size: 12px;
  font-weight: 600;
  cursor: pointer;
  transition: background 0.12s ease, border-color 0.12s ease;
}
.btn:hover { background: var(--border); border-color: var(--accent); }
.cheatsheet-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
  gap: 10px;
}
.cheat-card {
  background: var(--surface-alt);
  border: 1px solid var(--border);
  border-radius: 8px;
  padding: 10px 12px;
  display: flex;
  flex-direction: column;
  gap: 6px;
}
.cheat-head {
  display: flex;
  align-items: baseline;
  flex-wrap: wrap;
  gap: 8px;
}
.delay-pill {
  display: inline-block;
  padding: 3px 9px;
  border-radius: 6px;
  background: rgba(90, 169, 255, 0.18);
  color: var(--accent);
  font-weight: 700;
  font-size: 15px;
  font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
}
.cheat-range { font-size: 11px; color: var(--text-dim); }
.cheat-members { font-size: 12px; color: var(--text); line-height: 1.45; }
/* Filter & Velocity Pill Bars */
.filter-bar, .vel-filter-bar {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 8px;
  margin-bottom: 10px;
}
.vel-filter-bar {
  margin: 8px 0 4px;
  padding: 8px 10px;
  background: var(--surface-alt);
  border: 1px solid var(--border);
  border-radius: 6px;
}
.vel-filter-label { font-size: 12px; color: var(--text-dim); font-weight: 600; margin-right: 2px; }
.vel-filter-sep { width: 1px; height: 18px; background: var(--border); margin: 0 6px; }
table.probe-table th { white-space: normal; line-height: 1.25; }
.search-input {
  background: var(--surface);
  color: var(--text);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 6px 10px;
  font-size: 13px;
  min-width: 210px;
  flex: 1 1 210px;
  max-width: 320px;
}
.search-input:focus { outline: none; border-color: var(--accent); }
.pill-group { display: flex; flex-wrap: wrap; gap: 6px; }
.pill {
  appearance: none;
  background: var(--surface);
  color: var(--text-dim);
  border: 1px solid var(--border);
  border-radius: 999px;
  padding: 4px 11px;
  font-size: 12px;
  font-weight: 600;
  cursor: pointer;
}
.pill:hover { color: var(--text); border-color: var(--accent); }
.pill.active {
  background: rgba(90, 169, 255, 0.22);
  color: #8ec5ff;
  border-color: var(--accent);
}
.filter-count { margin-left: auto; font-size: 12px; color: var(--text-dim); font-variant-numeric: tabular-nums; }
.vel-inline { color: var(--accent); font-family: ui-monospace, SFMono-Regular, Menlo, monospace; white-space: normal; line-height: 1.4; }
.vel-line { display: block; white-space: nowrap; }
td.num .vel-inline { margin-left: auto; }
tr.overview-subrow td {
  background: rgba(255, 255, 255, 0.015);
  padding-top: 6px;
  padding-bottom: 6px;
  font-size: 12.5px;
  color: var(--text-dim);
  border-top: 1px dashed rgba(255, 255, 255, 0.06);
}
tr.overview-subrow td.vel-tier-cell {
  padding-left: 24px;
  font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
  color: var(--accent);
  font-weight: 600;
}
tr.overview-subrow td.delay-val { font-size: 13px; color: var(--text); }
/* Collapsible per-note table */
details.nested-table {
  margin-top: 8px;
  border: 1px solid var(--border);
  border-radius: 6px;
  background: var(--surface-alt);
}
details.nested-table > summary {
  cursor: pointer;
  padding: 7px 10px;
  font-size: 12px;
  font-weight: 600;
  color: var(--accent);
}
details.nested-table > table { border-top: 1px solid var(--border); }
/* SVG styles */
.chart-svg, .mini-svg { display: block; max-width: 100%; height: auto; }
.grid-line { stroke: var(--border); stroke-width: 1; stroke-dasharray: 2 3; }
.row-stripe { fill: rgba(255, 255, 255, 0.025); }
.axis-text { fill: var(--text-dim); font-size: 11px; }
.row-label { fill: var(--text); font-size: 12px; font-weight: 500; }
.row-label-sub { fill: var(--accent); font-size: 11px; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-weight: 600; }
.val-label { fill: var(--text); font-size: 12px; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-weight: 600; }
.val-label-sub { fill: var(--text-dim); font-size: 11px; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-weight: 600; }
.whisker { stroke: var(--text-dim); stroke-width: 1.5; }
.iqr-box { fill: var(--accent-soft); stroke: var(--accent); stroke-width: 1.5; }
.iqr-box-sub { fill: var(--accent-soft); stroke: var(--accent); stroke-width: 1.2; opacity: 0.85; }
.iqr-bar { stroke: var(--accent); stroke-width: 2.5; opacity: 0.65; }
.trend-line { stroke: var(--accent); stroke-width: 2; }
.median-dot { fill: var(--accent); }
.chosen-diamond { fill: var(--gold); stroke: #12151c; stroke-width: 1; }
.vz-band { fill: rgba(90, 169, 255, 0.06); }
.vz-band-alt { fill: rgba(245, 185, 66, 0.06); }
.vz-step-line { stroke: var(--gold); stroke-width: 2.25; stroke-linejoin: miter; }
.vz-boundary { stroke: var(--text-dim); stroke-width: 1.25; stroke-dasharray: 4 3; }
.vz-boundary-label { fill: var(--gold); font-size: 10px; font-weight: 600; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; }
.vz-point { fill: var(--accent); stroke: var(--surface); stroke-width: 1.2; }
.stats-strip span[title] { text-decoration: underline dotted var(--text-dim); text-underline-offset: 3px; cursor: help; }
.suggestions {
  margin: 12px 0;
  padding: 10px 14px;
  border-radius: 6px;
  background: var(--surface-alt);
  border: 1px solid var(--border);
}
.suggestions h3 { margin: 0 0 8px; font-size: 13px; text-transform: uppercase; letter-spacing: 0.04em; color: var(--text-dim); }
.suggestions > ul { list-style: none; margin: 0; padding: 0; display: flex; flex-direction: column; gap: 8px; }
.suggestions > ul > li { padding: 8px 10px; border-radius: 5px; border-left: 3px solid var(--border); background: var(--surface); font-size: 13px; }
.suggestions > ul > li.sugg-warn { border-left-color: #e85d5d; background: rgba(232, 93, 93, 0.09); }
.suggestions > ul > li.sugg-suggest { border-left-color: var(--gold); background: rgba(245, 185, 66, 0.09); }
.suggestions > ul > li.sugg-info { border-left-color: var(--accent); background: rgba(90, 169, 255, 0.07); }
.sugg-title { font-weight: 700; color: var(--text); }
.sugg-detail { display: block; color: var(--text-dim); margin-top: 3px; font-size: 12.5px; }
.badge-auto { background: rgba(56, 193, 114, 0.18); color: #6ee7a0; margin-left: 6px; }
.sugg-cells { margin: 6px 0 0; padding-left: 18px; font-size: 12px; color: var(--text-dim); }
.sugg-cells li { margin: 2px 0; }
.sugg-cells code { font-family: ui-monospace, SFMono-Regular, Menlo, monospace; color: var(--text); font-size: 11.5px; }
.sugg-summary {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 8px;
  padding: 10px 14px;
  margin-bottom: 18px;
  display: flex;
  flex-wrap: wrap;
  gap: 8px 14px;
  align-items: center;
  font-size: 12.5px;
}
.sugg-summary-label { font-weight: 700; color: var(--text-dim); text-transform: uppercase; font-size: 11px; letter-spacing: 0.04em; }
.sugg-chip { display: inline-block; max-width: 100%; padding: 4px 10px; border-radius: 10px; background: var(--surface-alt); border: 1px solid var(--border); line-height: 1.5; }
.sugg-chip a { color: var(--accent); text-decoration: none; font-weight: 600; }
.sugg-chip a:hover { text-decoration: underline; }
.report-footer {
  margin-top: 32px;
  padding-top: 14px;
  border-top: 1px solid var(--border);
  font-size: 12px;
  color: var(--text-dim);
  text-align: center;
}
.report-footer a { color: var(--accent); text-decoration: none; }
.report-footer a:hover { text-decoration: underline; }
@media print {
  :root {
    --bg: #ffffff;
    --surface: #ffffff;
    --surface-alt: #f6f8fa;
    --border: #d0d7de;
    --text: #1f2328;
    --text-dim: #57606a;
    --accent: #0969da;
    --accent-soft: rgba(9, 105, 218, 0.20);
    --gold: #b56500;
  }
  body { padding: 12px; font-size: 12px; }
  details.drilldown { break-inside: avoid; }
  .filter-bar, .vel-filter-bar, .cheatsheet-actions { display: none; }
}
body.composer-mode .detail-only { display: none !important; }
)CSS";
}

struct CheatsheetEntry
{
    std::string label;
    int         delayMs  { 0 };
    std::size_t rowIndex { 0 };
};

struct CheatsheetCluster
{
    int                          medianDelayMs { 0 };
    int                          minDelayMs    { 0 };
    int                          maxDelayMs    { 0 };
    std::vector<CheatsheetEntry> members;
};

int sortedEntriesMedianDelay (const std::vector<CheatsheetEntry>& entries) noexcept
{
    if (entries.empty())
        return 0;
    const std::size_t n = entries.size();
    if (n % 2 == 1)
        return entries[n / 2].delayMs;
    return static_cast<int> (std::lround (
        0.5 * (static_cast<double> (entries[n / 2 - 1].delayMs)
               + static_cast<double> (entries[n / 2].delayMs))));
}

std::vector<CheatsheetCluster> buildCheatsheetClusters (
    const std::vector<ArticulationReportRow>& rows)
{
    std::vector<CheatsheetEntry> entries;
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto& r = rows[i];
        if (r.stats.n <= 0)
            continue;

        if (r.recommendation.velocityTiered && r.aggregate.perVelocity.size() >= 2)
        {
            for (const auto& b : r.aggregate.perVelocity)
            {
                if (b.n <= 0)
                    continue;
                int delay = -static_cast<int> (std::lround (b.medianMs));
                if (const auto it = r.recommendation.recommendedTrackDelayMsByVelocity.find (b.velocity);
                    it != r.recommendation.recommendedTrackDelayMsByVelocity.end())
                {
                    delay = it->second;
                }
                std::string velLbl = "v" + std::to_string (b.velocity);
                for (const auto& zc : r.aggregate.zoneComparisons)
                {
                    if (zc.minVelocity > 0 && zc.maxVelocity > zc.minVelocity
                        && b.velocity >= zc.minVelocity && b.velocity <= zc.maxVelocity)
                    {
                        velLbl = "v" + std::to_string (zc.minVelocity) + "\xe2\x80\x93" + std::to_string (zc.maxVelocity);
                        if (zc.sampledVelocities.size() >= 2)
                            velLbl += "@" + std::to_string (b.velocity);
                        break;
                    }
                }
                std::string lbl = r.name;
                if (r.type == schemas::ArticulationType::Legato && r.isLegatoAttack)
                    lbl += " (Attack, " + velLbl + ")";
                else
                    lbl += " (" + velLbl + ")";
                entries.push_back (CheatsheetEntry { std::move (lbl), delay, i });
            }
        }
        else
        {
            const int delay = r.chosenDelayMs.value_or (r.recommendation.recommendedTrackDelayMs);
            std::string lbl = r.name;
            if (r.type == schemas::ArticulationType::Legato)
                lbl += r.isLegatoAttack ? " (Attack)" : " (Trans.)";
            entries.push_back (CheatsheetEntry { std::move (lbl), delay, i });
        }
    }

    // Sort least-negative (fastest) first, breaking ties alphabetically.
    std::sort (entries.begin(), entries.end(),
               [] (const CheatsheetEntry& a, const CheatsheetEntry& b)
               {
                   if (a.delayMs != b.delayMs)
                       return a.delayMs > b.delayMs;
                   return a.label < b.label;
               });

    constexpr int kMaxDeviationFromMedianMs = 10;
    std::vector<CheatsheetCluster> clusters;
    for (const auto& e : entries)
    {
        if (clusters.empty())
        {
            clusters.push_back (CheatsheetCluster { e.delayMs, e.delayMs, e.delayMs, { e } });
            continue;
        }
        auto& c = clusters.back();
        std::vector<CheatsheetEntry> candidate = c.members;
        candidate.push_back (e);
        const int candMed = sortedEntriesMedianDelay (candidate);
        const int candMin = std::min (c.minDelayMs, e.delayMs);
        const int candMax = std::max (c.maxDelayMs, e.delayMs);
        if (std::abs (candMin - candMed) <= kMaxDeviationFromMedianMs
            && std::abs (candMax - candMed) <= kMaxDeviationFromMedianMs)
        {
            c.members       = std::move (candidate);
            c.medianDelayMs = candMed;
            c.minDelayMs    = candMin;
            c.maxDelayMs    = candMax;
        }
        else
        {
            clusters.push_back (CheatsheetCluster { e.delayMs, e.delayMs, e.delayMs, { e } });
        }
    }
    return clusters;
}

juce::String renderPitchDependenceInner (const std::map<int, std::vector<double>>& byPitch)
{
    if (byPitch.size() < 2)
    {
        if (byPitch.size() == 1)
        {
            const auto& [n, vals] = *byPitch.begin();
            const auto st = computeBasicStats (vals);
            return "<p class=\"sub\">Single note (" + escapeHtml (noteName (n))
                   + "): median " + fmt1 (st.median) + " ms (N=" + juce::String (st.n) + ")</p>\n";
        }
        return "<p class=\"sub\">No pitch data for this velocity tier.</p>\n";
    }

    std::vector<std::pair<juce::String, BasicStats>> pitchGroups;
    pitchGroups.reserve (byPitch.size());
    for (const auto& [n, vals] : byPitch)
        pitchGroups.emplace_back (noteName (n), computeBasicStats (vals));

    juce::String out;
    out << renderGroupedSvg (pitchGroups, "Delay by pitch");

    juce::String tbl;
    tbl << "<table><thead><tr><th>Note</th>"
        << "<th class=\"num\" title=\"Number of valid inlier cells measured for this pitch.\">N</th>"
        << "<th class=\"num\" title=\"Median measured onset delay in milliseconds (50th percentile).\">Median</th>"
        << "<th class=\"num\" title=\"Interquartile range (p75 minus p25) of valid inlier onsets in milliseconds.\">IQR</th>"
        << "<th class=\"num\" title=\"Sample standard deviation of valid inlier onset delays in milliseconds.\">SD</th>"
        << "</tr></thead><tbody>\n";
    for (const auto& [lbl, st] : pitchGroups)
    {
        tbl << "<tr><td>" << escapeHtml (lbl) << "</td>"
            << "<td class=\"num\">" << st.n << "</td>"
            << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
            << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
            << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td></tr>\n";
    }
    tbl << "</tbody></table>\n";

    if (pitchGroups.size() > 10)
    {
        out << "<details class=\"nested-table\"><summary>Show per-note table ("
            << static_cast<int> (pitchGroups.size()) << " notes)</summary>\n"
            << tbl
            << "</details>\n";
    }
    else
    {
        out << tbl;
    }
    return out;
}

juce::String renderLegatoDirIntervalInner (
    const std::vector<CellObservation>& observations,
    std::optional<int>                  velFilter,
    bool                                includeVelCrossTable,
    const std::vector<VelocityBucket>&  perVelocity,
    std::optional<int>                  cc1Filter = std::nullopt)
{
    std::map<std::string, std::vector<double>> byDir;
    std::map<int, std::vector<double>>         byInterval;
    for (const auto& obs : observations)
    {
        if (obs.isOutlier)
            continue;
        if (velFilter.has_value() && obs.velocity != *velFilter)
            continue;
        if (cc1Filter.has_value() && (! obs.cc1.has_value() || *obs.cc1 != *cc1Filter))
            continue;
        if (obs.direction.has_value())
            byDir[*obs.direction].push_back (obs.ms);
        if (obs.startNote.has_value())
            byInterval[std::abs (obs.note - *obs.startNote)].push_back (obs.ms);
    }

    juce::String out;
    if (! byDir.empty())
    {
        out << "<table><thead><tr><th>Direction</th>"
            << "<th class=\"num\" title=\"Number of valid inlier transitions in this direction.\">N</th>"
            << "<th class=\"num\" title=\"Median measured transition delay in milliseconds (50th percentile).\">Median</th>"
            << "<th class=\"num\" title=\"Interquartile range (p75 minus p25) of valid inlier transition delays.\">IQR</th>"
            << "<th class=\"num\" title=\"Sample standard deviation of valid inlier transition delays.\">SD</th>"
            << "</tr></thead><tbody>\n";
        for (const auto& [dir, vals] : byDir)
        {
            const auto st = computeBasicStats (vals);
            out << "<tr><td>" << escapeHtmlStd (dir) << "</td>"
                << "<td class=\"num\">" << st.n << "</td>"
                << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
                << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
                << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td></tr>\n";
        }
        out << "</tbody></table>\n";
    }
    if (byInterval.size() >= 2)
    {
        out << "<table style=\"margin-top:10px\"><thead><tr><th>Interval</th>"
            << "<th class=\"num\" title=\"Number of valid inlier transitions for this interval size.\">N</th>"
            << "<th class=\"num\" title=\"Median measured transition delay in milliseconds (50th percentile).\">Median</th>"
            << "<th class=\"num\" title=\"Interquartile range (p75 minus p25) of valid inlier transition delays.\">IQR</th>"
            << "<th class=\"num\" title=\"Sample standard deviation of valid inlier transition delays.\">SD</th>"
            << "</tr></thead><tbody>\n";
        for (const auto& [semi, vals] : byInterval)
        {
            const auto st = computeBasicStats (vals);
            out << "<tr><td>" << semi << " semi</td>"
                << "<td class=\"num\">" << st.n << "</td>"
                << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
                << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
                << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td></tr>\n";
        }
        out << "</tbody></table>\n";
    }

    // Compact Velocity x Interval (or Velocity x Direction) summary when viewing All on velocity-tiered legato
    if (includeVelCrossTable && ! velFilter.has_value() && perVelocity.size() >= 2)
    {
        if (byInterval.size() >= 2)
        {
            out << "<table style=\"margin-top:10px\"><thead><tr><th>Velocity &#215; Interval</th>";
            for (const auto& [semi, _] : byInterval)
                out << "<th class=\"num\">" << semi << " st</th>";
            out << "</tr></thead><tbody>\n";
            for (const auto& b : perVelocity)
            {
                out << "<tr><td>v" << b.velocity << "</td>";
                for (const auto& [semi, _] : byInterval)
                {
                    std::vector<double> cellVals;
                    for (const auto& obs : observations)
                    {
                        if (obs.isOutlier || obs.velocity != b.velocity || ! obs.startNote.has_value())
                            continue;
                        if (cc1Filter.has_value() && (! obs.cc1.has_value() || *obs.cc1 != *cc1Filter))
                            continue;
                        if (std::abs (obs.note - *obs.startNote) == semi)
                            cellVals.push_back (obs.ms);
                    }
                    if (! cellVals.empty())
                    {
                        const auto st = computeBasicStats (cellVals);
                        out << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>";
                    }
                    else
                    {
                        out << "<td class=\"num\"><span class=\"sub\">&#8212;</span></td>";
                    }
                }
                out << "</tr>\n";
            }
            out << "</tbody></table>\n";
        }
        else if (byDir.size() >= 2)
        {
            out << "<table style=\"margin-top:10px\"><thead><tr><th>Velocity &#215; Direction</th>";
            for (const auto& [dir, _] : byDir)
                out << "<th class=\"num\">" << escapeHtmlStd (dir) << "</th>";
            out << "</tr></thead><tbody>\n";
            for (const auto& b : perVelocity)
            {
                out << "<tr><td>v" << b.velocity << "</td>";
                for (const auto& [dir, _] : byDir)
                {
                    std::vector<double> cellVals;
                    for (const auto& obs : observations)
                    {
                        if (obs.isOutlier || obs.velocity != b.velocity || ! obs.direction.has_value())
                            continue;
                        if (cc1Filter.has_value() && (! obs.cc1.has_value() || *obs.cc1 != *cc1Filter))
                            continue;
                        if (*obs.direction == dir)
                            cellVals.push_back (obs.ms);
                    }
                    if (! cellVals.empty())
                    {
                        const auto st = computeBasicStats (cellVals);
                        out << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>";
                    }
                    else
                    {
                        out << "<td class=\"num\"><span class=\"sub\">&#8212;</span></td>";
                    }
                }
                out << "</tr>\n";
            }
            out << "</tbody></table>\n";
        }
    }

    if (out.isEmpty())
        out = "<p class=\"sub\">No direction/interval data for this velocity tier.</p>\n";
    return out;
}

std::string buildMarkdownCheatsheet (
    const std::string&                               projectName,
    const std::vector<CheatsheetCluster>&            clusters,
    const std::vector<std::pair<std::size_t, std::size_t>>& legatoPairs,
    const std::vector<ArticulationReportRow>&        rows)
{
    std::ostringstream md;
    md << "# " << projectName << " — DAW Track Delay Cheatsheet\n\n";
    if (! clusters.empty())
    {
        md << "## Practical Delay Groups (±10 ms)\n\n";
        md << "| Group | Rec. Track Delay | Range | Articulations |\n";
        md << "| --- | ---: | --- | --- |\n";
        for (std::size_t gi = 0; gi < clusters.size(); ++gi)
        {
            const auto& c = clusters[gi];
            md << "| Group " << (gi + 1) << " | **" << fmtDelayNoUnit (c.medianDelayMs) << " ms** | ";
            if (c.minDelayMs != c.maxDelayMs)
                md << fmtDelayNoUnit (c.minDelayMs) << " to " << fmtDelayNoUnit (c.maxDelayMs) << " ms";
            else
                md << "—";
            md << " | ";
            for (std::size_t m = 0; m < c.members.size(); ++m)
            {
                if (m > 0)
                    md << ", ";
                md << c.members[m].label;
            }
            md << " |\n";
        }
        md << "\n";
    }
    if (! legatoPairs.empty())
    {
        md << "## Legato Summary (Phrase Start → Connected Notes)\n\n";
        md << "| Articulation | Phrase Start (Note 1) | Connected Transition (Note 2) |\n";
        md << "| --- | ---: | --- |\n";
        for (const auto& [atkIdx, trIdx] : legatoPairs)
        {
            const auto& atk = rows[atkIdx];
            const auto& tr  = rows[trIdx];
            md << "| " << tr.name << " | ";
            if (atk.stats.n > 0)
            {
                const int d = atk.chosenDelayMs.value_or (atk.recommendation.recommendedTrackDelayMs);
                md << fmtDelayNoUnit (d) << " ms";
            }
            else
            {
                md << "—";
            }
            md << " | ";
            if (tr.stats.n > 0)
            {
                if (tr.recommendation.velocityTiered)
                    md << formatInlineVelocityDelays (tr);
                else
                    md << fmtDelayNoUnit (tr.chosenDelayMs.value_or (tr.recommendation.recommendedTrackDelayMs)) << " ms";
            }
            else
            {
                md << "—";
            }
            md << " |\n";
        }
    }
    return md.str();
}

juce::String renderReportScript (
    const std::string&                                      projectName,
    const std::vector<CheatsheetCluster>&                   clusters,
    const std::vector<std::pair<std::size_t, std::size_t>>& legatoPairs,
    const std::vector<ArticulationReportRow>&               rows)
{
    const std::string md = buildMarkdownCheatsheet (projectName, clusters, legatoPairs, rows);
    std::string csvSlug = measure::sanitiseArticulationKey (projectName);
    if (csvSlug.empty())
        csvSlug = "delay_report";
    const std::string csvFilename = csvSlug + "_delays.csv";

    // Build JSON array of CSV rows (header + data rows, expanding velocity-tiered rows).
    juce::String csvRowsJson = "[";
    csvRowsJson << "[\"Articulation\",\"Type\",\"RoundRobins\",\"VelocityTier\",\"RecommendedDelayMs\","
                   "\"ChosenDelayMs\",\"MedianMs\",\"IqrMs\",\"WithinVelIqrMs\",\"SdMs\",\"N\",\"Spread\",\"Detector\"]";

    auto appendCsvRow = [&] (const std::string& artName,
                             const std::string& typeLbl,
                             std::optional<int> rrCount,
                             const std::string& velTier,
                             int recDelay,
                             std::optional<int> chosenDelay,
                             double medianMs,
                             double iqrMs,
                             std::optional<double> withinVelIqr,
                             double sdMs,
                             int n,
                             const std::string& spread,
                             const std::string& detector)
    {
        csvRowsJson << ",["
                    << escapeJsonString (sanitizeCsvText (artName)) << ","
                    << escapeJsonString (sanitizeCsvText (typeLbl)) << ","
                    << (rrCount.has_value() ? juce::String (*rrCount) : juce::String ("\"\"")) << ","
                    << escapeJsonString (sanitizeCsvText (velTier)) << ","
                    << recDelay << ","
                    << (chosenDelay.has_value() ? juce::String (*chosenDelay) : juce::String ("\"\"")) << ","
                    << fmt1 (medianMs) << ","
                    << fmt1 (iqrMs) << ","
                    << (withinVelIqr.has_value() ? fmt1 (*withinVelIqr) : juce::String ("\"\"")) << ","
                    << fmt1 (sdMs) << ","
                    << n << ","
                    << escapeJsonString (sanitizeCsvText (spread)) << ","
                    << escapeJsonString (sanitizeCsvText (detector))
                    << "]";
    };

    for (const auto& r : rows)
    {
        if (r.stats.n <= 0)
            continue;
        const std::optional<int> rrOpt = (r.art.roundRobin.has_value() && r.art.roundRobin->count > 0)
                                             ? std::optional<int> (r.art.roundRobin->count)
                                             : std::nullopt;
        const std::string spreadLabel = r.recommendation.velocityTiered
                                            ? "Velocity-tiered"
                                            : (r.stats.iqr() <= 15.0 ? "Tight"
                                               : (r.stats.iqr() <= 35.0 ? "Moderate" : "Wide"));
        if (r.recommendation.velocityTiered && r.aggregate.perVelocity.size() >= 2)
        {
            for (const auto& b : r.aggregate.perVelocity)
            {
                if (b.n <= 0)
                    continue;
                std::vector<double> vals;
                for (const auto& obs : r.observations)
                    if (! obs.isOutlier && obs.velocity == b.velocity)
                        vals.push_back (obs.ms);
                const auto st = computeBasicStats (vals);
                int velRec = -static_cast<int> (std::lround (b.medianMs));
                if (const auto it = r.recommendation.recommendedTrackDelayMsByVelocity.find (b.velocity);
                    it != r.recommendation.recommendedTrackDelayMsByVelocity.end())
                {
                    velRec = it->second;
                }
                appendCsvRow (r.name, r.typeLabel, rrOpt, "v" + std::to_string (b.velocity),
                              velRec, r.chosenDelayMs,
                              b.medianMs, b.iqrMs(), r.recommendation.withinVelocityIqrMs,
                              st.sd, b.inlierCount, spreadLabel, r.detectorLabel);
            }
        }
        else
        {
            appendCsvRow (r.name, r.typeLabel, rrOpt, "All",
                          r.recommendation.recommendedTrackDelayMs, r.chosenDelayMs,
                          r.stats.median, r.stats.iqr(), std::nullopt,
                          r.stats.sd, r.stats.n, spreadLabel, r.detectorLabel);
        }
    }
    csvRowsJson << "]";

    juce::String js;
    js << "<script>\n"
       << "(function() {\n"
       << "  \"use strict\";\n"
       << "  var REPORT_DATA = {\n"
       << "    markdown: " << escapeJsonString (md) << ",\n"
       << "    csvFilename: " << escapeJsonString (csvFilename) << ",\n"
       << "    csvRows: " << csvRowsJson << "\n"
       << "  };\n";
    js << R"JS(
  function copyText(text, onDone) {
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(text).then(onDone, function() {
        fallbackCopy(text, onDone);
      });
    } else {
      fallbackCopy(text, onDone);
    }
  }
  function fallbackCopy(text, onDone) {
    var ta = document.createElement("textarea");
    ta.value = text;
    ta.setAttribute("readonly", "");
    ta.style.position = "fixed";
    ta.style.top = "-9999px";
    document.body.appendChild(ta);
    ta.select();
    try { document.execCommand("copy"); } catch (e) {}
    document.body.removeChild(ta);
    if (onDone) onDone();
  }
  function csvEscapeCell(v) {
    var s = String(v === null || v === undefined ? "" : v);
    if (/[",\r\n]/.test(s)) {
      return "\"" + s.replace(/"/g, "\"\"") + "\"";
    }
    return s;
  }
  var copyBtn = document.getElementById("btn-copy-md");
  if (copyBtn) {
    var origLabel = copyBtn.textContent;
    copyBtn.addEventListener("click", function() {
      copyText(REPORT_DATA.markdown, function() {
        copyBtn.textContent = "Copied!";
        setTimeout(function() { copyBtn.textContent = origLabel; }, 1500);
      });
    });
  }
  var csvBtn = document.getElementById("btn-export-csv");
  if (csvBtn) {
    csvBtn.addEventListener("click", function() {
      var lines = REPORT_DATA.csvRows.map(function(row) {
        return row.map(csvEscapeCell).join(",");
      });
      var blob = new Blob([lines.join("\r\n") + "\r\n"], { type: "text/csv;charset=utf-8;" });
      var url = URL.createObjectURL(blob);
      var a = document.createElement("a");
      a.href = url;
      a.download = REPORT_DATA.csvFilename;
      document.body.appendChild(a);
      a.click();
      document.body.removeChild(a);
      setTimeout(function() { URL.revokeObjectURL(url); }, 1000);
    });
  }

  // Overview + Drilldown Search & Type Filter
  var searchInput = document.getElementById("art-search");
  var typeButtons = Array.prototype.slice.call(document.querySelectorAll("[data-filter-type]"));
  var hideCsBtn = document.getElementById("btn-hide-cs");
  var countEl = document.getElementById("filter-count");
  var overviewRows = Array.prototype.slice.call(document.querySelectorAll("tr.overview-row"));
  var overviewSubRows = Array.prototype.slice.call(document.querySelectorAll("tr.overview-subrow"));
  var drillCards = Array.prototype.slice.call(document.querySelectorAll("details[data-drilldown=\"1\"]"));
  var activeType = "all";
  var hideCs = false;

  function matchesFilters(el, query) {
    var name = el.getAttribute("data-name") || "";
    var type = el.getAttribute("data-type") || "";
    var flagged = el.getAttribute("data-flagged") === "1";
    var isCs = el.getAttribute("data-cs") === "1";
    if (hideCs && isCs) return false;
    if (query && name.indexOf(query) === -1) return false;
    if (activeType === "flagged") return flagged;
    if (activeType !== "all" && type !== activeType) return false;
    return true;
  }

  function applyFilters() {
    var q = searchInput ? searchInput.value.trim().toLowerCase() : "";
    var shown = 0;
    var parentVisible = {};
    overviewRows.forEach(function(tr) {
      var ok = matchesFilters(tr, q);
      tr.hidden = !ok;
      var idx = tr.getAttribute("data-row-idx");
      if (idx !== null) parentVisible[idx] = ok;
      if (ok) shown += 1;
    });
    overviewSubRows.forEach(function(sub) {
      var pIdx = sub.getAttribute("data-parent-idx");
      sub.hidden = !parentVisible[pIdx];
    });
    drillCards.forEach(function(card) {
      card.hidden = !matchesFilters(card, q);
    });
    if (countEl) {
      countEl.textContent = "Showing " + shown + " / " + overviewRows.length + " rows";
    }
  }

  if (searchInput) {
    searchInput.addEventListener("input", applyFilters);
  }
  typeButtons.forEach(function(btn) {
    btn.addEventListener("click", function() {
      activeType = btn.getAttribute("data-filter-type") || "all";
      typeButtons.forEach(function(b) { b.classList.toggle("active", b === btn); });
      applyFilters();
    });
  });
  if (hideCsBtn) {
    hideCsBtn.addEventListener("click", function() {
      hideCs = !hideCs;
      hideCsBtn.classList.toggle("active", hideCs);
      hideCsBtn.setAttribute("aria-pressed", hideCs ? "true" : "false");
      applyFilters();
    });
  }
  var composerBtn = document.getElementById("btn-composer-view");
  if (composerBtn) {
    composerBtn.addEventListener("click", function() {
      var on = document.body.classList.toggle("composer-mode");
      composerBtn.classList.toggle("active", on);
      composerBtn.setAttribute("aria-pressed", on ? "true" : "false");
    });
  }

  // Velocity- & CC1-Stratified Drilldown Pill Bars
  var velBars = Array.prototype.slice.call(document.querySelectorAll(".vel-filter-bar"));
  velBars.forEach(function(bar) {
    var velPills = Array.prototype.slice.call(bar.querySelectorAll("button[data-vel]"));
    var cc1Pills = Array.prototype.slice.call(bar.querySelectorAll("button[data-cc1]"));
    var drill = bar.closest("details.drilldown");
    if (!drill) return;
    var activeVel = "all";
    var activeCc1 = "all";
    function syncPanes() {
      var panes = Array.prototype.slice.call(drill.querySelectorAll(".vel-pane"));
      panes.forEach(function(pane) {
        var pv = pane.getAttribute("data-vel-pane") || "any";
        var pc = pane.getAttribute("data-cc1-pane") || "any";
        var velMatch = (pv === "any") || (pv === activeVel);
        var cc1Match = (pc === "any") || (pc === activeCc1);
        pane.hidden = !(velMatch && cc1Match);
      });
    }
    velPills.forEach(function(pill) {
      pill.addEventListener("click", function() {
        activeVel = pill.getAttribute("data-vel");
        velPills.forEach(function(p) { p.classList.toggle("active", p === pill); });
        syncPanes();
      });
    });
    cc1Pills.forEach(function(pill) {
      pill.addEventListener("click", function() {
        activeCc1 = pill.getAttribute("data-cc1");
        cc1Pills.forEach(function(p) { p.classList.toggle("active", p === pill); });
        syncPanes();
      });
    });
  });
})();
</script>
)JS";
    return js;
}

juce::String buildReportHtml (const project::Project&  project,
                              const juce::File&        runDir,
                              const HtmlReportOptions& opts,
                              int*                     outRowCount,
                              int*                     outCellCount)
{
    schemas::Manifest manifest;
    bool hasManifest = false;
    const auto manifestFile = runDir.getChildFile ("manifest.yaml");
    if (manifestFile.existsAsFile())
    {
        try
        {
            manifest    = io::YamlIO::load (manifestFile).as<schemas::Manifest>();
            hasManifest = true;
        }
        catch (...) {}
    }

    auto velocityZoneProfiles = measure::loadVelocityZonesFile (
        runDir.getChildFile ("velocity_zones.yaml"));
    if (velocityZoneProfiles.empty())
        velocityZoneProfiles = measure::loadVelocityZonesFile (
            project.root().getChildFile ("velocity_zones.yaml"));
    std::map<std::string, const measure::VelocityZoneProfile*> vzByKey;
    std::map<std::string, const measure::VelocityZoneProfile*> vzByName;
    for (const auto& prof : velocityZoneProfiles)
    {
        if (! prof.articulationKey.empty())
            vzByKey[prof.articulationKey] = &prof;
        if (! prof.articulationName.empty())
            vzByName[prof.articulationName] = &prof;
    }

    auto findRawVelocityZoneProfile = [&] (const ArticulationReportRow& r)
        -> const measure::VelocityZoneProfile*
    {
        const auto key = measure::sanitiseArticulationKey (r.name);
        if (const auto it = vzByKey.find (key); it != vzByKey.end())
            return it->second;
        if (const auto it = vzByName.find (r.name); it != vzByName.end())
            return it->second;
        return nullptr;
    };

    auto findVelocityZones = [&] (const ArticulationReportRow& r)
        -> const std::vector<measure::VelocityZoneBand>*
    {
        const auto* prof = findRawVelocityZoneProfile (r);
        if (prof == nullptr)
            return nullptr;
        if (r.isLegatoAttack)
        {
            if (prof->attackZones.size() >= 2)
                return &prof->attackZones;
            if (prof->zones.size() >= 2)
                return &prof->zones;
            return nullptr;
        }
        return prof->zones.empty() ? nullptr : &prof->zones;
    };

    auto findVelocityZoneProfile = [&] (const ArticulationReportRow& r)
        -> const measure::VelocityZoneProfile*
    {
        if (r.isLegatoAttack)
            return nullptr;
        return findRawVelocityZoneProfile (r);
    };

    auto cc1ZoneProfiles = measure::loadCc1ZonesFile (
        runDir.getChildFile ("cc1_zones.yaml"));
    if (cc1ZoneProfiles.empty())
        cc1ZoneProfiles = measure::loadCc1ZonesFile (
            project.root().getChildFile ("cc1_zones.yaml"));
    std::map<std::string, const measure::Cc1ZoneProfile*> czByKey;
    std::map<std::string, const measure::Cc1ZoneProfile*> czByName;
    std::map<std::string, measure::Cc1ZoneProfile>        attackCzByKey;
    std::map<std::string, measure::Cc1ZoneProfile>        attackCzByName;
    for (const auto& prof : cc1ZoneProfiles)
    {
        if (! prof.articulationKey.empty())
            czByKey[prof.articulationKey] = &prof;
        if (! prof.articulationName.empty())
            czByName[prof.articulationName] = &prof;

        if (! prof.attackZones.empty() || ! prof.attackPoints.empty())
        {
            measure::Cc1ZoneProfile atkProf;
            atkProf.articulationKey  = prof.articulationKey;
            atkProf.articulationName = prof.articulationName;
            atkProf.probeNote        = prof.startNote;
            atkProf.startNote        = prof.startNote;
            atkProf.points           = prof.attackPoints;
            atkProf.zones            = prof.attackZones;
            if (! prof.articulationKey.empty())
                attackCzByKey[prof.articulationKey] = atkProf;
            if (! prof.articulationName.empty())
                attackCzByName[prof.articulationName] = std::move (atkProf);
        }
    }

    auto findCc1ZoneProfile = [&] (const ArticulationReportRow& r)
        -> const measure::Cc1ZoneProfile*
    {
        const auto key = measure::sanitiseArticulationKey (r.name);
        if (r.isLegatoAttack)
        {
            if (const auto it = attackCzByKey.find (key); it != attackCzByKey.end())
                return &it->second;
            if (const auto it = attackCzByName.find (r.name); it != attackCzByName.end())
                return &it->second;
            return nullptr;
        }
        if (const auto it = czByKey.find (key); it != czByKey.end())
            return it->second;
        if (const auto it = czByName.find (r.name); it != czByName.end())
            return it->second;
        return nullptr;
    };

    // Load articulation definitions indexed by sanitised key.
    std::vector<schemas::Articulation> artOrder;
    std::map<std::string, std::size_t> keyToArtIndex;
    for (const auto& artFile : project.articulationFiles())
    {
        if (! artFile.existsAsFile())
            continue;
        try
        {
            auto art = io::YamlIO::load (artFile).as<schemas::Articulation>();
            const auto key = measure::sanitiseArticulationKey (art.name);
            keyToArtIndex[key] = artOrder.size();
            artOrder.push_back (std::move (art));
        }
        catch (...) {}
    }

    // Build rows: one per articulation, or two for Legato (Attack + Transition).
    std::vector<ArticulationReportRow> rows;
    std::map<std::string, std::size_t> keyToPrimaryRow;
    std::map<std::string, std::size_t> keyToAttackRow;

    for (const auto& art : artOrder)
    {
        const auto key = measure::sanitiseArticulationKey (art.name);
        if (art.type == schemas::ArticulationType::Legato)
        {
            // Legato Attack row
            ArticulationReportRow atkRow;
            atkRow.name           = art.name;
            atkRow.typeLabel      = "Legato Attack";
            atkRow.type           = schemas::ArticulationType::Legato;
            atkRow.isLegatoAttack = true;
            atkRow.art            = art;
            atkRow.chosenDelayMs  = art.chosenAttackDelayMs;
            atkRow.activeDetectorId = ! opts.sustainDetectorOverride.empty()
                                          ? opts.sustainDetectorOverride
                                          : (art.sustainOnset.has_value() && ! art.sustainOnset->kind.empty()
                                                 ? art.sustainOnset->kind
                                                 : std::string (schemas::kDefaultSustainOnsetDetector));
            atkRow.detectorLabel  = formatSustainDetector (
                art.sustainOnset.value_or (schemas::SustainOnsetConfig {}),
                opts.sustainDetectorOverride);
            keyToAttackRow[key] = rows.size();
            rows.push_back (std::move (atkRow));

            // Legato Transition row
            ArticulationReportRow trRow;
            trRow.name           = art.name;
            trRow.typeLabel      = "Legato Transition";
            trRow.type           = schemas::ArticulationType::Legato;
            trRow.isLegatoAttack = false;
            trRow.art            = art;
            trRow.chosenDelayMs  = art.chosenTrackDelayMs;
            trRow.activeDetectorId = ! opts.legatoDetectorOverride.empty()
                                         ? opts.legatoDetectorOverride
                                         : (art.legatoOnset.has_value() && ! art.legatoOnset->kind.empty()
                                                ? art.legatoOnset->kind
                                                : std::string (schemas::kDefaultLegatoOnsetDetector));
            trRow.detectorLabel  = formatLegatoDetector (
                art.legatoOnset.value_or (schemas::LegatoOnsetConfig {}),
                opts.legatoDetectorOverride);
            keyToPrimaryRow[key] = rows.size();
            rows.push_back (std::move (trRow));
        }
        else
        {
            ArticulationReportRow r;
            r.name          = art.name;
            r.type          = art.type;
            r.art           = art;
            r.chosenDelayMs = art.chosenTrackDelayMs;
            if (art.type == schemas::ArticulationType::Short)
            {
                r.typeLabel     = "Short";
                r.activeDetectorId = ! opts.shortDetectorOverride.empty()
                                         ? opts.shortDetectorOverride
                                         : (art.shortOnset.has_value() && ! art.shortOnset->kind.empty()
                                                ? art.shortOnset->kind
                                                : std::string (schemas::kDefaultShortOnsetDetector));
                r.detectorLabel = formatShortDetector (
                    art.shortOnset.value_or (schemas::ShortOnsetConfig {}),
                    opts.shortDetectorOverride);
            }
            else
            {
                r.typeLabel     = (art.type == schemas::ArticulationType::Trill)
                                      ? "Trill (2 notes)"
                                      : "Sustain";
                r.activeDetectorId = ! opts.sustainDetectorOverride.empty()
                                         ? opts.sustainDetectorOverride
                                         : (art.sustainOnset.has_value() && ! art.sustainOnset->kind.empty()
                                                ? art.sustainOnset->kind
                                                : std::string (schemas::kDefaultSustainOnsetDetector));
                r.detectorLabel = formatSustainDetector (
                    art.sustainOnset.value_or (schemas::SustainOnsetConfig {}),
                    opts.sustainDetectorOverride);
            }
            keyToPrimaryRow[key] = rows.size();
            rows.push_back (std::move (r));
        }
    }

    int totalCellsIncluded = 0;
    int warmupSkipped      = 0;
    int failedCells        = 0;

    if (hasManifest)
    {
        for (const auto& cell : manifest.cells)
        {
            if (cell.status == schemas::CellStatus::Failed)
            {
                ++failedCells;
                continue;
            }
            if (cell.status != schemas::CellStatus::Done)
                continue;

            const auto parsed = measure::parseCellId (cell.cellId);
            if (! parsed.has_value())
                continue;
            if (parsed->warmup)
            {
                ++warmupSkipped;
                continue;
            }

            const auto artIt = keyToArtIndex.find (parsed->articulationKey);
            if (artIt == keyToArtIndex.end())
                continue;
            const auto& art = artOrder[artIt->second];

            const auto featFile = runDir.getChildFile (
                juce::String::fromUTF8 (cell.featuresPath.c_str()));
            if (! featFile.existsAsFile())
                continue;

            const auto features = loadCellFeatures (featFile);
            if (! features.has_value())
                continue;

            bool countedCell = false;

            // Primary row (Short / Sustain / Legato Transition)
            if (const auto rowIt = keyToPrimaryRow.find (parsed->articulationKey);
                rowIt != keyToPrimaryRow.end())
            {
                if (const auto ms = pickMetric (art, false, *features, opts); ms.has_value())
                {
                    CellObservation obs;
                    obs.cellId          = cell.cellId;
                    obs.note            = parsed->note;
                    obs.startNote       = parsed->startNote;
                    obs.velocity        = parsed->velocity;
                    obs.cc1             = parsed->cc1;
                    obs.cc11            = parsed->cc11;
                    obs.direction       = parsed->direction;
                    obs.ms              = *ms;
                    obs.manualAnchorMs  = features->manualAnchorMs;
                    obs.pitchConfidence = features->postAttackPitchConfidence;
                    obs.timeToSilenceMs = features->timeToSilenceMs;
                    obs.repetition      = parsed->repetition;
                    switch (art.type)
                    {
                        case schemas::ArticulationType::Short:
                            obs.detectorMs = features->onsetByDetector;
                            break;
                        case schemas::ArticulationType::Legato:
                            obs.detectorMs = features->legatoOnsetByDetector;
                            break;
                        case schemas::ArticulationType::Sustain:
                        case schemas::ArticulationType::Trill:
                        case schemas::ArticulationType::FromPrefix:
                            obs.detectorMs = features->sustainOnsetByDetector;
                            break;
                    }
                    rows[rowIt->second].observations.push_back (std::move (obs));
                    countedCell = true;
                }
            }

            // Secondary row for Legato Attack (Note 1)
            if (art.type == schemas::ArticulationType::Legato)
            {
                if (const auto atkIt = keyToAttackRow.find (parsed->articulationKey);
                    atkIt != keyToAttackRow.end())
                {
                    if (const auto atkMs = pickMetric (art, true, *features, opts); atkMs.has_value())
                    {
                        CellObservation obs;
                        obs.cellId          = cell.cellId;
                        obs.note            = parsed->startNote.value_or (parsed->note);
                        obs.velocity        = parsed->velocity;
                        obs.cc1             = parsed->cc1;
                        obs.cc11            = parsed->cc11;
                        obs.ms              = *atkMs;
                        obs.manualAnchorMs  = features->manualAttackAnchorMs;
                        obs.pitchConfidence = features->postAttackPitchConfidence;
                        obs.repetition      = parsed->repetition;
                        obs.detectorMs      = features->sustainOnsetByDetector;
                        rows[atkIt->second].observations.push_back (std::move (obs));
                        countedCell = true;
                    }
                }
            }

            if (countedCell)
                ++totalCellsIncluded;
        }
    }

    int rowsWithData  = 0;
    int auditionedCnt = 0;
    for (auto& r : rows)
    {
        std::vector<VelocityZoneBound> zBounds;
        if (const auto* zones = findVelocityZones (r); zones != nullptr && zones->size() >= 2)
        {
            zBounds.reserve (zones->size());
            for (const auto& band : *zones)
                zBounds.push_back ({ band.minVelocity, band.maxVelocity });
        }
        finalizeRow (r, zBounds);
        if (r.stats.n > 0)
            ++rowsWithData;
        if (r.chosenDelayMs.has_value())
            ++auditionedCnt;
    }

    const auto adaptiveStatesByName = measure::loadAdaptiveRepetitionsFile (
        runDir.getChildFile ("adaptive_repetitions.yaml"));

    // Second pass: compute WP B suggestions per row (so legato transition rows
    // can consult their sibling attack row's identical repetition share).
    const int projDefaultReps = project.data().measurementDefaults.repetitions;
    for (auto& r : rows)
    {
        if (r.aggregate.totalN <= 0)
            continue;
        SuggestionInput sin;
        sin.art                    = &r.art;
        sin.isLegatoAttackRow      = r.isLegatoAttack;
        sin.activeDetector         = r.activeDetectorId;
        sin.samples                = &r.samples;
        sin.agg                    = &r.aggregate;
        sin.rec                    = &r.recommendation;
        sin.velocityProbe          = findVelocityZoneProfile (r);
        sin.medianPitchConfidence  = r.aggregate.medianPitchConfidence;
        sin.defaultRepetitions     = projDefaultReps;
        if (! r.isLegatoAttack)
        {
            if (const auto aIt = adaptiveStatesByName.find (r.name);
                aIt != adaptiveStatesByName.end()
                && aIt->second.decision == measure::RepDecision::Reduced)
            {
                sin.adaptiveRepetitionsReduced = true;
            }
        }
        if (r.type == schemas::ArticulationType::Legato && ! r.isLegatoAttack)
        {
            const auto key = measure::sanitiseArticulationKey (r.name);
            if (const auto atkIt = keyToAttackRow.find (key); atkIt != keyToAttackRow.end())
            {
                const auto& atkAgg = rows[atkIt->second].aggregate;
                if (atkAgg.repetitionGroupCount > 0)
                {
                    sin.attackRowIdenticalShare =
                        static_cast<double> (atkAgg.identicalRepetitionGroups)
                        / static_cast<double> (atkAgg.repetitionGroupCount);
                }
            }
        }
        r.suggestions = computeSuggestions (sin);
    }

    if (outRowCount != nullptr)
        *outRowCount = rowsWithData;
    if (outCellCount != nullptr)
        *outCellCount = totalCellsIncluded;

    // Resolve plugin metadata
    juce::String pluginName = juce::String::fromUTF8 (manifest.pluginName.c_str());
    juce::String pluginVer  = juce::String::fromUTF8 (manifest.pluginVersion.c_str());
    if (pluginName.isEmpty() && project.pluginYamlFile().existsAsFile())
    {
        try
        {
            const auto pl = io::YamlIO::load (project.pluginYamlFile()).as<schemas::Plugin>();
            pluginName = juce::String::fromUTF8 (pl.name.c_str());
        }
        catch (...) {}
    }
    if (pluginName.isEmpty())
        pluginName = "Unknown plugin";

    const double pdcMs = (manifest.sampleRate > 0)
                             ? (static_cast<double> (manifest.pdcSamples) * 1000.0
                                / static_cast<double> (manifest.sampleRate))
                             : 0.0;

    // ── Assemble HTML ────────────────────────────────────────────────────
    juce::String html;
    html << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n"
         << "<meta charset=\"utf-8\">\n"
         << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
         << "<title>Delay Report &#8212; " << escapeHtml (project.name()) << "</title>\n"
         << "<style>" << renderCss() << "</style>\n"
         << "</head>\n<body>\n<div class=\"container\">\n";

    // Header
    html << "<h1>" << escapeHtml (project.name()) << "</h1>\n"
         << "<p class=\"subtitle\">VST Delay Estimator Analysis Report &#8226; "
         << escapeHtml (pluginName)
         << (pluginVer.isNotEmpty() ? (" " + escapeHtml (pluginVer)) : juce::String())
         << "</p>\n";

    // Metadata cards
    html << "<div class=\"meta-grid\">\n"
         << "  <div class=\"meta-card\"><div class=\"k\">Sample Rate / Block</div><div class=\"v\">"
         << manifest.sampleRate << " Hz / " << manifest.blockSize << " smp</div></div>\n"
         << "  <div class=\"meta-card\"><div class=\"k\">Reported PDC</div><div class=\"v\">"
         << manifest.pdcSamples << " smp (" << fmt1 (pdcMs) << " ms)</div></div>\n"
         << "  <div class=\"meta-card\"><div class=\"k\">Articulation Rows</div><div class=\"v\">"
         << rowsWithData << " / " << rows.size() << " (" << auditionedCnt << " auditioned)</div></div>\n"
         << "  <div class=\"meta-card\"><div class=\"k\">Measured Cells</div><div class=\"v\">"
         << totalCellsIncluded
         << (failedCells > 0 ? (" (" + juce::String (failedCells) + " failed)") : juce::String())
         << "</div></div>\n";
    if (! manifest.finishedAt.empty() || ! manifest.startedAt.empty())
    {
        const auto& ts = ! manifest.finishedAt.empty() ? manifest.finishedAt : manifest.startedAt;
        html << "  <div class=\"meta-card\"><div class=\"k\">Run Timestamp</div><div class=\"v\">"
             << escapeHtmlStd (ts) << "</div></div>\n";
    }
    html << "</div>\n";

    // Report header: Suggestions summary (count per suggestion id linking to #art-N)
    {
        std::map<std::string, std::vector<std::size_t>> suggRowsById;
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            std::set<std::string> seenInRow;
            for (const auto& sg : rows[i].suggestions)
            {
                if (seenInRow.insert (sg.id).second)
                    suggRowsById[sg.id].push_back (i);
            }
        }
        if (! suggRowsById.empty())
        {
            html << "<div class=\"sugg-summary detail-only\">\n"
                 << "  <span class=\"sugg-summary-label\">Suggestions</span>\n";
            for (const auto& [sid, rowIdxs] : suggRowsById)
            {
                html << "  <span class=\"sugg-chip\"><strong>" << escapeHtmlStd (sid)
                     << "</strong> (" << rowIdxs.size() << "): ";
                for (std::size_t k = 0; k < rowIdxs.size(); ++k)
                {
                    if (k > 0) html << ", ";
                    const auto ri = rowIdxs[k];
                    html << "<a href=\"#art-" << ri << "\">"
                         << escapeHtmlStd (rows[ri].name)
                         << (rows[ri].type == schemas::ArticulationType::Legato
                                 ? (rows[ri].isLegatoAttack ? " (Atk)" : " (Trans)")
                                 : "")
                         << "</a>";
                }
                html << "</span>\n";
            }
            html << "</div>\n";
        }
    }

    // Build DAW Track Delay Cheatsheet clusters (±10 ms around group median)
    const auto cheatsheetClusters = buildCheatsheetClusters (rows);

    // Collect paired Legato Attack + Legato Transition rows
    std::vector<std::pair<std::size_t, std::size_t>> legatoPairs;
    for (const auto& art : artOrder)
    {
        if (art.type != schemas::ArticulationType::Legato)
            continue;
        const auto key = measure::sanitiseArticulationKey (art.name);
        const auto atkIt = keyToAttackRow.find (key);
        const auto trIt  = keyToPrimaryRow.find (key);
        if (atkIt != keyToAttackRow.end() && trIt != keyToPrimaryRow.end())
        {
            if (rows[atkIt->second].stats.n > 0 || rows[trIt->second].stats.n > 0)
                legatoPairs.emplace_back (atkIt->second, trIt->second);
        }
    }

    // DAW Track Delay Cheatsheet (Top-of-Report)
    if (! cheatsheetClusters.empty())
    {
        html << "<div class=\"section-header\">\n"
             << "  <h2>DAW Track Delay Cheatsheet</h2>\n"
             << "  <div class=\"cheatsheet-actions\">\n"
             << "    <button type=\"button\" class=\"btn\" id=\"btn-copy-md\">Copy Markdown Cheatsheet</button>\n"
             << "    <button type=\"button\" class=\"btn\" id=\"btn-export-csv\">Export CSV</button>\n"
             << "  </div>\n"
             << "</div>\n"
             << "<div class=\"panel\">\n"
             << "<div class=\"cheatsheet-grid\">\n";
        for (std::size_t gi = 0; gi < cheatsheetClusters.size(); ++gi)
        {
            const auto& c = cheatsheetClusters[gi];
            html << "  <div class=\"cheat-card\">\n"
                 << "    <div class=\"cheat-head\">\n"
                 << "      <span class=\"delay-pill\">" << escapeHtml (fmtDelay (c.medianDelayMs)) << "</span>\n";
            if (c.minDelayMs != c.maxDelayMs)
            {
                html << "      <span class=\"cheat-range\">("
                     << escapeHtml (fmtDelay (c.minDelayMs)) << " to "
                     << escapeHtml (fmtDelay (c.maxDelayMs)) << ")</span>\n";
            }
            html << "    </div>\n"
                 << "    <div class=\"cheat-members\">";
            for (std::size_t m = 0; m < c.members.size(); ++m)
            {
                if (m > 0)
                    html << ", ";
                const auto& mem = c.members[m];
                html << "<a href=\"#art-" << mem.rowIndex << "\" title=\""
                     << escapeHtml (fmtDelay (mem.delayMs)) << "\">"
                     << escapeHtmlStd (mem.label) << "</a>";
            }
            html << "</div>\n  </div>\n";
        }
        html << "</div>\n</div>\n";
    }

    // Paired Composer View: Legato Summary (Phrase Start -> Connected Notes)
    if (! legatoPairs.empty())
    {
        html << "<h2>Legato Summary (Phrase Start &#8594; Connected Notes)</h2>\n"
             << "<div class=\"panel\">\n<table>\n<thead>\n<tr>\n"
             << "  <th>Articulation</th>\n"
             << "  <th class=\"num\" title=\"Recommended negative track delay for the first note of a legato phrase (played from silence).\">Phrase Start (Note 1)</th>\n"
             << "  <th title=\"Recommended negative track delay for overlapping legato transitions (Note 2 triggered while Note 1 is held).\">Connected Transition (Note 2)</th>\n"
             << "</tr>\n</thead>\n<tbody>\n";
        for (const auto& [atkIdx, trIdx] : legatoPairs)
        {
            const auto& atk = rows[atkIdx];
            const auto& tr  = rows[trIdx];
            html << "<tr>\n"
                 << "  <td><a href=\"#art-" << trIdx << "\">" << escapeHtmlStd (tr.name) << "</a></td>\n"
                 << "  <td class=\"num\">";
            if (atk.stats.n > 0)
            {
                const int d = atk.chosenDelayMs.value_or (atk.recommendation.recommendedTrackDelayMs);
                html << "<span class=\"" << (atk.chosenDelayMs.has_value() ? "delay-chosen" : "delay-val")
                     << "\">" << escapeHtml (fmtDelay (d)) << "</span>";
                const auto atkLayers = collectLegatoVelocityLayers (atk, findVelocityZones (atk));
                if (! atkLayers.empty())
                {
                    html << renderVelocityLinesHtml (atkLayers);
                }
                else if (atk.recommendation.velocityTiered)
                {
                    const auto velLine = formatInlineVelocityDelays (atk);
                    if (! velLine.empty())
                        html << "<span class=\"sub vel-inline\">" << escapeHtmlStd (velLine) << "</span>";
                }
            }
            else
            {
                html << "<span class=\"sub\">&#8212;</span>";
            }
            html << "</td>\n  <td>";
            if (tr.stats.n > 0)
            {
                const auto trLayers = collectLegatoVelocityLayers (tr, findVelocityZones (tr));
                if (! trLayers.empty())
                {
                    html << "<span class=\"delay-val\">";
                    for (const auto& lv : trLayers)
                        html << "<span class=\"vel-line\">" << escapeHtmlStd (lv.label) << ": "
                             << escapeHtml (fmtDelay (lv.recDelayMs)) << "</span>";
                    html << "</span>";
                    if (tr.chosenDelayMs.has_value())
                        html << "<span class=\"sub\">chosen: " << escapeHtml (fmtDelay (*tr.chosenDelayMs)) << "</span>";
                }
                else if (tr.recommendation.velocityTiered)
                {
                    const auto velLine = formatInlineVelocityDelays (tr);
                    html << "<span class=\"delay-val\">"
                         << escapeHtmlStd (! velLine.empty() ? velLine : fmtDelay (tr.recommendation.recommendedTrackDelayMs).toStdString())
                         << "</span>";
                    if (tr.chosenDelayMs.has_value())
                        html << "<span class=\"sub\">chosen: " << escapeHtml (fmtDelay (*tr.chosenDelayMs)) << "</span>";
                }
                else
                {
                    const int d = tr.chosenDelayMs.value_or (tr.recommendation.recommendedTrackDelayMs);
                    html << "<span class=\"" << (tr.chosenDelayMs.has_value() ? "delay-chosen" : "delay-val")
                         << "\">" << escapeHtml (fmtDelay (d)) << "</span>";
                }
            }
            else
            {
                html << "<span class=\"sub\">&#8212;</span>";
            }
            html << "</td>\n</tr>\n";
        }
        html << "</tbody>\n</table>\n</div>\n";
    }

    auto rowFilterType = [] (const ArticulationReportRow& r) -> const char*
    {
        if (r.type == schemas::ArticulationType::Short)
            return "short";
        if (r.type == schemas::ArticulationType::Legato)
            return "legato";
        return "sustain";
    };
    auto rowIsFlagged = [] (const ArticulationReportRow& r) -> bool
    {
        const bool wideNonTiered = (! r.recommendation.velocityTiered && r.stats.n > 0 && r.stats.iqr() > 35.0);
        const bool hasWarnSugg = std::any_of (
            r.suggestions.begin(), r.suggestions.end(),
            [] (const Suggestion& s) { return s.severity == SuggestionSeverity::Warn; });
        return wideNonTiered || r.recommendation.octaveDivergenceDetected
               || r.aggregate.hasDistinctZone || hasWarnSugg || ! r.recommendation.warnings.empty();
    };

    // Executive overview table + interactive filter bar
    html << "<h2>Delay Overview</h2>\n"
         << "<div class=\"filter-bar\" id=\"overview-filter-bar\">\n"
         << "  <input type=\"search\" id=\"art-search\" class=\"search-input\" placeholder=\"Filter articulations&#8230;\" aria-label=\"Filter articulations\">\n"
         << "  <div class=\"pill-group\" role=\"group\" aria-label=\"Filter by type\">\n"
         << "    <button type=\"button\" class=\"pill active\" data-filter-type=\"all\">All</button>\n"
         << "    <button type=\"button\" class=\"pill\" data-filter-type=\"short\">Short</button>\n"
         << "    <button type=\"button\" class=\"pill\" data-filter-type=\"sustain\">Sustain</button>\n"
         << "    <button type=\"button\" class=\"pill\" data-filter-type=\"legato\">Legato</button>\n"
         << "    <button type=\"button\" class=\"pill\" data-filter-type=\"flagged\">Flagged</button>\n"
         << "  </div>\n"
         << "  <button type=\"button\" class=\"pill toggle-pill\" id=\"btn-hide-cs\" aria-pressed=\"false\">Hide CS</button>\n"
         << "  <button type=\"button\" class=\"pill toggle-pill\" id=\"btn-composer-view\" aria-pressed=\"false\" title=\"Hide technical diagnostics (detector details, YIN pitch clarity, outliers, RR jitter, suggestions) to focus on DAW track delays.\">Composer view</button>\n"
         << "  <span class=\"filter-count\" id=\"filter-count\">Showing " << rows.size() << " / " << rows.size() << " rows</span>\n"
         << "</div>\n"
         << "<div class=\"panel\">\n<table>\n<thead>\n<tr>\n"
         << "  <th>Articulation</th>\n"
         << "  <th>Type</th>\n"
         << "  <th title=\"Detected playable MIDI note range and round-robin (RR) sample variation count.\">Range / RR</th>\n"
         << "  <th class=\"num\" title=\"Recommended DAW negative track delay (-round(median onset)). Negative values shift MIDI earlier so notes land on the beat.\">Rec. Delay</th>\n"
         << "  <th class=\"num\" title=\"User-selected track delay saved during auditioning in the app (if set).\">Chosen</th>\n"
         << "  <th class=\"num\" title=\"Median measured onset delay in milliseconds across all valid inlier cells (50th percentile), with p10-p90 range below.\">Median</th>\n"
         << "  <th class=\"num\" title=\"Interquartile range (75th minus 25th percentile) of valid inlier onsets. Measures typical note-to-note timing spread while ignoring extreme outliers.\">IQR (p25&#8211;p75)</th>\n"
         << "  <th class=\"num\" title=\"Sample standard deviation of valid inlier onset delays in milliseconds.\">SD (&#177;)</th>\n"
         << "  <th class=\"num\" title=\"Number of valid inlier cells included in the statistics (filtered outliers shown as a badge if any).\">N</th>\n"
         << "  <th title=\"Consistency rating based on inlier IQR: Tight (&lt;15 ms), Moderate (15-35 ms), Wide (&gt;35 ms), or Velocity-tiered.\">Spread</th>\n"
         << "  <th class=\"detail-only\" title=\"Onset detection algorithm and parameters used to measure this articulation.\">Detector</th>\n"
         << "</tr>\n</thead>\n<tbody>\n";

    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto& r = rows[i];
        const juce::String rangeStr = noteName (r.art.range.low) + "&#8211;" + noteName (r.art.range.high);
        juce::String rrStr;
        if (r.art.roundRobin.has_value() && r.art.roundRobin->count > 0)
        {
            rrStr = "RR " + juce::String (r.art.roundRobin->count)
                    + (r.art.roundRobin->hitMaxWithoutStrike ? "+" : "");
            const auto& ord = r.art.roundRobin->ordering;
            if (! ord.empty() && ord != "inconclusive")
                rrStr << " (" << escapeHtmlStd (ord) << ")";
        }
        const juce::String dataName = (juce::String::fromUTF8 (r.name.c_str()) + " "
                                       + juce::String::fromUTF8 (r.typeLabel.c_str())).toLowerCase();

        const auto* czProf = findCc1ZoneProfile (r);
        // Gate CC1-dependent badges and overview sub-rows on full-scale
        // statistical distinctness (symmetrical with velocity zones), so a
        // 3-pitch probe step that disappears at full scale does not clutter
        // the overview with identical CC1 rows.
        const bool hasCc1Spread = r.aggregate.hasDistinctCc1;
        html << "<tr class=\"overview-row\" data-row-idx=\"" << i
             << "\" data-name=\"" << escapeHtml (dataName)
             << "\" data-type=\"" << rowFilterType (r)
             << "\" data-flagged=\"" << (rowIsFlagged (r) ? "1" : "0")
             << "\" data-cs=\"" << (isConSordinoName (r.name) ? "1" : "0") << "\">\n"
             << "  <td><a href=\"#art-" << i << "\">" << escapeHtmlStd (r.name) << "</a>"
             << (hasCc1Spread ? " <span class=\"badge badge-type\">CC1-dependent</span>" : "")
             << "</td>\n"
             << "  <td><span class=\"badge badge-type\">" << escapeHtmlStd (r.typeLabel) << "</span></td>\n"
             << "  <td>" << rangeStr
             << (rrStr.isNotEmpty() ? ("<span class=\"sub\">" + rrStr + "</span>") : juce::String())
             << "</td>\n";

        const auto layers = collectLegatoVelocityLayers (r, findVelocityZones (r));

        if (r.stats.n > 0)
        {
            html << "  <td class=\"num delay-val\">"
                 << escapeHtml (fmtDelay (r.recommendation.recommendedTrackDelayMs));
            if (! layers.empty())
            {
                html << renderVelocityLinesHtml (layers);
            }
            else if (r.recommendation.velocityTiered)
            {
                const auto velLine = formatInlineVelocityDelays (r);
                if (! velLine.empty())
                    html << "<span class=\"sub vel-inline\">" << escapeHtmlStd (velLine) << "</span>";
            }
            if (hasCc1Spread)
                html << renderCc1LinesHtml (r, czProf);
            if (r.recommendation.octaveDivergenceDetected && r.recommendation.nonOctaveMedianMs.has_value())
            {
                const int nonOctDelay = -static_cast<int> (std::lround (*r.recommendation.nonOctaveMedianMs));
                html << "<span class=\"sub\">non-12st: " << escapeHtml (fmtDelay (nonOctDelay)) << "</span>";
            }
            html << "</td>\n"
                 << "  <td class=\"num\">";
            if (r.chosenDelayMs.has_value())
                html << "<span class=\"delay-chosen\">" << escapeHtml (fmtDelay (*r.chosenDelayMs)) << "</span>";
            else
                html << "<span class=\"sub\">&#8212;</span>";
            html << "</td>\n"
                 << "  <td class=\"num\">" << fmt1 (r.stats.median) << " ms"
                 << "<span class=\"sub\">p10&#8211;p90: " << fmt1 (r.stats.p10) << "&#8211;" << fmt1 (r.stats.p90) << "</span>";
            if (r.recommendation.octaveDivergenceDetected && r.recommendation.nonOctaveMedianMs.has_value())
                html << "<span class=\"sub\">non-12st: " << fmt1 (*r.recommendation.nonOctaveMedianMs) << " ms</span>";
            html << "</td>\n"
                 << "  <td class=\"num\">" << fmt1 (r.stats.iqr()) << " ms"
                 << "<span class=\"sub\">" << fmt1 (r.stats.q1) << "&#8211;" << fmt1 (r.stats.q3) << "</span>";
            if (r.recommendation.velocityTiered && layers.empty())
                html << "<span class=\"sub\">within-vel: " << fmt1 (r.recommendation.withinVelocityIqrMs) << " ms</span>";
            html << "</td>\n"
                 << "  <td class=\"num\">&#177;" << fmt1 (r.stats.sd) << " ms</td>\n"
                 << "  <td class=\"num\">" << r.stats.n;
            if (r.aggregate.overallOutlierCount > 0)
                html << "<span class=\"badge badge-out\">+" << r.aggregate.overallOutlierCount << " out</span>";
            html << "</td>\n"
                 << "  <td>" << consistencyBadge (r.stats.iqr(), r.recommendation.velocityTiered, r.recommendation.withinVelocityIqrMs) << "</td>\n";
        }
        else
        {
            html << "  <td colspan=\"7\" class=\"sub\">No measured cells</td>\n";
        }

        html << "  <td class=\"detail-only\">" << escapeHtmlStd (r.detectorLabel) << "</td>\n"
             << "</tr>\n";

        // For Legato Transition and velocity-tiered Short/Sustain rows with 2+
        // velocity layers, emit indented per-velocity-layer sub-rows so Rec. Delay,
        // Median, IQR, SD, N, and Spread are immediately visible per velocity layer.
        // Likewise, for CC1-dependent rows, also emit indented per-CC1 sub-rows
        // (even when velocity sub-rows are already present, e.g. Legato with both
        // velocity tiers and CC1 zones).
        auto subRows = layers;
        if (hasCc1Spread)
        {
            const auto cc1SubRows = collectCc1Layers (r, czProf);
            subRows.insert (subRows.end(), cc1SubRows.begin(), cc1SubRows.end());
        }
        for (const auto& lv : subRows)
        {
            html << "<tr class=\"overview-subrow\" data-parent-idx=\"" << i << "\">\n"
                 << "  <td class=\"vel-tier-cell\">&#8627; " << escapeHtmlStd (lv.label) << "</td>\n"
                 << "  <td></td>\n"
                 << "  <td></td>\n"
                 << "  <td class=\"num delay-val\">" << escapeHtml (fmtDelay (lv.recDelayMs)) << "</td>\n"
                 << "  <td class=\"num\"><span class=\"sub\">&#8212;</span></td>\n"
                 << "  <td class=\"num\">" << fmt1 (lv.stats.median) << " ms"
                 << "<span class=\"sub\">p10&#8211;p90: " << fmt1 (lv.stats.p10)
                 << "&#8211;" << fmt1 (lv.stats.p90) << "</span></td>\n"
                 << "  <td class=\"num\">" << fmt1 (lv.stats.iqr()) << " ms"
                 << "<span class=\"sub\">" << fmt1 (lv.stats.q1)
                 << "&#8211;" << fmt1 (lv.stats.q3) << "</span></td>\n"
                 << "  <td class=\"num\">&#177;" << fmt1 (lv.stats.sd) << " ms</td>\n"
                 << "  <td class=\"num\">" << lv.stats.n;
            if (lv.outliers > 0)
                html << "<span class=\"badge badge-out\">+" << lv.outliers << " out</span>";
            html << "</td>\n"
                 << "  <td>" << consistencyBadge (lv.stats.iqr(), false, 0.0) << "</td>\n"
                 << "  <td class=\"detail-only\"></td>\n"
                 << "</tr>\n";
        }
    }
    html << "</tbody>\n</table>\n</div>\n";

    // Visual overview forest plot
    if (rowsWithData > 0)
    {
        html << "<h2>Visual Comparison</h2>\n"
             << "<div class=\"panel\">\n"
             << renderOverviewForestSvg (rows, findVelocityZones)
             << "</div>\n";
    }

    // Suggested DAW delay groups (cluster effective delays within 15 ms span)
    std::vector<std::pair<int, std::size_t>> delaySorted;
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        if (rows[i].stats.n <= 0)
            continue;
        const int eff = rows[i].chosenDelayMs.value_or (rows[i].recommendation.recommendedTrackDelayMs);
        delaySorted.emplace_back (eff, i);
    }
    if (delaySorted.size() >= 2)
    {
        std::sort (delaySorted.begin(), delaySorted.end(),
                   [] (const auto& a, const auto& b) { return a.first > b.first; }); // least negative first

        struct DelayGroup
        {
            std::vector<std::size_t> rowIndices;
            int minDelay { 0 };
            int maxDelay { 0 };
        };
        std::vector<DelayGroup> groups;
        constexpr int kClusterSpanMs = 15;
        for (const auto& [delay, idx] : delaySorted)
        {
            if (groups.empty() || std::abs (delay - groups.back().maxDelay) > kClusterSpanMs)
            {
                groups.push_back (DelayGroup { { idx }, delay, delay });
            }
            else
            {
                auto& g = groups.back();
                g.rowIndices.push_back (idx);
                g.minDelay = std::min (g.minDelay, delay);
                g.maxDelay = std::max (g.maxDelay, delay);
            }
        }

        html << "<h2>Suggested Track-Delay Groups (&le; 15 ms span)</h2>\n<div class=\"panel\">\n";
        for (std::size_t gi = 0; gi < groups.size(); ++gi)
        {
            const auto& g = groups[gi];
            const int midDelay = static_cast<int> (std::round (0.5 * (g.minDelay + g.maxDelay)));
            html << "<div class=\"group-card\"><strong>Group " << (gi + 1)
                 << " &#8212; " << escapeHtml (fmtDelay (midDelay)) << "</strong>";
            if (g.minDelay != g.maxDelay)
                html << " <span class=\"sub\" style=\"display:inline\">(range "
                     << escapeHtml (fmtDelay (g.minDelay)) << " to "
                     << escapeHtml (fmtDelay (g.maxDelay)) << ")</span>";
            html << "<br>";
            for (std::size_t k = 0; k < g.rowIndices.size(); ++k)
            {
                const auto& r = rows[g.rowIndices[k]];
                if (k > 0) html << ", ";
                html << "<a href=\"#art-" << g.rowIndices[k] << "\">"
                     << escapeHtmlStd (r.name)
                     << (r.type == schemas::ArticulationType::Legato
                             ? (r.isLegatoAttack ? " (Attack)" : " (Transition)")
                             : "")
                     << "</a>";
            }
            html << "</div>\n";
        }
        html << "</div>\n";
    }

    // Per-articulation collapsible drilldowns
    html << "<h2>Per-Articulation Drilldowns</h2>\n";
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto& r = rows[i];
        const juce::String dataName = (juce::String::fromUTF8 (r.name.c_str()) + " "
                                       + juce::String::fromUTF8 (r.typeLabel.c_str())).toLowerCase();
        html << "<details class=\"drilldown\" id=\"art-" << i
             << "\" data-drilldown=\"1\" data-name=\"" << escapeHtml (dataName)
             << "\" data-type=\"" << rowFilterType (r)
             << "\" data-flagged=\"" << (rowIsFlagged (r) ? "1" : "0")
             << "\" data-cs=\"" << (isConSordinoName (r.name) ? "1" : "0") << "\">\n"
             << "<summary>"
             << "<span>" << escapeHtmlStd (r.name) << "</span>"
             << "<span class=\"badge badge-type\">" << escapeHtmlStd (r.typeLabel) << "</span>";
        if (r.art.roundRobin.has_value() && r.art.roundRobin->count > 0)
        {
            if (r.art.roundRobinTransition.has_value() && r.art.roundRobinTransition->count > 0)
            {
                html << "<span class=\"badge badge-type\">RR " << r.art.roundRobin->count
                     << "&#215; attack &#183; " << r.art.roundRobinTransition->count
                     << "&#215; transition</span>";
            }
            else
            {
                html << "<span class=\"badge badge-type\">RR " << r.art.roundRobin->count << "x</span>";
            }
        }
        if (r.stats.n > 0)
        {
            html << "<span class=\"delay-val\">"
                 << escapeHtml (fmtDelay (r.recommendation.recommendedTrackDelayMs)) << "</span>";
            if (r.recommendation.headlineBasis == HeadlineBasis::PrimaryVelocityZone
                && r.recommendation.headlineZoneMinVelocity.has_value()
                && r.recommendation.headlineZoneMaxVelocity.has_value())
            {
                html << "<span class=\"badge badge-zone\">zone v"
                     << *r.recommendation.headlineZoneMinVelocity << "&#8211;"
                     << *r.recommendation.headlineZoneMaxVelocity << "</span>"
                     << "<span class=\"pooled-ref\">(pooled "
                     << escapeHtml (fmtDelay (r.recommendation.pooledTrackDelayMs)) << ")</span>";
            }
            if (r.chosenDelayMs.has_value())
                html << "<span class=\"delay-chosen\">(chosen "
                     << escapeHtml (fmtDelay (*r.chosenDelayMs)) << ")</span>";
            html << "<span class=\"summary-spacer\">IQR " << fmt1 (r.stats.iqr())
                 << " ms &#8226; SD &#177;" << fmt1 (r.stats.sd)
                 << " ms &#8226; ";
            if (r.aggregate.repetitionsDeduplicated)
                html << "N=" << r.aggregate.uniqueN << " unique (" << r.aggregate.totalN << " renders)";
            else
                html << "N=" << r.stats.n;
            html << "</span>";
        }
        else
        {
            html << "<span class=\"summary-spacer\">No measured cells</span>";
        }
        html << "</summary>\n<div class=\"drill-body\">\n";

        if (r.stats.n == 0)
        {
            html << "<p class=\"sub\">No valid measurements recorded for this articulation.</p>\n"
                 << "</div>\n</details>\n";
            continue;
        }

        // Stats strip
        html << "<div class=\"stats-strip\">\n";
        if (r.art.roundRobin.has_value() && r.art.roundRobin->count > 0)
        {
            const auto& ord = r.art.roundRobin->ordering;
            if (r.art.roundRobinTransition.has_value() && r.art.roundRobinTransition->count > 0)
            {
                html << "  <span>Round Robins: <strong>RR " << r.art.roundRobin->count
                     << (r.art.roundRobin->hitMaxWithoutStrike ? "+" : "") << "&#215; attack &#183; "
                     << r.art.roundRobinTransition->count
                     << (r.art.roundRobinTransition->hitMaxWithoutStrike ? "+" : "")
                     << "&#215; transition</strong></span>\n";
            }
            else
            {
                html << "  <span>Round Robins: <strong>" << r.art.roundRobin->count
                     << (r.art.roundRobin->hitMaxWithoutStrike ? "+" : "") << "x"
                     << ((! ord.empty() && ord != "inconclusive")
                             ? (" (" + escapeHtmlStd (ord).toStdString() + ")")
                             : "")
                     << "</strong></span>\n";
            }
        }
        html << "  <span>Median: <strong>" << fmt1 (r.stats.median) << " ms</strong></span>\n"
             << "  <span class=\"detail-only\">Mean: <strong>" << fmt1 (r.stats.mean) << " ms</strong></span>\n"
             << "  <span class=\"detail-only\">SD: <strong>&#177;" << fmt1 (r.stats.sd) << " ms</strong></span>\n"
             << "  <span title=\"Interquartile range (middle 50% of notes, p25 to p75). Measures typical note-to-note spread while ignoring extreme outliers.\">IQR: <strong>" << fmt1 (r.stats.iqr()) << " ms</strong> ("
             << fmt1 (r.stats.q1) << "&#8211;" << fmt1 (r.stats.q3) << ")</span>\n"
             << "  <span>p10&#8211;p90: <strong>" << fmt1 (r.stats.p10) << "&#8211;"
             << fmt1 (r.stats.p90) << " ms</strong></span>\n"
             << "  <span class=\"detail-only\">Min&#8211;Max: <strong>" << fmt1 (r.stats.minVal) << "&#8211;"
             << fmt1 (r.stats.maxVal) << " ms</strong></span>\n"
             << "  <span title=\"95% confidence interval for the median onset delay. Narrower means a more precise estimate.\">95% CI: <strong>" << fmt1 (r.aggregate.overallCi95LowMs) << "&#8211;"
             << fmt1 (r.aggregate.overallCi95HighMs) << " ms</strong></span>\n";
        if (r.rrMedianIqrMs.has_value())
        {
            html << "  <span class=\"detail-only\" title=\"Timing variation across repeated hits of the exact same note (round-robin variation).\">RR Jitter (" << r.rrGroupCount << " groups): <strong>IQR "
                 << fmt1 (*r.rrMedianIqrMs) << " ms, SD &#177;"
                 << fmt1 (r.rrMedianSdMs.value_or (0.0)) << " ms</strong></span>\n";
        }
        if (r.manualAnchorCount > 0 && r.manualAnchorMeanMs.has_value())
        {
            html << "  <span>Manual anchors (" << r.manualAnchorCount << "): <strong>"
                 << fmt1 (*r.manualAnchorMeanMs) << " ms</strong></span>\n";
        }
        if (r.aggregate.medianTimeToSilenceMs.has_value())
        {
            html << "  <span>Release tail: <strong>"
                 << fmt1 (*r.aggregate.medianTimeToSilenceMs) << " ms</strong></span>\n";
        }
        if (r.aggregate.medianPitchConfidence.has_value())
        {
            html << "  <span class=\"detail-only\" title=\"How clearly a single pitch could be tracked after the attack (0 = noisy/ensemble, 1 = clean solo pitch). Used to judge pitch-based legato detectors (YIN pitch confidence).\">Pitch clarity (YIN): <strong>"
                 << juce::String::formatted ("%.2f", *r.aggregate.medianPitchConfidence)
                 << "</strong></span>\n";
        }
        if (! r.aggregate.stratificationLabel.empty())
        {
            html << "  <span class=\"detail-only\" title=\"How notes are grouped into comparable sets (e.g. same velocity and interval) before checking for outliers, so slow portamentos or wide leaps are not falsely flagged. (Statistical stratification scheme.)\">Grouped by: <strong>"
                 << escapeHtmlStd (r.aggregate.stratificationLabel)
                 << "</strong></span>\n";
        }
        if (r.aggregate.overallOutlierCount > 0 || r.aggregate.pooledOutlierCountForReference > 0)
        {
            html << "  <span class=\"detail-only\" title=\"Unusual notes excluded from the summary because they sit far from comparable notes in their group. The pooled count shows how many would be flagged if all velocities and intervals were lumped together.\">Outliers: <strong>" << r.aggregate.overallOutlierCount
                 << "</strong> (within-group; pooled: "
                 << r.aggregate.pooledOutlierCountForReference << ")</span>\n";
        }
        if (! r.isLegatoAttack)
        {
            if (const auto aIt = adaptiveStatesByName.find (r.name);
                aIt != adaptiveStatesByName.end())
            {
                const auto& ast = aIt->second;
                const int plannedReps = ast.plannedRepetitions > 0
                                            ? ast.plannedRepetitions
                                            : r.art.repetitionsOverride.value_or (projDefaultReps);
                if (ast.decision == measure::RepDecision::Reduced)
                {
                    html << "  <span class=\"detail-only\">Repetitions: <strong>" << plannedReps
                         << " planned &#8594; 1 effective</strong> (pilot "
                         << ast.pilotIdentical << "/" << ast.pilotSeen << " identical, "
                         << ast.spotChecks << " spot checks OK)</span>\n";
                }
                else if (ast.decision == measure::RepDecision::Reverted)
                {
                    html << "  <span class=\"detail-only\">Repetitions: <strong>reduced after pilot, reverted at burst "
                         << ast.revertedAtBurst << "</strong> ("
                         << ast.pruned << " cells pruned before revert)</span>\n";
                }
            }
        }
        html << "</div>\n";

        if (! r.suggestions.empty())
        {
            html << "<div class=\"suggestions detail-only\">\n<h3>Suggestions</h3>\n<ul>\n";
            for (const auto& sg : r.suggestions)
            {
                const char* cls = "sugg-info";
                if (sg.severity == SuggestionSeverity::Warn)
                    cls = "sugg-warn";
                else if (sg.severity == SuggestionSeverity::Suggest)
                    cls = "sugg-suggest";

                html << "  <li class=\"" << cls << "\">"
                     << "<span class=\"sugg-title\">" << escapeHtmlStd (sg.title) << "</span>";
                if (sg.autoApplicable)
                    html << "<span class=\"badge badge-auto\">auto-applicable</span>";
                html << "<span class=\"sugg-detail\">" << escapeHtmlStd (sg.detail) << "</span>";

                if (! sg.cellIds.empty())
                {
                    html << "<ul class=\"sugg-cells\">\n";
                    for (const auto& cid : sg.cellIds)
                    {
                        html << "    <li>";
                        if (const auto parsed = measure::parseCellId (cid); parsed.has_value())
                        {
                            if (parsed->startNote.has_value())
                                html << escapeHtml (noteName (*parsed->startNote)) << "&#8594;";
                            html << escapeHtml (noteName (parsed->note))
                                 << " &#183; v" << parsed->velocity;
                            if (parsed->cc1.has_value() && *parsed->cc1 >= 0)
                                html << " &#183; CC1=" << *parsed->cc1;
                            html << " &#8212; ";
                        }
                        html << "<code>" << escapeHtmlStd (cid) << "</code>";
                        if (const auto evIt = sg.evidence.find (cid); evIt != sg.evidence.end())
                            html << " <span class=\"sub\" style=\"display:inline\">("
                                 << escapeHtmlStd (evIt->second) << ")</span>";
                        html << "</li>\n";
                    }
                    html << "  </ul>";
                }
                html << "</li>\n";
            }
            html << "</ul>\n</div>\n";
        }

        if (! r.recommendation.warnings.empty())
        {
            html << "<ul class=\"warn-list detail-only\">\n";
            for (const auto& w : r.recommendation.warnings)
                html << "  <li>" << escapeHtmlStd (w) << "</li>\n";
            html << "</ul>\n";
        }

        if (r.aggregate.zoneComparisons.size() >= 2)
        {
            html << "<div class=\"zone-card\">\n<h3>Velocity zones</h3>\n"
                 << "<table><thead><tr>"
                 << "<th>Zone</th><th class=\"num\" title=\"MIDI velocity value(s) actually sampled inside this zone.\">Sampled</th>"
                 << "<th class=\"num\">Median</th>"
                 << "<th class=\"num\" title=\"95% confidence interval for this zone's median onset delay.\">95% CI</th>"
                 << "<th class=\"num\" title=\"How much the timing varies from note to note when playing similar notes (same interval/CC1) in this velocity zone. Used to judge whether another zone is truly different or just noisy. (Outlier-resistant spread: median within-stratum MADn, 1.4826 x MAD.)\">Typical spread</th>"
                 << "<th class=\"num\" title=\"Difference in median onset delay compared to the primary (main playing) velocity zone.\">Gap to primary</th>"
                 << "<th title=\"Whether this zone behaves like the main zone, differs moderately, or behaves like a distinct articulation (e.g. portamento) and is excluded from the headline delay.\">Status</th>"
                 << "</tr></thead><tbody>\n";
            for (const auto& zc : r.aggregate.zoneComparisons)
            {
                const bool isDist = (zc.distinctness == ZoneDistinctness::Distinct);
                html << "<tr" << (isDist ? " class=\"zone-distinct\"" : "") << "><td>";
                if (zc.minVelocity > 0 && zc.maxVelocity > zc.minVelocity)
                    html << "v" << zc.minVelocity << "&#8211;" << zc.maxVelocity;
                else
                    html << "v" << zc.velocity;
                html << "</td><td class=\"num\">";
                if (! zc.sampledVelocities.empty())
                {
                    for (std::size_t vi = 0; vi < zc.sampledVelocities.size(); ++vi)
                    {
                        if (vi > 0) html << ", ";
                        html << "v" << zc.sampledVelocities[vi];
                    }
                }
                else
                {
                    html << "v" << zc.velocity;
                }
                html << "</td>"
                     << "<td class=\"num\">" << fmt1 (zc.medianMs) << " ms</td>"
                     << "<td class=\"num\">" << fmt1 (zc.ci95LowMs) << "&#8211;" << fmt1 (zc.ci95HighMs) << " ms</td>"
                     << "<td class=\"num\">" << fmt1 (zc.madnMs) << " ms</td>"
                     << "<td class=\"num\">"
                     << (zc.isPrimary ? juce::String ("&#8212;") : (fmt1 (zc.gapToPrimaryMs) + " ms"))
                     << "</td><td>";
                if (zc.isPrimary)
                    html << "<span class=\"badge badge-zone\">primary</span>";
                else if (isDist)
                {
                    const bool isTrans = (r.type == schemas::ArticulationType::Legato && ! r.isLegatoAttack);
                    html << "<span class=\"badge badge-out\">distinct</span> "
                         << "<span class=\"sub\" style=\"display:inline\">"
                         << (isTrans
                                 ? "behaves like a different transition type (e.g. portamento); excluded from the headline"
                                 : "behaves like a different attack layer; excluded from the headline")
                         << "</span>";
                }
                else if (zc.distinctness == ZoneDistinctness::Differs)
                    html << "<span class=\"badge badge-type\">differs</span>";
                else
                    html << "&#8212;";
                html << "</td></tr>\n";
            }
            html << "</tbody></table>\n</div>\n";
        }

        std::map<int, std::vector<double>> byVel;
        std::map<int, std::vector<double>> byCc1;
        for (const auto& obs : r.observations)
        {
            if (obs.isOutlier)
                continue;
            byVel[obs.velocity].push_back (obs.ms);
            if (obs.cc1.has_value() && *obs.cc1 >= 0)
                byCc1[*obs.cc1].push_back (obs.ms);
        }

        const bool isVelStratified = (r.recommendation.velocityTiered
                                      || r.type == schemas::ArticulationType::Legato)
                                     && byVel.size() >= 2;
        const bool isCc1Stratified = byCc1.size() >= 2;

        std::vector<std::optional<int>> velChoices { std::nullopt };
        if (isVelStratified)
            for (const auto& [v, _] : byVel)
                velChoices.push_back (v);

        std::vector<std::optional<int>> cc1Choices { std::nullopt };
        if (isCc1Stratified)
            for (const auto& [c, _] : byCc1)
                cc1Choices.push_back (c);

        const auto* rowZones = findVelocityZones (r);
        // Check if any detected velocity zone contains 2+ sampled velocities
        // (e.g. Legato Attack with v82 and v114 both inside v65-127).  When so,
        // disambiguate per-velocity pills and chart labels as `v65–127@82`.
        bool anyVelZoneMultiSampled = false;
        if (rowZones != nullptr && rowZones->size() >= 2)
        {
            for (const auto& z : *rowZones)
            {
                int inZone = 0;
                for (const auto& [v, _] : byVel)
                    if (v >= z.minVelocity && v <= z.maxVelocity)
                        ++inZone;
                if (inZone >= 2)
                {
                    anyVelZoneMultiSampled = true;
                    break;
                }
            }
        }
        if (isVelStratified || isCc1Stratified)
        {
            html << "<div class=\"vel-filter-bar\" data-vel-drill=\"art-" << i << "\">\n";
            if (isVelStratified)
            {
                html << "  <span class=\"vel-filter-label\">Velocity:</span>\n"
                     << "  <button type=\"button\" class=\"pill active\" data-vel=\"all\">All</button>\n";
                for (const auto& [v, vals] : byVel)
                {
                    const auto st = computeBasicStats (vals);
                    const int velRec = -static_cast<int> (std::lround (st.median));
                    const auto tip = formatVelocityTooltip (v, rowZones, anyVelZoneMultiSampled);
                    html << "  <button type=\"button\" class=\"pill\" data-vel=\"" << v
                         << "\" title=\"" << escapeHtmlStd (tip) << "\">"
                         << escapeHtmlStd (formatVelocityLabel (v, rowZones, anyVelZoneMultiSampled))
                         << " (" << escapeHtml (fmtDelay (velRec)) << ")</button>\n";
                }
            }
            if (isVelStratified && isCc1Stratified)
                html << "  <span class=\"vel-filter-sep\"></span>\n";
            if (isCc1Stratified)
            {
                const auto* rowCzProf = findCc1ZoneProfile (r);
                html << "  <span class=\"vel-filter-label\">CC1:</span>\n"
                     << "  <button type=\"button\" class=\"pill active\" data-cc1=\"all\">All</button>\n";
                for (const auto& [c, vals] : byCc1)
                {
                    const auto st = computeBasicStats (vals);
                    const int cc1Rec = -static_cast<int> (std::lround (st.median));
                    html << "  <button type=\"button\" class=\"pill\" data-cc1=\"" << c
                         << "\">" << escapeHtmlStd (formatCc1Label (c, rowCzProf))
                         << " (" << escapeHtml (fmtDelay (cc1Rec)) << ")</button>\n";
                }
            }
            html << "</div>\n";
        }

        html << "<div class=\"drill-grid\">\n";

        auto sliceSuffix = [&] (std::optional<int> vc, std::optional<int> cc) -> juce::String
        {
            juce::StringArray parts;
            if (isVelStratified)
                parts.add (vc.has_value() ? ("v" + juce::String (*vc)) : juce::String ("Velocity: all"));
            if (isCc1Stratified)
                parts.add (cc.has_value() ? ("CC1=" + juce::String (*cc)) : juce::String ("CC1: all"));
            return parts.isEmpty() ? juce::String() : (" (" + parts.joinIntoString (", ") + ")");
        };

        // 1. Pitch dependence (stratified by Velocity x CC1 when applicable)
        std::map<int, std::vector<double>> byPitch;
        for (const auto& obs : r.observations)
            if (! obs.isOutlier)
                byPitch[obs.note].push_back (obs.ms);

        if (byPitch.size() >= 2)
        {
            html << "<div>\n";
            if (isVelStratified || isCc1Stratified)
            {
                for (const auto& vc : velChoices)
                {
                    for (const auto& cc : cc1Choices)
                    {
                        std::map<int, std::vector<double>> byPitchSlice;
                        for (const auto& obs : r.observations)
                        {
                            if (obs.isOutlier)
                                continue;
                            if (vc.has_value() && obs.velocity != *vc)
                                continue;
                            if (cc.has_value() && (! obs.cc1.has_value() || *obs.cc1 != *cc))
                                continue;
                            byPitchSlice[obs.note].push_back (obs.ms);
                        }
                        const juce::String velAttr = vc.has_value() ? juce::String (*vc) : juce::String ("all");
                        const juce::String cc1Attr = cc.has_value() ? juce::String (*cc) : juce::String ("all");
                        const bool isDefault = ! vc.has_value() && ! cc.has_value();
                        html << "<div class=\"vel-pane\" data-vel-pane=\"" << velAttr
                             << "\" data-cc1-pane=\"" << cc1Attr << "\""
                             << (isDefault ? "" : " hidden") << ">\n"
                             << "<h3>Pitch Dependence" << sliceSuffix (vc, cc) << "</h3>\n"
                             << renderPitchDependenceInner (byPitchSlice)
                             << "</div>\n";
                    }
                }
            }
            else
            {
                html << "<h3>Pitch Dependence</h3>\n"
                     << renderPitchDependenceInner (byPitch);
            }
            html << "</div>\n";
        }

        // 2. Velocity dependence (sliced by CC1 when CC1 is stratified)
        if (byVel.size() >= 2)
        {
            auto renderVelTable = [&] (std::optional<int> cc1Filter) -> juce::String
            {
                std::map<int, std::vector<double>> m;
                for (const auto& obs : r.observations)
                {
                    if (obs.isOutlier)
                        continue;
                    if (cc1Filter.has_value() && (! obs.cc1.has_value() || *obs.cc1 != *cc1Filter))
                        continue;
                    m[obs.velocity].push_back (obs.ms);
                }
                if (m.empty())
                    return "<p class=\"sub\">No cells in this slice.</p>\n";
                std::vector<std::pair<juce::String, BasicStats>> velGroups;
                for (const auto& [v, vals] : m)
                    velGroups.emplace_back (juce::String::fromUTF8 (
                                                formatVelocityLabel (v, rowZones, anyVelZoneMultiSampled).c_str()),
                                            computeBasicStats (vals));
                juce::String out;
                out << renderGroupedSvg (velGroups, "Delay by velocity")
                    << "<table><thead><tr><th>Velocity</th>"
                    << "<th class=\"num\" title=\"Number of valid inlier cells at this velocity.\">N</th>"
                    << "<th class=\"num\" title=\"Median measured onset delay in milliseconds (50th percentile).\">Median</th>"
                    << "<th class=\"num\" title=\"Interquartile range (p75 minus p25) of valid inlier onsets in milliseconds.\">IQR</th>"
                    << "<th class=\"num\" title=\"Sample standard deviation of valid inlier onset delays in milliseconds.\">SD</th>"
                    << "<th class=\"num\" title=\"Recommended DAW negative track delay (-round(median onset)) for this velocity.\">Rec.</th>"
                    << "</tr></thead><tbody>\n";
                for (const auto& [v, vals] : m)
                {
                    const auto st = computeBasicStats (vals);
                    const int rec = -static_cast<int> (std::round (st.median));
                    const auto tip = formatVelocityTooltip (v, rowZones, anyVelZoneMultiSampled);
                    out << "<tr><td title=\"" << escapeHtmlStd (tip) << "\">"
                        << escapeHtmlStd (formatVelocityLabel (v, rowZones, anyVelZoneMultiSampled)) << "</td>"
                        << "<td class=\"num\">" << st.n << "</td>"
                        << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
                        << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
                        << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td>"
                        << "<td class=\"num delay-val\">" << escapeHtml (fmtDelay (rec)) << "</td></tr>\n";
                }
                out << "</tbody></table>\n";
                return out;
            };

            html << "<div>\n";
            if (isCc1Stratified)
            {
                for (const auto& cc : cc1Choices)
                {
                    const juce::String cc1Attr = cc.has_value() ? juce::String (*cc) : juce::String ("all");
                    const juce::String cc1Hdr  = cc.has_value()
                                                     ? (" (CC1=" + juce::String (*cc) + ")")
                                                     : juce::String (" (CC1: all)");
                    html << "<div class=\"vel-pane\" data-vel-pane=\"any\" data-cc1-pane=\"" << cc1Attr << "\""
                         << (! cc.has_value() ? "" : " hidden") << ">\n"
                         << "<h3>Velocity Dependence" << cc1Hdr << "</h3>\n"
                         << renderVelTable (cc)
                         << "</div>\n";
                }
            }
            else
            {
                html << "<h3>Velocity Dependence</h3>\n"
                     << renderVelTable (std::nullopt);
            }
            html << "</div>\n";
        }

        // 2a. CC1 dependence (sliced by Velocity when Velocity is stratified)
        if (byCc1.size() >= 2)
        {
            auto renderCc1Table = [&] (std::optional<int> velFilter) -> juce::String
            {
                std::map<int, std::vector<double>> m;
                for (const auto& obs : r.observations)
                {
                    if (obs.isOutlier || ! obs.cc1.has_value() || *obs.cc1 < 0)
                        continue;
                    if (velFilter.has_value() && obs.velocity != *velFilter)
                        continue;
                    m[*obs.cc1].push_back (obs.ms);
                }
                if (m.empty())
                    return "<p class=\"sub\">No cells in this slice.</p>\n";
                const auto* rowCzProf = findCc1ZoneProfile (r);
                std::vector<std::pair<juce::String, BasicStats>> cc1Groups;
                for (const auto& [c, vals] : m)
                    cc1Groups.emplace_back (juce::String::fromUTF8 (formatCc1Label (c, rowCzProf).c_str()),
                                            computeBasicStats (vals));
                juce::String out;
                out << renderGroupedSvg (cc1Groups, "Delay by CC1")
                    << "<table><thead><tr><th>CC1</th>"
                    << "<th class=\"num\" title=\"Number of valid inlier cells at this CC1 value.\">N</th>"
                    << "<th class=\"num\" title=\"Median measured onset delay in milliseconds (50th percentile).\">Median</th>"
                    << "<th class=\"num\" title=\"Interquartile range (p75 minus p25) of valid inlier onsets in milliseconds.\">IQR</th>"
                    << "<th class=\"num\" title=\"Sample standard deviation of valid inlier onset delays in milliseconds.\">SD</th>"
                    << "<th class=\"num\" title=\"Recommended DAW negative track delay (-round(median onset)) for this CC1 value.\">Rec.</th>"
                    << "</tr></thead><tbody>\n";
                for (const auto& [c, vals] : m)
                {
                    const auto st = computeBasicStats (vals);
                    const int rec = -static_cast<int> (std::round (st.median));
                    out << "<tr><td>" << escapeHtmlStd (formatCc1Label (c, rowCzProf)) << "</td>"
                        << "<td class=\"num\">" << st.n << "</td>"
                        << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
                        << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
                        << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td>"
                        << "<td class=\"num delay-val\">" << escapeHtml (fmtDelay (rec)) << "</td></tr>\n";
                }
                out << "</tbody></table>\n";
                return out;
            };

            html << "<div>\n";
            if (isVelStratified)
            {
                for (const auto& vc : velChoices)
                {
                    const juce::String velAttr = vc.has_value() ? juce::String (*vc) : juce::String ("all");
                    const juce::String velHdr  = vc.has_value()
                                                     ? (" (v" + juce::String (*vc) + ")")
                                                     : juce::String (" (Velocity: all)");
                    html << "<div class=\"vel-pane\" data-vel-pane=\"" << velAttr << "\" data-cc1-pane=\"any\""
                         << (! vc.has_value() ? "" : " hidden") << ">\n"
                         << "<h3>CC1 Dependence" << velHdr << "</h3>\n"
                         << renderCc1Table (vc)
                         << "</div>\n";
                }
            }
            else
            {
                html << "<h3>CC1 Dependence</h3>\n"
                     << renderCc1Table (std::nullopt);
            }
            html << "</div>\n";
        }

        // 2b. Velocity-Zone Boundary Probe step-chart (when velocity_zones.yaml has a profile)
        measure::VelocityZoneProfile attackVzScratch;
        const measure::VelocityZoneProfile* vzProf = nullptr;
        if (r.isLegatoAttack)
        {
            if (const auto* rawProf = findRawVelocityZoneProfile (r);
                rawProf != nullptr && (! rawProf->attackZones.empty() || ! rawProf->attackPoints.empty()))
            {
                attackVzScratch.articulationKey  = rawProf->articulationKey;
                attackVzScratch.articulationName = rawProf->articulationName;
                attackVzScratch.probeNote        = rawProf->startNote;
                attackVzScratch.startNote        = rawProf->startNote;
                attackVzScratch.points           = rawProf->attackPoints;
                attackVzScratch.zones            = rawProf->attackZones;
                vzProf                           = &attackVzScratch;
            }
        }
        else
        {
            vzProf = findVelocityZoneProfile (r);
        }
        if (vzProf != nullptr && (! vzProf->zones.empty() || ! vzProf->points.empty()))
        {
            const auto stepSvg = renderVelocityZoneStepSvg (*vzProf);
            if (stepSvg.isNotEmpty())
            {
                html << "<div>\n<h3>Velocity-Zone Boundary Probe</h3>\n";
                juce::String probeMeta;
                if (vzProf->startNote != vzProf->probeNote)
                    probeMeta << "Probed " << escapeHtml (noteName (vzProf->startNote))
                              << "&#8594;" << escapeHtml (noteName (vzProf->probeNote));
                else
                    probeMeta << "Probed " << escapeHtml (noteName (vzProf->probeNote));
                if (! vzProf->zones.empty())
                    probeMeta << " &#8226; " << static_cast<int> (vzProf->zones.size())
                              << (vzProf->zones.size() == 1 ? " zone detected" : " zones detected");
                html << "<p class=\"sub\" style=\"margin:0 0 6px\">" << probeMeta << "</p>\n";

                if (vzProf->zones.size() >= 2 && ! vzProf->points.empty())
                {
                    bool   checkedAnyZone = false;
                    double maxWithinRange = 0.0;
                    for (const auto& z : vzProf->zones)
                    {
                        double zMin = std::numeric_limits<double>::infinity();
                        double zMax = -std::numeric_limits<double>::infinity();
                        int    cnt  = 0;
                        for (const auto& pt : vzProf->points)
                        {
                            if (pt.valid && std::isfinite (pt.delayMs)
                                && pt.velocity >= z.minVelocity && pt.velocity <= z.maxVelocity)
                            {
                                zMin = std::min (zMin, pt.delayMs);
                                zMax = std::max (zMax, pt.delayMs);
                                ++cnt;
                            }
                        }
                        if (cnt >= 2)
                        {
                            checkedAnyZone = true;
                            maxWithinRange = std::max (maxWithinRange, zMax - zMin);
                        }
                    }
                    if (checkedAnyZone && maxWithinRange <= 5.0)
                    {
                        const bool isTrans = (vzProf->startNote != vzProf->probeNote);
                        html << "<p class=\"sub\" style=\"margin:0 0 6px\">"
                             << "Timing is flat within each zone (discrete velocity-switched layers &#8212; "
                             << "playing softer or harder inside a zone triggers the same "
                             << (isTrans ? "transition" : "attack") << " speed)."
                             << "</p>\n";
                    }
                }
                html << stepSvg;
                if (! vzProf->zones.empty())
                {
                    const auto* rowCzProfForVz = findCc1ZoneProfile (r);
                    auto renderVzZoneTable = [&] (std::optional<int> cc1Filter) -> juce::String
                    {
                        juce::String tbl;
                        if (cc1Filter.has_value())
                            tbl << "<p class=\"sub\" style=\"margin:6px 0 4px\">Full-scale filtered to "
                                << escapeHtmlStd (formatCc1Label (*cc1Filter, rowCzProfForVz)) << "</p>\n";
                        tbl << "<table class=\"probe-table\"><thead><tr><th>Velocity Zone</th>"
                            << "<th class=\"num\" title=\"Onset delay measured on a single pitch/transition during boundary probing (used to find zone splits, not for final delay).\">Probe Delay*</th>"
                            << "<th class=\"num\" title=\"Median onset delay across full-scale measured cells within this velocity zone.\">Full-Scale Median</th>"
                            << "<th class=\"num\" title=\"Recommended DAW negative track delay (-round(full-scale median)) for this velocity zone.\">Rec. Delay</th>"
                            << "</tr></thead><tbody>\n";
                        for (const auto& z : vzProf->zones)
                        {
                            std::vector<double> zoneVals;
                            for (const auto& obs : r.observations)
                            {
                                if (! obs.isOutlier
                                    && obs.velocity >= z.minVelocity
                                    && obs.velocity <= z.maxVelocity
                                    && (! cc1Filter.has_value()
                                        || (obs.cc1.has_value() && *obs.cc1 == *cc1Filter)))
                                {
                                    zoneVals.push_back (obs.ms);
                                }
                            }

                            tbl << "<tr><td>v" << z.minVelocity;
                            if (z.maxVelocity != z.minVelocity)
                                tbl << "&#8211;" << z.maxVelocity;
                            tbl << "</td>"
                                << "<td class=\"num\">" << fmt1 (z.medianDelayMs) << " ms"
                                << "<span class=\"sub\">(" << z.sampleCount << " probed)</span></td>";

                            if (! zoneVals.empty())
                            {
                                const auto zStats = computeBasicStats (zoneVals);
                                const int  rec    = -static_cast<int> (std::lround (zStats.median));
                                tbl << "<td class=\"num\">" << fmt1 (zStats.median) << " ms"
                                    << "<span class=\"sub\">(N=" << zStats.n << ")</span></td>"
                                    << "<td class=\"num delay-val\">" << escapeHtml (fmtDelay (rec)) << "</td></tr>\n";
                            }
                            else
                            {
                                tbl << "<td class=\"num\"><span class=\"sub\">&#8212;</span></td>"
                                    << "<td class=\"num\"><span class=\"sub\">&#8212;</span></td></tr>\n";
                            }
                        }
                        tbl << "</tbody></table>\n";
                        return tbl;
                    };

                    if (isCc1Stratified)
                    {
                        for (const auto& cc : cc1Choices)
                        {
                            const juce::String cc1Attr = cc.has_value() ? juce::String (*cc) : juce::String ("all");
                            html << "<div class=\"vel-pane\" data-vel-pane=\"any\" data-cc1-pane=\"" << cc1Attr << "\""
                                 << (! cc.has_value() ? "" : " hidden") << ">\n"
                                 << renderVzZoneTable (cc)
                                 << "</div>\n";
                        }
                    }
                    else
                    {
                        html << renderVzZoneTable (std::nullopt);
                    }
                    juce::String probePairStr;
                    if (vzProf->startNote != vzProf->probeNote)
                        probePairStr << escapeHtml (noteName (vzProf->startNote))
                                     << "&#8594;" << escapeHtml (noteName (vzProf->probeNote));
                    else
                        probePairStr << escapeHtml (noteName (vzProf->probeNote));
                    html << "<p class=\"sub\" style=\"margin:6px 0 0\">"
                         << "* Probe Delay is measured on a single transition (" << probePairStr
                         << ") to locate velocity-zone boundaries and is not representative of the full pitch/interval range. "
                         << "Rec. Delay is computed from all full-scale measured cells within each velocity zone.</p>\n";
                }
                html << "</div>\n";
            }
        }

        // 2c. CC1-Zone Boundary Probe step-chart (when cc1_zones.yaml has a profile)
        if (const auto* czProf = findCc1ZoneProfile (r);
            czProf != nullptr && (! czProf->zones.empty() || ! czProf->points.empty()))
        {
            const auto stepSvg = renderCc1ZoneStepSvg (*czProf);
            if (stepSvg.isNotEmpty())
            {
                html << "<div>\n<h3>CC1-Zone Boundary Probe</h3>\n";
                juce::String probeMeta;
                if (czProf->startNote != czProf->probeNote)
                    probeMeta << "Probed " << escapeHtml (noteName (czProf->startNote))
                              << "&#8594;" << escapeHtml (noteName (czProf->probeNote));
                else
                    probeMeta << "Probed " << escapeHtml (noteName (czProf->probeNote));
                if (! czProf->zones.empty())
                    probeMeta << " &#8226; " << static_cast<int> (czProf->zones.size())
                              << (czProf->zones.size() == 1 ? " zone detected" : " zones detected");
                html << "<p class=\"sub\" style=\"margin:0 0 6px\">" << probeMeta << "</p>\n"
                     << stepSvg;
                if (! czProf->zones.empty())
                {
                    auto renderCzZoneTable = [&] (std::optional<int> velFilter) -> juce::String
                    {
                        juce::String tbl;
                        if (velFilter.has_value())
                            tbl << "<p class=\"sub\" style=\"margin:6px 0 4px\">Full-scale filtered to "
                                << escapeHtmlStd (formatVelocityLabel (*velFilter, rowZones, anyVelZoneMultiSampled)) << "</p>\n";
                        tbl << "<table class=\"probe-table\"><thead><tr><th>CC1 Zone</th>"
                            << "<th class=\"num\" title=\"Onset delay measured on a single pitch during CC1 boundary probing.\">Probe Delay*</th>"
                            << "<th class=\"num\" title=\"Median onset delay across full-scale measured cells within this CC1 zone.\">Full-Scale Median</th>"
                            << "<th class=\"num\" title=\"Recommended DAW negative track delay (-round(full-scale median)) for this CC1 zone.\">Rec. Delay</th>"
                            << "</tr></thead><tbody>\n";
                        for (const auto& z : czProf->zones)
                        {
                            std::vector<double> zoneVals;
                            for (const auto& obs : r.observations)
                            {
                                if (! obs.isOutlier && obs.cc1.has_value()
                                    && *obs.cc1 >= z.minCc1 && *obs.cc1 <= z.maxCc1
                                    && (! velFilter.has_value() || obs.velocity == *velFilter))
                                {
                                    zoneVals.push_back (obs.ms);
                                }
                            }

                            tbl << "<tr><td>CC1 " << z.minCc1;
                            if (z.maxCc1 != z.minCc1)
                                tbl << "&#8211;" << z.maxCc1;
                            tbl << "</td>"
                                << "<td class=\"num\">" << fmt1 (z.medianDelayMs) << " ms"
                                << "<span class=\"sub\">(" << z.sampleCount << " probed)</span></td>";

                            if (! zoneVals.empty())
                            {
                                const auto zStats = computeBasicStats (zoneVals);
                                const int  rec    = -static_cast<int> (std::lround (zStats.median));
                                tbl << "<td class=\"num\">" << fmt1 (zStats.median) << " ms"
                                    << "<span class=\"sub\">(N=" << zStats.n << ")</span></td>"
                                    << "<td class=\"num delay-val\">" << escapeHtml (fmtDelay (rec)) << "</td></tr>\n";
                            }
                            else
                            {
                                tbl << "<td class=\"num\"><span class=\"sub\">&#8212;</span></td>"
                                    << "<td class=\"num\"><span class=\"sub\">&#8212;</span></td></tr>\n";
                            }
                        }
                        tbl << "</tbody></table>\n";
                        return tbl;
                    };

                    if (isVelStratified)
                    {
                        for (const auto& vc : velChoices)
                        {
                            const juce::String velAttr = vc.has_value() ? juce::String (*vc) : juce::String ("all");
                            html << "<div class=\"vel-pane\" data-vel-pane=\"" << velAttr << "\" data-cc1-pane=\"any\""
                                 << (! vc.has_value() ? "" : " hidden") << ">\n"
                                 << renderCzZoneTable (vc)
                                 << "</div>\n";
                        }
                    }
                    else
                    {
                        html << renderCzZoneTable (std::nullopt);
                    }
                }
                html << "</div>\n";
            }
        }

        // 3. Legato Transition breakdown (Direction & Interval, velocity-stratified when velocityTiered)
        if (r.type == schemas::ArticulationType::Legato && ! r.isLegatoAttack)
        {
            std::map<std::string, std::vector<double>> byDirCheck;
            std::map<int, std::vector<double>>         byIntervalCheck;
            for (const auto& obs : r.observations)
            {
                if (obs.isOutlier)
                    continue;
                if (obs.direction.has_value())
                    byDirCheck[*obs.direction].push_back (obs.ms);
                if (obs.startNote.has_value())
                    byIntervalCheck[std::abs (obs.note - *obs.startNote)].push_back (obs.ms);
            }
            if (byDirCheck.size() >= 2 || byIntervalCheck.size() >= 2)
            {
                html << "<div>\n";
                if (isVelStratified || isCc1Stratified)
                {
                    for (const auto& vc : velChoices)
                    {
                        for (const auto& cc : cc1Choices)
                        {
                            const juce::String velAttr = vc.has_value() ? juce::String (*vc) : juce::String ("all");
                            const juce::String cc1Attr = cc.has_value() ? juce::String (*cc) : juce::String ("all");
                            const bool isDefault = ! vc.has_value() && ! cc.has_value();
                            const bool showCross = isVelStratified && ! vc.has_value();
                            html << "<div class=\"vel-pane\" data-vel-pane=\"" << velAttr
                                 << "\" data-cc1-pane=\"" << cc1Attr << "\""
                                 << (isDefault ? "" : " hidden") << ">\n"
                                 << "<h3>Legato Direction &amp; Interval" << sliceSuffix (vc, cc) << "</h3>\n"
                                 << renderLegatoDirIntervalInner (r.observations, vc, showCross, r.aggregate.perVelocity, cc)
                                 << "</div>\n";
                        }
                    }
                }
                else
                {
                    html << "<h3>Legato Direction &amp; Interval</h3>\n"
                         << renderLegatoDirIntervalInner (r.observations, std::nullopt, false, r.aggregate.perVelocity);
                }
                html << "</div>\n";
            }
        }

        // 4. Largest deviations / Outliers (top 5 cells furthest from their stratum median)
        auto findStratumForObs = [&] (const CellObservation& obs) -> const StratumStats*
        {
            const std::optional<int> absInt = obs.startNote.has_value()
                                                  ? std::optional<int> (std::abs (obs.note - *obs.startNote))
                                                  : std::nullopt;
            const StratumStats* velFallback = nullptr;
            for (const auto& st : r.aggregate.strata)
            {
                if (st.velocity != obs.velocity)
                    continue;
                if (st.absInterval.has_value() && absInt.has_value() && *st.absInterval == *absInt)
                    return &st;
                if (st.cc1.has_value() && obs.cc1.has_value() && *st.cc1 == *obs.cc1)
                    return &st;
                if (! st.absInterval.has_value() && ! st.cc1.has_value())
                    velFallback = &st;
            }
            return velFallback;
        };

        struct RankedObs
        {
            const CellObservation* obs { nullptr };
            std::string            stratumLabel;
            double                 stratumMedian { 0.0 };
            double                 absDelta      { 0.0 };
        };
        std::vector<RankedObs> ranked;
        ranked.reserve (r.observations.size());
        {
            using DevGroupKey = std::tuple<int, int, int, int, int>;
            std::map<DevGroupKey, const CellObservation*> bestPerGroup;
            if (r.aggregate.repetitionsDeduplicated)
            {
                for (const auto& obs : r.observations)
                {
                    const DevGroupKey gk { obs.note, obs.startNote.value_or (-1), obs.velocity,
                                           obs.cc1.value_or (-1), obs.cc11.value_or (-1) };
                    auto it = bestPerGroup.find (gk);
                    if (it == bestPerGroup.end()
                        || (obs.repetition.has_value()
                            && (! it->second->repetition.has_value()
                                || *obs.repetition < *it->second->repetition)))
                    {
                        bestPerGroup[gk] = &obs;
                    }
                }
            }
            auto addCandidate = [&] (const CellObservation* obs)
            {
                const auto* st = findStratumForObs (*obs);
                const double sMed = (st != nullptr) ? st->medianMs : r.stats.median;
                const std::string sLbl = (st != nullptr) ? st->label : ("v" + std::to_string (obs->velocity));
                ranked.push_back ({ obs, sLbl, sMed, std::abs (obs->ms - sMed) });
            };
            if (r.aggregate.repetitionsDeduplicated)
            {
                for (const auto& [gk, obs] : bestPerGroup)
                    addCandidate (obs);
            }
            else
            {
                for (const auto& obs : r.observations)
                    addCandidate (&obs);
            }
        }
        std::sort (ranked.begin(), ranked.end(),
                   [] (const RankedObs& a, const RankedObs& b)
                   {
                       return a.absDelta > b.absDelta;
                   });
        const std::size_t showN = std::min<std::size_t> (5, ranked.size());
        if (showN > 0)
        {
            html << "<div class=\"drill-full\">\n<h3>Largest Deviations from Median</h3>\n"
                 << "<table><thead><tr><th>Cell</th><th>Note</th>"
                 << "<th title=\"Comparable group of notes (same velocity and interval/CC1) that this note is compared against. (Statistical stratum.)\">Group</th>"
                 << "<th class=\"num\" title=\"Typical (median) onset delay of the other comparable notes in this group, excluding outliers. (Within-stratum inlier median.)\">Group median</th>"
                 << "<th class=\"num\" title=\"Detected onset delay in milliseconds for this individual cell.\">Measured</th>"
                 << "<th class=\"num\" title=\"Signed difference between this cell's measured onset and its group median.\">Delta</th>"
                 << "</tr></thead><tbody>\n";
            for (std::size_t k = 0; k < showN; ++k)
            {
                const auto& item = ranked[k];
                const auto* obs  = item.obs;
                const double delta = obs->ms - item.stratumMedian;
                juce::String nStr = noteName (obs->note);
                if (obs->startNote.has_value())
                    nStr = noteName (*obs->startNote) + "&#8594;" + nStr;
                html << "<tr><td>" << escapeHtmlStd (obs->cellId)
                     << (obs->isOutlier ? "<span class=\"badge badge-out\">outlier</span>" : "")
                     << "</td><td>" << nStr << "</td>"
                     << "<td>" << escapeHtmlStd (item.stratumLabel) << "</td>"
                     << "<td class=\"num\">" << fmt1 (item.stratumMedian) << " ms</td>"
                     << "<td class=\"num\">" << fmt1 (obs->ms) << " ms</td>"
                     << "<td class=\"num\">" << (delta >= 0.0 ? "+" : "") << fmt1 (delta)
                     << " ms</td></tr>\n";
            }
            html << "</tbody></table>\n</div>\n";
        }

        html << "</div>\n"  // drill-grid
             << "</div>\n</details>\n";
    }

    // Methodology & provenance appendix
    html << "<h2>Methodology &amp; Provenance</h2>\n"
         << "<details class=\"drilldown\">\n"
         << "<summary>Measurement &amp; Analysis Configuration</summary>\n"
         << "<div class=\"drill-body\">\n"
         << "<div class=\"stats-strip\">\n"
         << "  <span>Run folder: <strong>" << escapeHtml (runDir.getFullPathName()) << "</strong></span>\n"
         << "  <span>Warmup skipped: <strong>" << warmupSkipped << "</strong></span>\n"
         << "  <span>Failed cells: <strong>" << failedCells << "</strong></span>\n"
         << "</div>\n"
         << "<p class=\"sub\">Recommended Track Delay is computed as &minus;round(median inlier onset ms). "
         << "IQR (p75 &minus; p25) and sample SD (&plusmn;) summarize inlier spread after MAD/Tukey outlier filtering.</p>\n"
         << "</div>\n</details>\n";

    html << "<footer class=\"report-footer\">Generated by "
         << "<a href=\"https://github.com/battre/VSTDelayEstimator\" target=\"_blank\" rel=\"noopener\">"
         << "https://github.com/battre/VSTDelayEstimator</a></footer>\n"
         << "</div>\n"
         << renderReportScript (project.name().toStdString(), cheatsheetClusters, legatoPairs, rows)
         << "</body>\n</html>\n";
    return html;
}

}  // namespace html_report_detail
}  // namespace

juce::String generateHtmlReport (const project::Project&  project,
                                 const juce::File&        runDir,
                                 const HtmlReportOptions& opts)
{
    return html_report_detail::buildReportHtml (project, runDir, opts, nullptr, nullptr);
}

HtmlReportResult writeHtmlReport (const project::Project&  project,
                                  const juce::File&        runDir,
                                  const juce::File&        outputFile,
                                  const HtmlReportOptions& opts)
{
    HtmlReportResult res;
    res.outputFile = outputFile;

    if (! runDir.isDirectory())
    {
        res.errorMessage = "Run directory does not exist: " + runDir.getFullPathName();
        return res;
    }

    const auto html = html_report_detail::buildReportHtml (
        project, runDir, opts, &res.articulationRowCount, &res.totalCellsIncluded);

    if (const auto parent = outputFile.getParentDirectory(); ! parent.exists())
        parent.createDirectory();

    juce::TemporaryFile tmp (outputFile);
    if (! tmp.getFile().replaceWithText (html, false, false, "\n"))
    {
        res.errorMessage = "Could not write temporary report file for: " + outputFile.getFullPathName();
        return res;
    }
    if (! tmp.overwriteTargetFileWithTemporary())
    {
        res.errorMessage = "Could not move report into place: " + outputFile.getFullPathName();
        return res;
    }

    res.ok = true;
    return res;
}

}  // namespace vstdelayest::analysis
