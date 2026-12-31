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
#include "KontaktNkiLoader.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>

namespace vstdelayest::hosting
{

namespace
{

constexpr int kInitialDropDelayMs = 600;
constexpr int kRetryDropDelayMs   = 300;
constexpr int kMaxDropAttempts    = 35;

constexpr int kDropPollStepMs        = 50;
constexpr int kSettlePollStepMs      = 250;
constexpr int kStableAfterChangeMs   = 1500;
constexpr int kFallbackUnchangedMs   = 2500;

struct ScopedBoolGuard
{
    bool& flag;
    explicit ScopedBoolGuard (bool& f) noexcept : flag (f) { flag = true; }
    ~ScopedBoolGuard() { flag = false; }
};

std::uint64_t fnv1a64 (const void* data, std::size_t size) noexcept
{
    std::uint64_t hash = 14695981039346656037ull;
    const auto* bytes = static_cast<const std::uint8_t*> (data);
    for (std::size_t i = 0; i < size; ++i)
    {
        hash ^= static_cast<std::uint64_t> (bytes[i]);
        hash *= 1099511628211ull;
    }
    return hash;
}

struct StateFingerprint
{
    std::size_t   size { 0 };
    std::uint64_t hash { 0 };

    bool operator== (const StateFingerprint&) const noexcept = default;
};

StateFingerprint captureStateFingerprint (juce::AudioPluginInstance& plugin)
{
    juce::MemoryBlock state;
    try
    {
        plugin.getStateInformation (state);
    }
    catch (...)
    {
        return {};
    }
    return { state.getSize(), fnv1a64 (state.getData(), state.getSize()) };
}

class TemporaryPluginEditorWindow final : public juce::DocumentWindow
{
public:
    TemporaryPluginEditorWindow (const juce::String&         title,
                                 juce::AudioProcessorEditor* editorOwned)
        : juce::DocumentWindow (title,
                                juce::Colours::black,
                                juce::DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar (true);
        setResizable (editorOwned->isResizable(), false);
        setContentOwned (editorOwned, /*resizeToFit=*/true);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    ~TemporaryPluginEditorWindow() override
    {
        clearContentComponent();
    }

    void closeButtonPressed() override
    {
        setVisible (false);
    }
};

}  // namespace

KontaktNkiLoader::~KontaktNkiLoader()
{
    cancel();
}

void KontaktNkiLoader::startLoading (juce::Component*   editorComponent,
                                     const juce::File&  nkiFile,
                                     CompletionCallback onComplete)
{
    cancel();

    if (! nkiFile.existsAsFile())
    {
        if (onComplete)
            onComplete (false, "Kontakt patch file does not exist: "
                                   + nkiFile.getFullPathName().toStdString());
        return;
    }

    if (editorComponent == nullptr)
    {
        if (onComplete)
            onComplete (false, "Plugin editor component is null.");
        return;
    }

    if (! isSyntheticDropSupported())
    {
        if (onComplete)
            onComplete (false, "Kontakt NKI drag-and-drop is only supported on macOS and Windows.");
        return;
    }

    targetEditor       = editorComponent;
    targetFile         = nkiFile;
    completionCallback = std::move (onComplete);
    attemptsRemaining  = kMaxDropAttempts;
    loading            = true;

    startTimer (kInitialDropDelayMs);
}

void KontaktNkiLoader::cancel()
{
    stopTimer();
    loading            = false;
    attemptsRemaining  = 0;
    targetEditor       = nullptr;
    targetFile         = juce::File();
    completionCallback = {};
}

void KontaktNkiLoader::finish (bool success, const std::string& message)
{
    stopTimer();
    loading           = false;
    attemptsRemaining = 0;
    targetEditor      = nullptr;
    targetFile        = juce::File();

    auto cb = std::move (completionCallback);
    completionCallback = {};
    if (cb)
        cb (success, message);
}

void KontaktNkiLoader::timerCallback()
{
    if (isDropping)
        return;

    // CRITICAL: Stop the timer BEFORE dispatching the synthetic drop because
    // large Kontakt libraries open a modal Progress dialog that pumps a nested
    // macOS run loop inside performDragOperation:.
    stopTimer();

    if (! loading)
        return;

    if (targetEditor == nullptr)
    {
        finish (false, "Plugin editor was closed before NKI could be dropped.");
        return;
    }

    bool dropped = false;
    {
        const ScopedBoolGuard guard (isDropping);
        dropped = trySyntheticDrop (targetEditor.getComponent(), targetFile);
    }

    // cancel() may have been called during a nested run loop inside performDragOperation:.
    if (! loading)
        return;

    if (dropped)
    {
        finish (true, "Dropped " + targetFile.getFileName().toStdString());
        return;
    }

    --attemptsRemaining;
    if (attemptsRemaining <= 0)
    {
        finish (false, "Timed out waiting for Kontakt editor to accept NKI drop.");
        return;
    }

    startTimer (kRetryDropDelayMs);
}

bool loadKontaktNkiIntoPlugin (juce::AudioPluginInstance& plugin,
                               const juce::File&          nkiFile,
                               int                        settleTimeoutMs,
                               std::string&               errorOut,
                               int                        dropTimeoutMs,
                               const juce::File&          snapshotFile,
                               bool                       pumpAudioBlocks)
{
    errorOut.clear();

    static bool loadInProgress = false;
    if (loadInProgress)
    {
        errorOut = "Another Kontakt NKI drop is already in progress.";
        return false;
    }
    ScopedBoolGuard loadGuard (loadInProgress);

    if (! nkiFile.existsAsFile())
    {
        errorOut = "Kontakt patch file does not exist: " + nkiFile.getFullPathName().toStdString();
        return false;
    }

    if (snapshotFile != juce::File{} && ! snapshotFile.existsAsFile())
    {
        errorOut = "Kontakt snapshot file does not exist: " + snapshotFile.getFullPathName().toStdString();
        return false;
    }

    if (! KontaktNkiLoader::isSyntheticDropSupported())
    {
        errorOut = "Kontakt NKI drag-and-drop is only supported on macOS and Windows.";
        return false;
    }

    auto* messageManager = juce::MessageManager::getInstanceWithoutCreating();
    if (messageManager == nullptr)
    {
        errorOut = "JUCE MessageManager is not initialized; cannot run Kontakt NKI drag-and-drop.";
        return false;
    }

    juce::Component* editorComponent = plugin.getActiveEditor();
    std::unique_ptr<TemporaryPluginEditorWindow> tempWindow;
    if (editorComponent == nullptr)
    {
        auto* rawEditor = plugin.createEditorAndMakeActive();
        if (rawEditor == nullptr)
        {
            errorOut = "Plugin did not provide an editor for Kontakt NKI drag-and-drop.";
            return false;
        }

        // RAII window owns rawEditor and guarantees clean teardown on every exit path.
        tempWindow = std::make_unique<TemporaryPluginEditorWindow> (
            plugin.getName() + juce::String::fromUTF8 (" — Loading ") + nkiFile.getFileName(),
            rawEditor);
        editorComponent = tempWindow->getContentComponent();
    }

    const int effectiveDropTimeoutMs = std::max (500, dropTimeoutMs);
    const int effectiveSettleMs      = std::max (kFallbackUnchangedMs, settleTimeoutMs);

    auto dropAndSettle = [&] (const juce::File& file, const char* kindLabel, bool& stateChangedOut) -> bool
    {
        stateChangedOut = false;
        const auto beforeFingerprint = captureStateFingerprint (plugin);

        KontaktNkiLoader loader;
        bool             dropDone = false;
        bool             dropOk   = false;
        std::string      dropMsg;

        loader.startLoading (editorComponent,
                             file,
                             [&] (bool ok, const std::string& msg)
                             {
                                 dropDone = true;
                                 dropOk   = ok;
                                 dropMsg  = msg;
                             });

        const auto dropDeadline = std::chrono::steady_clock::now()
                                  + std::chrono::milliseconds (effectiveDropTimeoutMs);

        while (! dropDone && std::chrono::steady_clock::now() < dropDeadline)
            KontaktNkiLoader::pumpDispatchLoopUntil (kDropPollStepMs);

        if (! dropDone)
        {
            loader.cancel();
            errorOut = "Timed out after " + std::to_string (effectiveDropTimeoutMs)
                       + " ms waiting for Kontakt " + kindLabel + " drop.";
            return false;
        }

        if (! dropOk)
        {
            errorOut = dropMsg.empty()
                           ? (std::string ("Kontakt ") + kindLabel + " synthetic drop failed.")
                           : dropMsg;
            return false;
        }

        constexpr std::size_t kSignificantSizeDeltaBytes = 256;

        const auto settleStart    = std::chrono::steady_clock::now();
        const auto settleDeadline = settleStart + std::chrono::milliseconds (effectiveSettleMs);

        std::size_t lastSignificantSize = beforeFingerprint.size;
        bool        sizeChanged         = false;
        bool        hashChanged         = false;
        auto        lastSizeChangeTime  = settleStart;
        auto        firstHashChangeTime = settleStart;

        auto sizeDelta = [] (std::size_t a, std::size_t b) noexcept -> std::size_t
        {
            return a > b ? (a - b) : (b - a);
        };

        while (std::chrono::steady_clock::now() < settleDeadline)
        {
            KontaktNkiLoader::pumpDispatchLoopUntil (kSettlePollStepMs);

            const auto now = std::chrono::steady_clock::now();
            const auto cur = captureStateFingerprint (plugin);

            if (cur != beforeFingerprint)
                stateChangedOut = true;

            // Ignore tiny compressed-size jitter caused by live audio / KSP
            // counters mutating inside Kontakt's state blob; only treat
            // structural changes (> 256 B) as still loading.
            if (sizeDelta (cur.size, lastSignificantSize) > kSignificantSizeDeltaBytes)
            {
                lastSignificantSize = cur.size;
                lastSizeChangeTime  = now;
                if (sizeDelta (cur.size, beforeFingerprint.size) > kSignificantSizeDeltaBytes)
                    sizeChanged = true;
            }

            if (! hashChanged && cur.hash != beforeFingerprint.hash)
            {
                hashChanged         = true;
                firstHashChangeTime = now;
            }

            if (sizeChanged)
            {
                const auto stableMs = std::chrono::duration_cast<std::chrono::milliseconds> (
                                          now - lastSizeChangeTime).count();
                if (stableMs >= kStableAfterChangeMs)
                    break;
            }
            else if (hashChanged)
            {
                const auto sinceHashMs = std::chrono::duration_cast<std::chrono::milliseconds> (
                                             now - firstHashChangeTime).count();
                if (sinceHashMs >= kFallbackUnchangedMs)
                    break;
            }
            else
            {
                const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds> (
                                           now - settleStart).count();
                if (elapsedMs >= kFallbackUnchangedMs)
                    break;
            }
        }
        return true;
    };

    // Pump silent audio blocks interleaved with UI message-loop ticks so
    // Kontakt KSP scripts (`on init` / `on persistence_changed` with `wait()`,
    // e.g. CineBrass PRO) finish initializing while the editor is live.
    // Only enabled in headless CLI mode where no live audio thread is running.
    auto pumpAudioAndUi = [&] ()
    {
        if (! pumpAudioBlocks)
            return;

        constexpr double kPumpSr        = 48000.0;
        constexpr int    kPumpBlockSize = 512;
        constexpr int    kPumpBlocks    = 140;  // ~1.5 s of audio time

        if (plugin.getSampleRate() <= 0.0 || plugin.getBlockSize() <= 0)
            plugin.prepareToPlay (kPumpSr, kPumpBlockSize);

        const int bs = std::max (64, plugin.getBlockSize() > 0 ? plugin.getBlockSize() : kPumpBlockSize);
        const int ch = std::max ({ 2, plugin.getTotalNumInputChannels(), plugin.getTotalNumOutputChannels() });
        juce::AudioBuffer<float> silent (ch, bs);
        juce::MidiBuffer         emptyMidi;

        for (int b = 0; b < kPumpBlocks; ++b)
        {
            silent.clear();
            emptyMidi.clear();
            plugin.processBlock (silent, emptyMidi);
            if ((b % 5) == 4)
                KontaktNkiLoader::pumpDispatchLoopUntil (10);
        }
    };

    bool nkiChanged = false;
    if (! dropAndSettle (nkiFile, "NKI", nkiChanged))
        return false;
    pumpAudioAndUi();

    if (snapshotFile != juce::File{})
    {
        bool snapChanged = false;
        if (! dropAndSettle (snapshotFile, "snapshot", snapChanged))
            return false;
        if (! snapChanged)
        {
            errorOut = "Kontakt did not change plugin state after dropping snapshot '"
                       + snapshotFile.getFileName().toStdString()
                       + "' (snapshot drop may not be supported for this patch).";
            return false;
        }
        pumpAudioAndUi();
    }

    return true;
}

}  // namespace vstdelayest::hosting
