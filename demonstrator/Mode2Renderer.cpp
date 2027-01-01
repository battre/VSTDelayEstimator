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
#include "Mode2Renderer.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "audition/AuditionEngine.h"
#include "audition/PhraseBuilder.h"
#include "hosting/HostedPluginManager.h"
#include "hosting/KontaktNkiLoader.h"
#include "hosting/NksPresetLoader.h"
#include "hosting/OpusPresetLoader.h"
#include "hosting/VstPresetLoader.h"
#include "measure/OfflineRenderer.h"
#include "project/PluginLoader.h"
#include "project/ProjectIO.h"

namespace vstdelayest::demonstrator
{

namespace
{

constexpr int kRenderBlockSize = 256;

juce::File resolveRel (const std::string& raw, const juce::File& baseDir)
{
    if (raw.empty())
        return {};
    const juce::String s (raw);
    if (juce::File::isAbsolutePath (s))
        return juce::File (s);
    return baseDir.getChildFile (s);
}

struct LoadedPluginHandle
{
    std::uint32_t id { 0 };
    std::string   error;
};

/** Load the plugin + patch for @a tuple into @a manager.
 *  Prefers saved project patch (fast & headless) except for opus_oib where
 *  loading the .oib directly guarantees disable_reverb is applied cleanly. */
LoadedPluginHandle loadPluginForTuple (const DemoTuple&              tuple,
                                       hosting::HostedPluginManager& manager)
{
    LoadedPluginHandle out;
    const auto planDir = tuple.batchPlanFile.getParentDirectory();
    const auto& inst   = tuple.batchInstrument;

    std::optional<project::Project> proj;
    try
    {
        proj.emplace (project::ProjectIO::load (tuple.projectDir));
    }
    catch (const std::exception& e)
    {
        out.error = std::string ("ProjectIO::load failed: ") + e.what();
        return out;
    }

    auto loadByDesc = [&] () -> std::uint32_t
    {
        if (inst.pluginPath.empty())
            return 0;
        juce::PluginDescription desc;
        desc.name             = juce::String (inst.pluginName.empty() ? inst.id : inst.pluginName);
        desc.pluginFormatName = juce::String (inst.pluginFormat.empty() ? std::string ("VST3") : inst.pluginFormat);
        desc.fileOrIdentifier = juce::String (inst.pluginPath);
        return manager.loadPlugin (desc);
    };

    // 1. Opus .oib loader
    if (inst.loader == schemas::BatchLoaderType::OpusOib && ! inst.patchPath.empty())
    {
        const auto oibFile = resolveRel (inst.patchPath, planDir);
        hosting::VstPresetData presetData;
        hosting::OpusOibOptions opts;
        opts.disableReverb = inst.disableReverb;
        std::string err;
        if (hosting::loadOpusOibFile (oibFile, presetData, err))
        {
            if (proj->hasPlugin())
            {
                auto r = project::PluginLoader::restorePluginAndPatch (*proj, manager, false);
                out.id = r.pluginId;
            }
            if (out.id == 0)
                out.id = loadByDesc();

            if (out.id != 0)
            {
                if (auto* p = manager.getPluginInstance (out.id))
                {
                    if (hosting::applyVstPresetToPlugin (*p, presetData, err))
                    {
                        hosting::KontaktNkiLoader::pumpDispatchLoopUntil (400);
                        return out;
                    }
                }
                manager.unloadPlugin (out.id);
                out.id = 0;
            }
        }
        out.error = "Opus .oib load failed: " + err;
        return out;
    }

    // 2. Try saved project plugin + patch first (covers saved_patch and previously-saved Kontakt/SINE/etc.)
    if (proj->hasPlugin())
    {
        auto r = project::PluginLoader::restorePluginAndPatch (*proj, manager, false);
        if (r.pluginLoaded && r.pluginId != 0 && r.patchApplied)
        {
            out.id = r.pluginId;
            hosting::KontaktNkiLoader::pumpDispatchLoopUntil (300);
            return out;
        }
        if (r.pluginId != 0)
            manager.unloadPlugin (r.pluginId);
    }

    // 3. VST3 .vstpreset
    if (inst.loader == schemas::BatchLoaderType::VstPreset && ! inst.patchPath.empty())
    {
        const auto presetFile = resolveRel (inst.patchPath, planDir);
        hosting::VstPresetData presetData;
        std::string err;
        if (! hosting::loadVstPresetFile (presetFile, presetData, err))
        {
            out.error = "loadVstPresetFile failed: " + err;
            return out;
        }
        out.id = loadByDesc();
        if (out.id == 0)
        {
            out.error = "Failed to load plugin for vstpreset";
            return out;
        }
        if (auto* p = manager.getPluginInstance (out.id);
            p == nullptr || ! hosting::applyVstPresetToPlugin (*p, presetData, err))
        {
            manager.unloadPlugin (out.id);
            out.id = 0;
            out.error = "applyVstPresetToPlugin failed: " + err;
            return out;
        }
        hosting::KontaktNkiLoader::pumpDispatchLoopUntil (300);
        return out;
    }

    // 4. Kontakt .nksn/.nksf headless OR .nki DnD
    if (inst.loader == schemas::BatchLoaderType::KontaktNkiDnd && ! inst.patchPath.empty())
    {
        const auto patchFile = resolveRel (inst.patchPath, planDir);
        out.id = loadByDesc();
        if (out.id == 0)
        {
            out.error = "Failed to load Kontakt plugin";
            return out;
        }
        auto* plugin = manager.getPluginInstance (out.id);
        if (plugin == nullptr)
        {
            manager.unloadPlugin (out.id);
            out.id = 0;
            out.error = "Kontakt instance null";
            return out;
        }

        const auto ext = patchFile.getFileExtension().toLowerCase();
        if (ext == ".nksn" || ext == ".nksf")
        {
            hosting::NksPresetData nks;
            std::string err;
            if (! hosting::loadNksPresetFile (patchFile, nks, err)
                || ! hosting::applyNksPresetToPlugin (*plugin, nks, err))
            {
                manager.unloadPlugin (out.id);
                out.id = 0;
                out.error = "NKS load failed: " + err;
                return out;
            }
            hosting::KontaktNkiLoader::pumpDispatchLoopUntil (400);
            return out;
        }

        // macOS synthetic DnD into temporary editor window
        if (hosting::KontaktNkiLoader::isSyntheticDropSupported())
        {
            auto editor = std::unique_ptr<juce::AudioProcessorEditor> (plugin->createEditorAndMakeActive());
            if (editor != nullptr)
            {
                auto win = std::make_unique<juce::DocumentWindow> (
                    "Loading Kontakt Patch...", juce::Colours::black, 0);
                win->setUsingNativeTitleBar (false);
                win->setContentNonOwned (editor.get(), true);
                win->setTopLeftPosition (40, 40);
                win->setVisible (true);
                hosting::KontaktNkiLoader::pumpDispatchLoopUntil (600);

                bool dropOk = false;
                for (int attempt = 0; attempt < 15 && ! dropOk; ++attempt)
                {
                    dropOk = hosting::KontaktNkiLoader::trySyntheticDrop (editor.get(), patchFile);
                    if (! dropOk)
                        hosting::KontaktNkiLoader::pumpDispatchLoopUntil (250);
                }
                if (dropOk)
                    hosting::KontaktNkiLoader::pumpDispatchLoopUntil (1200);

                if (dropOk && ! inst.snapshotPath.empty())
                {
                    const auto snapFile = resolveRel (inst.snapshotPath, planDir);
                    if (snapFile.existsAsFile())
                    {
                        bool snapOk = false;
                        for (int attempt = 0; attempt < 10 && ! snapOk; ++attempt)
                        {
                            snapOk = hosting::KontaktNkiLoader::trySyntheticDrop (editor.get(), snapFile);
                            if (! snapOk)
                                hosting::KontaktNkiLoader::pumpDispatchLoopUntil (250);
                        }
                        if (snapOk)
                            hosting::KontaktNkiLoader::pumpDispatchLoopUntil (800);
                    }
                }

                win->clearContentComponent();
                win->setVisible (false);
                editor.reset();
                win.reset();
                hosting::KontaktNkiLoader::pumpDispatchLoopUntil (200);

                if (dropOk)
                    return out;
            }
        }

        manager.unloadPlugin (out.id);
        out.id = 0;
        out.error = "Kontakt patch load failed for " + patchFile.getFileName().toStdString();
        return out;
    }

    out.error = "No usable patch loader for " + tuple.instrument;
    return out;
}

/** Poll a brief discarded probe note until @a plugin produces audible output
 *  (> -60 dBFS) so async-streaming samplers (Kontakt Full Ensemble, SINE, Opus)
 *  have finished loading samples from disk before Bar 1 Beat 1 renders. */
void waitForPluginSamplesReady (juce::AudioPluginInstance& plugin,
                                const DemoTuple&           probeTuple,
                                double                     sampleRate)
{
    plugin.setNonRealtime (true);
    plugin.prepareToPlay (sampleRate, kRenderBlockSize);

    const int chCount = std::max (2, plugin.getTotalNumOutputChannels());
    juce::AudioBuffer<float> buf (chCount, kRenderBlockSize);
    const int scaleRoot = audition::defaultScaleRoot (probeTuple.articulation.range);
    static constexpr int kScaleOffsets[8] = { 0, 2, 4, 5, 7, 9, 11, 12 };
    std::vector<int> probeNotes;
    probeNotes.reserve (8);
    for (int off : kScaleOffsets)
        probeNotes.push_back (std::clamp (scaleRoot + off, 0, 127));

    // Emit prefix + CC1/CC11 once so the probe articulation is active
    {
        juce::MidiBuffer initMidi;
        std::vector<std::pair<int, juce::MidiMessage>> noteOffs;
        if (probeTuple.cc1 >= 0)
            initMidi.addEvent (juce::MidiMessage::controllerEvent (1, 1, std::clamp (probeTuple.cc1, 0, 127)), 0);
        if (probeTuple.cc11 >= 0)
            initMidi.addEvent (juce::MidiMessage::controllerEvent (1, 11, std::clamp (probeTuple.cc11, 0, 127)), 1);
        for (const auto& ev : probeTuple.articulation.prefix.events)
        {
            std::visit ([&] (const auto& item)
            {
                using T = std::decay_t<decltype (item)>;
                const int ch = std::clamp (item.channel, 1, 16);
                if constexpr (std::is_same_v<T, schemas::NoteEvent>)
                {
                    const int n = std::clamp (item.note, 0, 127);
                    initMidi.addEvent (juce::MidiMessage::noteOn (ch, n,
                                                                  static_cast<juce::uint8> (std::clamp (item.velocity, 1, 127))), 2);
                    noteOffs.emplace_back (kRenderBlockSize, juce::MidiMessage::noteOff (ch, n));
                }
                else if constexpr (std::is_same_v<T, schemas::CcEvent>)
                    initMidi.addEvent (juce::MidiMessage::controllerEvent (ch, std::clamp (item.controller, 0, 127),
                                                                           std::clamp (item.value, 0, 127)), 2);
                else if constexpr (std::is_same_v<T, schemas::ProgramChangeEvent>)
                    initMidi.addEvent (juce::MidiMessage::programChange (ch, std::clamp (item.program, 0, 127)), 2);
            }, ev);
        }
        buf.clear();
        plugin.processBlock (buf, initMidi);
        if (! noteOffs.empty())
        {
            juce::MidiBuffer offMidi;
            for (const auto& [_, msg] : noteOffs)
                offMidi.addEvent (msg, 0);
            buf.clear();
            plugin.processBlock (buf, offMidi);
        }
        hosting::KontaktNkiLoader::pumpDispatchLoopUntil (150);
    }

    // Probe each of the 8 scale notes individually so Kontakt/SINE/Opus DFD
    // preload buffers are ready across the entire scale (not just the first
    // note that finishes loading) before Bar 1 Beat 1 renders.
    const int noteBlocks = std::max (4, static_cast<int> (std::ceil (0.12 * sampleRate / kRenderBlockSize)));
    std::vector<bool> noteReady (probeNotes.size(), false);
    for (int attempt = 0; attempt < 25; ++attempt)
    {
        bool allReady = true;
        for (std::size_t idx = 0; idx < probeNotes.size(); ++idx)
        {
            if (noteReady[idx])
                continue;
            const int n = probeNotes[idx];
            float peak = 0.0f;
            for (int b = 0; b < noteBlocks; ++b)
            {
                juce::MidiBuffer m;
                if (b == 0)
                    m.addEvent (juce::MidiMessage::noteOn (1, n, static_cast<juce::uint8> (80)), 0);
                else if (b == noteBlocks / 2)
                    m.addEvent (juce::MidiMessage::noteOff (1, n), 0);
                buf.clear();
                plugin.processBlock (buf, m);
                for (int c = 0; c < std::min (2, chCount); ++c)
                    peak = std::max (peak, buf.getMagnitude (c, 0, kRenderBlockSize));
            }
            if (peak >= 0.00056f)  // >= -65 dBFS (covers pp CC1 layers like CC1=16)
                noteReady[idx] = true;
            else
                allReady = false;
        }
        if (allReady)
            break;
        hosting::KontaktNkiLoader::pumpDispatchLoopUntil (250);
    }

    // Silence all probe notes and flush until quiet (< -70 dBFS for 50 ms, max 2.5 s)
    {
        juce::MidiBuffer off;
        for (int n : probeNotes)
            off.addEvent (juce::MidiMessage::noteOff (1, n), 0);
        for (int ch = 1; ch <= 16; ++ch)
        {
            off.addEvent (juce::MidiMessage::allNotesOff (ch), 1);
            off.addEvent (juce::MidiMessage::allSoundOff (ch), 2);
        }
        buf.clear();
        plugin.processBlock (buf, off);

        const int maxFlush   = std::max (4, static_cast<int> (std::ceil (2.5 * sampleRate / kRenderBlockSize)));
        const int quietNeed  = std::max (2, static_cast<int> (std::ceil (0.05 * sampleRate / kRenderBlockSize)));
        int quiet = 0;
        juce::MidiBuffer empty;
        for (int b = 0; b < maxFlush; ++b)
        {
            buf.clear();
            empty.clear();
            plugin.processBlock (buf, empty);
            float pk = 0.0f;
            for (int c = 0; c < std::min (2, chCount); ++c)
                pk = std::max (pk, buf.getMagnitude (c, 0, kRenderBlockSize));
            if (pk < 0.000316f)
            {
                if (++quiet >= quietNeed)
                    break;
            }
            else
            {
                quiet = 0;
            }
        }
        // Grace window so all 8 scale notes' DFD buffers finish streaming
        hosting::KontaktNkiLoader::pumpDispatchLoopUntil (500);
    }
}

RenderedScaleClip renderOneScale (const DemoTuple&         tuple,
                                  juce::AudioPluginInstance& plugin,
                                  double                   bpm,
                                  double                   sampleRate)
{
    RenderedScaleClip clip;
    clip.tuple      = tuple;
    clip.sampleRate = sampleRate;
    clip.bpm        = bpm;

    // Build phrase via PhraseBuilder
    audition::PhraseBuilderOptions opts;
    opts.noteSpeed     = tuple.noteSpeed;
    if (tuple.articulation.type == schemas::ArticulationType::Trill)
    {
        // 2-note Trill patches (e.g. CSS Trills) require pressing two notes
        // ~15 ms apart; play a 1-octave major scale up and down of trill pairs.
        opts.noteMode          = audition::PhraseBuilderOptions::NoteMode::Scale;
        opts.legatoInterval    = tuple.legatoInterval.value_or (
            (tuple.articulation.legato.has_value() && ! tuple.articulation.legato->intervals.empty())
                ? tuple.articulation.legato->intervals.front()
                : 2);
        opts.legatoDirectionUp = tuple.directionUp;
    }
    else
    {
        opts.noteMode = (tuple.role == DemoRole::LegatoTransition)
                            ? audition::PhraseBuilderOptions::NoteMode::ScaleLegato
                            : audition::PhraseBuilderOptions::NoteMode::Scale;
    }
    opts.scaleRootNote = audition::defaultScaleRoot (tuple.articulation.range);
    opts.velocity      = std::clamp (tuple.velocity, 1, 127);

    // Note 1 uses attack delay; Note 2 (for LegatoTransition) uses transition delay.
    // AuditionEngine delayMs is negative (earlier MIDI); note2DelayOffsetMs is signed delta.
    const double attackDelayMs     = -std::abs (tuple.aggregatedAttackDelayMs);
    const double transitionDelayMs = -std::abs (tuple.aggregatedDelayMs);
    if (tuple.role == DemoRole::LegatoTransition)
        opts.note2DelayOffsetMs = transitionDelayMs - attackDelayMs;

    auto phrase = audition::buildPhrase (tuple.articulation, opts);

    // Prepare plugin for offline block rendering (avoid redundant prepareToPlay
    // calls on already-prepared Kontakt/SINE instances which can reset DFD state).
    plugin.setNonRealtime (true);
    if (std::abs (plugin.getSampleRate() - sampleRate) > 0.5
        || plugin.getBlockSize() != kRenderBlockSize)
    {
        plugin.prepareToPlay (sampleRate, kRenderBlockSize);
    }

    // Emit panic + CC1/CC11 + articulation prefix/resetCcs and settle BEFORE
    // starting AuditionEngine, so sample 0 of clip.instrumentAudio / clip.clickAudio
    // aligns with exact beat 0 of the 4-beat count-in (no settleMs shift!).
    {
        const int warmCh = std::max (2, plugin.getTotalNumOutputChannels());
        juce::AudioBuffer<float> warmBuf (warmCh, kRenderBlockSize);
        juce::MidiBuffer initMidi;
        for (int ch = 1; ch <= 16; ++ch)
        {
            initMidi.addEvent (juce::MidiMessage::allNotesOff (ch), 0);
            initMidi.addEvent (juce::MidiMessage::allSoundOff (ch), 0);
            if (tuple.cc1 >= 0 && tuple.cc11 >= 0)
                initMidi.addEvent (juce::MidiMessage::allControllersOff (ch), 0);
        }
        if (tuple.cc1 >= 0)
            initMidi.addEvent (juce::MidiMessage::controllerEvent (1, 1, std::clamp (tuple.cc1, 0, 127)), 1);
        if (tuple.cc11 >= 0)
            initMidi.addEvent (juce::MidiMessage::controllerEvent (1, 11, std::clamp (tuple.cc11, 0, 127)), 2);

        for (const auto& rc : tuple.articulation.resetCcs)
            initMidi.addEvent (juce::MidiMessage::controllerEvent (
                1, std::clamp (rc.controller, 0, 127), std::clamp (rc.value, 0, 127)), 3);

        // Emit prefix events (keyswitch notes / CCs / program changes)
        std::vector<std::pair<int, juce::MidiMessage>> delayedNoteOffs;
        for (const auto& ev : tuple.articulation.prefix.events)
        {
            std::visit ([&] (const auto& item)
            {
                using T = std::decay_t<decltype (item)>;
                const int ch = std::clamp (item.channel, 1, 16);
                if constexpr (std::is_same_v<T, schemas::NoteEvent>)
                {
                    const int note = std::clamp (item.note, 0, 127);
                    const int vel  = std::clamp (item.velocity, 1, 127);
                    initMidi.addEvent (juce::MidiMessage::noteOn (ch, note, static_cast<juce::uint8> (vel)), 4);
                    const int durSamps = std::max (1, static_cast<int> (std::llround (
                        (static_cast<double> (std::max (10, item.durationMs)) / 1000.0) * sampleRate)));
                    delayedNoteOffs.emplace_back (durSamps, juce::MidiMessage::noteOff (ch, note));
                }
                else if constexpr (std::is_same_v<T, schemas::CcEvent>)
                {
                    initMidi.addEvent (juce::MidiMessage::controllerEvent (
                        ch, std::clamp (item.controller, 0, 127), std::clamp (item.value, 0, 127)), 4);
                }
                else if constexpr (std::is_same_v<T, schemas::ProgramChangeEvent>)
                {
                    initMidi.addEvent (juce::MidiMessage::programChange (
                        ch, std::clamp (item.program, 0, 127)), 4);
                }
            }, ev);
        }

        const double settleSec = std::max (0.25, (static_cast<double> (tuple.articulation.prefix.settleMs) + 150.0) * 0.001);
        const int settleTotal  = static_cast<int> (std::ceil (settleSec * sampleRate));
        int warmPos = 0;
        while (warmPos < settleTotal)
        {
            const int n = std::min (kRenderBlockSize, settleTotal - warmPos);
            warmBuf.setSize (warmCh, n, false, false, true);
            warmBuf.clear();
            juce::MidiBuffer blkMidi;
            if (warmPos == 0)
                blkMidi.swapWith (initMidi);
            for (const auto& [offS, msg] : delayedNoteOffs)
            {
                if (offS >= warmPos && offS < warmPos + n)
                    blkMidi.addEvent (msg, offS - warmPos);
            }
            if (! blkMidi.isEmpty())
                hosting::KontaktNkiLoader::drainPendingMessages (32);
            plugin.processBlock (warmBuf, blkMidi);
            warmPos += n;
        }
        // Fire 1 short discarded warm-up note ONLY for async-streaming samplers
        // (SINE Player) where lazy-switched articulations need a trigger to
        // finish preloading before Bar 1 Beat 1.  Skipping this for Kontakt /
        // Opus avoids long wave-motion/reverb warm-up tails leaking into count-in.
        const bool isSinePlayer =
            juce::String (tuple.batchInstrument.pluginName).containsIgnoreCase ("SINE");
        if (isSinePlayer)
        {
            const int warmNote = audition::defaultScaleRoot (tuple.articulation.range);
            juce::MidiBuffer trigMidi;
            trigMidi.addEvent (juce::MidiMessage::noteOn (1, warmNote, static_cast<juce::uint8> (80)), 0);
            warmBuf.setSize (warmCh, kRenderBlockSize, false, false, true);
            warmBuf.clear();
            plugin.processBlock (warmBuf, trigMidi);
            hosting::KontaktNkiLoader::pumpDispatchLoopUntil (250);

            juce::MidiBuffer offMidi;
            offMidi.addEvent (juce::MidiMessage::noteOff (1, warmNote), 0);
            for (int ch = 1; ch <= 16; ++ch)
            {
                offMidi.addEvent (juce::MidiMessage::allNotesOff (ch), 1);
                offMidi.addEvent (juce::MidiMessage::allSoundOff (ch), 2);
            }
            warmBuf.clear();
            plugin.processBlock (warmBuf, offMidi);

            // Flush residual warm-up tail until output stays below -70 dBFS
            // for 50 ms (capped at 5.0 s) so nothing leaks into the count-in.
            const int maxFlushBlocks   = std::max (4, static_cast<int> (std::ceil (5.0 * sampleRate / kRenderBlockSize)));
            const int quietBlocksNeed  = std::max (2, static_cast<int> (std::ceil (0.05 * sampleRate / kRenderBlockSize)));
            int quietBlocks = 0;
            juce::MidiBuffer empty;
            for (int b = 0; b < maxFlushBlocks; ++b)
            {
                warmBuf.clear();
                empty.clear();
                plugin.processBlock (warmBuf, empty);
                float blkPeak = 0.0f;
                for (int ch = 0; ch < std::min (2, warmCh); ++ch)
                    blkPeak = std::max (blkPeak, warmBuf.getMagnitude (ch, 0, kRenderBlockSize));
                if (blkPeak < 0.000316f)  // -70 dBFS
                {
                    if (++quietBlocks >= quietBlocksNeed)
                        break;
                }
                else
                {
                    quietBlocks = 0;
                }
            }
            hosting::KontaktNkiLoader::pumpDispatchLoopUntil (150);
        }
        else
        {
            hosting::KontaktNkiLoader::pumpDispatchLoopUntil (150);
        }
    }

    // Pass articulation with prefix/settle cleared to AuditionEngine so beat 0
    // of the 4-beat count-in starts at exact sample 0.
    auto engineArt = tuple.articulation;
    engineArt.prefix.events.clear();
    engineArt.prefix.settleMs = 0;
    engineArt.resetCcs.clear();

    audition::AuditionEngine engine;
    engine.setArticulation (engineArt);
    engine.setPhrase (phrase);
    engine.setBpm (bpm);
    engine.setDelayMs (attackDelayMs);
    engine.setCountInBeats (4);
    engine.setMonitorMode (audition::AuditionEngine::MonitorMode::Overlay);

    const double samplesPerBeat = (60.0 / bpm) * sampleRate;
    const int    countInSamples = static_cast<int> (std::llround (4.0 * samplesPerBeat));
    const int    phraseSamples  = static_cast<int> (std::llround (phrase.lengthBeats * samplesPerBeat));
    const int    pdcSamples     = std::max (0, plugin.getLatencySamples());
    const int    totalOut       = countInSamples + phraseSamples;
    const int    totalRender    = totalOut + pdcSamples;

    clip.countInSamples = countInSamples;
    clip.phraseSamples  = phraseSamples;
    clip.instrumentAudio.setSize (2, totalOut, false, true, true);
    clip.clickAudio.setSize (2, totalOut, false, true, true);

    // Attach synthetic playhead for tempo-synced libraries
    class SimplePlayHead final : public juce::AudioPlayHead
    {
    public:
        double bpm { 92.0 };
        double sampleRate { 48000.0 };
        std::int64_t samplePos { 0 };
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (true);
            info.setBpm (bpm);
            info.setTimeSignature (TimeSignature { 4, 4 });
            info.setTimeInSamples (samplePos);
            const double sec = static_cast<double> (samplePos) / sampleRate;
            info.setTimeInSeconds (sec);
            const double ppq = sec * (bpm / 60.0);
            info.setPpqPosition (ppq);
            info.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0);
            return info;
        }
    };
    SimplePlayHead playHead;
    playHead.bpm        = bpm;
    playHead.sampleRate = sampleRate;
    auto* prevPlayHead  = plugin.getPlayHead();
    plugin.setPlayHead (&playHead);

