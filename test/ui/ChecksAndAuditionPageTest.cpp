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
#include <gtest/gtest.h>

#include <vector>

#include <juce_core/juce_core.h>

#include <audio_plugin/app/Utf8.h>
#include <audio_plugin/audition/AuditionEngine.h>
#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/project/Project.h>
#include <audio_plugin/project/ProjectIO.h>
#include <audio_plugin/project/ProjectScaffold.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/ui/pages/AnalyzePage.h>
#include <audio_plugin/ui/pages/ArticulationFormIo.h>
#include <audio_plugin/ui/pages/AuditionPage.h>
#include <audio_plugin/ui/pages/ChecksPage.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_checks_audition").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }
    [[nodiscard]] juce::File file (const juce::String& name) const
    {
        return dir.getChildFile (name);
    }

private:
    juce::File dir;
};

juce::TextButton* findButtonByText (juce::Component& root, const juce::String& text)
{
    for (int i = 0; i < root.getNumChildComponents(); ++i)
    {
        auto* child = root.getChildComponent (i);
        if (auto* btn = dynamic_cast<juce::TextButton*> (child))
            if (btn->getButtonText() == text)
                return btn;
        if (auto* nested = findButtonByText (*child, text))
            return nested;
    }
    return nullptr;
}

void expectVisibleChildrenWithinBoundsAndNonOverlapping (juce::Component& page,
                                                         int expectedW,
                                                         int expectedH)
{
    std::vector<juce::Component*> visible;
    for (int i = 0; i < page.getNumChildComponents(); ++i)
    {
        auto* c = page.getChildComponent (i);
        if (! c->isVisible())
            continue;
        EXPECT_GT (c->getWidth(),  0);
        EXPECT_GT (c->getHeight(), 0);
        EXPECT_GE (c->getX(),      0);
        EXPECT_GE (c->getY(),      0);
        EXPECT_LE (c->getRight(),  expectedW);
        EXPECT_LE (c->getBottom(), expectedH);
        visible.push_back (c);
    }

    for (std::size_t i = 0; i < visible.size(); ++i)
    {
        for (std::size_t j = i + 1; j < visible.size(); ++j)
        {
            EXPECT_FALSE (visible[i]->getBounds().intersects (visible[j]->getBounds()));
        }
    }
}

}  // namespace

// ── ChecksPage ───────────────────────────────────────────────────────────────

TEST (ChecksPage, ApplySuggestedRepetitionsPreservesNonFormFields)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto path = tmp.file ("spiccato.yaml");

    {
        schemas::Articulation seed;
        seed.patch            = "../patch.yaml";
        seed.name             = "Spiccato";
        seed.type             = schemas::ArticulationType::Short;
        seed.prefix.events    = { schemas::NoteEvent { 1, 24, 100, 50, "ks" } };
        seed.prefix.settleMs  = 300;
        seed.range            = { 55, 84, 2 };
        schemas::RoundRobinReport rr;
        rr.count               = 6;
        rr.ordering            = "cyclic";
        rr.hitsProbed          = 18;
        rr.strikes             = 3;
        rr.hitMaxWithoutStrike = false;
        rr.lastProbedAt        = "2026-04-10T10:00:00Z";
        seed.roundRobin        = rr;
        seed.recommendedTrackDelayMs = -42;
        seed.recommendedTrackDelayMsByVelocity = { { 40, -50 }, { 100, -38 } };
        seed.chosenTrackDelayMs = -40;
        io::YamlIO::saveAtomic (path, YAML::convert<schemas::Articulation>::encode (seed));
    }

    // Non-positive values are ignored.
    ui::pages::ChecksPage::applySuggestedRepetitions (path, 0);
    EXPECT_FALSE (ui::pages::ArticulationFormIo::load (path).repetitionsOverride.has_value());

    // Applying a positive count writes repetitions override while preserving all
    // non-form fields and existing form fields.
    ui::pages::ChecksPage::applySuggestedRepetitions (path, 6);

    const auto reloaded = ui::pages::ArticulationFormIo::load (path);
    ASSERT_TRUE (reloaded.repetitionsOverride.has_value());
    EXPECT_EQ   (*reloaded.repetitionsOverride, 6);
    EXPECT_EQ   (reloaded.patch,                "../patch.yaml");
    EXPECT_EQ   (reloaded.name,                 "Spiccato");
    EXPECT_EQ   (reloaded.type,                 schemas::ArticulationType::Short);
    EXPECT_EQ   (reloaded.prefix.settleMs,      300);
    EXPECT_EQ   (reloaded.range,                (schemas::PlayableRange { 55, 84, 2 }));
    ASSERT_TRUE (reloaded.roundRobin.has_value());
    EXPECT_EQ   (reloaded.roundRobin->count,    6);
    EXPECT_EQ   (reloaded.roundRobin->ordering, "cyclic");
    EXPECT_EQ   (reloaded.roundRobin->lastProbedAt, "2026-04-10T10:00:00Z");
    EXPECT_EQ   (reloaded.recommendedTrackDelayMs.value_or (0), -42);
    EXPECT_EQ   (reloaded.chosenTrackDelayMs.value_or (0),      -40);
    ASSERT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.size(), 2u);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (40),  -50);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (100), -38);
}

