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
#include "Utf8.h"

#include "../project/PluginLoader.h"
#include "../project/ProjectDuplicator.h"
#include "../project/ProjectIO.h"
#include "../project/ProjectScaffold.h"
#include "../io/YamlIO.h"
#include "../schemas/Plugin.h"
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

bool loadedPluginMatchesProject (const hosting::HostedPluginManager& manager,
                                 const project::Project&             project)
{
    const auto ids = manager.getPluginIds();
    if (ids.empty())
        return false;

    const auto* data = manager.getPluginData (ids.front());
    if (data == nullptr || data->hasCrashed)
        return false;

    // If the project has not written plugin.yaml yet, keep the live plugin
    // that the user already loaded in ConfigurePage.
    if (! project.hasPlugin())
        return true;

    try
    {
        const auto pluginSchema = io::YamlIO::load (project.pluginYamlFile())
                                      .as<schemas::Plugin>();
        if (! pluginSchema.descriptionXml.empty())
        {
            if (auto xml = juce::parseXML (juce::String (pluginSchema.descriptionXml)))
            {
                juce::PluginDescription expected;
                if (expected.loadFromXml (*xml))
                    return expected.createIdentifierString() == data->description.createIdentifierString()
                        || (expected.fileOrIdentifier == data->description.fileOrIdentifier
                            && expected.name == data->description.name);
            }
        }
        return juce::String (pluginSchema.path) == data->description.fileOrIdentifier;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

/** Compact modal dialog for "Clone for Next Patch…": lets the user pick a
 *  parent folder and type the new project's name with live target-path
 *  preview and validation.  Lives until its DialogWindow closes. */
class CloneForNextPatchDialog final : public juce::Component
{
public:
    CloneForNextPatchDialog (juce::File sourceProjectRoot,
                             std::function<void (juce::File, juce::String)> onConfirmCb)
        : sourceRoot (std::move (sourceProjectRoot)),
          parentDir (sourceRoot.getParentDirectory()),
          onConfirm (std::move (onConfirmCb))
    {
        introLabel.setColour (juce::Label::textColourId, theme::textDim());
        introLabel.setFont (juce::FontOptions (13.0f));
        introLabel.setJustificationType (juce::Justification::topLeft);
        introLabel.setText (
            "Copies plugin settings, measurement defaults, and articulations "
            "without runs, checks, or patch state. Keeps the loaded plugin open.",
            juce::dontSendNotification);
        addAndMakeVisible (introLabel);

        auto styleHeader = [] (juce::Label& l, const juce::String& text)
        {
            l.setColour (juce::Label::textColourId, theme::text());
            l.setFont (juce::FontOptions (13.0f, juce::Font::bold));
            l.setText (text, juce::dontSendNotification);
        };
        styleHeader (parentHeaderLabel, "Parent folder");
        styleHeader (nameHeaderLabel,   "New project name");
        addAndMakeVisible (parentHeaderLabel);
        addAndMakeVisible (nameHeaderLabel);

        parentPathLabel.setColour (juce::Label::backgroundColourId, theme::surface());
        parentPathLabel.setColour (juce::Label::outlineColourId,    theme::border());
        parentPathLabel.setColour (juce::Label::textColourId,       theme::textDim());
        parentPathLabel.setFont (juce::FontOptions (13.0f));
        parentPathLabel.setMinimumHorizontalScale (0.7f);
        addAndMakeVisible (parentPathLabel);

        browseButton.setButtonText (utf8 (u8"Browse…"));
        browseButton.onClick = [this] { browseParentFolder(); };
        addAndMakeVisible (browseButton);

        nameEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
        nameEditor.setColour (juce::TextEditor::textColourId,       theme::text());
        nameEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
        nameEditor.setFont (juce::FontOptions (14.0f));
        nameEditor.setTextToShowWhenEmpty ("e.g. Violins II", theme::textDim());
        nameEditor.onTextChange = [this] { updateValidation(); };
        nameEditor.onReturnKey  = [this] { tryConfirm(); };
        nameEditor.onEscapeKey  = [this] { closeModal (0); };
        addAndMakeVisible (nameEditor);

        previewLabel.setFont (juce::FontOptions (12.0f));
        previewLabel.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (previewLabel);

        cancelButton.onClick = [this] { closeModal (0); };
        cloneButton .onClick = [this] { tryConfirm(); };
        addAndMakeVisible (cancelButton);
        addAndMakeVisible (cloneButton);

        updateValidation();
        setSize (500, 260);

        juce::Component::SafePointer<CloneForNextPatchDialog> safeSelf (this);
        juce::MessageManager::callAsync ([safeSelf]
        {
            if (safeSelf != nullptr && safeSelf->isShowing())
                safeSelf->nameEditor.grabKeyboardFocus();
        });
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg());
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced (16);

        introLabel.setBounds (b.removeFromTop (38));
        b.removeFromTop (8);

        parentHeaderLabel.setBounds (b.removeFromTop (20));
        b.removeFromTop (4);
        auto parentRow = b.removeFromTop (28);
        browseButton.setBounds (parentRow.removeFromRight (92));
        parentRow.removeFromRight (8);
        parentPathLabel.setBounds (parentRow);
        b.removeFromTop (12);

        nameHeaderLabel.setBounds (b.removeFromTop (20));
        b.removeFromTop (4);
        nameEditor.setBounds (b.removeFromTop (28));
        b.removeFromTop (8);

        auto buttons = b.removeFromBottom (32);
        cancelButton.setBounds (buttons.removeFromRight (90));
        buttons.removeFromRight (8);
        cloneButton .setBounds (buttons.removeFromRight (96));
        b.removeFromBottom (8);

        previewLabel.setBounds (b);
    }

private:
    void browseParentFolder()
    {
        folderChooser = std::make_unique<juce::FileChooser> (
            utf8 (u8"Choose a parent folder for the cloned project…"),
            parentDir.isDirectory() ? parentDir
                                    : juce::File::getSpecialLocation (juce::File::userHomeDirectory),
            "*");

        juce::Component::SafePointer<CloneForNextPatchDialog> safeSelf (this);
        folderChooser->launchAsync (
            juce::FileBrowserComponent::openMode
                | juce::FileBrowserComponent::canSelectDirectories,
            [safeSelf] (const juce::FileChooser& fc)
            {
                if (safeSelf == nullptr)
                    return;
                const auto chosen = fc.getResult();
                if (chosen.isDirectory())
                {
                    safeSelf->parentDir = chosen;
                    safeSelf->updateValidation();
                }
            });
    }

    bool validate (juce::File& outTarget, juce::String& outTrimmedName, juce::String& outMessage) const
    {
        outTrimmedName = nameEditor.getText().trim();
        if (outTrimmedName.isEmpty())
        {
            outMessage = "Enter a name for the cloned project.";
            return false;
        }
        if (outTrimmedName.containsChar ('/')
            || outTrimmedName.containsChar ('\\')
            || outTrimmedName == "."
            || outTrimmedName == "..")
        {
            outMessage = "Project name cannot contain path separators.";
            return false;
        }
        if (! parentDir.isDirectory())
        {
            outMessage = "Choose an existing parent folder.";
            return false;
        }

        outTarget = parentDir.getChildFile (outTrimmedName);
        if (outTarget == sourceRoot || outTarget.isAChildOf (sourceRoot))
        {
            outMessage = "Destination cannot be inside the current project.";
            return false;
        }
        if (outTarget.getChildFile ("project.yaml").existsAsFile())
        {
            outMessage = "That folder already contains a project.";
            return false;
        }

        outMessage = "Destination: " + outTarget.getFullPathName();
        return true;
    }

    void updateValidation()
    {
        parentPathLabel.setText (parentDir.getFullPathName(), juce::dontSendNotification);

        juce::File   target;
        juce::String trimmedName;
        juce::String message;
        const bool ok = validate (target, trimmedName, message);

        previewLabel.setColour (juce::Label::textColourId,
                                ok ? theme::textDim() : juce::Colour (0xfff08a75));
        previewLabel.setText (message, juce::dontSendNotification);
        cloneButton.setEnabled (ok);
    }

    void tryConfirm()
    {
        juce::File   target;
        juce::String trimmedName;
        juce::String message;
        if (! validate (target, trimmedName, message))
            return;

        auto cb = std::move (onConfirm);
        closeModal (1);
        if (cb)
            cb (target, trimmedName);
    }

    void closeModal (int result)
    {
        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState (result);
    }

    juce::File sourceRoot;
    juce::File parentDir;
    std::function<void (juce::File, juce::String)> onConfirm;

    juce::Label      introLabel;
    juce::Label      parentHeaderLabel;
    juce::Label      parentPathLabel;
    juce::TextButton browseButton;
    juce::Label      nameHeaderLabel;
    juce::TextEditor nameEditor;
    juce::Label      previewLabel;
    juce::TextButton cloneButton  { "Clone"  };
    juce::TextButton cancelButton { "Cancel" };
    std::unique_ptr<juce::FileChooser> folderChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CloneForNextPatchDialog)
};

}  // namespace