    engine.rewind();
    engine.play();

    const int numOutCh = std::max (2, plugin.getTotalNumOutputChannels());
    juce::AudioBuffer<float> pluginBlock (numOutCh, kRenderBlockSize);
    juce::AudioBuffer<float> clickBlock (2, kRenderBlockSize);
    juce::MidiBuffer         midiBlock;

    int activeNoteStart[128];
    std::fill (std::begin (activeNoteStart), std::end (activeNoteStart), -1);

    int rendered = 0;
    while (rendered < totalRender)
    {
        const int n = std::min (kRenderBlockSize, totalRender - rendered);
        pluginBlock.setSize (numOutCh, n, false, false, true);
        clickBlock.setSize (2, n, false, false, true);
        pluginBlock.clear();
        clickBlock.clear();
        midiBlock.clear();

        if (rendered < totalOut)
        {
            engine.processBlock (clickBlock, midiBlock, sampleRate);

            // Capture played MIDI note spans for the piano-roll overlay
            for (const auto meta : midiBlock)
            {
                const auto msg = meta.getMessage();
                const int evSample = std::clamp (rendered + meta.samplePosition, 0, totalOut);
                if (msg.isNoteOn())
                {
                    const int note = std::clamp (msg.getNoteNumber(), 0, 127);
                    if (activeNoteStart[note] >= 0)
                        clip.midiNotes.push_back ({ note, activeNoteStart[note], evSample });
                    activeNoteStart[note] = evSample;
                }
                else if (msg.isNoteOff())
                {
                    const int note = std::clamp (msg.getNoteNumber(), 0, 127);
                    if (activeNoteStart[note] >= 0)
                    {
                        clip.midiNotes.push_back ({ note, activeNoteStart[note], evSample });
                        activeNoteStart[note] = -1;
                    }
                }
            }
        }

        // Drain pending message-thread callbacks (required by Opus headless keyswitches)
        if (! midiBlock.isEmpty())
            hosting::KontaktNkiLoader::drainPendingMessages (32);

        playHead.samplePos = rendered;
        plugin.processBlock (pluginBlock, midiBlock);

        // Copy click into clip.clickAudio at [rendered, rendered + n)
        if (rendered < totalOut)
        {
            const int copyClick = std::min (n, totalOut - rendered);
            for (int ch = 0; ch < 2; ++ch)
                clip.clickAudio.copyFrom (ch, rendered, clickBlock, ch, 0, copyClick);
        }

        // Copy PDC-aligned plugin output into clip.instrumentAudio
        const int dstStart = rendered - pdcSamples;
        if (dstStart + n > 0 && dstStart < totalOut)
        {
            const int srcOff  = std::max (0, -dstStart);
            const int dstOff  = std::max (0, dstStart);
            const int copyLen = std::min (n - srcOff, totalOut - dstOff);
            if (copyLen > 0)
            {
                clip.instrumentAudio.copyFrom (0, dstOff, pluginBlock, 0, srcOff, copyLen);
                const int rCh = (pluginBlock.getNumChannels() > 1) ? 1 : 0;
                clip.instrumentAudio.copyFrom (1, dstOff, pluginBlock, rCh, srcOff, copyLen);
            }
        }

        rendered += n;
    }

