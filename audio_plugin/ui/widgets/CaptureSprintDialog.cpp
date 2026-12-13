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
#include "CaptureSprintDialog.h"

#include <algorithm>
#include <utility>

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../hosting/PluginScanner.h"

namespace vstdelayest::ui::widgets
{

namespace
{

constexpr juce::uint32 kAmberColour = 0xfff0b95b;
constexpr juce::uint32 kErrorColour = 0xfff08a75;

juce::String statusIcon (schemas::BatchItemStatus status)
{
    switch (status)
    {
        case schemas::BatchItemStatus::Done:      return app::utf8 (u8"✓");
        case schemas::BatchItemStatus::Pending:   return app::utf8 (u8"●");
        case schemas::BatchItemStatus::NeedsPrep: return app::utf8 (u8"○");
        case schemas::BatchItemStatus::Running:   return app::utf8 (u8"▶");
        case schemas::BatchItemStatus::Failed:    return app::utf8 (u8"✕");
        case schemas::BatchItemStatus::Skipped:   return app::utf8 (u8"–");
    }
    return "?";
}

juce::Colour statusColour (schemas::BatchItemStatus status)
{
    switch (status)
    {
        case schemas::BatchItemStatus::Done:      return theme::success();
        case schemas::BatchItemStatus::Pending:   return theme::accent();
        case schemas::BatchItemStatus::NeedsPrep: return juce::Colour (kAmberColour);
        case schemas::BatchItemStatus::Running:   return theme::accent();
        case schemas::BatchItemStatus::Failed:    return juce::Colour (kErrorColour);
        case schemas::BatchItemStatus::Skipped:   return theme::textDim();
    }
    return theme::textDim();
}

juce::String statusBadgeText (schemas::BatchItemStatus status)
{
    switch (status)
    {
        case schemas::BatchItemStatus::Done:      return "DONE";
        case schemas::BatchItemStatus::Pending:   return "CAPTURED / PENDING";
        case schemas::BatchItemStatus::NeedsPrep: return "NEEDS PREP";
        case schemas::BatchItemStatus::Running:   return "RUNNING";
        case schemas::BatchItemStatus::Failed:    return "FAILED";
        case schemas::BatchItemStatus::Skipped:   return "SKIPPED";
    }
    return {};
}

juce::Colour priorityBadgeColour (int priority)
{
    switch (std::clamp (priority, 1, 4))
    {
        case 1:  return theme::accent();
        case 2:  return theme::textDim();
        default: return theme::textDim().withAlpha (0.65f);
    }
}

juce::String formatFilterList (const std::vector<std::string>& items)
{
    juce::StringArray parts;
    for (const auto& s : items)
    {
        const auto trimmed = juce::String (s).trim();
        if (trimmed.isNotEmpty())
            parts.add (trimmed);
    }
    return parts.joinIntoString (", ");
}

std::vector<std::string> parseFilterList (const juce::String& text)
{
    std::vector<std::string> out;
    juce::StringArray tokens;
    tokens.addTokens (text, ",", "");
    for (const auto& tok : tokens)
    {
        const auto trimmed = tok.trim();
        if (trimmed.isNotEmpty())
            out.push_back (trimmed.toStdString());
    }
    return out;
}

/** Compact modal dialog for "New from Expression Maps…": lets the user choose
 *  a folder of `.expressionmap` / `.plist` files, an output root folder, and a
 *  library name to generate a fresh `batch_plan.yaml`. */
class CreateSprintFromMapsDialog final : public juce::Component
{
public:
    using ConfirmCallback = std::function<void (juce::File                   exprMapFolder,
                                                juce::File                   outputRoot,
                                                std::string                  libraryName,
                                                project::CreateSprintOptions options)>;

    explicit CreateSprintFromMapsDialog (ConfirmCallback onConfirmCb)
        : onConfirm (std::move (onConfirmCb))
    {
        introLabel.setColour (juce::Label::textColourId, theme::textDim());
        introLabel.setFont (juce::FontOptions (13.0f));
        introLabel.setJustificationType (juce::Justification::topLeft);
        introLabel.setText (
            "Scan a folder of Cubase (.expressionmap) or Logic (.plist) files "
            "and generate a new batch_plan.yaml ready for Capture Sprint.",
            juce::dontSendNotification);
        addAndMakeVisible (introLabel);

        auto styleHeader = [] (juce::Label& l, const juce::String& text)
        {
            l.setColour (juce::Label::textColourId, theme::text());
            l.setFont (juce::FontOptions (13.0f, juce::Font::bold));
            l.setText (text, juce::dontSendNotification);
        };
        styleHeader (mapsHeaderLabel,    "Expression maps folder");
        styleHeader (outputHeaderLabel,  "Output root folder");
        styleHeader (libraryHeaderLabel, "Library name");
        addAndMakeVisible (mapsHeaderLabel);
        addAndMakeVisible (outputHeaderLabel);
        addAndMakeVisible (libraryHeaderLabel);

        auto stylePath = [] (juce::Label& l)
        {
            l.setColour (juce::Label::backgroundColourId, theme::surface());
            l.setColour (juce::Label::outlineColourId,    theme::border());
            l.setColour (juce::Label::textColourId,       theme::textDim());
            l.setFont (juce::FontOptions (12.5f));
            l.setMinimumHorizontalScale (0.7f);
        };
        stylePath (mapsPathLabel);
        stylePath (outputPathLabel);
        addAndMakeVisible (mapsPathLabel);
        addAndMakeVisible (outputPathLabel);

        juce::Component::SafePointer<CreateSprintFromMapsDialog> safeSelf (this);
        browseMapsButton.setButtonText (app::utf8 (u8"Browse…"));
        browseMapsButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->browseMapsFolder();
        };
        addAndMakeVisible (browseMapsButton);

        browseOutputButton.setButtonText (app::utf8 (u8"Browse…"));
        browseOutputButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->browseOutputFolder();
        };
        addAndMakeVisible (browseOutputButton);

        libraryEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
        libraryEditor.setColour (juce::TextEditor::textColourId,       theme::text());
        libraryEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
        libraryEditor.setFont (juce::FontOptions (13.5f));
        libraryEditor.setTextToShowWhenEmpty ("e.g. Albion Colossus", theme::textDim());
        libraryEditor.onTextChange = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->updateValidation();
        };
        libraryEditor.onReturnKey = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->tryConfirm();
        };
        libraryEditor.onEscapeKey = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->closeModal (0);
        };
        addAndMakeVisible (libraryEditor);

        profileLabel.setColour (juce::Label::textColourId, theme::text());
        profileLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        profileLabel.setText ("Profile", juce::dontSendNotification);
        addAndMakeVisible (profileLabel);

        profileCombo.addItem ("Full", 1);
        profileCombo.addItem ("Survey (fast)", 2);
        profileCombo.setSelectedId (1, juce::dontSendNotification);
        addAndMakeVisible (profileCombo);

        cc1OffShortsToggle.setColour (juce::ToggleButton::textColourId, theme::text());
        cc1OffShortsToggle.setToggleState (true, juce::dontSendNotification);
        cc1OffShortsToggle.setTooltip (
            app::utf8 (u8"Prevents sweeping CC1 on Short articulations — required when CC1 selects short sub-articulations (e.g. CSS)"));
        addAndMakeVisible (cc1OffShortsToggle);

        previewLabel.setFont (juce::FontOptions (12.0f));
        previewLabel.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (previewLabel);

        cancelButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->closeModal (0);
        };
        createButton.onClick = [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->tryConfirm();
        };
        addAndMakeVisible (cancelButton);
        addAndMakeVisible (createButton);

        updateValidation();
        setSize (560, 386);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg());
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced (16);

        introLabel.setBounds (b.removeFromTop (36));
        b.removeFromTop (8);

        mapsHeaderLabel.setBounds (b.removeFromTop (18));
        b.removeFromTop (4);
        auto mapsRow = b.removeFromTop (28);
        browseMapsButton.setBounds (mapsRow.removeFromRight (92));
        mapsRow.removeFromRight (8);
        mapsPathLabel.setBounds (mapsRow);
        b.removeFromTop (10);

        outputHeaderLabel.setBounds (b.removeFromTop (18));
        b.removeFromTop (4);
        auto outRow = b.removeFromTop (28);
        browseOutputButton.setBounds (outRow.removeFromRight (92));
        outRow.removeFromRight (8);
        outputPathLabel.setBounds (outRow);
        b.removeFromTop (10);

        libraryHeaderLabel.setBounds (b.removeFromTop (18));
        b.removeFromTop (4);
        libraryEditor.setBounds (b.removeFromTop (28));
        b.removeFromTop (10);

        auto optionsRow = b.removeFromTop (28);
        profileLabel.setBounds (optionsRow.removeFromLeft (50));
        optionsRow.removeFromLeft (6);
        profileCombo.setBounds (optionsRow.removeFromLeft (140));
        optionsRow.removeFromLeft (14);
        cc1OffShortsToggle.setBounds (optionsRow);
        b.removeFromTop (10);

        auto buttons = b.removeFromBottom (32);
        cancelButton.setBounds (buttons.removeFromRight (90));
        buttons.removeFromRight (8);
        createButton.setBounds (buttons.removeFromRight (110));
        b.removeFromBottom (8);

        previewLabel.setBounds (b);
    }

private:
    void browseMapsFolder()
    {
        const auto startDir = mapsDir.isDirectory()
                                  ? mapsDir
                                  : juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        folderChooser = std::make_unique<juce::FileChooser> (
            app::utf8 (u8"Choose folder containing .expressionmap / .plist files…"),
            startDir,
            "*");
        juce::Component::SafePointer<CreateSprintFromMapsDialog> safeSelf (this);
        folderChooser->launchAsync (
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safeSelf] (const juce::FileChooser& fc)
            {
                if (safeSelf == nullptr)
                    return;
                const auto chosen = fc.getResult();
                if (chosen.isDirectory())
                {
                    safeSelf->mapsDir = chosen;
                    if (safeSelf->libraryEditor.getText().trim().isEmpty())
                        safeSelf->libraryEditor.setText (chosen.getFileName(), juce::dontSendNotification);
                    safeSelf->updateValidation();
                }
            });
    }

    void browseOutputFolder()
    {
        const auto startDir = outputDir.isDirectory()
                                  ? outputDir
                                  : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
        folderChooser = std::make_unique<juce::FileChooser> (
            app::utf8 (u8"Choose output root folder for batch_plan.yaml and projects…"),
            startDir,
            "*");
        juce::Component::SafePointer<CreateSprintFromMapsDialog> safeSelf (this);
        folderChooser->launchAsync (
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safeSelf] (const juce::FileChooser& fc)
            {
                if (safeSelf == nullptr)
                    return;
                const auto chosen = fc.getResult();
                if (chosen.getFullPathName().isNotEmpty())
                {
                    safeSelf->outputDir = chosen;
                    safeSelf->updateValidation();
                }
            });
    }

    void updateValidation()
    {
        mapsPathLabel.setText (
            mapsDir.getFullPathName().isNotEmpty() ? mapsDir.getFullPathName() : "No folder selected",
            juce::dontSendNotification);
        outputPathLabel.setText (
            outputDir.getFullPathName().isNotEmpty() ? outputDir.getFullPathName() : "No folder selected",
            juce::dontSendNotification);

        bool valid = false;
        juce::String msg;
        if (! mapsDir.isDirectory())
        {
            msg = "Choose a folder containing .expressionmap or .plist files.";
        }
        else
        {
            const auto maps = project::CaptureSprintSession::findExpressionMapFiles (mapsDir);
            if (maps.empty())
            {
                msg = "No .expressionmap or .plist files found in the chosen folder.";
            }
            else if (outputDir.getFullPathName().isEmpty())
            {
                msg = juce::String (static_cast<int> (maps.size()))
                      + " expression map(s) found. Choose an output root folder.";
            }
            else if (libraryEditor.getText().trim().isEmpty())
            {
                msg = "Enter a library name.";
            }
            else
            {
                valid = true;
                msg = "Found " + juce::String (static_cast<int> (maps.size()))
                      + " map(s). Will create "
                      + outputDir.getChildFile ("batch_plan.yaml").getFullPathName();
            }
        }

        previewLabel.setColour (juce::Label::textColourId,
                                valid ? theme::textDim() : juce::Colour (kErrorColour));
        previewLabel.setText (msg, juce::dontSendNotification);
        createButton.setEnabled (valid);
    }

    void tryConfirm()
    {
        if (! createButton.isEnabled())
            return;

        auto cb = std::move (onConfirm);
        const auto mDir = mapsDir;
        const auto oDir = outputDir;
        const auto lib  = libraryEditor.getText().trim().toStdString();
        project::CreateSprintOptions opts;
        opts.samplingProfile = (profileCombo.getSelectedId() == 2)
                                   ? schemas::SamplingProfile::Survey
                                   : schemas::SamplingProfile::Full;
        opts.cc1OffForShorts = cc1OffShortsToggle.getToggleState();
        closeModal (1);
        if (cb)
            cb (mDir, oDir, lib, opts);
    }

    void closeModal (int result)
    {
        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState (result);
    }

    juce::File      mapsDir;
    juce::File      outputDir;
    ConfirmCallback onConfirm;

    juce::Label      introLabel;
    juce::Label      mapsHeaderLabel;
    juce::Label      mapsPathLabel;
    juce::TextButton browseMapsButton;
    juce::Label      outputHeaderLabel;
    juce::Label      outputPathLabel;
    juce::TextButton browseOutputButton;
    juce::Label        libraryHeaderLabel;
    juce::TextEditor   libraryEditor;
    juce::Label        profileLabel;
    juce::ComboBox     profileCombo;
    juce::ToggleButton cc1OffShortsToggle { "Disable CC1 sweep on Shorts" };
    juce::Label        previewLabel;
    juce::TextButton createButton { "Create Plan" };
    juce::TextButton cancelButton { "Cancel" };
    std::unique_ptr<juce::FileChooser> folderChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CreateSprintFromMapsDialog)
};

}  // namespace

