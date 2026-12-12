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
#include "Recommend.h"
#include "../io/YamlIO.h"
#include "../measure/Cell.h"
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
    std::optional<double>      pitchConfidence;
    std::optional<double>      timeToSilenceMs;
    bool                       isOutlier { false };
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
    std::vector<CellObservation> observations;
    ArticulationAggregate     aggregate;
    Recommendation            recommendation;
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

struct ReadCellFeatures
{
    std::map<std::string, double> onsetByDetector;
    std::map<std::string, double> sustainOnsetByDetector;
    std::map<std::string, double> legatoOnsetByDetector;
    std::optional<double>         threshold;
    std::optional<double>         peak;
    std::optional<double>         ninetyPct;
    std::optional<double>         pitch;
    std::optional<double>         peakDbfs;
    std::optional<double>         timeToSilenceMs;
    std::optional<double>         pitchConfidence;
    std::optional<double>         manualAnchorMs;
    std::optional<double>         manualAttackAnchorMs;
};

std::optional<ReadCellFeatures> loadCellFeatures (const juce::File& file)
{
    try
    {
        const auto root = io::YamlIO::load (file);
        const auto m    = root["metrics"];
        if (! m)
            return std::nullopt;
        ReadCellFeatures r;
        if (m["time_to_threshold_ms"])     r.threshold       = m["time_to_threshold_ms"].as<double>();
        if (m["time_to_peak_ms"])          r.peak            = m["time_to_peak_ms"].as<double>();
        if (m["time_to_90pct_sustain_ms"]) r.ninetyPct       = m["time_to_90pct_sustain_ms"].as<double>();
        if (m["time_to_pitch_arrival_ms"]) r.pitch           = m["time_to_pitch_arrival_ms"].as<double>();
        if (m["peak_dbfs"])                r.peakDbfs        = m["peak_dbfs"].as<double>();
        if (m["time_to_silence_ms"])       r.timeToSilenceMs = m["time_to_silence_ms"].as<double>();
        if (m["post_attack_pitch_confidence"])
            r.pitchConfidence = m["post_attack_pitch_confidence"].as<double>();

        if (auto onset = m["onset_ms"]; onset && onset.IsMap())
            for (auto it = onset.begin(); it != onset.end(); ++it)
                r.onsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());
        if (auto sus = m["sustain_onset_ms"]; sus && sus.IsMap())
            for (auto it = sus.begin(); it != sus.end(); ++it)
                r.sustainOnsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());
        if (auto leg = m["legato_onset_ms"]; leg && leg.IsMap())
            for (auto it = leg.begin(); it != leg.end(); ++it)
                r.legatoOnsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());

        if (root["manual_anchor_ms"])
            r.manualAnchorMs = root["manual_anchor_ms"].as<double>();
        if (root["manual_attack_anchor_ms"])
            r.manualAttackAnchorMs = root["manual_attack_anchor_ms"].as<double>();
        return r;
    }
    catch (...)
    {
        return std::nullopt;
    }
}

