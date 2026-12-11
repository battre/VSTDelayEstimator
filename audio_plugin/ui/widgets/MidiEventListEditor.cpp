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
#include "MidiEventListEditor.h"

#include <algorithm>
#include <variant>

#include <juce_audio_basics/juce_audio_basics.h>

#include "../../app/MidiLearn.h"
#include "../../app/Theme.h"

namespace vstdelayest::ui::widgets
{

namespace
{
constexpr int kEventHeaderH     = 26;
constexpr int kEventFieldRowH   = 30;        ///< top half: kind + sliders + remove
constexpr int kEventCommentRowH = 24;        ///< bottom half: free-form comment editor
constexpr int kEventRowH        = kEventFieldRowH + kEventCommentRowH;
constexpr int kEventRowGap      = 4;
constexpr int kEventButtonH     = 30;
constexpr int kEventButtonW     = 78;
constexpr int kEventBtnGap      = 8;
constexpr int kEventFieldGap    = 4;
constexpr int kEventRemoveW     = 24;
constexpr int kEventNoteSliderW = 104;
constexpr int kEventLearnW      = 46;

juce::Slider* makeSlider (double minV, double maxV, double initV)
{
    auto* s = new juce::Slider();
    s->setSliderStyle (juce::Slider::IncDecButtons);
    s->setRange (minV, maxV, 1.0);
    s->setValue (initV, juce::dontSendNotification);
    s->setColour (juce::Slider::textBoxTextColourId,       theme::text());
    s->setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
    s->setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    return s;
}

void styleLabel (juce::Label& l, const juce::String& t)
{
    l.setText (t, juce::dontSendNotification);
    l.setColour (juce::Label::textColourId, theme::textDim());
    l.setFont (juce::FontOptions (12.0f));
    l.setBorderSize (juce::BorderSize<int> (0, 2, 0, 2));
}

}  // namespace

// ── EventRow ─────────────────────────────────────────────────────────────────

class MidiEventListEditor::EventRow final : public juce::Component
{
public:
    EventRow (schemas::MidiPrefixEvent ev,
              MidiEventListEditor&     parent)
        : event (std::move (ev)), owner (parent)
    {
        styleLabel (kindLabel, kindText());
        kindLabel.setColour (juce::Label::textColourId, theme::accent());
        kindLabel.setFont   (juce::FontOptions (12.0f, juce::Font::bold));
        addAndMakeVisible (kindLabel);

        styleLabel (chLabel, "Ch");
        addAndMakeVisible (chLabel);
        chSlider.reset (makeSlider (1, 16, currentChannel()));
        chSlider->onValueChange = [this] { writeBackChannel(); };
        addAndMakeVisible (*chSlider);

        std::visit ([this] (const auto& e) { buildKindSpecific (e); }, event);

        removeButton.setButtonText ("x");
        removeButton.onClick = [this] { owner.removeRow (this); };
        addAndMakeVisible (removeButton);

        // Free-form comment for the user.  Stored on the event variant as
        // UTF-8 and round-tripped through YAML (omitted when empty).
        commentEditor.setMultiLine (false);
        commentEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
        commentEditor.setColour (juce::TextEditor::textColourId,        theme::text());
        commentEditor.setColour (juce::TextEditor::outlineColourId,     theme::border());
        commentEditor.setFont   (juce::FontOptions (12.0f));
        commentEditor.setTextToShowWhenEmpty (
            "comment (optional)", theme::textDim().withAlpha (0.7f));
        commentEditor.setText (currentComment(), juce::dontSendNotification);
        commentEditor.onTextChange = [this]
        {
            const auto t = commentEditor.getText().toStdString();
            std::visit ([&t] (auto& e) { e.comment = t; }, event);
            owner.notifyChanged();
        };
        addAndMakeVisible (commentEditor);
    }

    ~EventRow() override
    {
        cancelLearn();
    }

    [[nodiscard]] schemas::MidiPrefixEvent getEvent() const { return event; }

