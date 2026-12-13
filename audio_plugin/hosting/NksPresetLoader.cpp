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
#include "NksPresetLoader.h"

#include <cstring>
#include <exception>
#include <limits>
#include <string_view>

#include "VstPresetLoader.h"

namespace vstdelayest::hosting
{

namespace
{

constexpr std::size_t   kRiffHeaderSize    = 12;
constexpr std::size_t   kSubChunkHeaderLen = 8;
constexpr std::uint32_t kJuceMagicXml      = 0x21324356u;

std::uint32_t readUint32LE (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t> (p[0])
         | (static_cast<std::uint32_t> (p[1]) << 8)
         | (static_cast<std::uint32_t> (p[2]) << 16)
         | (static_cast<std::uint32_t> (p[3]) << 24);
}

bool startsWithJuceBinaryXmlMagic (const std::vector<std::uint8_t>& bytes) noexcept
{
    return bytes.size() > 8u && readUint32LE (bytes.data()) == kJuceMagicXml;
}

}  // namespace

bool parseNksPresetBytes (const void*    data,
                          std::size_t    size,
                          NksPresetData& out,
                          std::string&   errorOut)
{
    errorOut.clear();
    out = {};

    if (data == nullptr || size < kRiffHeaderSize)
    {
        errorOut = "NKS preset is truncated (fewer than 12 RIFF header bytes).";
        return false;
    }

    const auto* bytes = static_cast<const std::uint8_t*> (data);

    if (std::memcmp (bytes, "RIFF", 4) != 0)
    {
        errorOut = "Invalid NKS preset magic (expected 'RIFF').";
        return false;
    }

    const std::uint32_t riffSize  = readUint32LE (bytes + 4);
    const std::uint64_t totalSize = static_cast<std::uint64_t> (size);
    if (riffSize < 4u)
    {
        errorOut = "Invalid NKS RIFF container size (" + std::to_string (riffSize) + ").";
        return false;
    }
    if (static_cast<std::uint64_t> (riffSize) > (totalSize - 8u))
    {
        errorOut = "NKS RIFF container size (" + std::to_string (riffSize)
                   + ") exceeds available buffer bytes.";
        return false;
    }

    if (std::memcmp (bytes + 8, "NIKS", 4) != 0)
    {
        errorOut = "Invalid NKS RIFF form type (expected 'NIKS').";
        return false;
    }

    const std::uint64_t containerEnd = 8u + static_cast<std::uint64_t> (riffSize);
    std::uint64_t       pos          = kRiffHeaderSize;

    NksPresetData parsed;
    bool          hasPchk = false;

    while (pos < containerEnd)
    {
        if ((containerEnd - pos) < kSubChunkHeaderLen)
        {
            errorOut = "NKS preset contains a truncated sub-chunk header.";
            return false;
        }

        const std::uint8_t*    hdr       = bytes + static_cast<std::size_t> (pos);
        const std::string_view chunkId (reinterpret_cast<const char*> (hdr), 4);
        const std::uint32_t    chunkSize = readUint32LE (hdr + 4);
        pos += kSubChunkHeaderLen;

        if (static_cast<std::uint64_t> (chunkSize) > (containerEnd - pos))
        {
            errorOut = "NKS sub-chunk '" + std::string (chunkId)
                       + "' extends past end of RIFF container.";
            return false;
        }

        const std::uint8_t* payloadStart = bytes + static_cast<std::size_t> (pos);
        const std::uint8_t* payloadEnd   = payloadStart + static_cast<std::size_t> (chunkSize);

        if (chunkId == "PCHK")
        {
            if (chunkSize < 4u)
            {
                errorOut = "NKS 'PCHK' chunk is truncated (fewer than 4 version bytes).";
                return false;
            }
            parsed.pchkVersion = readUint32LE (payloadStart);
            parsed.pluginState.assign (payloadStart + 4, payloadEnd);
            hasPchk = true;
        }
        else if (chunkId == "NISI")
        {
            parsed.nisiMetadata.assign (payloadStart, payloadEnd);
        }
        else if (chunkId == "NICA")
        {
            parsed.nicaMetadata.assign (payloadStart, payloadEnd);
        }

        pos += static_cast<std::uint64_t> (chunkSize);

        // RIFF chunks are word-aligned (2-byte boundary): skip 1 pad byte after odd-sized chunks.
        if ((chunkSize & 1u) != 0u)
        {
            if (pos < containerEnd)
                pos += 1u;
        }
    }

    if (! hasPchk)
    {
        errorOut = "NKS preset does not contain a 'PCHK' plugin state chunk.";
        return false;
    }

    out = std::move (parsed);
    return true;
}

bool loadNksPresetFile (const juce::File& file,
                        NksPresetData&    out,
                        std::string&      errorOut)
{
    errorOut.clear();
    out = {};

    if (! file.existsAsFile())
    {
        errorOut = "NKS preset file does not exist: " + file.getFullPathName().toStdString();
        return false;
    }

    juce::MemoryBlock raw;
    if (! file.loadFileAsData (raw))
    {
        errorOut = "Failed to read NKS preset file: " + file.getFullPathName().toStdString();
        return false;
    }

    return parseNksPresetBytes (raw.getData(), raw.getSize(), out, errorOut);
}

bool applyNksPresetToPlugin (juce::AudioPluginInstance& plugin,
                             const NksPresetData&       preset,
                             std::string&               errorOut)
{
    errorOut.clear();

    if (preset.pluginState.empty())
    {
        errorOut = "Cannot apply NKS preset: 'PCHK' plugin state is empty.";
        return false;
    }

    const auto desc = plugin.getPluginDescription();
    const bool wrapForVst3 = (desc.pluginFormatName == "VST3")
                             && ! startsWithJuceBinaryXmlMagic (preset.pluginState);

    juce::MemoryBlock wrappedBlob;
    const void*       statePtr  = nullptr;
    std::size_t       stateSize = 0;

    if (wrapForVst3)
    {
        VstPresetData vstPreset;
        vstPreset.version        = 1;
        vstPreset.componentState = preset.pluginState;
        wrappedBlob              = buildJuceVst3StateBlob (vstPreset);
        if (wrappedBlob.isEmpty())
        {
            errorOut = "Failed to encode NKS PCHK state into JUCE VST3 state blob.";
            return false;
        }
        statePtr  = wrappedBlob.getData();
        stateSize = wrappedBlob.getSize();
    }
    else
    {
        statePtr  = preset.pluginState.data();
        stateSize = preset.pluginState.size();
    }

    if (stateSize > static_cast<std::size_t> (std::numeric_limits<int>::max()))
    {
        errorOut = "NKS preset state exceeds maximum size supported by setStateInformation().";
        return false;
    }

    try
    {
        plugin.setStateInformation (statePtr, static_cast<int> (stateSize));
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