std::optional<double> pickMetric (const schemas::Articulation& art,
                                  bool isLegatoAttack,
                                  const ReadCellFeatures& f,
                                  const HtmlReportOptions& opts)
{
    if (f.peakDbfs.has_value() && *f.peakDbfs < schemas::kSilentCellFloorDbfs)
        return std::nullopt;

    if (isLegatoAttack)
    {
        const std::string det = ! opts.sustainDetectorOverride.empty()
                                    ? opts.sustainDetectorOverride
                                    : (art.sustainOnset.has_value() && ! art.sustainOnset->kind.empty()
                                           ? art.sustainOnset->kind
                                           : std::string (schemas::kDefaultSustainOnsetDetector));
        if (auto it = f.sustainOnsetByDetector.find (det); it != f.sustainOnsetByDetector.end())
            return it->second;
        if (! f.sustainOnsetByDetector.empty())
            return f.sustainOnsetByDetector.begin()->second;
        return std::nullopt;
    }

    using T = schemas::ArticulationType;
    switch (art.type)
    {
        case T::Short:
        {
            const std::string det = ! opts.shortDetectorOverride.empty()
                                        ? opts.shortDetectorOverride
                                        : (art.shortOnset.has_value() && ! art.shortOnset->kind.empty()
                                               ? art.shortOnset->kind
                                               : std::string (schemas::kDefaultShortOnsetDetector));
            if (auto it = f.onsetByDetector.find (det); it != f.onsetByDetector.end())
                return it->second;
            if (f.peak.has_value())      return f.peak;
            if (f.threshold.has_value()) return f.threshold;
            return std::nullopt;
        }
        case T::Legato:
        {
            const std::string det = ! opts.legatoDetectorOverride.empty()
                                        ? opts.legatoDetectorOverride
                                        : (art.legatoOnset.has_value() && ! art.legatoOnset->kind.empty()
                                               ? art.legatoOnset->kind
                                               : std::string (schemas::kDefaultLegatoOnsetDetector));
            if (auto it = f.legatoOnsetByDetector.find (det); it != f.legatoOnsetByDetector.end())
                return it->second;
            if (f.pitch.has_value() && f.ninetyPct.has_value())
                return std::max (*f.pitch, *f.ninetyPct);
            if (f.pitch.has_value())     return f.pitch;
            if (f.ninetyPct.has_value()) return f.ninetyPct;
            return std::nullopt;
        }
        case T::Sustain:
        case T::Trill:
        case T::FromPrefix:
        default:
        {
            const std::string det = ! opts.sustainDetectorOverride.empty()
                                        ? opts.sustainDetectorOverride
                                        : (art.sustainOnset.has_value() && ! art.sustainOnset->kind.empty()
                                               ? art.sustainOnset->kind
                                               : std::string (schemas::kDefaultSustainOnsetDetector));
            if (auto it = f.sustainOnsetByDetector.find (det); it != f.sustainOnsetByDetector.end())
                return it->second;
            if (f.ninetyPct.has_value()) return f.ninetyPct;
            if (f.peak.has_value())      return f.peak;
            return std::nullopt;
        }
    }
}

void finalizeRow (ArticulationReportRow& row)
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

    row.aggregate      = aggregateArticulationSamples (samples);
    row.recommendation = computeRecommendation (row.aggregate, Thresholds {}, row.type);

    // Mark observations whose ms matches an outlier value from aggregate.
    std::vector<double> remainingOutliers = row.aggregate.overallOutlierValues;
    std::vector<double> inlierValues;
    inlierValues.reserve (row.observations.size());
    for (auto& obs : row.observations)
    {
        auto it = std::find_if (remainingOutliers.begin(), remainingOutliers.end(),
                                [&] (double v) { return std::abs (v - obs.ms) < 1e-6; });
        if (it != remainingOutliers.end())
        {
            obs.isOutlier = true;
            remainingOutliers.erase (it);
        }
        else
        {
            inlierValues.push_back (obs.ms);
        }
    }
    row.stats = computeBasicStats (inlierValues.empty()
                                       ? std::vector<double> {}
                                       : inlierValues);

    // Compute within-cell round-robin jitter (same note/startNote/vel/cc1/cc11).
    using CellGroupKey = std::tuple<int, int, int, int, int>;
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