    void cancelLearn()
    {
        if (learnButton != nullptr)
        {
            if (auto* ml = owner.getMidiLearn(); ml != nullptr)
                ml->cancelLearn (learnButton.get());
            learnButton->setToggleState (false, juce::dontSendNotification);
        }
    }

    void untoggleLearnButton()
    {
        if (learnButton != nullptr)
            learnButton->setToggleState (false, juce::dontSendNotification);
    }

    void updateMidiLearnVisibility()
    {
        if (learnButton != nullptr)
        {
            learnButton->setVisible (owner.getMidiLearn() != nullptr);
            resized();
        }
    }

    void resized() override
    {
        auto bounds = getLocalBounds();
        auto fieldRow   = bounds.removeFromTop (kEventFieldRowH);
        auto commentRow = bounds;   // remaining space goes to the comment editor

        // Reserve the remove button on the right first so it can never be
        // squeezed out on narrower viewports.
        removeButton.setBounds (fieldRow.removeFromRight (kEventRemoveW));
        fieldRow.removeFromRight (kEventFieldGap);

        kindLabel.setBounds (fieldRow.removeFromLeft (36));
        fieldRow.removeFromLeft (kEventFieldGap);

        chLabel .setBounds (fieldRow.removeFromLeft (24).withTrimmedTop (4));
        chSlider->setBounds (fieldRow.removeFromLeft (64));
        fieldRow.removeFromLeft (kEventFieldGap);

        for (auto& f : extraFields)
        {
            const bool isNoteField = (noteSlider != nullptr && f.slider.get() == noteSlider);

            f.label ->setBounds (fieldRow.removeFromLeft (f.labelW).withTrimmedTop (4));
            f.slider->setBounds (fieldRow.removeFromLeft (f.sliderW));
            if (isNoteField && learnButton != nullptr && learnButton->isVisible())
            {
                fieldRow.removeFromLeft (kEventFieldGap);
                learnButton->setBounds (fieldRow.removeFromLeft (kEventLearnW));
            }
            fieldRow.removeFromLeft (kEventFieldGap);
        }

        commentEditor.setBounds (commentRow.reduced (2));
    }

private:
    struct ExtraField
    {
        std::unique_ptr<juce::Label>  label;
        std::unique_ptr<juce::Slider> slider;
        int                           labelW  { 28 };
        int                           sliderW { 72 };
    };

    juce::String kindText() const
    {
        if (std::holds_alternative<schemas::CcEvent> (event))            return "CC";
        if (std::holds_alternative<schemas::NoteEvent> (event))          return "Note";
        if (std::holds_alternative<schemas::ProgramChangeEvent> (event)) return "PC";
        return "?";
    }

    int currentChannel() const
    {
        return std::visit ([] (const auto& e) { return e.channel; }, event);
    }

    juce::String currentComment() const
    {
        return std::visit ([] (const auto& e)
        {
            return juce::String (juce::CharPointer_UTF8 (e.comment.c_str()));
        }, event);
    }

    void writeBackChannel()
    {
        const int v = juce::roundToInt (chSlider->getValue());
        std::visit ([v] (auto& e) { e.channel = v; }, event);
        owner.notifyChanged();
    }

    juce::Slider* addExtraField (const juce::String& labelText,
                                 int minV, int maxV, int initV,
                                 int labelW, int sliderW,
                                 std::function<void (int)> writeback)
    {
        auto label = std::make_unique<juce::Label>();
        styleLabel (*label, labelText);
        addAndMakeVisible (*label);

        auto slider = std::unique_ptr<juce::Slider> (makeSlider (minV, maxV, initV));
        auto* raw = slider.get();
        slider->onValueChange = [this, raw, writeback]
        {
            writeback (juce::roundToInt (raw->getValue()));
            owner.notifyChanged();
        };
        addAndMakeVisible (*slider);

        extraFields.push_back ({ std::move (label), std::move (slider), labelW, sliderW });
        return raw;
    }

