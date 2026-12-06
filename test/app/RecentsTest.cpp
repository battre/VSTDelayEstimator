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
// Tests for Recents.
//
// Always uses an explicit state file under a tmp dir so the user's real
// ~/Library/Application Support/VSTDelayEstimator/state.xml is untouched.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/app/Recents.h>

namespace
{

class TempStateFile
{
public:
    TempStateFile()
    {
        dir = juce::File::createTempFile ("vstdelayest_recents").getNonexistentSibling();
        dir.createDirectory();
        path = dir.getChildFile ("state.xml");
    }
    ~TempStateFile() { dir.deleteRecursively(); }

    [[nodiscard]] juce::File file() const { return path; }

    [[nodiscard]] juce::File makeProjectDir (const juce::String& leaf) const
    {
        const auto p = dir.getChildFile (leaf);
        p.createDirectory();
        return p;
    }

private:
    juce::File dir;
    juce::File path;
};

}  // namespace

TEST (Recents, EmptyByDefault)
{
    TempStateFile tmp;
    vstdelayest::app::Recents recents (tmp.file());
    EXPECT_TRUE (recents.entries().empty());
}

TEST (Recents, AddPersistsAcrossInstances)
{
    TempStateFile tmp;
    const auto a = tmp.makeProjectDir ("a");
    const auto b = tmp.makeProjectDir ("b");

    {
        vstdelayest::app::Recents recents (tmp.file());
        recents.add (a);
        recents.add (b);
        ASSERT_EQ (recents.entries().size(), 2u);
        EXPECT_EQ (recents.entries()[0].getFileName(), "b");  // most-recent first
        EXPECT_EQ (recents.entries()[1].getFileName(), "a");
    }

    vstdelayest::app::Recents reloaded (tmp.file());
    ASSERT_EQ (reloaded.entries().size(), 2u);
    EXPECT_EQ (reloaded.entries()[0].getFileName(), "b");
    EXPECT_EQ (reloaded.entries()[1].getFileName(), "a");
}

TEST (Recents, AddDeduplicatesAndPromotesToFront)
{
    TempStateFile tmp;
    const auto a = tmp.makeProjectDir ("a");
    const auto b = tmp.makeProjectDir ("b");
    const auto c = tmp.makeProjectDir ("c");

    vstdelayest::app::Recents recents (tmp.file());
    recents.add (a);
    recents.add (b);
    recents.add (c);
    recents.add (a);  // re-add — should move to front, not duplicate

    ASSERT_EQ (recents.entries().size(), 3u);
    EXPECT_EQ (recents.entries()[0].getFileName(), "a");
    EXPECT_EQ (recents.entries()[1].getFileName(), "c");
    EXPECT_EQ (recents.entries()[2].getFileName(), "b");
}

TEST (Recents, CapsAt10Entries)
{
    TempStateFile tmp;
    vstdelayest::app::Recents recents (tmp.file());

    for (int i = 0; i < 15; ++i)
        recents.add (tmp.makeProjectDir ("p" + juce::String (i)));

    ASSERT_EQ (static_cast<int> (recents.entries().size()),
               vstdelayest::app::Recents::kMaxEntries);
    // Most recent is "p14" (the last add); oldest surviving is "p5".
    EXPECT_EQ (recents.entries().front().getFileName(), "p14");
    EXPECT_EQ (recents.entries().back().getFileName(),  "p5");
}

TEST (Recents, RemoveDropsEntryAndPersists)
{
    TempStateFile tmp;
    const auto a = tmp.makeProjectDir ("a");
    const auto b = tmp.makeProjectDir ("b");

    vstdelayest::app::Recents recents (tmp.file());
    recents.add (a);
    recents.add (b);
    recents.remove (a);

    ASSERT_EQ (recents.entries().size(), 1u);
    EXPECT_EQ (recents.entries().front().getFileName(), "b");

    vstdelayest::app::Recents reloaded (tmp.file());
    ASSERT_EQ (reloaded.entries().size(), 1u);
    EXPECT_EQ (reloaded.entries().front().getFileName(), "b");
}

TEST (Recents, ClearEmptiesAndPersists)
{
    TempStateFile tmp;
    vstdelayest::app::Recents recents (tmp.file());
    recents.add (tmp.makeProjectDir ("a"));
    recents.add (tmp.makeProjectDir ("b"));
    recents.clear();

    EXPECT_TRUE (recents.entries().empty());

    vstdelayest::app::Recents reloaded (tmp.file());
    EXPECT_TRUE (reloaded.entries().empty());
}

TEST (Recents, IgnoresMalformedXml)
{
    TempStateFile tmp;
    tmp.file().replaceWithText ("not really xml <<<");

    vstdelayest::app::Recents recents (tmp.file());
    EXPECT_TRUE (recents.entries().empty());  // graceful: empty list, no throw
}
