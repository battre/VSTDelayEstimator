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
#include "InstrumentSummary.h"

#include "../io/YamlIO.h"

namespace vstdelayest::schemas
{

std::string instrumentSummaryToYaml (const InstrumentSummary& summary)
{
    YAML::Emitter emitter;
    emitter << YAML::Node (summary);
    if (! emitter.good())
        throw io::YamlIOError ("instrumentSummaryToYaml: emitter failed: " + emitter.GetLastError());
    return std::string (emitter.c_str(), emitter.size());
}

InstrumentSummary instrumentSummaryFromYaml (const std::string& yamlText)
{
    try
    {
        const auto node = YAML::Load (yamlText);
        if (! node || ! node.IsMap())
            throw io::YamlIOError ("instrumentSummaryFromYaml: root node must be a YAML map");
        return node.as<InstrumentSummary>();
    }
    catch (const io::YamlIOError&)
    {
        throw;
    }
    catch (const YAML::Exception& e)
    {
        throw io::YamlIOError (std::string ("instrumentSummaryFromYaml: parse error: ") + e.what());
    }
}

InstrumentSummary loadInstrumentSummary (const juce::File& file)
{
    const auto node = io::YamlIO::load (file);
    try
    {
        if (! node || ! node.IsMap())
            throw io::YamlIOError ("loadInstrumentSummary: root node must be a YAML map in "
                                   + file.getFullPathName().toStdString());
        return node.as<InstrumentSummary>();
    }
    catch (const io::YamlIOError&)
    {
        throw;
    }
    catch (const YAML::Exception& e)
    {
        throw io::YamlIOError ("loadInstrumentSummary: decode error in "
                               + file.getFullPathName().toStdString() + ": " + e.what());
    }
}

void saveInstrumentSummary (const juce::File& file, const InstrumentSummary& summary)
{
    io::YamlIO::saveAtomic (file, YAML::Node (summary));
}

}  // namespace vstdelayest::schemas

