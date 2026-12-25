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
#include "BatchRunner.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

#include <juce_events/juce_events.h>

#include "Cell.h"
#include "VelocityZoneProber.h"
#include "../analysis/Aggregate.h"
#include "../analysis/Recommend.h"
#include "../io/YamlIO.h"
#include "../project/PluginLoader.h"
#include "../project/ProjectIO.h"
#include "../schemas/Manifest.h"

namespace vstdelayest::measure
{

namespace
{
namespace batch_detail
{

struct FeatureMetrics
{
    std::optional<double>         threshold;
    std::optional<double>         peak;
    std::optional<double>         ninetyPct;
    std::optional<double>         pitch;
    std::map<std::string, double> onsetByDetector;
    std::map<std::string, double> legatoOnsetByDetector;
    std::map<std::string, double> sustainOnsetByDetector;
    std::optional<double>         peakDbfs;
    std::optional<double>         timeToSilenceMs;
    std::optional<double>         postAttackPitchConfidence;
};

std::optional<FeatureMetrics> readCellFeatures (const juce::File& f)
{
    try
    {
        auto root = io::YamlIO::load (f);
        auto m = root["metrics"];
        if (! m)
            return std::nullopt;

        FeatureMetrics r;
        if (m["time_to_threshold_ms"])     r.threshold = m["time_to_threshold_ms"].as<double>();
        if (m["time_to_peak_ms"])          r.peak      = m["time_to_peak_ms"].as<double>();
        if (m["time_to_90pct_sustain_ms"]) r.ninetyPct = m["time_to_90pct_sustain_ms"].as<double>();
        if (m["time_to_pitch_arrival_ms"]) r.pitch     = m["time_to_pitch_arrival_ms"].as<double>();

        if (auto onset = m["onset_ms"]; onset && onset.IsMap())
        {
            for (auto it = onset.begin(); it != onset.end(); ++it)
                r.onsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());
        }
        if (auto legato = m["legato_onset_ms"]; legato && legato.IsMap())
        {
            for (auto it = legato.begin(); it != legato.end(); ++it)
                r.legatoOnsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());
        }
        if (auto sustain = m["sustain_onset_ms"]; sustain && sustain.IsMap())
        {
            for (auto it = sustain.begin(); it != sustain.end(); ++it)
                r.sustainOnsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());
        }
        if (m["peak_dbfs"])
            r.peakDbfs = m["peak_dbfs"].as<double>();
        if (m["time_to_silence_ms"])
            r.timeToSilenceMs = m["time_to_silence_ms"].as<double>();
        if (m["post_attack_pitch_confidence"])
            r.postAttackPitchConfidence = m["post_attack_pitch_confidence"].as<double>();

        return r;
    }
    catch (...)
    {
        return std::nullopt;
    }
}

std::optional<double> selectPrimaryMetric (const schemas::Articulation& art,
                                           const FeatureMetrics&        m)
{
    using T = schemas::ArticulationType;
    switch (art.type)
    {
        case T::Short:
        {
            const std::string kindName = art.shortOnset.has_value()
                                             ? art.shortOnset->kind
                                             : std::string (schemas::kDefaultShortOnsetDetector);
            if (auto it = m.onsetByDetector.find (kindName); it != m.onsetByDetector.end())
                return it->second;
            if (kindName == schemas::kDefaultShortOnsetDetector)
            {
                if (auto it = m.onsetByDetector.find ("rms_derivative");
                    it != m.onsetByDetector.end())
                    return it->second;
            }
            if (m.peak.has_value() && m.threshold.has_value())
                return m.peak;
            return m.threshold;
        }
        case T::Sustain:
        case T::Trill:
        case T::FromPrefix:
        {
            const std::string kindName = art.sustainOnset.has_value()
                                             ? art.sustainOnset->kind
                                             : std::string (schemas::kDefaultSustainOnsetDetector);
            if (auto it = m.sustainOnsetByDetector.find (kindName);
                it != m.sustainOnsetByDetector.end())
                return it->second;
            if (kindName == schemas::kDefaultSustainOnsetDetector)
            {
                if (auto it = m.sustainOnsetByDetector.find ("perceptual_attack_time");
                    it != m.sustainOnsetByDetector.end())
                    return it->second;
            }
            return m.ninetyPct;
        }
        case T::Legato:
        {
            const std::string kindName = art.legatoOnset.has_value()
                                             ? art.legatoOnset->kind
                                             : std::string (schemas::kDefaultLegatoOnsetDetector);
            if (auto it = m.legatoOnsetByDetector.find (kindName);
                it != m.legatoOnsetByDetector.end())
                return it->second;
            if (m.ninetyPct.has_value() && m.pitch.has_value())
                return std::max (*m.ninetyPct, *m.pitch);
            if (m.ninetyPct.has_value())
                return m.ninetyPct;
            return m.pitch;
        }
    }
    return std::nullopt;
}