/** Render an inline SVG forest / range plot comparing all articulation rows. */
juce::String renderOverviewForestSvg (const std::vector<ArticulationReportRow>& rows)
{
    if (rows.empty())
        return {};

    double maxMs = 50.0;
    for (const auto& r : rows)
    {
        if (r.stats.n <= 0)
            continue;
        maxMs = std::max (maxMs, r.stats.p90);
        if (r.chosenDelayMs.has_value())
            maxMs = std::max (maxMs, static_cast<double> (std::abs (*r.chosenDelayMs)));
    }
    // Round axis ceiling up to a clean multiple of 25 or 50 ms.
    const double step = (maxMs <= 150.0) ? 25.0 : 50.0;
    const double axisMax = std::ceil ((maxMs * 1.08) / step) * step;

    const int leftPad  = 220;
    const int rightPad = 90;
    const int topPad   = 26;
    const int rowH     = 28;
    const int botPad   = 32;
    const int width    = 860;
    const int plotW    = width - leftPad - rightPad;
    const int height   = topPad + static_cast<int> (rows.size()) * rowH + botPad;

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
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto& r  = rows[i];
        const double y = static_cast<double> (topPad) + (static_cast<double> (i) + 0.5) * static_cast<double> (rowH);

        if (i % 2 == 1)
        {
            svg << "  <rect x=\"0\" y=\"" << fmt1 (y - static_cast<double> (rowH) * 0.5)
                << "\" width=\"" << width << "\" height=\"" << rowH
                << "\" class=\"row-stripe\"/>\n";
        }

        juce::String label = juce::String::fromUTF8 (r.name.c_str());
        if (r.type == schemas::ArticulationType::Legato)
            label += r.isLegatoAttack ? " (Attack)" : " (Trans.)";
        if (label.length() > 30)
            label = label.substring (0, 29) + juce::String::fromUTF8 ("\xe2\x80\xa6");

        svg << "  <text x=\"" << (leftPad - 10) << "\" y=\"" << fmt1 (y + 4.0)
            << "\" text-anchor=\"end\" class=\"row-label\">"
            << escapeHtml (label) << "</text>\n";

        if (r.stats.n > 0)
        {
            const double xP10 = xFor (r.stats.p10);
            const double xP90 = xFor (r.stats.p90);
            const double xQ1  = xFor (r.stats.q1);
            const double xQ3  = xFor (r.stats.q3);
            const double xMed = xFor (r.stats.median);

            // p10..p90 whisker
            svg << "  <line x1=\"" << fmt1 (xP10) << "\" y1=\"" << fmt1 (y)
                << "\" x2=\"" << fmt1 (xP90) << "\" y2=\"" << fmt1 (y)
                << "\" class=\"whisker\"/>\n";
            // IQR box
            const double boxW = std::max (2.0, xQ3 - xQ1);
            svg << "  <rect x=\"" << fmt1 (xQ1) << "\" y=\"" << fmt1 (y - 6.0)
                << "\" width=\"" << fmt1 (boxW) << "\" height=\"12\" rx=\"2\" class=\"iqr-box\"/>\n";
            // Median dot
            svg << "  <circle cx=\"" << fmt1 (xMed) << "\" cy=\"" << fmt1 (y)
                << "\" r=\"4\" class=\"median-dot\"/>\n";

            // Chosen delay diamond (if set)
            if (r.chosenDelayMs.has_value())
            {
                const double xCh = xFor (static_cast<double> (std::abs (*r.chosenDelayMs)));
                svg << "  <polygon points=\""
                    << fmt1 (xCh) << "," << fmt1 (y - 6.0) << " "
                    << fmt1 (xCh + 5.5) << "," << fmt1 (y) << " "
                    << fmt1 (xCh) << "," << fmt1 (y + 6.0) << " "
                    << fmt1 (xCh - 5.5) << "," << fmt1 (y)
                    << "\" class=\"chosen-diamond\"/>\n";
            }

            const int headline = r.chosenDelayMs.value_or (r.recommendation.recommendedTrackDelayMs);
            svg << "  <text x=\"" << (width - rightPad + 10) << "\" y=\"" << fmt1 (y + 4.0)
                << "\" class=\"val-label\">" << escapeHtml (fmtDelay (headline)) << "</text>\n";
        }
    }

    // Legend
    svg << "  <g transform=\"translate(" << leftPad << ", 14)\" class=\"legend\">\n"
        << "    <line x1=\"0\" y1=\"-3\" x2=\"18\" y2=\"-3\" class=\"whisker\"/>\n"
        << "    <text x=\"22\" y=\"0\" class=\"axis-text\">p10&#8211;p90</text>\n"
        << "    <rect x=\"84\" y=\"-8\" width=\"14\" height=\"10\" rx=\"2\" class=\"iqr-box\"/>\n"
        << "    <text x=\"102\" y=\"0\" class=\"axis-text\">IQR (p25&#8211;p75)</text>\n"
        << "    <circle cx=\"206\" cy=\"-3\" r=\"4\" class=\"median-dot\"/>\n"
        << "    <text x=\"214\" y=\"0\" class=\"axis-text\">Median</text>\n"
        << "    <polygon points=\"274,-8 279,-3 274,2 269,-3\" class=\"chosen-diamond\"/>\n"
        << "    <text x=\"284\" y=\"0\" class=\"axis-text\">Chosen</text>\n"
        << "  </g>\n"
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

