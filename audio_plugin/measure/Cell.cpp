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
#include "Cell.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace vstdelayest::measure
{

namespace
{

std::string sanitiseName (const std::string& s)
{
    std::string out;
    out.reserve (s.size());
    for (const auto c : s)
    {
        if (std::isalnum (static_cast<unsigned char> (c)))
            out += static_cast<char> (std::tolower (static_cast<unsigned char> (c)));
        else if (c == '-' || c == '_')
            out += c;
        // Everything else dropped — keeps cell IDs filesystem-safe across OS.
    }
    return out.empty() ? std::string { "art" } : out;
}

}  // namespace

std::string cellId (const Cell& c)
{
    std::ostringstream s;
    s << sanitiseName (c.articulationName) << "__n" << c.midiNote;

    if (c.previousNote.has_value())
    {
        s << "from" << *c.previousNote;
        if (c.direction.has_value())
            s << "_" << schemas::toString (*c.direction);
    }

    s << "__v" << c.velocity
      << "__c1_"  << c.cc1
      << "__c11_" << c.cc11
      << "__r"  << c.repetitionIndex;
    if (c.isWarmup)
        s << "__warmup";
    return s.str();
}

}  // namespace vstdelayest::measure
