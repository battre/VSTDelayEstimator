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
#include "AudioIO.h"

#include <stdexcept>

namespace vstdelayest::io::AudioIO
{

void writeWav (const juce::File&                path,
                const juce::AudioBuffer<float>&  audio,
                double                           sampleRate)
{
    if (auto parent = path.getParentDirectory(); ! parent.exists())
    {
        if (const auto r = parent.createDirectory(); ! r.wasOk())
            throw std::runtime_error ("AudioIO::writeWav: could not create parent directory: "
                                       + r.getErrorMessage().toStdString());
    }

    juce::TemporaryFile tmp (path);
    std::unique_ptr<juce::OutputStream> stream { tmp.getFile().createOutputStream() };
    if (stream == nullptr)
        throw std::runtime_error ("AudioIO::writeWav: could not open output stream for "
                                   + tmp.getFile().getFullPathName().toStdString());

    const auto opts = juce::AudioFormatWriterOptions{}
                          .withSampleRate    (sampleRate)
                          .withNumChannels   (audio.getNumChannels())
                          .withBitsPerSample (24);

    juce::WavAudioFormat fmt;
    auto writer = fmt.createWriterFor (stream, opts);
    if (writer == nullptr)
        throw std::runtime_error ("AudioIO::writeWav: createWriterFor failed for "
                                   + path.getFullPathName().toStdString());

    const bool wrote = writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    writer.reset();   // flush + close before atomic rename

    if (! wrote)
    {
        tmp.deleteTemporaryFile();
        throw std::runtime_error ("AudioIO::writeWav: writeFromAudioSampleBuffer failed for "
                                   + path.getFullPathName().toStdString());
    }

    if (! tmp.overwriteTargetFileWithTemporary())
    {
        tmp.deleteTemporaryFile();
        throw std::runtime_error ("AudioIO::writeWav: could not atomically replace "
                                   + path.getFullPathName().toStdString());
    }
}

}  // namespace vstdelayest::io::AudioIO
