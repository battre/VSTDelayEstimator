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
#include "ExpressionMapIO.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

namespace vstdelayest::io::ExpressionMapIO
{

namespace
{
namespace expression_map_detail
{

/** Find the first direct child element with @a tagName and attribute `name == attrName`. */
const juce::XmlElement* findNamedChild (const juce::XmlElement& parent,
                                        const juce::String&     tagName,
                                        const juce::String&     attrName)
{
    for (const auto* child = parent.getFirstChildElement();
         child != nullptr;
         child = child->getNextElement())
    {
        if (child->hasTagName (tagName)
            && child->getStringAttribute ("name") == attrName)
        {
            return child;
        }
    }
    return nullptr;
}

/** Read `<int name="@a attrName" value="..."/>` as an integer, trimming any
 *  trailing whitespace/newlines (e.g. Babylon Waves `value="81\n"`). */
std::optional<int> readIntChild (const juce::XmlElement& parent,
                                 const juce::String&     attrName)
{
    const auto* el = findNamedChild (parent, "int", attrName);
    if (el == nullptr)
        return std::nullopt;
    const auto raw = el->getStringAttribute ("value").trim();
    if (raw.isEmpty())
        return std::nullopt;
    return raw.getIntValue();
}

/** Read `<string name="@a attrName" value="..."/>` trimmed. */
juce::String readStringChild (const juce::XmlElement& parent,
                              const juce::String&     attrName)
{
    const auto* el = findNamedChild (parent, "string", attrName);
    if (el == nullptr)
        return {};
    return el->getStringAttribute ("value").trim();
}

/** True when a slot name is purely separator characters (`---`, `===`, `___`, spaces). */
bool isSeparatorName (const juce::String& trimmed)
{
    if (trimmed.isEmpty())
        return true;

    bool hasAlphaNum = false;
    for (int i = 0; i < trimmed.length(); ++i)
    {
        const auto ch = trimmed[i];
        if (juce::CharacterFunctions::isLetterOrDigit (ch))
        {
            hasAlphaNum = true;
            break;
        }
    }
    if (! hasAlphaNum)
        return true;

    return false;
}

/** Extract the display name of a `<obj class="PSoundSlot">`. */
juce::String extractSlotName (const juce::XmlElement& slotObj)
{
    if (const auto* nameMember = findNamedChild (slotObj, "member", "name"))
    {
        const auto s = readStringChild (*nameMember, "s");
        if (s.isNotEmpty())
            return s;
    }

    if (const auto* svMember = findNamedChild (slotObj, "member", "sv"))
    {
        if (const auto* listEl = findNamedChild (*svMember, "list", "obj"))
        {
            for (const auto* vis = listEl->getFirstChildElement();
                 vis != nullptr;
                 vis = vis->getNextElement())
            {
                if (! vis->hasTagName ("obj"))
                    continue;
                const auto desc = readStringChild (*vis, "description");
                if (desc.isNotEmpty())
                    return desc;
                const auto text = readStringChild (*vis, "text");
                if (text.isNotEmpty())
                    return text;
            }
        }
    }

    return {};
}

/** Lowercase ASCII tokenization on non-alphanumeric delimiters. */
std::vector<std::string> tokenizeLower (const juce::String& name)
{
    std::vector<std::string> tokens;
    std::string current;
    const auto utf8 = name.toStdString();
    for (const char ch : utf8)
    {
        const auto uc = static_cast<unsigned char> (ch);
        if (std::isalnum (uc))
        {
            current.push_back (static_cast<char> (std::tolower (uc)));
        }
        else if (! current.empty())
        {
            tokens.push_back (std::move (current));
            current.clear();
        }
    }
    if (! current.empty())
        tokens.push_back (std::move (current));
    return tokens;
}

std::string joinTokens (const std::vector<std::string>& tokens)
{
    std::string out;
    for (std::size_t i = 0; i < tokens.size(); ++i)
    {
        if (i > 0)
            out.push_back (' ');
        out += tokens[i];
    }
    return out;
}

bool containsPhrase (const std::string& normalized, const char* phrase)
{
    const std::string needle (phrase);
    std::size_t pos = 0;
    while ((pos = normalized.find (needle, pos)) != std::string::npos)
    {
        const bool leftOk  = (pos == 0 || normalized[pos - 1] == ' ');
        const auto endPos  = pos + needle.size();
        const bool rightOk = (endPos == normalized.size() || normalized[endPos] == ' ');
        if (leftOk && rightOk)
            return true;
        pos += 1;
    }
    return false;
}

bool hasTokenPrefix (const std::vector<std::string>& tokens, const char* prefix)
{
    const std::string p (prefix);
    for (const auto& t : tokens)
    {
        if (t.size() >= p.size() && t.compare (0, p.size(), p) == 0)
            return true;
    }
    return false;
}

bool hasExactToken (const std::vector<std::string>& tokens, const char* exact)
{
    for (const auto& t : tokens)
    {
        if (t == exact)
            return true;
    }
    return false;
}

}  // namespace expression_map_detail
}  // namespace

ParsedExpressionMap parseXml (const juce::String& xmlText)
{
    ParsedExpressionMap result;

    if (xmlText.trim().isEmpty())
    {
        result.errorMessage = "Expression map file is empty.";
        return result;
    }

    auto root = juce::XmlDocument::parse (xmlText);
    if (root == nullptr)
    {
        result.errorMessage = "Failed to parse XML in expression map file.";
        return result;
    }

    if (! root->hasTagName ("InstrumentMap"))
    {
        result.errorMessage = "Not a Cubase Expression Map (expected <InstrumentMap> root element).";
        return result;
    }

    result.mapName = expression_map_detail::readStringChild (*root, "name");

    const auto* slotsMember = expression_map_detail::findNamedChild (*root, "member", "slots");
    if (slotsMember == nullptr)
    {
        result.errorMessage = "Expression map contains no <member name=\"slots\"> section.";
        return result;
    }

    const auto* slotsList = expression_map_detail::findNamedChild (*slotsMember, "list", "obj");
    if (slotsList == nullptr)
    {
        result.errorMessage = "Expression map slots list is missing or empty.";
        return result;
    }

    std::set<int> explicitChannels;

    for (const auto* slotObj = slotsList->getFirstChildElement();
         slotObj != nullptr;
         slotObj = slotObj->getNextElement())
    {
        if (! slotObj->hasTagName ("obj")
            || slotObj->getStringAttribute ("class") != "PSoundSlot")
        {
            continue;
        }

        const auto slotName = expression_map_detail::extractSlotName (*slotObj).trim();
        if (expression_map_detail::isSeparatorName (slotName))
            continue;

        int slotChannel = -1;
        schemas::Prefix prefix;
        prefix.settleMs = 150;

        if (const auto* actionObj = expression_map_detail::findNamedChild (*slotObj, "obj", "action"))
        {
            if (const auto ch = expression_map_detail::readIntChild (*actionObj, "channel"))
                slotChannel = *ch;

            if (const auto* midiMember = expression_map_detail::findNamedChild (*actionObj, "member", "midiMessages"))
            {
                if (const auto* msgList = expression_map_detail::findNamedChild (*midiMember, "list", "obj"))
                {
                    for (const auto* evObj = msgList->getFirstChildElement();
                         evObj != nullptr;
                         evObj = evObj->getNextElement())
                    {
                        if (! evObj->hasTagName ("obj")
                            || evObj->getStringAttribute ("class") != "POutputEvent")
                        {
                            continue;
                        }

                        const auto statusOpt = expression_map_detail::readIntChild (*evObj, "status");
                        if (! statusOpt.has_value())
                            continue;

                        const int status   = *statusOpt;
                        const int highNib  = status & 0xF0;
                        const int lowNib   = status & 0x0F;
                        const int midiCh   = (slotChannel >= 0)
                                                 ? std::clamp (slotChannel + 1, 1, 16)
                                                 : std::clamp (lowNib + 1, 1, 16);

                        const int data1 = expression_map_detail::readIntChild (*evObj, "data1").value_or (0);
                        const int data2 = expression_map_detail::readIntChild (*evObj, "data2").value_or (0);

                        if (highNib == 0x90)
                        {
                            const int note = std::clamp (data1, 0, 127);
                            const int vel  = std::clamp (data2, 1, 127);
                            schemas::NoteEvent ne;
                            ne.channel    = midiCh;
                            ne.note       = note;
                            ne.velocity   = vel;
                            ne.durationMs = 50;
                            prefix.events.emplace_back (std::move (ne));
                            result.keyswitchNotes.insert (note);
                        }
                        else if (highNib == 0xB0)
                        {
                            schemas::CcEvent cc;
                            cc.channel    = midiCh;
                            cc.controller = std::clamp (data1, 0, 127);
                            cc.value      = std::clamp (data2, 0, 127);
                            prefix.events.emplace_back (std::move (cc));
                        }
                        else if (highNib == 0xC0)
                        {
                            schemas::ProgramChangeEvent pc;
                            pc.channel = midiCh;
                            pc.program = std::clamp (data1, 0, 127);
                            prefix.events.emplace_back (std::move (pc));
                        }
                    }
                }
            }
        }

        // Skip empty slots with neither MIDI messages nor an explicit channel.
        if (prefix.events.empty() && slotChannel < 0)
            continue;

        if (slotChannel >= 0)
            explicitChannels.insert (slotChannel);

        ExpressionMapSlot slot;
        slot.name          = slotName;
        slot.suggestedType = classifyArticulationName (slotName);
        slot.prefix        = std::move (prefix);
        slot.midiChannel   = slotChannel;
        result.slots.push_back (std::move (slot));
    }

    result.hasMultiChannel = (explicitChannels.size() > 1);
    return result;
}

ParsedExpressionMap load (const juce::File& file)
{
    ParsedExpressionMap result;
    if (! file.existsAsFile())
    {
        result.errorMessage = "File does not exist: " + file.getFullPathName();
        return result;
    }

    const auto text = file.loadFileAsString();
    if (text.isEmpty())
    {
        result.errorMessage = "Could not read expression map file: " + file.getFileName();
        return result;
    }

    result = parseXml (text);
    if (result.ok() && result.mapName.isEmpty())
        result.mapName = file.getFileNameWithoutExtension();
    return result;
}

schemas::ArticulationType classifyArticulationName (const juce::String& name)
{
    using namespace expression_map_detail;

    const auto tokens     = tokenizeLower (name);
    const auto normalized = joinTokens (tokens);

    if (tokens.empty())
        return schemas::ArticulationType::Sustain;

    // Explicit guard: "Col Leg" / "Col Legno" is Short, NOT Legato!
    if (containsPhrase (normalized, "col leg")
        || containsPhrase (normalized, "col legno"))
    {
        return schemas::ArticulationType::Short;
    }

    // 1. Legato — checked first so "Legato Marcato", "Legato Tremolo",
    //    "Legato Harmonics", "Leg Expressive" classify as Legato.
    if (containsPhrase (normalized, "bowed leg")
        || containsPhrase (normalized, "melodic leg"))
    {
        return schemas::ArticulationType::Legato;
    }

    static constexpr const char* kLegatoPrefixes[] = {
        "leg", "portamento", "port", "gliss", "slur", "fingered", "lyrical"
    };
    for (const auto* p : kLegatoPrefixes)
    {
        if (hasTokenPrefix (tokens, p))
            return schemas::ArticulationType::Legato;
    }

    // 2. Short — plucked, struck, detached, and accented short articulations.
    static constexpr const char* kShortPhrases[] = {
        "flutter short", "double tongue", "triple tongue",
        "muted short", "key click"
    };
    for (const auto* ph : kShortPhrases)
    {
        if (containsPhrase (normalized, ph))
            return schemas::ArticulationType::Short;
    }

    static constexpr const char* kShortPrefixes[] = {
        "stacc", "spicc", "pizz", "bartok", "snap", "marc", "martel",
        "sforz", "short", "ricochet", "jete", "saltando", "detach",
        "tongued", "pluck", "strum", "slap", "perc", "brushed", "doit", "shake"
    };
    for (const auto* p : kShortPrefixes)
    {
        if (hasTokenPrefix (tokens, p))
            return schemas::ArticulationType::Short;
    }

    static constexpr const char* kShortExact[] = {
        "sfz", "fp", "jet", "hit", "rip", "fall", "tap"
    };
    for (const auto* e : kShortExact)
    {
        if (hasExactToken (tokens, e))
            return schemas::ArticulationType::Short;
    }

    // 3. Sustain — default fallback (covers Long, Sustain, Tremolo, Trill,
    //    Harmonics, Flautando, Sul Tasto, Sul Pont, Con Sord, Vibrato, etc.).
    return schemas::ArticulationType::Sustain;
}

juce::String formatPrefixSummary (const schemas::Prefix& prefix)
{
    if (prefix.events.empty())
        return "(none)";

    juce::StringArray parts;
    for (const auto& ev : prefix.events)
    {
        std::visit ([&] (const auto& e)
        {
            using T = std::decay_t<decltype (e)>;
            if constexpr (std::is_same_v<T, schemas::NoteEvent>)
            {
                const auto noteName = juce::MidiMessage::getMidiNoteName (
                    e.note, /*useSharps*/ true, /*includeOctave*/ true, /*middleC*/ 3);
                parts.add ("Note " + noteName + " (" + juce::String (e.note)
                           + ") v" + juce::String (e.velocity));
            }
            else if constexpr (std::is_same_v<T, schemas::CcEvent>)
            {
                parts.add ("CC" + juce::String (e.controller) + "=" + juce::String (e.value));
            }
            else if constexpr (std::is_same_v<T, schemas::ProgramChangeEvent>)
            {
                parts.add ("PC " + juce::String (e.program));
            }
        }, ev);
    }
    return parts.joinIntoString (", ");
}

}  // namespace vstdelayest::io::ExpressionMapIO