TEST (ChecksPage, FindNewestWavIndexSelectsLastWavIgnoringNonWavs)
{
    using vstdelayest::ui::pages::ChecksPage;

    EXPECT_EQ (ChecksPage::findNewestWavIndex ({}), -1);
    EXPECT_EQ (ChecksPage::findNewestWavIndex ({
        juce::File ("/tmp/rr-spiccato.txt"),
        juce::File ("/tmp/prefix-all-summary.txt")
    }), -1);

    EXPECT_EQ (ChecksPage::findNewestWavIndex ({
        juce::File ("/tmp/metronome-a.wav"),
        juce::File ("/tmp/rr-a.txt"),
        juce::File ("/tmp/prefix-b.wav"),
        juce::File ("/tmp/prefix-all-summary.txt")
    }), 2);

    EXPECT_EQ (ChecksPage::findNewestWavIndex ({
        juce::File ("/tmp/a.wav"),
        juce::File ("/tmp/b.WAV")
    }), 1);
}

TEST (ChecksPage, LayoutAt880PxHasNoOverlapOrClipping)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto projDir = tmp.root().getChildFile ("checks_layout");
    project::ProjectScaffold::create (projDir, "checks_layout");
    auto proj = project::ProjectIO::load (projDir);

    hosting::HostedPluginManager mgr;
    ui::pages::ChecksPage page (mgr, proj);
    page.setBounds (0, 0, 880, 700);

    expectVisibleChildrenWithinBoundsAndNonOverlapping (page, 880, 700);
    EXPECT_NE (findButtonByText (page, "Run Prefix Check on All Articulations"), nullptr);
    EXPECT_FALSE (page.isBusy());
}

// ── AuditionPage ─────────────────────────────────────────────────────────────

TEST (AuditionPage, FormatBadgesAndProgress)
{
    using namespace vstdelayest;
    using ui::pages::AuditionPage;

    schemas::Articulation art;
    art.name = "Spiccato";

    EXPECT_EQ (AuditionPage::formatArticulationItem (art),
               juce::String ("Spiccato  [Rec: ") + app::utf8 (u8"—")
                   + " | " + app::utf8 (u8"—") + "]");

    art.recommendedTrackDelayMs = -42;
    EXPECT_EQ (AuditionPage::formatArticulationItem (art),
               juce::String ("Spiccato  [Rec: -42 ms | ") + app::utf8 (u8"—") + "]");

    art.chosenTrackDelayMs = -40;
    EXPECT_EQ (AuditionPage::formatArticulationItem (art),
               juce::String ("Spiccato  [Rec: -42 ms | Chosen: -40 ms]"));

    art.recommendedTrackDelayMs.reset();
    EXPECT_EQ (AuditionPage::formatArticulationItem (art),
               juce::String ("Spiccato  [Rec: ") + app::utf8 (u8"—")
                   + " | Chosen: -40 ms]");

    EXPECT_EQ (AuditionPage::formatAuditionProgress (3, 10), "3 / 10 auditioned");
    EXPECT_EQ (AuditionPage::formatAuditionProgress (0, 0),  "0 / 0 auditioned");
}

