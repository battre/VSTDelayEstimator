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
#include "MetronomeCheck.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "../measure/MidiBuilders.h"
#include "../measure/OfflineRenderer.h"
#include "../measure/SampleConv.h"

namespace vstdelayest::check::MetronomeCheck
{

namespace
{

constexpr int kPanicSettleMs = 5;

/** Generate one click pulse: a windowed sine at @a freqHz of @a durationSamples
 *  length.  Caller writes it into the appropriate channel at each beat. */
std::vector<float> makeClick (float amplitude, float freqHz,
                                int durationSamples, int sampleRate)
{
    std::vector<float> click (static_cast<std::size_t> (durationSamples), 0.0f);
    if (durationSamples <= 0)
        return click;

    for (int i = 0; i < durationSamples; ++i)
    {
        // Hann-windowed sine to keep the click crisp without DC pop.
        const double t      = static_cast<double> (i) / sampleRate;
        const double window = 0.5 * (1.0 - std::cos (2.0 * std::numbers::pi
                                                       * i / (durationSamples - 1)));
        click[static_cast<std::size_t> (i)] =
            static_cast<float> (amplitude * window
                                  * std::sin (2.0 * std::numbers::pi * freqHz * t));
    }
    return click;
}

/** Sum the first two output channels (the conventional main stereo bus)
 *  of @a src into @a dst as mono, averaging by 1/2.
 *
 *  Multi-output instruments like Kontakt advertise many channels (4, 8,
 *  16…) most of which are silent aux sends.  Averaging over all of them
 *  attenuates the main signal by 6 dB × (numChannels / 2) — easily
 *  -12 dB on a 4-out patch, hence the "extremely quiet" symptom.  We
 *  ignore everything past channel 1 here. */
void sumToMono (const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& dst)
{
    jassert (dst.getNumChannels() >= 1);
    jassert (dst.getNumSamples() == src.getNumSamples());

    auto* out = dst.getWritePointer (0);
    for (int i = 0; i < src.getNumSamples(); ++i)
        out[i] = 0.0f;

    const int mainBusChannels = std::min (2, src.getNumChannels());
    if (mainBusChannels <= 0)
        return;

    const float scale = 1.0f / static_cast<float> (mainBusChannels);
    for (int ch = 0; ch < mainBusChannels; ++ch)
    {
        const auto* in = src.getReadPointer (ch);
        for (int i = 0; i < src.getNumSamples(); ++i)
            out[i] += in[i] * scale;
    }
}

}  // namespace

Result run (hosting::HostedPluginManager& mgr,
             std::uint32_t                  pluginId,
             const schemas::Articulation&   articulation,
             int                            velocity,
             const Options&                 opts)
{
    if (opts.bpm <= 0)
        throw std::runtime_error ("MetronomeCheck: bpm must be > 0");

    auto* instance = mgr.getPluginInstance (pluginId);
    if (instance == nullptr)
        throw std::runtime_error ("MetronomeCheck: plugin not loaded (id="
                                   + std::to_string (pluginId) + ")");

    const auto& range = articulation.range;
    if (range.low > range.high || range.step <= 0)
        throw std::runtime_error ("MetronomeCheck: invalid articulation range");

    juce::MidiBuffer midi;
    measure::appendPanic (midi, /*sampleStart*/ 0);

    const int prefixStart  = measure::msToSamples (kPanicSettleMs, opts.sampleRate);
    const int beatZero     = measure::appendPrefix (midi, articulation,
                                                       prefixStart, opts.sampleRate);
    const int beatSamples  = (60 * opts.sampleRate) / opts.bpm;
    const int holdSamples  = std::min (beatSamples - 1,
                                          measure::msToSamples (opts.noteHoldMs, opts.sampleRate));

    Result r;
    int beatIdx = 0;
    for (int note = range.low; note <= range.high; note += range.step)
    {
        const int onSample  = beatZero + beatIdx * beatSamples;
        const int offSample = onSample + holdSamples;
        midi.addEvent (juce::MidiMessage::noteOn  (1, note,
                                                       juce::uint8 (juce::jlimit (1, 127, velocity))),
                        onSample);
        midi.addEvent (juce::MidiMessage::noteOff (1, note), offSample);
        ++beatIdx;
    }
    r.noteCount = beatIdx;

    const int totalSamples = beatZero + beatIdx * beatSamples
                                + measure::msToSamples (opts.tailMs, opts.sampleRate);

    measure::OfflineRenderer::Options renderOpts;
    renderOpts.sampleRate  = opts.sampleRate;
    renderOpts.blockSize   = opts.blockSize;
    renderOpts.numChannels = std::max (1, instance->getTotalNumOutputChannels());
    renderOpts.bpm         = static_cast<double> (opts.bpm);

    auto pluginAudio = measure::OfflineRenderer::render (mgr, pluginId, midi,
                                                           totalSamples, renderOpts);

    // Build the stereo result: left = mono'd plugin output, right = click track.
    juce::AudioBuffer<float> stereo (2, pluginAudio.getNumSamples());
    stereo.clear();

    juce::AudioBuffer<float> monoView (1, pluginAudio.getNumSamples());
    sumToMono (pluginAudio, monoView);
    stereo.copyFrom (0, 0, monoView, 0, 0, monoView.getNumSamples());

    const auto click = makeClick (opts.clickAmplitude, opts.clickFrequencyHz,
                                    measure::msToSamples (opts.clickDurationMs, opts.sampleRate),
                                    opts.sampleRate);
    auto* right = stereo.getWritePointer (1);
    for (int beat = 0; beat < beatIdx; ++beat)
    {
        const int onSample = beatZero + beat * beatSamples;
        for (std::size_t s = 0; s < click.size(); ++s)
        {
            const int idx = onSample + static_cast<int> (s);
            if (idx >= 0 && idx < stereo.getNumSamples())
                right[idx] += click[s];
        }
    }

    r.audio = std::move (stereo);
    return r;
}

}  // namespace vstdelayest::check::MetronomeCheck
