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
#include "OpusPresetLoader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <set>
#include <vector>

namespace vstdelayest::hosting
{

namespace
{

constexpr std::size_t kMinHeaderSize = 20;

// Standard 20-byte header preceding the GZIP-compressed Performance JSON in
// EastWest Opus VST3 component state chunks:
//   uint32 version = 1, uint32 payloadOffset = 20, uint32 type = 2,
//   uint32 reserved = 0, int32 productId = -1
constexpr std::array<std::uint8_t, 20> kOpusPerformanceHeader = {
    0x01, 0x00, 0x00, 0x00,
    0x14, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff
};

std::uint32_t readLe32 (const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t> (p[0])
           | (static_cast<std::uint32_t> (p[1]) << 8u)
           | (static_cast<std::uint32_t> (p[2]) << 16u)
           | (static_cast<std::uint32_t> (p[3]) << 24u);
}

bool containsCaseInsensitive (const juce::String& haystack, const char* needle)
{
    return haystack.containsIgnoreCase (needle);
}

/** Skip a JSON string starting at @a pos (which must point to `"`).
 *  Returns the index immediately after the closing `"`, or npos if unterminated. */
std::size_t skipJsonString (const std::string& s, std::size_t pos) noexcept
{
    const std::size_t n = s.size();
    if (pos >= n || s[pos] != '"')
        return std::string::npos;
    ++pos;
    while (pos < n)
    {
        const char c = s[pos++];
        if (c == '\\')
        {
            if (pos >= n)
                return std::string::npos;
            ++pos;  // skip escaped char
        }
        else if (c == '"')
        {
            return pos;
        }
    }
    return std::string::npos;
}

/** Skip whitespace starting at @a pos. */
std::size_t skipWs (const std::string& s, std::size_t pos) noexcept
{
    const std::size_t n = s.size();
    while (pos < n && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n'))
        ++pos;
    return pos;
}

/** Find the balanced closing delimiter matching s[openPos] (`{` or `[`),
 *  properly skipping string literals.  Returns index of closing char or npos. */
std::size_t findMatchingBracket (const std::string& s, std::size_t openPos) noexcept
{
    const std::size_t n = s.size();
    if (openPos >= n)
        return std::string::npos;
    const char openCh  = s[openPos];
    const char closeCh = (openCh == '{') ? '}' : (openCh == '[' ? ']' : '\0');
    if (closeCh == '\0')
        return std::string::npos;

    int depth = 0;
    std::size_t pos = openPos;
    while (pos < n)
    {
        const char c = s[pos];
        if (c == '"')
        {
            pos = skipJsonString (s, pos);
            if (pos == std::string::npos)
                return std::string::npos;
            continue;
        }
        if (c == openCh)
            ++depth;
        else if (c == closeCh)
        {
            --depth;
            if (depth == 0)
                return pos;
        }
        ++pos;
    }
    return std::string::npos;
}

/** Locate the value range `[valStart, valEnd)` of a top-level string or object
 *  member @a key in a JSON object @a s without parsing the entire document. */
bool findTopLevelValueSpan (const std::string& s,
                            const char*        key,
                            std::size_t&       valStartOut,
                            std::size_t&       valEndOut) noexcept
{
    const std::size_t n = s.size();
    std::size_t pos = skipWs (s, 0);
    if (pos >= n || s[pos] != '{')
        return false;
    ++pos;

    const std::size_t keyLen = std::strlen (key);

    while (pos < n)
    {
        pos = skipWs (s, pos);
        if (pos >= n || s[pos] == '}')
            return false;
        if (s[pos] == ',')
        {
            ++pos;
            continue;
        }
        if (s[pos] != '"')
            return false;

        const std::size_t keyStart = pos + 1;
        const std::size_t afterKey = skipJsonString (s, pos);
        if (afterKey == std::string::npos)
            return false;
        const std::size_t keyEnd = afterKey - 1;
        const bool matched = (keyEnd - keyStart == keyLen)
                             && (std::memcmp (s.data() + keyStart, key, keyLen) == 0);

        pos = skipWs (s, afterKey);
        if (pos >= n || s[pos] != ':')
            return false;
        pos = skipWs (s, pos + 1);
        if (pos >= n)
            return false;

        const std::size_t vStart = pos;
        std::size_t vEnd = std::string::npos;
        if (s[pos] == '"')
        {
            vEnd = skipJsonString (s, pos);
        }
        else if (s[pos] == '{' || s[pos] == '[')
        {
            const std::size_t closePos = findMatchingBracket (s, pos);
            if (closePos != std::string::npos)
                vEnd = closePos + 1;
        }
        else
        {
            std::size_t p = pos;
            while (p < n && s[p] != ',' && s[p] != '}' && s[p] != ' ' && s[p] != '\t'
                   && s[p] != '\r' && s[p] != '\n')
                ++p;
            vEnd = p;
        }

        if (vEnd == std::string::npos)
            return false;

        if (matched)
        {
            valStartOut = vStart;
            valEndOut   = vEnd;
            return true;
        }
        pos = vEnd;
    }
    return false;
}

std::string extractTopLevelStringField (const std::string& json, const char* key)
{
    std::size_t vs = 0, ve = 0;
    if (! findTopLevelValueSpan (json, key, vs, ve) || ve <= vs + 1 || json[vs] != '"')
        return {};
    juce::String wrapped;
    wrapped << "[" << juce::String::fromUTF8 (json.data() + vs, static_cast<int> (ve - vs)) << "]";
    const auto parsed = juce::JSON::parse (wrapped);
    if (const auto* arr = parsed.getArray(); arr != nullptr && arr->size() == 1 && (*arr)[0].isString())
        return (*arr)[0].toString().toStdString();
    return {};
}

/** Force top-level `"midiChannel"` to 1 so `.oib` presets exported from
 *  multi-channel Opus slots (e.g. Babylon Waves Art Conductor presets saved
 *  with `"midiChannel": 5`) respond to Channel 1 MIDI during measurement. */
void normalizeMidiChannelInInstrumentJson (std::string& instrumentJson)
{
    std::size_t vs = 0, ve = 0;
    if (findTopLevelValueSpan (instrumentJson, "midiChannel", vs, ve) && ve > vs)
        instrumentJson.replace (vs, ve - vs, "1");
}

/** Disable reverb FX channels, reverb insert processors, and reverb sends
 *  inside the top-level `"mixer"` object of an Opus Instrument JSON string.
 *  Leaves the rest of the multi-megabyte JSON untouched byte-for-byte. */
int disableReverbInInstrumentJson (std::string& instrumentJson)
{
    std::size_t mixerStart = 0, mixerEnd = 0;
    if (! findTopLevelValueSpan (instrumentJson, "mixer", mixerStart, mixerEnd))
        return 0;
    if (mixerEnd <= mixerStart || instrumentJson[mixerStart] != '{')
        return 0;

    const juce::String mixerText = juce::String::fromUTF8 (
        instrumentJson.data() + mixerStart,
        static_cast<int> (mixerEnd - mixerStart));
    auto mixerVar = juce::JSON::parse (mixerText);
    auto* mixerObj = mixerVar.getDynamicObject();
    if (mixerObj == nullptr)
        return 0;

    auto channelsVar = mixerObj->getProperty ("channels");
    auto* channels = channelsVar.getArray();
    if (channels == nullptr)
        return 0;

    int disabledCount = 0;
    std::set<std::string> disabledReverbChannelIds;

    // Pass 1: disable reverb insert processors and reverb FX buses.
    for (auto& chVar : *channels)
    {
        auto* chObj = chVar.getDynamicObject();
        if (chObj == nullptr)
            continue;

        const juce::String chId    = chObj->getProperty ("channelId").toString();
        const juce::String chLabel = chObj->getProperty ("label").toString();
        bool channelHasReverbInsert = false;

        if (auto* inserts = chObj->getProperty ("inserts").getArray())
        {
            for (auto& insVar : *inserts)
            {
                auto* insObj = insVar.getDynamicObject();
                if (insObj == nullptr)
                    continue;
                const juce::String cls = insObj->getProperty ("class").toString();
                const juce::String lbl = insObj->getProperty ("label").toString();
                if (cls == "SendProcessor")
                    continue;
                if (containsCaseInsensitive (cls, "reverb")
                    || containsCaseInsensitive (lbl, "reverb"))
                {
                    channelHasReverbInsert = true;
                    insObj->setProperty ("active", false);
                    if (insObj->hasProperty ("wet"))
                        insObj->setProperty ("wet", 0.0);
                    ++disabledCount;
                }
            }
        }

        const bool isFxChannel = chId.startsWithIgnoreCase ("fx:");
        if (channelHasReverbInsert || (isFxChannel && containsCaseInsensitive (chLabel, "reverb")))
        {
            if (isFxChannel || containsCaseInsensitive (chLabel, "reverb"))
            {
                chObj->setProperty ("active", false);
                chObj->setProperty ("mute", true);
                if (chId.isNotEmpty())
                    disabledReverbChannelIds.insert (chId.toStdString());
                ++disabledCount;
            }
        }
    }

    // Pass 2: disable any SendProcessor inserts feeding a reverb bus (or labeled Reverb).
    for (auto& chVar : *channels)
    {
        auto* chObj = chVar.getDynamicObject();
        if (chObj == nullptr)
            continue;

        if (auto* inserts = chObj->getProperty ("inserts").getArray())
        {
            for (auto& insVar : *inserts)
            {
                auto* insObj = insVar.getDynamicObject();
                if (insObj == nullptr)
                    continue;
                if (insObj->getProperty ("class").toString() != "SendProcessor")
                    continue;

                const juce::String lbl = insObj->getProperty ("label").toString();
                const std::string  out = insObj->getProperty ("output").toString().toStdString();
                if (containsCaseInsensitive (lbl, "reverb")
                    || disabledReverbChannelIds.count (out) > 0)
                {
                    insObj->setProperty ("active", false);
                    if (insObj->hasProperty ("level"))
                        insObj->setProperty ("level", 0.0);
                    ++disabledCount;
                }
            }
        }
    }

    if (disabledCount > 0)
    {
        const std::string serialized = juce::JSON::toString (mixerVar, true).toStdString();
        instrumentJson.replace (mixerStart, mixerEnd - mixerStart, serialized);
    }
    return disabledCount;
}

}  // namespace

bool parseOpusOibBytes (const void*           data,
                        std::size_t           size,
                        VstPresetData&        out,
                        std::string&          errorOut,
                        const OpusOibOptions& options,
                        OpusOibInfo*          infoOut)
{
    errorOut.clear();
    out = {};
    if (infoOut != nullptr)
        *infoOut = {};

    if (data == nullptr || size < kMinHeaderSize + 2)
    {
        errorOut = "Opus .oib buffer is too small (expected >= 22 bytes).";
        return false;
    }

    const auto* bytes = static_cast<const std::uint8_t*> (data);
    const std::size_t payloadOffset = static_cast<std::size_t> (readLe32 (bytes + 4));
    if (payloadOffset < kMinHeaderSize || payloadOffset + 2 > size)
    {
        errorOut = "Invalid Opus .oib header payload offset ("
                   + std::to_string (payloadOffset) + ").";
        return false;
    }

    if (bytes[payloadOffset] != 0x1f || bytes[payloadOffset + 1] != 0x8b)
    {
        errorOut = "Opus .oib payload at offset " + std::to_string (payloadOffset)
                   + " does not start with a GZIP header (0x1f 0x8b).";
        return false;
    }

    // Decompress the .oib GZIP payload into a UTF-8 JSON string.
    juce::MemoryInputStream rawStream (bytes + payloadOffset, size - payloadOffset, false);
    juce::GZIPDecompressorInputStream gzipIn (&rawStream, false,
                                              juce::GZIPDecompressorInputStream::gzipFormat);
    juce::MemoryBlock decompressed;
    constexpr std::size_t kChunkSize = 65536;
    std::vector<char> buf (kChunkSize);
    while (! gzipIn.isExhausted())
    {
        const int n = gzipIn.read (buf.data(), static_cast<int> (buf.size()));
        if (n <= 0)
            break;
        decompressed.append (buf.data(), static_cast<std::size_t> (n));
    }

    if (decompressed.getSize() < 2)
    {
        errorOut = "Failed to decompress GZIP payload in Opus .oib file.";
        return false;
    }

    std::string instrumentJson (static_cast<const char*> (decompressed.getData()),
                                decompressed.getSize());
    const std::size_t firstNonWs = skipWs (instrumentJson, 0);
    if (firstNonWs >= instrumentJson.size() || instrumentJson[firstNonWs] != '{')
    {
        errorOut = "Decompressed Opus .oib payload is not a JSON object.";
        return false;
    }

    // Verify top-level class is Instrument (or Performance if already wrapped).
    const std::string cls = extractTopLevelStringField (instrumentJson, "class");
    if (cls != "Instrument" && cls != "Performance")
    {
        errorOut = "Unexpected Opus .oib JSON class '" + cls + "' (expected 'Instrument').";
        return false;
    }

    int reverbDisabled = 0;
    if (cls == "Instrument")
    {
        normalizeMidiChannelInInstrumentJson (instrumentJson);
        if (options.disableReverb)
            reverbDisabled = disableReverbInInstrumentJson (instrumentJson);
    }

    if (infoOut != nullptr)
    {
        infoOut->instrumentName      = extractTopLevelStringField (instrumentJson, "name");
        infoOut->locator             = extractTopLevelStringField (instrumentJson, "locator");
        infoOut->reverbNodesDisabled = reverbDisabled;
    }

    std::string performanceJson;
    if (cls == "Performance")
    {
        performanceJson = std::move (instrumentJson);
    }
    else
    {
        static constexpr const char* kPrefix =
            "{\"class\":\"Performance\",\"name\":\"\",\"active\":true,\"userLock\":false,"
            "\"locator\":\"\",\"tempo\":120.0,\"tsNumerator\":4,\"tsDenominator\":1,"
            "\"zones\":[{\"class\":\"InstrumentZone\",\"keyMin\":0,\"keyMax\":127,"
            "\"velMin\":1,\"velMax\":127,\"octave\":0,\"groupIndex\":0,\"instrument\":";
        static constexpr const char* kSuffix =
            "}],\"groups\":[],\"filters\":[],\"script\":\"\"}";

        performanceJson.reserve (std::strlen (kPrefix) + instrumentJson.size() + std::strlen (kSuffix));
        performanceJson.append (kPrefix);
        performanceJson.append (instrumentJson);
        performanceJson.append (kSuffix);
    }

    // Compress the Performance JSON as a standard GZIP stream (using zlib windowBits = 31).
    juce::MemoryOutputStream compressedOut;
    {
        juce::GZIPCompressorOutputStream gzipOut (compressedOut, 6,
                                                  juce::GZIPCompressorOutputStream::windowBitsGZIP);
        if (! gzipOut.write (performanceJson.data(), performanceJson.size()))
        {
            errorOut = "Failed to GZIP-compress Opus Performance JSON.";
            return false;
        }
        gzipOut.flush();
    }

    out.version = 1;
    out.componentState.resize (kOpusPerformanceHeader.size() + compressedOut.getDataSize());
    std::memcpy (out.componentState.data(), kOpusPerformanceHeader.data(),
                 kOpusPerformanceHeader.size());
    std::memcpy (out.componentState.data() + kOpusPerformanceHeader.size(),
                 compressedOut.getData(), compressedOut.getDataSize());
    return true;
}

bool loadOpusOibFile (const juce::File&     file,
                      VstPresetData&        out,
                      std::string&          errorOut,
                      const OpusOibOptions& options,
                      OpusOibInfo*          infoOut)
{
    if (! file.existsAsFile())
    {
        errorOut = "Opus .oib file not found: " + file.getFullPathName().toStdString();
        return false;
    }

    juce::MemoryBlock raw;
    if (! file.loadFileAsData (raw))
    {
        errorOut = "Could not read Opus .oib file: " + file.getFullPathName().toStdString();
        return false;
    }

    return parseOpusOibBytes (raw.getData(), raw.getSize(), out, errorOut, options, infoOut);
}

}  // namespace vstdelayest::hosting
