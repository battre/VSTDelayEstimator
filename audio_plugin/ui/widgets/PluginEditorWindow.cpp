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
#include "PluginEditorWindow.h"

#include "../../app/Theme.h"

namespace vstdelayest::ui::widgets
{

PluginEditorWindow::PluginEditorWindow (const juce::String&        title,
                                          juce::AudioPluginInstance& instance)
    : juce::DocumentWindow (title,
                              theme::bg(),
                              juce::DocumentWindow::closeButton)
{
    setUsingNativeTitleBar (true);

    juce::AudioProcessorEditor* rawEditor = nullptr;
    if (instance.hasEditor())
        rawEditor = instance.createEditorAndMakeActive();
    if (rawEditor == nullptr)
        rawEditor = new juce::GenericAudioProcessorEditor (instance);

    // Let the editor own its own resizing (Kontakt et al. paint to a fixed
    // size and break visually when JUCE adds its own resize corner on top).
    setResizable (rawEditor->isResizable(), /*useBottomRightCornerResizer=*/false);

    // setContentOwned hands lifetime to the DocumentWindow so closing or
    // destroying this window destroys the editor and clears activeEditor.
    setContentOwned (rawEditor, /*resizeToFit=*/true);

    setAlwaysOnTop (false);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
}

PluginEditorWindow::~PluginEditorWindow()
{
    // setContentOwned manages the editor's lifetime; clearContentComponent
    // here is the safe symmetric teardown.
    clearContentComponent();
}

void PluginEditorWindow::closeButtonPressed()
{
    setVisible (false);
    if (onCloseRequested == nullptr)
        return;
    auto cb = std::move (onCloseRequested);
    onCloseRequested = nullptr;
    juce::MessageManager::callAsync (std::move (cb));
}

}  // namespace vstdelayest::ui::widgets
