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

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

namespace vstdelayest::hosting
{

/** Command-line ID shared by parent (coordinator) and child (worker).
 *  Must be a short alphanumeric string, no spaces.  Bumping the suffix on
 *  protocol changes lets old workers refuse to talk to new coordinators. */
inline constexpr const char* kPluginScanWorkerId = "vstdelayest_pluginscan_v1";

/** Long-lived worker process that loads plugins one at a time on the parent
 *  scanner's behalf, isolated so a crashing plugin DLL initialiser only kills
 *  the worker (the parent restarts it).
 *
 *  Protocol (length-prefixed UTF-8 strings via juce::MemoryOutputStream):
 *    Coordinator → Worker:  "scan", <formatName>, <fileOrIdentifier>
 *    Worker → Coordinator on success: "ok",  <PluginScanResults XML>
 *    Worker → Coordinator on failure: "err", <message>
 *
 *  The Worker's `handleMessageFromCoordinator` runs synchronously: the load
 *  call may take many seconds for big sample libraries, but JUCE's ping
 *  thread runs on its own thread so the connection stays alive. */
class PluginScanWorker final : public juce::ChildProcessWorker
{
public:
    PluginScanWorker();
    ~PluginScanWorker() override;

    void handleMessageFromCoordinator (const juce::MemoryBlock&) override;
    void handleConnectionLost() override;

private:
    juce::AudioPluginFormatManager formats;
};

}  // namespace vstdelayest::hosting