    // Close any notes still held at the end of the clip
    for (int note = 0; note < 128; ++note)
    {
        if (activeNoteStart[note] >= 0)
            clip.midiNotes.push_back ({ note, activeNoteStart[note], totalOut });
    }

    // Flush notes off
    midiBlock.clear();
    for (int ch = 1; ch <= 16; ++ch)
    {
        midiBlock.addEvent (juce::MidiMessage::allNotesOff (ch), 0);
        midiBlock.addEvent (juce::MidiMessage::allSoundOff (ch), 0);
    }
    pluginBlock.clear();
    plugin.processBlock (pluginBlock, midiBlock);
    plugin.setPlayHead (prevPlayHead);

    // Guarantee complete silence during the count-in prior to Bar 1's pre-delay
    // window, with a short 20 ms fade-in at the unmute edge to avoid any hard click.
    const int preDelayGuard = static_cast<int> (std::ceil ((std::abs (attackDelayMs) + 50.0) * 0.001 * sampleRate));
    const int muteCountIn   = std::max (0, countInSamples - preDelayGuard);
    if (muteCountIn > 0)
    {
        clip.instrumentAudio.clear (0, muteCountIn);
        const int fadeLen = std::min (static_cast<int> (std::round (0.020 * sampleRate)),
                                      totalOut - muteCountIn);
        if (fadeLen > 0)
            clip.instrumentAudio.applyGainRamp (muteCountIn, fadeLen, 0.0f, 1.0f);
    }