std::optional<double> selectLegatoAttackMetric (const schemas::Articulation& art,
                                                const FeatureMetrics&        m)
{
    if (art.type != schemas::ArticulationType::Legato)
        return std::nullopt;
    const std::string kindName = (art.sustainOnset.has_value() && ! art.sustainOnset->kind.empty())
                                     ? art.sustainOnset->kind
                                     : std::string (schemas::kDefaultSustainOnsetDetector);
    if (auto it = m.sustainOnsetByDetector.find (kindName);
        it != m.sustainOnsetByDetector.end())
        return it->second;
    if (kindName == schemas::kDefaultSustainOnsetDetector)
    {
        if (auto it = m.sustainOnsetByDetector.find ("perceptual_attack_time");
            it != m.sustainOnsetByDetector.end())
            return it->second;
    }
    return std::nullopt;
}

std::string csvEscape (const std::string& field)
{
    const bool needsQuotes = field.find_first_of (",\"\r\n") != std::string::npos;
    if (! needsQuotes)
        return field;

    std::string out;
    out.reserve (field.size() + 2);
    out.push_back ('"');
    for (const char c : field)
    {
        if (c == '"')
            out.push_back ('"');
        out.push_back (c);
    }
    out.push_back ('"');
    return out;
}

std::string mdEscape (const std::string& field)
{
    std::string out;
    out.reserve (field.size());
    for (const char c : field)
    {
        if (c == '|')
            out += "\\|";
        else if (c == '\r' || c == '\n')
            out.push_back (' ');
        else
            out.push_back (c);
    }
    return out;
}

std::string formatVelocityMapCsv (const std::map<int, int>& byVel)
{
    if (byVel.empty())
        return {};
    std::ostringstream os;
    bool first = true;
    for (const auto& [vel, delayMs] : byVel)
    {
        if (! first)
            os << ';';
        first = false;
        os << 'v' << vel << ':' << delayMs;
    }
    return os.str();
}

std::string formatVelocityMapMarkdown (const std::map<int, int>& byVel)
{
    if (byVel.empty())
        return "—";
    std::ostringstream os;
    bool first = true;
    for (const auto& [vel, delayMs] : byVel)
    {
        if (! first)
            os << ", ";
        first = false;
        os << 'v' << vel << ": " << delayMs << " ms";
    }
    return os.str();
}

std::string displayProjectName (const BatchProjectResult& r)
{
    if (! r.projectName.empty())
        return r.projectName;
    return r.projectDir.getFileName().toStdString();
}

juce::File makeUniqueRunDir (const project::Project& proj)
{
    const auto stamp = juce::Time::getCurrentTime().toISO8601 (true)
                           .replaceCharacter (':', '-');
    const auto runsDir = proj.root().getChildFile ("runs");
    auto candidate = runsDir.getChildFile (stamp);
    int suffix = 1;
    while (candidate.exists())
    {
        candidate = runsDir.getChildFile (stamp + "_" + juce::String (suffix));
        ++suffix;
    }
    return candidate;
}

