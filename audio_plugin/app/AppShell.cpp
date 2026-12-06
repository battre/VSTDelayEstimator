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
#include "AppShell.h"

#include "Theme.h"

#include "../project/PluginLoader.h"
#include "../project/ProjectDuplicator.h"
#include "../project/ProjectIO.h"
#include "../project/ProjectScaffold.h"
#include "../io/YamlIO.h"
#include "../ui/pages/AnalyzePage.h"
#include "../ui/pages/ArticulationsPage.h"
#include "../ui/pages/AuditionPage.h"
#include "../ui/pages/ChecksPage.h"
#include "../ui/pages/ConfigurePage.h"
#include "../ui/pages/MeasurePage.h"
#include "../ui/pages/WelcomePage.h"

namespace vstdelayest::app
{

namespace
{
std::size_t stepIndex (Step s) noexcept
{
    return static_cast<std::size_t> (s);
}
}

AppShell::AppShell (hosting::HostedPluginManager& m,
                       audition::AuditionEngine*    engine)
    : manager (m), auditionEngine (engine)
{
    addChildComponent (sidebar);
    sidebar.onStepClicked = [this] (Step s) { navigateTo (s); };

    auto welcome = std::make_unique<ui::pages::WelcomePage> (recents);
    welcome->onNewProjectChosen  = [this] (juce::File f) { createProject (f); };
    welcome->onOpenProjectChosen = [this] (juce::File f) { openProject  (f); };
    welcome->onDuplicateProjectChosen =
        [this] (juce::File src, juce::File dst, bool includeRuns)
    {
        try
        {
            project::ProjectDuplicator::Options opts;
            opts.includeRunsAndChecks = includeRuns;
            opts.newName              = dst.getFileName().toStdString();
            project::ProjectDuplicator::duplicate (src, dst, opts);
            openProject (dst);
        }
        catch (const std::exception& e)
        {
            juce::AlertWindow::showAsync (
                juce::MessageBoxOptions{}
                    .withIconType (juce::MessageBoxIconType::WarningIcon)
                    .withTitle    ("Duplicate failed")
                    .withMessage  (e.what())
                    .withButton   ("OK", 1),
                nullptr);
        }
    };
    welcomePage = std::move (welcome);
    addAndMakeVisible (*welcomePage);
    visiblePage = welcomePage.get();
}

AppShell::~AppShell() = default;

bool AppShell::openProject (const juce::File& dir)
{
    std::optional<project::Project> loaded;
    try
    {
        auto p = project::ProjectIO::load (dir);
        p.refresh();   // pick up YAMLs the user may have dropped in by hand
        loaded = std::move (p);
    }
    catch (const std::exception& e)
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions{}
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle    ("Could not open project")
                .withMessage  (juce::String (e.what()))
                .withButton   ("OK", 1),
            nullptr);
        return false;
    }

    // Tear down existing pages (including any open PluginEditorWindow
    // referencing the previously-loaded AudioPluginInstance) before
    // replacing `project` or unloading/restoring plugins.
    clearPages();
    project = std::move (*loaded);
    recents.add (dir);

    // Auto-restore the persisted plugin + patch so the user lands back where
    // they left off, instead of having to re-pick the plugin from the
    // Configure page every time.
    if (project->hasPlugin())
    {
        const auto result = project::PluginLoader::restorePluginAndPatch (*project, manager);
        if (! result.pluginLoaded)
        {
            juce::AlertWindow::showAsync (
                juce::MessageBoxOptions{}
                    .withIconType (juce::MessageBoxIconType::WarningIcon)
                    .withTitle    ("Could not restore plugin")
                    .withMessage  (juce::String ("Open the Configure step to re-pick the plugin.\n\n")
                                       + result.errorMessage)
                    .withButton   ("OK", 1),
                nullptr);
        }
    }

    rebuildPagesForOpenProject();
    sidebar.setProject (&*project);
    currentStep = Step::Configure;
    sidebar.setActiveStep (currentStep);
    sidebar.setVisible (true);

    if (welcomePage != nullptr)
        welcomePage->setVisible (false);

    showPage (stepPages[stepIndex (currentStep)].get());
    resized();
    return true;
}

bool AppShell::createProject (const juce::File& dir, const juce::String& name)
{
    try
    {
        project::ProjectScaffold::create (dir, name.toStdString());
    }
    catch (const std::exception& e)
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions{}
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle    ("Could not create project")
                .withMessage  (juce::String (e.what()))
                .withButton   ("OK", 1),
            nullptr);
        return false;
    }
    return openProject (dir);
}

