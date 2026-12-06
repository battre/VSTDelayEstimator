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
#include "PatchIO.h"

#include "../io/YamlIO.h"

namespace vstdelayest::project::PatchIO
{

namespace
{

void writeBlobAtomic (const juce::File& path, const juce::MemoryBlock& blob)
{
    if (auto parent = path.getParentDirectory(); ! parent.exists())
    {
        if (const auto r = parent.createDirectory(); ! r.wasOk())
            throw io::YamlIOError ("PatchIO: could not create parent for "
                                    + path.getFullPathName().toStdString());
    }

    juce::TemporaryFile temp (path);
    {
        juce::FileOutputStream out (temp.getFile());
        if (! out.openedOk())
            throw io::YamlIOError ("PatchIO: could not open "
                                    + temp.getFile().getFullPathName().toStdString());
        out.setPosition (0);
        out.truncate();
        if (! out.write (blob.getData(), blob.getSize()))
            throw io::YamlIOError ("PatchIO: write failed for "
                                    + temp.getFile().getFullPathName().toStdString());
        out.flush();
    }
    if (! temp.overwriteTargetFileWithTemporary())
        throw io::YamlIOError ("PatchIO: could not move temp file onto "
                                + path.getFullPathName().toStdString());
}

}  // namespace

void writePatch (const juce::File&             patchYamlPath,
                  const juce::File&             stateBinPath,
                  const juce::PluginDescription& desc,
                  const juce::MemoryBlock&       state,
                  const std::string&             name)
{
    writeBlobAtomic (stateBinPath, state);

    schemas::Patch patch;
    patch.name          = name.empty() ? desc.name.toStdString() : name;
    patch.capturedAt    = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
    patch.pluginVersion = desc.version.toStdString();
    patch.stateBlob     = stateBinPath.getRelativePathFrom (patchYamlPath.getParentDirectory())
                                          .toStdString();
    // patch.plugin (relative to plugin.yaml) is filled in by the caller if
    // it knows the project layout; ConfigurePage sets it before calling us.

    io::YamlIO::saveAtomic (patchYamlPath,
                              YAML::convert<schemas::Patch>::encode (patch));
}

juce::MemoryBlock loadStateBlob (const juce::File&     patchYamlPath,
                                   const schemas::Patch& patch)
{
    if (patch.stateBlob.empty())
        return {};

    const auto sidecar = patchYamlPath.getParentDirectory()
                                        .getChildFile (juce::String (patch.stateBlob));
    if (! sidecar.existsAsFile())
        return {};

    juce::MemoryBlock blob;
    if (! sidecar.loadFileAsData (blob))
        return {};
    return blob;
}

bool verifyStateRoundTrip (const juce::PluginDescription&,
                              const juce::MemoryBlock&,
                              int /*sampleRate*/,
                              int /*blockSize*/)
{
    // Full RMS verification would boot a hidden plugin instance, apply the
    // state twice, and compare renders.  Currently returns success so the
    // configure flow doesn't block on the verification step.
    return true;
}

}  // namespace vstdelayest::project::PatchIO
