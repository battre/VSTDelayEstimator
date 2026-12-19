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
#include "WelcomePage.h"

#include "../widgets/BatchQueueDialog.h"
#include "../widgets/CaptureSprintDialog.h"
#include "../../app/Theme.h"

namespace vstdelayest::ui::pages
{

namespace
{
constexpr int kButtonH       = 44;
constexpr int kButtonW       = 200;
constexpr int kButtonGap     = 12;
constexpr int kListPadding   = 64;
constexpr int kRecentRowH    = 44;
constexpr int kRowBtnH       = 26;
constexpr int kRowDupBtnW    = 78;
constexpr int kRowRemoveBtnW = 68;
constexpr int kRowBtnGap     = 6;
constexpr int kRowPaddingX   = 12;

class RecentRowComponent final : public juce::Component
{
public:
    RecentRowComponent()
    {
        duplicateButton.setButtonText ("Duplicate");
        duplicateButton.setTooltip ("Duplicate this project into a new folder");
        removeButton.setButtonText ("Remove");
        removeButton.setTooltip ("Remove this project from the recent projects list");

        juce::Component::SafePointer<RecentRowComponent> safeSelf (this);
        duplicateButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr && safeSelf->onDuplicate)
                safeSelf->onDuplicate (safeSelf->projectDir);
        };
        removeButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr && safeSelf->onRemove)
                safeSelf->onRemove (safeSelf->projectDir);
        };

        addAndMakeVisible (duplicateButton);
        addAndMakeVisible (removeButton);
    }

    void update (const juce::File&            dir,
                 bool                         selected,
                 std::function<void (juce::File)> openCb,
                 std::function<void (juce::File)> duplicateCb,
                 std::function<void (juce::File)> removeCb)
    {
        projectDir  = dir;
        isSelected  = selected;
        onOpen      = std::move (openCb);
        onDuplicate = std::move (duplicateCb);
        onRemove    = std::move (removeCb);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bg = isSelected ? theme::surfaceHi()
                      : isHovered  ? theme::surface().brighter (0.06f)
                                   : theme::surface();
        g.fillAll (bg);

        const int actionsW = kRowDupBtnW + kRowBtnGap + kRowRemoveBtnW + kRowPaddingX * 2;
        const int textW    = juce::jmax (0, getWidth() - kRowPaddingX - actionsW);

        g.setColour (theme::text());
        g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
        g.drawText (projectDir.getFileName(),
                    juce::Rectangle<int> (kRowPaddingX, 4, textW, getHeight() / 2 - 2),
                    juce::Justification::bottomLeft, true);

        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (12.0f));
        g.drawText (projectDir.getParentDirectory().getFullPathName(),
                    juce::Rectangle<int> (kRowPaddingX, getHeight() / 2 + 2, textW, getHeight() / 2 - 6),
                    juce::Justification::topLeft, true);
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced (kRowPaddingX, 0);
        const int btnY = (getHeight() - kRowBtnH) / 2;
        removeButton   .setBounds (b.removeFromRight (kRowRemoveBtnW).withY (btnY).withHeight (kRowBtnH));
        b.removeFromRight (kRowBtnGap);
        duplicateButton.setBounds (b.removeFromRight (kRowDupBtnW).withY (btnY).withHeight (kRowBtnH));
    }

    void mouseEnter (const juce::MouseEvent&) override
    {
        isHovered = true;
        repaint();
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        isHovered = false;
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasClicked() && getLocalBounds().contains (e.getPosition()) && onOpen)
            onOpen (projectDir);
    }

private:
    juce::File projectDir;
    bool       isSelected { false };
    bool       isHovered  { false };

    std::function<void (juce::File)> onOpen;
    std::function<void (juce::File)> onDuplicate;
    std::function<void (juce::File)> onRemove;

    juce::TextButton duplicateButton;
    juce::TextButton removeButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RecentRowComponent)
};

}  // namespace

// ── DuplicateProjectDialog ───────────────────────────────────────────────────