// ── CaptureSprintDialog ──────────────────────────────────────────────────────

CaptureSprintDialog::CaptureSprintDialog (hosting::HostedPluginManager& m,
                                          RunBatchQueueCallback         onRunBatchQueueCb)
    : manager (m),
      onRunBatchQueue (std::move (onRunBatchQueueCb))
{
    setWantsKeyboardFocus (true);

    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);

    // ── Top plan bar ─────────────────────────────────────────────────────────
    loadPlanButton.setButtonText (app::utf8 (u8"Load batch_plan.yaml…"));
    loadPlanButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->browseLoadPlan();
    };
    addAndMakeVisible (loadPlanButton);

    createFromMapsButton.setButtonText (app::utf8 (u8"New from Expression Maps…"));
    createFromMapsButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->launchCreateFromMapsDialog();
    };
    addAndMakeVisible (createFromMapsButton);

    planPathLabel.setColour (juce::Label::backgroundColourId, theme::surface());
    planPathLabel.setColour (juce::Label::outlineColourId,    theme::border());
    planPathLabel.setColour (juce::Label::textColourId,       theme::textDim());
    planPathLabel.setFont (juce::FontOptions (12.5f));
    planPathLabel.setMinimumHorizontalScale (0.7f);
    planPathLabel.setText ("No batch plan loaded", juce::dontSendNotification);
    addAndMakeVisible (planPathLabel);

    showAllToggle.setColour (juce::ToggleButton::textColourId, theme::text());
    showAllToggle.setToggleState (false, juce::dontSendNotification);
    showAllToggle.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleShowAllToggled();
    };
    addAndMakeVisible (showAllToggle);

    // ── Plugin hosting bar ───────────────────────────────────────────────────
    pluginLabel.setColour (juce::Label::textColourId, theme::text());
    pluginLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    pluginLabel.setText ("Plugin", juce::dontSendNotification);
    addAndMakeVisible (pluginLabel);

    pluginCombo.setTextWhenNothingSelected (app::utf8 (u8"Select a scanned VST3 / AU plugin…"));
    addAndMakeVisible (pluginCombo);

    loadPluginButton.setTooltip ("Load the selected plugin and open its editor window");
    loadPluginButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->loadSelectedPluginAndOpenWindow();
    };
    addAndMakeVisible (loadPluginButton);

    showWindowButton.setTooltip ("Show or bring the hosted plugin editor window to front");
    showWindowButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->openOrFocusEditorWindow();
    };
    addAndMakeVisible (showWindowButton);

    unloadPluginButton.setTooltip ("Close the plugin window and unload the hosted plugin");
    unloadPluginButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->unloadHostedPlugin();
    };
    addAndMakeVisible (unloadPluginButton);

    // ── Progress row ─────────────────────────────────────────────────────────
    progressBar.setColour (juce::ProgressBar::backgroundColourId, theme::surface());
    progressBar.setColour (juce::ProgressBar::foregroundColourId, theme::accent());
    addAndMakeVisible (progressBar);

    progressLabel.setColour (juce::Label::textColourId, theme::textDim());
    progressLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    progressLabel.setJustificationType (juce::Justification::centredRight);
    progressLabel.setText ("Captured 0 / 0", juce::dontSendNotification);
    addAndMakeVisible (progressLabel);

    // ── Left checklist ───────────────────────────────────────────────────────
    instrumentList.setColour (juce::ListBox::backgroundColourId, theme::surface());
    instrumentList.setColour (juce::ListBox::outlineColourId,    theme::border());
    instrumentList.setOutlineThickness (1);
    instrumentList.setRowHeight (30);
    addAndMakeVisible (instrumentList);

    // ── Right active-instrument detail panel ─────────────────────────────────
    stepCounterLabel.setColour (juce::Label::textColourId, theme::accent());
    stepCounterLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    addAndMakeVisible (stepCounterLabel);

    instrumentTitleLabel.setColour (juce::Label::textColourId, theme::text());
    instrumentTitleLabel.setFont (juce::FontOptions (21.0f, juce::Font::bold));
    instrumentTitleLabel.setMinimumHorizontalScale (0.65f);
    addAndMakeVisible (instrumentTitleLabel);

    libraryDetailLabel.setColour (juce::Label::textColourId, theme::textDim());
    libraryDetailLabel.setFont (juce::FontOptions (13.0f));
    libraryDetailLabel.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (libraryDetailLabel);

    projectDirLabel.setColour (juce::Label::textColourId, theme::textDim());
    projectDirLabel.setFont (juce::FontOptions (12.0f));
    projectDirLabel.setMinimumHorizontalScale (0.65f);
    addAndMakeVisible (projectDirLabel);

    // Per-instrument measurement settings row
    priorityLabel.setColour (juce::Label::textColourId, theme::text());
    priorityLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    priorityLabel.setText ("Priority", juce::dontSendNotification);
    addAndMakeVisible (priorityLabel);

    priorityCombo.addItem ("P1 (Highest)",   1);
    priorityCombo.addItem ("P2 (Core)",      2);
    priorityCombo.addItem ("P3 (Secondary)", 3);
    priorityCombo.addItem ("P4 (Backlog)",   4);
    priorityCombo.setSelectedId (2, juce::dontSendNotification);
    priorityCombo.setTooltip ("Batch scheduling priority for this instrument (P1 = highest, P4 = backlog)");
    priorityCombo.onChange = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->handlePriorityChanged();
    };
    addAndMakeVisible (priorityCombo);

    profileLabel.setColour (juce::Label::textColourId, theme::text());
    profileLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    profileLabel.setText ("Profile", juce::dontSendNotification);
    addAndMakeVisible (profileLabel);

    profileCombo.addItem ("Full",          1);
    profileCombo.addItem ("Survey (fast)", 2);
    profileCombo.setSelectedId (1, juce::dontSendNotification);
    profileCombo.setTooltip ("Sampling grid density: Full = complete grid, Survey (fast) = downsampled quick pass");
    profileCombo.onChange = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->handleSamplingProfileChanged();
    };
    addAndMakeVisible (profileCombo);

    cc1OffShortsToggle.setColour (juce::ToggleButton::textColourId, theme::text());
    cc1OffShortsToggle.setToggleState (true, juce::dontSendNotification);
    cc1OffShortsToggle.setTooltip (
        app::utf8 (u8"Prevents sweeping CC1 on Short articulations — required when CC1 selects short sub-articulations (e.g. CSS)"));
    cc1OffShortsToggle.onClick = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->handleCc1OffForShortsToggled();
    };
    addAndMakeVisible (cc1OffShortsToggle);

    setupNotesHeaderLabel.setColour (juce::Label::textColourId, theme::text());
    setupNotesHeaderLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    setupNotesHeaderLabel.setText ("Setup Notes", juce::dontSendNotification);
    addAndMakeVisible (setupNotesHeaderLabel);

    setupNotesEditor.setMultiLine (true, true);
    setupNotesEditor.setReturnKeyStartsNewLine (true);
    setupNotesEditor.setScrollbarsShown (true);
    setupNotesEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
    setupNotesEditor.setColour (juce::TextEditor::textColourId,       theme::text());
    setupNotesEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
    setupNotesEditor.setFont (juce::FontOptions (13.5f));
    setupNotesEditor.setTextToShowWhenEmpty (
        app::utf8 (u8"Optional setup notes (e.g. Disable reverb, Close mic) — saved with the plan on capture."),
        theme::textDim());
    setupNotesEditor.onTextChange = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingNotesEditor)
            safeSelf->session.setCurrentSetupNotes (safeSelf->setupNotesEditor.getText().toStdString());
    };
    setupNotesEditor.addKeyListener (this);
    addAndMakeVisible (setupNotesEditor);

    // Per-instrument articulation include / exclude filter row
    includeFilterLabel.setColour (juce::Label::textColourId, theme::text());
    includeFilterLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    includeFilterLabel.setText ("Include:", juce::dontSendNotification);
    addAndMakeVisible (includeFilterLabel);

    includeFilterEditor.setMultiLine (false);
    includeFilterEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
    includeFilterEditor.setColour (juce::TextEditor::textColourId,       theme::text());
    includeFilterEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
    includeFilterEditor.setFont (juce::FontOptions (12.5f));
    includeFilterEditor.setTextToShowWhenEmpty (
        "All articulations (comma-separated, e.g. legato, spiccato)",
        theme::textDim());
    includeFilterEditor.setTooltip ("Optional comma-separated substring/glob patterns to include when importing articulations");
    includeFilterEditor.onFocusLost = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->commitArticulationFilters();
    };
    includeFilterEditor.onReturnKey = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->commitArticulationFilters();
    };
    includeFilterEditor.addKeyListener (this);
    addAndMakeVisible (includeFilterEditor);

    excludeFilterLabel.setColour (juce::Label::textColourId, theme::text());
    excludeFilterLabel.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    excludeFilterLabel.setText ("Exclude:", juce::dontSendNotification);
    addAndMakeVisible (excludeFilterLabel);

    excludeFilterEditor.setMultiLine (false);
    excludeFilterEditor.setColour (juce::TextEditor::backgroundColourId, theme::surface());
    excludeFilterEditor.setColour (juce::TextEditor::textColourId,       theme::text());
    excludeFilterEditor.setColour (juce::TextEditor::outlineColourId,    theme::border());
    excludeFilterEditor.setFont (juce::FontOptions (12.5f));
    excludeFilterEditor.setTextToShowWhenEmpty ("e.g. fx, tremolo", theme::textDim());
    excludeFilterEditor.setTooltip ("Optional comma-separated substring/glob patterns to exclude when importing articulations");
    excludeFilterEditor.onFocusLost = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->commitArticulationFilters();
    };
    excludeFilterEditor.onReturnKey = [safeSelf]
    {
        if (safeSelf != nullptr && ! safeSelf->syncingInstrumentControls)
            safeSelf->commitArticulationFilters();
    };
    excludeFilterEditor.addKeyListener (this);
    addAndMakeVisible (excludeFilterEditor);

    previousButton.setTooltip ("Go back to the previous instrument in the list");
    previousButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handlePreviousClicked();
    };
    addAndMakeVisible (previousButton);

    skipButton.setTooltip ("Advance to the next instrument without changing its status (keeps needs_prep)");
    skipButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleSkipClicked();
    };
    addAndMakeVisible (skipButton);

    markSkippedButton.setTooltip ("Mark this instrument as skipped in batch_plan.yaml and advance");
    markSkippedButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleMarkSkippedClicked();
    };
    addAndMakeVisible (markSkippedButton);

    resetPendingButton.setTooltip (
        "Reset a Done, Failed, or Skipped instrument back to Pending so it will be re-measured");
    resetPendingButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleResetPendingClicked();
    };
    addAndMakeVisible (resetPendingButton);

