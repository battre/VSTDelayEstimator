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
#include "Phrases.h"

namespace vstdelayest::audition
{

Phrase Phrase::transposed (int centreNote) const
{
    if (events.empty())
        return *this;

    int sum = 0;
    for (const auto& e : events)
        sum += e.note;
    const int currentCentre = sum / static_cast<int> (events.size());
    const int shift = centreNote - currentCentre;
    if (shift == 0)
        return *this;

    Phrase out = *this;
    for (auto& e : out.events)
        e.note = e.note + shift;
    return out;
}

namespace
{

Phrase shortPhrase()
{
    Phrase p;
    p.name        = "short-4-beats";
    p.lengthBeats = 4.0;
    for (int i = 0; i < 4; ++i)
    {
        const double t = static_cast<double> (i);
        p.events.push_back ({ t,        true,  60, 100 });
        p.events.push_back ({ t + 0.5,  false, 60,   0 });
    }
    return p;
}

Phrase sustainPhrase()
{
    Phrase p;
    p.name        = "sustain-2-bars";
    p.lengthBeats = 8.0;
    p.events.push_back ({ 0.0, true,  60, 100 });
    p.events.push_back ({ 3.0, false, 60,   0 });
    p.events.push_back ({ 4.0, true,  60, 100 });
    p.events.push_back ({ 7.0, false, 60,   0 });
    return p;
}

Phrase legatoPhrase()
{
    Phrase p;
    p.name        = "legato-slur-pairs";
    p.lengthBeats = 8.0;
    // First slur: 60 → 62 (overlap by half a beat)
    p.events.push_back ({ 0.0, true,  60, 100 });
    p.events.push_back ({ 2.5, true,  62, 100 });
    p.events.push_back ({ 3.0, false, 60,   0 });
    p.events.push_back ({ 3.5, false, 62,   0 });
    // Second slur back down: 62 → 60
    p.events.push_back ({ 4.0, true,  62, 100 });
    p.events.push_back ({ 6.5, true,  60, 100 });
    p.events.push_back ({ 7.0, false, 62,   0 });
    p.events.push_back ({ 7.5, false, 60,   0 });
    return p;
}

}  // namespace

Phrase defaultPhraseFor (schemas::ArticulationType type)
{
    using T = schemas::ArticulationType;
    switch (type)
    {
        case T::Short:      return shortPhrase();
        case T::Legato:     return legatoPhrase();
        case T::Trill:
        case T::Sustain:
        case T::FromPrefix:
        default:            return sustainPhrase();
    }
}

}  // namespace vstdelayest::audition
