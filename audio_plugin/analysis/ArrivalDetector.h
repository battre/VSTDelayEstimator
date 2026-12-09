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

#include <optional>
#include <vector>

#include "PitchDetector.h"

namespace vstdelayest::analysis::ArrivalDetector
{

struct Options
{
    /** Drop frames whose confidence falls below this value before
     *  evaluating the cents tolerance. */
    float confidenceThreshold { 0.8f };

    /** Half-width of the in-band window around the target pitch, in cents. */
    float centsTolerance { 20.0f };

    /** Minimum duration (in seconds) the signal must stay continuously
     *  in-band starting at the candidate frame for it to count as arrival. */
    double minSustainedSeconds { 0.050 };
};

/** Locate the time at which the signal's pitch first arrives at @a
 *  targetMidiNote and stays there.
 *
 *  An arrival is the first frame F at or after @a noteOnTimeSeconds such that:
 *    - F.timeSeconds ≥ noteOnTimeSeconds,
 *    - F has confidence ≥ options.confidenceThreshold,
 *    - F's frequency is within ±options.centsTolerance of target,
 *    - every subsequent frame whose centre lies inside
 *      [F.timeSeconds, F.timeSeconds + minSustainedSeconds) is also
 *      confident and in-band.
 *
 *  Frames earlier than @a noteOnTimeSeconds are ignored so pre-roll audio
 *  (e.g. a lingering reverb tail from a previous note) cannot trigger an
 *  arrival before note-on.  Returns the frame's `timeSeconds` minus
 *  @a noteOnTimeSeconds, or nullopt if the signal never stably arrives at
 *  the target.
 *
 *  @param frames               Output of a PitchDetector run.
 *  @param targetMidiNote       Target MIDI note number (0..127).
 *  @param noteOnTimeSeconds    Subtracted from the matched frame's time
 *                              before returning; pass 0 to get the absolute
 *                              frame time.
 *  @param opts                 Tolerance / sustain settings; see Options. */
[[nodiscard]] std::optional<double> firstArrivalTime (
    const std::vector<PitchFrame>& frames,
    int                            targetMidiNote,
    double                         noteOnTimeSeconds = 0.0,
    const Options&                 opts              = {});

/** Convenience: convert a MIDI note number to its concert frequency in Hz
 *  (A4 = MIDI 69 = 440 Hz). */
[[nodiscard]] double midiNoteToHz (int midiNote) noexcept;

/** Cents offset of @a frequencyHz from the equal-tempered pitch of
 *  @a targetMidiNote.  Returns 0 if either input is non-positive. */
[[nodiscard]] double centsFromTarget (float frequencyHz, int targetMidiNote) noexcept;

}  // namespace vstdelayest::analysis::ArrivalDetector