DuplicateProjectDialog::DuplicateProjectDialog (juce::File      initialSource,
                                                ConfirmCallback onConfirmCb)
    : onConfirm (std::move (onConfirmCb))
{
    introLabel.setColour (juce::Label::textColourId, theme::textDim());
    introLabel.setFont (juce::FontOptions (13.0f));
    introLabel.setJustificationType (juce::Justification::topLeft);
    introLabel.setText (
        "Duplicate an existing project into a new folder. "
        "By default runs and sanity checks are omitted.",
        juce::dontSendNotification);
    addAndMakeVisible (introLabel);

    auto styleHeader = [] (juce::Label& l, const juce::String& text)
    {
        l.setColour (juce::Label::textColourId, theme::text());
        l.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        l.setText (text, juce::dontSendNotification);
    };
    styleHeader (sourceHeaderLabel, "Source project folder");
    styleHeader (parentHeaderLabel, "Destination parent folder");
    styleHeader (nameHeaderLabel,   "New project name");
    addAndMakeVisible (sourceHeaderLabel);
    addAndMakeVisible (parentHeaderLabel);
    addAndMakeVisible (nameHeaderLabel);

    auto stylePathLabel = [] (juce::Label& l)
    {
        l.setColour (juce::Label::backgroundColourId, theme::surface());
        l.setColour (juce::Label::outlineColourId,    theme::border());
        l.setColour (juce::Label::textColourId,       theme::textDim());
        l.setFont (juce::FontOptions (13.0f));
        l.setMinimumHorizontalScale (0.7f);
    };
    stylePathLabel (sourcePathLabel);
    stylePathLabel (parentPathLabel);
    addAndMakeVisible (sourcePathLabel);
    addAndMakeVisible (parentPathLabel);

    juce::Component::SafePointer<DuplicateProjectDialog> safeSelf (this);

    browseSourceButton.setButtonText (app::utf8 (u8"Browse…"));
    browseSourceButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->browseSourceFolder();
    };
    addAndMakeVisible (browseSourceButton);

    browseParentButton.setButtonText (app::utf8 (u8"Browse…"));
    browseParentButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->browseParentFolder();
    };
    addAndMakeVisible (browseParentButton);

    nameEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
    nameEditor.setColour (juce::TextEditor::textColourId,       theme::text());
    nameEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
    nameEditor.setFont (juce::FontOptions (14.0f));
    nameEditor.setTextToShowWhenEmpty ("e.g. Violins Copy", theme::textDim());
    nameEditor.onTextChange = [safeSelf]
    {
        if (safeSelf == nullptr)
            return;
        safeSelf->nameManuallySet = safeSelf->nameEditor.getText().trim().isNotEmpty();
        safeSelf->updateValidation();
    };
    nameEditor.onReturnKey = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->tryConfirm();
    };
    nameEditor.onEscapeKey = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->closeModal (0);
    };
    addAndMakeVisible (nameEditor);

    includeRunsToggle.setColour (juce::ToggleButton::textColourId, theme::text());
    includeRunsToggle.setToggleState (false, juce::dontSendNotification);
    addAndMakeVisible (includeRunsToggle);

    previewLabel.setFont (juce::FontOptions (12.0f));
    previewLabel.setJustificationType (juce::Justification::topLeft);
    addAndMakeVisible (previewLabel);

    cancelButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->closeModal (0);
    };
    duplicateButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->tryConfirm();
    };
    addAndMakeVisible (cancelButton);
    addAndMakeVisible (duplicateButton);

    if (initialSource.getFullPathName().isNotEmpty())
        setSourceDirectory (initialSource);
    else
        updateValidation();

    setSize (540, 380);

    juce::MessageManager::callAsync ([safeSelf]
    {
        if (safeSelf != nullptr && safeSelf->isShowing())
            safeSelf->nameEditor.grabKeyboardFocus();
    });
}

DuplicateProjectDialog::~DuplicateProjectDialog() = default;

DuplicateValidationResult DuplicateProjectDialog::validateRequest (
    const juce::File&   source,
    const juce::File&   parent,
    const juce::String& rawName)
{
    DuplicateValidationResult r;
    r.trimmedName = rawName.trim();

    if (source.getFullPathName().isEmpty())
    {
        r.message = "Choose a source project folder.";
        return r;
    }
    if (! source.isDirectory())
    {
        r.message = "Source folder does not exist.";
        return r;
    }
    if (! source.getChildFile ("project.yaml").existsAsFile())
    {
        r.message = "Source folder does not contain project.yaml.";
        return r;
    }
    if (parent.getFullPathName().isEmpty() || ! parent.isDirectory())
    {
        r.message = "Choose an existing destination parent folder.";
        return r;
    }
    if (r.trimmedName.isEmpty())
    {
        r.message = "Enter a name for the duplicated project.";
        return r;
    }
    if (r.trimmedName.containsChar ('/')
        || r.trimmedName.containsChar ('\\')
        || r.trimmedName.containsChar (':')
        || r.trimmedName == "."
        || r.trimmedName == "..")
    {
        r.message = "Project name cannot contain path separators.";
        return r;
    }

    r.resolvedDestination = parent.getChildFile (r.trimmedName);
    if (r.resolvedDestination == source)
    {
        r.message = "Destination cannot be the same as the source project.";
        return r;
    }
    if (r.resolvedDestination.isAChildOf (source))
    {
        r.message = "Destination cannot be inside the source project.";
        return r;
    }
    if (r.resolvedDestination.getChildFile ("project.yaml").existsAsFile())
    {
        r.message = "Destination folder already contains project.yaml.";
        return r;
    }

    r.valid   = true;
    r.message = "Destination: " + r.resolvedDestination.getFullPathName();
    return r;
}