TEST (AuditionPage, PrevNextNavigationSavePreservesSelectionAndNote2Label)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto projDir = tmp.root().getChildFile ("audition_demo");
    project::ProjectScaffold::create (projDir, "audition_demo");
    auto proj = project::ProjectIO::load (projDir);

    const auto artDir = proj.root().getChildFile ("articulations");
    {
        schemas::Articulation a;
        a.name = "01_Spiccato";
        a.type = schemas::ArticulationType::Short;
        a.recommendedTrackDelayMs = -42;
        a.chosenTrackDelayMs      = -40;
        io::YamlIO::saveAtomic (artDir.getChildFile ("01_spiccato.yaml"),
                                YAML::convert<schemas::Articulation>::encode (a));
    }
    {
        schemas::Articulation a;
        a.name = "02_Sustain";
        a.type = schemas::ArticulationType::Sustain;
        a.recommendedTrackDelayMs = -65;
        io::YamlIO::saveAtomic (artDir.getChildFile ("02_sustain.yaml"),
                                YAML::convert<schemas::Articulation>::encode (a));
    }
    {
        schemas::Articulation a;
        a.name = "03_Legato";
        a.type = schemas::ArticulationType::Legato;
        schemas::LegatoConfig leg;
        leg.intervals = { 2, 7 };
        a.legato = leg;
        io::YamlIO::saveAtomic (artDir.getChildFile ("03_legato.yaml"),
                                YAML::convert<schemas::Articulation>::encode (a));
    }
    proj.refresh();

    audition::AuditionEngine engine;
    ui::pages::AuditionPage page (engine, proj);
    page.setBounds (0, 0, 880, 700);

    // Transition delay label and tooltip clarify Scale (legato) transition timing.
    EXPECT_TRUE (page.getNote2DelayLabelText().startsWith ("Transition delay (ms)"));
    EXPECT_TRUE (page.getNote2DelayTooltip().containsIgnoreCase ("transition"));
    // Default 92 BPM, Quarters -> round(60000 / 92) = 652 ms / note.
    EXPECT_EQ (page.getNoteDurationText(), "652 ms / note");

    // Initial state: index 0, 1 / 3 auditioned, Prev disabled, Next enabled.
    ASSERT_EQ (page.getArticulationCount(), 3);
    EXPECT_EQ (page.getCurrentArticulationIndex(), 0);
    EXPECT_EQ (page.getAuditionProgressText(), "1 / 3 auditioned");
    EXPECT_FALSE (page.isPrevEnabled());
    EXPECT_TRUE  (page.isNextEnabled());
    EXPECT_EQ (page.getSelectedArticulationText(),
               "01_Spiccato  [Rec: -42 ms | Chosen: -40 ms]");

    // Navigate Next -> index 1 (Sustain, un-auditioned) -> index 2 (Legato).
    page.selectNextArticulation();
    EXPECT_EQ (page.getCurrentArticulationIndex(), 1);
    EXPECT_TRUE (page.isPrevEnabled());
    EXPECT_TRUE (page.isNextEnabled());
    EXPECT_EQ (page.getSelectedArticulationText(),
               juce::String ("02_Sustain  [Rec: -65 ms | ") + app::utf8 (u8"—") + "]");

    page.selectNextArticulation();
    EXPECT_EQ (page.getCurrentArticulationIndex(), 2);
    EXPECT_TRUE  (page.isPrevEnabled());
    EXPECT_FALSE (page.isNextEnabled());

    // Layout check with Legato controls + Note 2 offset visible at 880 px and 700 px.
    expectVisibleChildrenWithinBoundsAndNonOverlapping (page, 880, 700);
    page.setBounds (0, 0, 700, 700);
    expectVisibleChildrenWithinBoundsAndNonOverlapping (page, 700, 700);
    page.setBounds (0, 0, 880, 700);

    // Navigate Prev back to index 1 and click Save chosen delay.
    page.selectPreviousArticulation();
    EXPECT_EQ (page.getCurrentArticulationIndex(), 1);

    auto* saveBtn = findButtonByText (page, "Save chosen delay");
    ASSERT_NE (saveBtn, nullptr);
    ASSERT_TRUE (static_cast<bool> (saveBtn->onClick));
    saveBtn->onClick();

    // Selection stays on index 1, combo item refreshes with Chosen value,
    // and progress badge increments to 2 / 3 auditioned.
    EXPECT_EQ (page.getCurrentArticulationIndex(), 1);
    EXPECT_EQ (page.getAuditionProgressText(), "2 / 3 auditioned");
    EXPECT_EQ (page.getSelectedArticulationText(),
               "02_Sustain  [Rec: -65 ms | Chosen: -65 ms]");

    const auto reloaded = ui::pages::ArticulationFormIo::load (
        artDir.getChildFile ("02_sustain.yaml"));
    EXPECT_EQ (reloaded.chosenTrackDelayMs.value_or (0), -65);
}

TEST (AuditionPage, LegatoSeedsAndSavesDualAttackAndTransitionDelays)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "LegatoDual");
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();
    const auto legFile = artDir.getChildFile ("legato.yaml");
    {
        schemas::Articulation a;
        a.name = "Legato";
        a.type = schemas::ArticulationType::Legato;
        schemas::LegatoConfig leg;
        leg.intervals = { 2 };
        a.legato = leg;
        a.recommendedAttackDelayMs = -110;
        a.recommendedTrackDelayMs  = -240;
        io::YamlIO::saveAtomic (legFile, YAML::convert<schemas::Articulation>::encode (a));
    }
    proj.refresh();

    audition::AuditionEngine engine;
    ui::pages::AuditionPage page (engine, proj);
    page.setBounds (0, 0, 880, 700);

    EXPECT_TRUE (page.getNote2DelayLabelText().startsWith ("Transition delay (ms)"));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -110.0);
    EXPECT_DOUBLE_EQ (page.getNote2DelayValue(), -240.0);

    auto* saveBtn = findButtonByText (page, "Save chosen delay");
    ASSERT_NE (saveBtn, nullptr);
    saveBtn->onClick();

    const auto reloaded = ui::pages::ArticulationFormIo::load (legFile);
    EXPECT_EQ (reloaded.chosenAttackDelayMs.value_or (0), -110);
    EXPECT_EQ (reloaded.chosenTrackDelayMs.value_or (0),  -240);
}