bool writeTextAtomic (const juce::File& target, const std::string& text, std::string& outError)
{
    const auto parent = target.getParentDirectory();
    if (! parent.isDirectory())
    {
        const auto res = parent.createDirectory();
        if (res.failed())
        {
            outError = "Could not create export directory: " + res.getErrorMessage().toStdString();
            return false;
        }
    }

    juce::TemporaryFile tmp (target);
    if (! tmp.getFile().replaceWithData (text.data(), text.size()))
    {
        outError = "Failed to write temporary file for " + target.getFileName().toStdString();
        return false;
    }
    if (! tmp.overwriteTargetFileWithTemporary())
    {
        outError = "Failed to atomically replace " + target.getFullPathName().toStdString();
        return false;
    }
    return true;
}

}  // namespace batch_detail
}  // namespace

const char* toString (BatchProjectStatus status) noexcept
{
    switch (status)
    {
        case BatchProjectStatus::Pending:   return "pending";
        case BatchProjectStatus::Loading:   return "loading";
        case BatchProjectStatus::Measuring: return "measuring";
        case BatchProjectStatus::Analyzing: return "analyzing";
        case BatchProjectStatus::Done:      return "done";
        case BatchProjectStatus::Failed:    return "failed";
        case BatchProjectStatus::Cancelled: return "cancelled";
    }
    return "unknown";
}

std::string buildCombinedCsv (const std::vector<BatchProjectResult>& results)
{
    std::ostringstream os;
    os << "project,articulation,type,recommended_delay_ms,recommended_by_velocity,n_cells,status,error\n";

    for (const auto& proj : results)
    {
        const auto projName = batch_detail::displayProjectName (proj);

        if (proj.status == BatchProjectStatus::Done && ! proj.articulations.empty())
        {
            for (const auto& art : proj.articulations)
            {
                const std::string delayStr = art.nCells > 0
                                                 ? std::to_string (art.recommendedDelayMs)
                                                 : std::string{};
                const std::string statusStr = art.nCells > 0 ? "done" : "no_cells";

                os << batch_detail::csvEscape (projName) << ','
                   << batch_detail::csvEscape (art.name) << ','
                   << batch_detail::csvEscape (schemas::toString (art.type)) << ','
                   << batch_detail::csvEscape (delayStr) << ','
                   << batch_detail::csvEscape (batch_detail::formatVelocityMapCsv (art.recommendedByVelocity)) << ','
                   << art.nCells << ','
                   << batch_detail::csvEscape (statusStr) << ','
                   << batch_detail::csvEscape (proj.errorMessage) << '\n';
            }
        }
        else
        {
            os << batch_detail::csvEscape (projName) << ','
               << ','
               << ','
               << ','
               << ','
               << 0 << ','
               << batch_detail::csvEscape (toString (proj.status)) << ','
               << batch_detail::csvEscape (proj.errorMessage) << '\n';
        }
    }

    return os.str();
}

std::string buildCombinedMarkdown (const std::vector<BatchProjectResult>& results)
{
    int doneCount      = 0;
    int failedCount    = 0;
    int cancelledCount = 0;
    for (const auto& p : results)
    {
        if (p.status == BatchProjectStatus::Done)           ++doneCount;
        else if (p.status == BatchProjectStatus::Failed)    ++failedCount;
        else if (p.status == BatchProjectStatus::Cancelled) ++cancelledCount;
    }

    std::ostringstream os;
    os << "# Batch Delay Sheet\n\n";
    os << "Projects: " << results.size()
       << " (" << doneCount << " done, "
       << failedCount << " failed, "
       << cancelledCount << " cancelled)\n\n";

    for (const auto& proj : results)
    {
        const auto projName = batch_detail::displayProjectName (proj);
        os << "## " << projName << "\n\n";

        if (proj.status == BatchProjectStatus::Done)
        {
            if (proj.articulations.empty())
            {
                os << "_No articulations analyzed._\n\n";
            }
            else
            {
                os << "| Articulation | Type | Recommended Track Delay (ms) | By Velocity | Cells |\n";
                os << "| --- | --- | ---: | --- | ---: |\n";
                for (const auto& art : proj.articulations)
                {
                    const std::string delayCell = art.nCells > 0
                                                      ? (std::to_string (art.recommendedDelayMs) + " ms")
                                                      : "—";
                    os << "| " << batch_detail::mdEscape (art.name)
                       << " | " << schemas::toString (art.type)
                       << " | " << delayCell
                       << " | " << batch_detail::formatVelocityMapMarkdown (art.recommendedByVelocity)
                       << " | " << art.nCells
                       << " |\n";
                }
                os << '\n';
            }
        }
        else if (proj.status == BatchProjectStatus::Failed)
        {
            os << "**Failed:** "
               << (proj.errorMessage.empty() ? "Unknown error" : proj.errorMessage)
               << "\n\n";
        }
        else if (proj.status == BatchProjectStatus::Cancelled)
        {
            os << "_Cancelled._\n\n";
        }
        else
        {
            os << "_Status: " << toString (proj.status) << "_\n\n";
        }
    }

    return os.str();
}

