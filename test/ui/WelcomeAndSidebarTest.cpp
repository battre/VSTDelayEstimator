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

#include <memory>
#include <vector>

#include <juce_core/juce_core.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <audio_plugin/app/Recents.h>
#include <audio_plugin/app/Utf8.h>
#include <audio_plugin/app/Workflow.h>
#include <audio_plugin/project/ProjectScaffold.h>
#include <audio_plugin/ui/pages/WelcomePage.h>
#include <audio_plugin/ui/shell/SidebarComponent.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_welcome_sidebar").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }

    [[nodiscard]] juce::File root() const { return dir; }
    [[nodiscard]] juce::File child (const juce::String& name) const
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

void expectVisibleChildrenWithinBoundsAndNonOverlapping (juce::Component& comp,
                                                         int expectedW,
                                                         int expectedH)
{
    std::vector<juce::Component*> visible;
    for (int i = 0; i < comp.getNumChildComponents(); ++i)
    {
        auto* c = comp.getChildComponent (i);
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

// ── DuplicateProjectDialog validation ────────────────────────────────────────

TEST (DuplicateProjectDialog, ValidationRejectsInvalidInputsAndAcceptsValid)
{
    using vstdelayest::ui::pages::DuplicateProjectDialog;
    ScopedTempDir tmp;

    const auto validSrc = tmp.child ("Violins");
    vstdelayest::project::ProjectScaffold::create (validSrc, "Violins");

    const auto emptyDir = tmp.child ("NotAProject");
    emptyDir.createDirectory();

    const auto existingProj = tmp.child ("ExistingProject");
    vstdelayest::project::ProjectScaffold::create (existingProj, "ExistingProject");

    // Empty source
    {
        const auto r = DuplicateProjectDialog::validateRequest ({}, tmp.root(), "Copy");
        EXPECT_FALSE (r.valid);
        EXPECT_TRUE (r.message.isNotEmpty());
    }

    // Nonexistent source
    {
        const auto r = DuplicateProjectDialog::validateRequest (
            tmp.child ("Missing"), tmp.root(), "Copy");
        EXPECT_FALSE (r.valid);
        EXPECT_TRUE (r.message.containsIgnoreCase ("does not exist"));
    }

    // Source missing project.yaml
    {
        const auto r = DuplicateProjectDialog::validateRequest (
            emptyDir, tmp.root(), "Copy");
        EXPECT_FALSE (r.valid);
        EXPECT_TRUE (r.message.containsIgnoreCase ("project.yaml"));
    }

    // Empty / whitespace name
    {
        const auto r = DuplicateProjectDialog::validateRequest (
            validSrc, tmp.root(), "   ");
        EXPECT_FALSE (r.valid);
        EXPECT_TRUE (r.message.containsIgnoreCase ("name"));
    }

    // Invalid path separator in name
    {
        const auto r = DuplicateProjectDialog::validateRequest (
            validSrc, tmp.root(), "bad/name");
        EXPECT_FALSE (r.valid);
        EXPECT_TRUE (r.message.containsIgnoreCase ("separator"));
    }

    // Destination == source
    {
        const auto r = DuplicateProjectDialog::validateRequest (
            validSrc, tmp.root(), "Violins");
        EXPECT_FALSE (r.valid);
        EXPECT_TRUE (r.message.containsIgnoreCase ("same"));
    }

    // Destination inside source
    {
        const auto r = DuplicateProjectDialog::validateRequest (
            validSrc, validSrc, "NestedCopy");
        EXPECT_FALSE (r.valid);
        EXPECT_TRUE (r.message.containsIgnoreCase ("inside"));
    }

    // Destination already contains project.yaml
    {
        const auto r = DuplicateProjectDialog::validateRequest (
            validSrc, tmp.root(), "ExistingProject");
        EXPECT_FALSE (r.valid);
        EXPECT_TRUE (r.message.containsIgnoreCase ("project.yaml"));
    }

    // Valid request
    {
        const auto r = DuplicateProjectDialog::validateRequest (
            validSrc, tmp.root(), "Violins Copy");
        EXPECT_TRUE (r.valid);
        EXPECT_EQ (r.resolvedDestination, tmp.child ("Violins Copy"));
        EXPECT_EQ (r.trimmedName, "Violins Copy");
        EXPECT_TRUE (r.message.contains (tmp.child ("Violins Copy").getFullPathName()));
    }
}

TEST (DuplicateProjectDialog, PrefillsFromInitialSourceAndUpdatesButtonState)
{
    using vstdelayest::ui::pages::DuplicateProjectDialog;
    ScopedTempDir tmp;

    const auto src = tmp.child ("Cellos");
    vstdelayest::project::ProjectScaffold::create (src, "Cellos");

    juce::File confirmedSrc;
    juce::File confirmedDst;
    bool       confirmedIncludeRuns = false;
    int        confirmCount         = 0;

    DuplicateProjectDialog dialog (
        src,
        [&] (juce::File s, juce::File d, bool includeRuns)
        {
            confirmedSrc         = s;
            confirmedDst         = d;
            confirmedIncludeRuns = includeRuns;
            ++confirmCount;
        });

    expectVisibleChildrenWithinBoundsAndNonOverlapping (
        dialog, dialog.getWidth(), dialog.getHeight());

    EXPECT_EQ (dialog.sourceDirectory(), src);
    EXPECT_EQ (dialog.parentDirectory(), tmp.root());
    EXPECT_EQ (dialog.projectName(), "Cellos Copy");
    EXPECT_FALSE (dialog.includeRunsAndChecks());
    EXPECT_TRUE (dialog.isDuplicateButtonEnabled());
    EXPECT_TRUE (dialog.statusMessage().contains (tmp.child ("Cellos Copy").getFullPathName()));

    // Clearing name disables Duplicate button
    dialog.setProjectName ("");
    EXPECT_FALSE (dialog.isDuplicateButtonEnabled());

    // Restoring valid name + toggling includeRuns re-enables and confirms cleanly
    dialog.setProjectName ("Cellos II");
    dialog.setIncludeRunsAndChecks (true);
    EXPECT_TRUE (dialog.isDuplicateButtonEnabled());

    auto* dupBtn = findButtonByText (dialog, "Duplicate");
    ASSERT_NE (dupBtn, nullptr);
    ASSERT_TRUE (static_cast<bool> (dupBtn->onClick));
    dupBtn->onClick();

    EXPECT_EQ (confirmCount, 1);
    EXPECT_EQ (confirmedSrc, src);
    EXPECT_EQ (confirmedDst, tmp.child ("Cellos II"));
    EXPECT_TRUE (confirmedIncludeRuns);
}

// ── WelcomePage layout & inline Recent actions ───────────────────────────────

TEST (WelcomePage, LayoutHasNoOverlapAtDefaultAndNarrowWidths)
{
    using vstdelayest::app::Recents;
    using vstdelayest::ui::pages::WelcomePage;
    ScopedTempDir tmp;

    Recents recents (tmp.child ("state.xml"));
    WelcomePage page (recents, nullptr);

    // Standalone Include runs toggle should no longer live on WelcomePage.
    for (int i = 0; i < page.getNumChildComponents(); ++i)
        EXPECT_EQ (dynamic_cast<juce::ToggleButton*> (page.getChildComponent (i)), nullptr);

    for (const auto [w, h] : std::vector<std::pair<int, int>> { { 1100, 700 }, { 700, 500 } })
    {
        page.setBounds (0, 0, w, h);
        expectVisibleChildrenWithinBoundsAndNonOverlapping (page, w, h);
    }
}

TEST (WelcomePage, RecentRowRemoveDropsEntryWithoutOpeningProject)
{
    using vstdelayest::app::Recents;
    using vstdelayest::ui::pages::WelcomePage;
    ScopedTempDir tmp;

    const auto p1 = tmp.child ("ProjectA");
    const auto p2 = tmp.child ("ProjectB");
    vstdelayest::project::ProjectScaffold::create (p1, "ProjectA");
    vstdelayest::project::ProjectScaffold::create (p2, "ProjectB");

    Recents recents (tmp.child ("state.xml"));
    recents.add (p1);
    recents.add (p2);  // row 0 = ProjectB, row 1 = ProjectA

    WelcomePage page (recents, nullptr);
    page.setBounds (0, 0, 1100, 700);

    int openCount = 0;
    page.onOpenProjectChosen = [&] (juce::File) { ++openCount; };

    ASSERT_EQ (page.getNumRows(), 2);

    std::unique_ptr<juce::Component> rowComp (
        page.refreshComponentForRow (0, false, nullptr));
    ASSERT_NE (rowComp, nullptr);
    rowComp->setBounds (0, 0, 900, 44);
    expectVisibleChildrenWithinBoundsAndNonOverlapping (*rowComp, 900, 44);

    auto* dupBtn    = findButtonByText (*rowComp, "Duplicate");
    auto* removeBtn = findButtonByText (*rowComp, "Remove");
    ASSERT_NE (dupBtn, nullptr);
    ASSERT_NE (removeBtn, nullptr);
    ASSERT_TRUE (static_cast<bool> (removeBtn->onClick));

    removeBtn->onClick();
    // Removal is deferred off onClick's stack until the async update runs.
    EXPECT_EQ (page.getNumRows(), 2);
    page.flushPendingRemovals();

    EXPECT_EQ (openCount, 0);
    ASSERT_EQ (page.getNumRows(), 1);
    ASSERT_EQ (recents.entries().size(), 1u);
    EXPECT_EQ (recents.entries().front(), p1);

    // Also exercise clicking Remove on the live ListBox's last remaining row
    // so ListBox::updateContent() deletes the row component after onClick unwinds.
    juce::ListBox* listBox = nullptr;
    for (int i = 0; i < page.getNumChildComponents(); ++i)
        if (auto* lb = dynamic_cast<juce::ListBox*> (page.getChildComponent (i)))
            listBox = lb;
    ASSERT_NE (listBox, nullptr);
    auto* liveLastRow = listBox->getComponentForRowNumber (0);
    ASSERT_NE (liveLastRow, nullptr);
    auto* liveRemoveBtn = findButtonByText (*liveLastRow, "Remove");
    ASSERT_NE (liveRemoveBtn, nullptr);
    liveRemoveBtn->onClick();
    page.flushPendingRemovals();

    EXPECT_EQ (openCount, 0);
    EXPECT_EQ (page.getNumRows(), 0);
    EXPECT_TRUE (recents.entries().empty());

    // Verify persistence on disk.
    Recents reloaded (tmp.child ("state.xml"));
    EXPECT_TRUE (reloaded.entries().empty());
}

// ── SidebarComponent step hierarchy ──────────────────────────────────────────

TEST (SidebarComponent, RequiredStepsNumbered1To4AndOptionalStepsTagged)
{
    using vstdelayest::app::Step;
    using vstdelayest::ui::shell::SidebarComponent;

    const auto cfg = SidebarComponent::stepDisplayInfo (Step::Configure);
    EXPECT_EQ    (cfg.requiredNumber, 1);
    EXPECT_FALSE (cfg.isOptional);
    EXPECT_STREQ (cfg.badgeText, "");

    const auto art = SidebarComponent::stepDisplayInfo (Step::Articulations);
    EXPECT_EQ    (art.requiredNumber, 2);
    EXPECT_FALSE (art.isOptional);
    EXPECT_STREQ (art.badgeText, "");

    const auto chk = SidebarComponent::stepDisplayInfo (Step::Checks);
    EXPECT_EQ    (chk.requiredNumber, 0);
    EXPECT_TRUE  (chk.isOptional);
    EXPECT_STREQ (chk.badgeText, "Optional");

    const auto msr = SidebarComponent::stepDisplayInfo (Step::Measure);
    EXPECT_EQ    (msr.requiredNumber, 3);
    EXPECT_FALSE (msr.isOptional);
    EXPECT_STREQ (msr.badgeText, "");

    const auto anl = SidebarComponent::stepDisplayInfo (Step::Analyze);
    EXPECT_EQ    (anl.requiredNumber, 4);
    EXPECT_FALSE (anl.isOptional);
    EXPECT_STREQ (anl.badgeText, "");

    const auto aud = SidebarComponent::stepDisplayInfo (Step::Audition);
    EXPECT_EQ    (aud.requiredNumber, 0);
    EXPECT_TRUE  (aud.isOptional);
    EXPECT_STREQ (aud.badgeText, "Optional");
}

TEST (SidebarComponent, LayoutAndPaintCleanlyWithAndWithoutProject)
{
    using vstdelayest::ui::shell::SidebarComponent;
    ScopedTempDir tmp;
    auto project = vstdelayest::project::ProjectScaffold::create (
        tmp.child ("Demo"), "Demo With A Reasonably Long Project Name");

    SidebarComponent sidebar;
    sidebar.setProject (&project);
    sidebar.setPluginStatus ({ true, "Kontakt 7", true });
    sidebar.setActiveStep (vstdelayest::app::Step::Checks);

    auto* switchBtn = findButtonByText (sidebar, vstdelayest::app::utf8 (u8"Switch / Projects…"));
    auto* editorBtn = findButtonByText (sidebar, "Plugin Editor");
    auto* cloneBtn  = findButtonByText (sidebar, vstdelayest::app::utf8 (u8"Clone for Next Patch…"));
    ASSERT_NE (switchBtn, nullptr);
    ASSERT_NE (editorBtn, nullptr);
    ASSERT_NE (cloneBtn,  nullptr);
    EXPECT_TRUE (switchBtn->isVisible());
    EXPECT_TRUE (editorBtn->isVisible());
    EXPECT_TRUE (cloneBtn->isVisible());

    for (const int h : { 700, 560, 480 })
    {
        sidebar.setBounds (0, 0, SidebarComponent::kPreferredWidth, h);
        expectVisibleChildrenWithinBoundsAndNonOverlapping (
            sidebar, SidebarComponent::kPreferredWidth, h);

        // Verify none of the workflow step rows overlap the header/footer buttons.
        for (const auto step : vstdelayest::app::kAllSteps)
        {
            const auto rowBounds = sidebar.stepRowBounds (step);
            EXPECT_GT    (rowBounds.getHeight(), 0);
            EXPECT_FALSE (rowBounds.intersects (switchBtn->getBounds()));
            EXPECT_FALSE (rowBounds.intersects (editorBtn->getBounds()));
            EXPECT_FALSE (rowBounds.intersects (cloneBtn->getBounds()));
        }

        juce::Image img (juce::Image::ARGB, SidebarComponent::kPreferredWidth, h, true);
        juce::Graphics g (img);
        sidebar.paintEntireComponent (g, false);
    }

    sidebar.setProject (nullptr);
    sidebar.setBounds (0, 0, SidebarComponent::kPreferredWidth, 700);
    EXPECT_FALSE (switchBtn->isVisible());
    EXPECT_FALSE (editorBtn->isVisible());
    EXPECT_FALSE (cloneBtn->isVisible());
    expectVisibleChildrenWithinBoundsAndNonOverlapping (
        sidebar, SidebarComponent::kPreferredWidth, 700);
}

TEST (SidebarComponent, PluginStatusBadgeAndPluginEditorButtonState)
{
    using vstdelayest::ui::shell::SidebarComponent;
    ScopedTempDir tmp;
    auto project = vstdelayest::project::ProjectScaffold::create (
        tmp.child ("Strings"), "Strings");

    SidebarComponent sidebar;
    sidebar.setProject (&project);

    EXPECT_EQ    (sidebar.pluginStatusText(), "No plugin loaded");
    EXPECT_FALSE (sidebar.isPluginEditorButtonEnabled());

    sidebar.setPluginStatus ({ true, "Kontakt 7", false });
    EXPECT_EQ   (sidebar.pluginStatusText(), vstdelayest::app::utf8 (u8"Kontakt 7 · unsaved"));
    EXPECT_TRUE (sidebar.isPluginEditorButtonEnabled());

    sidebar.setPluginStatus ({ true, "Kontakt 7", true });
    EXPECT_EQ   (sidebar.pluginStatusText(), vstdelayest::app::utf8 (u8"Kontakt 7 · patch saved"));
    EXPECT_TRUE (sidebar.isPluginEditorButtonEnabled());

    int openEditorClicks = 0;
    sidebar.onOpenPluginEditorClicked = [&] { ++openEditorClicks; };
    auto* editorBtn = findButtonByText (sidebar, "Plugin Editor");
    ASSERT_NE   (editorBtn, nullptr);
    ASSERT_TRUE (static_cast<bool> (editorBtn->onClick));
    editorBtn->onClick();
    EXPECT_EQ (openEditorClicks, 1);

    sidebar.setPluginStatus ({ false, {}, false });
    EXPECT_EQ    (sidebar.pluginStatusText(), "No plugin loaded");
    EXPECT_FALSE (sidebar.isPluginEditorButtonEnabled());
}
