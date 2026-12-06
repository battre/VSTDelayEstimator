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

namespace vstdelayest::measure
{

/** Convert a millisecond duration to samples at @a sampleRate.
 *  Plain integer division — caller is responsible for any rounding policy
 *  it cares about beyond truncation. */
constexpr int msToSamples (int milliseconds, int sampleRate) noexcept
{
    return (milliseconds * sampleRate) / 1'000;
}

}  // namespace vstdelayest::measure
