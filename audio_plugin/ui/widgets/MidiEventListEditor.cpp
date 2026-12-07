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

#include <variant>

#include "../../app/Theme.h"

namespace vstdelayest::ui::widgets
{

namespace
{
constexpr int kEventHeaderH = 26;
constexpr int kEventFieldRowH = 30;          ///< top half: kind + sliders + remove
constexpr int kEventCommentRowH = 24;        ///< bottom half: free-form comment editor
constexpr int kEventRowH    = kEventFieldRowH + kEventCommentRowH;
constexpr int kEventRowGap  = 4;
constexpr int kEventButtonH = 30;
constexpr int kEventButtonW = 78;
constexpr int kEventBtnGap  = 8;
constexpr int kEventFieldGap = 6;
constexpr int kEventRemoveW = 24;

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

    [[nodiscard]] schemas::MidiPrefixEvent getEvent() const { return event; }

    void resized() override
    {
        auto bounds = getLocalBounds();
        auto fieldRow   = bounds.removeFromTop (kEventFieldRowH);
        auto commentRow = bounds;   // remaining space goes to the comment editor

        kindLabel  .setBounds (fieldRow.removeFromLeft (60));
        fieldRow.removeFromLeft (kEventFieldGap);

        chLabel    .setBounds (fieldRow.removeFromLeft (24).withTrimmedTop (4));
        chSlider   ->setBounds (fieldRow.removeFromLeft (88));
        fieldRow.removeFromLeft (kEventFieldGap);

        for (std::size_t i = 0; i < extraLabels.size(); ++i)
        {
            extraLabels[i]->setBounds (fieldRow.removeFromLeft (40).withTrimmedTop (4));
            extraSliders[i]->setBounds (fieldRow.removeFromLeft (88));
            fieldRow.removeFromLeft (kEventFieldGap);
        }

        removeButton.setBounds (fieldRow.removeFromRight (kEventRemoveW));

        commentEditor.setBounds (commentRow.reduced (2));
    }

private:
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

    void addExtraField (const juce::String& labelText,
                          int minV, int maxV, int initV,
                          std::function<void (int)> writeback)
    {
        auto label = std::make_unique<juce::Label>();
        styleLabel (*label, labelText);
        addAndMakeVisible (*label);

        auto slider = std::unique_ptr<juce::Slider> (makeSlider (minV, maxV, initV));
        slider->onValueChange = [this, raw = slider.get(), writeback]
        {
            writeback (juce::roundToInt (raw->getValue()));
            owner.notifyChanged();
        };
        addAndMakeVisible (*slider);

        extraLabels  .push_back (std::move (label));
        extraSliders .push_back (std::move (slider));
    }

    void buildKindSpecific (const schemas::CcEvent& cc)
    {
        addExtraField ("Ctrl", 0, 127, cc.controller,
                        [this] (int v) { std::get<schemas::CcEvent> (event).controller = v; });
        addExtraField ("Val",  0, 127, cc.value,
                        [this] (int v) { std::get<schemas::CcEvent> (event).value = v; });
    }

    void buildKindSpecific (const schemas::NoteEvent& n)
    {
        addExtraField ("Note", 0, 127, n.note,
                        [this] (int v) { std::get<schemas::NoteEvent> (event).note = v; });
        addExtraField ("Vel",  1, 127, n.velocity,
                        [this] (int v) { std::get<schemas::NoteEvent> (event).velocity = v; });
        addExtraField ("Dur",  1, 5'000, n.durationMs,
                        [this] (int v) { std::get<schemas::NoteEvent> (event).durationMs = v; });
    }

    void buildKindSpecific (const schemas::ProgramChangeEvent& pc)
    {
        addExtraField ("Prog", 0, 127, pc.program,
                        [this] (int v) { std::get<schemas::ProgramChangeEvent> (event).program = v; });
    }

    schemas::MidiPrefixEvent  event;
    MidiEventListEditor&      owner;

    juce::Label                                kindLabel;
    juce::Label                                chLabel;
    std::unique_ptr<juce::Slider>              chSlider;
    std::vector<std::unique_ptr<juce::Label>>  extraLabels;
    std::vector<std::unique_ptr<juce::Slider>> extraSliders;
    juce::TextButton                           removeButton;
    juce::TextEditor                           commentEditor;
};

// ── MidiEventListEditor ──────────────────────────────────────────────────────

MidiEventListEditor::MidiEventListEditor (juce::String header)
{
    styleLabel (headerLabel, header);
    headerLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    headerLabel.setColour (juce::Label::textColourId, theme::text());
    addAndMakeVisible (headerLabel);

    addCcButton  .onClick = [this] { appendEvent (schemas::CcEvent{}); };
    addNoteButton.onClick = [this] { appendEvent (schemas::NoteEvent{}); };
    addPcButton  .onClick = [this] { appendEvent (schemas::ProgramChangeEvent{}); };
    addAndMakeVisible (addCcButton);
    addAndMakeVisible (addNoteButton);
    addAndMakeVisible (addPcButton);
}

MidiEventListEditor::~MidiEventListEditor() = default;

void MidiEventListEditor::setHeaderText (const juce::String& text)
{
    headerLabel.setText (text, juce::dontSendNotification);
}

void MidiEventListEditor::setEvents (std::vector<schemas::MidiPrefixEvent> events)
{
    rows.clear();
    for (auto& ev : events)
    {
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
    addCcButton  .setBounds (buttonRow.removeFromLeft (kEventButtonW));
    buttonRow.removeFromLeft (kEventBtnGap);
    addNoteButton.setBounds (buttonRow.removeFromLeft (kEventButtonW));
    buttonRow.removeFromLeft (kEventBtnGap);
    addPcButton  .setBounds (buttonRow.removeFromLeft (kEventButtonW));
}

int MidiEventListEditor::getPreferredHeight() const noexcept
{
    const int rowsHeight = static_cast<int> (rows.size()) * (kEventRowH + kEventRowGap);
    return kEventHeaderH + rowsHeight + kEventRowGap + kEventButtonH + kEventRowGap;
}

}  // namespace vstdelayest::ui::widgets
