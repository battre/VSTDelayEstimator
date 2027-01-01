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

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "DemonstratorModel.h"

namespace vstdelayest::demonstrator
{

/** A single MIDI note played during a Mode 2 clip (in clip sample coordinates). */
struct RenderedMidiNote
{
    int midiNote    { 60 };
    int startSample { 0 };
    int endSample   { 0 };
};

/** Offline-rendered Mode 2 clip for one DemoTuple:
 *  - `instrumentAudio` and `clickAudio` have identical length and sampleRate.
 *  - `[0, countInSamples)` is the 4-beat count-in (clicks + any negative-delay lead-in).
 *  - `[countInSamples, countInSamples + phraseSamples)` is one full scale phrase.
 *  - Keeping instrument and click separate allows live Overlay/Split monitoring
 *    and live delay-offset nudging without re-rendering the VST. */
struct RenderedScaleClip
{
    DemoTuple                     tuple;
    juce::AudioBuffer<float>      instrumentAudio;
    juce::AudioBuffer<float>      clickAudio;
    std::vector<RenderedMidiNote> midiNotes;
    double                        sampleRate      { 48000.0 };
    double                        bpm             { 92.0 };
    int                           countInSamples  { 0 };
    int                           phraseSamples   { 0 };
    bool                          ok              { false };
    std::string                   errorMessage;
};

/** Offline batch renderer for Mode 2.
 *  Must be called on the JUCE message thread (or pumps the message loop cleanly
 *  between items so the progress UI stays responsive and macOS VST3/AU/Kontakt/Opus
 *  threading requirements are strictly respected). */
class Mode2Renderer
{
public:
    using ProgressCallback = std::function<void (int done, int total, const std::string& statusText)>;

    /** Render all @a tuples into `RenderedScaleClip`s preserving the input order.
     *  Internally groups by `projectDir` so each plugin is loaded at most once per batch. */
    static std::vector<RenderedScaleClip> renderBatch (
        const std::vector<DemoTuple>& tuples,
        double                        bpm,
        double                        sampleRate,
        std::atomic<bool>&            cancelFlag,
        const ProgressCallback&       onProgress = {});
};

}  // namespace vstdelayest::demonstrator