    void handleLearnClick()
    {
        auto* ml = owner.getMidiLearn();
        if (ml == nullptr)
        {
            learnButton->setToggleState (false, juce::dontSendNotification);
            return;
        }

        if (learnButton->getToggleState())
        {
            owner.clearOtherLearnButtons (this);
            juce::Component::SafePointer<EventRow> safeRow (this);
            ml->requestLearn (learnButton.get(), [safeRow] (int note)
            {
                if (safeRow == nullptr)
                    return;
                if (safeRow->noteSlider != nullptr)
                {
                    safeRow->noteSlider->setValue (static_cast<double> (note),
                                                   juce::sendNotificationSync);
                    safeRow->noteSlider->updateText();
                }
                if (safeRow->learnButton != nullptr)
                    safeRow->learnButton->setToggleState (false, juce::dontSendNotification);
            });
        }
        else
        {
            ml->cancelLearn (learnButton.get());
        }
    }

    void buildKindSpecific (const schemas::CcEvent& cc)
    {
        addExtraField ("Ctrl", 0, 127, cc.controller, 30, 76,
                        [this] (int v) { std::get<schemas::CcEvent> (event).controller = v; });
        addExtraField ("Val",  0, 127, cc.value, 26, 76,
                        [this] (int v) { std::get<schemas::CcEvent> (event).value = v; });
    }

    void buildKindSpecific (const schemas::NoteEvent& n)
    {
        noteSlider = addExtraField ("Note", 0, 127, n.note, 34, kEventNoteSliderW,
                        [this] (int v) { std::get<schemas::NoteEvent> (event).note = v; });
        noteSlider->textFromValueFunction = [] (double v)
        {
            return MidiEventListEditor::formatMidiNote (juce::roundToInt (v));
        };
        noteSlider->valueFromTextFunction = [raw = noteSlider] (const juce::String& text)
        {
            if (const auto parsed = MidiEventListEditor::parseMidiNote (text); parsed.has_value())
                return static_cast<double> (*parsed);
            return raw->getValue();
        };
        noteSlider->updateText();

        learnButton = std::make_unique<juce::TextButton> ("Learn");
        learnButton->setClickingTogglesState (true);
        learnButton->setTooltip ("Press a MIDI key to set this note number.");
        learnButton->onClick = [this] { handleLearnClick(); };
        addChildComponent (*learnButton);
        learnButton->setVisible (owner.getMidiLearn() != nullptr);

        addExtraField ("Vel",  1, 127, n.velocity, 24, 66,
                        [this] (int v) { std::get<schemas::NoteEvent> (event).velocity = v; });
        addExtraField ("Dur",  1, 5'000, n.durationMs, 26, 76,
                        [this] (int v) { std::get<schemas::NoteEvent> (event).durationMs = v; });
    }

    void buildKindSpecific (const schemas::ProgramChangeEvent& pc)
    {
        addExtraField ("Prog", 0, 127, pc.program, 34, 76,
                        [this] (int v) { std::get<schemas::ProgramChangeEvent> (event).program = v; });
    }

    schemas::MidiPrefixEvent  event;
    MidiEventListEditor&      owner;

