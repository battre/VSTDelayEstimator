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
#include "Pipeline.h"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <unordered_map>

#include <juce_audio_formats/juce_audio_formats.h>

#include "Features.h"
#include "MetricsRead.h"
#include "MidiBuilders.h"
#include "OfflineRenderer.h"
#include "PlanExpansion.h"
#include "SampleConv.h"
#include "../analysis/AnalyzeSession.h"
#include "../io/AudioIO.h"
#include "../io/YamlIO.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::measure
{

namespace
{

constexpr const char* kAudioSubdir           = "audio";
constexpr const char* kFeaturesSubdir        = "features";
constexpr const char* kManifestName          = "manifest.yaml";
constexpr const char* kAdaptiveRepsFileName  = "adaptive_repetitions.yaml";

constexpr int kPanicSettleMs = 5;
/** Settle period between the per-cell CC1/CC11 burst and the
 *  articulation prefix.  Gives the patch a moment to apply the CC
 *  values so any keyswitch / layer-selection logic inside the prefix
 *  observes the new state. */
constexpr int    kCcSettleMs             = 5;
/** Adaptive early-stop silence detection parameters for measurement renders:
 *  never stop until at least `kEarlyStopMinTailMs` after the last MIDI event
 *  + PDC, and only once the main stereo output stays below
 *  `kEarlyStopThresholdDbfs` for `kEarlyStopHoldMs` consecutive ms. */
constexpr int    kEarlyStopMinTailMs     = 150;
constexpr int    kEarlyStopHoldMs        = 150;
constexpr float  kEarlyStopThresholdDbfs = -70.0f;
/** Inter-cell reverb flush parameters when a cell ends with residual energy
 *  above `kEarlyStopThresholdDbfs`.  Capped at `kFlushMaxMs` so droning or
 *  noisy patches never hang the pipeline. */
constexpr double kFlushHoldMs            = 50.0;
constexpr double kFlushMaxMs             = 3000.0;

/** Optional → YAML node helper: writes the value when present, otherwise
 *  leaves the key absent so the YAML stays compact. */
template <typename T>
void writeOpt (YAML::Node& node, const char* key, const std::optional<T>& v)
{
    if (v.has_value())
        node[key] = *v;
}

YAML::Node metricsToYaml (const CellMetrics&            m,
                            const schemas::Articulation&  art,
                            int                           pdcSamples,
                            int                           sampleRate)
{
    YAML::Node n;
    n["schema"]      = "vstdelay/cell-features/v1";
    n["sample_rate"] = sampleRate;
    n["pdc_samples"] = pdcSamples;

    YAML::Node metrics;
    writeOpt (metrics, "time_to_threshold_ms",       m.timeToThresholdMs);
    writeOpt (metrics, "time_to_peak_ms",            m.timeToPeakMs);
    writeOpt (metrics, "time_to_90pct_sustain_ms",   m.timeToNinetyPctSustainMs);
    writeOpt (metrics, "time_to_pitch_arrival_ms",   m.timeToPitchArrivalMs);
    writeOpt (metrics, "sustain_drift_slope",        m.sustainDriftSlope);
    writeOpt (metrics, "time_to_silence_ms",         m.timeToSilenceMs);
    writeOpt (metrics, "sustain_level_dbfs",         m.sustainLevelDbfs);
    writeOpt (metrics, "peak_dbfs",                  m.peakDbfs);
    writeOpt (metrics, "post_attack_pitch_confidence", m.postAttackPitchConfidence);
    if (! m.onsetMsByDetector.empty())
    {
        YAML::Node onset (YAML::NodeType::Map);
        for (const auto& [name, ms] : m.onsetMsByDetector)
            onset[name] = ms;
        metrics["onset_ms"] = onset;
    }
    if (! m.legatoOnsetMsByDetector.empty())
    {
        YAML::Node legato (YAML::NodeType::Map);
        for (const auto& [name, ms] : m.legatoOnsetMsByDetector)
            legato[name] = ms;
        metrics["legato_onset_ms"] = legato;
    }
    if (! m.sustainOnsetMsByDetector.empty())
    {
        YAML::Node sustain (YAML::NodeType::Map);
        for (const auto& [name, ms] : m.sustainOnsetMsByDetector)
            sustain[name] = ms;
        metrics["sustain_onset_ms"] = sustain;
    }
    // Persist the detector config that produced this cell's results so
    // the Analyze tab can compare against the articulation's *current*
    // config later and re-run only the cells whose snapshot has drifted.
    // We always write the field that matches the articulation type
    // (filled with defaults when the articulation hadn't customised it).
    using AT = schemas::ArticulationType;
    switch (art.type)
    {
        case AT::Short:
            metrics["short_onset_config"]
                = art.shortOnset.value_or (schemas::ShortOnsetConfig{});
            break;
        case AT::Sustain:
        case AT::Trill:
        case AT::FromPrefix:
            metrics["sustain_onset_config"]
                = art.sustainOnset.value_or (schemas::SustainOnsetConfig{});
            break;
        case AT::Legato:
            metrics["legato_onset_config"]
                = art.legatoOnset.value_or (schemas::LegatoOnsetConfig{});
            metrics["sustain_onset_config"]
                = art.sustainOnset.value_or (schemas::SustainOnsetConfig{});
            break;
    }
    n["metrics"] = metrics;
    return n;
}

}  // namespace

juce::AudioBuffer<float> sliceMainStereoBus (const juce::AudioBuffer<float>& source,
                                              int                             startSample,
                                              int                             numSamples)
{
    const int clampedStart = std::clamp (startSample, 0, source.getNumSamples());
    const int available    = source.getNumSamples() - clampedStart;
    const int sliceLen     = std::clamp (numSamples, 0, available);
    const int inChannels   = source.getNumChannels();
    const int outChannels  = std::min (2, inChannels);

    juce::AudioBuffer<float> stereo (std::max (1, outChannels), sliceLen);
    stereo.clear();
    for (int ch = 0; ch < outChannels; ++ch)
        stereo.copyFrom (ch, 0, source, ch, clampedStart, sliceLen);
    return stereo;
}

// ── Lifecycle ────────────────────────────────────────────────────────────────

Pipeline::Pipeline (Settings s, hosting::HostedPluginManager& m)
    : juce::Thread ("VstDelayPipeline"),
      settings (std::move (s)),
      manager  (m)
{
    planned = expandArticulations (settings.articulations, settings.measurementDefaults);
}

Pipeline::~Pipeline()
{
    cancel();
    stopThread (10'000);
    if (initialised && manifestDirtyCells > 0)
    {
        try { saveManifest(); } catch (...) {}
    }
}

void Pipeline::cancel()
{
    cancelled.store (true, std::memory_order_release);
    signalThreadShouldExit();
}

Pipeline::Progress Pipeline::snapshotProgress() const
{
    Progress p;
    p.totalCells   = static_cast<int> (planned.size());
    p.doneCells    = doneCells   .load (std::memory_order_acquire);
    p.failedCells  = failedCells .load (std::memory_order_acquire);
    p.skippedCells = skippedCells.load (std::memory_order_acquire);
    p.prunedCells  = prunedCells .load (std::memory_order_acquire);
    p.cancelled    = cancelled   .load (std::memory_order_acquire);
    p.finished     = finished    .load (std::memory_order_acquire);
    {
        std::scoped_lock lock (stateMutex);
        p.currentCellId = currentCellId;
    }
    return p;
}

juce::File Pipeline::manifestFile() const
{
    return settings.outDir.getChildFile (kManifestName);
}

// ── Run loop ─────────────────────────────────────────────────────────────────

void Pipeline::runSynchronously()
{
    run();
}

void Pipeline::run()
{
    while (! threadShouldExit() && stepOneCell())
    { /* keep stepping */ }

    if (! finalised)
        finalizeOnce();
}

void Pipeline::initOnce()
{
    settings.outDir.createDirectory();
    settings.outDir.getChildFile (kAudioSubdir)   .createDirectory();
    settings.outDir.getChildFile (kFeaturesSubdir).createDirectory();

    loadOrCreateManifest();

    if (manager.getPluginInstance (settings.pluginId) == nullptr)
        throw std::runtime_error ("Pipeline: plugin id not loaded");

    artIndex.clear();
    for (const auto& a : settings.articulations)
        artIndex.emplace (a.name, &a);

    repController = std::make_unique<AdaptiveRepetitionController> (
        AdaptiveRepetitionParams {},
        [this] (const std::string& artName) -> bool
        {
            if (const auto it = artIndex.find (artName); it != artIndex.end() && it->second != nullptr)
            {
                if (it->second->adaptiveRepetitions.has_value())
                    return *it->second->adaptiveRepetitions;
            }
            return settings.measurementDefaults.adaptiveRepetitions;
        },
        [this] (const std::string& artName) -> int
        {
            if (const auto it = artIndex.find (artName); it != artIndex.end() && it->second != nullptr)
            {
                if (it->second->repetitionsOverride.has_value())
                    return *it->second->repetitionsOverride;
            }
            return settings.measurementDefaults.repetitions;
        });

    const auto adaptiveFile = settings.outDir.getChildFile (kAdaptiveRepsFileName);
    if (! settings.force && adaptiveFile.existsAsFile())
    {
        const auto restored = loadAdaptiveRepetitionsFile (adaptiveFile);
        if (! restored.empty())
            repController->restore (restored);
    }
    else if (! settings.force && ! manifest.cells.empty())
    {
        // Legacy resume without adaptive_repetitions.yaml: disable adaptive
        // pruning for any articulation that already has Done cells in manifest.
        std::unordered_map<std::string, std::string> keyToName;
        for (const auto& a : settings.articulations)
            keyToName.emplace (sanitiseArticulationKey (a.name), a.name);
        for (const auto& mc : manifest.cells)
        {
            if (mc.status != schemas::CellStatus::Done)
                continue;
            if (const auto parsed = parseCellId (mc.cellId); parsed.has_value())
            {
                if (const auto it = keyToName.find (parsed->articulationKey); it != keyToName.end())
                    repController->markDisabled (it->second);
            }
        }
    }
    lastSavedClosedBursts = 0;
    lastAdaptiveSaveMs    = juce::Time::getMillisecondCounterHiRes();

    pdcSamples          = std::max (0, manager.getPluginInstance (settings.pluginId)->getLatencySamples());
    manifest.pdcSamples = pdcSamples;
    initialised         = true;
}

void Pipeline::finalizeOnce()
{
    if (finalised)
        return;
    if (initialised)
    {
        if (repController != nullptr)
        {
            repController->finalize();
            try { saveAdaptiveState (/*forceSave*/ true); } catch (...) {}
        }
        manifest.finishedAt = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
        try { saveManifest(); } catch (...) {}
    }
    finalised = true;
    finished.store (true, std::memory_order_release);
    sendChangeMessage();
}

bool Pipeline::stepOneCell()
{
    if (! initialised)
    {
        try { initOnce(); }
        catch (const std::exception& e)
        {
            juce::Logger::writeToLog (juce::String ("Pipeline aborted: ") + e.what());
            finalizeOnce();
            return false;
        }
    }

    if (cancelled.load (std::memory_order_acquire)
        || nextCellIndex >= static_cast<int> (planned.size()))
    {
        finalizeOnce();
        return false;
    }

    const auto& cell = planned[static_cast<std::size_t> (nextCellIndex++)];
    const auto id = cellId (cell);
    {
        std::scoped_lock lock (stateMutex);
        currentCellId = id;
    }
    sendChangeMessage();

    if (! settings.force && isAlreadyDone (id))
    {
        skippedCells.fetch_add (1, std::memory_order_acq_rel);
        if (onCellComplete)
            onCellComplete (id, schemas::CellStatus::Skipped);
        const bool more = nextCellIndex < static_cast<int> (planned.size())
                          && ! cancelled.load (std::memory_order_acquire);
        if (! more)
            finalizeOnce();
        return more;
    }

    if (! cell.isWarmup && repController != nullptr)
    {
        const int beforeClosed = repController->closedBurstCount();
        const bool renderIt    = repController->shouldRender (cell);
        if (repController->closedBurstCount() != beforeClosed)
            saveAdaptiveState (/*forceSave*/ false);
        if (! renderIt)
        {
            recordCellInManifest (id, {}, {}, schemas::CellStatus::Pruned, "adaptive_repetitions");
            prunedCells.fetch_add (1, std::memory_order_acq_rel);
            if (onCellComplete)
                onCellComplete (id, schemas::CellStatus::Pruned);
            const bool more = nextCellIndex < static_cast<int> (planned.size())
                              && ! cancelled.load (std::memory_order_acquire);
            if (! more)
                finalizeOnce();
            return more;
        }
    }

    const auto* artPtr = artIndex.count (cell.articulationName)
                              ? artIndex[cell.articulationName]
                              : nullptr;
    if (artPtr == nullptr)
    {
        recordCellInManifest (id, {}, {}, schemas::CellStatus::Failed,
                                "articulation not found");
        failedCells.fetch_add (1, std::memory_order_acq_rel);
        if (onCellComplete)
            onCellComplete (id, schemas::CellStatus::Failed);
        const bool more = nextCellIndex < static_cast<int> (planned.size())
                          && ! cancelled.load (std::memory_order_acquire);
        if (! more)
            finalizeOnce();
        return more;
    }

    StrategyConfig cfg;
    cfg.articulation = *artPtr;
    cfg.sampleRate   = settings.sampleRate;
    cfg.pdcSamples   = pdcSamples;

    auto strategy = makeStrategy (artPtr->type);
    try
    {
        runOneCell (cell, cfg, *strategy);
    }
    catch (const std::exception& e)
    {
        recordCellInManifest (id, {}, {}, schemas::CellStatus::Failed, e.what());
        failedCells.fetch_add (1, std::memory_order_acq_rel);
        if (onCellComplete)
            onCellComplete (id, schemas::CellStatus::Failed);
    }

    const bool more = nextCellIndex < static_cast<int> (planned.size())
                      && ! cancelled.load (std::memory_order_acquire);
    if (! more)
        finalizeOnce();
    return more;
}

void Pipeline::runOneCell (const Cell& cell,
                            const StrategyConfig& cfg,
                            Strategy& strategy)
{
    auto* instance = manager.getPluginInstance (settings.pluginId);
    if (instance == nullptr)
        throw std::runtime_error ("plugin instance disappeared mid-run");

    const auto strategyOut = strategy.prepare (cell, cfg);

    // Assemble the full MIDI buffer:
    //   sample 0                    → panic (all-notes-off, all-CCs-off, etc.)
    //   + kPanicSettleMs            → cell's CC1 / CC11 burst
    //   + kCcSettleMs               → articulation prefix (keyswitches, reset CCs)
    //   + prefix settle             → strategy's measurement MIDI
    //
    // Order matters: CC1/CC11 must land BEFORE the prefix so a keyswitch
    // that selects a layer based on CC state sees this cell's values
    // (not the previous cell's, which the panic's all-controllers-off
    // also wipes back to zero — without re-emitting CCs here the prefix
    // would observe CC1 = 0, CC11 = 0).
    Cell effectiveCell      = cell;
    if (cfg.articulation.ccRamp.has_value()
        && (cfg.articulation.type == schemas::ArticulationType::Sustain
            || cfg.articulation.type == schemas::ArticulationType::FromPrefix))
    {
        const int rampCc  = cfg.articulation.ccRamp->ccNumber;
        const int initVal = juce::jlimit (0, 127, cfg.articulation.ccRamp->startValue);
        if (rampCc == 1)       effectiveCell.cc1  = initVal;
        else if (rampCc == 11) effectiveCell.cc11 = initVal;
    }

    const bool resetControllers = (effectiveCell.cc1 >= 0 && effectiveCell.cc11 >= 0);
    juce::MidiBuffer fullMidi;
    appendPanic (fullMidi, /*sampleStart*/ 0, resetControllers);

    const int ccStart       = msToSamples (kPanicSettleMs, cfg.sampleRate);
    appendCellCcs (fullMidi, effectiveCell, ccStart);

    const int prefixStart   = ccStart + msToSamples (kCcSettleMs, cfg.sampleRate);
    const int measureStart  = appendPrefix (fullMidi, cfg.articulation,
                                              prefixStart, cfg.sampleRate);

    for (const auto m : strategyOut.midi)
        fullMidi.addEvent (m.getMessage(), m.samplePosition + measureStart);

    const int totalSamples = measureStart + strategyOut.totalSamples;

    const int lastMidiSample = std::max ({
        measureStart + strategyOut.measurementNoteOnSample,
        measureStart + strategyOut.measurementNoteOffSample,
        fullMidi.isEmpty() ? 0 : fullMidi.getLastEventTime()
    });

    OfflineRenderer::Options renderOpts;
    renderOpts.sampleRate             = cfg.sampleRate;
    renderOpts.blockSize              = settings.blockSize;
    renderOpts.numChannels            = 2;
    renderOpts.bpm                    = settings.bpm;
    renderOpts.earlyStopMinSample     = lastMidiSample + std::max (0, cfg.pdcSamples)
                                        + msToSamples (kEarlyStopMinTailMs, cfg.sampleRate);
    renderOpts.earlyStopThresholdDbfs = kEarlyStopThresholdDbfs;
    renderOpts.earlyStopHoldSamples   = msToSamples (kEarlyStopHoldMs, cfg.sampleRate);

    auto renderAndFlush = [&]() -> juce::AudioBuffer<float>
    {
        auto audio = OfflineRenderer::render (manager, settings.pluginId,
                                              fullMidi, totalSamples, renderOpts);

        // If the cell did not early-stop on silence and ended with residual energy
        // above -70 dBFS (e.g. a wet reverb tail), flush the plugin in-place before
        // the next cell so reverb cannot bleed across cells.  Dry patches that
        // already early-stopped skip this completely.
        if (audio.getNumSamples() >= totalSamples)
        {
            const int tailCheckSamples = std::min (audio.getNumSamples(),
                                                   msToSamples (static_cast<int> (kFlushHoldMs), cfg.sampleRate));
            const int tailCheckStart   = std::max (0, audio.getNumSamples() - tailCheckSamples);
            const float tailDbfs       = features::linearToDbfs (
                features::rms (audio, tailCheckStart, tailCheckSamples));
            if (tailDbfs >= kEarlyStopThresholdDbfs)
            {
                OfflineRenderer::FlushOptions flushOpts;
                flushOpts.sampleRate    = cfg.sampleRate;
                flushOpts.blockSize     = settings.blockSize;
                flushOpts.numChannels   = 2;
                flushOpts.thresholdDbfs = kEarlyStopThresholdDbfs;
                flushOpts.holdMs        = kFlushHoldMs;
                flushOpts.maxFlushMs    = kFlushMaxMs;
                flushOpts.bpm           = settings.bpm;
                OfflineRenderer::flushTail (manager, settings.pluginId, flushOpts);
            }
        }
        return audio;
    };

    const int effectiveWarmups = std::max (
        0, cfg.articulation.warmupRepetitionsOverride.value_or (
               settings.measurementDefaults.warmupRepetitions));

    // When per-cell warmups are disabled (warmup_repetitions == 0), run a
    // single throwaway warmup hit on the first cell of each articulation to
    // settle keyswitch / script / engine state without multiplying total cells.
    if (! cell.isWarmup && effectiveWarmups == 0
        && warmedArticulations.count (cell.articulationName) == 0)
    {
        (void) renderAndFlush();
        warmedArticulations.insert (cell.articulationName);
    }

    auto fullAudio = renderAndFlush();

    // Re-query plugin latency after render: some plugins only report their
    // real PDC after prepareToPlay() or change it when an articulation
    // keyswitch / prefix runs.  Persist both per-cell and in the manifest.
    const int cellPdc = std::max (0, instance->getLatencySamples());
    pdcSamples          = cellPdc;
    manifest.pdcSamples = cellPdc;

    const auto id = cellId (cell);

    // Explicit per-cell warmup cells (e.g. `full` profile) only need to warm
    // the plugin; skip feature extraction and WAV/YAML disk writes.
    if (cell.isWarmup)
    {
        warmedArticulations.insert (cell.articulationName);
        recordCellInManifest (id, {}, {}, schemas::CellStatus::Done);
        doneCells.fetch_add (1, std::memory_order_acq_rel);
        if (onCellComplete)
            onCellComplete (id, schemas::CellStatus::Done);
        return;
    }

    StrategyConfig extractCfg = cfg;
    extractCfg.pdcSamples = cellPdc;

    // Slice off the prefix portion and trim to the main stereo bus BEFORE
    // metric extraction.  Multi-out plugins (Kontakt with 16 outputs being
    // the common offender) leave channels 2..N-1 silent; extracting on the
    // raw multi-channel buffer would dilute RMS / mono-fold averages across
    // all N channels and make measurement-time YAML disagree with post-hoc
    // AnalyzePage recomputations on the saved 2-channel WAV.
    const int sliceStart = measureStart;
    auto stereoAudio = sliceMainStereoBus (fullAudio, sliceStart,
                                           fullAudio.getNumSamples() - sliceStart);
    auto metrics = strategy.extract (stereoAudio, strategyOut, extractCfg);

    // Safety net when per-cell warmups are disabled: if an un-warmed cell ever
    // renders silent (e.g. a purged/lazy-loaded sample that missed its first
    // offline trigger), automatically re-render that single cell once.
    if (effectiveWarmups == 0 && analysis::isSilentCell (toMetricsRead (metrics)))
    {
        fullAudio = renderAndFlush();
        const int retryPdc = std::max (0, instance->getLatencySamples());
        pdcSamples            = retryPdc;
        manifest.pdcSamples   = retryPdc;
        extractCfg.pdcSamples = retryPdc;
        stereoAudio = sliceMainStereoBus (fullAudio, sliceStart,
                                          fullAudio.getNumSamples() - sliceStart);
        metrics = strategy.extract (stereoAudio, strategyOut, extractCfg);
    }

    if (repController != nullptr)
    {
        const auto read    = toMetricsRead (metrics);
        const bool silent  = analysis::isSilentCell (read);
        const auto primary = silent
                                 ? std::nullopt
                                 : analysis::pickPrimaryMetric (extractCfg.articulation, read);
        std::optional<double> attack;
        if (! silent && extractCfg.articulation.type == schemas::ArticulationType::Legato)
            attack = analysis::pickLegatoAttackMetric (extractCfg.articulation, read);
        const int beforeClosed = repController->closedBurstCount();
        repController->recordResult (cell, primary, attack);
        if (repController->closedBurstCount() != beforeClosed)
            saveAdaptiveState (/*forceSave*/ false);
    }

    persistAudio    (cell, stereoAudio);
    persistFeatures (cell, extractCfg.articulation, metrics, extractCfg.pdcSamples);

    recordCellInManifest (id,
                            audioPathFor    (cell).getRelativePathFrom (settings.outDir).toStdString(),
                            featuresPathFor (cell).getRelativePathFrom (settings.outDir).toStdString(),
                            schemas::CellStatus::Done);

    doneCells.fetch_add (1, std::memory_order_acq_rel);
    if (onCellComplete)
        onCellComplete (id, schemas::CellStatus::Done);
}

// ── Manifest I/O ─────────────────────────────────────────────────────────────

void Pipeline::loadOrCreateManifest()
{
    const auto path = manifestFile();
    if (path.existsAsFile() && ! settings.force)
    {
        try
        {
            manifest = io::YamlIO::load (path).as<schemas::Manifest>();
        }
        catch (...)
        {
            // Corrupt manifest: start fresh.
            manifest = {};
        }
    }
    else
    {
        manifest = {};
    }

    if (manifest.startedAt.empty())
        manifest.startedAt = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
    manifest.sampleRate    = settings.sampleRate;
    manifest.blockSize     = settings.blockSize;
    manifest.pluginName    = settings.pluginName;
    manifest.pluginVersion = settings.pluginVersion;
    manifest.pluginPath    = settings.pluginPath;

    manifestIndexById.clear();
    manifestIndexById.reserve (manifest.cells.size());
    for (std::size_t i = 0; i < manifest.cells.size(); ++i)
        manifestIndexById[manifest.cells[i].cellId] = i;

    manifestDirtyCells = 0;
    lastManifestSaveMs = juce::Time::getMillisecondCounterHiRes();
}

void Pipeline::saveManifest()
{
    io::YamlIO::saveAtomic (manifestFile(),
                              YAML::convert<schemas::Manifest>::encode (manifest));
    manifestDirtyCells = 0;
    lastManifestSaveMs = juce::Time::getMillisecondCounterHiRes();
}

void Pipeline::maybeSaveManifest()
{
    // Adaptive flush cadence so 20k+ cell runs avoid O(N^2) YAML rewrite overhead
    // while still checkpointing at least every 30 seconds for crash resumability.
    constexpr int    kMinFlushEveryNCells     = 200;
    constexpr double kManifestFlushIntervalMs = 30'000.0;

    if (manifestDirtyCells <= 0)
        return;

    const int flushEveryNCells = std::max (
        kMinFlushEveryNCells,
        static_cast<int> (manifest.cells.size() / 20));
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    if (manifestDirtyCells >= flushEveryNCells
        || (nowMs - lastManifestSaveMs) >= kManifestFlushIntervalMs)
    {
        saveManifest();
    }
}

void Pipeline::saveAdaptiveState (bool forceSave)
{
    if (repController == nullptr)
        return;

    const auto snap = repController->snapshot();
    if (snap.empty())
        return;

    const bool anyEnabled = std::any_of (
        snap.begin(), snap.end(),
        [] (const auto& kv) { return kv.second.decision != RepDecision::Disabled; });
    if (! anyEnabled)
        return;

    const int closedNow = repController->closedBurstCount();
    const double nowMs  = juce::Time::getMillisecondCounterHiRes();
    constexpr double kAdaptiveFlushIntervalMs = 10'000.0;
    if (! forceSave
        && (closedNow - lastSavedClosedBursts) < 8
        && (nowMs - lastAdaptiveSaveMs) < kAdaptiveFlushIntervalMs)
    {
        return;
    }

    saveAdaptiveRepetitionsFile (settings.outDir.getChildFile (kAdaptiveRepsFileName), snap);
    lastSavedClosedBursts = closedNow;
    lastAdaptiveSaveMs    = nowMs;
}

bool Pipeline::isAlreadyDone (const std::string& id) const
{
    const auto it = manifestIndexById.find (id);
    if (it == manifestIndexById.end())
        return false;
    const auto st = manifest.cells[it->second].status;
    return st == schemas::CellStatus::Done || st == schemas::CellStatus::Pruned;
}

void Pipeline::recordCellInManifest (const std::string& id,
                                       const std::string& audioPath,
                                       const std::string& featuresPath,
                                       schemas::CellStatus status,
                                       const std::string& errorMessage)
{
    // Replace any pre-existing entry with the same cell id (resume after
    // failure, force-rerender) in O(1), and batch manifest.yaml flushes so
    // large runs (10k+ cells) stay O(N) instead of O(N^2) YAML I/O.
    if (const auto it = manifestIndexById.find (id); it != manifestIndexById.end())
    {
        auto& c        = manifest.cells[it->second];
        c.audioPath    = audioPath;
        c.featuresPath = featuresPath;
        c.status       = status;
        c.errorMessage = errorMessage;
        ++manifestDirtyCells;
        maybeSaveManifest();
        return;
    }
    manifestIndexById.emplace (id, manifest.cells.size());
    manifest.cells.push_back ({ id, audioPath, featuresPath, status, errorMessage });
    ++manifestDirtyCells;
    maybeSaveManifest();
}

// ── On-disk paths ────────────────────────────────────────────────────────────

juce::File Pipeline::audioPathFor (const Cell& cell) const
{
    return settings.outDir.getChildFile (kAudioSubdir)
                          .getChildFile (juce::String (cellId (cell)) + ".wav");
}

juce::File Pipeline::featuresPathFor (const Cell& cell) const
{
    return settings.outDir.getChildFile (kFeaturesSubdir)
                          .getChildFile (juce::String (cellId (cell)) + ".yaml");
}

void Pipeline::persistAudio (const Cell& cell, const juce::AudioBuffer<float>& audio)
{
    io::AudioIO::writeWav (audioPathFor (cell), audio,
                            static_cast<double> (settings.sampleRate));
}

void Pipeline::persistFeatures (const Cell& cell,
                                  const schemas::Articulation& art,
                                  const CellMetrics& metrics,
                                  int pdcSamplesArg)
{
    auto node = metricsToYaml (metrics, art, pdcSamplesArg, settings.sampleRate);
    node["cell_id"] = cellId (cell);
    io::YamlIO::saveAtomic (featuresPathFor (cell), node);
}

}  // namespace vstdelayest::measure
