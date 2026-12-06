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
// Tests for ArticulationFormIo.
//
// Load/save round-trips that touch disk; verifies that save preserves
// analyze / audition fields already present in the YAML.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/ui/pages/ArticulationFormIo.h>

namespace
{
class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_formio").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File file (const juce::String& name) const
    {
        return dir.getChildFile (name);
    }
private:
    juce::File dir;
};
}  // namespace

// ── ArticulationFormIo ───────────────────────────────────────────────────────

TEST (ArticulationFormIo, NewFileWritesEverythingThrough)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto path = tmp.file ("legato.yaml");

    schemas::Articulation art;
    art.name      = "legato";
    art.type      = schemas::ArticulationType::Legato;
    art.prefix.events    = { schemas::CcEvent { 1, 1, 64, "" } };
    art.prefix.settleMs  = 250;
    art.range = { 60, 84, 2 };

    ui::pages::ArticulationFormIo::save (path, art);
    EXPECT_TRUE (path.existsAsFile());

    const auto reloaded = ui::pages::ArticulationFormIo::load (path);
    EXPECT_EQ (reloaded.name, "legato");
    EXPECT_EQ (reloaded.type, schemas::ArticulationType::Legato);
    EXPECT_EQ (reloaded.prefix.settleMs, 250);
    EXPECT_EQ (reloaded.range.high, 84);
    ASSERT_EQ (reloaded.prefix.events.size(), 1u);
}

TEST (ArticulationFormIo, SavePreservesAnalyzeAndAuditionFields)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto path = tmp.file ("art.yaml");

    // Pre-populate with non-form fields the form must NOT touch.
    {
        schemas::Articulation seed;
        seed.patch = "../patch.yaml";
        seed.name = "user-edited";
        seed.type = schemas::ArticulationType::Sustain;
        seed.range = { 60, 84, 2 };
        schemas::RoundRobinReport rr;
        rr.count               = 4;
        rr.ordering            = "cyclic";
        rr.hitsProbed          = 12;
        rr.strikes             = 3;
        rr.hitMaxWithoutStrike = false;
        rr.lastProbedAt        = "2026-04-01T12:00:00Z";
        seed.roundRobin = rr;
        seed.recommendedTrackDelayMs = -38;
        seed.recommendedTrackDelayMsByVelocity = { { 40, -52 }, { 80, -38 } };
        seed.chosenTrackDelayMs = -34;
        io::YamlIO::saveAtomic (path, YAML::convert<schemas::Articulation>::encode (seed));
    }

    // The form changes the user-editable fields only.
    schemas::Articulation formView;
    formView.name = "user-edited";
    formView.type = schemas::ArticulationType::Sustain;
    formView.range = { 55, 90, 3 };       // user widened the range
    formView.prefix.settleMs = 400;       // and bumped the settle time
    // patch / round_robin / recommended_* / chosen_* are not populated in
    // formView at all — that's the whole point: the form doesn't own them.

    ui::pages::ArticulationFormIo::save (path, formView);

    const auto reloaded = ui::pages::ArticulationFormIo::load (path);
    EXPECT_EQ   (reloaded.patch,                                "../patch.yaml");
    EXPECT_EQ   (reloaded.name,                                 "user-edited");
    EXPECT_EQ   (reloaded.range.low,                            55);
    EXPECT_EQ   (reloaded.range.high,                           90);
    EXPECT_EQ   (reloaded.prefix.settleMs,                      400);
    ASSERT_TRUE (reloaded.roundRobin.has_value());
    EXPECT_EQ   (reloaded.roundRobin->count,                    4);
    EXPECT_EQ   (reloaded.roundRobin->ordering,                 "cyclic");
    EXPECT_EQ   (reloaded.roundRobin->hitsProbed,               12);
    EXPECT_EQ   (reloaded.roundRobin->strikes,                  3);
    EXPECT_FALSE (reloaded.roundRobin->hitMaxWithoutStrike);
    EXPECT_EQ   (reloaded.roundRobin->lastProbedAt,             "2026-04-01T12:00:00Z");
    EXPECT_EQ   (reloaded.recommendedTrackDelayMs.value_or (0), -38);
    EXPECT_EQ   (reloaded.chosenTrackDelayMs.value_or (0),      -34);
    ASSERT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.size(), 2u);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (80), -38);
}