#if JUCE_MAC
    captureNextButton.setButtonText (app::utf8 (u8"Capture & Next (⌘S)"));
#else
    captureNextButton.setButtonText ("Capture & Next (Ctrl+S)");
#endif
    captureNextButton.setColour (juce::TextButton::buttonColourId, theme::accent().darker (0.25f));
    captureNextButton.setColour (juce::TextButton::textColourOffId, theme::text());
    captureNextButton.setTooltip ("Capture current plugin state, save project & batch_plan.yaml, and advance");
    captureNextButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleCaptureAndNext();
    };
    addAndMakeVisible (captureNextButton);

    feedbackLabel.setColour (juce::Label::textColourId, theme::textDim());
    feedbackLabel.setFont (juce::FontOptions (12.5f));
    feedbackLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (feedbackLabel);

    // ── Footer actions ───────────────────────────────────────────────────────
    copyCliButton.setTooltip ("Copy the vstdelayest-cli run-batch command to the clipboard");
    copyCliButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleCopyCliCommand();
    };
    addAndMakeVisible (copyCliButton);

    runBatchQueueButton.setButtonText (app::utf8 (u8"Run Ready in Batch Queue…"));
    runBatchQueueButton.setTooltip ("Open Batch Measure & Analyze pre-loaded with all ready projects");
    runBatchQueueButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->handleRunReadyInBatchQueue();
    };
    addAndMakeVisible (runBatchQueueButton);

    closeButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr)
            safeSelf->closeModal();
    };
    addAndMakeVisible (closeButton);

    populatePluginList();
    syncUIFromSession();
    setSize (900, 640);
}

CaptureSprintDialog::~CaptureSprintDialog()
{
    includeFilterEditor.removeKeyListener (this);
    excludeFilterEditor.removeKeyListener (this);
    setupNotesEditor.removeKeyListener (this);
    unloadHostedPlugin (/*updateUi=*/false);
}

