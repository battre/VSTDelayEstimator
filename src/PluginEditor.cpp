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
#include "PluginEditor.h"

namespace vstdelayest
{

PluginEditor::PluginEditor (PluginProcessor& p)
    : juce::AudioProcessorEditor (&p), pluginProcessor (p)
{
    shell = std::make_unique<app::AppShell> (pluginProcessor.getHostedPluginManager(),
                                                  &pluginProcessor.getAuditionEngine());
    addAndMakeVisible (*shell);

    setResizable    (true, true);
    setResizeLimits (640, 480, 4096, 3000);
    setSize         (kInitialWidth, kInitialHeight);
}

PluginEditor::~PluginEditor() = default;

void PluginEditor::paint (juce::Graphics&)
{
    // AppShell paints its own background; nothing to draw at this layer.
}

void PluginEditor::resized()
{
    if (shell != nullptr)
        shell->setBounds (getLocalBounds());
}

}  // namespace vstdelayest
