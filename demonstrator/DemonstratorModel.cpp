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
#include "DemonstratorModel.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <sstream>

#include <juce_audio_formats/juce_audio_formats.h>

#include "io/YamlIO.h"
#include "measure/Cell.h"
#include "project/ProjectIO.h"
#include "schemas/Manifest.h"

namespace vstdelayest::demonstrator
{

namespace
{

juce::File resolvePath (const std::string& raw, const juce::File& baseDir)
{
    if (raw.empty())
        return {};
    const juce::String s (raw);
    if (juce::File::isAbsolutePath (s))
        return juce::File (s);
    return baseDir.getChildFile (s);
}

std::string midiNoteName (int midi)
{
    static constexpr const char* kNames[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const int clamped = std::clamp (midi, 0, 127);
    const int octave  = (clamped / 12) - 1;
    return std::string (kNames[clamped % 12]) + std::to_string (octave);
}

}  // namespace

const char* toString (DemoRole role) noexcept
{
    switch (role)
    {
        case DemoRole::Short:            return "Short";
        case DemoRole::Sustain:          return "Sustain";
        case DemoRole::LegatoAttack:     return "Legato Attack";
        case DemoRole::LegatoTransition: return "Legato Transition";
    }
    return "Sustain";
}

const char* toString (Mode1ClickSource src) noexcept
{
    switch (src)
    {
        case Mode1ClickSource::CellDetectedOnset:     return "cell_onset";
        case Mode1ClickSource::AggregatedRecommended: return "aggregated_recommended";
    }
    return "cell_onset";
}

const char* toString (ArticulationTier tier) noexcept
{
    switch (tier)
    {
        case ArticulationTier::All:         return "all";
        case ArticulationTier::Core:        return "core";
        case ArticulationTier::Specialized: return "specialized";
    }
    return "all";
}

const char* toString (TimingVerdict verdict) noexcept
{
    switch (verdict)
    {
        case TimingVerdict::None:  return "none";
        case TimingVerdict::Early: return "early";
        case TimingVerdict::Ok:    return "ok";
        case TimingVerdict::Late:  return "late";
    }
    return "none";
}

bool isCoreArticulation (const std::string&       instrumentName,
                         const std::string&       articulationName,
                         schemas::ArticulationType type) noexcept
{
    if (type == schemas::ArticulationType::Trill)
        return false;

    auto toLower = [] (const std::string& s)
    {
        std::string out;
        out.reserve (s.size());
        for (const char c : s)
            out.push_back (static_cast<char> (std::tolower (static_cast<unsigned char> (c))));
        return out;
    };

    const std::string lowArt  = toLower (articulationName);
    const std::string lowBoth = toLower (instrumentName) + " " + lowArt;

    const bool isLegatoRep = (lowArt.find ("legrep") != std::string::npos
                              || lowArt.find ("leg slur rep") != std::string::npos
                              || lowArt.find ("legato rep") != std::string::npos);

    static constexpr const char* kSpecializedKw[] = {
        "cluster", "fx", "effect", "rip", "cres", "decres", "decesc", "dim", "swell",
        "flutter", "trill", "gliss", "run", "fall", "doit", "scoop", "bend", "shake",
        "aleat", "multiphon", "whisper", "air", "noise", "chord", "phrase", "word",
        "syllab", "riser", "roll", "flam", "drone", "penderecki", "wave", "texture",
        "atmo", "harmonic", "flageolet", "bartok", "col legno", "ricochet", "upbeat",
        "triplet", "measured", "tremolo", "bisbigliando", "shout", "scream", "creepy",
        "percussion", "kalimba", "gong", "cymbal", "timpani", "snare", "tom", "drum",
        "slide", "scrape", "whoosh", "hit", "bang", "snap", "growl", "brassiness",
        "repetition", "rep fst", "rep med", "rep slw", "8va"
    };

    for (const char* kw : kSpecializedKw)
    {
        if (std::string_view (kw) == "repetition" && isLegatoRep)
            continue;
        if (lowBoth.find (kw) != std::string::npos)
            return false;
    }

    static constexpr const char* kCoreKw[] = {
        "long", "sus", "leg", "port", "stac", "spic", "marc", "tenuto", "detache",
        "pizz", "sfz", "sforz", "short", "sord", "flautando", "sul tasto", "sul pont",
        "vib", "nv", "exp", "accent", "martele", "double tongue", "dbltng", "normale",
        "muted", "mute", "lyrical", "lyr", "soft", "loud", "mf", "ff", "pp"
    };

    for (const char* kw : kCoreKw)
    {
        if (lowArt.find (kw) != std::string::npos)
            return true;
    }
    return false;
}

const char* toString (audition::PhraseBuilderOptions::NoteSpeed speed) noexcept
{
    using NS = audition::PhraseBuilderOptions::NoteSpeed;
    switch (speed)
    {
        case NS::Eighth:  return "Eighths";
        case NS::Quarter: return "Quarters";
        case NS::Half:    return "Halves";
        case NS::Whole:   return "Wholes";
    }
    return "Quarters";
}

std::string demonstratorUsageText()
{
    return
        "VstDelayDemonstrator — Random onset quality review player\n\n"
        "Usage:\n"
        "  VstDelayDemonstrator [options] <batch-dir-or-yaml> [...]\n\n"
        "Options:\n"
        "  --mode <1|2>              1 = Cell Viewer replay (default), 2 = Scale Audition\n"
        "  --repeats <N>             Repetitions per tuple before auto-advancing (default: 3 in mode 1, 2 in mode 2)\n"
        "  --batch-size <N>          Mode 2 offline pre-render batch size (default: 20)\n"
        "  --bpm <B>                 Mode 2 tempo in BPM (default: 92)\n"
        "  --click <cell|aggregate>  Mode 1 click position (default: cell)\n"
        "  --review-file <path>      YAML file for flagged entries (default: ./to_review.yaml)\n"
        "  --ratings-file <path>     YAML file for Early/Ok/Late ratings (default: ./timing_ratings.yaml)\n"
        "  --filter <text>           Case-insensitive substring filter on library/instrument/articulation\n"
        "  --roles <csv>             Filter roles: short,sustain,legato-attack,legato-transition (or legato)\n"
        "  --tier <all|core|specialized>  Filter articulation tier (default: all)\n"
        "  --seed <N>                Optional RNG seed (0 = random)\n"
        "  -h, --help                Show this help\n";
}

DemonstratorConfig parseDemonstratorArgs (const juce::StringArray& args)
{
    DemonstratorConfig cfg;
    bool repeatsExplicit = false;

    for (int i = 0; i < args.size(); ++i)
    {
        const auto& a = args[i];
        // Skip macOS Finder / LaunchServices -psn_* arguments
        if (a.startsWith ("-psn_"))
            continue;

        if (a == "-h" || a == "--help")
        {
            cfg.showHelp = true;
            return cfg;
        }

        auto needValue = [&] (const juce::String& flag) -> std::optional<juce::String>
        {
            if (i + 1 >= args.size())
            {
                cfg.parseError = "Missing value for " + flag.toStdString();
                return std::nullopt;
            }
            return args[++i];
        };

        if (a == "--mode")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            if (*v == "1" || v->equalsIgnoreCase ("cell"))
                cfg.mode = DemoMode::CellViewer;
            else if (*v == "2" || v->equalsIgnoreCase ("scale") || v->equalsIgnoreCase ("audition"))
                cfg.mode = DemoMode::ScaleAudition;
            else
            {
                cfg.parseError = "Invalid --mode '" + v->toStdString() + "' (expected 1 or 2)";
                return cfg;
            }
        }
        else if (a == "--repeats")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            const int n = v->getIntValue();
            if (n < 1 || n > 100)
            {
                cfg.parseError = "Invalid --repeats '" + v->toStdString() + "' (expected 1..100)";
                return cfg;
            }
            cfg.repeats = n;
            repeatsExplicit = true;
        }
        else if (a == "--batch-size")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            const int n = v->getIntValue();
            if (n < 1 || n > 200)
            {
                cfg.parseError = "Invalid --batch-size '" + v->toStdString() + "' (expected 1..200)";
                return cfg;
            }
            cfg.batchSize = n;
        }
        else if (a == "--bpm")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            const double b = v->getDoubleValue();
            if (b < 30.0 || b > 240.0)
            {
                cfg.parseError = "Invalid --bpm '" + v->toStdString() + "' (expected 30..240)";
                return cfg;
            }
            cfg.bpm = b;
        }
        else if (a == "--click")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            if (v->equalsIgnoreCase ("cell"))
                cfg.clickSrc = Mode1ClickSource::CellDetectedOnset;
            else if (v->equalsIgnoreCase ("aggregate") || v->equalsIgnoreCase ("aggregated"))
                cfg.clickSrc = Mode1ClickSource::AggregatedRecommended;
            else
            {
                cfg.parseError = "Invalid --click '" + v->toStdString() + "' (expected cell or aggregate)";
                return cfg;
            }
        }
        else if (a == "--review-file")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            cfg.reviewFile = juce::File::getCurrentWorkingDirectory().getChildFile (*v);
        }
        else if (a == "--ratings-file")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            cfg.ratingsFile = juce::File::getCurrentWorkingDirectory().getChildFile (*v);
        }
        else if (a == "--filter")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            cfg.filter = v->toStdString();
        }
        else if (a == "--roles")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            juce::StringArray toks;
            toks.addTokens (*v, ",", "");
            for (const auto& rawTok : toks)
            {
                const auto tok = rawTok.trim().toLowerCase();
                if (tok.isEmpty())
                    continue;
                if (tok == "short")
                    cfg.roles.push_back (DemoRole::Short);
                else if (tok == "sustain")
                    cfg.roles.push_back (DemoRole::Sustain);
                else if (tok == "legato-attack" || tok == "legato_attack")
                    cfg.roles.push_back (DemoRole::LegatoAttack);
                else if (tok == "legato-transition" || tok == "legato_transition")
                    cfg.roles.push_back (DemoRole::LegatoTransition);
                else if (tok == "legato")
                {
                    cfg.roles.push_back (DemoRole::LegatoAttack);
                    cfg.roles.push_back (DemoRole::LegatoTransition);
                }
                else
                {
                    cfg.parseError = "Invalid role '" + rawTok.toStdString()
                                     + "' (expected short, sustain, legato-attack, legato-transition, or legato)";
                    return cfg;
                }
            }
        }
        else if (a == "--tier")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            if (v->equalsIgnoreCase ("all"))
                cfg.tier = ArticulationTier::All;
            else if (v->equalsIgnoreCase ("core") || v->equalsIgnoreCase ("key"))
                cfg.tier = ArticulationTier::Core;
            else if (v->equalsIgnoreCase ("specialized") || v->equalsIgnoreCase ("special") || v->equalsIgnoreCase ("fx"))
                cfg.tier = ArticulationTier::Specialized;
            else
            {
                cfg.parseError = "Invalid --tier '" + v->toStdString() + "' (expected all, core, or specialized)";
                return cfg;
            }
        }
        else if (a == "--seed")
        {
            const auto v = needValue (a);
            if (! v.has_value())
                return cfg;
            cfg.seed = static_cast<std::uint64_t> (std::max<juce::int64> (0, v->getLargeIntValue()));
        }
        else if (a.startsWith ("--"))
        {
            cfg.parseError = "Unknown option: " + a.toStdString();
            return cfg;
        }
        else
        {
            cfg.planInputs.push_back (juce::File::getCurrentWorkingDirectory().getChildFile (a));
        }
    }

    if (! repeatsExplicit)
        cfg.repeats = (cfg.mode == DemoMode::CellViewer) ? 3 : 2;

    return cfg;
}