TEST (AuditionPage, RecommendedButtonRespectsConfiguredVelocity)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "LegatoVelRec");
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();
    {
        schemas::Articulation a;
        a.name = "Legato";
        a.type = schemas::ArticulationType::Legato;
        schemas::LegatoConfig leg;
        leg.intervals = { 2 };
        a.legato = leg;
        a.recommendedAttackDelayMs = -80;
        a.recommendedTrackDelayMs  = -233;
        a.recommendedAttackDelayMsByVelocity = { { 32, -65 }, { 100, -80 } };
        a.recommendedTrackDelayMsByVelocity  = { { 32, -310 }, { 82, -233 }, { 114, -140 } };
        io::YamlIO::saveAtomic (artDir.getChildFile ("legato.yaml"),
                                YAML::convert<schemas::Articulation>::encode (a));
    }
    proj.refresh();

    audition::AuditionEngine engine;
    ui::pages::AuditionPage page (engine, proj);
    page.setBounds (0, 0, 880, 700);

    auto* recBtn = findButtonByText (page, "Recommended");
    ASSERT_NE (recBtn, nullptr);

    // Default velocity is 100 -> nearest attack is v100 (-80), nearest transition is v114 (-140).
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -80.0);
    EXPECT_DOUBLE_EQ (page.getNote2DelayValue(), -140.0);

    // Change velocity to 32 and click Recommended -> both sliders update to v32 values.
    page.setVelocity (32);
    recBtn->onClick();
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -65.0);
    EXPECT_DOUBLE_EQ (page.getNote2DelayValue(), -310.0);

    // Change velocity to 80 and click Recommended -> nearest attack v100 (-80), transition v82 (-233).
    page.setVelocity (80);
    recBtn->onClick();
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -80.0);
    EXPECT_DOUBLE_EQ (page.getNote2DelayValue(), -233.0);
}

TEST (AuditionPage, ManualAnchorButtonAveragesRegularAndLegatoAnchors)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "ManualAnchorAudition");
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();
    {
        schemas::Articulation a;
        a.name = "01_Spiccato";
        a.type = schemas::ArticulationType::Short;
        a.recommendedTrackDelayMs = -42;
        io::YamlIO::saveAtomic (artDir.getChildFile ("01_spiccato.yaml"),
                                YAML::convert<schemas::Articulation>::encode (a));
    }
    {
        schemas::Articulation a;
        a.name = "02_Sustain";
        a.type = schemas::ArticulationType::Sustain;
        a.recommendedTrackDelayMs = -65;
        io::YamlIO::saveAtomic (artDir.getChildFile ("02_sustain.yaml"),
                                YAML::convert<schemas::Articulation>::encode (a));
    }
    {
        schemas::Articulation a;
        a.name = "03_Legato";
        a.type = schemas::ArticulationType::Legato;
        schemas::LegatoConfig leg;
        leg.intervals = { 2 };
        a.legato = leg;
        a.recommendedAttackDelayMs = -110;
        a.recommendedTrackDelayMs  = -240;
        io::YamlIO::saveAtomic (artDir.getChildFile ("03_legato.yaml"),
                                YAML::convert<schemas::Articulation>::encode (a));
    }

    const auto featDir = proj.root().getChildFile ("runs/2026-12-22/features");
    featDir.createDirectory();
    proj.data().lastRunDir = "runs/2026-12-22";

    auto writeFeat = [&featDir] (const juce::String& stem,
                                 std::optional<double> manualMs,
                                 std::optional<double> manualAtkMs = std::nullopt)
    {
        YAML::Node root;
        root["metrics"]["peak_dbfs"] = -12.0;
        if (manualMs.has_value())
            root["manual_anchor_ms"] = *manualMs;
        if (manualAtkMs.has_value())
            root["manual_attack_anchor_ms"] = *manualAtkMs;
        io::YamlIO::saveAtomic (featDir.getChildFile (stem + ".yaml"), root);
    };

    // Spiccato: 30 and 50 -> avg 40 -> -40 ms (warmup cell 999 must be ignored).
    writeFeat ("01_spiccato__n60__v80__r0", 30.0);
    writeFeat ("01_spiccato__n64__v80__r0", 50.0);
    writeFeat ("01_spiccato__n60__v80__r0__warmup", 999.0);

    // Legato: attack avg (90 + 110)/2 = 100 -> -100 ms; transition avg (210 + 230)/2 = 220 -> -220 ms.
    writeFeat ("03_legato__n62from60_up__v80__r0", 210.0, 90.0);
    writeFeat ("03_legato__n64from62_up__v80__r0", 230.0, 110.0);

    proj.refresh();

    audition::AuditionEngine engine;
    ui::pages::AuditionPage page (engine, proj);
    page.setBounds (0, 0, 880, 700);

    auto* manualBtn = findButtonByText (page, "Manual anchor");
    ASSERT_NE (manualBtn, nullptr);

    // Index 0: Spiccato has manual anchors -> enabled, sets -40 ms.
    EXPECT_TRUE (page.isManualAnchorEnabled());
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -42.0);
    manualBtn->onClick();
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -40.0);
    EXPECT_TRUE (page.getStatusText().contains ("-40 ms"));

    // Index 1: Sustain has no manual anchors -> disabled.
    page.selectNextArticulation();
    EXPECT_FALSE (page.isManualAnchorEnabled());
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -65.0);
    manualBtn->onClick();
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -65.0);
    EXPECT_TRUE (page.getStatusText().containsIgnoreCase ("No manual anchors"));

    // Index 2: Legato has dual manual anchors -> enabled, sets -100 and -220 ms.
    page.selectNextArticulation();
    EXPECT_TRUE (page.isManualAnchorEnabled());
    manualBtn->onClick();
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -100.0);
    EXPECT_DOUBLE_EQ (page.getNote2DelayValue(), -220.0);
    EXPECT_TRUE (page.getStatusText().contains ("-100 ms"));
    EXPECT_TRUE (page.getStatusText().contains ("-220 ms"));
}