class AppShell::LoadingOverlay final : public juce::Component
{
public:
    LoadingOverlay()
    {
        setInterceptsMouseClicks (true, true);
        setAlwaysOnTop (true);
    }

    void setMessage (const juce::String& titleText, const juce::String& subtitleText)
    {
        title    = titleText;
        subtitle = subtitleText;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg().withAlpha (0.82f));

        const auto card = getLocalBounds().withSizeKeepingCentre (
            juce::jmin (460, getWidth() - 48), 112).toFloat();

        g.setColour (theme::surface());
        g.fillRoundedRectangle (card, 8.0f);
        g.setColour (theme::border());
        g.drawRoundedRectangle (card, 8.0f, 1.0f);

        auto inner = card.reduced (20.0f, 16.0f);
        g.setColour (theme::text());
        g.setFont (juce::FontOptions (15.5f, juce::Font::bold));
        g.drawFittedText (title, inner.removeFromTop (30.0f).toNearestInt(),
                          juce::Justification::centred, 1);

        inner.removeFromTop (6.0f);
        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (13.0f));
        g.drawFittedText (subtitle, inner.toNearestInt(),
                          juce::Justification::centred, 2);
    }

private:
    juce::String title;
    juce::String subtitle;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LoadingOverlay)
};

class AppShell::CrashBanner final : public juce::Component
{
public:
    static constexpr int kHeight = 44;

