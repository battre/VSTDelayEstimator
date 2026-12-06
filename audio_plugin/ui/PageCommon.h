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

#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../app/Theme.h"

namespace vstdelayest::ui::common
{

inline constexpr int kSidebarWidth = 220;

inline void styleHeader (juce::Label& l, const juce::String& text)
{
    l.setText (text, juce::dontSendNotification);
    l.setColour (juce::Label::textColourId, theme::text());
    l.setFont (juce::FontOptions (14.0f, juce::Font::bold));
}

inline void styleField (juce::Label& l, const juce::String& text)
{
    l.setText (text, juce::dontSendNotification);
    l.setColour (juce::Label::textColourId, theme::textDim());
    l.setFont (juce::FontOptions (13.0f));
}

inline juce::String intsToCsv (const std::vector<int>& ints)
{
    juce::StringArray parts;
    for (const auto i : ints)
        parts.add (juce::String (i));
    return parts.joinIntoString (", ");
}

inline std::vector<int> csvToInts (const juce::String& s)
{
    std::vector<int> out;
    juce::StringArray parts;
    parts.addTokens (s, ", ", "");
    parts.removeEmptyStrings (true);
    for (const auto& p : parts)
        out.push_back (p.getIntValue());
    return out;
}

}  // namespace vstdelayest::ui::common
