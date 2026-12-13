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
#include "RangeNotePicker.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include "MidiEventListEditor.h"
#include "../../app/MidiLearn.h"
#include "../../app/Theme.h"

namespace vstdelayest::ui::widgets
{

namespace
{
constexpr int kRowHeight = 32;
constexpr int kColumnGap = 12;
}

RangeNotePicker::RangeNotePicker()
{
    auto setupLabel = [&] (juce::Label& l, const juce::String& t)
    {
        l.setText (t, juce::dontSendNotification);
        l.setColour (juce::Label::textColourId, theme::textDim());
        l.setFont (juce::FontOptions (13.0f));
        addAndMakeVisible (l);
    };
    setupLabel (lowLabel,  "Low");
    setupLabel (highLabel, "High");
    setupLabel (stepLabel, "Step");

    // textFromValueFunction must be installed BEFORE wire() calls
    // setValue() — JUCE's slider caches its rendered text whenever the value
    // changes, so a function added afterwards only takes effect on the next
    // setValue() (which is why the picker used to show raw numbers until the
    // first Learn or scrub).
    lowSlider .textFromValueFunction = [] (double v) { return midiNoteName (v); };
    highSlider.textFromValueFunction = [] (double v) { return midiNoteName (v); };
    lowSlider .valueFromTextFunction = [this] (const juce::String& text)
    {
        if (const auto parsed = MidiEventListEditor::parseMidiNote (text); parsed.has_value())
            return static_cast<double> (*parsed);
        return lowSlider.getValue();
    };
    highSlider.valueFromTextFunction = [this] (const juce::String& text)
    {
        if (const auto parsed = MidiEventListEditor::parseMidiNote (text); parsed.has_value())
            return static_cast<double> (*parsed);
        return highSlider.getValue();
    };
    stepSlider.textFromValueFunction = [] (double v)
    {
        return juce::String (juce::roundToInt (v)) + " st";
    };

    wire (lowSlider,  0.0, 127.0, 36.0);
    wire (highSlider, 0.0, 127.0, 96.0);
    wire (stepSlider, 1.0,  24.0,  3.0);

    countLabel.setColour (juce::Label::textColourId, theme::textDim());
    countLabel.setFont (juce::FontOptions (12.0f));
    countLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (countLabel);

    auto refire = [this]
    {
        refreshCount();
        if (onChanged) onChanged();
    };
    lowSlider .onValueChange = refire;
    highSlider.onValueChange = refire;
    stepSlider.onValueChange = refire;
    refreshCount();

    lowLearnButton .setClickingTogglesState (true);
    highLearnButton.setClickingTogglesState (true);
    lowLearnButton .onClick = [this]
    {
        if (lowLearnButton.getToggleState())
            requestLearnFor (lowSlider, lowLearnButton);
        else
            app::MidiLearn::getInstance().cancelLearn (&lowLearnButton);
    };
    highLearnButton.onClick = [this]
    {
        if (highLearnButton.getToggleState())
            requestLearnFor (highSlider, highLearnButton);
        else
            app::MidiLearn::getInstance().cancelLearn (&highLearnButton);
    };
    addAndMakeVisible (lowLearnButton);
    addAndMakeVisible (highLearnButton);
}

RangeNotePicker::~RangeNotePicker()
{
    app::MidiLearn::getInstance().cancelLearn (&lowLearnButton);
    app::MidiLearn::getInstance().cancelLearn (&highLearnButton);
}

void RangeNotePicker::requestLearnFor (juce::Slider& target, juce::TextButton& button)
{
    juce::Component::SafePointer<RangeNotePicker> safeThis (this);
    auto* targetPtr = &target;
    auto* buttonPtr = &button;
    app::MidiLearn::getInstance().requestLearn (buttonPtr,
        [safeThis, targetPtr, buttonPtr] (int note)
        {
            if (safeThis == nullptr)
                return;
            targetPtr->setValue (static_cast<double> (note),
                                   juce::sendNotificationSync);
            buttonPtr->setToggleState (false, juce::dontSendNotification);
        });
}

void RangeNotePicker::wire (juce::Slider& s, double minV, double maxV, double initV)
{
    s.setSliderStyle (juce::Slider::IncDecButtons);
    s.setIncDecButtonsMode (juce::Slider::incDecButtonsDraggable_AutoDirection);
    s.setRange (minV, maxV, 1.0);
    s.setValue (initV, juce::dontSendNotification);
    s.setColour (juce::Slider::textBoxTextColourId,       theme::text());
    s.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    s.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    addAndMakeVisible (s);
}

void RangeNotePicker::setRange (const schemas::PlayableRange& r)
{
    lowSlider .setValue (r.low,  juce::dontSendNotification);
    highSlider.setValue (r.high, juce::dontSendNotification);
    stepSlider.setValue (r.step, juce::dontSendNotification);
    // setValue with dontSendNotification skips updateText() in some JUCE
    // 8 paths; force it so the slider always shows the note name straight
    // after a load.
    lowSlider .updateText();
    highSlider.updateText();
    stepSlider.updateText();
    refreshCount();
}

void RangeNotePicker::refreshCount()
{
    const int low  = juce::roundToInt (lowSlider .getValue());
    const int high = juce::roundToInt (highSlider.getValue());
    const int step = juce::jmax (1, juce::roundToInt (stepSlider.getValue()));

    int count = 0;
    if (high >= low)
        count = (high - low) / step + 1;

    const auto plural = (count == 1) ? juce::String (" note will be tested")
                                       : juce::String (" notes will be tested");
    countLabel.setText (juce::String (count) + plural, juce::dontSendNotification);
}

schemas::PlayableRange RangeNotePicker::getRange() const noexcept
{
    schemas::PlayableRange r;
    r.low  = juce::roundToInt (lowSlider .getValue());
    r.high = juce::roundToInt (highSlider.getValue());
    r.step = juce::roundToInt (stepSlider.getValue());
    return r;
}

void RangeNotePicker::resized()
{
    auto bounds = getLocalBounds();

    // Bottom row: count readout spans the full width.
    countLabel.setBounds (bounds.removeFromBottom (16));
    bounds.removeFromBottom (4);  // gap above count row

    // Remaining space: three equal columns (Low, High, Step).
    auto layoutCol = [&] (juce::Label& l, juce::Slider& s, juce::TextButton* learn)
    {
        auto col = bounds.removeFromLeft ((bounds.getWidth() - 2 * kColumnGap) / 3);
        l.setBounds (col.removeFromTop (16));
        if (learn != nullptr)
        {
            // Slider on the left, Learn button squeezed in on the right.
            auto row = col.removeFromTop (kRowHeight);
            learn->setBounds (row.removeFromRight (60));
            row.removeFromRight (4);
            s.setBounds (row);
        }
        else
        {
            s.setBounds (col.removeFromTop (kRowHeight));
        }
        bounds.removeFromLeft (kColumnGap);
    };
    layoutCol (lowLabel,  lowSlider,  &lowLearnButton);
    layoutCol (highLabel, highSlider, &highLearnButton);
    layoutCol (stepLabel, stepSlider, nullptr);
}

juce::String RangeNotePicker::midiNoteName (double value)
{
    const int note = juce::jlimit (0, 127, juce::roundToInt (value));
    return juce::MidiMessage::getMidiNoteName (note,
                                                  /*useSharps*/ true,
                                                  /*includeOctaveNumber*/ true,
                                                  /*octaveNumberForMiddleC*/ 4);
}

}  // namespace vstdelayest::ui::widgets