BatchExportResult exportCombinedDelaySheet (const std::vector<BatchProjectResult>& results,
                                            const juce::File&                      outDir,
                                            bool                                   writeCsv,
                                            bool                                   writeMarkdown)
{
    BatchExportResult out;
    if (! writeCsv && ! writeMarkdown)
        return out;

    if (outDir.getFullPathName().isEmpty())
    {
        out.ok           = false;
        out.errorMessage = "Export directory is empty.";
        return out;
    }

    if (writeCsv)
    {
        const auto csvTarget = outDir.getChildFile ("batch_delay_sheet.csv");
        std::string err;
        if (! batch_detail::writeTextAtomic (csvTarget, buildCombinedCsv (results), err))
        {
            out.ok           = false;
            out.errorMessage = err;
            return out;
        }
        out.csvFile = csvTarget;
    }

    if (writeMarkdown)
    {
        const auto mdTarget = outDir.getChildFile ("batch_delay_sheet.md");
        std::string err;
        if (! batch_detail::writeTextAtomic (mdTarget, buildCombinedMarkdown (results), err))
        {
            out.ok           = false;
            out.errorMessage = err;
            return out;
        }
        out.markdownFile = mdTarget;
    }

    return out;
}

std::vector<BatchArticulationResult> analyzeRunForProject (project::Project& project,
                                                           const juce::File& runDir)
{
    std::vector<BatchArticulationResult> out;

    const auto manifestFile = runDir.getChildFile ("manifest.yaml");
    if (! manifestFile.existsAsFile())
        throw std::runtime_error ("manifest.yaml not found in "
                                  + runDir.getFullPathName().toStdString());

    const auto manifest = io::YamlIO::load (manifestFile).as<schemas::Manifest>();

    struct ArtEntry
    {
        juce::File            file;
        schemas::Articulation art;
    };

    std::vector<std::string>                     orderedKeys;
    std::unordered_map<std::string, ArtEntry>    byKey;

    for (const auto& f : project.articulationFiles())
    {
        try
        {
            auto art = io::YamlIO::load (f).as<schemas::Articulation>();
            if (art.name.empty())
                art.name = f.getFileNameWithoutExtension().toStdString();
            const auto key = sanitiseArticulationKey (art.name);
            if (byKey.find (key) == byKey.end())
                orderedKeys.push_back (key);
            byKey[key] = ArtEntry { f, std::move (art) };
        }
        catch (...)
        {
            // Skip unreadable articulation YAML
        }
    }

    std::unordered_map<std::string, std::vector<analysis::ArticulationSample>> samplesByKey;
    std::unordered_map<std::string, std::vector<analysis::ArticulationSample>> attackSamplesByKey;

    for (const auto& cell : manifest.cells)
    {
        if (cell.status != schemas::CellStatus::Done)
            continue;
        const auto parsed = parseCellId (cell.cellId);
        if (! parsed.has_value() || parsed->warmup)
            continue;

        const auto artIt = byKey.find (parsed->articulationKey);
        if (artIt == byKey.end())
            continue;

        const auto featPath = runDir.getChildFile (cell.featuresPath);
        const auto metrics = batch_detail::readCellFeatures (featPath);
        if (! metrics.has_value())
            continue;

        // Same silence gate as AnalyzePage: drop silent/out-of-range recordings.
        if (metrics->peakDbfs.has_value() && *metrics->peakDbfs < schemas::kSilentCellFloorDbfs)
            continue;

        if (const auto val = batch_detail::selectPrimaryMetric (artIt->second.art, *metrics);
            val.has_value())
        {
            analysis::ArticulationSample sample;
            sample.velocity                  = parsed->velocity;
            sample.ms                        = *val;
            sample.midiNote                  = parsed->note;
            sample.startMidiNote             = parsed->startNote;
            sample.cc1                       = parsed->cc1;
            sample.cc11                      = parsed->cc11;
            sample.postAttackPitchConfidence = metrics->postAttackPitchConfidence;
            sample.timeToSilenceMs           = metrics->timeToSilenceMs;
            sample.repetition                = parsed->repetition;
            sample.cellId                    = cell.cellId;
            switch (artIt->second.art.type)
            {
                case schemas::ArticulationType::Short:
                    sample.detectorMs = metrics->onsetByDetector;
                    break;
                case schemas::ArticulationType::Legato:
                    sample.detectorMs = metrics->legatoOnsetByDetector;
                    break;
                case schemas::ArticulationType::Sustain:
                case schemas::ArticulationType::Trill:
                case schemas::ArticulationType::FromPrefix:
                    sample.detectorMs = metrics->sustainOnsetByDetector;
                    break;
            }
            samplesByKey[parsed->articulationKey].push_back (sample);
        }

        if (const auto atkVal = batch_detail::selectLegatoAttackMetric (artIt->second.art, *metrics);
            atkVal.has_value())
        {
            analysis::ArticulationSample atkSample;
            atkSample.velocity      = parsed->velocity;
            atkSample.ms            = *atkVal;
            atkSample.midiNote      = parsed->startNote.value_or (parsed->note);
            atkSample.cc1           = parsed->cc1;
            atkSample.cc11          = parsed->cc11;
            atkSample.repetition    = parsed->repetition;
            atkSample.cellId        = cell.cellId;
            atkSample.detectorMs    = metrics->sustainOnsetByDetector;
            attackSamplesByKey[parsed->articulationKey].push_back (atkSample);
        }
    }

    std::unordered_map<std::string, std::vector<analysis::VelocityZoneBound>> zoneBoundsByKey;
    {
        auto vzFile = runDir.getChildFile ("velocity_zones.yaml");
        if (! vzFile.existsAsFile())
            vzFile = project.root().getChildFile ("velocity_zones.yaml");
        if (vzFile.existsAsFile())
        {
            for (const auto& prof : loadVelocityZonesFile (vzFile))
            {
                if (prof.zones.size() >= 2)
                {
                    auto& dst = zoneBoundsByKey[prof.articulationKey];
                    for (const auto& band : prof.zones)
                        dst.push_back ({ band.minVelocity, band.maxVelocity });
                }
            }
        }
    }

    for (const auto& key : orderedKeys)
    {
        const auto& entry = byKey.at (key);
        const auto  it    = samplesByKey.find (key);
        const std::vector<analysis::VelocityZoneBound> emptyBounds;
        const auto& zBounds = zoneBoundsByKey.count (key) ? zoneBoundsByKey.at (key) : emptyBounds;

        BatchArticulationResult ar;
        ar.name = entry.art.name;
        ar.type = entry.art.type;

        if (it != samplesByKey.end() && ! it->second.empty())
        {
            const auto agg = analysis::aggregateArticulationSamples (it->second, 10.0, zBounds);
            const auto rec = analysis::computeRecommendation (agg, {}, entry.art.type);
            ar.nCells                = agg.totalN;
            ar.recommendedDelayMs    = rec.recommendedTrackDelayMs;
            ar.recommendedByVelocity = rec.recommendedTrackDelayMsByVelocity;

            if (ar.nCells > 0)
            {
                try
                {
                    analysis::writeBackRecommendation (entry.file, rec);
                }
                catch (...)
                {
                    // Non-fatal: keep the recommendation in the batch sheet
                }
            }
        }

        if (const auto itAtk = attackSamplesByKey.find (key);
            itAtk != attackSamplesByKey.end() && ! itAtk->second.empty())
        {
            const auto atkAgg = analysis::aggregateArticulationSamples (itAtk->second);
            const auto atkRec = analysis::computeRecommendation (
                atkAgg, {}, schemas::ArticulationType::Sustain);
            if (atkAgg.totalN > 0)
            {
                try
                {
                    analysis::writeBackAttackRecommendation (entry.file, atkRec);
                }
                catch (...)
                {
                    // Non-fatal
                }
            }
        }

        out.push_back (std::move (ar));
    }

    return out;
}

