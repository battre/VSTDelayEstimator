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
#include <cstring>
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

// ── Apple XML plist helpers (Logic Pro Articulation Sets) ────────────────────

constexpr const char* kBinaryPlistError =
    "Binary property list (bplist00) is not directly supported. "
    "Convert to XML first with: plutil -convert xml1 <file.plist>";

/** Find the value XmlElement immediately following `<key>@a keyName</key>` in a `<dict>`. */
const juce::XmlElement* findPlistDictValue (const juce::XmlElement& dict,
                                            const juce::String&     keyName)
{
    for (const auto* child = dict.getFirstChildElement();
         child != nullptr;
         child = child->getNextElement())
    {
        if (! child->hasTagName ("key"))
            continue;

        const auto* valueEl = child->getNextElement();
        if (valueEl == nullptr)
            break;

        // Malformed plist: consecutive <key> without an intervening value.
        // Do not consume valueEl as a value; let the next iteration inspect it as a key.
        if (valueEl->hasTagName ("key"))
            continue;

        if (child->getAllSubText().trim() == keyName)
            return valueEl;

        // Advance past the paired value element so it isn't re-evaluated as a key.
        child = valueEl;
    }
    return nullptr;
}

juce::String readPlistString (const juce::XmlElement& dict, const juce::String& keyName)
{
    const auto* el = findPlistDictValue (dict, keyName);
    if (el == nullptr || ! el->hasTagName ("string"))
        return {};
    return el->getAllSubText().trim();
}

std::optional<int> readPlistInt (const juce::XmlElement& dict, const juce::String& keyName)
{
    const auto* el = findPlistDictValue (dict, keyName);
    if (el == nullptr || (! el->hasTagName ("integer") && ! el->hasTagName ("real")))
        return std::nullopt;
    const auto raw = el->getAllSubText().trim();
    if (raw.isEmpty())
        return std::nullopt;
    return raw.getIntValue();
}

void parsePlistOutputDict (const juce::XmlElement& outDict,
                           int&                    slotChannel,
                           schemas::Prefix&        prefix,
                           std::set<int>&          keyswitchNotes,
                           std::set<int>&          explicitChannels)
{
    const auto status = readPlistString (outDict, "Status");
    if (status.isEmpty())
        return;

    int eventChannel = (slotChannel >= 0) ? std::clamp (slotChannel + 1, 1, 16) : 1;
    if (const auto chOpt = readPlistInt (outDict, "Channel"))
    {
        if (*chOpt >= 1 && *chOpt <= 16)
        {
            eventChannel = *chOpt;
            const int zeroBased = eventChannel - 1;
            explicitChannels.insert (zeroBased);
            if (slotChannel < 0)
                slotChannel = zeroBased;
        }
    }

    if (status.equalsIgnoreCase ("Note On"))
    {
        const auto mb1Opt = readPlistInt (outDict, "MB1");
        if (! mb1Opt.has_value())
            return;

        const int note = std::clamp (*mb1Opt, 0, 127);
        int vel = 100;
        if (const auto v = readPlistInt (outDict, "ValueLow"))
            vel = *v;
        else if (const auto v2 = readPlistInt (outDict, "MB2"))
            vel = *v2;
        else if (const auto v3 = readPlistInt (outDict, "ValueHigh"))
            vel = *v3;
        vel = std::clamp (vel, 1, 127);

        schemas::NoteEvent ne;
        ne.channel    = eventChannel;
        ne.note       = note;
        ne.velocity   = vel;
        ne.durationMs = 50;
        prefix.events.emplace_back (std::move (ne));
        keyswitchNotes.insert (note);
    }
    else if (status.equalsIgnoreCase ("Note Off"))
    {
        // Note Off is not a switch trigger; ignore cleanly.
    }
    else if (status.equalsIgnoreCase ("Controller"))
    {
        const auto mb1Opt = readPlistInt (outDict, "MB1");
        if (! mb1Opt.has_value())
            return;

        int val = 0;
        if (const auto v = readPlistInt (outDict, "ValueLow"))
            val = *v;
        else if (const auto v2 = readPlistInt (outDict, "MB2"))
            val = *v2;
        else if (const auto v3 = readPlistInt (outDict, "ValueHigh"))
            val = *v3;

        schemas::CcEvent cc;
        cc.channel    = eventChannel;
        cc.controller = std::clamp (*mb1Opt, 0, 127);
        cc.value      = std::clamp (val, 0, 127);
        prefix.events.emplace_back (std::move (cc));
    }
    else if (status.equalsIgnoreCase ("Program")
             || status.equalsIgnoreCase ("Program Change"))
    {
        const auto mb1Opt = readPlistInt (outDict, "MB1");
        if (! mb1Opt.has_value())
            return;

        schemas::ProgramChangeEvent pc;
        pc.channel = eventChannel;
        pc.program = std::clamp (*mb1Opt, 0, 127);
        prefix.events.emplace_back (std::move (pc));
    }
    else if (status.equalsIgnoreCase ("Channel Pressure")
             || status.equalsIgnoreCase ("Poly Pressure"))
    {
        // Recognized Logic Pro status types; not represented in MidiPrefixEvent.
    }
}

