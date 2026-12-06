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

#include <juce_core/juce_core.h>

namespace vstdelayest::app
{

/** Build a juce::String from a UTF-8 string literal.
 *
 *  Why this exists: `juce::String::String (const char*)` only accepts ASCII
 *  (it asserts on bytes > 127 and silently truncates in release).  For
 *  non-ASCII glyphs — ellipses, middle dots, em dashes — callers must use
 *  `juce::CharPointer_UTF8` explicitly.
 *
 *  C++20 made `u8"..."` a `const char8_t*`, which doesn't implicitly convert
 *  to `const char*`, so we need a `reinterpret_cast` to bridge to JUCE's
 *  `CharPointer_UTF8` (which expects `const char*`).  This helper hides
 *  the cast so call sites read cleanly:
 *
 *      titleLabel.setText (utf8 (u8"Scanning…"), juce::dontSendNotification);
 *      juce::TextButton b { utf8 (u8"New Project…") };
 */
inline juce::String utf8 (const char8_t* s)
{
    return juce::String (juce::CharPointer_UTF8 (
        reinterpret_cast<const char*> (s)));
}

}  // namespace vstdelayest::app