bool CaptureSprintDialog::loadPlanFile (const juce::File& planFile)
{
    std::string err;
    if (! session.loadPlan (planFile, err))
    {
        setFeedback ("Failed to load plan: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return false;
    }

    setFeedback ("Loaded " + planFile.getFileName() + " ("
                 + juce::String (session.needsPrepCount()) + " needing prep).");
    syncUIFromSession();
    return true;
}

void CaptureSprintDialog::setTestStateProvider (juce::PluginDescription desc,
                                                StateProvider           provider)
{
    loadedDesc        = std::move (desc);
    testStateProvider = std::move (provider);
    syncUIFromSession();
}

void CaptureSprintDialog::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void CaptureSprintDialog::resized()
{
    auto b = getLocalBounds().reduced (16);

    // Row 1: Plan source & filter
    auto planRow = b.removeFromTop (28);
    loadPlanButton      .setBounds (planRow.removeFromLeft (158));
    planRow.removeFromLeft (8);
    createFromMapsButton.setBounds (planRow.removeFromLeft (192));
    planRow.removeFromLeft (8);
    showAllToggle       .setBounds (planRow.removeFromRight (160));
    planRow.removeFromRight (8);
    planPathLabel       .setBounds (planRow);
    b.removeFromTop (10);

    // Row 2: One-window plugin selector & controls
    auto pluginRow = b.removeFromTop (28);
    pluginLabel       .setBounds (pluginRow.removeFromLeft (52));
    unloadPluginButton.setBounds (pluginRow.removeFromRight (68));
    pluginRow.removeFromRight (6);
    showWindowButton  .setBounds (pluginRow.removeFromRight (112));
    pluginRow.removeFromRight (6);
    loadPluginButton  .setBounds (pluginRow.removeFromRight (156));
    pluginRow.removeFromRight (8);
    pluginCombo       .setBounds (pluginRow);
    b.removeFromTop (10);

    // Row 3: Progress bar + counter
    auto progRow = b.removeFromTop (20);
    progressLabel.setBounds (progRow.removeFromRight (128));
    progRow.removeFromRight (10);
    progressBar  .setBounds (progRow);
    b.removeFromTop (12);

    // Footer row
    auto footerRow = b.removeFromBottom (34);
    copyCliButton      .setBounds (footerRow.removeFromLeft (148));
    footerRow.removeFromLeft (8);
    runBatchQueueButton.setBounds (footerRow.removeFromLeft (206));
    closeButton        .setBounds (footerRow.removeFromRight (92));
    b.removeFromBottom (12);

    // Main split: left checklist + right detail panel
    const int listW = juce::jlimit (220, 300, b.getWidth() / 3);
    instrumentList.setBounds (b.removeFromLeft (listW));
    b.removeFromLeft (16);

    auto right = b;
    stepCounterLabel    .setBounds (right.removeFromTop (20));
    right.removeFromTop (4);
    instrumentTitleLabel.setBounds (right.removeFromTop (30));
    right.removeFromTop (4);
    libraryDetailLabel  .setBounds (right.removeFromTop (20));
    right.removeFromTop (2);
    projectDirLabel     .setBounds (right.removeFromTop (18));
    right.removeFromTop (10);

    // Settings row: Priority, Profile, Disable CC1 on Shorts
    auto settingsRow = right.removeFromTop (26);
    priorityLabel.setBounds (settingsRow.removeFromLeft (48));
    settingsRow.removeFromLeft (4);
    priorityCombo.setBounds (settingsRow.removeFromLeft (116));
    settingsRow.removeFromLeft (10);
    profileLabel.setBounds (settingsRow.removeFromLeft (42));
    settingsRow.removeFromLeft (4);
    profileCombo.setBounds (settingsRow.removeFromLeft (112));
    settingsRow.removeFromLeft (10);
    cc1OffShortsToggle.setBounds (settingsRow);
    right.removeFromTop (8);

    // Filter row: Include + Exclude
    auto filterRow = right.removeFromTop (26);
    const int labelW  = 54;
    const int gapW    = 10;
    const int editTot = juce::jmax (80, filterRow.getWidth() - (labelW * 2) - 8 - gapW);
    const int incW    = (editTot * 56) / 100;
    includeFilterLabel .setBounds (filterRow.removeFromLeft (labelW));
    filterRow.removeFromLeft (4);
    includeFilterEditor.setBounds (filterRow.removeFromLeft (incW));
    filterRow.removeFromLeft (gapW);
    excludeFilterLabel .setBounds (filterRow.removeFromLeft (labelW));
    filterRow.removeFromLeft (4);
    excludeFilterEditor.setBounds (filterRow);
    right.removeFromTop (10);

    // Bottom of right panel: feedback + action buttons
    feedbackLabel.setBounds (right.removeFromBottom (22));
    right.removeFromBottom (8);

    auto actionRow = right.removeFromBottom (36);
    const int captureW = juce::jmin (196, actionRow.getWidth() / 3 + 24);
    captureNextButton .setBounds (actionRow.removeFromRight (captureW));
    actionRow.removeFromRight (8);
    previousButton    .setBounds (actionRow.removeFromLeft (74));
    actionRow.removeFromLeft (6);
    skipButton        .setBounds (actionRow.removeFromLeft (56));
    actionRow.removeFromLeft (6);
    markSkippedButton .setBounds (actionRow.removeFromLeft (98));
    actionRow.removeFromLeft (6);
    resetPendingButton.setBounds (actionRow.removeFromLeft (82));
    right.removeFromBottom (10);

    setupNotesHeaderLabel.setBounds (right.removeFromTop (20));
    right.removeFromTop (4);
    setupNotesEditor     .setBounds (right);
}

bool CaptureSprintDialog::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress ('s', juce::ModifierKeys::commandModifier, 0))
    {
        if (captureNextButton.isEnabled())
            handleCaptureAndNext();
        return true;
    }
    return false;
}

bool CaptureSprintDialog::keyPressed (const juce::KeyPress& key,
                                      juce::Component* /*originatingComponent*/)
{
    return keyPressed (key);
}

// ── ListBoxModel ─────────────────────────────────────────────────────────────

int CaptureSprintDialog::getNumRows()
{
    return static_cast<int> (session.visibleIndices().size());
}