    juce::Label                       kindLabel;
    juce::Label                       chLabel;
    std::unique_ptr<juce::Slider>     chSlider;
    std::vector<ExtraField>           extraFields;
    juce::Slider*                     noteSlider { nullptr };
    std::unique_ptr<juce::TextButton> learnButton;
    juce::TextButton                  removeButton;
    juce::TextEditor                  commentEditor;
};

// ── MidiEventListEditor ──────────────────────────────────────────────────────

MidiEventListEditor::MidiEventListEditor (juce::String header, bool ccOnly)
    : ccOnlyMode (ccOnly)
{
    styleLabel (headerLabel, header);
    headerLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    headerLabel.setColour (juce::Label::textColourId, theme::text());
    addAndMakeVisible (headerLabel);

    addCcButton  .onClick = [this] { appendEvent (schemas::CcEvent{}); };
    addNoteButton.onClick = [this] { appendEvent (schemas::NoteEvent{}); };
    addPcButton  .onClick = [this] { appendEvent (schemas::ProgramChangeEvent{}); };
    addAndMakeVisible (addCcButton);
    addChildComponent (addNoteButton);
    addChildComponent (addPcButton);
    addNoteButton.setVisible (! ccOnlyMode);
    addPcButton  .setVisible (! ccOnlyMode);
}

MidiEventListEditor::~MidiEventListEditor()
{
    rows.clear();
}

juce::String MidiEventListEditor::formatMidiNote (int note)
{
    const int clamped = juce::jlimit (0, 127, note);
    return juce::String (clamped) + " ("
         + juce::MidiMessage::getMidiNoteName (clamped,
                                               /*useSharps*/ true,
                                               /*includeOctaveNumber*/ true,
                                               /*octaveNumberForMiddleC*/ 4)
         + ")";
}

std::optional<int> MidiEventListEditor::parseMidiNote (const juce::String& text)
{
    const auto trimmed = text.trim();
    if (trimmed.isEmpty())
        return std::nullopt;

    // 1. Numeric form: "24" or "60 (C4)".  Accept leading digits up to
    //    whitespace or '(' (rejecting trailing garbage like "24xyz").
    if (juce::CharacterFunctions::isDigit (trimmed[0]))
    {
        int i = 0;
        while (i < trimmed.length() && juce::CharacterFunctions::isDigit (trimmed[i]))
            ++i;
        if (i == trimmed.length()
            || juce::CharacterFunctions::isWhitespace (trimmed[i])
            || trimmed[i] == '(')
        {
            const int val = trimmed.substring (0, i).getIntValue();
            return juce::jlimit (0, 127, val);
        }
        return std::nullopt;
    }

    // 2. Note-name form: e.g. "C4", "F#2", "Bb1", "C-1" (middle C = C4 = 60).
    int semitone = -1;
    switch (juce::CharacterFunctions::toUpperCase (trimmed[0]))
    {
        case 'C': semitone = 0;  break;
        case 'D': semitone = 2;  break;
        case 'E': semitone = 4;  break;
        case 'F': semitone = 5;  break;
        case 'G': semitone = 7;  break;
        case 'A': semitone = 9;  break;
        case 'B': semitone = 11; break;
        default:  return std::nullopt;
    }

    int idx = 1;
    if (idx < trimmed.length())
    {
        const auto acc = trimmed[idx];
        if (acc == '#')
        {
            ++semitone;
            ++idx;
        }
        else if (acc == 'b' || acc == 'B')
        {
            --semitone;
            ++idx;
        }
    }

    if (idx >= trimmed.length())
        return std::nullopt;

    const auto octStr = trimmed.substring (idx);
    int octPos = 0;
    if (octStr[0] == '-' || octStr[0] == '+')
        octPos = 1;
    if (octPos >= octStr.length())
        return std::nullopt;
    for (int i = octPos; i < octStr.length(); ++i)
        if (! juce::CharacterFunctions::isDigit (octStr[i]))
            return std::nullopt;

    const int octave = octStr.getIntValue();
    const int midi   = (octave + 1) * 12 + semitone;
    if (midi < 0 || midi > 127)
        return std::nullopt;
    return midi;
}

void MidiEventListEditor::setHeaderText (const juce::String& text)
{
    headerLabel.setText (text, juce::dontSendNotification);
}

void MidiEventListEditor::setCcOnly (bool ccOnly)
{
    ccOnlyMode = ccOnly;
    addNoteButton.setVisible (! ccOnlyMode);
    addPcButton  .setVisible (! ccOnlyMode);

    bool removedAny = false;
    if (ccOnlyMode)
    {
        for (auto it = rows.begin(); it != rows.end(); )
        {
            if (! std::holds_alternative<schemas::CcEvent> ((*it)->getEvent()))
            {
                removeChildComponent (it->get());
                it = rows.erase (it);
                removedAny = true;
            }
            else
            {
                ++it;
            }
        }
    }

    resized();
    if (removedAny && onSizeChanged)
        onSizeChanged();
}

void MidiEventListEditor::setMidiLearn (app::MidiLearn* learn)
{
    if (midiLearn == learn)
        return;

    for (auto& r : rows)
        r->cancelLearn();

    midiLearn = learn;

    for (auto& r : rows)
        r->updateMidiLearnVisibility();
}

void MidiEventListEditor::clearOtherLearnButtons (const EventRow* exceptRow)
{
    for (auto& r : rows)
        if (r.get() != exceptRow)
            r->untoggleLearnButton();
}

void MidiEventListEditor::setEvents (std::vector<schemas::MidiPrefixEvent> events)
{
    rows.clear();
    for (auto& ev : events)
    {
        if (ccOnlyMode && ! std::holds_alternative<schemas::CcEvent> (ev))
            continue;
        auto row = std::make_unique<EventRow> (std::move (ev), *this);
        addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }
    resized();
    if (onSizeChanged)
        onSizeChanged();
}

std::vector<schemas::MidiPrefixEvent> MidiEventListEditor::getEvents() const
{
    std::vector<schemas::MidiPrefixEvent> out;
    out.reserve (rows.size());
    for (const auto& r : rows)
        out.push_back (r->getEvent());
    return out;
}

void MidiEventListEditor::appendEvent (schemas::MidiPrefixEvent ev)
{
    if (ccOnlyMode && ! std::holds_alternative<schemas::CcEvent> (ev))
        return;
    auto row = std::make_unique<EventRow> (std::move (ev), *this);
    addAndMakeVisible (*row);
    rows.push_back (std::move (row));
    resized();
    if (onSizeChanged)
        onSizeChanged();
    notifyChanged();
}

void MidiEventListEditor::removeRow (EventRow* target)
{
    // Cancel any pending MIDI Learn immediately before deferring deletion.
    if (target != nullptr)
        target->cancelLearn();

    // Defer removal onto the next message-loop tick so clicking the row's
    // own removeButton doesn't destroy the button / EventRow synchronously
    // inside its onClick callback.
    juce::Component::SafePointer<MidiEventListEditor> safeThis   (this);
    juce::Component::SafePointer<EventRow>            safeTarget (target);
    juce::MessageManager::callAsync ([safeThis, safeTarget]
    {
        if (safeThis == nullptr || safeTarget == nullptr)
            return;
        for (auto it = safeThis->rows.begin(); it != safeThis->rows.end(); ++it)
        {
            if (it->get() == safeTarget.getComponent())
            {
                safeThis->removeChildComponent (safeTarget.getComponent());
                safeThis->rows.erase (it);
                safeThis->resized();
                if (safeThis->onSizeChanged)
                    safeThis->onSizeChanged();
                safeThis->notifyChanged();
                return;
            }
        }
    });
}

void MidiEventListEditor::notifyChanged()
{
    if (onChanged)
        onChanged();
}

void MidiEventListEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void MidiEventListEditor::resized()
{
    auto bounds = getLocalBounds();
    headerLabel.setBounds (bounds.removeFromTop (kEventHeaderH));

    for (auto& row : rows)
    {
        row->setBounds (bounds.removeFromTop (kEventRowH));
        bounds.removeFromTop (kEventRowGap);
    }

    bounds.removeFromTop (kEventRowGap);
    auto buttonRow = bounds.removeFromTop (kEventButtonH);
    addCcButton.setBounds (buttonRow.removeFromLeft (kEventButtonW));
    if (! ccOnlyMode)
    {
        buttonRow.removeFromLeft (kEventBtnGap);
        addNoteButton.setBounds (buttonRow.removeFromLeft (kEventButtonW));
        buttonRow.removeFromLeft (kEventBtnGap);
        addPcButton  .setBounds (buttonRow.removeFromLeft (kEventButtonW));
    }
}

int MidiEventListEditor::getPreferredHeight() const noexcept
{
    const int rowsHeight = static_cast<int> (rows.size()) * (kEventRowH + kEventRowGap);
    return kEventHeaderH + rowsHeight + kEventRowGap + kEventButtonH + kEventRowGap;
}

}  // namespace vstdelayest::ui::widgets
