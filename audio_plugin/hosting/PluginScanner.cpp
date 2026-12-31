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
#include "PluginScanner.h"

#include <atomic>
#include <mutex>
#include <vector>

#include <juce_events/juce_events.h>

#include "PluginScanWorker.h"

namespace vstdelayest::hosting
{

namespace
{

/** Coordinator side of the long-lived plugin-scan helper process.
 *
 *  Why long-lived?  Earlier prototypes spawned one child per plugin file,
 *  which on macOS Sequoia caused TCC to prompt the user for directory
 *  access hundreds of times per scan (each child launch was treated as a
 *  fresh app invocation).  A single child gets one set of TCC grants and
 *  reuses them across every plugin it scans.
 *
 *  Crash isolation: when a plugin crashes the worker, JUCE's
 *  ChildProcessCoordinator fires `handleConnectionLost`; the scanner
 *  appends the offender to the dead-man's-pedal blacklist file, relaunches
 *  the worker, and continues with the remaining files.  Worst case: one
 *  worker-process restart per problematic plugin. */
class ScanCoordinator final : public juce::ChildProcessCoordinator
{
public:
    ScanCoordinator() = default;

    /** Request a scan of @a fileOrId via the worker.  Blocks the calling
     *  (scanner) thread until the worker responds, the connection drops, or
     *  @a timeoutMs elapses.  Returns true on success and fills @a outXml
     *  with the worker's PluginScanResults XML.  Returns false on
     *  connection-lost / timeout — caller treats @a fileOrId as a crasher. */
    /** Default per-file timeout is 3 minutes — Kontakt 8's first-launch
     *  scan does multi-GB sample-library prescan work that easily blows
     *  past 60 s on cold caches. */
    bool scanFile (const juce::String& formatName,
                    const juce::String& fileOrId,
                    juce::String&        outXml,
                    int                  timeoutMs = 180'000)
    {
        {
            std::scoped_lock lock (state.mutex);
            state.responseReady  = false;
            state.connectionLost = false;
            state.lastResponse.clear();
        }

        juce::MemoryOutputStream req;
        req.writeString ("scan");
        req.writeString (formatName);
        req.writeString (fileOrId);
        if (! sendMessageToWorker (req.getMemoryBlock()))
            return false;

        if (! state.responseEvent.wait (timeoutMs))
            return false;

        std::scoped_lock lock (state.mutex);
        if (state.connectionLost || ! state.responseReady)
            return false;
        outXml = state.lastResponse;
        return true;
    }

    void handleMessageFromWorker (const juce::MemoryBlock& mb) override
    {
        juce::MemoryInputStream in (mb, false);
        const auto kind = in.readString();
        const auto body = in.readString();

        std::scoped_lock lock (state.mutex);
        if (kind == "ok")
        {
            state.lastResponse  = body;
            state.responseReady = true;
        }
        else
        {
            state.responseReady = false;
        }
        state.responseEvent.signal();
    }

    void handleConnectionLost() override
    {
        {
            std::scoped_lock lock (state.mutex);
            state.connectionLost = true;
        }
        state.responseEvent.signal();
    }

private:
    struct State
    {
        std::mutex          mutex;
        juce::WaitableEvent responseEvent { false };  // auto-reset
        bool                responseReady  { false };
        bool                connectionLost { false };
        juce::String        lastResponse;
    };
    State state;
};

/** Locate this app's standalone executable so we can spawn ourselves as a
 *  scan worker.  Returns an empty File when running as a VST3 inside a
 *  DAW, in which case the caller falls back to in-process scanning. */
juce::File findOwnExecutable()
{
   #if JUCE_MAC
    const juce::File bundle =
        juce::File::getSpecialLocation (juce::File::currentApplicationFile);
    if (bundle.getFileNameWithoutExtension() == JUCE_PLUGIN_NAME)
        return bundle.getChildFile ("Contents/MacOS")
                     .getChildFile (JUCE_PLUGIN_NAME);
    return {};
   #else
    const juce::File exe =
        juce::File::getSpecialLocation (juce::File::currentApplicationFile);
    if (exe.getFileName().containsIgnoreCase (JUCE_PLUGIN_NAME))
        return exe;
    return {};
   #endif
}

juce::StringArray readBlacklist (const juce::File& f)
{
    juce::StringArray lines;
    if (f.existsAsFile())
        f.readLines (lines);
    return lines;
}

void writeBlacklist (const juce::File& f, const juce::StringArray& lines)
{
    f.getParentDirectory().createDirectory();
    f.replaceWithText (lines.joinIntoString ("\n"), /*asUnicode*/ false, false, "\n");
}

/** Try to launch the long-lived scan worker.  Returns nullptr on failure.
 *  Generous 30 s connect timeout — the standalone is a 60 MB universal
 *  binary, and macOS' codesign verification on first launch can take a
 *  noticeable fraction of the default 8 s. */
std::unique_ptr<ScanCoordinator> launchWorker (juce::File& outExecutable)
{
    outExecutable = findOwnExecutable();
    if (! outExecutable.existsAsFile())
    {
        juce::Logger::writeToLog ("PluginScanner: standalone exe not found ("
                                    + outExecutable.getFullPathName()
                                    + juce::String::fromUTF8 (") — using in-process fallback"));
        return nullptr;
    }

    auto coord = std::make_unique<ScanCoordinator>();
    constexpr int kConnectTimeoutMs = 30'000;
    if (! coord->launchWorkerProcess (outExecutable, kPluginScanWorkerId, kConnectTimeoutMs))
    {
        juce::Logger::writeToLog ("PluginScanner: launchWorkerProcess failed for "
                                    + outExecutable.getFullPathName()
                                    + juce::String::fromUTF8 (" — using in-process fallback"));
        return nullptr;
    }
    juce::Logger::writeToLog ("PluginScanner: out-of-process worker launched ("
                                + outExecutable.getFullPathName() + ")");
    return coord;
}

juce::OwnedArray<juce::PluginDescription> parseScanResults (const juce::String& xml)
{
    juce::OwnedArray<juce::PluginDescription> out;
    if (auto root = juce::XmlDocument::parse (xml))
        for (auto* elem : root->getChildIterator())
        {
            auto desc = std::make_unique<juce::PluginDescription>();
            if (desc->loadFromXml (*elem))
                out.add (desc.release());
        }
    return out;
}

void scanFormatInProcess (juce::KnownPluginList&    list,
                            juce::AudioPluginFormat&  fmt,
                            const juce::File&         pedalFile,
                            juce::Thread&             thread,
                            const std::function<void (float)>& progressCb,
                            float baseProgress, float progressSpan)
{
    juce::PluginDirectoryScanner scanner { list,
                                            fmt,
                                            fmt.getDefaultLocationsToSearch(),
                                            true,
                                            pedalFile,
                                            false };
    juce::String currentName;
    while (! thread.threadShouldExit() && scanner.scanNextFile (true, currentName))
    {
        const float overall = baseProgress + scanner.getProgress() * progressSpan;
        if (progressCb)
            progressCb (juce::jmin (overall, 1.0f));
    }
}

void postScannerAddTypes (std::shared_ptr<std::atomic<bool>>    guard,
                          juce::KnownPluginList*                listPtr,
                          std::vector<juce::PluginDescription>  descs)
{
    juce::MessageManager::callAsync (
        [g = std::move (guard), listPtr, items = std::move (descs)]
        {
            if (g == nullptr || ! g->load (std::memory_order_acquire))
                return;
            for (const auto& d : items)
                listPtr->addType (d);
        });
}

void postScannerAddToBlacklist (std::shared_ptr<std::atomic<bool>> guard,
                                juce::KnownPluginList*             listPtr,
                                juce::StringArray                  files)
{
    juce::MessageManager::callAsync (
        [g = std::move (guard), listPtr, items = std::move (files)]
        {
            if (g == nullptr || ! g->load (std::memory_order_acquire))
                return;
            for (const auto& f : items)
                listPtr->addToBlacklist (f);
        });
}

void postScannerProgress (std::shared_ptr<std::atomic<bool>> guard,
                          std::function<void (float)>        cb,
                          float                              progress)
{
    juce::MessageManager::callAsync (
        [g = std::move (guard), callback = std::move (cb), progress]
        {
            if (g == nullptr || ! g->load (std::memory_order_acquire))
                return;
            if (callback)
                callback (progress);
        });
}

void postScannerComplete (std::shared_ptr<std::atomic<bool>> guard,
                          juce::KnownPluginList*             listPtr,
                          std::function<void()>              cb,
                          bool                               saveCache)
{
    juce::MessageManager::callAsync (
        [g = std::move (guard), listPtr, callback = std::move (cb), saveCache]
        {
            if (g == nullptr || ! g->load (std::memory_order_acquire))
                return;
            if (saveCache)
                PluginScanner::saveCacheToDiskFrom (*listPtr);
            if (callback)
                callback();
        });
}

}  // namespace

PluginScanner::PluginScanner (juce::KnownPluginList&          list,
                              juce::AudioPluginFormatManager& formats)
    : juce::Thread ("VstDelayPluginScanner"),
      knownList (list),
      formatManager (formats)
{
}

PluginScanner::~PluginScanner()
{
    stopScan();
}

void PluginScanner::startScan()
{
    if (isThreadRunning())
        return;
    if (callbackGuard != nullptr)
        callbackGuard->store (false, std::memory_order_release);
    singleFileToScan    = juce::File();   // make sure run() takes the full-scan branch
    initialListSnapshot = knownList.createXml();
    activeProgressCb    = onProgress;
    activeCompleteCb    = onComplete;
    callbackGuard       = std::make_shared<std::atomic<bool>> (true);
    startThread (juce::Thread::Priority::background);
}

void PluginScanner::startSingleFileScan (const juce::File& pluginFile)
{
    if (isThreadRunning())
        return;
    if (callbackGuard != nullptr)
        callbackGuard->store (false, std::memory_order_release);
    singleFileToScan    = pluginFile;
    initialListSnapshot.reset();
    activeProgressCb    = onProgress;
    activeCompleteCb    = onComplete;
    callbackGuard       = std::make_shared<std::atomic<bool>> (true);
    startThread (juce::Thread::Priority::background);
}

void PluginScanner::stopScan()
{
    if (callbackGuard != nullptr)
        callbackGuard->store (false, std::memory_order_release);

    if (isThreadRunning())
    {
        signalThreadShouldExit();
        stopThread (3000);
    }
}

juce::File PluginScanner::getScanCacheFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("VSTDelayEstimator/scan_cache.xml");
}

juce::File PluginScanner::getDeadMansPedalFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("VSTDelayEstimator/scan_blacklist.txt");
}