void CaptureSprintDialog::paintListBoxItem (int rowNumber, juce::Graphics& g,
                                            int width, int height, bool rowIsSelected)
{
    const auto& vis = session.visibleIndices();
    if (rowNumber < 0 || static_cast<std::size_t> (rowNumber) >= vis.size())
        return;

    const auto& inst = session.getPlan().instruments[vis[static_cast<std::size_t> (rowNumber)]];

    g.fillAll (rowIsSelected ? theme::surfaceHi() : theme::surface());
    g.setColour (theme::border());
    g.fillRect (0, height - 1, width, 1);

    // Status icon
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.setColour (statusColour (inst.status));
    g.drawText (statusIcon (inst.status), 8, 0, 18, height, juce::Justification::centred, false);

    // Subtle priority badge (P1..P4) on the right
    const int clampedPriority = std::clamp (inst.priority, 1, 4);
    const int badgeW = 26;
    const int badgeH = 18;
    const auto badgeRect = juce::Rectangle<int> (width - badgeW - 6,
                                                 (height - badgeH) / 2,
                                                 badgeW,
                                                 badgeH);
    g.setColour (theme::border().withAlpha (0.45f));
    g.fillRoundedRectangle (badgeRect.toFloat(), 4.0f);
    g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
    g.setColour (priorityBadgeColour (clampedPriority));
    g.drawText ("P" + juce::String (clampedPriority),
                badgeRect,
                juce::Justification::centred,
                false);

    // Instrument Name (Library)
    juce::String label (inst.instrument.empty() ? inst.id : inst.instrument);
    if (! inst.library.empty())
        label += " (" + juce::String (inst.library) + ")";

    g.setFont (juce::FontOptions (12.5f, rowIsSelected ? juce::Font::bold : juce::Font::plain));
    g.setColour (inst.status == schemas::BatchItemStatus::Skipped ? theme::textDim() : theme::text());
    g.drawText (label, 30, 0, width - badgeW - 42, height, juce::Justification::centredLeft, true);
}

void CaptureSprintDialog::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    commitArticulationFilters();
    if (session.selectIndex (row))
        syncUIFromSession();
}

void CaptureSprintDialog::selectedRowsChanged (int lastRowSelected)
{
    if (syncingListSelection)
        return;
    commitArticulationFilters();
    if (session.selectIndex (lastRowSelected))
        syncUIFromSession();
}

// ── Plugin hosting ───────────────────────────────────────────────────────────

void CaptureSprintDialog::populatePluginList()
{
    hosting::PluginScanner::loadCacheFromDiskInto (manager.getKnownPluginList());

    knownPlugins.clear();
    const auto& types = manager.getKnownPluginList().getTypes();
    for (const auto& desc : types)
        knownPlugins.push_back (desc);

    std::sort (knownPlugins.begin(), knownPlugins.end(),
               [] (const juce::PluginDescription& a, const juce::PluginDescription& b)
               {
                   const auto an = a.name.toLowerCase();
                   const auto bn = b.name.toLowerCase();
                   if (an != bn)
                       return an < bn;
                   return a.pluginFormatName.toLowerCase() < b.pluginFormatName.toLowerCase();
               });

    pluginCombo.clear (juce::dontSendNotification);
    int itemId = 1;
    for (const auto& desc : knownPlugins)
    {
        pluginCombo.addItem (desc.name + "  [" + desc.pluginFormatName + "]", itemId++);
    }
    if (pluginCombo.getNumItems() > 0)
        pluginCombo.setSelectedId (1, juce::dontSendNotification);
}

void CaptureSprintDialog::loadSelectedPluginAndOpenWindow()
{
    const int idx = pluginCombo.getSelectedItemIndex();
    if (idx < 0 || static_cast<std::size_t> (idx) >= knownPlugins.size())
    {
        setFeedback ("Select a plugin from the dropdown first.", /*isError=*/true);
        return;
    }

    const auto desc = knownPlugins[static_cast<std::size_t> (idx)];
    unloadHostedPlugin();

    const auto id = manager.loadPlugin (desc);
    if (id == 0)
    {
        setFeedback ("Failed to load plugin: " + desc.name, /*isError=*/true);
        syncUIFromSession();
        return;
    }

    loadedPluginId = id;
    loadedDesc     = desc;
    openOrFocusEditorWindow();
    setFeedback ("Loaded " + desc.name + app::utf8 (u8" — keep this window open and capture patches as you go."));
    syncUIFromSession();
}

void CaptureSprintDialog::openOrFocusEditorWindow()
{
    if (loadedPluginId == 0)
        return;

    if (editorWindow != nullptr && editorWindow->isVisible())
    {
        editorWindow->toFront (true);
        return;
    }

    auto* instance = manager.getPluginInstance (loadedPluginId);
    const auto* data = manager.getPluginData (loadedPluginId);
    if (instance == nullptr || data == nullptr || data->hasCrashed)
    {
        setFeedback ("Hosted plugin instance is unavailable.", /*isError=*/true);
        return;
    }

    closeEditorWindow();

    auto window = std::make_unique<PluginEditorWindow> (
        app::utf8 (u8"Capture Sprint — ") + data->description.name, *instance);
    auto* rawWindow = window.get();
    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);
    window->onCloseRequested = [safeSelf, rawWindow]
    {
        if (safeSelf != nullptr && safeSelf->editorWindow.get() == rawWindow)
            safeSelf->closeEditorWindow();
    };
    editorWindow = std::move (window);
}

void CaptureSprintDialog::closeEditorWindow()
{
    editorWindow.reset();
}

void CaptureSprintDialog::unloadHostedPlugin (bool updateUi)
{
    closeEditorWindow();
    if (loadedPluginId != 0)
    {
        manager.unloadPlugin (loadedPluginId);
        loadedPluginId = 0;
    }
    if (! testStateProvider)
        loadedDesc.reset();
    if (updateUi)
        syncUIFromSession();
}

// ── Actions ──────────────────────────────────────────────────────────────────

void CaptureSprintDialog::browseLoadPlan()
{
    const auto startDir = session.isLoaded()
                              ? session.getPlanFile().getParentDirectory()
                              : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    // Use "*" instead of "*.yaml;*.yml": on macOS, NSOpenPanel's UTType
    // filtering greys out .yaml files when an installed editor registers a
    // non-dynamic UTI for .yaml.  loadPlanFile() validates the chosen file.
    fileChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Choose a batch_plan.yaml file…"),
        startDir,
        "*");

    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeSelf] (const juce::FileChooser& fc)
        {
            if (safeSelf == nullptr)
                return;
            const auto chosen = fc.getResult();
            if (chosen.existsAsFile())
                safeSelf->loadPlanFile (chosen);
        });
}

void CaptureSprintDialog::launchCreateFromMapsDialog()
{
    juce::Component::SafePointer<CaptureSprintDialog> safeSelf (this);
    auto* content = new CreateSprintFromMapsDialog (
        [safeSelf] (juce::File                   mapsDir,
                    juce::File                   outputRoot,
                    std::string                  libraryName,
                    project::CreateSprintOptions sprintOpts)
        {
            juce::MessageManager::callAsync ([safeSelf, mapsDir, outputRoot, libraryName, sprintOpts]
            {
                if (safeSelf == nullptr)
                    return;
                const auto planOut = outputRoot.getChildFile ("batch_plan.yaml");
                std::string err;
                if (! safeSelf->session.createFromExpressionMapsFolder (
                        mapsDir, outputRoot, libraryName, planOut, err, sprintOpts))
                {
                    safeSelf->setFeedback ("Could not create plan: " + juce::String (err),
                                           /*isError=*/true);
                    return;
                }
                safeSelf->setFeedback ("Created " + planOut.getFullPathName() + " ("
                                       + juce::String (safeSelf->session.totalCount())
                                       + " instruments).");
                safeSelf->syncUIFromSession();
            });
        });

    juce::DialogWindow::LaunchOptions opts;
    opts.dialogTitle                  = "New Capture Sprint from Expression Maps";
    opts.content.setOwned (content);
    opts.componentToCentreAround       = this;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar             = true;
    opts.resizable                     = false;
    opts.dialogBackgroundColour        = theme::bg();
    opts.launchAsync();
}

