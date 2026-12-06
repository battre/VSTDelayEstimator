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

// Single source of truth for pulling in yaml-cpp.  Wraps the include in a
// JUCE warning-suppression block because yaml-cpp 0.8 fires -Wshadow inside
// its own headers (declarations like `enum value { Default, Block, Flow }`
// shadow names from other yaml-cpp headers).  The warnings are cosmetic and
// out of our control; this header keeps the suppression in one place so
// every schema / IO header that consumes yaml-cpp does so cleanly.
//
// All audio_plugin headers should include this instead of <yaml-cpp/yaml.h>
// directly.

#include <juce_core/juce_core.h>

JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE ("-Wshadow", "-Wshadow-all")
#include <yaml-cpp/yaml.h>
JUCE_END_IGNORE_WARNINGS_GCC_LIKE