bool parseCellIdFields (const std::string& cellId, RecordedCellRef& out)
{
    out = {};
    out.cellId = cellId;
    out.cc1    = -1;
    out.cc11   = -1;

    // Split on "__"
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (pos <= cellId.size())
    {
        const auto next = cellId.find ("__", pos);
        if (next == std::string::npos)
        {
            parts.push_back (cellId.substr (pos));
            break;
        }
        parts.push_back (cellId.substr (pos, next - pos));
        pos = next + 2;
    }

    if (parts.size() < 2)
        return false;

    bool hasNote = false;
    for (std::size_t i = 1; i < parts.size(); ++i)
    {
        const auto& tok = parts[i];
        if (tok.empty())
            continue;

        if (tok[0] == 'n' && tok.size() >= 2 && std::isdigit (static_cast<unsigned char> (tok[1])))
        {
            const auto fromPos = tok.find ("from");
            try
            {
                if (fromPos == std::string::npos)
                {
                    out.pitch = std::stoi (tok.substr (1));
                }
                else
                {
                    out.pitch = std::stoi (tok.substr (1, fromPos - 1));
                    const auto dirPos = tok.find ('_', fromPos + 4);
                    if (dirPos != std::string::npos)
                    {
                        out.startPitch = std::stoi (tok.substr (fromPos + 4, dirPos - (fromPos + 4)));
                        out.direction  = tok.substr (dirPos + 1);
                    }
                    else
                    {
                        out.startPitch = std::stoi (tok.substr (fromPos + 4));
                    }
                }
                hasNote = true;
            }
            catch (...)
            {
                return false;
            }
        }
        else if (tok[0] == 'v' && tok.size() >= 2)
        {
            try { out.velocity = std::stoi (tok.substr (1)); } catch (...) {}
        }
        else if (tok.rfind ("c1_", 0) == 0)
        {
            try { out.cc1 = std::stoi (tok.substr (3)); } catch (...) {}
        }
        else if (tok.rfind ("c11_", 0) == 0)
        {
            try { out.cc11 = std::stoi (tok.substr (4)); } catch (...) {}
        }
        else if (tok[0] == 'r' && tok.size() >= 2 && std::isdigit (static_cast<unsigned char> (tok[1])))
        {
            try { out.repetition = std::stoi (tok.substr (1)); } catch (...) {}
        }
    }

    return hasNote;
}

