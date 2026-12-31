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

#include <functional>
#include <string>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace vstdelayest::hosting
{

/** Timer-driven synthetic drag-and-drop loader for Native Instruments Kontakt
 *  `.nki` / `.nkm` patches.
 *
 *  On macOS, constructs a synthetic `NSDraggingInfo` backed by a private
 *  `NSPasteboard` and dispatches `draggingEntered:` / `prepareForDragOperation:`
 *  / `performDragOperation:` / `concludeDragOperation:` directly to the deepest
 *  accepting plugin `NSView` inside the hosted editor.
 *
 *  The timer retries periodically while Kontakt finishes initializing its UI
 *  and stops *before* invoking `trySyntheticDrop` to prevent re-entrancy when
 *  Kontakt pumps a modal progress run loop during sample loading. */
class KontaktNkiLoader final : private juce::Timer
{
public:
    using CompletionCallback = std::function<void (bool success, const std::string& message)>;

    KontaktNkiLoader() = default;
    ~KontaktNkiLoader() override;

    KontaktNkiLoader (const KontaktNkiLoader&)            = delete;
    KontaktNkiLoader& operator= (const KontaktNkiLoader&) = delete;

    /** Begin attempting to drop @a nkiFile onto @a editorComponent.
     *  Calls @a onComplete once the drop succeeds, times out, or fails
     *  validation.  Safe to call repeatedly (cancels any prior load first). */
    void startLoading (juce::Component*   editorComponent,
                       const juce::File&  nkiFile,
                       CompletionCallback onComplete = {});

    /** Cancel any in-flight drop attempt without invoking the callback.
     *  Safe to call multiple times or when idle. */
    void cancel();

    [[nodiscard]] bool isLoading() const noexcept { return loading; }

    /** Returns true on platforms where synthetic drag-and-drop is implemented
     *  (macOS). */
    [[nodiscard]] static bool isSyntheticDropSupported() noexcept;

    /** Single immediate synthetic drag-and-drop attempt onto @a editorComponent.
     *  Must be called on the JUCE message thread. */
    [[nodiscard]] static bool trySyntheticDrop (juce::Component*  editorComponent,
                                                const juce::File& nkiFile);

    /** Pump the platform UI/message run loop for up to @a millisecondsToRunFor ms
     *  so timers, window creation, and plugin async callbacks execute on the
     *  message thread without requiring `JUCE_MODAL_LOOPS_PERMITTED`. */
    static void pumpDispatchLoopUntil (int millisecondsToRunFor);

    /** Non-blocking: dispatch only the message-thread work that is already
     *  pending (JUCE messages, main-queue blocks, expired timers), returning
     *  as soon as the run loop has nothing left to do (capped at
     *  @a maxSources handled sources).  Cheap enough to call per render block. */
    static void drainPendingMessages (int maxSources = 64);

private:
    void timerCallback() override;
    void finish (bool success, const std::string& message);

    juce::Component::SafePointer<juce::Component> targetEditor;
    juce::File                                    targetFile;
    CompletionCallback                            completionCallback;
    int                                           attemptsRemaining { 0 };
    bool                                          isDropping        { false };
    bool                                          loading           { false };
};

/** Synchronously open a temporary visible editor window for @a plugin,
 *  synthetically drop @a nkiFile into it via `KontaktNkiLoader`, wait for
 *  Kontakt's plugin state to change and stabilize (bounded by
 *  @a settleTimeoutMs), and cleanly tear down the temporary window/editor.
 *
 *  Must be called on the JUCE message thread (with `ScopedJuceInitialiser_GUI`
 *  active).
 *  @returns true on success; on failure, writes a diagnostic into @a errorOut. */
[[nodiscard]] bool loadKontaktNkiIntoPlugin (juce::AudioPluginInstance& plugin,
                                             const juce::File&          nkiFile,
                                             int                        settleTimeoutMs,
                                             std::string&               errorOut,
                                             int                        dropTimeoutMs   = 15000,
                                             const juce::File&          snapshotFile    = {},
                                             bool                       pumpAudioBlocks = false);

}  // namespace vstdelayest::hosting