// ── BatchRunner ─────────────────────────────────────────────────────────────

BatchRunner::BatchRunner (hosting::HostedPluginManager& m)
    : manager (m)
{
}

BatchRunner::~BatchRunner()
{
    alive->store (false, std::memory_order_release);
    if (pipeline != nullptr)
    {
        pipeline->cancel();
        pipeline.reset();
    }
    unloadActivePlugin();
    restoreLiveOutputMute();
}

bool BatchRunner::prepareStart (BatchOptions opts)
{
    if (running || opts.projectDirs.empty())
        return false;

    options         = std::move (opts);
    summary         = {};
    summary.projects.reserve (options.projectDirs.size());

    for (const auto& dir : options.projectDirs)
    {
        BatchProjectResult item;
        item.projectDir  = dir;
        item.projectName = dir.getFileName().toStdString();
        item.status      = BatchProjectStatus::Pending;
        summary.projects.push_back (std::move (item));
    }

    currentIndex    = 0;
    phase           = Phase::LoadingProject;
    running         = true;
    cancelRequested = false;

    if (options.muteLiveOutput)
    {
        prevLiveMuted = manager.isLiveOutputMuted();
        manager.setLiveOutputMuted (true);
        mutedByRunner = true;
    }

    emitLog ("Starting batch of " + juce::String (static_cast<int> (summary.projects.size()))
             + " project(s)...");
    return true;
}