namespace YAML
{

using vstdelayest::schemas::ArticulationSummary;
using vstdelayest::schemas::InstrumentSummary;

Node convert<ArticulationSummary>::encode (const ArticulationSummary& rhs)
{
    Node node (NodeType::Map);
    node["name"]                       = rhs.name;
    node["type"]                       = std::string (vstdelayest::schemas::toString (rhs.type));
    if (! rhs.typeLabel.empty())
        node["type_label"]             = rhs.typeLabel;
    if (! rhs.detector.empty())
        node["detector"]               = rhs.detector;
    node["median_ms"]                  = rhs.medianMs;
    node["recommended_track_delay_ms"] = rhs.recommendedTrackDelayMs;
    node["ci_low_ms"]                  = rhs.ciLowMs;
    node["ci_high_ms"]                 = rhs.ciHighMs;
    node["iqr_ms"]                     = rhs.iqrMs;
    if (rhs.velocityTiered)
        node["velocity_tiered"]        = true;
    if (rhs.withinVelocityIqrMs > 0.0)
        node["within_velocity_iqr_ms"] = rhs.withinVelocityIqrMs;
    if (! rhs.velocityTrackDelaysMs.empty())
    {
        Node m (NodeType::Map);
        for (const auto& [vel, delay] : rhs.velocityTrackDelaysMs)
            m[vel] = delay;
        node["velocity_track_delays_ms"] = m;
    }
    if (! rhs.velocityLayers.empty())
    {
        Node seq (NodeType::Sequence);
        for (const auto& vl : rhs.velocityLayers)
        {
            Node item (NodeType::Map);
            item["velocity"]                   = vl.velocity;
            if (vl.minVelocity > 0 && vl.maxVelocity >= vl.minVelocity)
            {
                item["min_velocity"]           = vl.minVelocity;
                item["max_velocity"]           = vl.maxVelocity;
            }
            item["recommended_track_delay_ms"] = vl.recommendedTrackDelayMs;
            item["median_ms"]                  = vl.medianMs;
            item["ci_low_ms"]                  = vl.ciLowMs;
            item["ci_high_ms"]                 = vl.ciHighMs;
            item["iqr_ms"]                     = vl.iqrMs;
            item["n_valid"]                    = vl.nValid;
            if (! vl.distinctness.empty())
                item["distinctness"]           = vl.distinctness;
            if (vl.isPrimary)
                item["primary"]                = true;
            seq.push_back (item);
        }
        node["velocity_layers"] = seq;
    }
    if (! rhs.cc1Layers.empty())
    {
        Node seq (NodeType::Sequence);
        for (const auto& cl : rhs.cc1Layers)
        {
            Node item (NodeType::Map);
            item["cc1"]                        = cl.cc1;
            if (cl.minCc1 >= 0 && cl.maxCc1 >= cl.minCc1)
            {
                item["min_cc1"]                = cl.minCc1;
                item["max_cc1"]                = cl.maxCc1;
            }
            item["recommended_track_delay_ms"] = cl.recommendedTrackDelayMs;
            item["median_ms"]                  = cl.medianMs;
            item["ci_low_ms"]                  = cl.ciLowMs;
            item["ci_high_ms"]                 = cl.ciHighMs;
            item["iqr_ms"]                     = cl.iqrMs;
            item["n_valid"]                    = cl.nValid;
            seq.push_back (item);
        }
        node["cc1_layers"] = seq;
    }
    node["n_valid"]                    = rhs.nValid;
    node["n_total"]                    = rhs.nTotal;
    if (rhs.upDownSpreadMs.has_value())
        node["up_down_spread_ms"]      = *rhs.upDownSpreadMs;
    if (rhs.meanYinConfidence.has_value())
        node["mean_yin_confidence"]    = *rhs.meanYinConfidence;
    if (rhs.rrCount > 0)
        node["rr_count"]               = rhs.rrCount;
    if (! rhs.warnings.empty())
    {
        Node seq (NodeType::Sequence);
        for (const auto& w : rhs.warnings)
            seq.push_back (w);
        node["warnings"] = seq;
    }
    if (rhs.pooledMedianMs != 0.0)
        node["pooled_median_ms"]       = rhs.pooledMedianMs;
    if (rhs.pooledTrackDelayMs != 0)
        node["pooled_track_delay_ms"]  = rhs.pooledTrackDelayMs;
    if (rhs.pooledCiLowMs != 0.0 || rhs.pooledCiHighMs != 0.0)
    {
        node["pooled_ci_low_ms"]       = rhs.pooledCiLowMs;
        node["pooled_ci_high_ms"]      = rhs.pooledCiHighMs;
    }
    if (! rhs.headlineBasis.empty())
        node["headline_basis"]         = rhs.headlineBasis;
    if (rhs.headlineZoneMin > 0 && rhs.headlineZoneMax >= rhs.headlineZoneMin)
    {
        Node z (NodeType::Sequence);
        z.SetStyle (YAML::EmitterStyle::Flow);
        z.push_back (rhs.headlineZoneMin);
        z.push_back (rhs.headlineZoneMax);
        node["headline_zone"] = z;
    }
    if (rhs.uniqueN > 0)
        node["unique_n"]               = rhs.uniqueN;
    if (rhs.repetitionGroups > 0)
        node["repetition_groups"]      = rhs.repetitionGroups;
    if (rhs.identicalRepetitionGroups > 0)
        node["identical_repetition_groups"] = rhs.identicalRepetitionGroups;
    if (! rhs.stratification.empty())
        node["stratification"]         = rhs.stratification;
    if (rhs.pooledOutlierCountForReference > 0)
        node["pooled_outliers_reference"] = rhs.pooledOutlierCountForReference;
    if (! rhs.suggestions.empty())
    {
        Node seq (NodeType::Sequence);
        for (const auto& sg : rhs.suggestions)
        {
            Node item (NodeType::Map);
            item["id"]              = sg.id;
            item["severity"]        = sg.severity;
            item["confidence"]      = sg.confidence;
            item["auto_applicable"] = sg.autoApplicable;
            item["title"]           = sg.title;
            item["detail"]          = sg.detail;
            if (! sg.evidence.empty())
            {
                Node ev (NodeType::Map);
                ev.SetStyle (YAML::EmitterStyle::Flow);
                for (const auto& [k, v] : sg.evidence)
                    ev[k] = v;
                item["evidence"] = ev;
            }
            if (! sg.action.empty())
            {
                Node act (NodeType::Map);
                act.SetStyle (YAML::EmitterStyle::Flow);
                for (const auto& [k, v] : sg.action)
                    act[k] = v;
                item["action"] = act;
            }
            if (! sg.cells.empty())
            {
                Node cs (NodeType::Sequence);
                cs.SetStyle (YAML::EmitterStyle::Flow);
                for (const auto& c : sg.cells)
                    cs.push_back (c);
                item["cells"] = cs;
            }
            seq.push_back (item);
        }
        node["suggestions"] = seq;
    }
    if (rhs.adaptiveRepetitions.has_value()
        && ! rhs.adaptiveRepetitions->decision.empty()
        && rhs.adaptiveRepetitions->decision != "disabled")
    {
        const auto& ar = *rhs.adaptiveRepetitions;
        Node m (NodeType::Map);
        m["decision"]            = ar.decision;
        m["pilot_bursts"]        = ar.pilotBursts;
        m["pilot_identical"]     = ar.pilotIdentical;
        m["spot_checks"]         = ar.spotChecks;
        m["spot_check_failures"] = ar.spotCheckFailures;
        m["pruned_cells"]        = ar.prunedCells;
        if (ar.attackSpreadMedianMs.has_value())
            m["attack_spread_median_ms"] = *ar.attackSpreadMedianMs;
        node["adaptive_repetitions"] = m;
    }
    return node;
}

bool convert<ArticulationSummary>::decode (const Node& node, ArticulationSummary& rhs)
{
    if (! node.IsMap())
        return false;

    rhs = {};

    auto present = [&] (const char* key) -> Node
    {
        auto n = node[key];
        return (n && ! n.IsNull()) ? n : Node (NodeType::Undefined);
    };

    if (const auto n = present ("name")) rhs.name = n.as<std::string>();
    if (const auto n = present ("type"))
    {
        const auto parsed = vstdelayest::schemas::articulationTypeFromString (n.as<std::string>());
        if (! parsed.has_value())
            return false;
        rhs.type = *parsed;
    }
    if (const auto n = present ("type_label"))                 rhs.typeLabel               = n.as<std::string>();
    if (const auto n = present ("detector"))                   rhs.detector                = n.as<std::string>();
    if (const auto n = present ("median_ms"))                  rhs.medianMs                = n.as<double>();
    if (const auto n = present ("recommended_track_delay_ms")) rhs.recommendedTrackDelayMs = n.as<int>();
    if (const auto n = present ("ci_low_ms"))                  rhs.ciLowMs                 = n.as<double>();
    if (const auto n = present ("ci_high_ms"))                 rhs.ciHighMs                = n.as<double>();
    if (const auto n = present ("iqr_ms"))                     rhs.iqrMs                   = n.as<double>();
    if (const auto n = present ("velocity_tiered"))            rhs.velocityTiered          = n.as<bool>();
    if (const auto n = present ("within_velocity_iqr_ms"))     rhs.withinVelocityIqrMs     = n.as<double>();
    if (const auto m = present ("velocity_track_delays_ms"))
    {
        if (! m.IsMap())
            return false;
        for (const auto& kv : m)
            rhs.velocityTrackDelaysMs.emplace (kv.first.as<int>(), kv.second.as<int>());
    }
    if (const auto vls = present ("velocity_layers"))
    {
        if (! vls.IsSequence())
            return false;
        rhs.velocityLayers.reserve (vls.size());
        for (const auto& item : vls)
        {
            if (! item.IsMap())
                return false;
            vstdelayest::schemas::VelocityLayerSummary vl;
            if (auto n = item["velocity"];                   n && ! n.IsNull()) vl.velocity                = n.as<int>();
            if (auto n = item["min_velocity"];               n && ! n.IsNull()) vl.minVelocity             = n.as<int>();
            if (auto n = item["max_velocity"];               n && ! n.IsNull()) vl.maxVelocity             = n.as<int>();
            if (auto n = item["recommended_track_delay_ms"]; n && ! n.IsNull()) vl.recommendedTrackDelayMs = n.as<int>();
            if (auto n = item["median_ms"];                  n && ! n.IsNull()) vl.medianMs                = n.as<double>();
            if (auto n = item["ci_low_ms"];                  n && ! n.IsNull()) vl.ciLowMs                 = n.as<double>();
            if (auto n = item["ci_high_ms"];                 n && ! n.IsNull()) vl.ciHighMs                = n.as<double>();
            if (auto n = item["iqr_ms"];                     n && ! n.IsNull()) vl.iqrMs                   = n.as<double>();
            if (auto n = item["n_valid"];                    n && ! n.IsNull()) vl.nValid                  = n.as<int>();
            if (auto n = item["distinctness"];               n && ! n.IsNull()) vl.distinctness            = n.as<std::string>();
            if (auto n = item["primary"];                    n && ! n.IsNull()) vl.isPrimary               = n.as<bool>();
            rhs.velocityLayers.push_back (vl);
        }
    }
    if (const auto cls = present ("cc1_layers"))
    {
        if (! cls.IsSequence())
            return false;
        rhs.cc1Layers.reserve (cls.size());
        for (const auto& item : cls)
        {
            if (! item.IsMap())
                return false;
            vstdelayest::schemas::Cc1LayerSummary cl;
            if (auto n = item["cc1"];                        n && ! n.IsNull()) cl.cc1                     = n.as<int>();
            if (auto n = item["min_cc1"];                    n && ! n.IsNull()) cl.minCc1                  = n.as<int>();
            if (auto n = item["max_cc1"];                    n && ! n.IsNull()) cl.maxCc1                  = n.as<int>();
            if (auto n = item["recommended_track_delay_ms"]; n && ! n.IsNull()) cl.recommendedTrackDelayMs = n.as<int>();
            if (auto n = item["median_ms"];                  n && ! n.IsNull()) cl.medianMs                = n.as<double>();
            if (auto n = item["ci_low_ms"];                  n && ! n.IsNull()) cl.ciLowMs                 = n.as<double>();
            if (auto n = item["ci_high_ms"];                 n && ! n.IsNull()) cl.ciHighMs                = n.as<double>();
            if (auto n = item["iqr_ms"];                     n && ! n.IsNull()) cl.iqrMs                   = n.as<double>();
            if (auto n = item["n_valid"];                    n && ! n.IsNull()) cl.nValid                  = n.as<int>();
            rhs.cc1Layers.push_back (cl);
        }
    }
    if (const auto n = present ("n_valid"))                    rhs.nValid                  = n.as<int>();
    if (const auto n = present ("n_total"))                    rhs.nTotal                  = n.as<int>();
    if (const auto n = present ("up_down_spread_ms"))          rhs.upDownSpreadMs          = n.as<double>();
    if (const auto n = present ("mean_yin_confidence"))        rhs.meanYinConfidence       = n.as<double>();
    if (const auto n = present ("rr_count"))                   rhs.rrCount                 = n.as<int>();

    if (const auto warns = present ("warnings"))
    {
        if (! warns.IsSequence())
            return false;
        rhs.warnings.reserve (warns.size());
        for (const auto& w : warns)
            rhs.warnings.push_back (w.as<std::string>());
    }
    if (const auto n = present ("pooled_median_ms"))            rhs.pooledMedianMs                 = n.as<double>();
    if (const auto n = present ("pooled_track_delay_ms"))       rhs.pooledTrackDelayMs             = n.as<int>();
    if (const auto n = present ("pooled_ci_low_ms"))            rhs.pooledCiLowMs                  = n.as<double>();
    if (const auto n = present ("pooled_ci_high_ms"))           rhs.pooledCiHighMs                 = n.as<double>();
    if (const auto n = present ("headline_basis"))              rhs.headlineBasis                  = n.as<std::string>();
    if (const auto z = present ("headline_zone"))
    {
        if (! z.IsSequence() || z.size() != 2)
            return false;
        rhs.headlineZoneMin = z[0].as<int>();
        rhs.headlineZoneMax = z[1].as<int>();
    }
    if (const auto n = present ("unique_n"))                    rhs.uniqueN                        = n.as<int>();
    if (const auto n = present ("repetition_groups"))           rhs.repetitionGroups               = n.as<int>();
    if (const auto n = present ("identical_repetition_groups")) rhs.identicalRepetitionGroups      = n.as<int>();
    if (const auto n = present ("stratification"))              rhs.stratification                 = n.as<std::string>();
    if (const auto n = present ("pooled_outliers_reference"))   rhs.pooledOutlierCountForReference = n.as<int>();
    if (const auto sgs = present ("suggestions"))
    {
        if (! sgs.IsSequence())
            return false;
        rhs.suggestions.reserve (sgs.size());
        for (const auto& item : sgs)
        {
            if (! item.IsMap())
                return false;
            vstdelayest::schemas::SuggestionSummary sg;
            if (auto n = item["id"];              n && ! n.IsNull()) sg.id             = n.as<std::string>();
            if (auto n = item["severity"];        n && ! n.IsNull()) sg.severity       = n.as<std::string>();
            if (auto n = item["confidence"];      n && ! n.IsNull()) sg.confidence     = n.as<std::string>();
            if (auto n = item["auto_applicable"]; n && ! n.IsNull()) sg.autoApplicable = n.as<bool>();
            if (auto n = item["title"];           n && ! n.IsNull()) sg.title          = n.as<std::string>();
            if (auto n = item["detail"];          n && ! n.IsNull()) sg.detail         = n.as<std::string>();
            if (auto ev = item["evidence"]; ev && ev.IsMap())
            {
                for (const auto& kv : ev)
                    sg.evidence.emplace (kv.first.as<std::string>(), kv.second.as<std::string>());
            }
            if (auto act = item["action"]; act && act.IsMap())
            {
                for (const auto& kv : act)
                    sg.action.emplace (kv.first.as<std::string>(), kv.second.as<std::string>());
            }
            if (auto cs = item["cells"]; cs && cs.IsSequence())
            {
                sg.cells.reserve (cs.size());
                for (const auto& c : cs)
                    sg.cells.push_back (c.as<std::string>());
            }
            rhs.suggestions.push_back (std::move (sg));
        }
    }
    if (const auto ar = present ("adaptive_repetitions"))
    {
        if (! ar.IsMap())
            return false;
        vstdelayest::schemas::AdaptiveRepetitionsSummary s;
        if (auto n = ar["decision"];               n && ! n.IsNull()) s.decision           = n.as<std::string>();
        if (auto n = ar["pilot_bursts"];           n && ! n.IsNull()) s.pilotBursts        = n.as<int>();
        if (auto n = ar["pilot_identical"];        n && ! n.IsNull()) s.pilotIdentical     = n.as<int>();
        if (auto n = ar["spot_checks"];            n && ! n.IsNull()) s.spotChecks         = n.as<int>();
        if (auto n = ar["spot_check_failures"];    n && ! n.IsNull()) s.spotCheckFailures  = n.as<int>();
        if (auto n = ar["pruned_cells"];           n && ! n.IsNull()) s.prunedCells        = n.as<int>();
        if (auto n = ar["attack_spread_median_ms"]; n && ! n.IsNull()) s.attackSpreadMedianMs = n.as<double>();
        rhs.adaptiveRepetitions = std::move (s);
    }

    return true;
}

Node convert<InstrumentSummary>::encode (const InstrumentSummary& rhs)
{
    Node node (NodeType::Map);
    node["schema_version"] = rhs.schemaVersion;
    if (! rhs.id.empty())           node["id"]            = rhs.id;
    if (! rhs.library.empty())      node["library"]       = rhs.library;
    if (! rhs.instrument.empty())   node["instrument"]    = rhs.instrument;
    node["status"]         = std::string (vstdelayest::schemas::toString (rhs.status));
    if (! rhs.runDir.empty())       node["run_dir"]       = rhs.runDir;
    if (! rhs.reportHtml.empty())   node["report_html"]   = rhs.reportHtml;
    node["duration_sec"]   = rhs.durationSec;
    if (! rhs.pluginName.empty())   node["plugin_name"]   = rhs.pluginName;
    if (! rhs.completedUtc.empty()) node["completed_utc"] = rhs.completedUtc;
    if (! rhs.error.empty())        node["error"]         = rhs.error;

    Node arts (NodeType::Sequence);
    for (const auto& a : rhs.articulations)
        arts.push_back (a);
    node["articulations"] = arts;

    return node;
}

bool convert<InstrumentSummary>::decode (const Node& node, InstrumentSummary& rhs)
{
    if (! node.IsMap())
        return false;

    rhs = {};

    auto present = [&] (const char* key) -> Node
    {
        auto n = node[key];
        return (n && ! n.IsNull()) ? n : Node (NodeType::Undefined);
    };

    if (const auto n = present ("schema_version")) rhs.schemaVersion = n.as<int>();
    if (const auto n = present ("id"))             rhs.id            = n.as<std::string>();
    if (const auto n = present ("library"))        rhs.library       = n.as<std::string>();
    if (const auto n = present ("instrument"))     rhs.instrument    = n.as<std::string>();
    if (const auto n = present ("status"))
    {
        const auto parsed = vstdelayest::schemas::batchItemStatusFromString (n.as<std::string>());
        if (! parsed.has_value())
            return false;
        rhs.status = *parsed;
    }
    if (const auto n = present ("run_dir"))       rhs.runDir       = n.as<std::string>();
    if (const auto n = present ("report_html"))   rhs.reportHtml   = n.as<std::string>();
    if (const auto n = present ("duration_sec"))  rhs.durationSec  = n.as<double>();
    if (const auto n = present ("plugin_name"))   rhs.pluginName   = n.as<std::string>();
    if (const auto n = present ("completed_utc")) rhs.completedUtc = n.as<std::string>();
    if (const auto n = present ("error"))         rhs.error        = n.as<std::string>();

    if (const auto arts = present ("articulations"))
    {
        if (! arts.IsSequence())
            return false;
        rhs.articulations.reserve (arts.size());
        for (const auto& a : arts)
            rhs.articulations.push_back (a.as<ArticulationSummary>());
    }

    return true;
}

}  // namespace YAML
