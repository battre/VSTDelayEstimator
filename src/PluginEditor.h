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

#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include <audio_plugin/app/AppShell.h>

#include "PluginProcessor.h"

namespace vstdelayest
{

/** Top-level editor for VST Delay Estimator.  Owns the `AppShell`, which
 *  drives the entire UI (welcome screen + sidebar + step pages).  The
 *  editor itself stays a thin AudioProcessorEditor wrapper so the
 *  standalone and VST3 forms share the same UI tree. */
class PluginEditor final : public juce::AudioProcessorEditor
{
public:
    explicit PluginEditor (PluginProcessor& p);
    ~PluginEditor() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

private:
    PluginProcessor&                   pluginProcessor;
    std::unique_ptr<app::AppShell>     shell;

    static constexpr int kInitialWidth  { 1100 };
    static constexpr int kInitialHeight { 720 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginEditor)
};

}  // namespace vstdelayest
