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

/** Extract the digit run that follows @a prefix inside @a id, or nullopt
 *  if @a prefix isn't found. */
std::optional<int> findCellIdInt (const std::string& id, const char* prefix)
{
    const auto pos = id.find (prefix);
    if (pos == std::string::npos)
        return std::nullopt;
    const auto digitsStart = pos + std::string (prefix).size();
    auto digitsEnd = digitsStart;
    while (digitsEnd < id.size()
           && std::isdigit (static_cast<unsigned char> (id[digitsEnd])))
        ++digitsEnd;
    if (digitsEnd == digitsStart)
        return std::nullopt;
    try { return std::stoi (id.substr (digitsStart, digitsEnd - digitsStart)); }
    catch (...) { return std::nullopt; }
}

}  // namespace

std::string sanitiseArticulationKey (const std::string& s)
{
    std::string out;
    out.reserve (s.size());
    for (const auto c : s)
    {
        if (std::isalnum (static_cast<unsigned char> (c)))
        {
            out += static_cast<char> (std::tolower (static_cast<unsigned char> (c)));
        }
        else if (c == '-')
        {
            out += c;
        }
        else if (c == '_')
        {
            // Collapse consecutive underscores so "__" never appears inside
            // the articulation key (which is delimited from "__n..." by "__").
            if (out.empty() || out.back() != '_')
                out += '_';
        }
        // Everything else dropped — keeps cell IDs filesystem-safe across OS.
    }
    // Strip trailing underscore so "<key>__n<note>" never becomes "<key>___n<note>".
    while (! out.empty() && out.back() == '_')
        out.pop_back();
    return out.empty() ? std::string { "art" } : out;
}

std::string cellId (const Cell& c)
{
    std::ostringstream s;
    s << sanitiseArticulationKey (c.articulationName) << "__n" << c.midiNote;

    if (c.previousNote.has_value())
    {
        s << "from" << *c.previousNote;
        if (c.direction.has_value())
            s << "_" << schemas::toString (*c.direction);
    }

    s << "__v" << c.velocity;
    if (c.cc1 >= 0)
        s << "__c1_" << c.cc1;
    if (c.cc11 >= 0)
        s << "__c11_" << c.cc11;
    s << "__r" << c.repetitionIndex;
    if (c.isWarmup)
        s << "__warmup";
    return s.str();
}

std::optional<ParsedCellId> parseCellId (const std::string& id)
{
    // Format: <name>__n<note>[from<n>[_dir]]__v<vel>[__c1_<v>__c11_<v>]__r<rep>[__warmup]
    ParsedCellId p;
    const auto firstSep = id.find ("__");
    if (firstSep == std::string::npos)
        return std::nullopt;
    p.articulationKey = id.substr (0, firstSep);

    // Note: "__n<digits>"
    const auto nPos = id.find ("__n", firstSep);
    if (nPos == std::string::npos)
        return std::nullopt;
    auto nDigitsStart = nPos + 3;
    auto nDigitsEnd   = nDigitsStart;
    while (nDigitsEnd < id.size()
           && std::isdigit (static_cast<unsigned char> (id[nDigitsEnd])))
        ++nDigitsEnd;
    if (nDigitsEnd == nDigitsStart)
        return std::nullopt;
    try { p.note = std::stoi (id.substr (nDigitsStart, nDigitsEnd - nDigitsStart)); }
    catch (...) { return std::nullopt; }

    // Optional legato suffix: "from<digits>_<dir>"
    if (nDigitsEnd + 4 <= id.size()
        && id.compare (nDigitsEnd, 4, "from") == 0)
    {
        auto startDigits = nDigitsEnd + 4;
        auto pos = startDigits;
        while (pos < id.size()
               && std::isdigit (static_cast<unsigned char> (id[pos])))
            ++pos;
        if (pos > startDigits)
        {
            try { p.startNote = std::stoi (id.substr (startDigits, pos - startDigits)); }
            catch (...) { /* ignore — leave unset */ }
        }
        if (pos < id.size() && id[pos] == '_')
        {
            ++pos;
            const auto dirEnd = std::min (id.find ("__", pos), id.size());
            if (dirEnd > pos)
                p.direction = id.substr (pos, dirEnd - pos);
        }
    }

    // Velocity: "__v<digits>"
    auto vPos = id.find ("__v", firstSep);
    if (vPos == std::string::npos)
        return std::nullopt;
    vPos += 3;
    auto vEnd = id.find ("__", vPos);
    if (vEnd == std::string::npos)
        vEnd = id.size();
    try { p.velocity = std::stoi (id.substr (vPos, vEnd - vPos)); }
    catch (...) { return std::nullopt; }

    // Optional CC1 / CC11 segments — newer runs include them in the id;
    // older runs predate the segments and just stay nullopt here so the
    // Analyze tab can still group/split everything that has them while
    // legacy rows fall into a single bucket.
    p.cc1        = findCellIdInt (id, "__c1_");
    p.cc11       = findCellIdInt (id, "__c11_");
    p.repetition = findCellIdInt (id, "__r").value_or (0);

    p.warmup = id.find ("__warmup") != std::string::npos;
    return p;
}

}  // namespace vstdelayest::measure
