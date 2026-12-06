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

#include <vector>

#include <juce_core/juce_core.h>

namespace vstdelayest::app
{

/** Persistent list of recently-opened project directories.
 *
 *  Stored as XML at `~/Library/Application Support/VSTDelayEstimator/state.xml`
 *  on macOS (equivalent locations on Linux / Windows via JUCE's
 *  userApplicationDataDirectory).  Capped at 10 entries; `add()` deduplicates
 *  and moves the entry to the front. */
class Recents
{
public:
    static constexpr int kMaxEntries = 10;

    Recents();

    /** Construct against a custom state file path.  Used by tests so the
     *  user's real state.xml is never touched. */
    explicit Recents (juce::File stateFile);

    /** All recent project directories, most-recent first. */
    [[nodiscard]] const std::vector<juce::File>& entries() const noexcept { return items; }

    /** Move @a dir to the front of the list, deduplicating any existing
     *  entry that resolves to the same canonical path.  Truncates to
     *  `kMaxEntries`.  Persists to disk on success. */
    void add (const juce::File& dir);

    /** Remove @a dir from the list (no-op if missing).  Persists to disk. */
    void remove (const juce::File& dir);

    /** Drop everything and persist. */
    void clear();

    /** Re-read the state file from disk, replacing the in-memory list.
     *  Tests can call this to verify what was actually persisted. */
    void reload();

    /** Default location for the state file (one per OS user). */
    [[nodiscard]] static juce::File defaultStateFile();

private:
    juce::File              stateFilePath;
    std::vector<juce::File> items;

    void load();
    void save() const;
};

}  // namespace vstdelayest::app