TEST (AuditionPage, KeyboardShortcutsControlPlaybackNudgeResetsAndSave)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "ShortcutAudition");
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();
    const auto spicFile = artDir.getChildFile ("spiccato.yaml");
    {
        schemas::Articulation a;
        a.name = "Spiccato";
        a.type = schemas::ArticulationType::Short;
        a.recommendedTrackDelayMs = -42;
        io::YamlIO::saveAtomic (spicFile, YAML::convert<schemas::Articulation>::encode (a));
    }

    const auto featDir = proj.root().getChildFile ("runs/2026-12-22/features");
    featDir.createDirectory();
    proj.data().lastRunDir = "runs/2026-12-22";
    {
        YAML::Node root;
        root["metrics"]["peak_dbfs"] = -12.0;
        root["manual_anchor_ms"] = 55.0;
        io::YamlIO::saveAtomic (featDir.getChildFile ("spiccato__n60__v80__r0.yaml"), root);
    }
    proj.refresh();

    audition::AuditionEngine engine;
    ui::pages::AuditionPage page (engine, proj);
    page.setBounds (0, 0, 880, 700);

    // Space toggles play / pause.
    EXPECT_FALSE (page.isPlaying());
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    EXPECT_TRUE (page.isPlaying());
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    EXPECT_FALSE (page.isPlaying());

    // Left / Right nudge by ±1 ms; Shift+Left / Shift+Right nudge by ±5 ms.
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -42.0);
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::leftKey)));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -43.0);
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -42.0);
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::leftKey,
                                                  juce::ModifierKeys::shiftModifier, 0)));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -47.0);
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::rightKey,
                                                  juce::ModifierKeys::shiftModifier, 0)));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -42.0);

    // 0 -> 0 ms, m -> manual anchor (-55 ms), r -> recommended (-42 ms).
    EXPECT_TRUE (page.keyPressed (juce::KeyPress ('0', juce::ModifierKeys::noModifiers, '0')));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), 0.0);

    EXPECT_TRUE (page.keyPressed (juce::KeyPress ('m', juce::ModifierKeys::noModifiers, 'm')));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -55.0);

    EXPECT_TRUE (page.keyPressed (juce::KeyPress ('r', juce::ModifierKeys::noModifiers, 'r')));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -42.0);

    // Nudge once to -41 ms, then 's' saves chosen_track_delay_ms = -41.
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
    EXPECT_DOUBLE_EQ (page.getNote1DelayValue(), -41.0);
    EXPECT_TRUE (page.keyPressed (juce::KeyPress ('s', juce::ModifierKeys::noModifiers, 's')));
    EXPECT_EQ (ui::pages::ArticulationFormIo::load (spicFile).chosenTrackDelayMs.value_or (0), -41);

    // Modifier-qualified keys (e.g. Cmd+S) and unrelated keys are not consumed.
    EXPECT_FALSE (page.keyPressed (juce::KeyPress ('s', juce::ModifierKeys::commandModifier, 's')));
    EXPECT_FALSE (page.keyPressed (juce::KeyPress ('x', juce::ModifierKeys::noModifiers, 'x')));
}

TEST (AuditionPage, PlayInvokesLazyPluginLoaderAndAbortsOnFailure)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "LazyLoadAudition");
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();
    {
        schemas::Articulation a;
        a.name = "Spiccato";
        a.type = schemas::ArticulationType::Short;
        a.recommendedTrackDelayMs = -42;
        io::YamlIO::saveAtomic (artDir.getChildFile ("spiccato.yaml"),
                                YAML::convert<schemas::Articulation>::encode (a));
    }
    proj.refresh();

    audition::AuditionEngine engine;
    ui::pages::AuditionPage page (engine, proj);

    int loadCalls = 0;
    bool loadSucceeds = false;
    page.onEnsurePluginLoaded = [&]
    {
        ++loadCalls;
        return loadSucceeds;
    };

    // Failure: Play aborts, button stays untoggled, status reports missing plugin.
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    EXPECT_EQ (loadCalls, 1);
    EXPECT_FALSE (page.isPlaying());
    EXPECT_TRUE (page.getStatusText().containsIgnoreCase ("No plugin loaded"));

    // Success: Play proceeds; pausing does not re-invoke the loader.
    loadSucceeds = true;
    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    EXPECT_EQ (loadCalls, 2);
    EXPECT_TRUE (page.isPlaying());

    EXPECT_TRUE (page.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    EXPECT_EQ (loadCalls, 2);
    EXPECT_FALSE (page.isPlaying());
}

// ── AnalyzePage sorting ──────────────────────────────────────────────────────