    // Verify that audible sound was actually recorded after the count-in
    float renderedPeak = 0.0f;
    if (totalOut > countInSamples)
    {
        const int len = totalOut - countInSamples;
        for (int ch = 0; ch < 2; ++ch)
            renderedPeak = std::max (renderedPeak, clip.instrumentAudio.getMagnitude (ch, countInSamples, len));
    }

    if (renderedPeak < 0.000316f)  // < -70 dBFS
    {
        clip.ok           = false;
        clip.errorMessage = "Rendered audio is silent (< -70 dBFS)";
        return clip;
    }

    clip.ok = true;
    return clip;
}

/** Detect partial DFD sample-load dropouts where one or more full-length notes
 *  in the rendered scale are > 22 dB quieter than the clip's median note peak. */
bool hasNoteDropout (const RenderedScaleClip& clip)
{
    if (! clip.ok || clip.midiNotes.size() < 4
        || clip.tuple.articulation.type == schemas::ArticulationType::Trill)
        return false;

    const int total = clip.instrumentAudio.getNumSamples();
    const int minNoteSamples = static_cast<int> (std::llround (0.15 * clip.sampleRate));
    std::vector<float> notePeaks;
    notePeaks.reserve (clip.midiNotes.size());

    for (const auto& note : clip.midiNotes)
    {
        const int s0 = std::clamp (note.startSample, 0, total);
        const int s1 = std::clamp (note.endSample, 0, total);
        if (s1 - s0 < minNoteSamples)
            continue;  // skip loop-wrap slivers at the very right edge

        // Exclude the last 40 ms around noteOff so release-only triggers don't
        // mask a completely missing sustain body.
        const int bodyEnd = std::max (s0 + 1, s1 - static_cast<int> (std::llround (0.04 * clip.sampleRate)));
        float pk = 0.0f;
        for (int ch = 0; ch < std::min (2, clip.instrumentAudio.getNumChannels()); ++ch)
            pk = std::max (pk, clip.instrumentAudio.getMagnitude (ch, s0, bodyEnd - s0));
        notePeaks.push_back (pk);
    }

    if (notePeaks.size() < 4)
        return false;

    auto sorted = notePeaks;
    std::sort (sorted.begin(), sorted.end());
    const float medPeak = sorted[sorted.size() / 2];
    if (medPeak < 0.0005f)
        return false;

    // Any note > 22 dB below the median note peak indicates a DFD miss
    const float dropoutThreshold = medPeak * 0.08f;
    for (const float pk : notePeaks)
    {
        if (pk < dropoutThreshold)
            return true;
    }
    return false;
}

}  // namespace

