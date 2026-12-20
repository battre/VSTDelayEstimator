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

#include "Project.h"
#include "../hosting/HostedPluginManager.h"

namespace vstdelayest::project::PluginLoader
{

/** Outcome of restoring the project's persisted plugin + patch into the
 *  hosted-plugin manager.  `pluginId` is non-zero only when the plugin
 *  successfully instantiated.  `description` is filled even when patch
 *  state was missing or failed to apply, so callers can update their UI
 *  to reflect the loaded plugin. */
struct RestoreResult
{
    std::uint32_t            pluginId      { 0 };
    juce::PluginDescription  description   {};
    bool                     pluginLoaded  { false };
    bool                     patchApplied  { false };
    juce::String             errorMessage;
};

/** Read `plugin.yaml` (and optionally `patch.yaml`) from @a project and
 *  load both into @a manager.  Idempotent: if the manager already has
 *  the plugin loaded (e.g. the user re-opens the same project without
 *  closing it first), the previous instance is unloaded first.
 *
 *  Returns a `RestoreResult` describing what happened.  Never throws —
 *  errors are reported through `errorMessage` so callers can decide
 *  whether to surface a dialog. */
RestoreResult restorePluginAndPatch (Project&                       project,
                                       hosting::HostedPluginManager&  manager,
                                       bool                           allowBatchPlanFallback = true);

}  // namespace vstdelayest::project::PluginLoader