void DuplicateProjectDialog::setSourceDirectory (const juce::File& dir)
{
    sourceDir = dir;
    if (sourceDir.getFullPathName().isNotEmpty())
    {
        if (! parentManuallySet || ! parentDir.isDirectory())
            parentDir = sourceDir.getParentDirectory();
        if (! nameManuallySet || nameEditor.getText().trim().isEmpty())
            nameEditor.setText (sourceDir.getFileName() + " Copy", juce::dontSendNotification);
    }
    updateValidation();
}

void DuplicateProjectDialog::setParentDirectory (const juce::File& dir)
{
    parentDir         = dir;
    parentManuallySet = dir.getFullPathName().isNotEmpty();
    updateValidation();
}

void DuplicateProjectDialog::setProjectName (const juce::String& name)
{
    nameEditor.setText (name, juce::dontSendNotification);
    nameManuallySet = name.trim().isNotEmpty();
    updateValidation();
}

void DuplicateProjectDialog::setIncludeRunsAndChecks (bool include)
{
    includeRunsToggle.setToggleState (include, juce::dontSendNotification);
}

DuplicateValidationResult DuplicateProjectDialog::currentValidation() const
{
    return validateRequest (sourceDir, parentDir, nameEditor.getText());
}

void DuplicateProjectDialog::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void DuplicateProjectDialog::resized()
{
    auto b = getLocalBounds().reduced (16);

    introLabel.setBounds (b.removeFromTop (34));
    b.removeFromTop (8);

    sourceHeaderLabel.setBounds (b.removeFromTop (18));
    b.removeFromTop (4);
    auto sourceRow = b.removeFromTop (28);
    browseSourceButton.setBounds (sourceRow.removeFromRight (92));
    sourceRow.removeFromRight (8);
    sourcePathLabel.setBounds (sourceRow);
    b.removeFromTop (10);

    parentHeaderLabel.setBounds (b.removeFromTop (18));
    b.removeFromTop (4);
    auto parentRow = b.removeFromTop (28);
    browseParentButton.setBounds (parentRow.removeFromRight (92));
    parentRow.removeFromRight (8);
    parentPathLabel.setBounds (parentRow);
    b.removeFromTop (10);

    nameHeaderLabel.setBounds (b.removeFromTop (18));
    b.removeFromTop (4);
    nameEditor.setBounds (b.removeFromTop (28));
    b.removeFromTop (10);

    includeRunsToggle.setBounds (b.removeFromTop (24));
    b.removeFromTop (8);

    auto buttons = b.removeFromBottom (32);
    cancelButton   .setBounds (buttons.removeFromRight (90));
    buttons.removeFromRight (8);
    duplicateButton.setBounds (buttons.removeFromRight (104));
    b.removeFromBottom (8);

    previewLabel.setBounds (b);
}

void DuplicateProjectDialog::browseSourceFolder()
{
    const auto initialDir = sourceDir.isDirectory()
        ? sourceDir
        : juce::File::getSpecialLocation (juce::File::userHomeDirectory);

    folderChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Choose the source project folder to duplicate…"),
        initialDir,
        "*");

    juce::Component::SafePointer<DuplicateProjectDialog> safeSelf (this);
    folderChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeSelf] (const juce::FileChooser& fc)
        {
            if (safeSelf == nullptr)
                return;
            const auto chosen = fc.getResult();
            if (chosen.getFullPathName().isNotEmpty())
                safeSelf->setSourceDirectory (chosen);
        });
}

