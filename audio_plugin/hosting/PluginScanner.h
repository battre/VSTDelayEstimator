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

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

namespace vstdelayest::hosting
{

/** Scans VST3 + AU directories on a background thread and populates a
 *  juce::KnownPluginList.  Progress and completion callbacks are always
 *  dispatched on the message thread via juce::MessageManager::callAsync.
 *
 *  Usage:
 *    PluginScanner scanner (knownList, formatManager);
 *    scanner.loadCacheFromDisk();        // pre-populate from previous scan
 *    scanner.onProgress = [] (float p) { ... };
 *    scanner.onComplete = [] { ... };
 *    scanner.startScan();                // returns immediately
 */
class PluginScanner final : public juce::Thread
{
public:
    PluginScanner (juce::KnownPluginList&          list,
                   juce::AudioPluginFormatManager& formats);
    ~PluginScanner() override;

    /** Start a fresh scan of default VST3 / AU directories.  No-op if a scan
     *  is already running. */
    void startScan();

    /** Scan a single plugin file (`.vst3` bundle on macOS / Windows /
     *  Linux, or `.component` AU bundle on macOS) and add its types to the
     *  KnownPluginList.  Goes through the same OOP worker as `startScan`,
     *  so a crashing plugin only kills the worker.  No-op if a scan is
     *  already in progress.
     *
     *  Format is auto-detected from the file extension; unsupported
     *  extensions (e.g. `.dll`) are reported via `onComplete` with no
     *  types added. */
    void startSingleFileScan (const juce::File& pluginFile);

    /** Stop the current scan (blocks briefly). */
    void stopScan();

    /** True if a scan is currently in progress. */
    [[nodiscard]] bool isScanning() const noexcept { return isThreadRunning(); }

    /** Called on the message thread.  @a progress is in [0, 1]. */
    std::function<void (float progress)> onProgress;

    /** Called on the message thread when the scan finishes (or is stopped). */
    std::function<void()> onComplete;

    /** Load cached scan results from disk into the KnownPluginList.  Tolerates
     *  a missing or malformed cache file (clears nothing in that case). */
    void loadCacheFromDisk();

    /** Static variant — operates on any KnownPluginList without having to
     *  spin up a scanner instance.  Used by PluginBrowser at construction
     *  time so previously-scanned plugins show up on app launch. */
    static void loadCacheFromDiskInto (juce::KnownPluginList& list);

    /** Persist the current KnownPluginList to the cache file. */
    void saveCacheToDisk() const;

    /** Static variant — persists @a list to the scan cache file. */
    static void saveCacheToDiskFrom (const juce::KnownPluginList& list);

    /** Path of the persisted scan cache (under userApplicationDataDirectory). */
    [[nodiscard]] static juce::File getScanCacheFile();

    /** Path of the dead-man's-pedal file passed to PluginDirectoryScanner.
     *  JUCE writes the path of the plugin currently being scanned into this
     *  file; if the host crashes mid-scan, the entry survives and the next
     *  scan auto-blacklists that plugin so the host doesn't crash again. */
    [[nodiscard]] static juce::File getDeadMansPedalFile();

private:
    void run() override;

    juce::KnownPluginList&          knownList;
    juce::AudioPluginFormatManager& formatManager;

    /** Set by `startSingleFileScan` before `startThread`.  Empty means
     *  "scan default locations" (the full-scan path). */
    juce::File                         singleFileToScan;

    /** Shared cancellation flag for message-thread `callAsync` dispatches.
     *  Created fresh on each scan start and set to `false` in `stopScan()` /
     *  `~PluginScanner()` so queued callbacks never touch `knownList` or
     *  caller callbacks after cancellation or destruction. */
    std::shared_ptr<std::atomic<bool>> callbackGuard;

    /** Snapshot of `knownList` captured on the message thread before starting
     *  a full scan, so `run()` never reads or mutates `knownList` directly
     *  from the background thread. */
    std::unique_ptr<juce::XmlElement>  initialListSnapshot;

    /** Snapshots of `onProgress` / `onComplete` captured on the message
     *  thread before starting the scan thread. */
    std::function<void (float)>        activeProgressCb;
    std::function<void()>              activeCompleteCb;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginScanner)
};

}  // namespace vstdelayest::hosting
