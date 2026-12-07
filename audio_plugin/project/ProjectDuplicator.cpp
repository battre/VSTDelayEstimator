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
#include "ProjectDuplicator.h"

#include <algorithm>

#include "../io/YamlIO.h"

namespace vstdelayest::project::ProjectDuplicator
{

namespace
{

constexpr const char* kProjectYamlName = "project.yaml";

bool isExcludedDir (const juce::File& fileInsideSource,
                    const juce::File& source,
                    bool              excludeRunsAndChecks,
                    bool              excludePatches)
{
    const auto rel = fileInsideSource.getRelativePathFrom (source).replaceCharacter ('\\', '/');
    if (excludeRunsAndChecks
        && (rel == "runs"   || rel.startsWith ("runs/")
            || rel == "checks" || rel.startsWith ("checks/")))
        return true;
    if (excludePatches && (rel == "patches" || rel.startsWith ("patches/")))
        return true;
    return false;
}

void collectFiles (const juce::File&        root,
                    const juce::File&        source,
                    bool                     excludeRunsAndChecks,
                    bool                     excludePatches,
                    juce::Array<juce::File>& outFiles,
                    juce::Array<juce::File>& outDirs)
{
    if (! root.isDirectory())
        return;

    for (const auto& entry : juce::RangedDirectoryIterator (
             root, /*recursive*/ false,
             "*", juce::File::findFilesAndDirectories))
    {
        const auto f = entry.getFile();
        if (isExcludedDir (f, source, excludeRunsAndChecks, excludePatches))
            continue;
        if (f.isDirectory())
        {
            outDirs.add (f);
            collectFiles (f, source, excludeRunsAndChecks, excludePatches, outFiles, outDirs);
        }
        else
        {
            outFiles.add (f);
        }
    }
}

void rewriteProjectYaml (const juce::File&  dst,
                         const std::string& newName,
                         bool               clearRunsAndChecks,
                         bool               clearPatch)
{
    const auto path = dst.getChildFile (kProjectYamlName);
    if (! path.existsAsFile())
        return;

    const std::string effectiveName = newName.empty()
                                          ? dst.getFileName().toStdString()
                                          : newName;

    io::YamlIO::mutate (path, [&] (YAML::Node& n)
    {
        n["name"] = effectiveName;
        if (clearRunsAndChecks)
        {
            n.remove ("last_run_dir");
            n.remove ("last_report");
        }
        if (clearPatch)
        {
            n.remove ("patch_yaml");
        }
    });
}

void sanitizeClonedArticulations (const juce::File& dst)
{
    const auto artDir = dst.getChildFile ("articulations");
    if (! artDir.isDirectory())
        return;

    for (const auto& entry : juce::RangedDirectoryIterator (
             artDir, /*recursive*/ false, "*.yaml", juce::File::findFiles))
    {
        io::YamlIO::mutate (entry.getFile(), [] (YAML::Node& n)
        {
            n.remove ("patch");
            n.remove ("round_robin");
            n.remove ("recommended_track_delay_ms");
            n.remove ("recommended_track_delay_ms_by_velocity");
            n.remove ("chosen_track_delay_ms");
        });
    }
}

void copyProjectTree (const juce::File&            source,
                      const juce::File&            destination,
                      bool                         excludeRunsAndChecks,
                      bool                         excludePatches,
                      const std::string&           newName,
                      bool                         clearPatchAndArticulationResults,
                      std::function<void (double)> onProgress)
{
    if (! source.isDirectory())
        throw DuplicationError ("source directory does not exist: "
                                  + source.getFullPathName().toStdString());
    if (! source.getChildFile (kProjectYamlName).existsAsFile())
        throw DuplicationError ("source is not a project (no project.yaml): "
                                  + source.getFullPathName().toStdString());
    if (destination.getChildFile (kProjectYamlName).existsAsFile())
        throw DuplicationError ("destination already contains a project.yaml: "
                                  + destination.getFullPathName().toStdString());
    if (source == destination)
        throw DuplicationError ("source and destination are the same directory");
    if (destination.isAChildOf (source))
        throw DuplicationError ("destination cannot be inside the source directory: "
                                  + destination.getFullPathName().toStdString());

    const bool destPreExisted = destination.isDirectory();
    if (! destPreExisted)
    {
        if (auto r = destination.createDirectory(); r.failed())
            throw DuplicationError ("could not create destination directory: "
                                      + r.getErrorMessage().toStdString());
    }

    juce::Array<juce::File> files;
    juce::Array<juce::File> dirs;
    collectFiles (source, source, excludeRunsAndChecks, excludePatches, files, dirs);

    auto cleanupOnFailure = [&]
    {
        // Remove only what we created so we don't nuke a pre-existing dir.
        if (! destPreExisted)
            destination.deleteRecursively();
    };

    try
    {
        // Create directory skeleton first so file copies don't race.
        for (const auto& d : dirs)
        {
            const auto rel    = d.getRelativePathFrom (source);
            const auto target = destination.getChildFile (rel);
            if (auto r = target.createDirectory(); r.failed())
                throw DuplicationError ("could not create " + target.getFullPathName().toStdString()
                                          + ": " + r.getErrorMessage().toStdString());
        }

        const int total = std::max (1, files.size());
        for (int i = 0; i < files.size(); ++i)
        {
            const auto& f      = files.getReference (i);
            const auto  rel    = f.getRelativePathFrom (source);
            const auto  target = destination.getChildFile (rel);
            target.getParentDirectory().createDirectory();
            if (! f.copyFileTo (target))
                throw DuplicationError ("copy failed: " + f.getFullPathName().toStdString()
                                          + " → " + target.getFullPathName().toStdString());
            if (onProgress)
                onProgress (static_cast<double> (i + 1) / total);
        }

        rewriteProjectYaml (destination, newName, excludeRunsAndChecks,
                            clearPatchAndArticulationResults);
        if (clearPatchAndArticulationResults)
            sanitizeClonedArticulations (destination);
    }
    catch (...)
    {
        cleanupOnFailure();
        throw;
    }
}

}  // namespace

void duplicate (const juce::File& source,
                  const juce::File& destination,
                  const Options&    opts,
                  std::function<void (double)> onProgress)
{
    copyProjectTree (source, destination,
                     /*excludeRunsAndChecks*/ ! opts.includeRunsAndChecks,
                     /*excludePatches*/ false,
                     opts.newName,
                     /*clearPatchAndArticulationResults*/ false,
                     std::move (onProgress));
}

void cloneForNextPatch (const juce::File&            source,
                        const juce::File&            destination,
                        const std::string&           newName,
                        std::function<void (double)> onProgress)
{
    copyProjectTree (source, destination,
                     /*excludeRunsAndChecks*/ true,
                     /*excludePatches*/ true,
                     newName,
                     /*clearPatchAndArticulationResults*/ true,
                     std::move (onProgress));
}

}  // namespace vstdelayest::project::ProjectDuplicator
