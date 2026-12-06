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

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

namespace vstdelayest::io::AudioIO
{

/** Write @a audio to @a path as a 24-bit PCM WAV at @a sampleRate.
 *
 *  Overwrites any existing file at @a path.  Throws std::runtime_error on
 *  any I/O failure (including failure to create the parent directory). */
void writeWav (const juce::File&                path,
                const juce::AudioBuffer<float>&  audio,
                double                           sampleRate);

}  // namespace vstdelayest::io::AudioIO