void CaptureSprintDialog::handleShowAllToggled()
{
    commitArticulationFilters();
    session.setShowAll (showAllToggle.getToggleState());
    syncUIFromSession();
}

void CaptureSprintDialog::handlePriorityChanged()
{
    const int selectedId = priorityCombo.getSelectedId();
    if (selectedId < 1 || selectedId > 4)
        return;

    std::string err;
    if (! session.setCurrentPriority (selectedId, err))
    {
        setFeedback ("Failed to update priority: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return;
    }
    instrumentList.repaint();
}

void CaptureSprintDialog::handleSamplingProfileChanged()
{
    const auto* before = session.currentInstrument();
    const bool wasDone = (before != nullptr && before->status == schemas::BatchItemStatus::Done);
    const auto profile = (profileCombo.getSelectedId() == 2)
                             ? schemas::SamplingProfile::Survey
                             : schemas::SamplingProfile::Full;
    std::string err;
    if (! session.setCurrentSamplingProfile (profile, err))
    {
        setFeedback ("Failed to update sampling profile: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return;
    }

    if (wasDone)
    {
        setFeedback (juce::String ("Switched to ")
                     + (profile == schemas::SamplingProfile::Full ? "Full" : "Survey")
                     + app::utf8 (u8" — reset status to Pending so only this instrument re-runs."));
    }
    syncUIFromSession();
}

void CaptureSprintDialog::handleCc1OffForShortsToggled()
{
    const auto* before = session.currentInstrument();
    const bool wasDone = (before != nullptr && before->status == schemas::BatchItemStatus::Done);
    std::string err;
    if (! session.setCurrentCc1OffForShorts (cc1OffShortsToggle.getToggleState(), err))
    {
        setFeedback ("Failed to update CC1 Shorts setting: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return;
    }
    if (wasDone)
        setFeedback (app::utf8 (u8"Updated CC1 on Shorts — reset status to Pending for re-measurement."));
    syncUIFromSession();
}

void CaptureSprintDialog::commitArticulationFilters()
{
    const auto* before = session.currentInstrument();
    if (before == nullptr)
        return;
    const bool wasDone = (before->status == schemas::BatchItemStatus::Done);

    std::string err;
    if (! session.setCurrentArticulationFilters (
            parseFilterList (includeFilterEditor.getText()),
            parseFilterList (excludeFilterEditor.getText()),
            err))
    {
        setFeedback ("Failed to update articulation filters: " + juce::String (err), /*isError=*/true);
        syncUIFromSession();
        return;
    }

    const auto* after = session.currentInstrument();
    if (wasDone && after != nullptr && after->status == schemas::BatchItemStatus::Pending)
    {
        setFeedback (app::utf8 (u8"Updated articulation filters — reset status to Pending for re-measurement."));
        syncUIFromSession();
    }
}

void CaptureSprintDialog::handleResetPendingClicked()
{
    commitArticulationFilters();
    const auto* inst = session.currentInstrument();
    const juce::String name = inst != nullptr ? juce::String (inst->instrument) : juce::String();
    std::string err;
    if (! session.resetCurrentToPending (err))
    {
        setFeedback ("Could not re-queue: " + juce::String (err), /*isError=*/true);
        return;
    }
    setFeedback ("Reset '" + name + "' to Pending in batch_plan.yaml.");
    syncUIFromSession();
}

void CaptureSprintDialog::handlePreviousClicked()
{
    commitArticulationFilters();
    if (session.previous())
        syncUIFromSession();
}

void CaptureSprintDialog::handleSkipClicked()
{
    commitArticulationFilters();
    if (session.skipCurrent())
    {
        setFeedback ("Skipped to next instrument (previous item kept as needs_prep).");
        syncUIFromSession();
    }
}

void CaptureSprintDialog::handleMarkSkippedClicked()
{
    commitArticulationFilters();
    const auto* inst = session.currentInstrument();
    const juce::String name = inst != nullptr ? juce::String (inst->instrument) : juce::String();
    std::string err;
    if (! session.markSkipped (err))
    {
        setFeedback ("Failed to mark skipped: " + juce::String (err), /*isError=*/true);
        return;
    }
    setFeedback ("Marked '" + name + "' as skipped and saved batch_plan.yaml.");
    syncUIFromSession();
}

void CaptureSprintDialog::handleCaptureAndNext()
{
    const auto* inst = session.currentInstrument();
    if (inst == nullptr)
        return;

    if (! loadedDesc.has_value() || (loadedPluginId == 0 && ! testStateProvider))
    {
        setFeedback ("Load a plugin first before capturing.", /*isError=*/true);
        return;
    }

    const juce::String capturedName = inst->instrument.empty()
                                          ? juce::String (inst->id)
                                          : juce::String (inst->instrument);

    // Ensure any edited setup notes & articulation filters are synced into the session before saving.
    session.setCurrentSetupNotes (setupNotesEditor.getText().toStdString());
    commitArticulationFilters();

    const juce::MemoryBlock state = testStateProvider
                                        ? testStateProvider()
                                        : manager.captureState (loadedPluginId);
    if (state.getSize() == 0)
    {
        setFeedback (app::utf8 (u8"Plugin returned an empty state blob — nothing captured."), /*isError=*/true);
        return;
    }

    std::string err;
    if (! session.captureCurrent (*loadedDesc,
                                  state,
                                  static_cast<int> (manager.getCurrentSampleRate()),
                                  manager.getCurrentBlockSize(),
                                  err))
    {
        setFeedback ("Capture failed: " + juce::String (err), /*isError=*/true);
        return;
    }

    setFeedback ("Captured '" + capturedName + "' (" + juce::String (state.getSize())
                 + app::utf8 (u8" B) — saved project & batch_plan.yaml."));
    syncUIFromSession();
}

void CaptureSprintDialog::handleCopyCliCommand()
{
    const auto cmd = session.cliCommand();
    juce::SystemClipboard::copyTextToClipboard (juce::String (cmd));
    setFeedback ("Copied to clipboard: " + juce::String (cmd));
}

void CaptureSprintDialog::handleRunReadyInBatchQueue()
{
    session.ensureReadyProjectsHaveArticulations();
    const auto ready = session.readyProjectDirs();
    if (ready.empty())
    {
        setFeedback ("No captured/ready projects found yet.", /*isError=*/true);
        return;
    }

    auto cb = onRunBatchQueue;
    closeModal();
    if (cb)
        cb (ready);
}

void CaptureSprintDialog::closeModal()
{
    unloadHostedPlugin (/*updateUi=*/false);
    if (onRequestClose)
    {
        auto cb = std::move (onRequestClose);
        cb();
        return;
    }
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState (0);
}

void CaptureSprintDialog::syncUIFromSession()
{
    const bool hasPlan   = session.isLoaded();
    const int  total     = session.totalCount();
    const int  captured  = session.capturedCount();
    const auto& vis      = session.visibleIndices();
    const int  curVisIdx = session.currentVisibleIndex();
    const auto* inst     = session.currentInstrument();

    planPathLabel.setText (
        hasPlan ? session.getPlanFile().getFullPathName() : "No batch plan loaded",
        juce::dontSendNotification);

    progressValue = total > 0
                        ? static_cast<double> (captured) / static_cast<double> (total)
                        : 0.0;
    progressLabel.setText (
        "Captured " + juce::String (captured) + " / " + juce::String (total),
        juce::dontSendNotification);

    syncingListSelection = true;
    instrumentList.updateContent();
    if (curVisIdx >= 0 && static_cast<std::size_t> (curVisIdx) < vis.size())
    {
        instrumentList.selectRow (curVisIdx);
        instrumentList.scrollToEnsureRowIsOnscreen (curVisIdx);
    }
    else
    {
        instrumentList.deselectAllRows();
    }
    instrumentList.repaint();
    syncingListSelection = false;

    const bool hasPlugin = loadedDesc.has_value()
                           && (loadedPluginId != 0 || static_cast<bool> (testStateProvider));
    loadPluginButton  .setEnabled (pluginCombo.getNumItems() > 0);
    showWindowButton  .setEnabled (loadedPluginId != 0);
    unloadPluginButton.setEnabled (loadedPluginId != 0);

    if (inst != nullptr)
    {
        stepCounterLabel.setColour (juce::Label::textColourId, statusColour (inst->status));
        stepCounterLabel.setText (
            "[" + juce::String (curVisIdx + 1) + " / " + juce::String (static_cast<int> (vis.size()))
                + "]  " + statusBadgeText (inst->status),
            juce::dontSendNotification);

        instrumentTitleLabel.setText (
            inst->instrument.empty() ? juce::String (inst->id) : juce::String (inst->instrument),
            juce::dontSendNotification);

        juce::String detail;
        if (! inst->library.empty())
            detail += "Library: " + juce::String (inst->library);
        if (! inst->expressionMapPath.empty())
        {
            if (detail.isNotEmpty())
                detail += app::utf8 (u8"  ·  ");
            detail += "Map: " + juce::File (juce::String (inst->expressionMapPath)).getFileName();
        }
        libraryDetailLabel.setText (detail, juce::dontSendNotification);

        const auto projDir = session.resolveInstrumentProjectDir (*inst);
        projectDirLabel.setText (
            "Project: " + projDir.getFullPathName(),
            juce::dontSendNotification);

        syncingInstrumentControls = true;
        priorityCombo.setSelectedId (std::clamp (inst->priority, 1, 4), juce::dontSendNotification);
        priorityCombo.setEnabled (true);
        profileCombo.setSelectedId (
            inst->samplingProfile == schemas::SamplingProfile::Survey ? 2 : 1,
            juce::dontSendNotification);
        profileCombo.setEnabled (true);
        cc1OffShortsToggle.setToggleState (inst->cc1OffForShorts, juce::dontSendNotification);
        cc1OffShortsToggle.setEnabled (true);
        includeFilterEditor.setText (formatFilterList (inst->articulationInclude), false);
        includeFilterEditor.setEnabled (true);
        excludeFilterEditor.setText (formatFilterList (inst->articulationExclude), false);
        excludeFilterEditor.setEnabled (true);
        syncingInstrumentControls = false;

        syncingNotesEditor = true;
        setupNotesEditor.setText (juce::String (inst->setupNotes), false);
        setupNotesEditor.setEnabled (true);
        syncingNotesEditor = false;
    }
    else
    {
        stepCounterLabel.setColour (juce::Label::textColourId,
                                    hasPlan ? theme::success() : theme::textDim());
        stepCounterLabel.setText (
            hasPlan ? "ALL ITEMS CAPTURED" : "NO PLAN LOADED",
            juce::dontSendNotification);
        instrumentTitleLabel.setText (
            hasPlan ? "Sprint checklist complete!" : "Load or create a batch plan to begin",
            juce::dontSendNotification);
        libraryDetailLabel.setText (
            hasPlan ? "Toggle 'Show all instruments' above to inspect or re-capture any item."
                    : "Use 'Load batch_plan.yaml' or 'New from Expression Maps' above.",
            juce::dontSendNotification);
        projectDirLabel.setText ({}, juce::dontSendNotification);

        syncingInstrumentControls = true;
        priorityCombo.setSelectedId (2, juce::dontSendNotification);
        priorityCombo.setEnabled (false);
        profileCombo.setSelectedId (1, juce::dontSendNotification);
        profileCombo.setEnabled (false);
        cc1OffShortsToggle.setToggleState (true, juce::dontSendNotification);
        cc1OffShortsToggle.setEnabled (false);
        includeFilterEditor.clear();
        includeFilterEditor.setEnabled (false);
        excludeFilterEditor.clear();
        excludeFilterEditor.setEnabled (false);
        syncingInstrumentControls = false;

        syncingNotesEditor = true;
        setupNotesEditor.clear();
        setupNotesEditor.setEnabled (false);
        syncingNotesEditor = false;
    }

    previousButton   .setEnabled (curVisIdx > 0);
    skipButton       .setEnabled (curVisIdx >= 0
                                  && static_cast<std::size_t> (curVisIdx + 1) < vis.size());
    markSkippedButton.setEnabled (inst != nullptr);
    const bool canRequeue = inst != nullptr
                            && inst->loader != schemas::BatchLoaderType::NeedsManualPrep
                            && (inst->status == schemas::BatchItemStatus::Done
                                || inst->status == schemas::BatchItemStatus::Failed
                                || inst->status == schemas::BatchItemStatus::Skipped);
    resetPendingButton.setEnabled (canRequeue);
    captureNextButton.setEnabled (inst != nullptr && hasPlugin);

    copyCliButton      .setEnabled (hasPlan);
    runBatchQueueButton.setEnabled (hasPlan && ! session.readyProjectDirs().empty());
}

void CaptureSprintDialog::setFeedback (const juce::String& message, bool isError)
{
    feedbackLabel.setColour (juce::Label::textColourId,
                             isError ? juce::Colour (kErrorColour) : theme::textDim());
    feedbackLabel.setText (message, juce::dontSendNotification);
}

}  // namespace vstdelayest::ui::widgets