TEST (AnalyzePage, SortsByColumnHeadersAndKeepsMissingValuesLast)
{
    using namespace vstdelayest;
    using Row = ui::pages::AnalyzePage::Row;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "AnalyzeSort");

    ui::pages::AnalyzePage page (proj);

    Row rSpic;
    rSpic.displayName        = "Spiccato";
    rSpic.type               = schemas::ArticulationType::Short;
    rSpic.totalN             = 12;
    rSpic.medianMs           = 40.0;
    rSpic.recommendedDelayMs = -40;
    rSpic.manualAvgMs        = 42.0;
    rSpic.manualN            = 2;

    Row rLegAtk;
    rLegAtk.displayName        = "Legato";
    rLegAtk.type               = schemas::ArticulationType::Legato;
    rLegAtk.isLegatoAttack     = true;
    rLegAtk.totalN             = 16;
    rLegAtk.medianMs           = 120.0;
    rLegAtk.recommendedDelayMs = -120;

    Row rLegTr;
    rLegTr.displayName        = "Legato";
    rLegTr.type               = schemas::ArticulationType::Legato;
    rLegTr.isLegatoAttack     = false;
    rLegTr.totalN             = 16;
    rLegTr.medianMs           = 250.0;
    rLegTr.recommendedDelayMs = -250;
    rLegTr.manualAvgMs        = 245.0;
    rLegTr.manualN            = 3;
    rLegTr.notes              = "wide CI";

    Row rEmpty;
    rEmpty.displayName = "Tremolo";
    rEmpty.type        = schemas::ArticulationType::Sustain;
    rEmpty.totalN      = 0;

    page.setRowsForTesting ({ rSpic, rLegTr, rEmpty, rLegAtk });

    // Default sort: Articulation ascending (Legato attack before transition, then Spiccato, Tremolo).
    {
        const auto& rows = page.getRows();
        ASSERT_EQ (rows.size(), 4u);
        EXPECT_EQ (rows[0].displayName, "Legato");
        EXPECT_TRUE (rows[0].isLegatoAttack);
        EXPECT_EQ (rows[1].displayName, "Legato");
        EXPECT_FALSE (rows[1].isLegatoAttack);
        EXPECT_EQ (rows[2].displayName, "Spiccato");
        EXPECT_EQ (rows[3].displayName, "Tremolo");
    }

    // Sort by Median (column 9) descending: 250, 120, 40, then empty (N=0) last!
    page.sortByColumn (9, false);
    {
        const auto& rows = page.getRows();
        EXPECT_EQ (rows[0].medianMs, 250.0);
        EXPECT_EQ (rows[1].medianMs, 120.0);
        EXPECT_EQ (rows[2].medianMs, 40.0);
        EXPECT_EQ (rows[3].displayName, "Tremolo");
    }

    // Sort by Median (column 9) ascending: 40, 120, 250, empty (N=0) STILL last!
    page.sortByColumn (9, true);
    {
        const auto& rows = page.getRows();
        EXPECT_EQ (rows[0].medianMs, 40.0);
        EXPECT_EQ (rows[1].medianMs, 120.0);
        EXPECT_EQ (rows[2].medianMs, 250.0);
        EXPECT_EQ (rows[3].displayName, "Tremolo");
    }

    // Sort by Recommended (column 12) ascending: -250, -120, -40, empty last.
    page.sortByColumn (12, true);
    {
        const auto& rows = page.getRows();
        EXPECT_EQ (rows[0].recommendedDelayMs, -250);
        EXPECT_EQ (rows[1].recommendedDelayMs, -120);
        EXPECT_EQ (rows[2].recommendedDelayMs, -40);
        EXPECT_EQ (rows[3].displayName, "Tremolo");
    }

    // Sort by Manual avg (column 13) descending: 245, 42, then rows without manual anchor last.
    page.sortByColumn (13, false);
    {
        const auto& rows = page.getRows();
        EXPECT_EQ (rows[0].manualAvgMs.value_or (0.0), 245.0);
        EXPECT_EQ (rows[1].manualAvgMs.value_or (0.0), 42.0);
        EXPECT_FALSE (rows[2].manualAvgMs.has_value());
        EXPECT_FALSE (rows[3].manualAvgMs.has_value());
    }
}