LayerDelayResult resolveLayerAwareDelayMs (
    const schemas::ArticulationSummary& summary,
    const schemas::Articulation&        art,
    DemoRole                            role,
    int                                 velocity,
    int                                 cc1)
{
    LayerDelayResult res;

    // 1. Velocity layers (when multi-layer / velocity-tiered)
    if (summary.velocityLayers.size() >= 2)
    {
        const schemas::VelocityLayerSummary* best = nullptr;
        int bestDist = std::numeric_limits<int>::max();

        // Exact range match first
        for (const auto& vl : summary.velocityLayers)
        {
            if (vl.minVelocity > 0 && vl.maxVelocity >= vl.minVelocity
                && velocity >= vl.minVelocity && velocity <= vl.maxVelocity)
            {
                best = &vl;
                break;
            }
        }
        // Fallback: closest representative velocity
        if (best == nullptr)
        {
            for (const auto& vl : summary.velocityLayers)
            {
                const int d = std::abs (vl.velocity - velocity);
                if (d < bestDist)
                {
                    bestDist = d;
                    best = &vl;
                }
            }
        }
        if (best != nullptr)
        {
            res.delayMs = (best->recommendedTrackDelayMs != 0)
                              ? std::abs (static_cast<double> (best->recommendedTrackDelayMs))
                              : std::abs (best->medianMs);
            if (best->minVelocity > 0 && best->maxVelocity >= best->minVelocity)
                res.layerLabel = "v" + std::to_string (best->minVelocity) + "-" + std::to_string (best->maxVelocity);
            else
                res.layerLabel = "v" + std::to_string (best->velocity);
            return res;
        }
    }

    // 2. CC1 layers (when CC1-dependent)
    if (summary.cc1Layers.size() >= 2 && cc1 >= 0)
    {
        const schemas::Cc1LayerSummary* best = nullptr;
        int bestDist = std::numeric_limits<int>::max();

        for (const auto& cl : summary.cc1Layers)
        {
            if (cl.minCc1 >= 0 && cl.maxCc1 >= cl.minCc1
                && cc1 >= cl.minCc1 && cc1 <= cl.maxCc1)
            {
                best = &cl;
                break;
            }
        }
        if (best == nullptr)
        {
            for (const auto& cl : summary.cc1Layers)
            {
                const int d = std::abs (cl.cc1 - cc1);
                if (d < bestDist)
                {
                    bestDist = d;
                    best = &cl;
                }
            }
        }
        if (best != nullptr)
        {
            res.delayMs = (best->recommendedTrackDelayMs != 0)
                              ? std::abs (static_cast<double> (best->recommendedTrackDelayMs))
                              : std::abs (best->medianMs);
            if (best->minCc1 >= 0 && best->maxCc1 >= best->minCc1)
                res.layerLabel = "CC1 " + std::to_string (best->minCc1) + "-" + std::to_string (best->maxCc1);
            else
                res.layerLabel = "CC1=" + std::to_string (best->cc1);
            return res;
        }
    }

    // 3. Overall summary / articulation fallback
    if (summary.recommendedTrackDelayMs != 0 || summary.medianMs > 0.0)
    {
        res.delayMs = (summary.recommendedTrackDelayMs != 0)
                          ? std::abs (static_cast<double> (summary.recommendedTrackDelayMs))
                          : std::abs (summary.medianMs);
        res.layerLabel = "overall";
        return res;
    }

    if (role == DemoRole::LegatoAttack && art.recommendedAttackDelayMs.has_value())
        res.delayMs = std::abs (static_cast<double> (*art.recommendedAttackDelayMs));
    else if (art.recommendedTrackDelayMs.has_value())
        res.delayMs = std::abs (static_cast<double> (*art.recommendedTrackDelayMs));

    res.layerLabel = "overall";
    return res;
}

