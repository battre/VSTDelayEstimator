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

#include <juce_gui_basics/juce_gui_basics.h>

namespace vstdelayest::ui::widgets
{

/** Append-only log box used by MeasurePage / scan progress.  Auto-scrolls
 *  to the bottom whenever a new line lands so the most recent message is
 *  always visible. */
class LogView final : public juce::Component
{
public:
    LogView();

    /** Append @a line plus a newline.  Safe to call from any thread —
     *  internally dispatches to the message thread via callAsync. */
    void appendLine (const juce::String& line);

    /** Empty the log. */
    void clear();

    void resized() override;

private:
    juce::TextEditor editor;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LogView)
};

}  // namespace vstdelayest::ui::widgets