void DuplicateProjectDialog::browseParentFolder()
{
    const auto initialDir = parentDir.isDirectory()
        ? parentDir
        : (sourceDir.isDirectory()
               ? sourceDir.getParentDirectory()
               : juce::File::getSpecialLocation (juce::File::userHomeDirectory));

    folderChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Choose a destination parent folder…"),
        initialDir,
        "*");

    juce::Component::SafePointer<DuplicateProjectDialog> safeSelf (this);
    folderChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeSelf] (const juce::FileChooser& fc)
        {
            if (safeSelf == nullptr)
                return;
            const auto chosen = fc.getResult();
            if (chosen.isDirectory())
                safeSelf->setParentDirectory (chosen);
        });
}

void DuplicateProjectDialog::updateValidation()
{
    sourcePathLabel.setText (
        sourceDir.getFullPathName().isNotEmpty() ? sourceDir.getFullPathName() : "No folder selected",
        juce::dontSendNotification);
    parentPathLabel.setText (
        parentDir.getFullPathName().isNotEmpty() ? parentDir.getFullPathName() : "No folder selected",
        juce::dontSendNotification);

    const auto result = currentValidation();
    previewLabel.setColour (juce::Label::textColourId,
                            result.valid ? theme::textDim() : juce::Colour (0xfff08a75));
    previewLabel.setText (result.message, juce::dontSendNotification);
    duplicateButton.setEnabled (result.valid);
}

void DuplicateProjectDialog::tryConfirm()
{
    const auto result = currentValidation();
    if (! result.valid)
        return;

    const auto src         = sourceDir;
    const auto dst         = result.resolvedDestination;
    const bool includeRuns = includeRunsToggle.getToggleState();

    auto cb = std::move (onConfirm);
    closeModal (1);
    if (cb)
        cb (src, dst, includeRuns);
}

void DuplicateProjectDialog::closeModal (int result)
{
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState (result);
}

// ── WelcomePage ──────────────────────────────────────────────────────────────

WelcomePage::WelcomePage (app::Recents& r, hosting::HostedPluginManager* m)
    : recents (r), manager (m)
{
    titleLabel.setFont (juce::FontOptions (32.0f, juce::Font::bold));
    titleLabel.setColour (juce::Label::textColourId, theme::text());
    titleLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (titleLabel);

    subtitle.setFont (juce::FontOptions (15.0f));
    subtitle.setColour (juce::Label::textColourId, theme::textDim());
    subtitle.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (subtitle);

    juce::Component::SafePointer<WelcomePage> safeThis (this);
    newButton.onClick = [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->launchNewProjectChooser();
    };
    openButton.onClick = [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->launchOpenProjectChooser();
    };
    duplicateButton.onClick = [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->launchDuplicateFlow();
    };
    batchButton.onClick = [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->launchBatchDialog();
    };
    batchButton.setEnabled (manager != nullptr);
    captureSprintButton.setTooltip (
        "Rapidly capture patch states for SINE Player, Albion Colossus, Opus, "
        "or custom Kontakt patches in a single plugin window");
    captureSprintButton.onClick = [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->launchCaptureSprintDialog();
    };
    captureSprintButton.setEnabled (manager != nullptr);
    addAndMakeVisible (newButton);
    addAndMakeVisible (openButton);
    addAndMakeVisible (duplicateButton);
    addAndMakeVisible (batchButton);
    addAndMakeVisible (captureSprintButton);

    recentsHeader.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    recentsHeader.setColour (juce::Label::textColourId, theme::textDim());
    addAndMakeVisible (recentsHeader);

    recentsList.setColour (juce::ListBox::backgroundColourId, theme::surface());
    recentsList.setRowHeight (kRecentRowH);
    addAndMakeVisible (recentsList);

    refreshRecents();
}

WelcomePage::~WelcomePage()
{
    captureSprintWindow.reset();
    cancelPendingUpdate();
}

void WelcomePage::refreshRecents()
{
    cachedRecents = recents.entries();
    recentsList.updateContent();
    recentsList.repaint();
}

