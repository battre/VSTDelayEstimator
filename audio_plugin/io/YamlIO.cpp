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
#include "YamlIO.h"

#include <sstream>

namespace vstdelayest::io
{

namespace YamlIO
{

YAML::Node load (const juce::File& path)
{
    if (! path.existsAsFile())
        throw YamlIOError ("YamlIO::load: file does not exist: "
                           + path.getFullPathName().toStdString());

    const juce::String text = path.loadFileAsString();
    try
    {
        return YAML::Load (text.toStdString());
    }
    catch (const YAML::Exception& e)
    {
        throw YamlIOError ("YamlIO::load: parse error in "
                           + path.getFullPathName().toStdString() + ": "
                           + e.what());
    }
}

void saveAtomic (const juce::File& path, const YAML::Node& node)
{
    YAML::Emitter emitter;
    emitter << node;
    if (! emitter.good())
        throw YamlIOError ("YamlIO::saveAtomic: emitter failed: "
                           + emitter.GetLastError());

    // Make sure the parent directory exists.
    if (const auto parent = path.getParentDirectory();
        ! parent.exists())
    {
        if (const auto r = parent.createDirectory(); ! r.wasOk())
            throw YamlIOError ("YamlIO::saveAtomic: could not create parent directory: "
                               + r.getErrorMessage().toStdString());
    }

    juce::TemporaryFile temp (path);
    {
        juce::FileOutputStream out (temp.getFile());
        if (! out.openedOk())
            throw YamlIOError ("YamlIO::saveAtomic: could not open temp file: "
                               + temp.getFile().getFullPathName().toStdString());

        out.setPosition (0);
        out.truncate();
        const auto written = out.write (emitter.c_str(),
                                        static_cast<size_t> (emitter.size()));
        if (! written)
            throw YamlIOError ("YamlIO::saveAtomic: write failed for "
                               + temp.getFile().getFullPathName().toStdString());
        out.flush();
    }  // closes the stream so the rename can succeed on Windows

    if (! temp.overwriteTargetFileWithTemporary())
        throw YamlIOError ("YamlIO::saveAtomic: could not move temp file onto "
                           + path.getFullPathName().toStdString());
}

void duplicate (const juce::File& src,
                const juce::File& dst,
                std::optional<std::string> newName)
{
    if (dst.exists())
        throw YamlIOError ("YamlIO::duplicate: destination already exists: "
                           + dst.getFullPathName().toStdString());

    auto node = load (src);  // also validates that src parses

    if (newName.has_value())
        node["name"] = *newName;

    saveAtomic (dst, node);
}

void mutate (const juce::File& path,
             const std::function<void (YAML::Node&)>& mutator)
{
    auto node = load (path);
    mutator (node);
    saveAtomic (path, node);
}

}  // namespace YamlIO

}  // namespace vstdelayest::io
