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
#include "PluginScanWorker.h"

#include <cstdlib>   // std::_Exit

namespace vstdelayest::hosting
{

PluginScanWorker::PluginScanWorker()
{
    formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
   #if JUCE_PLUGINHOST_AU
    formats.addFormat (std::make_unique<juce::AudioUnitPluginFormat>());
   #endif
}

PluginScanWorker::~PluginScanWorker() = default;

void PluginScanWorker::handleMessageFromCoordinator (const juce::MemoryBlock& mb)
{
    juce::MemoryInputStream in (mb, /*keepInternalCopy*/ false);
    const auto kind = in.readString();

    if (kind != "scan")
        return;   // Unknown command — coordinator will time out and treat as failure.

    const auto formatName  = in.readString();
    const auto fileOrId    = in.readString();

    juce::AudioPluginFormat* fmt = nullptr;
    for (int i = 0; i < formats.getNumFormats(); ++i)
    {
        if (formats.getFormat (i)->getName() == formatName)
        {
            fmt = formats.getFormat (i);
            break;
        }
    }

    juce::MemoryOutputStream out;

    if (fmt == nullptr)
    {
        out.writeString ("err");
        out.writeString ("unknown format: " + formatName);
        sendMessageToCoordinator (out.getMemoryBlock());
        return;
    }

    // The actual plugin load runs on the *message thread*, not on this IPC
    // pipe thread.  Several commercial sample libraries (Kontakt 8,
    // Pianoteq 9, etc.) do Cocoa work during their VST3 factory-init that
    // blocks unless it's running on the main thread — calling
    // findAllTypesForFile from the pipe thread silently hangs them long
    // enough that the coordinator times out and blacklists them.
    //
    // callFunctionOnMessageThread is synchronous: the IPC thread blocks
    // until the message thread has run the lambda and returned.  Plugin
    // crashes still kill the process; the coordinator notices via the
    // dropped connection and relaunches us as before.
    struct ScanContext
    {
        juce::AudioPluginFormat* fmt;
        juce::String             fileOrId;
        juce::String             resultXml;
    } ctx { fmt, fileOrId, {} };

    juce::MessageManager::getInstance()->callFunctionOnMessageThread (
        [] (void* user) -> void*
        {
            auto* c = static_cast<ScanContext*> (user);
            juce::OwnedArray<juce::PluginDescription> types;
            c->fmt->findAllTypesForFile (types, c->fileOrId);

            juce::XmlElement root ("PluginScanResults");
            for (auto* d : types)
                root.addChildElement (d->createXml().release());
            c->resultXml = root.toString();
            return nullptr;
        },
        &ctx);

    out.writeString ("ok");
    out.writeString (ctx.resultXml);
    sendMessageToCoordinator (out.getMemoryBlock());
}

void PluginScanWorker::handleConnectionLost()
{
    // Coordinator is gone — exit IMMEDIATELY without going through the
    // message thread.  juce::JUCEApplicationBase::quit() posts a quit
    // message that needs the message thread to drain it; if our IPC
    // handler thread is currently blocked inside a slow plugin's
    // findAllTypesForFile, the message never gets processed and this
    // worker turns into a leaked process visible in `ps`.  std::_Exit
    // is signal-safe, runs from any thread, and skips static-destructor
    // / atexit cleanup so it terminates us regardless of which thread is
    // busy doing what.
    std::_Exit (0);
}

}  // namespace vstdelayest::hosting