    CrashBanner()
    {
        messageLabel.setColour (juce::Label::textColourId, theme::text());
        messageLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
        messageLabel.setJustificationType (juce::Justification::centredLeft);
        addAndMakeVisible (messageLabel);

        reloadButton.setTooltip ("Unload the crashed plugin instance and reload it from the project.");
        reloadButton.onClick = [this] { if (onReload) onReload(); };
        addAndMakeVisible (reloadButton);

        configureButton.setTooltip ("Jump to the Configure page to pick or reload a plugin.");
        configureButton.onClick = [this] { if (onConfigure) onConfigure(); };
        addAndMakeVisible (configureButton);
    }

    std::function<void()> onReload;
    std::function<void()> onConfigure;

    void setState (const juce::String& message, bool canReload, bool canConfigure)
    {
        messageLabel.setText (message, juce::dontSendNotification);
        reloadButton.setVisible (canReload);
        configureButton.setVisible (canConfigure);
        resized();
        repaint();
    }

    [[nodiscard]] juce::String getMessage() const { return messageLabel.getText(); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::danger().withAlpha (0.20f));
        g.setColour (theme::danger());
        g.fillRect (0, getHeight() - 1, getWidth(), 1);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 8);
        if (configureButton.isVisible())
        {
            configureButton.setBounds (r.removeFromRight (104));
            r.removeFromRight (8);
        }
        if (reloadButton.isVisible())
        {
            reloadButton.setBounds (r.removeFromRight (116));
            r.removeFromRight (12);
        }
        messageLabel.setBounds (r);
    }

private:
    juce::Label      messageLabel;
    juce::TextButton reloadButton    { "Reload plugin" };
    juce::TextButton configureButton { "Configure..." };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CrashBanner)
};