ParsedExpressionMap parseLogicPlistRoot (const juce::XmlElement& root)
{
    ParsedExpressionMap result;

    const auto* topDict = root.getChildByName ("dict");
    if (topDict == nullptr)
    {
        result.errorMessage = "Logic Pro plist is missing top-level <dict> element.";
        return result;
    }

    result.mapName = readPlistString (*topDict, "Name");

    // Collect any input trigger keyswitches from top-level Switches array.
    if (const auto* switchesEl = findPlistDictValue (*topDict, "Switches"))
    {
        if (switchesEl->hasTagName ("array"))
        {
            for (const auto* swDict = switchesEl->getFirstChildElement();
                 swDict != nullptr;
                 swDict = swDict->getNextElement())
            {
                if (! swDict->hasTagName ("dict"))
                    continue;
                if (readPlistString (*swDict, "Status").equalsIgnoreCase ("Note On"))
                {
                    if (const auto mb1 = readPlistInt (*swDict, "MB1"))
                        result.keyswitchNotes.insert (std::clamp (*mb1, 0, 127));
                }
            }
        }
    }

    const auto* artsEl = findPlistDictValue (*topDict, "Articulations");
    if (artsEl == nullptr || ! artsEl->hasTagName ("array"))
    {
        result.errorMessage = "Logic Pro plist contains no Articulations <array>.";
        return result;
    }

    std::set<int> explicitChannels;

    for (const auto* artDict = artsEl->getFirstChildElement();
         artDict != nullptr;
         artDict = artDict->getNextElement())
    {
        if (! artDict->hasTagName ("dict"))
            continue;

        const auto slotName = readPlistString (*artDict, "Name").trim();
        if (isSeparatorName (slotName))
            continue;

        int slotChannel = -1;
        if (const auto chOpt = readPlistInt (*artDict, "Channel"))
        {
            if (*chOpt >= 1 && *chOpt <= 16)
            {
                slotChannel = *chOpt - 1;
                explicitChannels.insert (slotChannel);
            }
        }

        schemas::Prefix prefix;
        prefix.settleMs = 150;

        if (const auto* outputEl = findPlistDictValue (*artDict, "Output"))
        {
            if (outputEl->hasTagName ("dict"))
            {
                parsePlistOutputDict (*outputEl, slotChannel, prefix,
                                      result.keyswitchNotes, explicitChannels);
            }
            else if (outputEl->hasTagName ("array"))
            {
                for (const auto* outDict = outputEl->getFirstChildElement();
                     outDict != nullptr;
                     outDict = outDict->getNextElement())
                {
                    if (outDict->hasTagName ("dict"))
                    {
                        parsePlistOutputDict (*outDict, slotChannel, prefix,
                                              result.keyswitchNotes, explicitChannels);
                    }
                }
            }
        }

        if (prefix.events.empty() && slotChannel < 0)
            continue;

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

ParsedExpressionMap parseCubaseInstrumentMapRoot (const juce::XmlElement& root)
{
    ParsedExpressionMap result;

    result.mapName = readStringChild (root, "name");

    const auto* slotsMember = findNamedChild (root, "member", "slots");
    if (slotsMember == nullptr)
    {
        result.errorMessage = "Expression map contains no <member name=\"slots\"> section.";
        return result;
    }

    const auto* slotsList = findNamedChild (*slotsMember, "list", "obj");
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

        const auto slotName = extractSlotName (*slotObj).trim();
        if (isSeparatorName (slotName))
            continue;

        int slotChannel = -1;
        schemas::Prefix prefix;
        prefix.settleMs = 150;

        if (const auto* actionObj = findNamedChild (*slotObj, "obj", "action"))
        {
            if (const auto ch = readIntChild (*actionObj, "channel"))
                slotChannel = *ch;

            if (const auto* midiMember = findNamedChild (*actionObj, "member", "midiMessages"))
            {
                if (const auto* msgList = findNamedChild (*midiMember, "list", "obj"))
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

                        const auto statusOpt = readIntChild (*evObj, "status");
                        if (! statusOpt.has_value())
                            continue;

                        const int status   = *statusOpt;
                        const int highNib  = status & 0xF0;
                        const int lowNib   = status & 0x0F;
                        const int midiCh   = (slotChannel >= 0)
                                                 ? std::clamp (slotChannel + 1, 1, 16)
                                                 : std::clamp (lowNib + 1, 1, 16);

                        const int data1 = readIntChild (*evObj, "data1").value_or (0);
                        const int data2 = readIntChild (*evObj, "data2").value_or (0);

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

    if (xmlText.startsWith ("bplist"))
    {
        result.errorMessage = expression_map_detail::kBinaryPlistError;
        return result;
    }

    auto root = juce::XmlDocument::parse (xmlText);
    if (root == nullptr)
    {
        result.errorMessage = "Failed to parse XML in expression map file.";
        return result;
    }

    if (root->hasTagName ("InstrumentMap"))
        return expression_map_detail::parseCubaseInstrumentMapRoot (*root);

    if (root->hasTagName ("plist"))
        return expression_map_detail::parseLogicPlistRoot (*root);

    result.errorMessage =
        "Unrecognized expression map format (expected Cubase <InstrumentMap> or Logic Pro <plist> root element).";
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

    juce::MemoryBlock raw;
    if (! file.loadFileAsData (raw) || raw.isEmpty())
    {
        result.errorMessage = "Could not read expression map file: " + file.getFileName();
        return result;
    }

    if (raw.getSize() >= 6 && std::memcmp (raw.getData(), "bplist", 6) == 0)
    {
        result.errorMessage = expression_map_detail::kBinaryPlistError;
        return result;
    }

    const auto text = juce::String::fromUTF8 (static_cast<const char*> (raw.getData()),
                                              static_cast<int> (raw.getSize()));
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

    // Explicit guard: "Col Leg" / "Col Legno", "Run"/"Runs" (including
    // "Legato Playable Runs" / "Long Playable Runs"), "Stab"/"Stabs"
    // (including "Stabs Long"), "Half-Note-down", "Cluster*", and
    // "Shepard"/"Shephard" tones are Short, NOT Legato or Sustain!
    if (containsPhrase (normalized, "col leg")
        || containsPhrase (normalized, "col legno")
        || containsPhrase (normalized, "half note down")
        || hasExactToken (tokens, "run")
        || hasExactToken (tokens, "runs")
        || hasTokenPrefix (tokens, "stab")
        || hasTokenPrefix (tokens, "cluster")
        || hasTokenPrefix (tokens, "shepard")
        || hasTokenPrefix (tokens, "shephard"))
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

    // Note: use prefix "portam" + exact token "port" so "Portamento" / "Port"
    // classify as Legato without misclassifying "Portato" (a detached,
    // polyphonic bow stroke) as monophonic Legato.
    static constexpr const char* kLegatoPrefixes[] = {
        "leg", "portam", "slur", "fingered", "lyrical"
    };
    if (hasExactToken (tokens, "port"))
        return schemas::ArticulationType::Legato;
    for (const auto* p : kLegatoPrefixes)
    {
        if (hasTokenPrefix (tokens, p))
            return schemas::ArticulationType::Legato;
    }

    // "Glissando" can be a monophonic Legato transition, whereas plural
    // "Glissandi" or recorded glissando gestures/effects (FX Glissando,
    // Glissando Beds, Flageolet Glissando, Octave/Rips Glissando, etc.)
    // have continuously sweeping pitch/envelope and should use Short onset
    // detection rather than Legato or Sustain.
    if (hasTokenPrefix (tokens, "gliss"))
    {
        if (hasExactToken (tokens, "glissandi"))
            return schemas::ArticulationType::Short;

        static constexpr const char* kNonLegatoGlissTokens[] = {
            "fx", "bed", "beds", "cluster", "flageolet", "rip", "rips",
            "octave", "up", "down", "plucked"
        };
        for (const auto* nt : kNonLegatoGlissTokens)
        {
            if (hasExactToken (tokens, nt))
                return schemas::ArticulationType::Short;
        }
        return schemas::ArticulationType::Legato;
    }

    // Crescendos and swells (including "Crescendo Short" / "Swells Short")
    // need the 3 s Sustain note hold so ShortStrategy's 100 ms note-off does
    // not cut off the swell while it is still at ppp.
    if (hasTokenPrefix (tokens, "cresc") || hasTokenPrefix (tokens, "swell"))
        return schemas::ArticulationType::Sustain;

    // 2. Short — plucked, struck, detached, accented, and falling-envelope
    //    articulations (Decrescendo, Diminuendo, Marcato, Rips, Upbeats) where
    //    the attack peaks immediately without a steady-state sustain plateau.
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
        "tongued", "pluck", "strum", "slap", "perc", "brushed", "doit", "shake",
        "decresc", "dimin", "upbeat"
    };
    for (const auto* p : kShortPrefixes)
    {
        if (hasTokenPrefix (tokens, p))
            return schemas::ArticulationType::Short;
    }

    static constexpr const char* kShortExact[] = {
        "sfz", "fp", "hit", "rip", "rips", "fall", "tap"
    };
    for (const auto* e : kShortExact)
    {
        if (hasExactToken (tokens, e))
            return schemas::ArticulationType::Short;
    }
    if (hasExactToken (tokens, "jet")
        && ! hasTokenPrefix (tokens, "whistl")
        && ! hasTokenPrefix (tokens, "multiphon"))
    {
        return schemas::ArticulationType::Short;
    }

    // Single-hit short repetitions ("Repetitions", "Repetition") are Short,
    // while tempo-synced loops ("Repetitions Measured", "Measured Repetitions")
    // remain Sustain.
    if ((hasTokenPrefix (tokens, "repetit") || hasExactToken (tokens, "reps"))
        && ! hasTokenPrefix (tokens, "measur")
        && ! hasExactToken (tokens, "msrd")
        && ! hasTokenPrefix (tokens, "loop"))
    {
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
                    e.note, /*useSharps*/ true, /*includeOctave*/ true, /*middleC*/ 4);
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