bool BatchRunner::start (BatchOptions opts)
{
    if (! prepareStart (std::move (opts)))
        return false;
    autoSchedule = true;
    scheduleNextStep();
    return true;
}

bool BatchRunner::startManual (BatchOptions opts)
{
    if (! prepareStart (std::move (opts)))
        return false;
    autoSchedule = false;
    return true;
}

void BatchRunner::cancel()
{
    if (! running)
        return;

    cancelRequested = true;
    if (pipeline != nullptr)
        pipeline->cancel();
    emitLog ("Cancel requested...");
}

void BatchRunner::scheduleNextStep()
{
    if (! running || ! autoSchedule)
        return;

    auto aliveFlag = alive;
    juce::MessageManager::callAsync ([this, aliveFlag]
    {
        if (! aliveFlag->load (std::memory_order_acquire))
            return;
        if (! running)
            return;

        if (stepOnce())
            scheduleNextStep();
    });
}

bool BatchRunner::stepOnce()
{
    if (! running)
        return false;

    if (cancelRequested)
    {
        if (pipeline != nullptr)
        {
            pipeline->cancel();
            // Flush manifest finalization if initialized.
            while (pipeline->stepOneCell()) {}
            pipeline.reset();
        }
        unloadActivePlugin();
        currentProject.reset();

        for (std::size_t i = currentIndex; i < summary.projects.size(); ++i)
        {
            auto& item = summary.projects[i];
            if (item.status != BatchProjectStatus::Done
                && item.status != BatchProjectStatus::Failed)
            {
                item.status = BatchProjectStatus::Cancelled;
                notifyProject (i);
            }
        }
        summary.cancelled = true;
        finishBatch();
        return false;
    }

    if (currentIndex >= summary.projects.size())
    {
        finishBatch();
        return false;
    }

    switch (phase)
    {
        case Phase::Idle:
            finishBatch();
            return false;
        case Phase::LoadingProject:
            stepLoadProject();
            break;
        case Phase::MeasuringProject:
            stepMeasureProject();
            break;
        case Phase::AnalyzingProject:
            stepAnalyzeProject();
            break;
    }

    return running;
}