double measureWavActiveBodyMs (const juce::File& wavFile)
{
    if (! wavFile.existsAsFile())
        return 0.0;

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (wavFile));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        return 0.0;

    const int nSamps = static_cast<int> (std::min<juce::int64> (reader->lengthInSamples, 480000));
    const int nCh    = std::max (1, static_cast<int> (reader->numChannels));
    juce::AudioBuffer<float> buf (nCh, nSamps);
    if (! reader->read (&buf, 0, nSamps, 0, true, nCh > 1))
        return 0.0;

    const double sr     = reader->sampleRate;
    const int    winLen = std::max (1, static_cast<int> (std::llround (0.020 * sr)));
    const int    nWins  = nSamps / winLen;
    if (nWins <= 0)
        return 0.0;

    std::vector<float> rms (static_cast<std::size_t> (nWins), 0.0f);
    float peakRms = 0.0f;
    for (int w = 0; w < nWins; ++w)
    {
        double sumSq = 0.0;
        const int base = w * winLen;
        for (int ch = 0; ch < nCh; ++ch)
        {
            const float* p = buf.getReadPointer (ch);
            for (int i = 0; i < winLen; ++i)
                sumSq += static_cast<double> (p[base + i]) * static_cast<double> (p[base + i]);
        }
        const float r = static_cast<float> (std::sqrt (sumSq / static_cast<double> (winLen * nCh)));
        rms[static_cast<std::size_t> (w)] = r;
        peakRms = std::max (peakRms, r);
    }

    if (peakRms < 1e-4f)
        return 0.0;

    // -20 dB below peak captures the active sounding body (e.g. multi-stroke
    // repetition clusters) without getting stretched by long quiet reverb tails.
    const float thresh = peakRms * 0.1f;
    int firstActive = -1;
    int lastActive  = -1;
    for (int w = 0; w < nWins; ++w)
    {
        if (rms[static_cast<std::size_t> (w)] >= thresh)
        {
            if (firstActive < 0)
                firstActive = w;
            lastActive = w;
        }
    }
    if (firstActive < 0 || lastActive < firstActive)
        return 0.0;

    return static_cast<double> ((lastActive - firstActive + 1) * winLen) / sr * 1000.0;
}

audition::PhraseBuilderOptions::NoteSpeed chooseSmartNoteSpeed (
    double             delayMs,
    DemoRole           role,
    double             bpm,
    double             shortActiveBodyMs,
    const std::string& articulationName,
    const std::string& instrumentName) noexcept
{
    using NS = audition::PhraseBuilderOptions::NoteSpeed;
    const double safeBpm = std::clamp (bpm, 30.0, 240.0);
    const double beatMs  = 60000.0 / safeBpm;
    const double absD    = std::abs (delayMs);

    auto toLower = [] (const std::string& s)
    {
        std::string out;
        out.reserve (s.size());
        for (const char c : s)
            out.push_back (static_cast<char> (std::tolower (static_cast<unsigned char> (c))));
        return out;
    };

    // Sung word / phrase patches (e.g. EW Hollywood Fantasy Voices "Solo Voice
    // Words", "Solo Voice Phrases") play multi-second vocal phrases regardless
    // of host tempo; use Whole notes so each word has time to sing out cleanly.
    const auto lowerInst = toLower (instrumentName);
    const auto lowerArt  = toLower (articulationName);
    if (lowerInst.find ("words") != std::string::npos
        || lowerInst.find ("phrase") != std::string::npos
        || lowerArt.find ("phrase") != std::string::npos)
    {
        return NS::Whole;
    }

    double needMs = (role == DemoRole::LegatoTransition)
                        ? std::max (3.0 * absD, absD + 220.0)
                        : std::max (2.5 * absD, absD + 250.0);

    // For Short articulations (including recorded repetition clusters / long
    // shorts), ensure the note step leaves breathing room for the actual
    // sounding body measured from the WAV so consecutive notes don't pile up.
    if (role == DemoRole::Short && shortActiveBodyMs > 0.0)
        needMs = std::max (needMs, shortActiveBodyMs * 1.15);

    // Non-legato scales on LegatoAttack patches (where legato mode is active
    // in the sampler) and slower Sustain patches need at least Half notes so
    // each note has time to bloom and release cleanly without consecutive
    // release tails overlapping or tripping sampler rebow/voice-stealing.
    if (role == DemoRole::LegatoAttack
        || (role == DemoRole::Sustain && absD >= 70.0))
    {
        needMs = std::max (needMs, 1.5 * beatMs);
    }

    // Rhythmic / triplet repetition patches (e.g. "Repetitions 1/4 triplet",
    // "Measured tremolo") need at least a 2-beat (Half) step so each rhythmic
    // group aligns cleanly with beats 1 & 3 instead of clashing 3-against-2.
    if (! lowerArt.empty())
    {
        const bool isLegatoRep = (lowerArt.find ("legato") != std::string::npos
                                  || lowerArt.find ("legrep") != std::string::npos
                                  || lowerArt.find ("leg slur") != std::string::npos);
        if (lowerArt.find ("triplet") != std::string::npos
            || lowerArt.find ("measured") != std::string::npos
            || (! isLegatoRep && lowerArt.find ("repetition") != std::string::npos))
        {
            needMs = std::max (needMs, 1.5 * beatMs);
        }
    }

    if (beatMs >= needMs)
        return NS::Quarter;
    if (2.0 * beatMs >= needMs)
        return NS::Half;
    return NS::Whole;
}