AppShell::AppShell (hosting::HostedPluginManager& m,
                       audition::AuditionEngine*    engine)
    : manager (m), auditionEngine (engine)
{
    addChildComponent (sidebar);
    sidebar.onStepClicked              = [this] (Step s) { navigateTo (s); };
    sidebar.onOpenPluginEditorClicked  = [this] { openPluginEditor(); };
    sidebar.onCloneForNextPatchClicked = [this] { handleCloneForNextPatchClicked(); };
    sidebar.onSwitchProjectClicked     = [this] (juce::File dir) { handleSwitchProjectClicked (dir); };
    sidebar.onCloseProjectClicked      = [this] { handleCloseProjectClicked(); };
    sidebar.getRecentProjects          = [this] { return recents.entries(); };

    auto welcome = std::make_unique<ui::pages::WelcomePage> (recents, &manager);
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

    loadingOverlay = std::make_unique<LoadingOverlay>();
    addChildComponent (*loadingOverlay);

    crashBanner = std::make_unique<CrashBanner>();
    crashBanner->onReload    = [this] { reloadCrashedPlugins(); };
    crashBanner->onConfigure = [this] { navigateTo (Step::Configure); };
    addChildComponent (*crashBanner);

    manager.addChangeListener (this);
    refreshCrashBanner();
}

AppShell::~AppShell()
{
    manager.removeChangeListener (this);
    closePluginEditor();
    clearPages();
}

Step AppShell::initialStepForProject (const project::Project& proj)
{
    if (! isStepComplete (proj, Step::Configure))
        return Step::Configure;
    if (! isStepComplete (proj, Step::Articulations))
        return Step::Articulations;
    if (! isStepComplete (proj, Step::Measure))
        return Step::Measure;
    return Step::Analyze;
}

bool AppShell::ensurePluginLoaded()
{
    if (restoringPlugin)
        return false;

    if (! manager.getPluginIds().empty())
        return true;

    if (! project.has_value() || ! project->hasPlugin())
        return false;

    // Lazy-load the configured plugin & patch on first editor open or audition
    // playback rather than blocking project open when the user may only want to
    // inspect results.
    struct RestoreGuard
    {
        AppShell& shell;
        explicit RestoreGuard (AppShell& s) noexcept : shell (s) { shell.restoringPlugin = true; }
        ~RestoreGuard()
        {
            shell.restoringPlugin = false;
            if (shell.loadingOverlay != nullptr)
                shell.loadingOverlay->setVisible (false);
        }
    } guard (*this);

    juce::String pluginTitle ("Plugin");
    try
    {
        const auto p = io::YamlIO::load (project->pluginYamlFile()).as<schemas::Plugin>();
        if (! p.name.empty())
            pluginTitle = juce::String (p.name);
    }
    catch (...) {}

    if (loadingOverlay != nullptr)
    {
        loadingOverlay->setMessage (
            "Initializing " + pluginTitle + utf8 (u8"…"),
            "Loading instrument and restoring patch. This may take some time" + utf8 (u8"…"));
        loadingOverlay->setBounds (getLocalBounds());
        loadingOverlay->toFront (false);
        loadingOverlay->setVisible (true);
        loadingOverlay->repaint();
        if (auto* peer = getPeer())
            peer->performAnyPendingRepaintsNow();
    }

    const auto result = project::PluginLoader::restorePluginAndPatch (*project, manager);

    if (loadingOverlay != nullptr)
        loadingOverlay->setVisible (false);

    if (auto* cfg = dynamic_cast<ui::pages::ConfigurePage*> (
            stepPages[stepIndex (Step::Configure)].get()))
    {
        cfg->syncFromManager();
    }
    refreshSidebar();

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
        return false;
    }

    return ! manager.getPluginIds().empty();
}