juce::String consistencyBadge (double iqrMs)
{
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
.container { max-width: 1120px; margin: 0 auto; }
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
th, td { padding: 8px 10px; text-align: left; border-bottom: 1px solid var(--border); }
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
.warn-list { margin: 8px 0; padding-left: 18px; color: var(--warn); font-size: 12px; }
.group-card {
  background: var(--surface-alt);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 10px 14px;
  margin-bottom: 8px;
}
/* SVG styles */
.chart-svg, .mini-svg { display: block; max-width: 100%; height: auto; }
.grid-line { stroke: var(--border); stroke-width: 1; stroke-dasharray: 2 3; }
.row-stripe { fill: rgba(255, 255, 255, 0.025); }
.axis-text { fill: var(--text-dim); font-size: 11px; }
.row-label { fill: var(--text); font-size: 12px; font-weight: 500; }
.val-label { fill: var(--text); font-size: 12px; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-weight: 600; }
.whisker { stroke: var(--text-dim); stroke-width: 1.5; }
.iqr-box { fill: var(--accent-soft); stroke: var(--accent); stroke-width: 1.5; }
.iqr-bar { stroke: var(--accent); stroke-width: 2.5; opacity: 0.65; }
.trend-line { stroke: var(--accent); stroke-width: 2; }
.median-dot { fill: var(--accent); }
.chosen-diamond { fill: var(--gold); stroke: #12151c; stroke-width: 1; }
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
}
)CSS";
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
                r.detectorLabel = formatShortDetector (
                    art.shortOnset.value_or (schemas::ShortOnsetConfig {}),
                    opts.shortDetectorOverride);
            }
            else
            {
                r.typeLabel     = (art.type == schemas::ArticulationType::Trill)
                                      ? "Trill (2 notes)"
                                      : "Sustain";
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
                    obs.pitchConfidence = features->pitchConfidence;
                    obs.timeToSilenceMs = features->timeToSilenceMs;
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
                        obs.pitchConfidence = features->pitchConfidence;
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
        finalizeRow (r);
        if (r.stats.n > 0)
            ++rowsWithData;
        if (r.chosenDelayMs.has_value())
            ++auditionedCnt;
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

    // Executive overview table
    html << "<h2>Delay Overview</h2>\n"
         << "<div class=\"panel\">\n<table>\n<thead>\n<tr>\n"
         << "  <th>Articulation</th>\n"
         << "  <th>Type</th>\n"
         << "  <th>Range / RR</th>\n"
         << "  <th class=\"num\">Rec. Delay</th>\n"
         << "  <th class=\"num\">Chosen</th>\n"
         << "  <th class=\"num\">Median</th>\n"
         << "  <th class=\"num\">IQR (p25&#8211;p75)</th>\n"
         << "  <th class=\"num\">SD (&#177;)</th>\n"
         << "  <th class=\"num\">N</th>\n"
         << "  <th>Spread</th>\n"
         << "  <th>Detector</th>\n"
         << "</tr>\n</thead>\n<tbody>\n";

    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto& r = rows[i];
        const juce::String rangeStr = noteName (r.art.range.low) + "&#8211;" + noteName (r.art.range.high);
        const juce::String rrStr    = (r.art.roundRobin.has_value() && r.art.roundRobin->count > 0)
                                          ? ("RR " + juce::String (r.art.roundRobin->count))
                                          : juce::String();

        html << "<tr>\n"
             << "  <td><a href=\"#art-" << i << "\">" << escapeHtmlStd (r.name) << "</a></td>\n"
             << "  <td><span class=\"badge badge-type\">" << escapeHtmlStd (r.typeLabel) << "</span></td>\n"
             << "  <td>" << rangeStr
             << (rrStr.isNotEmpty() ? ("<span class=\"sub\">" + rrStr + "</span>") : juce::String())
             << "</td>\n";

        if (r.stats.n > 0)
        {
            html << "  <td class=\"num delay-val\">"
                 << escapeHtml (fmtDelay (r.recommendation.recommendedTrackDelayMs)) << "</td>\n"
                 << "  <td class=\"num\">";
            if (r.chosenDelayMs.has_value())
                html << "<span class=\"delay-chosen\">" << escapeHtml (fmtDelay (*r.chosenDelayMs)) << "</span>";
            else
                html << "<span class=\"sub\">&#8212;</span>";
            html << "</td>\n"
                 << "  <td class=\"num\">" << fmt1 (r.stats.median) << " ms"
                 << "<span class=\"sub\">p10&#8211;p90: " << fmt1 (r.stats.p10) << "&#8211;" << fmt1 (r.stats.p90) << "</span></td>\n"
                 << "  <td class=\"num\">" << fmt1 (r.stats.iqr()) << " ms"
                 << "<span class=\"sub\">" << fmt1 (r.stats.q1) << "&#8211;" << fmt1 (r.stats.q3) << "</span></td>\n"
                 << "  <td class=\"num\">&#177;" << fmt1 (r.stats.sd) << " ms</td>\n"
                 << "  <td class=\"num\">" << r.stats.n;
            if (r.aggregate.overallOutlierCount > 0)
                html << "<span class=\"badge badge-out\">+" << r.aggregate.overallOutlierCount << " out</span>";
            html << "</td>\n"
                 << "  <td>" << consistencyBadge (r.stats.iqr()) << "</td>\n";
        }
        else
        {
            html << "  <td colspan=\"7\" class=\"sub\">No measured cells</td>\n";
        }

        html << "  <td>" << escapeHtmlStd (r.detectorLabel) << "</td>\n"
             << "</tr>\n";
    }
    html << "</tbody>\n</table>\n</div>\n";

    // Visual overview forest plot
    if (rowsWithData > 0)
    {
        html << "<h2>Visual Comparison</h2>\n"
             << "<div class=\"panel\">\n"
             << renderOverviewForestSvg (rows)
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
        html << "<details class=\"drilldown\" id=\"art-" << i << "\">\n"
             << "<summary>"
             << "<span>" << escapeHtmlStd (r.name) << "</span>"
             << "<span class=\"badge badge-type\">" << escapeHtmlStd (r.typeLabel) << "</span>";
        if (r.stats.n > 0)
        {
            html << "<span class=\"delay-val\">"
                 << escapeHtml (fmtDelay (r.recommendation.recommendedTrackDelayMs)) << "</span>";
            if (r.chosenDelayMs.has_value())
                html << "<span class=\"delay-chosen\">(chosen "
                     << escapeHtml (fmtDelay (*r.chosenDelayMs)) << ")</span>";
            html << "<span class=\"summary-spacer\">IQR " << fmt1 (r.stats.iqr())
                 << " ms &#8226; SD &#177;" << fmt1 (r.stats.sd)
                 << " ms &#8226; N=" << r.stats.n << "</span>";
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
        html << "<div class=\"stats-strip\">\n"
             << "  <span>Median: <strong>" << fmt1 (r.stats.median) << " ms</strong></span>\n"
             << "  <span>Mean: <strong>" << fmt1 (r.stats.mean) << " ms</strong></span>\n"
             << "  <span>SD: <strong>&#177;" << fmt1 (r.stats.sd) << " ms</strong></span>\n"
             << "  <span>IQR: <strong>" << fmt1 (r.stats.iqr()) << " ms</strong> ("
             << fmt1 (r.stats.q1) << "&#8211;" << fmt1 (r.stats.q3) << ")</span>\n"
             << "  <span>p10&#8211;p90: <strong>" << fmt1 (r.stats.p10) << "&#8211;"
             << fmt1 (r.stats.p90) << " ms</strong></span>\n"
             << "  <span>Min&#8211;Max: <strong>" << fmt1 (r.stats.minVal) << "&#8211;"
             << fmt1 (r.stats.maxVal) << " ms</strong></span>\n"
             << "  <span>95% CI: <strong>" << fmt1 (r.aggregate.overallCi95LowMs) << "&#8211;"
             << fmt1 (r.aggregate.overallCi95HighMs) << " ms</strong></span>\n";
        if (r.rrMedianIqrMs.has_value())
        {
            html << "  <span>RR Jitter (" << r.rrGroupCount << " groups): <strong>IQR "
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
            html << "  <span>YIN pitch conf.: <strong>"
                 << juce::String::formatted ("%.2f", *r.aggregate.medianPitchConfidence)
                 << "</strong></span>\n";
        }
        html << "</div>\n";

        if (! r.recommendation.warnings.empty())
        {
            html << "<ul class=\"warn-list\">\n";
            for (const auto& w : r.recommendation.warnings)
                html << "  <li>" << escapeHtmlStd (w) << "</li>\n";
            html << "</ul>\n";
        }

        html << "<div class=\"drill-grid\">\n";

        // 1. Pitch dependence
        std::map<int, std::vector<double>> byPitch;
        for (const auto& obs : r.observations)
            if (! obs.isOutlier)
                byPitch[obs.note].push_back (obs.ms);

        if (byPitch.size() >= 2)
        {
            std::vector<std::pair<juce::String, BasicStats>> pitchGroups;
            for (const auto& [n, vals] : byPitch)
                pitchGroups.emplace_back (noteName (n), computeBasicStats (vals));

            html << "<div>\n<h3>Pitch Dependence</h3>\n"
                 << renderGroupedSvg (pitchGroups, "Delay by pitch")
                 << "<table><thead><tr><th>Note</th><th class=\"num\">N</th>"
                 << "<th class=\"num\">Median</th><th class=\"num\">IQR</th>"
                 << "<th class=\"num\">SD</th></tr></thead><tbody>\n";
            for (const auto& [lbl, st] : pitchGroups)
            {
                html << "<tr><td>" << escapeHtml (lbl) << "</td>"
                     << "<td class=\"num\">" << st.n << "</td>"
                     << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
                     << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
                     << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td></tr>\n";
            }
            html << "</tbody></table>\n</div>\n";
        }

        // 2. Velocity dependence
        std::map<int, std::vector<double>> byVel;
        for (const auto& obs : r.observations)
            if (! obs.isOutlier)
                byVel[obs.velocity].push_back (obs.ms);

        if (byVel.size() >= 2)
        {
            std::vector<std::pair<juce::String, BasicStats>> velGroups;
            for (const auto& [v, vals] : byVel)
                velGroups.emplace_back ("v" + juce::String (v), computeBasicStats (vals));

            html << "<div>\n<h3>Velocity Dependence</h3>\n"
                 << renderGroupedSvg (velGroups, "Delay by velocity")
                 << "<table><thead><tr><th>Velocity</th><th class=\"num\">N</th>"
                 << "<th class=\"num\">Median</th><th class=\"num\">IQR</th>"
                 << "<th class=\"num\">SD</th><th class=\"num\">Rec.</th></tr></thead><tbody>\n";
            for (const auto& [v, vals] : byVel)
            {
                const auto st = computeBasicStats (vals);
                const int rec = -static_cast<int> (std::round (st.median));
                html << "<tr><td>" << v << "</td>"
                     << "<td class=\"num\">" << st.n << "</td>"
                     << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
                     << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
                     << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td>"
                     << "<td class=\"num delay-val\">" << escapeHtml (fmtDelay (rec)) << "</td></tr>\n";
            }
            html << "</tbody></table>\n</div>\n";
        }

        // 3. Legato Transition breakdown (Direction & Interval)
        if (r.type == schemas::ArticulationType::Legato && ! r.isLegatoAttack)
        {
            std::map<std::string, std::vector<double>> byDir;
            std::map<int, std::vector<double>>         byInterval;
            for (const auto& obs : r.observations)
            {
                if (obs.isOutlier)
                    continue;
                if (obs.direction.has_value())
                    byDir[*obs.direction].push_back (obs.ms);
                if (obs.startNote.has_value())
                    byInterval[std::abs (obs.note - *obs.startNote)].push_back (obs.ms);
            }
            if (byDir.size() >= 2 || byInterval.size() >= 2)
            {
                html << "<div>\n<h3>Legato Direction &amp; Interval</h3>\n";
                if (! byDir.empty())
                {
                    html << "<table><thead><tr><th>Direction</th><th class=\"num\">N</th>"
                         << "<th class=\"num\">Median</th><th class=\"num\">IQR</th>"
                         << "<th class=\"num\">SD</th></tr></thead><tbody>\n";
                    for (const auto& [dir, vals] : byDir)
                    {
                        const auto st = computeBasicStats (vals);
                        html << "<tr><td>" << escapeHtmlStd (dir) << "</td>"
                             << "<td class=\"num\">" << st.n << "</td>"
                             << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
                             << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
                             << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td></tr>\n";
                    }
                    html << "</tbody></table>\n";
                }
                if (byInterval.size() >= 2)
                {
                    html << "<table style=\"margin-top:10px\"><thead><tr><th>Interval</th><th class=\"num\">N</th>"
                         << "<th class=\"num\">Median</th><th class=\"num\">IQR</th>"
                         << "<th class=\"num\">SD</th></tr></thead><tbody>\n";
                    for (const auto& [semi, vals] : byInterval)
                    {
                        const auto st = computeBasicStats (vals);
                        html << "<tr><td>" << semi << " semi</td>"
                             << "<td class=\"num\">" << st.n << "</td>"
                             << "<td class=\"num\">" << fmt1 (st.median) << " ms</td>"
                             << "<td class=\"num\">" << fmt1 (st.iqr()) << " ms</td>"
                             << "<td class=\"num\">&#177;" << fmt1 (st.sd) << " ms</td></tr>\n";
                    }
                    html << "</tbody></table>\n";
                }
                html << "</div>\n";
            }
        }

        // 4. Largest deviations / Outliers (top 5 cells furthest from median)
        std::vector<const CellObservation*> ranked;
        ranked.reserve (r.observations.size());
        for (const auto& obs : r.observations)
            ranked.push_back (&obs);
        std::sort (ranked.begin(), ranked.end(),
                   [med = r.stats.median] (const CellObservation* a, const CellObservation* b)
                   {
                       return std::abs (a->ms - med) > std::abs (b->ms - med);
                   });
        const std::size_t showN = std::min<std::size_t> (5, ranked.size());
        if (showN > 0)
        {
            html << "<div>\n<h3>Largest Deviations from Median</h3>\n"
                 << "<table><thead><tr><th>Cell</th><th>Note</th><th class=\"num\">Vel</th>"
                 << "<th class=\"num\">Measured</th><th class=\"num\">Delta</th></tr></thead><tbody>\n";
            for (std::size_t k = 0; k < showN; ++k)
            {
                const auto* obs = ranked[k];
                const double delta = obs->ms - r.stats.median;
                juce::String nStr = noteName (obs->note);
                if (obs->startNote.has_value())
                    nStr = noteName (*obs->startNote) + "&#8594;" + nStr;
                html << "<tr><td>" << escapeHtmlStd (obs->cellId)
                     << (obs->isOutlier ? "<span class=\"badge badge-out\">outlier</span>" : "")
                     << "</td><td>" << nStr << "</td>"
                     << "<td class=\"num\">" << obs->velocity << "</td>"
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

    html << "</div>\n</body>\n</html>\n";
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