void PluginScanner::loadCacheFromDisk()
{
    loadCacheFromDiskInto (knownList);
}

void PluginScanner::loadCacheFromDiskInto (juce::KnownPluginList& list)
{
    const auto cacheFile = getScanCacheFile();
    if (! cacheFile.existsAsFile())
        return;
    if (const auto xml = juce::XmlDocument::parse (cacheFile))
        list.recreateFromXml (*xml);
}

void PluginScanner::saveCacheToDisk() const
{
    saveCacheToDiskFrom (knownList);
}

void PluginScanner::saveCacheToDiskFrom (const juce::KnownPluginList& list)
{
    const auto cacheFile = getScanCacheFile();
    cacheFile.getParentDirectory().createDirectory();
    if (const auto xml = list.createXml())
        xml->writeTo (cacheFile);
}

void PluginScanner::run()
{
    const auto guard      = callbackGuard;
    const auto progressCb = activeProgressCb;
    const auto completeCb = activeCompleteCb;

    // ── Single-file mode ────────────────────────────────────────────────────
    // Set by `startSingleFileScan`; one file in, one or zero PluginDescriptions
    // out, no directory walk.  Goes through the same OOP worker so a crashing
    // plugin only kills the worker, not the host.
    if (singleFileToScan.exists())
    {
        const auto file = singleFileToScan;

        juce::String formatName;
        if (file.hasFileExtension (".vst3"))
            formatName = "VST3";
       #if JUCE_PLUGINHOST_AU
        else if (file.hasFileExtension (".component"))
            formatName = "AudioUnit";
       #endif

        if (formatName.isEmpty())
        {
            juce::Logger::writeToLog ("PluginScanner: unsupported plugin file type "
                                        + file.getFullPathName());
            postScannerComplete (guard, &knownList, completeCb, /*saveCache*/ false);
            return;
        }

        juce::File workerExe;
        auto coord = launchWorker (workerExe);
        if (coord != nullptr)
        {
            juce::String resultXml;
            if (coord->scanFile (formatName, file.getFullPathName(), resultXml))
            {
                auto descs = parseScanResults (resultXml);
                std::vector<juce::PluginDescription> batch;
                batch.reserve (static_cast<std::size_t> (descs.size()));
                for (auto* d : descs)
                    batch.push_back (*d);
                if (! batch.empty())
                    postScannerAddTypes (guard, &knownList, std::move (batch));
                juce::Logger::writeToLog ("PluginScanner: added "
                                            + juce::String (descs.size())
                                            + " types from " + file.getFullPathName());
            }
            else
            {
                postScannerAddToBlacklist (guard, &knownList,
                                           juce::StringArray { file.getFullPathName() });
                juce::Logger::writeToLog ("PluginScanner: worker died on "
                                            + file.getFullPathName() + juce::String::fromUTF8 (" — blacklisted"));
            }
        }
        else
        {
            juce::Logger::writeToLog ("PluginScanner: worker unavailable; cannot "
                                        "safely scan " + file.getFullPathName());
        }

        postScannerComplete (guard, &knownList, completeCb,
                             /*saveCache*/ coord != nullptr && ! threadShouldExit());
        return;
    }

    // ── Full-directory scan ─────────────────────────────────────────────────

    int numFormatsToScan = 0;
    for (int i = 0; i < formatManager.getNumFormats(); ++i)
    {
        const auto name = formatManager.getFormat (i)->getName();
        if (name == "VST3"
       #if JUCE_PLUGINHOST_AU
            || name == "AudioUnit"
       #endif
            )
            ++numFormatsToScan;
    }

    if (numFormatsToScan == 0)
    {
        postScannerComplete (guard, &knownList, completeCb, /*saveCache*/ false);
        return;
    }

    // Work against a thread-local copy of KnownPluginList so `knownList` is
    // only ever read and mutated on the message thread.
    juce::KnownPluginList localList;
    if (initialListSnapshot != nullptr)
        localList.recreateFromXml (*initialListSnapshot);

    const auto pedalFile = getDeadMansPedalFile();
    pedalFile.getParentDirectory().createDirectory();

    // Apply any existing dead-man's-pedal entries up-front so previous
    // crashers stay skipped.
    const auto existingBlacklist = readBlacklist (pedalFile);
    for (const auto& crashed : existingBlacklist)
        localList.addToBlacklist (crashed);
    if (! existingBlacklist.isEmpty())
        postScannerAddToBlacklist (guard, &knownList, existingBlacklist);

    juce::File workerExe;
    auto coord = launchWorker (workerExe);

    if (coord == nullptr)
    {
        // Fall back to in-process scanning (VST3-in-DAW case, or worker
        // launch failed).  A crashing plugin will take down the host once;
        // the deadMansPedalFile catches it and the next scan skips it.
        juce::Logger::writeToLog (juce::String::fromUTF8 (
                                    "PluginScanner: WARNING running in-process "
                                    "scan — a crashing plugin will take down the host"));
        int formatsScanned = 0;
        for (int fi = 0; fi < formatManager.getNumFormats() && ! threadShouldExit(); ++fi)
        {
            auto* fmt = formatManager.getFormat (fi);
            const auto name = fmt->getName();
            if (name != "VST3"
           #if JUCE_PLUGINHOST_AU
                && name != "AudioUnit"
           #endif
                )
                continue;

            scanFormatInProcess (localList, *fmt, pedalFile, *this,
                                  [guard, progressCb] (float p)
                                  {
                                      postScannerProgress (guard, progressCb, p);
                                  },
                                  static_cast<float> (formatsScanned) / static_cast<float> (numFormatsToScan),
                                  1.0f / static_cast<float> (numFormatsToScan));
            ++formatsScanned;
        }

        if (! threadShouldExit())
        {
            const auto types = localList.getTypes();
            std::vector<juce::PluginDescription> discovered;
            discovered.reserve (static_cast<std::size_t> (types.size()));
            for (const auto& t : types)
                discovered.push_back (t);
            if (! discovered.empty())
                postScannerAddTypes (guard, &knownList, std::move (discovered));

            const auto blacklisted = localList.getBlacklistedFiles();
            if (! blacklisted.isEmpty())
                postScannerAddToBlacklist (guard, &knownList, blacklisted);
        }
    }
    else
    {
        int formatsScanned = 0;

        for (int fi = 0; fi < formatManager.getNumFormats() && ! threadShouldExit(); ++fi)
        {
            auto* fmt = formatManager.getFormat (fi);
            const auto name = fmt->getName();
            if (name != "VST3"
           #if JUCE_PLUGINHOST_AU
                && name != "AudioUnit"
           #endif
                )
                continue;

            const auto files = fmt->searchPathsForPlugins (
                fmt->getDefaultLocationsToSearch(), /*recursive*/ true);
            const auto totalFiles = juce::jmax (1, files.size());
            int   doneInFormat    = 0;

            for (const auto& fileOrId : files)
            {
                if (threadShouldExit())
                    break;

                if (localList.getBlacklistedFiles().contains (fileOrId)
                    || localList.isListingUpToDate (fileOrId, *fmt))
                {
                    ++doneInFormat;
                    continue;
                }

                // Mark in-flight so a worker crash mid-scan is recorded.
                {
                    auto bl = readBlacklist (pedalFile);
                    bl.removeString (fileOrId);
                    bl.add (fileOrId);
                    writeBlacklist (pedalFile, bl);
                }

                juce::Logger::writeToLog ("PluginScanner: worker scanning " + fileOrId);

                juce::String resultXml;
                if (coord->scanFile (name, fileOrId, resultXml))
                {
                    auto descs = parseScanResults (resultXml);
                    std::vector<juce::PluginDescription> batch;
                    batch.reserve (static_cast<std::size_t> (descs.size()));
                    for (auto* d : descs)
                    {
                        localList.addType (*d);
                        batch.push_back (*d);
                    }
                    if (! batch.empty())
                        postScannerAddTypes (guard, &knownList, std::move (batch));

                    auto bl = readBlacklist (pedalFile);
                    bl.removeString (fileOrId);
                    writeBlacklist (pedalFile, bl);
                }
                else
                {
                    localList.addToBlacklist (fileOrId);
                    postScannerAddToBlacklist (guard, &knownList, juce::StringArray { fileOrId });
                    juce::Logger::writeToLog ("PluginScanner: worker died on "
                                                + fileOrId + juce::String::fromUTF8 (" — blacklisted"));

                    coord = std::make_unique<ScanCoordinator>();
                    if (! coord->launchWorkerProcess (workerExe, kPluginScanWorkerId, 30'000))
                    {
                        juce::Logger::writeToLog (
                            "PluginScanner: could not relaunch worker; aborting scan");
                        coord.reset();
                        break;
                    }
                }

                ++doneInFormat;
                const float overall = (static_cast<float> (formatsScanned)
                                          + static_cast<float> (doneInFormat) / static_cast<float> (totalFiles))
                                        / static_cast<float> (numFormatsToScan);
                postScannerProgress (guard, progressCb, juce::jmin (overall, 1.0f));
            }

            if (coord == nullptr)
                break;

            ++formatsScanned;
        }
    }

    postScannerComplete (guard, &knownList, completeCb, /*saveCache*/ ! threadShouldExit());
}

}  // namespace vstdelayest::hosting