DemonstratorCatalog::LoadStats DemonstratorCatalog::loadFromInputs (
    const std::vector<juce::File>& inputs,
    const std::string&             filterSubstring,
    const std::vector<DemoRole>&   allowedRoles,
    ArticulationTier               tier)
{
    pool.clear();
    LoadStats stats;

    // Collect deduplicated batch_plan.yaml files
    std::vector<juce::File> planFiles;
    std::set<std::string>   seenPaths;

    for (const auto& in : inputs)
    {
        juce::File candidate;
        if (in.isDirectory())
            candidate = in.getChildFile ("batch_plan.yaml");
        else if (in.existsAsFile())
            candidate = in;

        if (! candidate.existsAsFile())
        {
            stats.warnings.push_back ("No batch_plan.yaml found at: " + in.getFullPathName().toStdString());
            continue;
        }
        const auto canon = candidate.getFullPathName().toStdString();
        if (seenPaths.insert (canon).second)
            planFiles.push_back (candidate);
    }

    for (const auto& planFile : planFiles)
    {
        ++stats.plansScanned;
        schemas::BatchPlan plan;
        try
        {
            plan = schemas::loadBatchPlan (planFile);
        }
        catch (const std::exception& e)
        {
            stats.warnings.push_back ("Failed to load " + planFile.getFullPathName().toStdString()
                                      + ": " + e.what());
            continue;
        }

        const auto planDir    = planFile.getParentDirectory();
        const auto outputRoot = plan.outputRoot.empty()
                                    ? planDir
                                    : resolvePath (plan.outputRoot, planDir);

        for (const auto& inst : plan.instruments)
        {
            if (inst.status == schemas::BatchItemStatus::Skipped
                || inst.status == schemas::BatchItemStatus::NeedsPrep)
                continue;

            const auto projDir = resolvePath (inst.projectDir, outputRoot);
            if (! projDir.getChildFile ("project.yaml").existsAsFile())
                continue;

            std::optional<project::Project> proj;
            try
            {
                proj.emplace (project::ProjectIO::load (projDir));
            }
            catch (const std::exception& e)
            {
                stats.warnings.push_back ("Failed to load project " + projDir.getFullPathName().toStdString()
                                          + ": " + e.what());
                continue;
            }

            // Locate latest run directory
            juce::File runDir;
            if (! inst.lastRunDir.empty())
                runDir = resolvePath (inst.lastRunDir, projDir);
            if (! runDir.isDirectory() && ! proj->data().lastRunDir.empty())
                runDir = resolvePath (proj->data().lastRunDir, projDir);
            if (! runDir.isDirectory())
                continue;

            const auto manifestFile = runDir.getChildFile ("manifest.yaml");
            if (! manifestFile.existsAsFile())
                continue;

            schemas::Manifest manifest;
            try
            {
                manifest = io::YamlIO::load (manifestFile).as<schemas::Manifest>();
            }
            catch (...)
            {
                continue;
            }

            // Load latest_summary.yaml (or runDir/summary.yaml) for layer-aware delays
            schemas::InstrumentSummary instSummary;
            const auto latestSummaryFile = projDir.getChildFile ("latest_summary.yaml");
            const auto runSummaryFile    = runDir.getChildFile ("summary.yaml");
            try
            {
                if (latestSummaryFile.existsAsFile())
                    instSummary = schemas::loadInstrumentSummary (latestSummaryFile);
                else if (runSummaryFile.existsAsFile())
                    instSummary = schemas::loadInstrumentSummary (runSummaryFile);
            }
            catch (...)
            {
                // Non-fatal: fallback to articulation YAML delays
            }

            // Index summaries by (name, typeLabel)
            std::map<std::pair<std::string, std::string>, schemas::ArticulationSummary> summaryMap;
            for (const auto& s : instSummary.articulations)
                summaryMap[{ s.name, s.typeLabel }] = s;

            // Group completed manifest cells by articulation key prefix
            std::map<std::string, std::vector<RecordedCellRef>> cellsByArtKey;
            for (const auto& mc : manifest.cells)
            {
                if (mc.status != schemas::CellStatus::Done)
                    continue;
                const auto sep = mc.cellId.find ("__");
                if (sep == std::string::npos)
                    continue;
                const std::string artKey = mc.cellId.substr (0, sep);

                RecordedCellRef ref;
                if (! parseCellIdFields (mc.cellId, ref))
                    continue;
                ref.wavFile      = resolvePath (mc.audioPath, runDir);
                ref.featuresFile = resolvePath (mc.featuresPath, runDir);
                if (! ref.wavFile.existsAsFile())
                    continue;

                cellsByArtKey[artKey].push_back (std::move (ref));
            }

            bool loadedAnyForInst = false;
            for (const auto& artFile : proj->articulationFiles())
            {
                if (! artFile.existsAsFile())
                    continue;
                schemas::Articulation art;
                try
                {
                    art = io::YamlIO::load (artFile).as<schemas::Articulation>();
                }
                catch (...)
                {
                    continue;
                }
                const auto artKey = measure::sanitiseArticulationKey (art.name);
                const auto it = cellsByArtKey.find (artKey);
                if (it == cellsByArtKey.end() || it->second.empty())
                    continue;

                const std::string instLabel = inst.instrument.empty() ? proj->data().name : inst.instrument;
                if (! filterSubstring.empty())
                {
                    const juce::String haystack =
                        juce::String::fromUTF8 ((inst.library.empty() ? plan.name : inst.library).c_str())
                        + " " + juce::String::fromUTF8 (instLabel.c_str())
                        + " " + juce::String::fromUTF8 (art.name.c_str());
                    if (! haystack.containsIgnoreCase (juce::String::fromUTF8 (filterSubstring.c_str())))
                        continue;
                }

                if (tier != ArticulationTier::All)
                {
                    const bool core = isCoreArticulation (instLabel, art.name, art.type);
                    if (tier == ArticulationTier::Core && ! core)
                        continue;
                    if (tier == ArticulationTier::Specialized && core)
                        continue;
                }

                auto roleAllowed = [&] (DemoRole r) noexcept
                {
                    if (allowedRoles.empty())
                        return true;
                    return std::find (allowedRoles.begin(), allowedRoles.end(), r) != allowedRoles.end();
                };

                auto makeBaseEntry = [&] (DemoRole role, const std::string& typeLabel)
                {
                    ArticulationPoolEntry e;
                    e.library         = inst.library.empty() ? plan.name : inst.library;
                    e.instrument      = inst.instrument.empty() ? proj->data().name : inst.instrument;
                    e.instrumentId    = inst.id;
                    e.batchPlanFile   = planFile;
                    e.projectDir      = projDir;
                    e.runDir          = runDir;
                    e.batchInstrument = inst;
                    e.articulation    = art;
                    e.role            = role;
                    e.cells           = it->second;

                    if (const auto sit = summaryMap.find ({ art.name, typeLabel }); sit != summaryMap.end())
                        e.summary = sit->second;
                    else if (const auto sit2 = summaryMap.find ({ art.name, "" }); sit2 != summaryMap.end())
                        e.summary = sit2->second;

                    return e;
                };

                if (art.type == schemas::ArticulationType::Legato)
                {
                    if (roleAllowed (DemoRole::LegatoAttack))
                    {
                        auto attackEntry = makeBaseEntry (DemoRole::LegatoAttack, "Legato Attack");
                        stats.totalCells += static_cast<int> (attackEntry.cells.size());
                        pool.push_back (std::move (attackEntry));
                        loadedAnyForInst = true;
                    }
                    if (roleAllowed (DemoRole::LegatoTransition))
                    {
                        auto transEntry = makeBaseEntry (DemoRole::LegatoTransition, "Legato Transition");
                        if (const auto ait = summaryMap.find ({ art.name, "Legato Attack" }); ait != summaryMap.end())
                            transEntry.attackSummary = ait->second;
                        stats.totalCells += static_cast<int> (transEntry.cells.size());
                        pool.push_back (std::move (transEntry));
                        loadedAnyForInst = true;
                    }
                }
                else if (art.type == schemas::ArticulationType::Short)
                {
                    if (roleAllowed (DemoRole::Short))
                    {
                        auto e = makeBaseEntry (DemoRole::Short, "");
                        stats.totalCells += static_cast<int> (e.cells.size());
                        pool.push_back (std::move (e));
                        loadedAnyForInst = true;
                    }
                }
                else
                {
                    if (roleAllowed (DemoRole::Sustain))
                    {
                        auto e = makeBaseEntry (DemoRole::Sustain, "");
                        stats.totalCells += static_cast<int> (e.cells.size());
                        pool.push_back (std::move (e));
                        loadedAnyForInst = true;
                    }
                }
            }

            if (loadedAnyForInst)
                ++stats.instrumentsLoaded;
        }
    }

    stats.poolEntries = static_cast<int> (pool.size());
    return stats;
}