void WelcomePage::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void WelcomePage::resized()
{
    auto bounds = getLocalBounds();
    const int listPad = juce::jmin (kListPadding, juce::jmax (24, bounds.getWidth() / 16));

    bounds.removeFromTop (36);
    titleLabel.setBounds (bounds.removeFromTop (44).reduced (32, 0));
    subtitle  .setBounds (bounds.removeFromTop (24).reduced (32, 0));
    bounds.removeFromTop (28);

    // Centred button row.
    auto buttonBand = bounds.removeFromTop (kButtonH);
    const int availW = juce::jmax (320, buttonBand.getWidth() - listPad * 2);
    const int btnW   = juce::jmin (kButtonW, (availW - kButtonGap * 4) / 5);
    const int totalW = btnW * 5 + kButtonGap * 4;
    const int leftX  = buttonBand.getX() + (buttonBand.getWidth() - totalW) / 2;
    const int rowY   = buttonBand.getY();
    newButton          .setBounds (leftX,                        rowY, btnW, kButtonH);
    openButton         .setBounds (leftX + (btnW + kButtonGap),     rowY, btnW, kButtonH);
    duplicateButton    .setBounds (leftX + (btnW + kButtonGap) * 2, rowY, btnW, kButtonH);
    batchButton        .setBounds (leftX + (btnW + kButtonGap) * 3, rowY, btnW, kButtonH);
    captureSprintButton.setBounds (leftX + (btnW + kButtonGap) * 4, rowY, btnW, kButtonH);

    bounds.removeFromTop (32);
    bounds.reduce (listPad, 0);
    recentsHeader.setBounds (bounds.removeFromTop (28));
    recentsList  .setBounds (bounds.reduced (0, 8));
}

// ── ListBoxModel ─────────────────────────────────────────────────────────────

int WelcomePage::getNumRows()
{
    return static_cast<int> (cachedRecents.size());
}

void WelcomePage::paintListBoxItem (int row, juce::Graphics& g,
                                    int /*width*/, int /*height*/, bool selected)
{
    if (row < 0 || row >= static_cast<int> (cachedRecents.size()))
        return;
    g.fillAll (selected ? theme::surfaceHi() : theme::surface());
}

juce::Component* WelcomePage::refreshComponentForRow (
    int rowNumber, bool isRowSelected, juce::Component* existingComponentToUpdate)
{
    if (rowNumber < 0 || rowNumber >= static_cast<int> (cachedRecents.size()))
    {
        delete existingComponentToUpdate;
        return nullptr;
    }

    auto* rowComp = dynamic_cast<RecentRowComponent*> (existingComponentToUpdate);
    if (rowComp == nullptr)
    {
        delete existingComponentToUpdate;
        rowComp = new RecentRowComponent();
    }

    const auto dir = cachedRecents[static_cast<std::size_t> (rowNumber)];
    juce::Component::SafePointer<WelcomePage> safeThis (this);

    rowComp->update (
        dir,
        isRowSelected,
        [safeThis] (juce::File f)
        {
            if (safeThis != nullptr && safeThis->onOpenProjectChosen)
                safeThis->onOpenProjectChosen (std::move (f));
        },
        [safeThis] (juce::File f)
        {
            if (safeThis != nullptr)
                safeThis->launchDuplicateFlow (f);
        },
        [safeThis] (juce::File f)
        {
            if (safeThis != nullptr)
                safeThis->queueRemoveRecent (f);
        });

    return rowComp;
}

void WelcomePage::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    if (row < 0 || row >= static_cast<int> (cachedRecents.size()))
        return;
    if (onOpenProjectChosen)
        onOpenProjectChosen (cachedRecents[static_cast<std::size_t> (row)]);
}

// ── Actions ──────────────────────────────────────────────────────────────────

void WelcomePage::queueRemoveRecent (const juce::File& dir)
{
    pendingRemovals.push_back (dir);
    triggerAsyncUpdate();
}

void WelcomePage::handleAsyncUpdate()
{
    if (pendingRemovals.empty())
        return;

    auto toRemove = std::move (pendingRemovals);
    pendingRemovals.clear();

    for (const auto& dir : toRemove)
        recents.remove (dir);

    refreshRecents();
}

juce::File WelcomePage::initialProjectBrowseDir() const
{
    if (lastBrowseDir.isDirectory())
        return lastBrowseDir;

    for (const auto& entry : recents.entries())
    {
        const auto parent = entry.getParentDirectory();
        if (parent.isDirectory())
            return parent;
        if (entry.isDirectory())
            return entry;
    }

    return juce::File::getSpecialLocation (juce::File::userHomeDirectory);
}

void WelcomePage::launchNewProjectChooser()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Choose a directory for the new project",
        initialProjectBrowseDir(),
        "*");

    juce::Component::SafePointer<WelcomePage> safeThis (this);
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis] (const juce::FileChooser& fc)
        {
            if (safeThis == nullptr)
                return;
            const auto dir = fc.getResult();
            if (dir.getFullPathName().isNotEmpty())
            {
                const auto parent = dir.getParentDirectory();
                if (parent.isDirectory())
                    safeThis->lastBrowseDir = parent;
                if (safeThis->onNewProjectChosen)
                    safeThis->onNewProjectChosen (dir);
            }
        });
}