void AppShell::openPluginEditor()
{
    if (! ensurePluginLoaded())
        return;

    const auto ids = manager.getPluginIds();
    if (ids.empty())
        return;

    const auto pluginId = ids.front();
    const auto* data     = manager.getPluginData (pluginId);
    auto*       instance = manager.getPluginInstance (pluginId);
    if (data == nullptr || data->hasCrashed || instance == nullptr)
        return;

    // Raise and focus the existing editor window instead of opening a duplicate.
    if (pluginEditorWindow != nullptr && pluginEditorWindow->isVisible())
    {
        pluginEditorWindow->toFront (true);
        return;
    }

    // Destroy any hidden/pending-close editor window before creating a new
    // AudioProcessorEditor (VST3/AU plugins disallow two simultaneous editors).
    closePluginEditor();

    auto window = std::make_unique<ui::widgets::PluginEditorWindow> (
        data->description.name, *instance);
    auto* rawWindow = window.get();
    juce::Component::SafePointer<AppShell> safeShell (this);
    window->onCloseRequested = [safeShell, rawWindow]
    {
        if (safeShell != nullptr && safeShell->pluginEditorWindow.get() == rawWindow)
            safeShell->closePluginEditor();
    };
    pluginEditorWindow = std::move (window);
}

void AppShell::closePluginEditor()
{
    pluginEditorWindow.reset();
}

void AppShell::togglePluginEditor()
{
    if (isPluginEditorOpen())
        closePluginEditor();
    else
        openPluginEditor();
}

bool AppShell::isPluginEditorOpen() const noexcept
{
    return pluginEditorWindow != nullptr && pluginEditorWindow->isVisible();
}

bool AppShell::openProject (const juce::File& dir)
{
    if (restoringPlugin)
        return false;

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

    // Close any open PluginEditorWindow, unload any previously-loaded plugin
    // from an earlier project, and tear down existing pages before replacing
    // `project` (zero UAF).  The new project's plugin/patch is loaded lazily
    // when the user opens the plugin editor so opening a project stays instant.
    closePluginEditor();
    clearPages();
    for (const auto existingId : manager.getPluginIds())
        manager.unloadPlugin (existingId);
    project = std::move (*loaded);
    recents.add (dir);

    rebuildPagesForOpenProject();
    currentStep = initialStepForProject (*project);
    refreshSidebar();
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
    if (restoringPlugin)
        return false;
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

bool AppShell::cloneProjectForNextPatch (const juce::File&   destination,
                                         const juce::String& newName)
{
    if (restoringPlugin || ! project.has_value())
        return false;

    try
    {
        project::ProjectDuplicator::cloneForNextPatch (
            project->root(), destination, newName.toStdString());
    }
    catch (const std::exception& e)
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions{}
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle    ("Clone for Next Patch failed")
                .withMessage  (juce::String (e.what()))
                .withButton   ("OK", 1),
            nullptr);
        return false;
    }

    // Load the cloned project first so a failure leaves the current project intact.
    std::optional<project::Project> loaded;
    try
    {
        auto p = project::ProjectIO::load (destination);
        p.refresh();
        loaded = std::move (p);
    }
    catch (const std::exception& e)
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions{}
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle    ("Could not open cloned project")
                .withMessage  (juce::String (e.what()))
                .withButton   ("OK", 1),
            nullptr);
        return false;
    }

    // If no matching plugin is currently loaded, fall back to normal openProject
    // which restores the plugin (if present) and lands on ConfigurePage.
    if (! loadedPluginMatchesProject (manager, *loaded))
        return openProject (destination);

    // Keep the currently loaded plugin instance alive across the project switch:
    // detach it from the outgoing ConfigurePage so ~ConfigurePage() does not
    // unload it, then tear down all pages before replacing `project`.
    if (auto* cfg = dynamic_cast<ui::pages::ConfigurePage*> (
            stepPages[stepIndex (Step::Configure)].get()))
    {
        cfg->detachPlugin();
    }

    clearPages();
    project = std::move (*loaded);
    recents.add (destination);

    rebuildPagesForOpenProject();
    currentStep = Step::Configure;
    refreshSidebar();
    sidebar.setActiveStep (currentStep);
    sidebar.setVisible (true);

    if (welcomePage != nullptr)
        welcomePage->setVisible (false);

    showPage (stepPages[stepIndex (currentStep)].get());
    resized();
    return true;
}