DemoTuple DemonstratorCatalog::sampleRandom (std::mt19937_64& rng, double bpm) const
{
    jassert (! pool.empty());
    std::uniform_int_distribution<std::size_t> poolDist (0, pool.size() - 1);
    const std::size_t idx = poolDist (rng);
    const auto& entry = pool[idx];

    std::uniform_int_distribution<std::size_t> cellDist (0, entry.cells.size() - 1);
    const auto& cell = entry.cells[cellDist (rng)];

    DemoTuple t;
    t.poolIndex       = idx;
    t.library         = entry.library;
    t.instrument      = entry.instrument;
    t.instrumentId    = entry.instrumentId;
    t.batchPlanFile   = entry.batchPlanFile;
    t.projectDir      = entry.projectDir;
    t.runDir          = entry.runDir;
    t.batchInstrument = entry.batchInstrument;
    t.articulation    = entry.articulation;
    t.role            = entry.role;
    t.summary         = entry.summary;

    t.cellId          = cell.cellId;
    t.wavFile         = cell.wavFile;
    t.featuresFile    = cell.featuresFile;
    t.velocity        = cell.velocity;
    t.cc1             = cell.cc1;
    t.cc11            = cell.cc11;
    t.pitch           = cell.pitch;
    t.startPitch      = cell.startPitch;
    if (cell.startPitch.has_value())
    {
        t.legatoInterval = std::abs (cell.pitch - *cell.startPitch);
        t.directionUp    = (cell.direction.has_value())
                               ? (*cell.direction != "down")
                               : (cell.pitch >= *cell.startPitch);
    }

    const auto layerRes = resolveLayerAwareDelayMs (
        entry.summary, entry.articulation, entry.role, t.velocity, t.cc1);
    t.aggregatedDelayMs = layerRes.delayMs;
    t.layerLabel        = layerRes.layerLabel;

    if (entry.role == DemoRole::LegatoTransition)
    {
        if (entry.attackSummary.has_value())
        {
            t.aggregatedAttackDelayMs = resolveLayerAwareDelayMs (
                *entry.attackSummary, entry.articulation, DemoRole::LegatoAttack, t.velocity, t.cc1).delayMs;
        }
        else if (entry.articulation.recommendedAttackDelayMs.has_value())
        {
            t.aggregatedAttackDelayMs = std::abs (static_cast<double> (*entry.articulation.recommendedAttackDelayMs));
        }
        else
        {
            t.aggregatedAttackDelayMs = t.aggregatedDelayMs;
        }
    }
    else
    {
        t.aggregatedAttackDelayMs = t.aggregatedDelayMs;
    }

    const double shortBodyMs = (t.role == DemoRole::Short)
                                   ? measureWavActiveBodyMs (t.wavFile)
                                   : 0.0;
    t.noteSpeed = chooseSmartNoteSpeed (
        t.aggregatedDelayMs, t.role, bpm, shortBodyMs, t.articulation.name, t.instrument);
    return t;
}

