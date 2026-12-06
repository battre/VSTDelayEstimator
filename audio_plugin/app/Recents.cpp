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
#include "Recents.h"

#include <algorithm>

namespace vstdelayest::app
{

namespace
{

constexpr const char* kRootElement   = "VSTDelayEstimatorState";
constexpr const char* kRecentsElem   = "Recents";
constexpr const char* kEntryElem     = "Project";
constexpr const char* kPathAttribute = "path";

bool sameDirectory (const juce::File& a, const juce::File& b) noexcept
{
    return a.getFullPathName() == b.getFullPathName();
}

}  // namespace

juce::File Recents::defaultStateFile()
{
    auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("VSTDelayEstimator");
    dir.createDirectory();
    return dir.getChildFile ("state.xml");
}

Recents::Recents() : Recents (defaultStateFile()) {}

Recents::Recents (juce::File stateFile)
    : stateFilePath (std::move (stateFile))
{
    load();
}

void Recents::reload() { load(); }

void Recents::load()
{
    items.clear();
    if (! stateFilePath.existsAsFile())
        return;

    auto xml = juce::parseXML (stateFilePath);
    if (xml == nullptr || ! xml->hasTagName (kRootElement))
        return;

    if (auto* recents = xml->getChildByName (kRecentsElem))
    {
        for (auto* child : recents->getChildIterator())
        {
            if (! child->hasTagName (kEntryElem))
                continue;
            const auto path = child->getStringAttribute (kPathAttribute);
            if (path.isEmpty())
                continue;
            items.emplace_back (path);
        }
    }

    // Drop entries whose project directory no longer exists on disk.  The
    // saved order is preserved (most-recent first); we just compact gaps.
    const auto sizeBefore = items.size();
    items.erase (std::remove_if (items.begin(), items.end(),
                                  [] (const juce::File& f) { return ! f.isDirectory(); }),
                  items.end());

    if (static_cast<int> (items.size()) > kMaxEntries)
        items.resize (static_cast<std::size_t> (kMaxEntries));

    // Rewrite if anything was pruned so the next launch starts clean.
    if (items.size() != sizeBefore)
        save();
}

void Recents::save() const
{
    juce::XmlElement root (kRootElement);
    auto* recents = root.createNewChildElement (kRecentsElem);
    for (const auto& f : items)
    {
        auto* entry = recents->createNewChildElement (kEntryElem);
        entry->setAttribute (kPathAttribute, f.getFullPathName());
    }

    if (const auto parent = stateFilePath.getParentDirectory();
        ! parent.exists())
    {
        parent.createDirectory();
    }

    if (! root.writeTo (stateFilePath))
    {
        juce::Logger::writeToLog ("Recents::save: could not write "
                                  + stateFilePath.getFullPathName());
    }
}

void Recents::add (const juce::File& dir)
{
    items.erase (std::remove_if (items.begin(), items.end(),
                                  [&] (const juce::File& f) { return sameDirectory (f, dir); }),
                  items.end());
    items.insert (items.begin(), dir);
    if (static_cast<int> (items.size()) > kMaxEntries)
        items.resize (static_cast<std::size_t> (kMaxEntries));
    save();
}

void Recents::remove (const juce::File& dir)
{
    items.erase (std::remove_if (items.begin(), items.end(),
                                  [&] (const juce::File& f) { return sameDirectory (f, dir); }),
                  items.end());
    save();
}

void Recents::clear()
{
    items.clear();
    save();
}

}  // namespace vstdelayest::app
