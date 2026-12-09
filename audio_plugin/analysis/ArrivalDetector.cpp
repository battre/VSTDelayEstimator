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
#include "ArrivalDetector.h"

#include <cmath>

namespace vstdelayest::analysis::ArrivalDetector
{

double midiNoteToHz (int midiNote) noexcept
{
    return 440.0 * std::pow (2.0, (midiNote - 69) / 12.0);
}

double centsFromTarget (float frequencyHz, int targetMidiNote) noexcept
{
    if (frequencyHz <= 0.0f)
        return 0.0;
    const double targetHz = midiNoteToHz (targetMidiNote);
    if (targetHz <= 0.0)
        return 0.0;
    return 1200.0 * std::log2 (static_cast<double> (frequencyHz) / targetHz);
}

namespace
{

bool isInBand (const PitchFrame& f, int targetMidiNote, const Options& opts)
{
    if (f.confidence < opts.confidenceThreshold || f.frequencyHz <= 0.0f)
        return false;
    return std::abs (centsFromTarget (f.frequencyHz, targetMidiNote))
            <= opts.centsTolerance;
}

}  // namespace

std::optional<double> firstArrivalTime (const std::vector<PitchFrame>& frames,
                                          int                            targetMidiNote,
                                          double                         noteOnTimeSeconds,
                                          const Options&                 opts)
{
    if (frames.empty())
        return std::nullopt;

    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        if (frames[i].timeSeconds < noteOnTimeSeconds)
            continue;
        if (! isInBand (frames[i], targetMidiNote, opts))
            continue;

        const double startTime    = frames[i].timeSeconds;
        const double sustainUntil = startTime + opts.minSustainedSeconds;

        bool sustained = true;
        for (std::size_t j = i + 1; j < frames.size(); ++j)
        {
            if (frames[j].timeSeconds >= sustainUntil)
                break;
            if (! isInBand (frames[j], targetMidiNote, opts))
            {
                sustained = false;
                break;
            }
        }

        if (! sustained)
            continue;

        // Refuse arrivals where there isn't enough trailing data to reach
        // sustainUntil — otherwise we'd report a "stable" arrival in the
        // last frame just because there's no later evidence to refute it.
        if (frames.back().timeSeconds < sustainUntil - 1e-9)
            return std::nullopt;

        return startTime - noteOnTimeSeconds;
    }
    return std::nullopt;
}

}  // namespace vstdelayest::analysis::ArrivalDetector
