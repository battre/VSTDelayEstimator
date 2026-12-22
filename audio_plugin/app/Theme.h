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

#include <juce_graphics/juce_graphics.h>

namespace vstdelayest::theme
{

// A small, deliberately quiet palette so visualisation tints (RMS curves,
// pitch overlays) stand out against a neutral chrome.  Adjust here once;
// every component reads from these constants rather than hard-coding.

inline constexpr juce::uint32 kBackground       = 0xff1c1f24;  // app background
inline constexpr juce::uint32 kSurface          = 0xff262a31;  // sidebar / panels
inline constexpr juce::uint32 kSurfaceHi        = 0xff323742;  // selected sidebar row
inline constexpr juce::uint32 kBorder           = 0xff3d4350;
inline constexpr juce::uint32 kTextPrimary      = 0xfff0f2f5;
inline constexpr juce::uint32 kTextDim          = 0xff9aa0ad;
inline constexpr juce::uint32 kAccent           = 0xff5cb6ff;  // active step + buttons
inline constexpr juce::uint32 kSuccess          = 0xff7ddc8d;  // step done
inline constexpr juce::uint32 kPending          = 0xff5d6473;  // step pending
inline constexpr juce::uint32 kDanger           = 0xffe05d5d;  // crash / error banner

inline juce::Colour bg()         noexcept { return juce::Colour (kBackground);  }
inline juce::Colour surface()    noexcept { return juce::Colour (kSurface);     }
inline juce::Colour surfaceHi()  noexcept { return juce::Colour (kSurfaceHi);   }
inline juce::Colour border()     noexcept { return juce::Colour (kBorder);      }
inline juce::Colour text()       noexcept { return juce::Colour (kTextPrimary); }
inline juce::Colour textDim()    noexcept { return juce::Colour (kTextDim);     }
inline juce::Colour accent()     noexcept { return juce::Colour (kAccent);      }
inline juce::Colour success()    noexcept { return juce::Colour (kSuccess);     }
inline juce::Colour pending()    noexcept { return juce::Colour (kPending);     }
inline juce::Colour danger()     noexcept { return juce::Colour (kDanger);      }

}  // namespace vstdelayest::theme
