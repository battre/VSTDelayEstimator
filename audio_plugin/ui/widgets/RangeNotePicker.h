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

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::widgets
{

/** Compact editor for an articulation's `range` field: low + high MIDI note
 *  with note-name display, plus a step-in-semitones spinner.
 *
 *  Implementation uses three `juce::Slider`s in increment/decrement mode so
 *  the user can scrub by single semitones and read off the C4 / D#5 names
 *  directly.  Values are clamped to [0, 127] for low/high and [1, 24] for
 *  step. */
class RangeNotePicker final : public juce::Component
{
public:
    RangeNotePicker();

    void setRange (const schemas::PlayableRange& r);
    [[nodiscard]] schemas::PlayableRange getRange() const noexcept;

    /** Fires whenever low/high/step changes via the UI. */
    std::function<void()> onChanged;

    void resized() override;

    /** Cancel any pending Learn request belonging to this picker.  Called
     *  on destruction so a learn-in-progress can't fire into a dead widget. */
    ~RangeNotePicker() override;

private:
    juce::Label   lowLabel,  highLabel,  stepLabel;
    juce::Slider  lowSlider, highSlider, stepSlider;
    juce::TextButton lowLearnButton  { "Learn" };
    juce::TextButton highLearnButton { "Learn" };
    /** Live readout of how many MIDI notes the (low / high / step) tuple
     *  expands to.  Updated whenever any of the three sliders moves. */
    juce::Label   countLabel;

    void wire (juce::Slider& s, double minV, double maxV, double initV);
    static juce::String midiNoteName (double value);
    void refreshCount();

    void requestLearnFor (juce::Slider& target, juce::TextButton& button);
};

}  // namespace vstdelayest::ui::widgets
