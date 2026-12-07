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
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../schemas/Articulation.h"

namespace vstdelayest::app
{
class MidiLearn;
}

namespace vstdelayest::ui::widgets
{

/** Editable list of `schemas::MidiPrefixEvent`s (CC / Note / ProgramChange).
 *  Renders one row per event with kind-aware fields (CC: ch+ctrl+val, Note:
 *  ch+note+vel+dur, PC: ch+prog) and a remove button.  "Add CC", "Add Note",
 *  "Add PC" buttons append a new event with default values.  When @c ccOnly
 *  is enabled, only CC events are permitted and "+ Note" / "+ Program" are
 *  hidden.
 *
 *  No selection model — every row is always editable.  Changes fire `onChanged`
 *  immediately; the parent (ArticulationsPage) marks the form dirty and the
 *  user clicks "Save" to write to disk. */
class MidiEventListEditor final : public juce::Component
{
public:
    /** @a header is shown above the list so callers can disambiguate
     *  between, e.g., the prefix-events editor and the reset-CCs editor.
     *  Set @a ccOnly to restrict the editor to CC events only. */
    explicit MidiEventListEditor (juce::String header = "Prefix events",
                                  bool ccOnly = false);
    ~MidiEventListEditor() override;

    /** Late-update the header label (handy when the form switches contexts). */
    void setHeaderText (const juce::String& text);

    /** Restrict the editor to CC events only (hides "+ Note" and "+ Program"
     *  buttons and filters out any non-CC events). */
    void setCcOnly (bool ccOnly);
    [[nodiscard]] bool isCcOnly() const noexcept { return ccOnlyMode; }

    /** Wire an optional MIDI Learn coordinator so Note rows show a "Learn"
     *  toggle button.  Pass nullptr to hide/disable MIDI Learn. */
    void setMidiLearn (app::MidiLearn* learn);
    [[nodiscard]] app::MidiLearn* getMidiLearn() const noexcept { return midiLearn; }

    /** Format a MIDI note number with its human-readable name, e.g. "24 (C1)". */
    [[nodiscard]] static juce::String formatMidiNote (int note);

    /** Parse a MIDI note from an integer ("24", "60 (C4)") or note name
     *  ("C4", "F#2", "Bb1", "C-1", where C4 = 60).  Returns std::nullopt
     *  on unparseable text. */
    [[nodiscard]] static std::optional<int> parseMidiNote (const juce::String& text);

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
    void clearOtherLearnButtons (const EventRow* exceptRow);
    void notifyChanged();

    app::MidiLearn* midiLearn  { nullptr };
    bool            ccOnlyMode { false };

    std::vector<std::unique_ptr<EventRow>> rows;

    juce::TextButton addCcButton    { "+ CC"  };
    juce::TextButton addNoteButton  { "+ Note" };
    juce::TextButton addPcButton    { "+ Program" };
    juce::Label      headerLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiEventListEditor)
};

}  // namespace vstdelayest::ui::widgets