void AppShell::confirmLeaveCurrentPage (std::function<void()> onProceed)
{
    auto* currentPage = stepPages[stepIndex (currentStep)].get();
    if (auto* art = dynamic_cast<ui::pages::ArticulationsPage*> (currentPage);
        art != nullptr && art->isDirty())
    {
        juce::Component::SafePointer<AppShell> safeShell (this);
        art->requestLeave ([safeShell, cb = std::move (onProceed)] (bool proceed)
        {
            if (safeShell != nullptr && proceed && cb)
                cb();
        });
        return;
    }

    if (onProceed)
        onProceed();
}

void AppShell::handleCloneForNextPatchClicked()
{
    if (! project.has_value())
        return;

    juce::Component::SafePointer<AppShell> safeShell (this);
    confirmLeaveCurrentPage ([safeShell]
    {
        if (safeShell != nullptr)
            safeShell->showCloneForNextPatchDialog();
    });
}

void AppShell::handleSwitchProjectClicked (const juce::File& dir)
{
    juce::Component::SafePointer<AppShell> safeShell (this);
    confirmLeaveCurrentPage ([safeShell, dir]
    {
        if (safeShell != nullptr)
            safeShell->openProject (dir);
    });
}

void AppShell::handleCloseProjectClicked()
{
    juce::Component::SafePointer<AppShell> safeShell (this);
    confirmLeaveCurrentPage ([safeShell]
    {
        if (safeShell != nullptr)
            safeShell->closeProject();
    });
}

void AppShell::showCloneForNextPatchDialog()
{
    if (! project.has_value())
        return;

    juce::Component::SafePointer<AppShell> safeShell (this);
    auto* content = new CloneForNextPatchDialog (
        project->root(),
        [safeShell] (juce::File destination, juce::String name)
        {
            juce::MessageManager::callAsync ([safeShell, destination, name]
            {
                if (safeShell != nullptr)
                    safeShell->cloneProjectForNextPatch (destination, name);
            });
        });

    juce::DialogWindow::LaunchOptions opts;
    opts.dialogTitle                  = "Clone for Next Patch";
    opts.content.setOwned (content);
    opts.componentToCentreAround       = this;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar             = true;
    opts.resizable                     = false;
    opts.dialogBackgroundColour        = theme::bg();
    opts.launchAsync();
}

