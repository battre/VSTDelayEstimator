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

#include <functional>
#include <optional>
#include <stdexcept>
#include <string>

#include <juce_core/juce_core.h>

#include "YamlInclude.h"

namespace vstdelayest::io
{

/** Thrown by every YamlIO function on parse / I/O error.  Wraps the underlying
 *  yaml-cpp / juce::File error so callers (UI, tests) only need to catch one
 *  exception type. */
class YamlIOError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

/** Tiny facade over yaml-cpp + juce::File for project-level YAML files.
 *  All members are free functions so this header has no state and is trivial
 *  to mock in tests. */
namespace YamlIO
{
    /** Parse a YAML file from disk.
     *  @throws YamlIOError on missing file, I/O error, or malformed YAML. */
    YAML::Node load (const juce::File& path);

    /** Write @a node to @a path atomically: emit to a sibling .tmp file,
     *  then move it onto @a path via juce::TemporaryFile.
     *  Creates the parent directory if missing.
     *  @throws YamlIOError on emit / I/O failure. */
    void saveAtomic (const juce::File& path, const YAML::Node& node);

    /** Deep-copy the YAML at @a src to @a dst, optionally rewriting the
     *  top-level `name:` field to @a newName.  No back-reference is written
     *  into the destination.  @a dst must not already exist (refuses to
     *  overwrite to avoid silent destruction).
     *  @throws YamlIOError on parse / write failure or pre-existing dst. */
    void duplicate (const juce::File& src,
                    const juce::File& dst,
                    std::optional<std::string> newName = std::nullopt);

    /** Partial-write helper used by analyze / audition write-back.  Loads
     *  @a path into a YAML::Node, hands it to @a mutator, then re-emits
     *  via saveAtomic.  Keys not touched by @a mutator are preserved as-is.
     *  @throws YamlIOError on load / save failure. */
    void mutate (const juce::File& path,
                 const std::function<void (YAML::Node&)>& mutator);
}

}  // namespace vstdelayest::io