TEST (AnalyzePage, CollapsibleTuningStartsCollapsedAndFiltersByPresentFamilies)
{
    using namespace vstdelayest;
    using Row = ui::pages::AnalyzePage::Row;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "AnalyzeTuningCollapse");

    ui::pages::AnalyzePage page (proj);
    page.setBounds (0, 0, 880, 700);

    // Starts collapsed with all pickers hidden and Summary Table above tuning header.
    EXPECT_FALSE (page.isTuningExpanded());
    EXPECT_FALSE (page.isShortPickerVisible());
    EXPECT_FALSE (page.isSustainPickerVisible());
    EXPECT_FALSE (page.isLegatoPickerVisible());
    EXPECT_GT (page.getTableBoundsForTesting().getHeight(), 0);
    EXPECT_LE (page.getTableBoundsForTesting().getBottom(),
               page.getTuningHeaderBoundsForTesting().getY());

    Row rShort;
    rShort.displayName = "Spiccato";
    rShort.type        = schemas::ArticulationType::Short;
    rShort.totalN      = 8;

    Row rSustain;
    rSustain.displayName = "Sustain";
    rSustain.type        = schemas::ArticulationType::Sustain;
    rSustain.totalN      = 8;

    Row rLegato;
    rLegato.displayName = "Legato";
    rLegato.type        = schemas::ArticulationType::Legato;
    rLegato.totalN      = 8;

    // Short-only run: expanding shows only Short picker.
    page.setRowsForTesting ({ rShort });
    page.setTuningExpanded (true);
    EXPECT_TRUE  (page.isTuningExpanded());
    EXPECT_TRUE  (page.isShortPickerVisible());
    EXPECT_FALSE (page.isSustainPickerVisible());
    EXPECT_FALSE (page.isLegatoPickerVisible());

    // Short + Sustain run: Legato picker stays hidden.
    page.setRowsForTesting ({ rShort, rSustain });
    EXPECT_TRUE  (page.isShortPickerVisible());
    EXPECT_TRUE  (page.isSustainPickerVisible());
    EXPECT_FALSE (page.isLegatoPickerVisible());

    // Short + Legato run: Sustain picker is also shown (for Legato Note-1 attacks).
    page.setRowsForTesting ({ rShort, rLegato });
    EXPECT_TRUE (page.isShortPickerVisible());
    EXPECT_TRUE (page.isSustainPickerVisible());
    EXPECT_TRUE (page.isLegatoPickerVisible());

    // Collapsing hides all pickers again.
    page.setTuningExpanded (false);
    EXPECT_FALSE (page.isShortPickerVisible());
    EXPECT_FALSE (page.isSustainPickerVisible());
    EXPECT_FALSE (page.isLegatoPickerVisible());
}

TEST (AnalyzePage, ApplyDetectorSettingsPersistsKindAndParamsWhilePreservingNonFormFields)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    const auto projDir = tmp.root().getChildFile ("analyze_apply_detectors");
    project::ProjectScaffold::create (projDir, "analyze_apply_detectors");
    auto proj = project::ProjectIO::load (projDir);

    const auto artDir     = proj.root().getChildFile ("articulations");
    const auto shortFile  = artDir.getChildFile ("01_spiccato.yaml");
    const auto susFile    = artDir.getChildFile ("02_sustain.yaml");
    const auto legatoFile = artDir.getChildFile ("03_legato.yaml");

    {
        schemas::Articulation a;
        a.patch = "../patch.yaml";
        a.name  = "Spiccato";
        a.type  = schemas::ArticulationType::Short;
        schemas::ShortOnsetConfig so;
        so.kind            = "rms_derivative";
        so.spectralFftSize = 4096;  // unexposed field — must be preserved
        a.shortOnset       = so;
        schemas::RoundRobinReport rr;
        rr.count = 4;
        rr.ordering = "cyclic";
        a.roundRobin = rr;
        a.recommendedTrackDelayMs = -44;
        a.chosenTrackDelayMs      = -40;
        io::YamlIO::saveAtomic (shortFile, YAML::convert<schemas::Articulation>::encode (a));
    }
    {
        schemas::Articulation a;
        a.patch = "../patch.yaml";
        a.name  = "Sustain";
        a.type  = schemas::ArticulationType::Sustain;
        schemas::SustainOnsetConfig su;
        su.kind = "perceptual_attack_time";
        a.sustainOnset = su;
        a.chosenTrackDelayMs = -85;
        io::YamlIO::saveAtomic (susFile, YAML::convert<schemas::Articulation>::encode (a));
    }
    {
        schemas::Articulation a;
        a.patch = "../patch.yaml";
        a.name  = "Legato";
        a.type  = schemas::ArticulationType::Legato;
        schemas::LegatoConfig lc;
        lc.intervals = { 2 };
        a.legato = lc;
        a.recommendedAttackDelayMs = -110;
        a.recommendedTrackDelayMs  = -220;
        a.chosenAttackDelayMs      = -105;
        a.chosenTrackDelayMs       = -215;
        io::YamlIO::saveAtomic (legatoFile, YAML::convert<schemas::Articulation>::encode (a));
    }
    proj.refresh();

    ui::pages::AnalyzePage page (proj);

    // Override Short (PeakRelative + custom dB) and Legato (HarmonicEnergyBalance + custom threshold);
    // leave Sustain at Auto.
    page.shortPickerForTesting().setKind (measure::OnsetDetectorKind::PeakRelative);
    auto shortParams = page.shortPickerForTesting().getParams();
    shortParams.peakRelativeDbBelowPeak = -14.0;
    page.shortPickerForTesting().setParams (shortParams);

    page.legatoPickerForTesting().setKind (measure::LegatoOnsetDetectorKind::HarmonicEnergyBalance);
    auto legParams = page.legatoPickerForTesting().getParams();
    legParams.balanceThreshold = 0.65f;
    page.legatoPickerForTesting().setParams (legParams);

    const int updated = page.applyDetectorSettingsToArticulations();
    EXPECT_EQ (updated, 2);

    // Short: detector kind + slider param written; unexposed + non-form fields preserved.
    const auto reloadedShort = ui::pages::ArticulationFormIo::load (shortFile);
    ASSERT_TRUE (reloadedShort.shortOnset.has_value());
    EXPECT_EQ   (reloadedShort.shortOnset->kind, "peak_relative");
    EXPECT_NEAR (reloadedShort.shortOnset->peakRelativeDbBelowPeak, -14.0, 0.01);
    EXPECT_EQ   (reloadedShort.shortOnset->spectralFftSize, 4096);
    EXPECT_EQ   (reloadedShort.patch, "../patch.yaml");
    ASSERT_TRUE (reloadedShort.roundRobin.has_value());
    EXPECT_EQ   (reloadedShort.roundRobin->count, 4);
    EXPECT_EQ   (reloadedShort.recommendedTrackDelayMs.value_or (0), -44);
    EXPECT_EQ   (reloadedShort.chosenTrackDelayMs.value_or (0),      -40);

    // Sustain: untouched because Sustain picker stayed Auto.
    const auto reloadedSus = ui::pages::ArticulationFormIo::load (susFile);
    ASSERT_TRUE (reloadedSus.sustainOnset.has_value());
    EXPECT_EQ   (reloadedSus.sustainOnset->kind, "perceptual_attack_time");
    EXPECT_EQ   (reloadedSus.chosenTrackDelayMs.value_or (0), -85);

    // Legato: detector kind + slider param written; dual delay fields preserved.
    const auto reloadedLeg = ui::pages::ArticulationFormIo::load (legatoFile);
    ASSERT_TRUE (reloadedLeg.legatoOnset.has_value());
    EXPECT_EQ   (reloadedLeg.legatoOnset->kind, "harmonic_energy_balance");
    EXPECT_NEAR (reloadedLeg.legatoOnset->balanceThreshold, 0.65, 0.01);
    EXPECT_EQ   (reloadedLeg.recommendedAttackDelayMs.value_or (0), -110);
    EXPECT_EQ   (reloadedLeg.recommendedTrackDelayMs.value_or (0),  -220);
    EXPECT_EQ   (reloadedLeg.chosenAttackDelayMs.value_or (0),      -105);
    EXPECT_EQ   (reloadedLeg.chosenTrackDelayMs.value_or (0),       -215);
}

