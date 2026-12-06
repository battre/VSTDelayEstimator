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
#include "LogView.h"

#include "../../app/Theme.h"

namespace vstdelayest::ui::widgets
{

LogView::LogView()
{
    editor.setMultiLine    (true, true);
    editor.setReadOnly     (true);
    editor.setScrollbarsShown (true);
    editor.setCaretVisible (false);
    editor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
    editor.setColour (juce::TextEditor::textColourId,        theme::text());
    editor.setColour (juce::TextEditor::outlineColourId,     theme::border());
    editor.setFont (juce::FontOptions { juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain });
    addAndMakeVisible (editor);
}

void LogView::appendLine (const juce::String& line)
{
    juce::MessageManager::callAsync ([safeThis = juce::Component::SafePointer<LogView> (this), line]
    {
        if (safeThis == nullptr)
            return;
        safeThis->editor.moveCaretToEnd();
        safeThis->editor.insertTextAtCaret (line + "\n");
    });
}

void LogView::clear()
{
    editor.setText ({}, false);
}

void LogView::resized()
{
    editor.setBounds (getLocalBounds());
}

}  // namespace vstdelayest::ui::widgets