void BatchRunner::stepLoadProject()
{
    auto& item = summary.projects[currentIndex];
    item.status = BatchProjectStatus::Loading;
    notifyProject (currentIndex);

    emitLog ("[" + juce::String (static_cast<int> (currentIndex + 1)) + "/"
             + juce::String (static_cast<int> (summary.projects.size())) + "] Loading "
             + juce::String (item.projectDir.getFileName()) + "...");

    auto failCurrent = [this, &item] (const std::string& msg)
    {
        item.status       = BatchProjectStatus::Failed;
        item.errorMessage = msg;
        emitLog ("  FAILED: " + juce::String (msg));
        notifyProject (currentIndex);
        unloadActivePlugin();
        currentProject.reset();
        advanceToNextProject();
    };

    // 1. Load project.yaml
    try
    {
        auto loaded = project::ProjectIO::load (item.projectDir);
        loaded.refresh();
        item.projectName = loaded.data().name.empty()
                               ? item.projectDir.getFileName().toStdString()
                               : loaded.data().name;
        currentProject = std::move (loaded);
    }
    catch (const std::exception& e)
    {
        failCurrent (std::string ("Could not load project: ") + e.what());
        return;
    }

    // 2. Resolve articulations (respect measureSelection if non-empty)
    std::vector<schemas::Articulation> articulations;
    const auto& savedSelection = currentProject->data().measureSelection;
    const std::set<std::string> selectedSet (savedSelection.begin(), savedSelection.end());

    for (const auto& f : currentProject->articulationFiles())
    {
        try
        {
            auto art = io::YamlIO::load (f).as<schemas::Articulation>();
            if (art.name.empty())
                art.name = f.getFileNameWithoutExtension().toStdString();
            if (! selectedSet.empty() && selectedSet.count (art.name) == 0)
                continue;
            articulations.push_back (std::move (art));
        }
        catch (const std::exception& e)
        {
            emitLog ("  Skipping unreadable articulation " + f.getFileName() + ": " + e.what());
        }
    }

    if (articulations.empty())
    {
        failCurrent ("No articulations selected or found in project.");
        return;
    }

    // 3. Restore plugin + patch
    if (! currentProject->hasPlugin())
    {
        failCurrent ("Project has no plugin configured (plugin.yaml missing).");
        return;
    }

    const auto restore = project::PluginLoader::restorePluginAndPatch (*currentProject, manager);
    if (! restore.pluginLoaded)
    {
        failCurrent ("Could not restore plugin: " + restore.errorMessage.toStdString());
        return;
    }
    activePluginId = restore.pluginId;

    // 4. Create fresh timestamped run directory and Pipeline
    const auto runDir = batch_detail::makeUniqueRunDir (*currentProject);
    item.runDir       = runDir;

    Pipeline::Settings s;
    s.outDir              = runDir;
    s.articulations       = std::move (articulations);
    s.measurementDefaults = currentProject->data().measurementDefaults;
    s.pluginId            = activePluginId;
    s.sampleRate          = static_cast<int> (manager.getCurrentSampleRate());
    s.blockSize           = manager.getCurrentBlockSize();
    if (const auto* d = manager.getPluginData (activePluginId))
    {
        s.pluginName    = d->name.toStdString();
        s.pluginVersion = d->description.version.toStdString();
        s.pluginPath    = d->description.fileOrIdentifier.toStdString();
    }

    pipeline        = std::make_unique<Pipeline> (std::move (s), manager);
    item.totalCells = static_cast<int> (pipeline->cells().size());
    item.status     = BatchProjectStatus::Measuring;

    emitLog ("  Measuring " + juce::String (item.totalCells) + " cell(s) -> "
             + runDir.getFullPathName());
    notifyProject (currentIndex);

    phase = Phase::MeasuringProject;
}

