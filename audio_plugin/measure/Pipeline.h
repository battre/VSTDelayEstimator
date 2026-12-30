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

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

#include <juce_core/juce_core.h>

#include "AdaptiveRepetitions.h"
#include "Cell.h"
#include "Strategies.h"
#include "../hosting/HostedPluginManager.h"
#include "../schemas/Articulation.h"
#include "../schemas/Manifest.h"
#include "../schemas/Project.h"

namespace vstdelayest::measure
{

/** Extract `[startSample, startSample + numSamples)` from @a source and trim
 *  to the main stereo bus (at most 2 channels, minimum 1 channel).  Multi-out
 *  plugins (e.g. Kontakt with 16 outputs) leave channels 2..N-1 silent;
 *  trimming BEFORE metric extraction avoids attenuating RMS and mono-fold
 *  averages by the silent channels, and ensures measurement-time YAML
 *  matches post-hoc recomputations on the persisted stereo WAV. */
[[nodiscard]] juce::AudioBuffer<float> sliceMainStereoBus (
    const juce::AudioBuffer<float>& source,
    int                             startSample,
    int                             numSamples);

/** Drives the full per-run measurement loop.
 *
 *  Responsibilities:
 *    - Expand the articulation list + project defaults into cells
 *      (via `expandArticulations`).
 *    - For each cell: assemble panic + prefix + measurement MIDI, render
 *      through `OfflineRenderer`, extract metrics, persist WAV + features.
 *    - Update a manifest atomically per cell so the run is resumable.
 *    - Honour cancellation between cells (the in-flight cell completes,
 *      the manifest is flushed, the thread exits cleanly).
 *
 *  ## Threading
 *
 *  The architecture doc envisions running measurement on a worker thread so
 *  the UI stays responsive.  In practice many real-world sample libraries
 *  (Vital, presumably others) hang when their `processBlock` is called from
 *  a generic JUCE worker thread — they appear to require the message-thread
 *  guarantee for some part of their internal state machinery.
 *
 *  Two entry points; callers pick based on the plugin:
 *    - `runSynchronously()` runs the whole loop on the calling thread.
 *      This is what the UI's measure page should use, scheduled cell-by-cell
 *      via `juce::MessageManager::callAsync` so the UI can repaint between
 *      cells.  Works for every plugin tested so far.
 *    - `startThread()` (inherited from juce::Thread) runs the loop on a
 *      JUCE worker thread.  Faster path with no UI involvement, but unsafe
 *      for plugins with main-thread affinity.  Tests use it only when no
 *      real plugin is involved (empty plan, missing-id error path).
 *
 *  ## Plugin lifetime
 *
 *  The plugin must already be loaded via the supplied HostedPluginManager —
 *  the caller is responsible for `loadPlugin()` before starting the run and
 *  `unloadPlugin()` after it finishes.  Inside the loop we touch the hosted
 *  instance directly via `getPluginInstance()`; HostedPluginManager
 *  guarantees the instance lifetime as long as nobody calls unloadPlugin
 *  from another thread for the duration of the run.
 *
 *  ## Progress
 *
 *  After every cell completion, the optional `onCellComplete` callback fires
 *  on whichever thread runs the loop; the ChangeBroadcaster is notified for
 *  passive UI subscribers. */
class Pipeline final : public juce::Thread,
                        public juce::ChangeBroadcaster
{
public:
    struct Settings
    {
        /** Output run directory.  Created if missing.  Persists `manifest.yaml`,
         *  `audio/<cellId>.wav`, `features/<cellId>.yaml`. */
        juce::File outDir;

        std::vector<schemas::Articulation>  articulations;
        /** Project-level defaults; per-articulation overrides on the
         *  Articulation struct take precedence inside the cell expansion. */
        schemas::MeasurementDefaults        measurementDefaults {};

        /** Already loaded into @ref manager by the caller.  Pipeline does not
         *  load or unload — the surrounding workflow controls plugin
         *  lifetime so cancellation / errors don't leave plugins dangling. */
        std::uint32_t pluginId { 0 };

        int    sampleRate { 48'000 };
        int    blockSize  { 64 };
        /** Synthetic transport tempo (BPM) exposed via AudioPlayHead during
         *  offline cell renders and tail flushes. */
        double bpm        { 120.0 };

        /** Re-render every cell even if the manifest already lists it as
         *  done.  Used by the UI's *Force re-render* checkbox. */
        bool force { false };

        /** Optional plugin metadata that gets persisted into the manifest. */
        std::string pluginName;
        std::string pluginVersion;
        std::string pluginPath;
    };

    /** Snapshot of pipeline progress for the UI.  All fields are read with
     *  acquire ordering; the progress callback fires after every cell so the
     *  UI never has to poll. */
    struct Progress
    {
        int          totalCells   { 0 };
        int          doneCells    { 0 };
        int          failedCells  { 0 };
        int          skippedCells { 0 };
        int          prunedCells  { 0 };
        std::string  currentCellId;
        bool         finished     { false };
        bool         cancelled    { false };
    };

    Pipeline (Settings settings, hosting::HostedPluginManager& manager);
    ~Pipeline() override;

    /** Request graceful cancellation.  The thread finishes the in-flight cell,
     *  flushes the manifest, and exits.  Idempotent. */
    void cancel();

    /** Snapshot the current progress in a thread-safe way. */
    [[nodiscard]] Progress snapshotProgress() const;

    /** Optional callback fired (on the worker thread) once per cell after the
     *  manifest is flushed.  Tests use this to inject cancellation requests at
     *  precise points; production code subscribes to the ChangeBroadcaster. */
    std::function<void (const std::string& cellId, schemas::CellStatus)> onCellComplete;

    /** Path to the manifest file inside `settings.outDir`. */
    [[nodiscard]] juce::File manifestFile() const;

    /** Test-only accessor: return the planned cells without running. */
    [[nodiscard]] const std::vector<Cell>& cells() const noexcept { return planned; }

    /** Run the loop on the calling thread instead of via juce::Thread.  Used
     *  by tests that want deterministic single-threaded execution; production
     *  code uses startThread().  Both paths share the same body. */
    void runSynchronously();

    /** Process at most one planned cell.  Returns true if more cells remain
     *  (caller should call again).  First invocation performs init (loads
     *  manifest, captures PDC); when @ref cancelled is set or all cells are
     *  consumed, runs final cleanup (writes finished_at into the manifest)
     *  and returns false.
     *
     *  This is what the MeasurePage uses, scheduled cell-by-cell via
     *  `juce::MessageManager::callAsync`, so every processBlock runs on the
     *  message thread (avoids the Vital-style hang) but the UI still
     *  repaints between cells. */
    bool stepOneCell();

private:
    void run() override;
    void runOneCell (const Cell& cell, const StrategyConfig& cfg, Strategy& strategy);

    void initOnce();
    void finalizeOnce();

    void loadOrCreateManifest();
    void saveManifest();
    void maybeSaveManifest();
    void saveAdaptiveState (bool forceSave);
    void recordCellInManifest (const std::string& cellId,
                                const std::string& audioPath,
                                const std::string& featuresPath,
                                schemas::CellStatus status,
                                const std::string& errorMessage = {});
    [[nodiscard]] bool isAlreadyDone (const std::string& cellId) const;

    void persistAudio    (const Cell& cell, const juce::AudioBuffer<float>& audio);
    void persistFeatures (const Cell&                  cell,
                            const schemas::Articulation& art,
                            const CellMetrics&           metrics,
                            int                          pdcSamplesArg);

    juce::File audioPathFor    (const Cell& cell) const;
    juce::File featuresPathFor (const Cell& cell) const;

    Settings                       settings;
    hosting::HostedPluginManager&  manager;

    std::vector<Cell> planned;

    schemas::Manifest manifest;
    std::unordered_map<std::string, std::size_t> manifestIndexById;
    int               manifestDirtyCells { 0 };
    double            lastManifestSaveMs { 0.0 };

    /** Per-step cursor.  initOnce / finalizeOnce flip the bools; stepOneCell
     *  walks `planned` from `nextCellIndex`. */
    bool                                  initialised      { false };
    bool                                  finalised        { false };
    int                                   nextCellIndex    { 0 };
    std::unordered_map<std::string,
                          const schemas::Articulation*>  artIndex;
    std::set<std::string>                 warmedArticulations;
    int                                   pdcSamples       { 0 };
    std::unique_ptr<AdaptiveRepetitionController> repController;
    int                                   lastSavedClosedBursts { 0 };
    double                                lastAdaptiveSaveMs    { 0.0 };

    mutable std::mutex stateMutex;
    std::atomic<int>   doneCells    { 0 };
    std::atomic<int>   failedCells  { 0 };
    std::atomic<int>   skippedCells { 0 };
    std::atomic<int>   prunedCells  { 0 };
    std::atomic<bool>  cancelled    { false };
    std::atomic<bool>  finished     { false };
    std::string        currentCellId;  // guarded by stateMutex

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Pipeline)
};

}  // namespace vstdelayest::measure