std::vector<RenderedScaleClip> Mode2Renderer::renderBatch (
    const std::vector<DemoTuple>& tuples,
    double                        bpm,
    double                        sampleRate,
    std::atomic<bool>&            cancelFlag,
    const ProgressCallback&       onProgress)
{
    const int total = static_cast<int> (tuples.size());
    std::vector<RenderedScaleClip> results (tuples.size());

    // Group indices by projectDir so each plugin is loaded at most once per batch
    std::map<std::string, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < tuples.size(); ++i)
        groups[tuples[i].projectDir.getFullPathName().toStdString()].push_back (i);

    int done = 0;
    for (const auto& [projPath, indices] : groups)
    {
        if (cancelFlag.load (std::memory_order_acquire))
            break;

        const auto& firstTuple = tuples[indices.front()];
        if (onProgress)
        {
            onProgress (done, total,
                        "Loading " + firstTuple.library + " — " + firstTuple.instrument + "...");
            hosting::KontaktNkiLoader::pumpDispatchLoopUntil (20);
        }

        hosting::HostedPluginManager manager;
        manager.prepareToPlay (sampleRate, kRenderBlockSize);
        auto handle = loadPluginForTuple (firstTuple, manager);

        if (handle.id == 0)
        {
            for (const std::size_t idx : indices)
            {
                results[idx].tuple        = tuples[idx];
                results[idx].ok           = false;
                results[idx].errorMessage = handle.error;
                ++done;
            }
            continue;
        }

        auto* plugin = manager.getPluginInstance (handle.id);
        if (plugin != nullptr)
            waitForPluginSamplesReady (*plugin, firstTuple, sampleRate);

        for (const std::size_t idx : indices)
        {
            if (cancelFlag.load (std::memory_order_acquire))
                break;

            const auto& t = tuples[idx];
            if (onProgress)
            {
                onProgress (done, total,
                            "Rendering " + t.library + " — " + t.instrument
                                + " :: " + t.articulation.name + " (" + toString (t.role) + ")");
                hosting::KontaktNkiLoader::pumpDispatchLoopUntil (20);
            }

            if (plugin != nullptr)
            {
                results[idx] = renderOneScale (t, *plugin, bpm, sampleRate);
                // If completely silent or any note dropped out due to slow async
                // DFD sample loading (e.g. Kontakt uncached round-robins), wait
                // briefly for the loader thread and re-render (up to 2 retries).
                for (int retry = 0;
                     retry < 2
                         && (! results[idx].ok || hasNoteDropout (results[idx]))
                         && ! cancelFlag.load (std::memory_order_acquire);
                     ++retry)
                {
                    hosting::KontaktNkiLoader::pumpDispatchLoopUntil (1500);
                    auto retryClip = renderOneScale (t, *plugin, bpm, sampleRate);
                    if (retryClip.ok || ! results[idx].ok)
                        results[idx] = std::move (retryClip);
                }
            }
            else
            {
                results[idx].tuple        = t;
                results[idx].ok           = false;
                results[idx].errorMessage = "Plugin instance unavailable";
            }
            ++done;
        }

        manager.unloadPlugin (handle.id);
        hosting::KontaktNkiLoader::pumpDispatchLoopUntil (50);
    }

    if (onProgress)
        onProgress (done, total, "Batch ready.");

    return results;
}

}  // namespace vstdelayest::demonstrator
