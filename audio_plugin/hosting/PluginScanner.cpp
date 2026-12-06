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
                                    + ") — using in-process fallback");
        return nullptr;
    }

    auto coord = std::make_unique<ScanCoordinator>();
    constexpr int kConnectTimeoutMs = 30'000;
    if (! coord->launchWorkerProcess (outExecutable, kPluginScanWorkerId, kConnectTimeoutMs))
    {
        juce::Logger::writeToLog ("PluginScanner: launchWorkerProcess failed for "
                                    + outExecutable.getFullPathName()
                                    + " — using in-process fallback");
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
    singleFileToScan = juce::File();   // make sure run() takes the full-scan branch
    startThread (juce::Thread::Priority::background);
}

void PluginScanner::startSingleFileScan (const juce::File& pluginFile)
{
    if (isThreadRunning())
        return;
    singleFileToScan = pluginFile;
    startThread (juce::Thread::Priority::background);
}

void PluginScanner::stopScan()
{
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
    const auto cacheFile = getScanCacheFile();
    cacheFile.getParentDirectory().createDirectory();
    if (const auto xml = knownList.createXml())
        xml->writeTo (cacheFile);
}

void PluginScanner::run()
{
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
            juce::MessageManager::callAsync ([cb = onComplete] { if (cb) cb(); });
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
                for (auto* d : descs)
                    knownList.addType (*d);
                juce::Logger::writeToLog ("PluginScanner: added "
                                            + juce::String (descs.size())
                                            + " types from " + file.getFullPathName());
            }
            else
            {
                knownList.addToBlacklist (file.getFullPathName());
                juce::Logger::writeToLog ("PluginScanner: worker died on "
                                            + file.getFullPathName() + " — blacklisted");
            }
            saveCacheToDisk();
        }
        else
        {
            juce::Logger::writeToLog ("PluginScanner: worker unavailable; cannot "
                                        "safely scan " + file.getFullPathName());
        }

        juce::MessageManager::callAsync ([cb = onComplete] { if (cb) cb(); });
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
        juce::MessageManager::callAsync ([cb = onComplete] { if (cb) cb(); });
        return;
    }

    const auto pedalFile = getDeadMansPedalFile();
    pedalFile.getParentDirectory().createDirectory();

    // Apply any existing dead-man's-pedal entries up-front so previous
    // crashers stay skipped.
    for (const auto& crashed : readBlacklist (pedalFile))
        knownList.addToBlacklist (crashed);

    juce::File workerExe;
    auto coord = launchWorker (workerExe);

    if (coord == nullptr)
    {
        // Fall back to in-process scanning (VST3-in-DAW case, or worker
        // launch failed).  A crashing plugin will take down the host once;
        // the deadMansPedalFile catches it and the next scan skips it.
        juce::Logger::writeToLog ("PluginScanner: WARNING running in-process "
                                    "scan — a crashing plugin will take down the host");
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

            scanFormatInProcess (knownList, *fmt, pedalFile, *this,
                                  [cb = onProgress] (float p)
                                  {
                                      juce::MessageManager::callAsync ([p, cb] { if (cb) cb (p); });
                                  },
                                  static_cast<float> (formatsScanned) / static_cast<float> (numFormatsToScan),
                                  1.0f / static_cast<float> (numFormatsToScan));
            ++formatsScanned;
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

                if (knownList.getBlacklistedFiles().contains (fileOrId)
                    || knownList.isListingUpToDate (fileOrId, *fmt))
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
                    for (auto* d : descs)
                        knownList.addType (*d);

                    auto bl = readBlacklist (pedalFile);
                    bl.removeString (fileOrId);
                    writeBlacklist (pedalFile, bl);
                }
                else
                {
                    knownList.addToBlacklist (fileOrId);
                    juce::Logger::writeToLog ("PluginScanner: worker died on "
                                                + fileOrId + " — blacklisted");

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
                juce::MessageManager::callAsync (
                    [p = juce::jmin (overall, 1.0f), cb = onProgress]
                    { if (cb) cb (p); });
            }

            if (coord == nullptr)
                break;

            ++formatsScanned;
        }
    }

    if (! threadShouldExit())
        saveCacheToDisk();

    juce::MessageManager::callAsync ([cb = onComplete] { if (cb) cb(); });
}

}  // namespace vstdelayest::hosting