void AppShell::closeProject()
{
    sidebar.setProject (nullptr);
    sidebar.setVisible (false);
    clearPages();
    project.reset();

    if (welcomePage != nullptr)
    {
        if (auto* w = dynamic_cast<ui::pages::WelcomePage*> (welcomePage.get()))
            w->refreshRecents();
        welcomePage->setVisible (true);
        showPage (welcomePage.get());
    }
    resized();
}

void AppShell::navigateTo (Step s)
{
    if (! project.has_value())
        return;
    if (s == currentStep)
        return;

    auto commit = [this, s]
    {
        currentStep = s;
        sidebar.setActiveStep (s);
        showPage (stepPages[stepIndex (s)].get());
        resized();
    };

    // The Articulations page may be holding unsaved edits — ask before
    // navigating away so the user doesn't lose form work to a stray
    // sidebar click.  Other pages have no comparable "dirty" state, so
    // they fall through to the immediate commit.
    auto* currentPage = stepPages[stepIndex (currentStep)].get();
    if (auto* art = dynamic_cast<ui::pages::ArticulationsPage*> (currentPage);
        art != nullptr && art->isDirty())
    {
        juce::Component::SafePointer<AppShell> safeShell (this);
        art->requestLeave ([safeShell, commit] (bool proceed)
        {
            if (safeShell == nullptr)
                return;
            if (proceed)
                commit();
            else
                safeShell->sidebar.setActiveStep (safeShell->currentStep);  // restore sidebar highlight
        });
        return;
    }

    commit();
}

void AppShell::setStepPage (Step s, std::unique_ptr<juce::Component> page)
{
    auto& slot = stepPages[stepIndex (s)];
    if (slot != nullptr)
    {
        if (visiblePage == slot.get())
            visiblePage = nullptr;
        removeChildComponent (slot.get());
    }
    slot = std::move (page);
    if (slot != nullptr)
    {
        addChildComponent (*slot);
        if (currentStep == s && project.has_value())
            showPage (slot.get());
    }
    resized();
}

void AppShell::rebuildPagesForOpenProject()
{
    clearPages();
    if (! project.has_value())
        return;

    auto refreshSidebar = [this]
    {
        if (project.has_value())
            sidebar.setProject (&*project);
    };

    for (const auto step : kAllSteps)
    {
        std::unique_ptr<juce::Component> page;

        switch (step)
        {
            case Step::Configure:
            {
                auto configure = std::make_unique<ui::pages::ConfigurePage> (manager, *project);
                configure->onProjectMutated = refreshSidebar;
                page = std::move (configure);
                break;
            }
            case Step::Articulations:
            {
                auto art = std::make_unique<ui::pages::ArticulationsPage> (*project);
                art->onProjectMutated = refreshSidebar;
                page = std::move (art);
                break;
            }
            case Step::Checks:
            {
                auto checks = std::make_unique<ui::pages::ChecksPage> (manager, *project);
                checks->onProjectMutated = refreshSidebar;
                page = std::move (checks);
                break;
            }
            case Step::Measure:
            {
                auto measure = std::make_unique<ui::pages::MeasurePage> (manager, *project);
                measure->onProjectMutated = refreshSidebar;
                page = std::move (measure);
                break;
            }
            case Step::Analyze:
            {
                auto analyze = std::make_unique<ui::pages::AnalyzePage> (
                    *project, &manager.getPreviewPlayer());
                analyze->onProjectMutated = refreshSidebar;
                page = std::move (analyze);
                break;
            }
            case Step::Audition:
            {
                if (auditionEngine != nullptr)
                {
                    auto audition = std::make_unique<ui::pages::AuditionPage> (
                        *auditionEngine, *project);
                    audition->onProjectMutated = refreshSidebar;
                    page = std::move (audition);
                }
                break;
            }
        }

        if (page != nullptr)
            addChildComponent (*page);
        stepPages[stepIndex (step)] = std::move (page);
    }
}

void AppShell::clearPages()
{
    for (auto& p : stepPages)
    {
        if (p != nullptr)
        {
            // Avoid leaving visiblePage dangling at the now-deleted page;
            // showPage()'s setVisible(false) on the corpse would segfault.
            if (visiblePage == p.get())
                visiblePage = nullptr;
            removeChildComponent (p.get());
        }
        p.reset();
    }
}

void AppShell::showPage (juce::Component* page)
{
    if (visiblePage != nullptr && visiblePage != page)
        visiblePage->setVisible (false);
    visiblePage = page;
    if (visiblePage != nullptr)
        visiblePage->setVisible (true);
}

void AppShell::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void AppShell::resized()
{
    auto bounds = getLocalBounds();
    if (sidebar.isVisible())
    {
        sidebar.setBounds (bounds.removeFromLeft (ui::shell::SidebarComponent::kPreferredWidth));
    }
    if (visiblePage != nullptr)
        visiblePage->setBounds (bounds);
}

}  // namespace vstdelayest::app
