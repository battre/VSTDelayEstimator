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
#include "VstPresetLoader.h"

#include <cstring>
#include <exception>
#include <limits>
#include <string_view>

namespace vstdelayest::hosting
{

namespace
{

constexpr std::size_t kHeaderSize      = 48;
constexpr std::size_t kClassIdSize     = 32;
constexpr std::size_t kChunkEntrySize  = 20;
constexpr int32_t     kMaxChunkEntries = 1024;

std::int32_t readInt32LE (const std::uint8_t* p) noexcept
{
    const std::uint32_t u = static_cast<std::uint32_t> (p[0])
                          | (static_cast<std::uint32_t> (p[1]) << 8)
                          | (static_cast<std::uint32_t> (p[2]) << 16)
                          | (static_cast<std::uint32_t> (p[3]) << 24);
    return static_cast<std::int32_t> (u);
}

std::int64_t readInt64LE (const std::uint8_t* p) noexcept
{
    const std::uint64_t u = static_cast<std::uint64_t> (p[0])
                          | (static_cast<std::uint64_t> (p[1]) << 8)
                          | (static_cast<std::uint64_t> (p[2]) << 16)
                          | (static_cast<std::uint64_t> (p[3]) << 24)
                          | (static_cast<std::uint64_t> (p[4]) << 32)
                          | (static_cast<std::uint64_t> (p[5]) << 40)
                          | (static_cast<std::uint64_t> (p[6]) << 48)
                          | (static_cast<std::uint64_t> (p[7]) << 56);
    return static_cast<std::int64_t> (u);
}

}  // namespace

bool parseVstPresetBytes (const void*    data,
                          std::size_t    size,
                          VstPresetData& out,
                          std::string&   errorOut)
{
    errorOut.clear();
    out = {};

    if (data == nullptr || size < kHeaderSize)
    {
        errorOut = "VST3 preset is truncated (fewer than 48 header bytes).";
        return false;
    }

    const auto* bytes = static_cast<const std::uint8_t*> (data);

    if (std::memcmp (bytes, "VST3", 4) != 0)
    {
        errorOut = "Invalid VST3 preset magic (expected 'VST3').";
        return false;
    }

    const std::int32_t version = readInt32LE (bytes + 4);
    if (version < 1)
    {
        errorOut = "Invalid VST3 preset version: " + std::to_string (version) + ".";
        return false;
    }

    // Class ID: 32 ASCII hex bytes (trim at any embedded NUL).
    const char* classIdPtr = reinterpret_cast<const char*> (bytes + 8);
    std::size_t classIdLen = 0;
    while (classIdLen < kClassIdSize && classIdPtr[classIdLen] != '\0')
        ++classIdLen;

    const std::int64_t chunkListOffset = readInt64LE (bytes + 40);
    if (chunkListOffset < static_cast<std::int64_t> (kHeaderSize))
    {
        errorOut = "Invalid VST3 preset chunk list offset ("
                   + std::to_string (chunkListOffset) + ").";
        return false;
    }

    const auto listOff = static_cast<std::uint64_t> (chunkListOffset);
    const auto totalSize = static_cast<std::uint64_t> (size);
    if (listOff > totalSize || (totalSize - listOff) < 8u)
    {
        errorOut = "VST3 preset chunk list offset is out of bounds.";
        return false;
    }

    const std::uint8_t* listPtr = bytes + static_cast<std::size_t> (listOff);
    if (std::memcmp (listPtr, "List", 4) != 0)
    {
        errorOut = "Invalid VST3 preset chunk list magic (expected 'List').";
        return false;
    }

    const std::int32_t entryCount = readInt32LE (listPtr + 4);
    if (entryCount < 0 || entryCount > kMaxChunkEntries)
    {
        errorOut = "Invalid VST3 preset chunk entry count: "
                   + std::to_string (entryCount) + ".";
        return false;
    }

    const std::uint64_t entriesOff   = listOff + 8u;
    const std::uint64_t entriesBytes = static_cast<std::uint64_t> (entryCount) * kChunkEntrySize;
    if (entriesBytes > (totalSize - entriesOff))
    {
        errorOut = "VST3 preset chunk list extends past end of buffer.";
        return false;
    }

    VstPresetData parsed;
    parsed.version = static_cast<int> (version);
    parsed.classId.assign (classIdPtr, classIdLen);

    bool hasCompChunk = false;

    for (std::int32_t i = 0; i < entryCount; ++i)
    {
        const std::uint8_t* ep = bytes + static_cast<std::size_t> (entriesOff)
                               + static_cast<std::size_t> (i) * kChunkEntrySize;

        const std::string_view chunkId (reinterpret_cast<const char*> (ep), 4);
        const std::int64_t offset    = readInt64LE (ep + 4);
        const std::int64_t chunkSize = readInt64LE (ep + 12);

        if (offset < 0 || chunkSize < 0)
        {
            errorOut = "VST3 preset chunk '" + std::string (chunkId)
                       + "' has negative offset or size.";
            return false;
        }

        const auto uOff  = static_cast<std::uint64_t> (offset);
        const auto uSize = static_cast<std::uint64_t> (chunkSize);
        if (uOff > totalSize || uSize > (totalSize - uOff))
        {
            errorOut = "VST3 preset chunk '" + std::string (chunkId)
                       + "' extends past end of buffer.";
            return false;
        }

        const std::uint8_t* chunkStart = bytes + static_cast<std::size_t> (uOff);
        const std::uint8_t* chunkEnd   = chunkStart + static_cast<std::size_t> (uSize);

        if (chunkId == "Comp")
        {
            hasCompChunk = true;
            parsed.componentState.assign (chunkStart, chunkEnd);
        }
        else if (chunkId == "Cont")
        {
            parsed.controllerState.assign (chunkStart, chunkEnd);
        }
        else if (chunkId == "Info")
        {
            parsed.infoXml.assign (reinterpret_cast<const char*> (chunkStart),
                                   static_cast<std::size_t> (uSize));
        }
    }

    if (! hasCompChunk)
    {
        errorOut = "VST3 preset does not contain a 'Comp' (component state) chunk.";
        return false;
    }

    out = std::move (parsed);
    return true;
}

bool loadVstPresetFile (const juce::File& file,
                        VstPresetData&    out,
                        std::string&      errorOut)
{
    errorOut.clear();
    out = {};

    if (! file.existsAsFile())
    {
        errorOut = "VST3 preset file does not exist: " + file.getFullPathName().toStdString();
        return false;
    }

    juce::MemoryBlock raw;
    if (! file.loadFileAsData (raw))
    {
        errorOut = "Failed to read VST3 preset file: " + file.getFullPathName().toStdString();
        return false;
    }

    return parseVstPresetBytes (raw.getData(), raw.getSize(), out, errorOut);
}

juce::MemoryBlock buildJuceVst3StateBlob (const VstPresetData& preset)
{
    juce::XmlElement state ("VST3PluginState");

    if (! preset.componentState.empty())
    {
        juce::MemoryBlock compMem (preset.componentState.data(), preset.componentState.size());
        state.createNewChildElement ("IComponent")->addTextElement (compMem.toBase64Encoding());
    }

    if (! preset.controllerState.empty())
    {
        juce::MemoryBlock contMem (preset.controllerState.data(), preset.controllerState.size());
        state.createNewChildElement ("IEditController")->addTextElement (contMem.toBase64Encoding());
    }

    juce::MemoryBlock dest;
    juce::AudioProcessor::copyXmlToBinary (state, dest);
    return dest;
}

bool applyVstPresetToPlugin (juce::AudioPluginInstance& plugin,
                             const VstPresetData&       preset,
                             std::string&               errorOut)
{
    errorOut.clear();

    if (preset.componentState.empty())
    {
        errorOut = "Cannot apply VST3 preset: component state ('Comp') is empty.";
        return false;
    }

    const auto stateBlob = buildJuceVst3StateBlob (preset);
    if (stateBlob.isEmpty()
        || stateBlob.getSize() > static_cast<std::size_t> (std::numeric_limits<int>::max()))
    {
        errorOut = "Failed to encode VST3 preset state blob.";
        return false;
    }

    try
    {
        plugin.setStateInformation (stateBlob.getData(), static_cast<int> (stateBlob.getSize()));
        return true;
    }
    catch (const std::exception& e)
    {
        errorOut = std::string ("setStateInformation threw: ") + e.what();
        return false;
    }
    catch (...)
    {
        errorOut = "setStateInformation threw an unknown exception.";
        return false;
    }
}

}  // namespace vstdelayest::hosting