void AppShell::closeProject()
{
    if (restoringPlugin)
        return;
    closePluginEditor();
    sidebar.setProject (nullptr);
    sidebar.setPluginStatus ({});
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
    if (restoringPlugin || ! project.has_value())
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

void AppShell::refreshSidebar()
{
    if (! project.has_value())
    {
        sidebar.setProject (nullptr);
        sidebar.setPluginStatus ({});
        return;
    }

    sidebar.setProject (&*project);

    ui::shell::SidebarComponent::PluginStatus status;
    if (const auto ids = manager.getPluginIds(); ! ids.empty())
    {
        if (const auto* data = manager.getPluginData (ids.front());
            data != nullptr && ! data->hasCrashed)
        {
            status.pluginLoaded = true;
            status.pluginName   = data->description.name;
        }
    }
    else if (project->hasPlugin())
    {
        status.pluginConfigured = true;
        try
        {
            const auto p = io::YamlIO::load (project->pluginYamlFile()).as<schemas::Plugin>();
            if (! p.name.empty())
                status.pluginName = juce::String (p.name);
        }
        catch (...) {}
    }
    status.patchSaved = project->hasPatch();
    sidebar.setPluginStatus (status);
}

void AppShell::rebuildPagesForOpenProject()
{
    clearPages();
    if (! project.has_value())
        return;

    auto refreshSidebarCb = [this] { refreshSidebar(); };

    for (const auto step : kAllSteps)
    {
        std::unique_ptr<juce::Component> page;

        switch (step)
        {
            case Step::Configure:
            {
                auto configure = std::make_unique<ui::pages::ConfigurePage> (manager, *project);
                configure->onProjectMutated      = refreshSidebarCb;
                configure->onOpenEditorRequested = [this] { openPluginEditor(); };
                configure->onBeforePluginUnload  = [this] { closePluginEditor(); };
                configure->onPluginChanged       = refreshSidebarCb;
                page = std::move (configure);
                break;
            }
            case Step::Articulations:
            {
                auto art = std::make_unique<ui::pages::ArticulationsPage> (*project, &manager);
                art->onProjectMutated = refreshSidebarCb;
                page = std::move (art);
                break;
            }
            case Step::Checks:
            {
                auto checks = std::make_unique<ui::pages::ChecksPage> (manager, *project);
                checks->onProjectMutated = refreshSidebarCb;
                page = std::move (checks);
                break;
            }
            case Step::Measure:
            {
                auto measure = std::make_unique<ui::pages::MeasurePage> (manager, *project);
                measure->onProjectMutated = refreshSidebarCb;
                measure->onViewResults = [this]
                {
                    if (auto* analyze = dynamic_cast<ui::pages::AnalyzePage*> (
                            stepPages[stepIndex (Step::Analyze)].get()))
                    {
                        analyze->loadLatestRun();
                    }
                    navigateTo (Step::Analyze);
                };
                page = std::move (measure);
                break;
            }
            case Step::Analyze:
            {
                auto analyze = std::make_unique<ui::pages::AnalyzePage> (
                    *project, &manager.getPreviewPlayer());
                analyze->onProjectMutated = refreshSidebarCb;
                page = std::move (analyze);
                break;
            }
            case Step::Audition:
            {
                if (auditionEngine != nullptr)
                {
                    auto audition = std::make_unique<ui::pages::AuditionPage> (
                        *auditionEngine, *project);
                    audition->onProjectMutated     = refreshSidebarCb;
                    audition->onEnsurePluginLoaded = [this] { return ensurePluginLoaded(); };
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

bool AppShell::isCrashBannerVisible() const noexcept
{
    return crashBanner != nullptr && crashBanner->isVisible();
}

juce::String AppShell::getCrashBannerMessage() const
{
    return crashBanner != nullptr ? crashBanner->getMessage() : juce::String{};
}

void AppShell::refreshCrashBanner()
{
    if (crashBanner == nullptr)
        return;

    juce::StringArray crashedNames;
    for (const auto id : manager.getPluginIds())
    {
        if (const auto* d = manager.getPluginData (id); d != nullptr && d->hasCrashed)
        {
            const auto name = d->description.name.isNotEmpty()
                                  ? d->description.name
                                  : juce::String ("Hosted plugin");
            crashedNames.add (name);
        }
    }

    const bool shouldShow = ! crashedNames.isEmpty();
    const bool wasVisible = crashBanner->isVisible();

    if (shouldShow)
    {
        const auto names = crashedNames.joinIntoString (", ");
        const auto msg = names
            + " crashed and was isolated. Reload the plugin or switch to Configure.";
        const bool canReload    = project.has_value() && project->hasPlugin();
        const bool canConfigure = project.has_value();
        crashBanner->setState (msg, canReload, canConfigure);
        crashBanner->setVisible (true);
    }
    else
    {
        crashBanner->setVisible (false);
    }

    if (wasVisible != shouldShow)
        resized();
}

void AppShell::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source != &manager)
        return;
    refreshCrashBanner();
    if (project.has_value())
        refreshSidebar();
}

void AppShell::reloadCrashedPlugins()
{
    closePluginEditor();
    for (const auto id : manager.getPluginIds())
    {
        if (const auto* d = manager.getPluginData (id); d != nullptr && d->hasCrashed)
            manager.unloadPlugin (id);
    }
    refreshCrashBanner();
    if (project.has_value() && project->hasPlugin())
        ensurePluginLoaded();
    refreshCrashBanner();
}

void AppShell::resized()
{
    auto bounds = getLocalBounds();
    if (sidebar.isVisible())
    {
        sidebar.setBounds (bounds.removeFromLeft (ui::shell::SidebarComponent::kPreferredWidth));
    }
    if (crashBanner != nullptr && crashBanner->isVisible())
    {
        crashBanner->setBounds (bounds.removeFromTop (CrashBanner::kHeight));
    }
    if (visiblePage != nullptr)
        visiblePage->setBounds (bounds);
    if (loadingOverlay != nullptr)
        loadingOverlay->setBounds (getLocalBounds());
}

}  // namespace vstdelayest::app