TEST (ArticulationFormIo, SaveRenamedPreservesNonFormFieldsAndDeletesSource)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto oldPath = tmp.file ("old-name.yaml");
    const auto newPath = tmp.file ("new-name.yaml");

    {
        schemas::Articulation seed;
        seed.patch = "../patch.yaml";
        seed.name  = "old-name";
        seed.type  = schemas::ArticulationType::Sustain;
        seed.range = { 60, 84, 2 };
        schemas::RoundRobinReport rr;
        rr.count        = 3;
        rr.ordering     = "random";
        rr.hitsProbed   = 10;
        rr.strikes      = 2;
        rr.lastProbedAt = "2026-04-02T15:30:00Z";
        seed.roundRobin = rr;
        seed.recommendedTrackDelayMs = -42;
        seed.recommendedTrackDelayMsByVelocity = { { 40, -55 }, { 100, -36 } };
        seed.chosenTrackDelayMs = -40;
        io::YamlIO::saveAtomic (oldPath, YAML::convert<schemas::Articulation>::encode (seed));
    }

    schemas::Articulation formView;
    formView.name            = "new-name";
    formView.type            = schemas::ArticulationType::Short;
    formView.range           = { 48, 72, 1 };
    formView.prefix.settleMs = 350;

    ui::pages::ArticulationFormIo::saveRenamed (oldPath, newPath, formView);

    EXPECT_FALSE (oldPath.existsAsFile());
    ASSERT_TRUE  (newPath.existsAsFile());

    const auto reloaded = ui::pages::ArticulationFormIo::load (newPath);
    EXPECT_EQ   (reloaded.patch,                                "../patch.yaml");
    EXPECT_EQ   (reloaded.name,                                 "new-name");
    EXPECT_EQ   (reloaded.type,                                 schemas::ArticulationType::Short);
    EXPECT_EQ   (reloaded.range.low,                            48);
    EXPECT_EQ   (reloaded.range.high,                           72);
    EXPECT_EQ   (reloaded.prefix.settleMs,                      350);
    ASSERT_TRUE (reloaded.roundRobin.has_value());
    EXPECT_EQ   (reloaded.roundRobin->count,                    3);
    EXPECT_EQ   (reloaded.roundRobin->ordering,                 "random");
    EXPECT_EQ   (reloaded.roundRobin->hitsProbed,               10);
    EXPECT_EQ   (reloaded.roundRobin->strikes,                  2);
    EXPECT_EQ   (reloaded.roundRobin->lastProbedAt,             "2026-04-02T15:30:00Z");
    EXPECT_EQ   (reloaded.recommendedTrackDelayMs.value_or (0), -42);
    EXPECT_EQ   (reloaded.chosenTrackDelayMs.value_or (0),      -40);
    ASSERT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.size(), 2u);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (40),  -55);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (100), -36);
}

TEST (ArticulationFormIo, SaveDropsLegatoBlockWhenFormSwitchesAwayFromLegato)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto path = tmp.file ("art.yaml");

    schemas::Articulation seed;
    seed.name = "morph";
    seed.type = schemas::ArticulationType::Legato;
    schemas::LegatoConfig l;
    l.holdFirstMs = 1'000;
    l.intervals = { 1, 2 };
    l.directions = { schemas::LegatoDirection::Up };
    seed.legato = l;
    io::YamlIO::saveAtomic (path, YAML::convert<schemas::Articulation>::encode (seed));

    // User flips to sustain — legato block should drop.
    schemas::Articulation formView;
    formView.name = "morph";
    formView.type = schemas::ArticulationType::Sustain;
    formView.range = seed.range;
    ui::pages::ArticulationFormIo::save (path, formView);

    const auto reloaded = ui::pages::ArticulationFormIo::load (path);
    EXPECT_EQ   (reloaded.type, schemas::ArticulationType::Sustain);
    EXPECT_FALSE (reloaded.legato.has_value());
}

