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
#include "MasterReport.h"
#include "Recommend.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "../io/YamlIO.h"
#include "../schemas/BatchPlan.h"
#include "../schemas/InstrumentSummary.h"

namespace vstdelayest::analysis
{

namespace
{
namespace master_report_detail
{

std::string nowUtcIso()
{
    return juce::Time::getCurrentTime().toISO8601 (true).toStdString();
}

juce::File resolveRelativePath (const std::string& rawPath, const juce::File& baseDir)
{
    if (rawPath.empty())
        return {};
    const juce::String p (juce::String::fromUTF8 (rawPath.c_str()));
    if (juce::File::isAbsolutePath (p))
        return juce::File (p);
    if (baseDir.getFullPathName().isNotEmpty())
        return baseDir.getChildFile (p);
    return juce::File::getCurrentWorkingDirectory().getChildFile (p);
}

juce::File resolveBatchProjectDir (const schemas::BatchPlan&       plan,
                                   const schemas::BatchInstrument& inst,
                                   const juce::File&               planFile)
{
    if (inst.projectDir.empty())
        return {};
    const juce::String raw (juce::String::fromUTF8 (inst.projectDir.c_str()));
    if (juce::File::isAbsolutePath (raw))
        return juce::File (raw);

    const auto planDir = planFile.getParentDirectory();
    if (! plan.outputRoot.empty())
    {
        const auto root = resolveRelativePath (plan.outputRoot, planDir);
        return root.getChildFile (raw);
    }
    return planDir.getChildFile (raw);
}

juce::File findLatestRunSummary (const juce::File& projDir)
{
    const auto runsDir = projDir.getChildFile ("runs");
    if (! runsDir.isDirectory())
        return {};

    const auto runDirs = runsDir.findChildFiles (juce::File::findDirectories, false);
    juce::File bestSummary;
    juce::String bestName;
    for (const auto& d : runDirs)
    {
        const auto candidate = d.getChildFile ("summary.yaml");
        if (! candidate.existsAsFile())
            continue;
        const auto name = d.getFileName();
        if (! bestSummary.existsAsFile() || name > bestName)
        {
            bestSummary = candidate;
            bestName    = name;
        }
    }
    return bestSummary;
}

std::optional<schemas::InstrumentSummary> tryLoadSummary (const juce::File& file)
{
    if (! file.existsAsFile())
        return std::nullopt;
    try
    {
        return schemas::loadInstrumentSummary (file);
    }
    catch (...)
    {
        return std::nullopt;
    }
}

MasterArticulationRow fromArticulationSummary (const schemas::ArticulationSummary& s)
{
    MasterArticulationRow row;
    row.name                    = s.name;
    row.type                    = ! s.typeLabel.empty() ? s.typeLabel : schemas::toString (s.type);
    row.detector                = s.detector;
    const bool usePooledHeadline =
        (s.headlineBasis == "velocity_zone"
         && (s.pooledMedianMs != 0.0 || s.pooledTrackDelayMs != 0));
    row.medianMs                = usePooledHeadline ? s.pooledMedianMs : s.medianMs;
    row.recommendedTrackDelayMs = usePooledHeadline ? s.pooledTrackDelayMs : s.recommendedTrackDelayMs;
    const bool hasPooledCi =
        usePooledHeadline
        && s.pooledCiHighMs >= s.pooledCiLowMs
        && (s.pooledCiLowMs != 0.0 || s.pooledCiHighMs != 0.0);
    row.ciLowMs                 = hasPooledCi ? s.pooledCiLowMs : s.ciLowMs;
    row.ciHighMs                = hasPooledCi ? s.pooledCiHighMs : s.ciHighMs;
    row.iqrMs                   = s.iqrMs;
    row.velocityTiered          = s.velocityTiered;
    row.withinVelocityIqrMs     = s.withinVelocityIqrMs;
    row.velocityTrackDelaysMs   = s.velocityTrackDelaysMs;
    row.velocityLayers.reserve (s.velocityLayers.size());
    for (const auto& vl : s.velocityLayers)
    {
        MasterVelocityLayer mvl;
        mvl.velocity                = vl.velocity;
        mvl.minVelocity             = vl.minVelocity;
        mvl.maxVelocity             = vl.maxVelocity;
        mvl.recommendedTrackDelayMs = vl.recommendedTrackDelayMs;
        mvl.medianMs                = vl.medianMs;
        mvl.ciLowMs                 = vl.ciLowMs;
        mvl.ciHighMs                = vl.ciHighMs;
        mvl.iqrMs                   = vl.iqrMs;
        mvl.nValid                  = vl.nValid;
        mvl.distinctness            = vl.distinctness;
        mvl.isPrimary               = vl.isPrimary;
        row.velocityLayers.push_back (mvl);
    }
    row.cc1Layers.reserve (s.cc1Layers.size());
    for (const auto& cl : s.cc1Layers)
    {
        MasterCc1Layer mcl;
        mcl.cc1                     = cl.cc1;
        mcl.minCc1                  = cl.minCc1;
        mcl.maxCc1                  = cl.maxCc1;
        mcl.recommendedTrackDelayMs = cl.recommendedTrackDelayMs;
        mcl.medianMs                = cl.medianMs;
        mcl.ciLowMs                 = cl.ciLowMs;
        mcl.ciHighMs                = cl.ciHighMs;
        mcl.iqrMs                   = cl.iqrMs;
        mcl.nValid                  = cl.nValid;
        row.cc1Layers.push_back (mcl);
    }
    row.nValid                  = s.nValid;
    row.nTotal                  = s.nTotal;
    row.upDownSpreadMs          = s.upDownSpreadMs.value_or (0.0);
    row.meanYinConfidence       = s.meanYinConfidence.value_or (0.0);
    row.rrCount                 = s.rrCount;
    row.warnings.reserve (s.warnings.size());
    for (const auto& w : s.warnings)
    {
        // Master report shows aggregated headline values rather than the
        // primary-zone headline, so omit the contradictory primary-zone note.
        if (w.rfind ("Headline uses velocity zone", 0) == 0)
            continue;
        row.warnings.push_back (w);
    }
    row.suggestions.reserve (s.suggestions.size());
    for (const auto& sg : s.suggestions)
    {
        MasterSuggestion ms;
        ms.id             = sg.id;
        ms.severity       = sg.severity;
        ms.confidence     = sg.confidence;
        ms.autoApplicable = sg.autoApplicable;
        ms.title          = sg.title;
        ms.detail         = sg.detail;
        row.suggestions.push_back (std::move (ms));
    }
    return row;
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

/** Escape a UTF-8 string as a JSON string literal (including surrounding quotes).
 *  Also escapes `<`, `>`, `&`, `'`, and `</` via standard `\uXXXX` sequences so
 *  embedded JSON inside `<script>` can never break out of `<script>` tags or
 *  contain raw HTML/script payloads. */
std::string escapeJsonString (const std::string& s)
{
    std::string out;
    out.reserve (s.size() + 12);
    out.push_back ('"');
    for (const char ch : s)
    {
        const auto c = static_cast<unsigned char> (ch);
        switch (c)
        {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            case '<':  out += "\\u003c"; break;
            case '>':  out += "\\u003e"; break;
            case '&':  out += "\\u0026"; break;
            case '\'': out += "\\u0027"; break;
            default:
                if (c < 0x20)
                {
                    char buf[8];
                    std::snprintf (buf, sizeof (buf), "\\u%04x", static_cast<unsigned int> (c));
                    out += buf;
                }
                else
                {
                    out.push_back (static_cast<char> (c));
                }
                break;
        }
    }
    out.push_back ('"');
    return out;
}

std::string jsonNumber (double v)
{
    if (! std::isfinite (v))
        return "0";
    std::ostringstream os;
    os << std::fixed << std::setprecision (3) << v;
    auto str = os.str();
    // Trim trailing zeros after decimal point for compact JSON.
    if (str.find ('.') != std::string::npos)
    {
        while (! str.empty() && str.back() == '0')
            str.pop_back();
        if (! str.empty() && str.back() == '.')
            str.pop_back();
    }
    if (str == "-0")
        return "0";
    return str;
}

/** Convert a filesystem path to a browser-safe relative URL (forward slashes,
 *  percent-encoded spaces and URI-reserved chars in path segments). */
std::string computeRelativeHref (const std::string& reportPath,
                                 const std::string& projectDir,
                                 const juce::File&  outputHtmlFile)
{
    if (reportPath.empty())
        return {};

    juce::File reportFile = resolveRelativePath (
        reportPath,
        projectDir.empty() ? outputHtmlFile.getParentDirectory()
                           : juce::File (juce::String::fromUTF8 (projectDir.c_str())));

    juce::String rel;
    if (outputHtmlFile.getFullPathName().isNotEmpty())
        rel = reportFile.getRelativePathFrom (outputHtmlFile.getParentDirectory());
    else
        rel = reportFile.getFullPathName();

    rel = rel.replaceCharacter ('\\', '/');
    const std::string raw = rel.toStdString();

    std::string encoded;
    encoded.reserve (raw.size() + 8);
    const bool hasWinDrive = raw.size() >= 3
                             && ((raw[0] >= 'A' && raw[0] <= 'Z') || (raw[0] >= 'a' && raw[0] <= 'z'))
                             && raw[1] == ':'
                             && raw[2] == '/';
    for (std::size_t i = 0; i < raw.size(); ++i)
    {
        const auto c = static_cast<unsigned char> (raw[i]);
        const bool isDriveColon = hasWinDrive && i == 1;
        const bool safe = (c >= 'A' && c <= 'Z')
                          || (c >= 'a' && c <= 'z')
                          || (c >= '0' && c <= '9')
                          || c == '/' || c == '-' || c == '_' || c == '.' || c == '~'
                          || isDriveColon;
        if (safe)
        {
            encoded.push_back (static_cast<char> (c));
        }
        else
        {
            char buf[4];
            std::snprintf (buf, sizeof (buf), "%%%02X", static_cast<unsigned int> (c));
            encoded += buf;
        }
    }
    return encoded;
}

std::string buildReportJson (const MasterReportData& data, const juce::File& outputHtmlFile)
{
    std::ostringstream js;
    js << "{\n";
    js << "  \"title\": " << escapeJsonString (data.title) << ",\n";
    js << "  \"generatedUtc\": " << escapeJsonString (data.generatedUtc) << ",\n";
    js << "  \"planPath\": " << escapeJsonString (data.planPath) << ",\n";
    js << "  \"defaultTab\": \"all\",\n";
    js << "  \"counts\": {"
       << "\"totalInstruments\":" << data.totalInstruments
       << ",\"doneCount\":" << data.doneCount
       << ",\"failedCount\":" << data.failedCount
       << ",\"needsPrepCount\":" << data.needsPrepCount
       << ",\"skippedCount\":" << data.skippedCount
       << ",\"flaggedInstruments\":" << data.flaggedInstruments
       << ",\"flaggedArticulations\":" << data.flaggedArticulations
       << ",\"totalArticulations\":" << data.totalArticulations
       << "},\n";

    js << "  \"instruments\": [\n";
    for (std::size_t i = 0; i < data.instruments.size(); ++i)
    {
        const auto& inst = data.instruments[i];
        const auto href = computeRelativeHref (inst.reportHtmlPath, inst.projectDir, outputHtmlFile);

        js << "    {";
        js << "\"id\":" << escapeJsonString (inst.id) << ",";
        js << "\"library\":" << escapeJsonString (inst.library) << ",";
        js << "\"instrument\":" << escapeJsonString (inst.instrument) << ",";
        js << "\"pluginName\":" << escapeJsonString (inst.pluginName) << ",";
        js << "\"status\":" << escapeJsonString (inst.status) << ",";
        js << "\"projectDir\":" << escapeJsonString (inst.projectDir) << ",";
        js << "\"runDir\":" << escapeJsonString (inst.runDir) << ",";
        js << "\"reportHref\":" << escapeJsonString (href) << ",";
        js << "\"durationSec\":" << jsonNumber (inst.durationSec) << ",";
        js << "\"error\":" << escapeJsonString (inst.error) << ",";
        js << "\"setupNotes\":" << escapeJsonString (inst.setupNotes) << ",";
        js << "\"hasFlags\":" << (inst.hasFlags() ? "true" : "false") << ",";
        js << "\"hasErrors\":" << (inst.hasErrors() ? "true" : "false") << ",";

        js << "\"instrumentFlags\":[";
        for (std::size_t fi = 0; fi < inst.instrumentFlags.size(); ++fi)
        {
            const auto& f = inst.instrumentFlags[fi];
            if (fi > 0) js << ",";
            js << "{\"severity\":" << escapeJsonString (f.severity)
               << ",\"code\":" << escapeJsonString (f.code)
               << ",\"message\":" << escapeJsonString (f.message) << "}";
        }
        js << "],";

        js << "\"articulations\":[";
        for (std::size_t ai = 0; ai < inst.articulations.size(); ++ai)
        {
            const auto& a = inst.articulations[ai];
            if (ai > 0) js << ",";
            js << "{";
            js << "\"name\":" << escapeJsonString (a.name) << ",";
            js << "\"type\":" << escapeJsonString (a.type) << ",";
            js << "\"detector\":" << escapeJsonString (a.detector) << ",";
            js << "\"medianMs\":" << jsonNumber (a.medianMs) << ",";
            js << "\"recommendedTrackDelayMs\":" << a.recommendedTrackDelayMs << ",";
            js << "\"ciLowMs\":" << jsonNumber (a.ciLowMs) << ",";
            js << "\"ciHighMs\":" << jsonNumber (a.ciHighMs) << ",";
            js << "\"iqrMs\":" << jsonNumber (a.iqrMs) << ",";
            js << "\"velocityTiered\":" << (a.velocityTiered ? "true" : "false") << ",";
            js << "\"withinVelocityIqrMs\":" << jsonNumber (a.withinVelocityIqrMs) << ",";
            js << "\"velocityTrackDelaysMs\":{";
            {
                bool firstVel = true;
                for (const auto& [vel, delay] : a.velocityTrackDelaysMs)
                {
                    if (! firstVel) js << ",";
                    firstVel = false;
                    js << "\"" << vel << "\":" << delay;
                }
            }
            js << "},";
            js << "\"velocityLayers\":[";
            for (std::size_t vi = 0; vi < a.velocityLayers.size(); ++vi)
            {
                const auto& vl = a.velocityLayers[vi];
                if (vi > 0) js << ",";
                js << "{\"velocity\":" << vl.velocity
                   << ",\"minVelocity\":" << vl.minVelocity
                   << ",\"maxVelocity\":" << vl.maxVelocity
                   << ",\"recommendedTrackDelayMs\":" << vl.recommendedTrackDelayMs
                   << ",\"medianMs\":" << jsonNumber (vl.medianMs)
                   << ",\"ciLowMs\":" << jsonNumber (vl.ciLowMs)
                   << ",\"ciHighMs\":" << jsonNumber (vl.ciHighMs)
                   << ",\"iqrMs\":" << jsonNumber (vl.iqrMs)
                   << ",\"nValid\":" << vl.nValid
                   << ",\"distinctness\":" << escapeJsonString (vl.distinctness)
                   << ",\"isPrimary\":" << (vl.isPrimary ? "true" : "false") << "}";
            }
            js << "],";
            js << "\"cc1Layers\":[";
            for (std::size_t ci = 0; ci < a.cc1Layers.size(); ++ci)
            {
                const auto& cl = a.cc1Layers[ci];
                if (ci > 0) js << ",";
                js << "{\"cc1\":" << cl.cc1
                   << ",\"minCc1\":" << cl.minCc1
                   << ",\"maxCc1\":" << cl.maxCc1
                   << ",\"recommendedTrackDelayMs\":" << cl.recommendedTrackDelayMs
                   << ",\"medianMs\":" << jsonNumber (cl.medianMs)
                   << ",\"ciLowMs\":" << jsonNumber (cl.ciLowMs)
                   << ",\"ciHighMs\":" << jsonNumber (cl.ciHighMs)
                   << ",\"iqrMs\":" << jsonNumber (cl.iqrMs)
                   << ",\"nValid\":" << cl.nValid << "}";
            }
            js << "],";
            js << "\"nValid\":" << a.nValid << ",";
            js << "\"nTotal\":" << a.nTotal << ",";
            js << "\"upDownSpreadMs\":" << jsonNumber (a.upDownSpreadMs) << ",";
            js << "\"meanYinConfidence\":" << jsonNumber (a.meanYinConfidence) << ",";
            js << "\"rrCount\":" << a.rrCount << ",";
            js << "\"suggestions\":[";
            for (std::size_t si = 0; si < a.suggestions.size(); ++si)
            {
                const auto& sg = a.suggestions[si];
                if (si > 0) js << ",";
                js << "{\"id\":" << escapeJsonString (sg.id)
                   << ",\"severity\":" << escapeJsonString (sg.severity)
                   << ",\"confidence\":" << escapeJsonString (sg.confidence)
                   << ",\"autoApplicable\":" << (sg.autoApplicable ? "true" : "false")
                   << ",\"title\":" << escapeJsonString (sg.title)
                   << ",\"detail\":" << escapeJsonString (sg.detail) << "}";
            }
            js << "],";
            js << "\"hasFlags\":" << (a.hasFlags() ? "true" : "false") << ",";
            js << "\"hasErrors\":" << (a.hasErrors() ? "true" : "false") << ",";
            js << "\"flags\":[";
            for (std::size_t fi = 0; fi < a.flags.size(); ++fi)
            {
                const auto& f = a.flags[fi];
                if (fi > 0) js << ",";
                js << "{\"severity\":" << escapeJsonString (f.severity)
                   << ",\"code\":" << escapeJsonString (f.code)
                   << ",\"message\":" << escapeJsonString (f.message) << "}";
            }
            js << "]}";
        }
        js << "]}";
        if (i + 1 < data.instruments.size())
            js << ",";
        js << "\n";
    }
    js << "  ]\n";
    js << "}";
    return js.str();
}

const char* renderCss()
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
  --accent-soft: rgba(90, 169, 255, 0.16);
  --ok: #38c172;
  --ok-soft: rgba(56, 193, 114, 0.16);
  --warn: #f0ad4e;
  --warn-soft: rgba(240, 173, 78, 0.18);
  --bad: #e85d5d;
  --bad-soft: rgba(232, 93, 93, 0.18);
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
.container { max-width: 1480px; margin: 0 auto; }
h1 { margin: 0 0 6px; font-size: 26px; font-weight: 700; letter-spacing: -0.01em; }
.subtitle { color: var(--text-dim); margin: 0 0 20px; font-size: 13px; word-break: break-word; }
.kpi-grid {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(150px, 1fr));
  gap: 10px;
  margin-bottom: 22px;
}
.kpi-card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 8px;
  padding: 12px 14px;
}
.kpi-card .k { font-size: 11px; text-transform: uppercase; letter-spacing: 0.05em; color: var(--text-dim); }
.kpi-card .v { font-size: 22px; font-weight: 700; margin-top: 2px; font-variant-numeric: tabular-nums; }
.kpi-card .s { font-size: 11px; color: var(--text-dim); margin-top: 2px; }
.kpi-ok .v { color: var(--ok); }
.kpi-warn .v { color: var(--warn); }
.kpi-bad .v { color: var(--bad); }
.tabs {
  display: flex;
  gap: 8px;
  border-bottom: 1px solid var(--border);
  margin-bottom: 18px;
}
.tab-btn {
  background: transparent;
  color: var(--text-dim);
  border: 1px solid transparent;
  border-bottom: 2px solid transparent;
  padding: 9px 16px;
  font-size: 14px;
  font-weight: 600;
  cursor: pointer;
  display: inline-flex;
  align-items: center;
  gap: 8px;
  border-radius: 6px 6px 0 0;
}
.tab-btn:hover { color: var(--text); background: var(--surface); }
.tab-btn.active {
  color: var(--text);
  background: var(--surface);
  border-color: var(--border);
  border-bottom-color: var(--accent);
}
.tab-count {
  font-size: 11px;
  padding: 1px 7px;
  border-radius: 999px;
  background: var(--surface-alt);
  color: var(--text-dim);
  font-variant-numeric: tabular-nums;
}
.tab-count.has-flags { background: var(--warn-soft); color: #f6c978; }
.tab-count.has-errors { background: var(--bad-soft); color: #f48b8b; }
.tab-panel { display: none; }
.tab-panel.active { display: block; }
.all-clear {
  background: var(--ok-soft);
  border: 1px solid rgba(56, 193, 114, 0.35);
  color: #8df0b4;
  border-radius: 8px;
  padding: 18px 20px;
  font-weight: 500;
}
.triage-card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-left: 4px solid var(--warn);
  border-radius: 8px;
  padding: 14px 16px;
  margin-bottom: 14px;
}
.triage-card.severity-error { border-left-color: var(--bad); }
.triage-card.severity-info { border-left-color: var(--accent); }
.inst-card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-left: 4px solid var(--accent);
  border-radius: 8px;
  padding: 14px 16px;
  margin-bottom: 14px;
}
.inst-card.status-failed { border-left-color: var(--bad); }
.inst-card.status-pending, .inst-card.status-skipped { border-left-color: var(--text-dim); }
.triage-toggle {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  margin-top: 6px;
  font-size: 12px;
  color: var(--text-dim);
  cursor: pointer;
  user-select: none;
}
.triage-toggle input { cursor: pointer; accent-color: var(--accent); }
.triage-toggle:hover { color: var(--text); }
body:not(.show-details) .details-only { display: none !important; }
.triage-header {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 10px;
  margin-bottom: 10px;
}
.triage-title { font-size: 16px; font-weight: 700; }
.triage-meta { font-size: 12px; color: var(--text-dim); }
.triage-actions { margin-left: auto; display: flex; flex-wrap: wrap; gap: 8px; align-items: center; }
.btn {
  background: var(--surface-alt);
  color: var(--text);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 5px 11px;
  font-size: 12px;
  font-weight: 600;
  cursor: pointer;
  text-decoration: none;
  display: inline-flex;
  align-items: center;
  gap: 5px;
}
.btn:hover { border-color: var(--accent); color: var(--accent); text-decoration: none; }
.btn-primary { background: var(--accent-soft); border-color: rgba(90, 169, 255, 0.45); color: #9bcaff; }
.btn-sm { padding: 3px 8px; font-size: 11px; }
.pill {
  display: inline-block;
  padding: 2px 7px;
  border-radius: 999px;
  font-size: 11px;
  font-weight: 700;
  letter-spacing: 0.03em;
  white-space: nowrap;
}
.pill-error { background: var(--bad-soft); color: #f48b8b; }
.pill-warn  { background: var(--warn-soft); color: #f6c978; }
.pill-ok    { background: var(--ok-soft); color: #6ee7a0; }
.pill-info  { background: var(--accent-soft); color: #8ec5ff; }
.pill-dim   { background: var(--surface-alt); color: var(--text-dim); }
.flag-list { list-style: none; margin: 0 0 10px; padding: 0; display: flex; flex-direction: column; gap: 5px; }
.flag-item { display: flex; align-items: baseline; gap: 8px; font-size: 13px; }
.setup-notes {
  font-size: 12px;
  color: var(--text-dim);
  background: var(--surface-alt);
  border-radius: 6px;
  padding: 7px 10px;
  margin-bottom: 10px;
}
.toolbar {
  display: flex;
  flex-wrap: wrap;
  gap: 8px;
  align-items: center;
  margin-bottom: 12px;
}
.toolbar input[type="search"], .toolbar select {
  background: var(--surface);
  color: var(--text);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 7px 10px;
  font-size: 13px;
}
.toolbar input[type="search"] { flex: 1 1 240px; min-width: 180px; }
.toolbar select { min-width: 130px; }
.toolbar-spacer { margin-left: auto; display: flex; align-items: center; gap: 10px; }
.row-count { font-size: 12px; color: var(--text-dim); font-variant-numeric: tabular-nums; }
.panel {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 8px;
  overflow-x: auto;
}
table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }
th, td { padding: 7px 7px; text-align: left; border-bottom: 1px solid var(--border); vertical-align: top; font-size: 13px; }
th {
  font-size: 11px;
  text-transform: uppercase;
  letter-spacing: 0.04em;
  color: var(--text-dim);
  white-space: nowrap;
  user-select: none;
}
th.sortable { cursor: pointer; }
th.sortable:hover { color: var(--text); }
th[title] { text-decoration: underline dotted var(--text-dim); text-underline-offset: 3px; }
th[title]:not(.sortable) { cursor: help; }
th.sort-asc::after { content: " \25B2"; color: var(--accent); }
th.sort-desc::after { content: " \25BC"; color: var(--accent); }
td.num, th.num { text-align: right; white-space: nowrap; }
td.num .sub { white-space: normal; line-height: 1.4; margin-left: auto; }
td.delay-col { min-width: 145px; }
.vel-line { display: block; white-space: nowrap; color: var(--accent); font-weight: 500; }
td.triage-col { min-width: 150px; max-width: 260px; font-size: 12px; }
tr:last-child td { border-bottom: none; }
tbody tr:hover { background: var(--surface-alt); }
a { color: var(--accent); text-decoration: none; }
a:hover { text-decoration: underline; }
.mono { font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-weight: 600; }
.sub { display: block; font-size: 11px; color: var(--text-dim); margin-top: 2px; }
.empty-row { text-align: center; color: var(--text-dim); padding: 24px; }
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
  }
  body { padding: 12px; font-size: 12px; }
  .toolbar, .tabs, .btn { display: none !important; }
  .tab-panel { display: block !important; }
}
)CSS";
}

const char* renderScript()
{
    return R"JS(
(function() {
  const dataEl = document.getElementById('report-data');
  const DATA = JSON.parse(dataEl.textContent);

  function escHtml(s) {
    return String(s == null ? '' : s)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  }

  function fmtNum(v, digits) {
    if (v == null || !isFinite(v)) return '—';
    return Number(v).toFixed(digits);
  }

  function fmtDelay(ms) {
    if (ms == null || !isFinite(ms)) return '—';
    const n = Math.round(ms);
    return (n > 0 ? '+' : '') + n + ' ms';
  }

  function formatVelDelaysHtml(map) {
    if (!map) return '';
    const keys = Object.keys(map).map(Number).filter(isFinite).sort(function(a, b) { return a - b; });
    if (keys.length === 0) return '';
    return '<span class="sub">' + keys.map(function(k) {
      const v = Math.round(map[String(k)]);
      return '<span class="vel-line">v' + k + ': ' + (v > 0 ? '+' : '') + v + ' ms</span>';
    }).join('') + '</span>';
  }

  function statusPill(status) {
    const s = String(status || 'pending');
    if (s === 'done') return '<span class="pill pill-ok">DONE</span>';
    if (s === 'failed') return '<span class="pill pill-error">FAILED</span>';
    if (s === 'needs_prep') return '<span class="pill pill-warn">NEEDS PREP</span>';
    if (s === 'running') return '<span class="pill pill-info">RUNNING</span>';
    return '<span class="pill pill-dim">' + escHtml(s.toUpperCase()) + '</span>';
  }

  function severityPill(sev) {
    if (sev === 'error') return '<span class="pill pill-error">ERROR</span>';
    if (sev === 'info')  return '<span class="pill pill-info">FYI</span>';
    return '<span class="pill pill-warn">WARN</span>';
  }

  function matchesSeverityLevel(flagSev, minLevel) {
    if (minLevel === 'error') return flagSev === 'error';
    if (minLevel === 'warn')  return flagSev === 'error' || flagSev === 'warning';
    return true;
  }

  function copyPath(text, btn) {
    const done = function() {
      const orig = btn.textContent;
      btn.textContent = 'Copied!';
      setTimeout(function() { btn.textContent = orig; }, 1400);
    };
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(text).then(done).catch(function() {
        fallbackCopy(text);
        done();
      });
    } else {
      fallbackCopy(text);
      done();
    }
  }

  function fallbackCopy(text) {
    const ta = document.createElement('textarea');
    ta.value = text;
    ta.style.position = 'fixed';
    ta.style.opacity = '0';
    document.body.appendChild(ta);
    ta.focus();
    ta.select();
    try { document.execCommand('copy'); } catch (e) {}
    document.body.removeChild(ta);
  }

  // Tab switching
  const tabBtns = document.querySelectorAll('.tab-btn');
  let activeTabId = DATA.defaultTab || 'all';
  function activateTab(tabId, shouldRender) {
    activeTabId = tabId;
    const showDetails = (tabId === 'details');
    document.body.classList.toggle('show-details', showDetails);
    const panelId = (tabId === 'triage') ? 'panel-triage' : 'panel-all';
    tabBtns.forEach(function(b) {
      b.classList.toggle('active', b.getAttribute('data-tab') === tabId);
    });
    document.querySelectorAll('.tab-panel').forEach(function(p) {
      p.classList.toggle('active', p.id === panelId);
    });
    if (shouldRender && tabId !== 'triage') {
      renderAllTable();
    }
  }
  tabBtns.forEach(function(b) {
    b.addEventListener('click', function() {
      activateTab(b.getAttribute('data-tab'), true);
    });
  });
  activateTab(DATA.defaultTab || 'all', false);

  // Render Needs Attention tab
  const triageSevEl = document.getElementById('triage-severity');
  const triageCountEl = document.getElementById('triage-count');

  function renderTriage() {
    const root = document.getElementById('triage-list');
    const minLevel = triageSevEl ? triageSevEl.value : 'warn';

    const matched = [];
    let matchedArtCount = 0;
    DATA.instruments.forEach(function(inst) {
      const instFlags = (inst.instrumentFlags || []).filter(function(f) {
        return matchesSeverityLevel(f.severity, minLevel);
      });
      const artEntries = [];
      (inst.articulations || []).forEach(function(a) {
        const aFlags = (a.flags || []).filter(function(f) {
          return matchesSeverityLevel(f.severity, minLevel);
        });
        if (aFlags.length > 0) {
          artEntries.push({ art: a, flags: aFlags });
        }
      });
      if (instFlags.length > 0 || artEntries.length > 0) {
        const allVisFlags = instFlags.concat(
          artEntries.reduce(function(acc, e) { return acc.concat(e.flags); }, [])
        );
        const hasErr = allVisFlags.some(function(f) { return f.severity === 'error'; });
        const hasWarn = allVisFlags.some(function(f) { return f.severity === 'warning'; });
        matchedArtCount += artEntries.length;
        matched.push({
          inst: inst,
          instFlags: instFlags,
          artEntries: artEntries,
          hasErr: hasErr,
          hasWarn: hasWarn
        });
      }
    });

    if (triageCountEl) {
      triageCountEl.textContent = matched.length + ' instrument' + (matched.length === 1 ? '' : 's')
        + ' (' + matchedArtCount + ' articulation' + (matchedArtCount === 1 ? '' : 's') + ')';
    }

    if (matched.length === 0) {
      const emptyMsg = minLevel === 'error'
        ? 'No instruments have errors.'
        : (minLevel === 'info'
            ? 'All measured instruments passed triage checks with no warnings, errors, or FYI notes.'
            : 'All measured instruments passed triage checks with no warnings or errors.');
      root.innerHTML = '<div class="all-clear">' + emptyMsg + '</div>';
      return;
    }

    const parts = [];
    matched.forEach(function(entry, idx) {
      const inst = entry.inst;
      const sevClass = entry.hasErr ? 'severity-error' : (entry.hasWarn ? 'severity-warn' : 'severity-info');
      const headerPill = entry.hasErr
        ? '<span class="pill pill-error">ERROR</span>'
        : (entry.hasWarn ? '<span class="pill pill-warn">WARN</span>' : '<span class="pill pill-info">FYI</span>');
      const title = (inst.library ? inst.library + ' — ' : '') + (inst.instrument || inst.id);
      parts.push('<div class="triage-card ' + sevClass + '">');
      parts.push('<div class="triage-header">');
      parts.push('<span class="triage-title">' + escHtml(title) + '</span>');
      parts.push(statusPill(inst.status));
      parts.push(headerPill);
      if (inst.pluginName) {
        parts.push('<span class="triage-meta">' + escHtml(inst.pluginName) + '</span>');
      }
      parts.push('<div class="triage-actions">');
      if (inst.reportHref) {
        parts.push('<a class="btn btn-primary" href="' + escHtml(inst.reportHref) + '">Open report.html</a>');
      }
      if (inst.projectDir) {
        parts.push('<button type="button" class="btn copy-path-btn" data-inst-idx="' + idx + '">Copy Project Path</button>');
      }
      parts.push('</div></div>');

      if (entry.instFlags.length > 0) {
        parts.push('<ul class="flag-list">');
        entry.instFlags.forEach(function(f) {
          parts.push('<li class="flag-item">' + severityPill(f.severity) + '<span>' + escHtml(f.message) + '</span></li>');
        });
        parts.push('</ul>');
      }

      if (inst.setupNotes) {
        parts.push('<div class="setup-notes"><strong>Setup Notes:</strong> ' + escHtml(inst.setupNotes) + '</div>');
      }

      if (entry.artEntries.length > 0) {
        parts.push('<div class="panel"><table><thead><tr>' +
          '<th>Articulation</th><th>Type</th>' +
          '<th class="num" title="Recommended DAW negative track delay (-round(median onset)). Negative values shift MIDI earlier so notes land on the beat.">Track Delay</th>' +
          '<th class="num" title="Median measured onset delay in milliseconds across all valid inlier cells (50th percentile).">Median</th>' +
          '<th class="num" title="95% bootstrap confidence interval for the median onset delay. Narrower intervals indicate higher precision.">95% CI</th>' +
          '<th class="num" title="Interquartile range (p75 minus p25) of valid inlier onsets. Measures typical note-to-note timing spread while ignoring extreme outliers.">IQR</th>' +
          '<th class="num" title="Valid inlier cells out of total measured cells (valid / total) after filtering silent or outlier takes.">Valid</th>' +
          '<th title="Automated QA flags (ERROR, WARN, and optional FYI notes).">Flags</th>' +
          '</tr></thead><tbody>');
        entry.artEntries.forEach(function(ae) {
          const a = ae.art;
          const hasCi = isFinite(a.ciLowMs) && isFinite(a.ciHighMs)
            && a.ciHighMs >= a.ciLowMs && (a.ciHighMs !== 0 || a.ciLowMs !== 0);
          const ciStr = hasCi
            ? (fmtNum(a.ciLowMs, 1) + '–' + fmtNum(a.ciHighMs, 1) + ' ms')
            : '—';
          const flagHtml = ae.flags.map(function(f) {
            return '<div class="flag-item">' + severityPill(f.severity) + '<span>' + escHtml(f.message) + '</span></div>';
          }).join('');
          parts.push('<tr>' +
            '<td><strong>' + escHtml(a.name) + '</strong>' + (a.detector ? '<span class="sub">' + escHtml(a.detector) + '</span>' : '') + '</td>' +
            '<td><span class="pill pill-info">' + escHtml(a.type) + '</span></td>' +
            '<td class="num mono">' + (a.nValid > 0 ? escHtml(fmtDelay(a.recommendedTrackDelayMs)) : '—') + '</td>' +
            '<td class="num">' + (a.nValid > 0 ? fmtNum(a.medianMs, 1) + ' ms' : '—') + '</td>' +
            '<td class="num">' + escHtml(ciStr) + '</td>' +
            '<td class="num">' + (a.nValid > 0 ? fmtNum(a.iqrMs, 1) + ' ms' : '—') + '</td>' +
            '<td class="num">' + a.nValid + '/' + a.nTotal + '</td>' +
            '<td>' + flagHtml + '</td>' +
            '</tr>');
        });
        parts.push('</tbody></table></div>');
      }

      parts.push('</div>');
    });

    root.innerHTML = parts.join('');
    root.querySelectorAll('.copy-path-btn').forEach(function(btn) {
      btn.addEventListener('click', function() {
        const i = Number(btn.getAttribute('data-inst-idx'));
        if (matched[i] && matched[i].inst && matched[i].inst.projectDir) {
          copyPath(matched[i].inst.projectDir, btn);
        }
      });
    });
  }

  if (triageSevEl) {
    triageSevEl.addEventListener('change', renderTriage);
  }

  // Flatten rows for All Measurements table
  const ALL_ROWS = [];
  DATA.instruments.forEach(function(inst) {
    if (inst.articulations && inst.articulations.length > 0) {
      inst.articulations.forEach(function(a) {
        const combinedFlags = (inst.instrumentFlags || []).concat(a.flags || []);
        const hasErr = combinedFlags.some(function(f) { return f.severity === 'error'; });
        ALL_ROWS.push({
          library: inst.library || '',
          instrument: inst.instrument || inst.id || '',
          id: inst.id || '',
          pluginName: inst.pluginName || '',
          status: inst.status || 'pending',
          projectDir: inst.projectDir || '',
          reportHref: inst.reportHref || '',
          articulation: a.name || '',
          type: a.type || '',
          rrCount: (a.rrCount != null && a.rrCount > 0) ? a.rrCount : null,
          detector: a.detector || '',
          recommendedTrackDelayMs: a.nValid > 0 ? a.recommendedTrackDelayMs : null,
          medianMs: a.nValid > 0 ? a.medianMs : null,
          ciLowMs: a.ciLowMs,
          ciHighMs: a.ciHighMs,
          ciWidthMs: (isFinite(a.ciLowMs) && isFinite(a.ciHighMs)
            && a.ciHighMs >= a.ciLowMs && (a.ciHighMs !== 0 || a.ciLowMs !== 0))
            ? (a.ciHighMs - a.ciLowMs) : null,
          iqrMs: a.nValid > 0 ? a.iqrMs : null,
          velocityTiered: !!a.velocityTiered,
          withinVelocityIqrMs: a.withinVelocityIqrMs != null ? a.withinVelocityIqrMs : 0,
          velocityTrackDelaysMs: a.velocityTrackDelaysMs || {},
          velocityLayers: a.velocityLayers || [],
          cc1Layers: a.cc1Layers || [],
          isPlaceholder: false,
          nValid: a.nValid,
          nTotal: a.nTotal,
          suggestions: a.suggestions || [],
          suggestionCount: (a.suggestions || []).length,
          flags: combinedFlags,
          hasFlags: combinedFlags.some(function(f) { return f.severity === 'error' || f.severity === 'warning'; }),
          hasErrors: hasErr
        });
      });
    } else {
      const flags = inst.instrumentFlags || [];
      const hasErr = flags.some(function(f) { return f.severity === 'error'; });
      ALL_ROWS.push({
        library: inst.library || '',
        instrument: inst.instrument || inst.id || '',
        id: inst.id || '',
        pluginName: inst.pluginName || '',
        status: inst.status || 'pending',
        projectDir: inst.projectDir || '',
        reportHref: inst.reportHref || '',
        articulation: '—',
        type: '',
        rrCount: null,
        detector: '',
        recommendedTrackDelayMs: null,
        medianMs: null,
        ciLowMs: 0,
        ciHighMs: 0,
        ciWidthMs: null,
        iqrMs: null,
        velocityTiered: false,
        withinVelocityIqrMs: 0,
        velocityTrackDelaysMs: {},
        velocityLayers: [],
        cc1Layers: [],
        isPlaceholder: true,
        nValid: 0,
        nTotal: 0,
        suggestions: [],
        suggestionCount: 0,
        flags: flags,
        hasFlags: flags.some(function(f) { return f.severity === 'error' || f.severity === 'warning'; }),
        hasErrors: hasErr
      });
    }
  });

  // Populate filter dropdowns
  function populateSelect(id, values) {
    const sel = document.getElementById(id);
    const uniq = Array.from(new Set(values.filter(Boolean))).sort();
    uniq.forEach(function(v) {
      const opt = document.createElement('option');
      opt.value = v;
      opt.textContent = v;
      sel.appendChild(opt);
    });
  }
  populateSelect('filter-library', ALL_ROWS.map(function(r) { return r.library; }));
  populateSelect('filter-plugin', ALL_ROWS.map(function(r) { return r.pluginName; }));
  populateSelect('filter-type', ALL_ROWS.map(function(r) { return r.type; }));

  let sortKey = 'articulation';
  let sortDir = 1;
  let currentFiltered = ALL_ROWS.slice();

  function getFilteredRows() {
    const q = document.getElementById('search-input').value.trim().toLowerCase();
    const lib = document.getElementById('filter-library').value;
    const plug = document.getElementById('filter-plugin').value;
    const typ = document.getElementById('filter-type').value;
    const st = document.getElementById('filter-status').value;

    return ALL_ROWS.filter(function(r) {
      if (lib && r.library !== lib) return false;
      if (plug && r.pluginName !== plug) return false;
      if (typ && r.type !== typ) return false;
      if (st === 'flagged' && !r.hasFlags) return false;
      if (st === 'errors' && !r.hasErrors) return false;
      if (st === 'clean' && r.hasFlags) return false;
      if (st && st !== 'flagged' && st !== 'errors' && st !== 'clean' && r.status !== st) return false;
      if (q) {
        const hay = [
          r.library, r.instrument, r.id, r.pluginName, r.status,
          r.articulation, r.type, r.detector,
          r.flags.map(function(f) { return f.message; }).join(' ')
        ].join(' ').toLowerCase();
        if (hay.indexOf(q) === -1) return false;
      }
      return true;
    });
  }

  function sortRows(rows) {
    return rows.slice().sort(function(a, b) {
      let va = a[sortKey];
      let vb = b[sortKey];
      if (sortKey === 'flags') {
        va = (a.hasErrors ? 2 : (a.hasFlags ? 1 : 0));
        vb = (b.hasErrors ? 2 : (b.hasFlags ? 1 : 0));
      }
      if (va == null && vb == null) return 0;
      if (va == null) return 1;
      if (vb == null) return -1;
      if (typeof va === 'number' && typeof vb === 'number') {
        return (va - vb) * sortDir;
      }
      return String(va).localeCompare(String(vb)) * sortDir;
    });
  }

  function renderAllTable() {
    const isDetails = (activeTabId === 'details');
    const digits = isDetails ? 1 : 0;
    const filtered = getFilteredRows().filter(function(r) {
      return isDetails || !r.isPlaceholder;
    });
    currentFiltered = sortRows(filtered);

    const totalRealRows = ALL_ROWS.filter(function(r) { return isDetails || !r.isPlaceholder; }).length;
    const container = document.getElementById('all-cards');
    if (filtered.length === 0) {
      document.getElementById('row-count').textContent = '0 of ' + totalRealRows + ' rows';
      container.innerHTML = '<div class="panel"><div class="empty-row">No measurements match the current filter.</div></div>';
      return;
    }

    // Group filtered rows by library + instrument (preserving plan order)
    const groups = [];
    const groupMap = Object.create(null);
    filtered.forEach(function(r) {
      const gKey = r.library + '\u0000' + r.instrument + '\u0000' + r.id;
      let g = groupMap[gKey];
      if (!g) {
        g = {
          library: r.library,
          instrument: r.instrument,
          id: r.id,
          pluginName: r.pluginName,
          status: r.status,
          reportHref: r.reportHref,
          rows: []
        };
        groupMap[gKey] = g;
        groups.push(g);
      }
      g.rows.push(r);
    });

    document.getElementById('row-count').textContent =
      filtered.length + ' of ' + totalRealRows + ' rows · ' + groups.length + ' instrument' + (groups.length === 1 ? '' : 's');

    function thSortable(key, label, extraClass, tip) {
      const activeCls = (sortKey === key) ? (sortDir === 1 ? ' sort-asc' : ' sort-desc') : '';
      const tipAttr = tip ? (' title="' + escHtml(tip) + '"') : '';
      return '<th class="sortable' + activeCls + (extraClass ? ' ' + extraClass : '') + '" data-sort="' + key + '"' + tipAttr + '>' + label + '</th>';
    }

    function fmtCi(lo, hi, d) {
      if (!isFinite(lo) || !isFinite(hi) || hi < lo || (lo === 0 && hi === 0)) return '—';
      return fmtNum(lo, d) + '–' + fmtNum(hi, d) + ' ms';
    }

    const parts = [];
    groups.forEach(function(g) {
      const title = (g.library ? g.library + ' — ' : '') + (g.instrument || g.id);
      const titleHtml = g.reportHref
        ? '<a href="' + escHtml(g.reportHref) + '">' + escHtml(title) + '</a>'
        : escHtml(title);
      const realRows = g.rows.filter(function(r) { return !r.isPlaceholder; });
      const rows = sortRows(realRows);

      parts.push('<div class="inst-card status-' + escHtml(g.status || 'pending') + '">');
      parts.push('<div class="triage-header">');
      parts.push('<span class="triage-title">' + titleHtml + '</span>');
      parts.push('<span class="details-only">' + statusPill(g.status) + '</span>');
      if (g.pluginName) {
        parts.push('<span class="triage-meta">' + escHtml(g.pluginName) + '</span>');
      }
      parts.push('<span class="triage-meta">' + realRows.length + ' articulation' + (realRows.length === 1 ? '' : 's') + '</span>');
      parts.push('<div class="triage-actions">');
      if (g.reportHref) {
        parts.push('<a class="btn btn-primary" href="' + escHtml(g.reportHref) + '">Open report.html</a>');
      }
      parts.push('</div></div>');

      if (rows.length === 0) {
        parts.push('<div class="panel"><div class="empty-row">No articulations measured (' + escHtml(g.status || 'pending') + ').</div></div>');
        parts.push('</div>');
        return;
      }

      const delayLabel = isDetails ? 'Track Delay' : 'Track Delay (Median)';
      parts.push('<div class="panel"><table><thead><tr>' +
        thSortable('articulation', 'Articulation', '', '') +
        thSortable('type', 'Type', '', '') +
        thSortable('rrCount', 'RR', 'num', 'Detected round-robin count (number of alternating sample variations per note).') +
        thSortable('recommendedTrackDelayMs', delayLabel, 'num', 'Recommended DAW negative track delay (-round(median onset)). Negative values shift MIDI earlier so notes land on the beat. For velocity-tiered articulations, per-velocity delays and MIDI ranges are listed below.') +
        thSortable('medianMs', 'Median', 'num details-only', 'Median measured onset delay in milliseconds across all valid inlier cells (50th percentile).') +
        thSortable('ciWidthMs', '95% CI', 'num', '95% bootstrap confidence interval for the median onset delay. Narrower intervals indicate higher statistical precision.') +
        thSortable('iqrMs', 'IQR', 'num', 'Interquartile range (p75 minus p25) of valid inlier onsets. Measures typical note-to-note timing spread while ignoring extreme outliers.') +
        thSortable('nValid', 'Valid', 'num', 'Valid inlier cells out of total measured cells (valid / total) after filtering silent or outlier takes.') +
        thSortable('suggestionCount', 'Suggestions', 'num details-only', 'Automated suggestions generated for this articulation (hover count for titles).') +
        thSortable('flags', 'Triage', 'details-only', 'Automated QA warnings (e.g. wide CI, high IQR, low valid rate, or pitch/direction spread) that may warrant inspection.') +
        '</tr></thead><tbody>');

      rows.forEach(function(r) {
        const ciStr = fmtCi(r.ciLowMs, r.ciHighMs, digits);
        let triageHtml = '<span class="pill pill-ok">OK</span>';
        if (r.hasFlags) {
          triageHtml = r.flags.map(function(f) {
            return '<div class="flag-item">' + severityPill(f.severity) + '<span>' + escHtml(f.message) + '</span></div>';
          }).join('');
        }

        const hasLayers = r.velocityLayers && r.velocityLayers.length >= 2;
        let velDelaysHtml = '';
        let velMedianHtml = '';
        let velCiHtml = '';
        let velIqrHtml = '';
        let velValidHtml = '';
        if (hasLayers) {
          velDelaysHtml = '<span class="sub">' + r.velocityLayers.map(function(vl) {
            const velLbl = (vl.minVelocity > 0 && vl.maxVelocity > vl.minVelocity)
              ? ('v' + vl.minVelocity + '–' + vl.maxVelocity)
              : ('v' + vl.velocity);
            return '<span class="vel-line">' + velLbl + ': ' + escHtml(fmtDelay(vl.recommendedTrackDelayMs)) + '</span>';
          }).join('') + '</span>';
          velMedianHtml = '<span class="sub">' + r.velocityLayers.map(function(vl) {
            return '<span class="vel-line">' + fmtNum(vl.medianMs, digits) + ' ms</span>';
          }).join('') + '</span>';
          velCiHtml = '<span class="sub">' + r.velocityLayers.map(function(vl) {
            return '<span class="vel-line">' + escHtml(fmtCi(vl.ciLowMs, vl.ciHighMs, digits)) + '</span>';
          }).join('') + '</span>';
          velIqrHtml = '<span class="sub">' + r.velocityLayers.map(function(vl) {
            return '<span class="vel-line">' + fmtNum(vl.iqrMs, digits) + ' ms</span>';
          }).join('') + '</span>';
          velValidHtml = '<span class="sub">' + r.velocityLayers.map(function(vl) {
            return '<span class="vel-line">' + vl.nValid + '</span>';
          }).join('') + '</span>';
        } else if (r.velocityTiered) {
          velDelaysHtml = formatVelDelaysHtml(r.velocityTrackDelaysMs);
        }

        const hasCc1Layers = r.cc1Layers && r.cc1Layers.length >= 2;
        const cc1Flag = (r.flags || []).find(function(f) {
          return f && f.message && f.message.indexOf('CC1 spread:') !== -1;
        });
        const cc1Dependent = hasCc1Layers || !!cc1Flag;
        let cc1DetailHtml = '';
        if (hasCc1Layers) {
          velDelaysHtml += '<span class="sub">' + r.cc1Layers.map(function(cl) {
            const cc1Lbl = (cl.minCc1 >= 0 && cl.maxCc1 > cl.minCc1)
              ? ('CC1 ' + cl.minCc1 + '–' + cl.maxCc1)
              : ('CC1=' + cl.cc1);
            return '<span class="vel-line">' + cc1Lbl + ': ' + escHtml(fmtDelay(cl.recommendedTrackDelayMs)) + '</span>';
          }).join('') + '</span>';
          velMedianHtml += '<span class="sub">' + r.cc1Layers.map(function(cl) {
            return '<span class="vel-line">' + fmtNum(cl.medianMs, digits) + ' ms</span>';
          }).join('') + '</span>';
          velCiHtml += '<span class="sub">' + r.cc1Layers.map(function(cl) {
            return '<span class="vel-line">' + escHtml(fmtCi(cl.ciLowMs, cl.ciHighMs, digits)) + '</span>';
          }).join('') + '</span>';
          velIqrHtml += '<span class="sub">' + r.cc1Layers.map(function(cl) {
            return '<span class="vel-line">' + fmtNum(cl.iqrMs, digits) + ' ms</span>';
          }).join('') + '</span>';
          velValidHtml += '<span class="sub">' + r.cc1Layers.map(function(cl) {
            return '<span class="vel-line">' + cl.nValid + '</span>';
          }).join('') + '</span>';
        } else if (cc1Flag) {
          const msg = cc1Flag.message;
          const idx = msg.indexOf('CC1 spread:');
          cc1DetailHtml = '<span class="sub"><span class="vel-line">'
            + escHtml(msg.slice(idx)) + '</span></span>';
        }

        const bimodalSg = (r.suggestions || []).find(function(sg) {
          return sg && sg.id === 'bimodal_distribution';
        });
        const intervalWarnSg = (r.suggestions || []).find(function(sg) {
          return sg && sg.id === 'interval_scaling' && sg.severity === 'warn';
        });
        let bimodalDetailHtml = '';
        if (bimodalSg) {
          bimodalDetailHtml = '<span class="sub"><span class="vel-line">'
            + escHtml(bimodalSg.title) + '</span></span>';
        } else if (intervalWarnSg) {
          const dtxt = intervalWarnSg.detail || '';
          const dashIdx = dtxt.indexOf(' —');
          const summary = dashIdx > 0 ? dtxt.slice(0, dashIdx) : (intervalWarnSg.title || dtxt);
          bimodalDetailHtml = '<span class="sub"><span class="vel-line">'
            + escHtml('Interval-dependent: ' + summary) + '</span></span>';
        }

        const iqrCellHtml = r.iqrMs != null
          ? (fmtNum(r.iqrMs, digits) + ' ms' + velIqrHtml)
          : '—';
        const suggTip = (r.suggestions && r.suggestions.length > 0)
          ? r.suggestions.map(function(sg) { return sg.title; }).join('\n')
          : '';
        const suggCellHtml = (r.suggestionCount > 0)
          ? ('<span class="pill pill-info" title="' + escHtml(suggTip) + '">' + r.suggestionCount + '</span>')
          : '—';
        parts.push('<tr>' +
          '<td><strong>' + escHtml(r.articulation) + '</strong>'
            + (r.velocityTiered ? ' <span class="pill pill-info">Velocity-tiered</span>' : '')
            + (cc1Dependent ? ' <span class="pill pill-info">CC1-dependent</span>' : '')
            + (bimodalSg ? ' <span class="pill pill-warn">Bimodal</span>' : '')
            + (!bimodalSg && intervalWarnSg ? ' <span class="pill pill-warn">Interval-dependent</span>' : '')
            + (r.detector ? '<span class="sub details-only">' + escHtml(r.detector) + '</span>' : '') + '</td>' +
          '<td>' + (r.type ? '<span class="pill pill-info">' + escHtml(r.type) + '</span>' : '—') + '</td>' +
          '<td class="num mono">' + (r.rrCount != null ? (r.rrCount + 'x') : '—') + '</td>' +
          '<td class="num mono delay-col">' + escHtml(fmtDelay(r.recommendedTrackDelayMs))
            + velDelaysHtml + cc1DetailHtml + bimodalDetailHtml + '</td>' +
          '<td class="num details-only">' + (r.medianMs != null ? fmtNum(r.medianMs, digits) + ' ms' + velMedianHtml : '—') + '</td>' +
          '<td class="num">' + escHtml(ciStr) + velCiHtml + '</td>' +
          '<td class="num">' + iqrCellHtml + '</td>' +
          '<td class="num">' + (r.nTotal > 0 ? (r.nValid + '/' + r.nTotal) : '—') + velValidHtml + '</td>' +
          '<td class="num details-only">' + suggCellHtml + '</td>' +
          '<td class="triage-col details-only">' + triageHtml + '</td>' +
          '</tr>');
      });

      parts.push('</tbody></table></div>');
      parts.push('</div>');
    });

    container.innerHTML = parts.join('');
    container.querySelectorAll('th.sortable').forEach(function(th) {
      th.addEventListener('click', function() {
        const key = th.getAttribute('data-sort');
        if (sortKey === key) {
          sortDir = -sortDir;
        } else {
          sortKey = key;
          sortDir = 1;
        }
        renderAllTable();
      });
    });
  }

  ['search-input', 'filter-library', 'filter-plugin', 'filter-type', 'filter-status'].forEach(function(id) {
    const el = document.getElementById(id);
    el.addEventListener(id === 'search-input' ? 'input' : 'change', renderAllTable);
  });

  // Export CSV
  function csvCell(v) {
    let s = String(v == null ? '' : v);
    if (/^[=+@\t\r]/.test(s) || (s.charAt(0) === '-' && !/^-?\d+(\.\d+)?$/.test(s))) {
      s = "'" + s;
    }
    if (/[",\r\n]/.test(s)) return '"' + s.replace(/"/g, '""') + '"';
    return s;
  }
  function formatLayerSummaryText(r) {
    const parts = [];
    if (r.velocityLayers && r.velocityLayers.length >= 2) {
      r.velocityLayers.forEach(function(vl) {
        const lbl = (vl.minVelocity > 0 && vl.maxVelocity > vl.minVelocity)
          ? ('v' + vl.minVelocity + '–' + vl.maxVelocity)
          : ('v' + vl.velocity);
        parts.push(lbl + ': ' + fmtDelay(vl.recommendedTrackDelayMs));
      });
    } else if (r.velocityTiered && r.velocityTrackDelaysMs) {
      Object.keys(r.velocityTrackDelaysMs)
        .sort(function(a, b) { return Number(a) - Number(b); })
        .forEach(function(k) {
          parts.push('v' + k + ': ' + fmtDelay(r.velocityTrackDelaysMs[k]));
        });
    }
    if (r.cc1Layers && r.cc1Layers.length >= 2) {
      r.cc1Layers.forEach(function(cl) {
        const lbl = (cl.minCc1 >= 0 && cl.maxCc1 > cl.minCc1)
          ? ('CC1 ' + cl.minCc1 + '–' + cl.maxCc1)
          : ('CC1=' + cl.cc1);
        parts.push(lbl + ': ' + fmtDelay(cl.recommendedTrackDelayMs));
      });
    }
    return parts.join('; ');
  }

  document.getElementById('export-csv-btn').addEventListener('click', function() {
    const headers = [
      'library', 'instrument', 'plugin', 'status', 'articulation', 'type', 'round_robins',
      'detector', 'recommended_track_delay_ms', 'layer_delays', 'median_ms', 'ci_low_ms',
      'ci_high_ms', 'iqr_ms', 'n_valid', 'n_total', 'flags'
    ];
    const lines = [headers.join(',')];
    currentFiltered.forEach(function(r) {
      lines.push([
        r.library,
        r.instrument,
        r.pluginName,
        r.status,
        r.articulation === '—' ? '' : r.articulation,
        r.type,
        r.rrCount != null ? r.rrCount : '',
        r.detector,
        r.recommendedTrackDelayMs != null ? r.recommendedTrackDelayMs : '',
        formatLayerSummaryText(r),
        r.medianMs != null ? fmtNum(r.medianMs, 2) : '',
        r.ciWidthMs != null ? fmtNum(r.ciLowMs, 2) : '',
        r.ciWidthMs != null ? fmtNum(r.ciHighMs, 2) : '',
        r.iqrMs != null ? fmtNum(r.iqrMs, 2) : '',
        r.nTotal > 0 ? r.nValid : '',
        r.nTotal > 0 ? r.nTotal : '',
        r.flags.map(function(f) { return f.severity.toUpperCase() + ': ' + f.message; }).join('; ')
      ].map(csvCell).join(','));
    });
    const blob = new Blob([lines.join('\n') + '\n'], { type: 'text/csv;charset=utf-8' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = 'master_report.csv';
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    setTimeout(function() { URL.revokeObjectURL(url); }, 1000);
  });

  const copyMdBtn = document.getElementById('copy-md-btn');
  if (copyMdBtn) {
    copyMdBtn.addEventListener('click', function() {
      const mdLines = ['# ' + (DATA.title || 'Track Delay Summary'), ''];
      const groups = [];
      const gMap = Object.create(null);
      currentFiltered.forEach(function(r) {
        if (r.isPlaceholder) return;
        const key = (r.library ? (r.library + ' — ') : '') + r.instrument;
        if (!gMap[key]) { gMap[key] = []; groups.push({ title: key, rows: gMap[key] }); }
        gMap[key].push(r);
      });
      groups.forEach(function(g) {
        mdLines.push('## ' + g.title);
        mdLines.push('| Articulation | Type | Track Delay | Velocity / CC1 Zones |');
        mdLines.push('|---|---|---:|---|');
        g.rows.forEach(function(r) {
          mdLines.push('| ' + r.articulation + ' | ' + r.type + ' | '
            + fmtDelay(r.recommendedTrackDelayMs) + ' | ' + formatLayerSummaryText(r) + ' |');
        });
        mdLines.push('');
      });
      const text = mdLines.join('\n');
      if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(text).then(function() {
          const orig = copyMdBtn.textContent;
          copyMdBtn.textContent = 'Copied!';
          setTimeout(function() { copyMdBtn.textContent = orig; }, 1600);
        });
      }
    });
  }

  renderTriage();
  renderAllTable();
})();
)JS";
}

}  // namespace master_report_detail
}  // namespace

void evaluateMasterReport (MasterReportData&       data,
                           const TriageThresholds& thresholds)
{
    using namespace master_report_detail;

    data.totalInstruments     = 0;
    data.doneCount            = 0;
    data.failedCount          = 0;
    data.needsPrepCount       = 0;
    data.skippedCount         = 0;
    data.flaggedInstruments   = 0;
    data.flaggedArticulations = 0;
    data.totalArticulations   = 0;

    for (auto& inst : data.instruments)
    {
        ++data.totalInstruments;
        if (inst.status == "done")            ++data.doneCount;
        else if (inst.status == "failed")     ++data.failedCount;
        else if (inst.status == "needs_prep") ++data.needsPrepCount;
        else if (inst.status == "skipped")    ++data.skippedCount;

        inst.instrumentFlags.clear();

        if (inst.status == "failed" || ! inst.error.empty())
        {
            inst.instrumentFlags.push_back (TriageFlag {
                "error",
                "instrument_failed",
                inst.error.empty() ? "Measurement failed" : inst.error
            });
        }

        if (inst.status == "done" && inst.articulations.empty())
        {
            inst.instrumentFlags.push_back (TriageFlag {
                "warning",
                "no_articulations",
                "Instrument marked done with 0 articulations"
            });
        }

        bool instFlagged = ! inst.instrumentFlags.empty();

        for (auto& art : inst.articulations)
        {
            ++data.totalArticulations;
            art.flags.clear();

            if (art.nValid <= 0)
            {
                art.flags.push_back (TriageFlag {
                    "error",
                    "silent",
                    "No valid detections (silent or all cells failed)"
                });
            }
            else if (art.nTotal > 0
                     && (static_cast<double> (art.nValid) / static_cast<double> (art.nTotal)) < 0.5)
            {
                const int pct = static_cast<int> (std::lround (
                    100.0 * static_cast<double> (art.nValid) / static_cast<double> (art.nTotal)));
                art.flags.push_back (TriageFlag {
                    "warning",
                    "low_valid_rate",
                    "Low valid cell rate: " + std::to_string (art.nValid) + "/"
                        + std::to_string (art.nTotal) + " (" + std::to_string (pct) + "%)"
                });
            }

            // For velocity-tiered articulations with per-zone layers, evaluate
            // CI width within velocity zones (matching within-velocity IQR) so
            // bimodal pooled medians do not trigger false wide_ci warnings.
            double effectiveCiWidth = -1.0;
            bool   usedLayerCi      = false;
            if (art.velocityTiered && art.velocityLayers.size() >= 2)
            {
                std::vector<double> layerWidths;
                layerWidths.reserve (art.velocityLayers.size());
                for (const auto& vl : art.velocityLayers)
                {
                    if (std::isfinite (vl.ciLowMs) && std::isfinite (vl.ciHighMs)
                        && vl.ciHighMs >= vl.ciLowMs
                        && (vl.ciHighMs != 0.0 || vl.ciLowMs != 0.0))
                        layerWidths.push_back (vl.ciHighMs - vl.ciLowMs);
                }
                if (! layerWidths.empty())
                {
                    std::sort (layerWidths.begin(), layerWidths.end());
                    effectiveCiWidth = layerWidths[layerWidths.size() / 2];
                    usedLayerCi      = true;
                }
            }
            if (! usedLayerCi
                && std::isfinite (art.ciLowMs) && std::isfinite (art.ciHighMs)
                && art.ciHighMs >= art.ciLowMs
                && (art.ciHighMs != 0.0 || art.ciLowMs != 0.0))
            {
                effectiveCiWidth = art.ciHighMs - art.ciLowMs;
            }
            if (effectiveCiWidth > thresholds.maxCiWidthMs)
            {
                art.flags.push_back (TriageFlag {
                    "warning",
                    "wide_ci",
                    (usedLayerCi ? "Wide within-velocity 95% CI: " : "Wide 95% CI: ")
                        + fmt1 (effectiveCiWidth) + " ms (> " + fmt1 (thresholds.maxCiWidthMs) + " ms)"
                });
            }

            const double effectiveIqr = art.velocityTiered ? art.withinVelocityIqrMs : art.iqrMs;
            if (std::isfinite (effectiveIqr) && effectiveIqr > thresholds.maxIqrMs)
            {
                art.flags.push_back (TriageFlag {
                    "warning",
                    "high_iqr",
                    (art.velocityTiered ? "High within-velocity IQR spread: " : "High IQR spread: ")
                        + fmt1 (effectiveIqr) + " ms (> " + fmt1 (thresholds.maxIqrMs) + " ms)"
                });
            }

            if (std::isfinite (art.upDownSpreadMs) && art.upDownSpreadMs > thresholds.maxUpDownSpreadMs)
            {
                art.flags.push_back (TriageFlag {
                    "warning",
                    "up_down_spread",
                    "UP/DOWN legato spread: " + fmt1 (art.upDownSpreadMs) + " ms (> "
                        + fmt1 (thresholds.maxUpDownSpreadMs) + " ms)"
                });
            }

            if (detectorUsesYin (art.detector)
                && std::isfinite (art.meanYinConfidence)
                && art.meanYinConfidence > 0.0
                && art.meanYinConfidence < thresholds.minYinConfidence)
            {
                art.flags.push_back (TriageFlag {
                    "warning",
                    "low_yin_confidence",
                    "Low YIN pitch confidence: " + fmt2 (art.meanYinConfidence) + " (< "
                        + fmt2 (thresholds.minYinConfidence) + ")"
                });
            }

            if (thresholds.flagSingleRrShort && art.rrCount == 1 && art.type == "short")
            {
                art.flags.push_back (TriageFlag {
                    "warning",
                    "single_rr",
                    "Only 1 round-robin detected on short articulation"
                });
            }

            auto classifyDetectorWarningSeverity = [&] (const std::string& w) -> std::string
            {
                // 0. Misclassified polyphonic legato patch is an ERROR.
                if (w.rfind ("Polyphonic patch classified as legato", 0) == 0)
                    return "error";

                // 1. Outlier count ("N outlier filtered" / "N outliers filtered"):
                //    downgrade to "info" (FYI) when < 10% of measured cells.
                if (w.find ("outlier filtered") != std::string::npos
                    || w.find ("outliers filtered") != std::string::npos)
                {
                    std::size_t pos = 0;
                    try
                    {
                        const int count = std::stoi (w, &pos);
                        if (pos > 0 && count >= 0 && art.nTotal > 0
                            && (static_cast<double> (count) / static_cast<double> (art.nTotal)) < 0.10)
                        {
                            return "info";
                        }
                    }
                    catch (...) {}
                    return "warning";
                }

                // 2. Moderate CI ("wide CI (±X ms)"): downgrade to "info" when
                //    half-width < 15 ms (full width < 30 ms).
                if (w.rfind ("wide CI (", 0) == 0)
                {
                    const auto pmPos = w.find ("\xc2\xb1");
                    if (pmPos != std::string::npos)
                    {
                        try
                        {
                            const double halfWidth = std::stod (w.substr (pmPos + 2));
                            if (halfWidth < 15.0)
                                return "info";
                        }
                        catch (...) {}
                    }
                    return "warning";
                }

                // 3. Axis spread notes ("Pitch register spread: X ms...",
                //    "Legato direction spread: X ms...", "Legato interval spread: X ms...",
                //    "CC1 spread: X ms...", "CC11 spread: X ms..."):
                //    downgrade normal acoustic variation (< 30 ms) to "info".
                if (w.find (" spread: ") != std::string::npos)
                {
                    const auto colonPos = w.find (" spread: ");
                    try
                    {
                        const double spreadMs = std::stod (w.substr (colonPos + 9));
                        if (spreadMs < 30.0)
                            return "info";
                    }
                    catch (...) {}
                    return "warning";
                }

                // 4. WP A informational notes (primary-zone headline, identical rep dedup).
                if (w.rfind ("Headline uses velocity zone", 0) == 0
                    || w.rfind ("Repetitions identical", 0) == 0)
                {
                    return "info";
                }

                return "warning";
            };

            for (const auto& w : art.warnings)
            {
                if (! w.empty())
                {
                    art.flags.push_back (TriageFlag {
                        classifyDetectorWarningSeverity (w),
                        "detector_warning",
                        w
                    });
                }
            }

            // WP B: promote Warn suggestions to WARN and Suggest suggestions to FYI.
            for (const auto& sg : art.suggestions)
            {
                if (sg.severity == "warn")
                {
                    art.flags.push_back (TriageFlag {
                        "warning",
                        "suggestion_" + sg.id,
                        sg.title
                    });
                }
                else if (sg.severity == "suggest")
                {
                    art.flags.push_back (TriageFlag {
                        "info",
                        "suggestion_" + sg.id,
                        sg.title
                    });
                }
            }

            if (art.hasFlags())
            {
                ++data.flaggedArticulations;
                instFlagged = true;
            }
        }

        if (instFlagged)
            ++data.flaggedInstruments;
    }
}

MasterReportData loadMasterReportFromBatchPlan (const juce::File&       planFile,
                                                const TriageThresholds& thresholds)
{
    using namespace master_report_detail;

    const auto plan = schemas::loadBatchPlan (planFile);

    MasterReportData data;
    data.title        = plan.name.empty() ? planFile.getFileNameWithoutExtension().toStdString()
                                          : plan.name;
    data.generatedUtc = nowUtcIso();
    data.planPath     = planFile.getFullPathName().toStdString();

    data.instruments.reserve (plan.instruments.size());
    for (const auto& inst : plan.instruments)
    {
        const auto projDir = resolveBatchProjectDir (plan, inst, planFile);

        MasterInstrumentRow row;
        row.id          = inst.id;
        row.library     = inst.library;
        row.instrument  = inst.instrument;
        row.pluginName  = inst.pluginName;
        row.status      = schemas::toString (inst.status);
        row.projectDir  = projDir.getFullPathName().toStdString();
        row.runDir      = inst.lastRunDir;
        row.durationSec = inst.lastDurationSec;
        row.error       = inst.lastError;
        row.setupNotes  = inst.setupNotes;

        // Locate summary YAML: latest_summary.yaml -> lastRunDir/summary.yaml -> newest runs/*/summary.yaml
        std::optional<schemas::InstrumentSummary> summary;
        if (projDir.isDirectory())
        {
            summary = tryLoadSummary (projDir.getChildFile ("latest_summary.yaml"));
            if (! summary.has_value() && ! inst.lastRunDir.empty())
            {
                const auto lastRun = resolveRelativePath (inst.lastRunDir, projDir);
                summary = tryLoadSummary (lastRun.getChildFile ("summary.yaml"));
            }
            if (! summary.has_value())
            {
                summary = tryLoadSummary (findLatestRunSummary (projDir));
            }
        }

        if (summary.has_value())
        {
            if (row.library.empty() && ! summary->library.empty())
                row.library = summary->library;
            if (row.instrument.empty() && ! summary->instrument.empty())
                row.instrument = summary->instrument;
            if (row.pluginName.empty() && ! summary->pluginName.empty())
                row.pluginName = summary->pluginName;
            if (! summary->runDir.empty())
                row.runDir = summary->runDir;
            if (! summary->reportHtml.empty())
                row.reportHtmlPath = summary->reportHtml;
            if (row.durationSec <= 0.0 && summary->durationSec > 0.0)
                row.durationSec = summary->durationSec;
            if (row.error.empty() && ! summary->error.empty())
                row.error = summary->error;

            row.articulations.reserve (summary->articulations.size());
            for (const auto& a : summary->articulations)
                row.articulations.push_back (fromArticulationSummary (a));
        }

        if (row.instrument.empty())
            row.instrument = row.id;

        if (row.reportHtmlPath.empty() && ! row.runDir.empty())
        {
            const auto runDirFile = resolveRelativePath (row.runDir, projDir);
            const auto candidate  = runDirFile.getChildFile ("report.html");
            if (candidate.existsAsFile())
                row.reportHtmlPath = candidate.getFullPathName().toStdString();
        }

        data.instruments.push_back (std::move (row));
    }

    evaluateMasterReport (data, thresholds);
    return data;
}

MasterReportData loadMasterReportFromProjectDirs (const std::vector<juce::File>& projectDirs,
                                                  const std::string&             title,
                                                  const TriageThresholds&        thresholds)
{
    using namespace master_report_detail;

    MasterReportData data;
    data.title        = title.empty() ? std::string ("Batch Measurement Report") : title;
    data.generatedUtc = nowUtcIso();

    data.instruments.reserve (projectDirs.size());
    for (const auto& projDir : projectDirs)
    {
        MasterInstrumentRow row;
        row.projectDir = projDir.getFullPathName().toStdString();
        row.id         = projDir.getFileName().toStdString();
        row.instrument = row.id;
        row.status     = "pending";

        std::optional<schemas::InstrumentSummary> summary;
        if (projDir.isDirectory())
        {
            summary = tryLoadSummary (projDir.getChildFile ("latest_summary.yaml"));
            if (! summary.has_value())
                summary = tryLoadSummary (findLatestRunSummary (projDir));
        }

        if (summary.has_value())
        {
            if (! summary->id.empty())         row.id             = summary->id;
            if (! summary->library.empty())    row.library        = summary->library;
            if (! summary->instrument.empty()) row.instrument     = summary->instrument;
            if (! summary->pluginName.empty()) row.pluginName     = summary->pluginName;
            row.status         = schemas::toString (summary->status);
            row.runDir         = summary->runDir;
            row.reportHtmlPath = summary->reportHtml;
            row.durationSec    = summary->durationSec;
            row.error          = summary->error;

            row.articulations.reserve (summary->articulations.size());
            for (const auto& a : summary->articulations)
                row.articulations.push_back (fromArticulationSummary (a));
        }

        if (row.instrument.empty())
            row.instrument = row.id;
        else if (const auto projYaml = projDir.getChildFile ("project.yaml"); projYaml.existsAsFile())
        {
            try
            {
                const auto node = io::YamlIO::load (projYaml);
                if (node["name"] && ! node["name"].IsNull())
                    row.instrument = node["name"].as<std::string>();
                if (node["last_run_dir"] && ! node["last_run_dir"].IsNull())
                    row.runDir = resolveRelativePath (node["last_run_dir"].as<std::string>(), projDir)
                                     .getFullPathName().toStdString();
                if (node["last_report"] && ! node["last_report"].IsNull())
                    row.reportHtmlPath = resolveRelativePath (node["last_report"].as<std::string>(), projDir)
                                             .getFullPathName().toStdString();
            }
            catch (...)
            {
                // Best-effort project metadata fallback.
            }
        }

        if (row.reportHtmlPath.empty() && ! row.runDir.empty())
        {
            const auto runDirFile = resolveRelativePath (row.runDir, projDir);
            const auto candidate  = runDirFile.getChildFile ("report.html");
            if (candidate.existsAsFile())
                row.reportHtmlPath = candidate.getFullPathName().toStdString();
        }

        data.instruments.push_back (std::move (row));
    }

    evaluateMasterReport (data, thresholds);
    return data;
}

juce::String generateMasterReportHtml (const MasterReportData& data,
                                       const juce::File&       outputHtmlFile)
{
    using namespace master_report_detail;

    const std::string title = data.title.empty() ? std::string ("Master Studio Delay Dashboard")
                                                 : data.title;
    const std::string generated = data.generatedUtc.empty() ? nowUtcIso() : data.generatedUtc;

    const char* attentionKpiClass = "kpi-ok";
    if (data.failedCount > 0)
        attentionKpiClass = "kpi-bad";
    else if (data.flaggedInstruments > 0)
        attentionKpiClass = "kpi-warn";

    const char* triageBadgeClass = "";
    if (data.failedCount > 0)
        triageBadgeClass = " has-errors";
    else if (data.flaggedInstruments > 0)
        triageBadgeClass = " has-flags";

    juce::String html;
    html.preallocateBytes (16384);

    html << "<!DOCTYPE html>\n"
         << "<html lang=\"en\">\n"
         << "<head>\n"
         << "<meta charset=\"utf-8\">\n"
         << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
         << "<title>" << escapeHtmlStd (title) << "</title>\n"
         << "<style>" << renderCss() << "</style>\n"
         << "</head>\n"
         << "<body>\n"
         << "<div class=\"container\">\n"
         << "  <h1>" << escapeHtmlStd (title) << "</h1>\n"
         << "  <p class=\"subtitle\">Generated: " << escapeHtmlStd (generated);
    if (! data.planPath.empty())
        html << " &nbsp;&middot;&nbsp; Plan: " << escapeHtmlStd (data.planPath);
    html << "</p>\n";

    // KPI strip
    html << "  <div class=\"kpi-grid\">\n"
         << "    <div class=\"kpi-card\"><div class=\"k\">Total Instruments</div><div class=\"v\">"
         << data.totalInstruments << "</div></div>\n"
         << "    <div class=\"kpi-card kpi-ok\"><div class=\"k\">Done</div><div class=\"v\">"
         << data.doneCount << "</div></div>\n"
         << "    <div class=\"kpi-card " << attentionKpiClass << "\"><div class=\"k\">Needs Attention</div><div class=\"v\">"
         << data.flaggedInstruments << "</div><div class=\"s\">" << data.flaggedArticulations
         << " flagged articulation" << (data.flaggedArticulations == 1 ? "" : "s") << "</div></div>\n"
         << "    <div class=\"kpi-card " << (data.failedCount > 0 ? "kpi-bad" : "") << "\"><div class=\"k\">Failed</div><div class=\"v\">"
         << data.failedCount << "</div></div>\n"
         << "    <div class=\"kpi-card\"><div class=\"k\">Needs Prep</div><div class=\"v\">"
         << data.needsPrepCount << "</div></div>\n"
         << "    <div class=\"kpi-card\"><div class=\"k\">Articulations</div><div class=\"v\">"
         << data.totalArticulations << "</div></div>\n"
         << "  </div>\n";

    // Tab bar
    html << "  <div class=\"tabs\" role=\"tablist\">\n"
         << "    <button type=\"button\" class=\"tab-btn\" data-tab=\"all\" role=\"tab\">"
         << "All Measurements <span class=\"tab-count\">"
         << data.totalArticulations << "</span></button>\n"
         << "    <button type=\"button\" class=\"tab-btn\" data-tab=\"details\" role=\"tab\">"
         << "Measurement Details <span class=\"tab-count\">"
         << data.totalArticulations << "</span></button>\n"
         << "    <button type=\"button\" class=\"tab-btn\" data-tab=\"triage\" role=\"tab\">"
         << "Needs Attention <span class=\"tab-count" << triageBadgeClass << "\">"
         << data.flaggedInstruments << "</span></button>\n"
         << "  </div>\n";

    // Tab 1: Needs Attention
    html << "  <section id=\"panel-triage\" class=\"tab-panel\">\n"
         << "    <div class=\"toolbar\">\n"
         << "      <label for=\"triage-severity\" style=\"font-size:12px;color:var(--text-dim);\">Warning level:</label>\n"
         << "      <select id=\"triage-severity\" aria-label=\"Minimum warning level\">\n"
         << "        <option value=\"warn\" selected>WARN &amp; ERROR (default)</option>\n"
         << "        <option value=\"error\">ERROR only</option>\n"
         << "        <option value=\"info\">All (incl. FYI)</option>\n"
         << "      </select>\n"
         << "      <div class=\"toolbar-spacer\">\n"
         << "        <span id=\"triage-count\" class=\"row-count\"></span>\n"
         << "      </div>\n"
         << "    </div>\n"
         << "    <div id=\"triage-list\"></div>\n"
         << "  </section>\n";

    // Tab 2: All Measurements
    html << "  <section id=\"panel-all\" class=\"tab-panel\">\n"
         << "    <div class=\"toolbar\">\n"
         << "      <input id=\"search-input\" type=\"search\" placeholder=\"Search library, instrument, plugin, articulation, flags...\" aria-label=\"Search measurements\">\n"
         << "      <select id=\"filter-library\" aria-label=\"Filter by library\"><option value=\"\">All Libraries</option></select>\n"
         << "      <select id=\"filter-plugin\" aria-label=\"Filter by plugin\"><option value=\"\">All Plugins</option></select>\n"
         << "      <select id=\"filter-type\" aria-label=\"Filter by articulation type\"><option value=\"\">All Types</option></select>\n"
         << "      <select id=\"filter-status\" aria-label=\"Filter by status or triage\">\n"
         << "        <option value=\"\">All Statuses</option>\n"
         << "        <option value=\"flagged\">Flagged Only</option>\n"
         << "        <option value=\"errors\">Errors Only</option>\n"
         << "        <option value=\"clean\">Clean Only</option>\n"
         << "        <option value=\"done\">Done</option>\n"
         << "        <option value=\"failed\">Failed</option>\n"
         << "        <option value=\"needs_prep\">Needs Prep</option>\n"
         << "        <option value=\"pending\">Pending</option>\n"
         << "        <option value=\"skipped\">Skipped</option>\n"
         << "      </select>\n"
         << "      <div class=\"toolbar-spacer\">\n"
         << "        <span id=\"row-count\" class=\"row-count\"></span>\n"
         << "        <button type=\"button\" id=\"copy-md-btn\" class=\"btn\">Copy Markdown</button>\n"
         << "        <button type=\"button\" id=\"export-csv-btn\" class=\"btn btn-primary\">Export CSV</button>\n"
         << "      </div>\n"
         << "    </div>\n"
         << "    <div id=\"all-cards\"></div>\n"
         << "  </section>\n";

    html << "<footer class=\"report-footer\">Generated by "
         << "<a href=\"https://github.com/battre/VSTDelayEstimator\" target=\"_blank\" rel=\"noopener\">"
         << "https://github.com/battre/VSTDelayEstimator</a></footer>\n"
         << "</div>\n"
         << "<script id=\"report-data\" type=\"application/json\">"
         << juce::String::fromUTF8 (buildReportJson (data, outputHtmlFile).c_str())
         << "</script>\n"
         << "<script>" << renderScript() << "</script>\n"
         << "</body>\n"
         << "</html>\n";

    return html;
}

MasterReportResult writeMasterReport (const MasterReportData& data,
                                      const juce::File&       outputHtmlFile)
{
    MasterReportResult res;
    res.outputFile = outputHtmlFile;

    if (outputHtmlFile.getFullPathName().isEmpty())
    {
        res.errorMessage = "Output HTML file path is empty.";
        return res;
    }

    const auto html = generateMasterReportHtml (data, outputHtmlFile);

    if (const auto parent = outputHtmlFile.getParentDirectory(); ! parent.exists())
    {
        const auto cr = parent.createDirectory();
        if (cr.failed())
        {
            res.errorMessage = "Could not create parent directory: " + cr.getErrorMessage();
            return res;
        }
    }

    juce::TemporaryFile tmp (outputHtmlFile);
    if (! tmp.getFile().replaceWithText (html, false, false, "\n"))
    {
        res.errorMessage = "Could not write temporary master report file for: "
                           + outputHtmlFile.getFullPathName();
        return res;
    }
    if (! tmp.overwriteTargetFileWithTemporary())
    {
        res.errorMessage = "Could not move master report into place: "
                           + outputHtmlFile.getFullPathName();
        return res;
    }

    res.ok = true;
    return res;
}

}  // namespace vstdelayest::analysis
