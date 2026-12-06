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
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::widgets
{

/** Editable list of `schemas::MidiPrefixEvent`s (CC / Note / ProgramChange).
 *  Renders one row per event with kind-aware fields (CC: ch+ctrl+val, Note:
 *  ch+note+vel+dur, PC: ch+prog) and a remove button.  "Add CC", "Add Note",
 *  "Add PC" buttons append a new event with default values.
 *
 *  No selection model — every row is always editable.  Changes fire `onChanged`
 *  immediately; the parent (ArticulationsPage) marks the form dirty and the
 *  user clicks "Save" to write to disk. */
class MidiEventListEditor final : public juce::Component
{
public:
    /** @a header is shown above the list so callers can disambiguate
     *  between, e.g., the prefix-events editor and the reset-CCs editor. */
    explicit MidiEventListEditor (juce::String header = "Prefix events");
    ~MidiEventListEditor() override;

    /** Late-update the header label (handy when the form switches contexts). */
    void setHeaderText (const juce::String& text);

    void setEvents (std::vector<schemas::MidiPrefixEvent> events);
    [[nodiscard]] std::vector<schemas::MidiPrefixEvent> getEvents() const;

    std::function<void()> onChanged;

    /** Fired *after* a row has been added or removed (i.e. when
     *  `getPreferredHeight()` may have changed).  The enclosing page wires
     *  this to its own `resized()` so the surrounding sections re-flow.
     *  `getParentComponent()->resized()` isn't enough because our direct
     *  parent is usually a plain layout container without a layout method
     *  of its own. */
    std::function<void()> onSizeChanged;

    void paint (juce::Graphics& g) override;
    void resized() override;

    /** Returns the height the editor wants to occupy (header + per-row height
     *  × N rows + button row).  Parent uses this to set the right Viewport
     *  child height. */
    [[nodiscard]] int getPreferredHeight() const noexcept;

private:
    class EventRow;

    void appendEvent (schemas::MidiPrefixEvent ev);
    void removeRow (EventRow* row);
    void notifyChanged();

    std::vector<std::unique_ptr<EventRow>> rows;

    juce::TextButton addCcButton    { "+ CC"  };
    juce::TextButton addNoteButton  { "+ Note" };
    juce::TextButton addPcButton    { "+ Program" };
    juce::Label      headerLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiEventListEditor)
};

}  // namespace vstdelayest::ui::widgets