std::vector<DemoTuple> DemonstratorCatalog::sampleBatch (
    std::mt19937_64& rng, int count, double bpm) const
{
    std::vector<DemoTuple> out;
    if (pool.empty() || count <= 0)
        return out;
    out.reserve (static_cast<std::size_t> (count));
    for (int i = 0; i < count; ++i)
        out.push_back (sampleRandom (rng, bpm));
    return out;
}

void DemoHistory::push (DemoTuple tuple)
{
    if (! items.empty() && cursor + 1 < items.size())
        items.erase (items.begin() + static_cast<std::ptrdiff_t> (cursor + 1), items.end());

    items.push_back (std::move (tuple));
    while (items.size() > kMaxBackSteps + 1)
    {
        items.pop_front();
        ++baseNumber;
    }

    cursor = items.size() - 1;
}

const DemoTuple& DemoHistory::goBack()
{
    if (canGoBack())
        --cursor;
    return items[cursor];
}

const DemoTuple& DemoHistory::goForward()
{
    if (canGoForward())
        ++cursor;
    return items[cursor];
}

juce::File reviewArtifactsDir (const juce::File& reviewFile)
{
    const auto baseName = reviewFile.getFileNameWithoutExtension();
    const auto dirName  = baseName.isNotEmpty() ? (baseName + "_artifacts") : juce::String ("to_review_artifacts");
    return reviewFile.getParentDirectory().getChildFile (dirName);
}

std::string makeReviewArtifactStem (const DemoTuple& tuple)
{
    auto sanitise = [] (const std::string& s, std::size_t maxLen)
    {
        std::string out;
        out.reserve (std::min (s.size(), maxLen));
        bool lastUnderscore = false;
        for (const char rawCh : s)
        {
            const auto ch = static_cast<unsigned char> (rawCh);
            if (out.size() >= maxLen)
                break;
            if (std::isalnum (ch))
            {
                out.push_back (static_cast<char> (std::tolower (ch)));
                lastUnderscore = false;
            }
            else if (! lastUnderscore && ! out.empty())
            {
                out.push_back ('_');
                lastUnderscore = true;
            }
        }
        while (! out.empty() && out.back() == '_')
            out.pop_back();
        return out.empty() ? std::string ("item") : out;
    };

    const auto now  = juce::Time::getCurrentTime();
    const auto ts   = now.formatted ("%Y%m%d-%H%M%S").toStdString();
    const auto inst = sanitise (tuple.instrument, 36);
    const auto art  = sanitise (tuple.articulation.name, 36);
    return ts + "_" + inst + "_" + art;
}

bool writeWavFile24Bit (const juce::File&               dest,
                        const juce::AudioBuffer<float>& buffer,
                        double                          sampleRate,
                        std::string&                    outError)
{
    if (buffer.getNumChannels() <= 0 || buffer.getNumSamples() <= 0 || sampleRate <= 0.0)
    {
        outError = "Cannot write empty audio buffer to WAV.";
        return false;
    }

    dest.getParentDirectory().createDirectory();
    if (dest.existsAsFile())
        dest.deleteFile();

    std::unique_ptr<juce::OutputStream> stream (dest.createOutputStream());
    if (stream == nullptr)
    {
        outError = "Could not open WAV file for writing: " + dest.getFullPathName().toStdString();
        return false;
    }

    juce::WavAudioFormat wavFormat;
    const auto options = juce::AudioFormatWriterOptions()
                             .withSampleRate (sampleRate)
                             .withNumChannels (buffer.getNumChannels())
                             .withBitsPerSample (24);
    std::unique_ptr<juce::AudioFormatWriter> writer (wavFormat.createWriterFor (stream, options));
    if (writer == nullptr)
    {
        outError = "Failed to initialize WAV writer for: " + dest.getFullPathName().toStdString();
        return false;
    }

    if (! writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples()))
    {
        outError = "Failed while writing WAV samples to: " + dest.getFullPathName().toStdString();
        return false;
    }
    return true;
}