TEST (AnalyzePage, ResetOverridesSnapsAllPickersBackToAuto)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "AnalyzeResetOverrides");

    ui::pages::AnalyzePage page (proj);
    page.shortPickerForTesting()  .setKind (measure::OnsetDetectorKind::SpectralFlux);
    page.sustainPickerForTesting().setKind (measure::SustainOnsetDetectorKind::PitchArrival);
    page.legatoPickerForTesting() .setKind (measure::LegatoOnsetDetectorKind::TargetedSpectralFlux);

    EXPECT_TRUE (page.shortPickerForTesting().getKind().has_value());
    EXPECT_TRUE (page.sustainPickerForTesting().getKind().has_value());
    EXPECT_TRUE (page.legatoPickerForTesting().getKind().has_value());

    page.resetOverridesToDefaults();

    EXPECT_FALSE (page.shortPickerForTesting().getKind().has_value());
    EXPECT_FALSE (page.sustainPickerForTesting().getKind().has_value());
    EXPECT_FALSE (page.legatoPickerForTesting().getKind().has_value());
}

TEST (AnalyzePage, LayoutAt880And700HasNoOverlapOrClippingCollapsedAndExpanded)
{
    using namespace vstdelayest;
    using Row = ui::pages::AnalyzePage::Row;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "AnalyzeLayout");

    ui::pages::AnalyzePage page (proj);

    Row rShort;
    rShort.displayName = "Spiccato";
    rShort.type        = schemas::ArticulationType::Short;
    rShort.totalN      = 10;

    Row rLeg;
    rLeg.displayName = "Legato";
    rLeg.type        = schemas::ArticulationType::Legato;
    rLeg.totalN      = 10;

    page.setRowsForTesting ({ rShort, rLeg });
    page.shortPickerForTesting()  .setKind (measure::OnsetDetectorKind::RmsDerivative);
    page.sustainPickerForTesting().setKind (measure::SustainOnsetDetectorKind::PitchArrival);
    page.legatoPickerForTesting() .setKind (measure::LegatoOnsetDetectorKind::PitchArrival);

    auto checkAt = [&] (int w, int h, bool expanded)
    {
        page.setTuningExpanded (expanded);
        page.setBounds (0, 0, w, h);
        auto& holder = const_cast<juce::Component&> (page.getContentHolderForTesting());
        EXPECT_LE (holder.getWidth(), w);
        expectVisibleChildrenWithinBoundsAndNonOverlapping (holder, holder.getWidth(), holder.getHeight());
        EXPECT_LE (page.getTableBoundsForTesting().getBottom(),
                   page.getTuningHeaderBoundsForTesting().getY());
    };

    checkAt (880, 700, false);
    checkAt (880, 700, true);
    checkAt (700, 700, false);
    checkAt (700, 700, true);
}
