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
#include "../../app/Theme.h"

namespace vstdelayest::ui::pages
{

namespace
{
constexpr int kButtonH     = 44;
constexpr int kButtonW     = 200;
constexpr int kButtonGap   = 12;
constexpr int kHeaderH     = 200;
constexpr int kListPadding = 64;
}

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

    newButton.onClick       = [this] { launchNewProjectChooser(); };
    openButton.onClick      = [this] { launchOpenProjectChooser(); };
    duplicateButton.onClick = [this] { launchDuplicateFlow(); };
    batchButton.onClick     = [this] { launchBatchDialog(); };
    batchButton.setEnabled (manager != nullptr);
    addAndMakeVisible (newButton);
    addAndMakeVisible (openButton);
    addAndMakeVisible (duplicateButton);
    addAndMakeVisible (batchButton);

    includeRunsToggle.setColour (juce::ToggleButton::textColourId, theme::textDim());
    addAndMakeVisible (includeRunsToggle);

    recentsHeader.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    recentsHeader.setColour (juce::Label::textColourId, theme::textDim());
    addAndMakeVisible (recentsHeader);

    recentsList.setColour (juce::ListBox::backgroundColourId, theme::surface());
    recentsList.setRowHeight (32);
    addAndMakeVisible (recentsList);

    refreshRecents();
}

WelcomePage::~WelcomePage() = default;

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

    auto header = bounds.removeFromTop (kHeaderH);
    titleLabel.setBounds (header.removeFromTop (60).reduced (32, 0));
    subtitle  .setBounds (header.removeFromTop (28).reduced (32, 0));

    // Centred button row.
    const int row1Y = titleLabel.getBottom() + 60;
    const int availW = juce::jmax (320, bounds.getWidth() - kListPadding * 2);
    const int btnW   = juce::jmin (kButtonW, (availW - kButtonGap * 3) / 4);
    const int totalW = btnW * 4 + kButtonGap * 3;
    const int leftX  = (bounds.getWidth() - totalW) / 2;
    newButton      .setBounds (leftX,                        row1Y, btnW, kButtonH);
    openButton     .setBounds (leftX + (btnW + kButtonGap),     row1Y, btnW, kButtonH);
    duplicateButton.setBounds (leftX + (btnW + kButtonGap) * 2, row1Y, btnW, kButtonH);
    batchButton    .setBounds (leftX + (btnW + kButtonGap) * 3, row1Y, btnW, kButtonH);

    const int row2Y = row1Y + kButtonH + 8;
    includeRunsToggle.setBounds (leftX + (btnW + kButtonGap) * 2, row2Y, btnW, 22);

    bounds.removeFromTop (60 + 60 + kButtonH + 40);
    bounds.reduce (kListPadding, 0);
    recentsHeader.setBounds (bounds.removeFromTop (28));
    recentsList  .setBounds (bounds.reduced (0, 8));
}

// ── ListBoxModel ─────────────────────────────────────────────────────────────

int WelcomePage::getNumRows()
{
    return static_cast<int> (cachedRecents.size());
}

void WelcomePage::paintListBoxItem (int row, juce::Graphics& g,
                                       int width, int height, bool selected)
{
    if (row < 0 || row >= static_cast<int> (cachedRecents.size()))
        return;
    const auto& f = cachedRecents[static_cast<std::size_t> (row)];

    g.fillAll (selected ? theme::surfaceHi() : theme::surface());

    g.setColour (theme::text());
    g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
    g.drawText (f.getFileName(),
                 juce::Rectangle<int> (12, 4, width - 24, height / 2 - 4),
                 juce::Justification::bottomLeft);

    g.setColour (theme::textDim());
    g.setFont (juce::FontOptions (12.0f));
    g.drawText (f.getParentDirectory().getFullPathName(),
                 juce::Rectangle<int> (12, height / 2, width - 24, height / 2 - 4),
                 juce::Justification::topLeft);
}

void WelcomePage::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    if (row < 0 || row >= static_cast<int> (cachedRecents.size()))
        return;
    if (onOpenProjectChosen)
        onOpenProjectChosen (cachedRecents[static_cast<std::size_t> (row)]);
}

// ── File choosers ────────────────────────────────────────────────────────────

void WelcomePage::launchNewProjectChooser()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Choose a directory for the new project",
        juce::File::getSpecialLocation (juce::File::userHomeDirectory),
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
            if (dir.getFullPathName().isNotEmpty() && safeThis->onNewProjectChosen)
                safeThis->onNewProjectChosen (dir);
        });
}

void WelcomePage::launchOpenProjectChooser()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Open a project directory",
        juce::File::getSpecialLocation (juce::File::userHomeDirectory),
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
            if (dir.exists() && safeThis->onOpenProjectChosen)
                safeThis->onOpenProjectChosen (dir);
        });
}

void WelcomePage::launchDuplicateFlow()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Pick the project to duplicate…"),
        juce::File::getSpecialLocation (juce::File::userHomeDirectory),
        "*");

    juce::Component::SafePointer<WelcomePage> safeThis (this);
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis] (const juce::FileChooser& fcSrc)
        {
            if (safeThis == nullptr)
                return;
            const auto source = fcSrc.getResult();
            if (! source.isDirectory()
                || ! source.getChildFile ("project.yaml").existsAsFile())
                return;

            const bool includeRuns = safeThis->includeRunsToggle.getToggleState();

            // Defer launching the second FileChooser onto the next message-loop
            // tick so overwriting `fileChooser` does not destroy the currently
            // executing FileChooser and its callback captures in place.
            juce::MessageManager::callAsync ([safeThis, source, includeRuns]
            {
                if (safeThis == nullptr)
                    return;

                safeThis->fileChooser = std::make_unique<juce::FileChooser> (
                    app::utf8 (u8"Pick a destination directory for the duplicate…"),
                    source.getParentDirectory(),
                    "*");

                safeThis->fileChooser->launchAsync (
                    juce::FileBrowserComponent::openMode
                        | juce::FileBrowserComponent::canSelectDirectories,
                    [safeThis, source, includeRuns] (const juce::FileChooser& fcDst)
                    {
                        if (safeThis == nullptr)
                            return;
                        const auto destination = fcDst.getResult();
                        if (destination.getFullPathName().isEmpty())
                            return;
                        if (safeThis->onDuplicateProjectChosen)
                            safeThis->onDuplicateProjectChosen (source, destination, includeRuns);
                    });
            });
        });
}

void WelcomePage::launchBatchDialog()
{
    if (manager == nullptr)
        return;

    auto* content = new widgets::BatchQueueDialog (*manager, recents.entries());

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

}  // namespace vstdelayest::ui::pages
