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
#include "ArticulationFormIo.h"

#include "../../io/YamlIO.h"

namespace vstdelayest::ui::pages::ArticulationFormIo
{

namespace
{

/** Replace the form-editable keys of @a node with values from @a art.
 *  Leaves non-form keys (`patch`, `cc_ramp`, `round_robin`,
 *  `recommended_track_delay_ms`, `recommended_track_delay_ms_by_velocity`,
 *  `chosen_track_delay_ms`) untouched. */
void overwriteFormFields (YAML::Node& node, const schemas::Articulation& art)
{
    auto fresh = YAML::convert<schemas::Articulation>::encode (art);

    static constexpr const char* kFormFields[] = {
        "schema", "name", "type",
        "prefix", "reset_ccs", "range", "legato",
        "short_onset", "legato_onset", "sustain_onset",
        // Per-articulation overrides for the project's measurement
        // defaults.  Absent in `fresh` → removed from `node` (inherit).
        "velocities", "cc1", "cc11", "repetitions", "warmup_repetitions",
        "sounding_offset_semitones"
    };
    for (const auto* key : kFormFields)
    {
        if (fresh[key])
            node[key] = fresh[key];
        else
            node.remove (key);
    }
}

}  // namespace

schemas::Articulation load (const juce::File& path)
{
    return io::YamlIO::load (path).as<schemas::Articulation>();
}

void save (const juce::File& path, const schemas::Articulation& art)
{
    if (! path.existsAsFile())
    {
        // Fresh file: write the form's view straight through.
        io::YamlIO::saveAtomic (path, YAML::convert<schemas::Articulation>::encode (art));
        return;
    }

    // Existing file: preserve non-form fields by mutating only the
    // form-editable subset.
    io::YamlIO::mutate (path, [&] (YAML::Node& node)
    {
        overwriteFormFields (node, art);
    });
}

void saveRenamed (const juce::File& sourceFile,
                  const juce::File& targetFile,
                  const schemas::Articulation& art)
{
    if (sourceFile == targetFile || ! sourceFile.existsAsFile())
    {
        save (targetFile, art);
        return;
    }

    auto node = io::YamlIO::load (sourceFile);
    overwriteFormFields (node, art);
    io::YamlIO::saveAtomic (targetFile, node);
    sourceFile.deleteFile();
}

CopyRangeAndResetCcsResult copyRangeAndResetCcsToAll (
    const juce::File& sourceFile,
    const std::vector<juce::File>& targetFiles,
    const schemas::PlayableRange& range,
    const std::vector<schemas::ResetCc>& resetCcs)
{
    CopyRangeAndResetCcsResult result;
    const auto sourcePath = sourceFile.getFullPathName();

    for (const auto& target : targetFiles)
    {
        if (target.getFullPathName() == sourcePath)
            continue;

        try
        {
            auto art = load (target);
            art.range    = range;
            art.resetCcs = resetCcs;
            save (target, art);
            ++result.updated;
        }
        catch (const std::exception&)
        {
            ++result.failed;
        }
    }

    return result;
}

}  // namespace vstdelayest::ui::pages::ArticulationFormIo
