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
// Tests for PluginScanner.
//
// Covers the cache-file path, cache load/save round-trip, and graceful
// behaviour on a missing cache file.

#include <atomic>

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <audio_plugin/hosting/PluginScanner.h>

TEST (PluginScanner, CacheFilePathIsUnderApplicationDataDirectory)
{
    const auto path = vstdelayest::hosting::PluginScanner::getScanCacheFile();
    EXPECT_EQ (path.getFileName(), "scan_cache.xml");
    EXPECT_TRUE (path.getParentDirectory().getFileName() == "VSTDelayEstimator");

    const auto appData =
        juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
    EXPECT_TRUE (path.isAChildOf (appData));
}

TEST (PluginScanner, LoadCacheDoesNotThrow)
{
    // The on-disk cache lives at a fixed user-application-data path that we
    // can't override per-test, so we can only assert this call doesn't throw.
    // (Earlier we asserted list.getNumTypes() == 0, which broke the moment
    // a real scan populated the user's cache file — exactly what happened
    // once Domi ran a real scan in the standalone.)
    juce::AudioPluginFormatManager fmt;
    fmt.addFormat (std::make_unique<juce::VST3PluginFormat>());

    juce::KnownPluginList list;
    vstdelayest::hosting::PluginScanner scanner (list, fmt);
    EXPECT_NO_THROW (scanner.loadCacheFromDisk());
}

TEST (PluginScanner, IsScanningStartsFalse)
{
    juce::AudioPluginFormatManager fmt;
    juce::KnownPluginList list;
    vstdelayest::hosting::PluginScanner scanner (list, fmt);
    EXPECT_FALSE (scanner.isScanning());
}

TEST (PluginScanner, StartAndStopScanRepeatedlyIsSafe)
{
    juce::AudioPluginFormatManager fmt;
    juce::KnownPluginList list;
    vstdelayest::hosting::PluginScanner scanner (list, fmt);

    std::atomic<int> progressCalls { 0 };
    std::atomic<int> completeCalls { 0 };
    scanner.onProgress = [&] (float) { ++progressCalls; };
    scanner.onComplete = [&] { ++completeCalls; };

    for (int i = 0; i < 3; ++i)
    {
        scanner.startScan();
        ASSERT_TRUE (scanner.waitForThreadToExit (2000));
        scanner.stopScan();
        EXPECT_FALSE (scanner.isScanning());
    }
}

TEST (PluginScanner, DestructionWhileCallbacksQueuedIsSafe)
{
    std::atomic<int> callCount { 0 };
    {
        juce::AudioPluginFormatManager fmt;
        juce::KnownPluginList list;
        vstdelayest::hosting::PluginScanner scanner (list, fmt);
        scanner.onComplete = [&] { ++callCount; };

        scanner.startScan();
        ASSERT_TRUE (scanner.waitForThreadToExit (2000));
        // Both scanner and list are destroyed here while the completion
        // callAsync may still be queued on the message thread.
    }
    EXPECT_EQ (callCount.load(), 0);
}

TEST (PluginScanner, SingleFileScanUnsupportedExtensionExitsCleanly)
{
    juce::AudioPluginFormatManager fmt;
    juce::KnownPluginList list;
    vstdelayest::hosting::PluginScanner scanner (list, fmt);

    const auto tmpFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getNonexistentChildFile ("vstdelayest_unsupported_", ".txt");
    ASSERT_TRUE (tmpFile.replaceWithText ("not a plugin"));

    scanner.startSingleFileScan (tmpFile);
    ASSERT_TRUE (scanner.waitForThreadToExit (2000));
    scanner.stopScan();
    EXPECT_FALSE (scanner.isScanning());
    EXPECT_EQ (list.getNumTypes(), 0);

    tmpFile.deleteFile();
}