void WelcomePage::launchOpenProjectChooser()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Open a project directory",
        initialProjectBrowseDir(),
        "*");

    juce::Component::SafePointer<WelcomePage> safeThis (this);
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis] (const juce::FileChooser& fc)
        {
            if (safeThis == nullptr)
                return;
            const auto dir = fc.getResult();
            if (dir.exists())
            {
                const auto parent = dir.getParentDirectory();
                if (parent.isDirectory())
                    safeThis->lastBrowseDir = parent;
                if (safeThis->onOpenProjectChosen)
                    safeThis->onOpenProjectChosen (dir);
            }
        });
}

void WelcomePage::launchDuplicateFlow (const juce::File& initialSource)
{
    juce::Component::SafePointer<WelcomePage> safeThis (this);
    auto* content = new DuplicateProjectDialog (
        initialSource,
        [safeThis] (juce::File source, juce::File destination, bool includeRuns)
        {
            juce::MessageManager::callAsync ([safeThis, source, destination, includeRuns]
            {
                if (safeThis != nullptr && safeThis->onDuplicateProjectChosen)
                    safeThis->onDuplicateProjectChosen (source, destination, includeRuns);
            });
        });

    juce::DialogWindow::LaunchOptions opts;
    opts.dialogTitle                  = "Duplicate Project";
    opts.content.setOwned (content);
    opts.componentToCentreAround       = this;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar             = true;
    opts.resizable                     = false;
    opts.dialogBackgroundColour        = theme::bg();
    opts.launchAsync();
}

void WelcomePage::launchBatchDialog (const std::vector<juce::File>& initialQueue)
{
    if (manager == nullptr)
        return;

    auto* content = new widgets::BatchQueueDialog (*manager, recents.entries(), initialQueue);

    juce::DialogWindow::LaunchOptions opts;
    opts.dialogTitle                  = "Batch Measure & Analyze";
    opts.content.setOwned (content);
    opts.componentToCentreAround       = this;
    opts.escapeKeyTriggersCloseButton = false;
    opts.useNativeTitleBar             = true;
    opts.resizable                     = true;
    opts.dialogBackgroundColour        = theme::bg();
    opts.launchAsync();
}

namespace
{
/** Modeless top-level window hosting CaptureSprintDialog so JUCE's modal
 *  manager never blocks interaction with the live plugin editor window. */
class CaptureSprintWindow final : public juce::DocumentWindow
{
public:
    CaptureSprintWindow (const juce::String&   title,
                         juce::Colour          bg,
                         std::function<void()> onClose)
        : juce::DocumentWindow (title, bg, juce::DocumentWindow::allButtons),
          onCloseRequested (std::move (onClose))
    {
        setUsingNativeTitleBar (true);
        setResizable (true, true);
    }

    void closeButtonPressed() override
    {
        if (onCloseRequested)
        {
            auto cb = std::move (onCloseRequested);
            cb();
        }
    }

private:
    std::function<void()> onCloseRequested;
};
}  // namespace

void WelcomePage::launchCaptureSprintDialog()
{
    if (manager == nullptr)
        return;

    if (captureSprintWindow != nullptr)
    {
        captureSprintWindow->setVisible (true);
        captureSprintWindow->toFront (true);
        return;
    }

    juce::Component::SafePointer<WelcomePage> safeThis (this);
    auto closeWindowAsync = [safeThis]
    {
        juce::MessageManager::callAsync ([safeThis]
        {
            if (safeThis != nullptr)
                safeThis->captureSprintWindow.reset();
        });
    };

    auto* content = new widgets::CaptureSprintDialog (
        *manager,
        [safeThis] (const std::vector<juce::File>& readyDirs)
        {
            juce::MessageManager::callAsync ([safeThis, readyDirs]
            {
                if (safeThis != nullptr)
                    safeThis->launchBatchDialog (readyDirs);
            });
        });
    content->onRequestClose = closeWindowAsync;

    auto win = std::make_unique<CaptureSprintWindow> ("Capture Sprint",
                                                      theme::bg(),
                                                      closeWindowAsync);
    win->setContentOwned (content, true);
    win->setResizeLimits (820, 560, 1600, 1200);
    win->centreAroundComponent (this, win->getWidth(), win->getHeight());
    win->setVisible (true);
    win->toFront (true);
    captureSprintWindow = std::move (win);
}

}  // namespace vstdelayest::ui::pages