bool appendReviewRecord (const juce::File&      reviewFile,
                         const DemoTuple&       tuple,
                         DemoMode               mode,
                         double                 activeDelayMs,
                         const std::string&     clickSourceLabel,
                         const std::string&     comment,
                         std::string&           outError,
                         const ReviewArtifacts& artifacts)
{
    try
    {
        YAML::Node root (YAML::NodeType::Sequence);
        if (reviewFile.existsAsFile() && reviewFile.getSize() > 0)
        {
            const auto existing = io::YamlIO::load (reviewFile);
            if (existing.IsSequence())
                root = existing;
            else if (existing.IsMap() && existing["items"] && existing["items"].IsSequence())
                root = existing["items"];
        }

        YAML::Node entry (YAML::NodeType::Map);
        entry["timestamp_utc"]      = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
        entry["mode"]               = (mode == DemoMode::CellViewer) ? "cell_viewer" : "scale_audition";
        entry["library"]            = tuple.library;
        entry["instrument"]         = tuple.instrument;
        entry["instrument_id"]      = tuple.instrumentId;
        entry["articulation"]       = tuple.articulation.name;
        entry["role"]               = toString (tuple.role);
        entry["cell_id"]            = tuple.cellId;
        entry["velocity"]           = tuple.velocity;
        entry["cc1"]                = tuple.cc1;
        entry["cc11"]               = tuple.cc11;
        entry["pitch"]              = tuple.pitch;
        entry["pitch_name"]         = midiNoteName (tuple.pitch);
        if (tuple.startPitch.has_value())
            entry["start_pitch"]    = *tuple.startPitch;
        if (tuple.legatoInterval.has_value())
        {
            entry["legato_interval"]  = *tuple.legatoInterval;
            entry["legato_direction"] = tuple.directionUp ? "up" : "down";
        }
        entry["layer"]              = tuple.layerLabel;
        entry["applied_delay_ms"]   = activeDelayMs;
        entry["aggregated_delay_ms"] = tuple.aggregatedDelayMs;
        if (tuple.cellDetectedDelayMs.has_value())
            entry["cell_detected_delay_ms"] = *tuple.cellDetectedDelayMs;
        entry["click_source"]       = clickSourceLabel;
        entry["project_dir"]        = tuple.projectDir.getFullPathName().toStdString();
        entry["wav_path"]           = tuple.wavFile.getFullPathName().toStdString();
        if (artifacts.screenshotFile.existsAsFile())
            entry["screenshot_path"] = artifacts.screenshotFile.getFullPathName().toStdString();
        if (artifacts.renderedMixWavFile.existsAsFile())
            entry["rendered_mix_wav_path"] = artifacts.renderedMixWavFile.getFullPathName().toStdString();
        if (artifacts.renderedDryWavFile.existsAsFile())
            entry["rendered_dry_wav_path"] = artifacts.renderedDryWavFile.getFullPathName().toStdString();
        entry["comment"]            = comment;

        root.push_back (entry);
        io::YamlIO::saveAtomic (reviewFile, root);
        return true;
    }
    catch (const std::exception& e)
    {
        outError = e.what();
        return false;
    }
}

bool saveTimingVerdictRecord (const juce::File&  ratingsFile,
                              const DemoTuple&   tuple,
                              DemoMode           mode,
                              double             activeDelayMs,
                              const std::string& clickSourceLabel,
                              TimingVerdict      verdict,
                              std::string&       outError)
{
    try
    {
        const std::string modeStr = (mode == DemoMode::CellViewer) ? "cell_viewer" : "scale_audition";
        const std::string projStr = tuple.projectDir.getFullPathName().toStdString();
        const std::string roleStr = toString (tuple.role);

        YAML::Node existingSeq (YAML::NodeType::Sequence);
        if (ratingsFile.existsAsFile() && ratingsFile.getSize() > 0)
        {
            const auto loaded = io::YamlIO::load (ratingsFile);
            if (loaded.IsSequence())
                existingSeq = loaded;
        }

        auto matchesTuple = [&] (const YAML::Node& n) -> bool
        {
            if (! n.IsMap())
                return false;
            auto eq = [&] (const char* k, const std::string& v) -> bool
            {
                return n[k] && n[k].IsScalar() && n[k].as<std::string>() == v;
            };
            return eq ("mode", modeStr)
                   && eq ("project_dir", projStr)
                   && eq ("articulation", tuple.articulation.name)
                   && eq ("role", roleStr)
                   && eq ("cell_id", tuple.cellId)
                   && eq ("click_source", clickSourceLabel);
        };

        YAML::Node outSeq (YAML::NodeType::Sequence);
        for (const auto& item : existingSeq)
        {
            if (! matchesTuple (item))
                outSeq.push_back (item);
        }

        if (verdict != TimingVerdict::None)
        {
            YAML::Node entry (YAML::NodeType::Map);
            entry["timestamp_utc"]       = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
            entry["verdict"]             = toString (verdict);
            entry["mode"]                = modeStr;
            entry["library"]             = tuple.library;
            entry["instrument"]          = tuple.instrument;
            entry["instrument_id"]       = tuple.instrumentId;
            entry["articulation"]        = tuple.articulation.name;
            entry["role"]                = roleStr;
            if (! tuple.summary.detector.empty())
                entry["detector"]        = tuple.summary.detector;
            entry["cell_id"]             = tuple.cellId;
            entry["velocity"]            = tuple.velocity;
            entry["cc1"]                 = tuple.cc1;
            entry["cc11"]                = tuple.cc11;
            entry["pitch"]               = tuple.pitch;
            entry["pitch_name"]          = midiNoteName (tuple.pitch);
            if (tuple.startPitch.has_value())
                entry["start_pitch"]     = *tuple.startPitch;
            if (tuple.legatoInterval.has_value())
            {
                entry["legato_interval"]  = *tuple.legatoInterval;
                entry["legato_direction"] = tuple.directionUp ? "up" : "down";
            }
            entry["layer"]               = tuple.layerLabel;
            entry["applied_delay_ms"]    = activeDelayMs;
            entry["aggregated_delay_ms"] = tuple.aggregatedDelayMs;
            if (tuple.cellDetectedDelayMs.has_value())
                entry["cell_detected_delay_ms"] = *tuple.cellDetectedDelayMs;
            entry["click_source"]        = clickSourceLabel;
            entry["project_dir"]         = projStr;
            entry["wav_path"]            = tuple.wavFile.getFullPathName().toStdString();

            outSeq.push_back (entry);
        }

        io::YamlIO::saveAtomic (ratingsFile, outSeq);
        return true;
    }
    catch (const std::exception& e)
    {
        outError = e.what();
        return false;
    }
}

}  // namespace vstdelayest::demonstrator
