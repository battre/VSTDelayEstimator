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

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace vstdelayest::ui::widgets
{

/** Floating window that hosts a plugin's native editor (or a generic
 *  parameter list if the plugin has none).  Created by ConfigurePage when
 *  the user clicks *Open Plugin Editor*; closed via the OS close button or
 *  ConfigurePage's tear-down. */
class PluginEditorWindow final : public juce::DocumentWindow
{
public:
    PluginEditorWindow (const juce::String&         title,
                         juce::AudioPluginInstance&  instance);
    ~PluginEditorWindow() override;

    /** Invoked when the user clicks the close button.  ConfigurePage uses
     *  this to update its own state (button text, etc.). */
    std::function<void()> onCloseRequested;

    void closeButtonPressed() override;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginEditorWindow)
};

}  // namespace vstdelayest::ui::widgets