void BatchRunner::stepMeasureProject()
{
    auto& item = summary.projects[currentIndex];
    if (pipeline == nullptr)
    {
        phase = Phase::AnalyzingProject;
        return;
    }

    const bool more = pipeline->stepOneCell();
    const auto p    = pipeline->snapshotProgress();

    item.doneCells    = p.doneCells;
    item.failedCells  = p.failedCells;
    item.skippedCells = p.skippedCells;
    item.prunedCells  = p.prunedCells;
    item.totalCells   = p.totalCells;
    notifyProject (currentIndex);

    if (! more)
    {
        if (currentProject.has_value() && (! p.cancelled || p.doneCells > 0))
        {
            currentProject->data().lastRunDir = item.runDir
                                                    .getRelativePathFrom (currentProject->root())
                                                    .toStdString();
            try
            {
                project::ProjectIO::save (*currentProject);
            }
            catch (...) {}
        }

        pipeline.reset();
        unloadActivePlugin();

        if (p.cancelled)
        {
            item.status = BatchProjectStatus::Cancelled;
            notifyProject (currentIndex);
            cancelRequested = true;
            return;
        }

        emitLog ("  Measurement finished: " + juce::String (p.doneCells) + " done, "
                 + juce::String (p.skippedCells) + " skipped, "
                 + (p.prunedCells > 0 ? (juce::String (p.prunedCells) + " pruned, ") : juce::String())
                 + juce::String (p.failedCells) + " failed.");
        phase = Phase::AnalyzingProject;
    }
}

void BatchRunner::stepAnalyzeProject()
{
    auto& item  = summary.projects[currentIndex];
    item.status = BatchProjectStatus::Analyzing;
    notifyProject (currentIndex);

    emitLog ("  Analyzing " + juce::String (item.projectName) + "...");

    try
    {
        if (! currentProject.has_value())
            throw std::runtime_error ("Internal error: current project missing during analysis.");

        item.articulations = analyzeRunForProject (*currentProject, item.runDir);
        item.status        = BatchProjectStatus::Done;

        for (const auto& art : item.articulations)
        {
            emitLog ("    " + juce::String (art.name) + ": "
                     + (art.nCells > 0
                            ? (juce::String (art.recommendedDelayMs) + " ms ("
                               + juce::String (art.nCells) + " cells)")
                            : juce::String ("no cells")));
        }
    }
    catch (const std::exception& e)
    {
        item.status       = BatchProjectStatus::Failed;
        item.errorMessage = std::string ("Analysis failed: ") + e.what();
        emitLog ("  ANALYSIS FAILED: " + juce::String (item.errorMessage));
    }

    notifyProject (currentIndex);
    currentProject.reset();
    advanceToNextProject();
}

void BatchRunner::advanceToNextProject()
{
    ++currentIndex;
    if (currentIndex >= summary.projects.size())
        finishBatch();
    else
        phase = Phase::LoadingProject;
}

void BatchRunner::finishBatch()
{
    unloadActivePlugin();
    restoreLiveOutputMute();
    currentProject.reset();
    pipeline.reset();
    phase   = Phase::Idle;
    running = false;

    if (options.exportDir.getFullPathName().isNotEmpty()
        && (options.writeCombinedCsv || options.writeCombinedMarkdown))
    {
        const auto exp = exportCombinedDelaySheet (
            summary.projects,
            options.exportDir,
            options.writeCombinedCsv,
            options.writeCombinedMarkdown);
        summary.csvFile      = exp.csvFile;
        summary.markdownFile = exp.markdownFile;
        if (! exp.ok)
        {
            summary.exportError = exp.errorMessage;
            emitLog ("Export failed: " + juce::String (exp.errorMessage));
        }
        else
        {
            if (exp.csvFile.existsAsFile())
                emitLog ("Exported CSV: " + exp.csvFile.getFullPathName());
            if (exp.markdownFile.existsAsFile())
                emitLog ("Exported Markdown: " + exp.markdownFile.getFullPathName());
        }
    }

    emitLog (summary.cancelled ? "Batch cancelled." : "Batch complete.");

    if (onFinished)
        onFinished (summary);
}

void BatchRunner::unloadActivePlugin()
{
    if (activePluginId != 0)
    {
        manager.unloadPlugin (activePluginId);
        activePluginId = 0;
    }
}

void BatchRunner::restoreLiveOutputMute()
{
    if (mutedByRunner)
    {
        manager.setLiveOutputMuted (prevLiveMuted);
        mutedByRunner = false;
    }
}

void BatchRunner::emitLog (const juce::String& line)
{
    if (onLog)
        onLog (line);
}

void BatchRunner::notifyProject (std::size_t idx)
{
    if (onProjectUpdated && idx < summary.projects.size())
        onProjectUpdated (idx, summary.projects[idx]);
}

}  // namespace vstdelayest::measure
