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

#include <cstdint>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

namespace vstdelayest::hosting
{

/** Plain data describing one loaded hosted-plugin instance.  Owned by
 *  HostedPluginManager; lives on the message thread only. */
struct HostedPlugin
{
    /** Stable identifier assigned by HostedPluginManager on load.  Never zero
     *  for a live plugin; persists across prepareToPlay() calls. */
    std::uint32_t id { 0 };

    /** Display name from PluginDescription::name. */
    juce::String name;

    /** User-assigned label override; empty means "use name". */
    juce::String label;

    /** Description used to re-create the instance from disk. */
    juce::PluginDescription description;

    /** Opaque state blob captured by AudioPluginInstance::getStateInformation
     *  the last time the patch was saved.  May be empty for a fresh load. */
    juce::MemoryBlock savedState;

    bool isLoaded  { false };

    /** Set by HostedPluginManager when a try/catch around processBlock() or
     *  setStateInformation() catches an exception. */
    bool hasCrashed { false };

    /** Convenience: returns label if non-empty, otherwise name. */
    [[nodiscard]] juce::String displayLabel() const
    {
        return label.isNotEmpty() ? label : name;
    }
};

}  // namespace vstdelayest::hosting
