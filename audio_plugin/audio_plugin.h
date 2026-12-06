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
/*******************************************************************************

 BEGIN_JUCE_MODULE_DECLARATION

  ID:               audio_plugin
  vendor:           VSTDelayEstimator
  version:          0.1.0
  name:             VST Delay Estimator Engine
  description:      Plugin hosting, measurement, analysis, and audition engine
                    for VST Delay Estimator.
  website:
  license:          MIT

  dependencies:     juce_audio_processors juce_audio_devices juce_audio_utils juce_audio_formats juce_gui_basics juce_gui_extra juce_data_structures juce_dsp

 END_JUCE_MODULE_DECLARATION

*******************************************************************************/

#pragma once

// Standard headers JUCE 8 needs explicitly under -std=c++23 (no GNU extensions).
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <vector>

// JUCE module dependency — must be included explicitly so consumers of this
// module (e.g. test executables) have all JUCE types available without having
// to include juce_audio_processors themselves.
#include <juce_audio_processors/juce_audio_processors.h>

// yaml-cpp — suppress its internal enum-shadow warnings, a known issue in
// yaml-cpp 0.8 unrelated to our code.
JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wshadow", "-Wshadow-all")
#include <yaml-cpp/yaml.h>
JUCE_END_IGNORE_WARNINGS_GCC_LIKE

