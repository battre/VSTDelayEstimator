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
#include "MidiBuilders.h"

#include <algorithm>
#include <variant>

#include "SampleConv.h"

namespace vstdelayest::measure
{

void appendPanic (juce::MidiBuffer& midi, int sampleStart, bool resetControllers)
{
    for (int ch = 1; ch <= kPanicChannelCount; ++ch)
    {
        midi.addEvent (juce::MidiMessage::allNotesOff (ch), sampleStart);
        midi.addEvent (juce::MidiMessage::allSoundOff (ch), sampleStart);
        if (resetControllers)
            midi.addEvent (juce::MidiMessage::allControllersOff (ch), sampleStart);
    }
}

bool prefixSetsController (const schemas::Prefix& prefix, int controller) noexcept
{
    for (const auto& ev : prefix.events)
    {
        if (const auto* cc = std::get_if<schemas::CcEvent> (&ev))
            if (cc->controller == controller)
                return true;
    }
    return false;
}

int appendPrefix (juce::MidiBuffer&            midi,
                   const schemas::Articulation& art,
                   int                           sampleStart,
                   int                           sampleRate)
{
    int eventEnd = sampleStart;
    for (const auto& r : art.resetCcs)
    {
        midi.addEvent (juce::MidiMessage::controllerEvent (
                           1,
                           juce::jlimit (0, 127, r.controller),
                           juce::jlimit (0, 127, r.value)),
                        sampleStart);
    }
    for (const auto& ev : art.prefix.events)
    {
        std::visit ([&] (const auto& e)
        {
            using T = std::decay_t<decltype (e)>;
            if constexpr (std::is_same_v<T, schemas::CcEvent>)
            {
                midi.addEvent (juce::MidiMessage::controllerEvent (
                                   juce::jlimit (1, 16, e.channel),
                                   juce::jlimit (0, 127, e.controller),
                                   juce::jlimit (0, 127, e.value)),
                                sampleStart);
            }
            else if constexpr (std::is_same_v<T, schemas::NoteEvent>)
            {
                const int ch         = juce::jlimit (1, 16, e.channel);
                const int note       = juce::jlimit (0, 127, e.note);
                const int durSamples = std::max (1, msToSamples (e.durationMs, sampleRate));
                midi.addEvent (juce::MidiMessage::noteOn  (
                                   ch, note,
                                   juce::uint8 (juce::jlimit (1, 127, e.velocity))),
                                sampleStart);
                midi.addEvent (juce::MidiMessage::noteOff (ch, note),
                                sampleStart + durSamples);
                eventEnd = std::max (eventEnd, sampleStart + durSamples);
            }
            else if constexpr (std::is_same_v<T, schemas::ProgramChangeEvent>)
            {
                midi.addEvent (juce::MidiMessage::programChange (
                                   juce::jlimit (1, 16, e.channel),
                                   juce::jlimit (0, 127, e.program)),
                                sampleStart);
            }
        }, ev);
    }
    return std::max (eventEnd, sampleStart) + msToSamples (art.prefix.settleMs, sampleRate);
}

void appendCellCcs (juce::MidiBuffer& midi, const Cell& cell, int sampleStart)
{
    if (cell.cc1 >= 0)
        midi.addEvent (juce::MidiMessage::controllerEvent (
                           1, 1,  juce::jlimit (0, 127, cell.cc1)),  sampleStart);
    if (cell.cc11 >= 0)
        midi.addEvent (juce::MidiMessage::controllerEvent (
                           1, 11, juce::jlimit (0, 127, cell.cc11)), sampleStart);
}

}  // namespace vstdelayest::measure
