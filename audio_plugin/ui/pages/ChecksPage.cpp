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
#include "ChecksPage.h"

#include "ArticulationFormIo.h"

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../check/MetronomeCheck.h"
#include "../../check/PrefixCheck.h"
#include "../../check/RoundRobinCheck.h"
#include "../../io/AudioIO.h"
#include "../../io/YamlIO.h"
#include "../../schemas/Articulation.h"
#include "../PageCommon.h"

namespace vstdelayest::ui::pages
{

namespace
{
constexpr int kChecksRowH = 32;

using common::styleHeader;
using common::styleField;

}  // namespace

struct ChecksPage::BatchPrefixState
{
    std::uint32_t             pluginId { 0 };
    std::vector<juce::File>   files;
    juce::File                outDir;
    std::size_t               index { 0 };
    int                       passed { 0 };
    std::vector<juce::String> failedNames;
    std::vector<juce::String> errorNames;
    juce::StringArray         summaryLines;
};

// ── OutputsModel ─────────────────────────────────────────────────────────────

int ChecksPage::OutputsModel::getNumRows()
{
    return static_cast<int> (owner.outputs.size());
}

void ChecksPage::OutputsModel::paintListBoxItem (int row, juce::Graphics& g,
                                                       int w, int h, bool selected)
{
    if (row < 0 || row >= static_cast<int> (owner.outputs.size()))
        return;
    const auto& r = owner.outputs[static_cast<std::size_t> (row)];
    g.fillAll (selected ? theme::surfaceHi() : theme::surface());

    g.setColour (theme::text());
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.drawText (r.wav.getFileName(),
                  juce::Rectangle<int> (12, 4, w - 24, h / 2 - 4),
                  juce::Justification::bottomLeft);

    g.setColour (theme::textDim());
    g.setFont (juce::FontOptions (12.0f));
    g.drawText (r.summary,
                  juce::Rectangle<int> (12, h / 2, w - 24, h / 2 - 4),
                  juce::Justification::topLeft);
}

void ChecksPage::OutputsModel::selectedRowsChanged (int lastRowSelected)
{
    if (owner.manager.getPreviewPlayer().isPlaying (&owner))
        return;
    if (lastRowSelected >= 0 && lastRowSelected < static_cast<int> (owner.outputs.size()))
    {
        const auto& f = owner.outputs[static_cast<std::size_t> (lastRowSelected)].wav;
        if (f.hasFileExtension (".wav") && f.existsAsFile())
            owner.waveform.setSourceFile (f);
    }
}

// ── Construction ─────────────────────────────────────────────────────────────

ChecksPage::ChecksPage (hosting::HostedPluginManager& m, project::Project& p)
    : manager (m), project (p)
{
    formats.registerBasicFormats();

    styleField  (articulationLabel, "Articulation");
    addAndMakeVisible (articulationLabel);
    articulationBox.onChange = [this]
    {
        refreshOutputList();
        updateApplySuggestedButton();
        // Auto-seed the probe note from the new article's middle-of-range
        // until the user has manually picked one this session.
        if (probeNoteIsAuto)
        {
            const auto art = currentArticulationFile();
            if (art.existsAsFile())
            {
                try
                {
                    const auto a = ArticulationFormIo::load (art);
                    const int mid = (a.range.low + a.range.high) / 2;
                    probeNoteSlider.setValue (mid, juce::dontSendNotification);
                    probeNoteIsAuto = true;   // setValue() turned this off; restore
                }
                catch (...) {}
            }
        }
    };
    addAndMakeVisible (articulationBox);

    // Probe note + velocity controls: which (note × velocity) the RR
    // probe targets.  Velocity in particular matters because Kontakt /
    // Spitfire / etc. routinely have different sample zones (and
    // different RR counts) per velocity layer.  Default to a sensible
    // mid-velocity (100) and the articulation's middle note.
    styleField (probeNoteLabel,     "Probe note");
    styleField (probeVelocityLabel, "Probe velocity");
    auto wireSpinner = [] (juce::Slider& s, double lo, double hi, double init)
    {
        s.setSliderStyle (juce::Slider::IncDecButtons);
        s.setRange (lo, hi, 1.0);
        s.setValue (init, juce::dontSendNotification);
        s.setColour (juce::Slider::textBoxTextColourId,       theme::text());
        s.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
        s.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
    };
    wireSpinner (probeNoteSlider,     0.0, 127.0, 60.0);
    wireSpinner (probeVelocitySlider, 1.0, 127.0, 100.0);
    probeNoteSlider.textFromValueFunction = [] (double v)
    {
        return juce::MidiMessage::getMidiNoteName (juce::roundToInt (v),
                                                       /*useSharps*/ true,
                                                       /*includeOctaveNumber*/ true,
                                                       /*octaveNumberForMiddleC*/ 4);
    };
    probeNoteSlider.updateText();
    // Once the user nudges the note slider themselves, stop overwriting
    // it on every articulation change.
    probeNoteSlider.onValueChange = [this] { probeNoteIsAuto = false; };
    probeNoteSlider.setTooltip ("MIDI note used by the RR probe.  Defaults to the articulation's "
                                  "middle-of-range; override to chase a specific sample zone.");
    probeVelocitySlider.setTooltip ("MIDI velocity used by the RR probe.  Try a few different velocities "
                                       "if the patch has velocity layers — each layer can have a different "
                                       "RR count.");
    addAndMakeVisible (probeNoteLabel);
    addAndMakeVisible (probeNoteSlider);
    addAndMakeVisible (probeVelocityLabel);
    addAndMakeVisible (probeVelocitySlider);

    metronomeButton         .onClick = [this] { runMetronome(); };
    rrButton                .onClick = [this] { runRoundRobin(); };
    prefixButton            .onClick = [this] { runPrefix(); };
    prefixAllButton         .onClick = [this] { runPrefixAll(); };
    applySuggestedRepsButton.onClick = [this] { applySuggestedRepetitionsClicked(); };
    metronomeButton.setTooltip (
        "Play one note per beat across the articulation's playable range, "
        "with a click on the right channel.  Use this to confirm every key "
        "in the range responds and the keyswitch / CC prefix picks the right "
        "articulation.");
    rrButton.setTooltip (app::utf8 (u8"Render the same note repeatedly with the prefix re-applied and "
                                          "compare each rendition.  Verdict tells you whether the patch has "
                                          "round-robins (Distinct), a partial cycle (Partial), or none (None) — "
                                          "and suggests how many repetitions per cell to ask for in the plan."));
    prefixButton.setTooltip (
        "Render the prefix alone with no measurement note.  If the result is "
        "silent, the prefix is doing its job (just switching state).  If it "
        "is audible, the prefix itself triggers sound and will pollute every "
        "measurement.");
    prefixAllButton.setTooltip (
        "Run the prefix silence check sequentially across every articulation "
        "in the project and report any articulations whose prefix produces audio.");
    applySuggestedRepsButton.setTooltip (
        "Write the RR probe's suggested repetitions count into this "
        "articulation's YAML repetitions override without altering other fields.");
    addAndMakeVisible (metronomeButton);
    addAndMakeVisible (rrButton);
    addAndMakeVisible (prefixButton);
    addAndMakeVisible (prefixAllButton);
    addChildComponent (applySuggestedRepsButton);  // shown after RR probe suggests reps

    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setFont (juce::FontOptions (12.0f));
    addAndMakeVisible (statusLabel);

    styleHeader (outputsLabel, "Recent outputs");
    addAndMakeVisible (outputsLabel);
    outputsList.setColour (juce::ListBox::backgroundColourId, theme::surface());
    outputsList.setRowHeight (38);
    addAndMakeVisible (outputsList);

    playButton  .onClick = [this]
    {
        const auto row = outputsList.getSelectedRow();
        if (row >= 0 && row < static_cast<int> (outputs.size()))
            playFile (outputs[static_cast<std::size_t> (row)].wav);
    };
    stopButton  .onClick = [this] { stopPlayback(); };
    revealButton.onClick = [this]
    {
        const auto row = outputsList.getSelectedRow();
        if (row >= 0 && row < static_cast<int> (outputs.size()))
            outputs[static_cast<std::size_t> (row)].wav.revealToUser();
    };
    addAndMakeVisible (playButton);
    addAndMakeVisible (stopButton);
    addAndMakeVisible (revealButton);
    addAndMakeVisible (waveform);

    playButton  .setTooltip ("Loop-play the selected output through your audio device.");
    stopButton  .setTooltip ("Stop playback.");
    revealButton.setTooltip ("Reveal the selected output WAV in Finder.");

    refreshArticulationCombo();
    refreshOutputList();
}

ChecksPage::~ChecksPage()
{
    stopPlayback();
}

// ── Layout ───────────────────────────────────────────────────────────────────

void ChecksPage::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void ChecksPage::visibilityChanged()
{
    // The articulation combo is cached at construction; without this,
    // articulations the user creates on the Articulations page after we
    // first appeared never show up here.  Re-pulling on every revisit is
    // cheap (a few file paths) and keeps the combo always-fresh.
    if (isVisible())
    {
        refreshArticulationCombo();
        refreshOutputList();
    }
}

void ChecksPage::resized()
{
    auto bounds = getLocalBounds().reduced (16);

    auto top = bounds.removeFromTop (kChecksRowH);
    articulationLabel.setBounds (top.removeFromLeft (110));
    articulationBox  .setBounds (top.removeFromLeft (300));
    bounds.removeFromTop (8);

    // Probe-target row: note + velocity spinners side by side.
    auto probeRow = bounds.removeFromTop (kChecksRowH);
    probeNoteLabel     .setBounds (probeRow.removeFromLeft (110));
    probeNoteSlider    .setBounds (probeRow.removeFromLeft (140));
    probeRow.removeFromLeft (16);
    probeVelocityLabel .setBounds (probeRow.removeFromLeft (110));
    probeVelocitySlider.setBounds (probeRow.removeFromLeft (140));
    bounds.removeFromTop (12);

    auto buttonRow = bounds.removeFromTop (40);
    metronomeButton.setBounds (buttonRow.removeFromLeft (140));
    buttonRow.removeFromLeft (8);
    rrButton       .setBounds (buttonRow.removeFromLeft (130));
    buttonRow.removeFromLeft (8);
    prefixButton   .setBounds (buttonRow.removeFromLeft (145));
    buttonRow.removeFromLeft (8);
    prefixAllButton.setBounds (buttonRow.removeFromLeft (260));
    bounds.removeFromTop (8);

    auto statusRow = bounds.removeFromTop (28);
    if (applySuggestedRepsButton.isVisible())
    {
        applySuggestedRepsButton.setBounds (statusRow.removeFromRight (240));
        statusRow.removeFromRight (8);
    }
    statusLabel.setBounds (statusRow);
    bounds.removeFromTop (12);

    outputsLabel.setBounds (bounds.removeFromTop (24));
    bounds.removeFromTop (4);

    auto outputControls = bounds.removeFromBottom (40);
    playButton  .setBounds (outputControls.removeFromLeft (90));
    outputControls.removeFromLeft (8);
    stopButton  .setBounds (outputControls.removeFromLeft (90));
    outputControls.removeFromLeft (8);
    revealButton.setBounds (outputControls.removeFromLeft (90));

    bounds.removeFromBottom (8);

    // The waveform view lives directly above the playback controls; size
    // it to roughly a sixth of the panel's height (or 80–160 px) so the
    // outputs list still gets the lion's share.
    const int waveformH = juce::jlimit (80, 160, bounds.getHeight() / 6);
    waveform.setBounds (bounds.removeFromBottom (waveformH));
    bounds.removeFromBottom (8);

    outputsList.setBounds (bounds);
}

// ── Helpers ──────────────────────────────────────────────────────────────────

void ChecksPage::applySuggestedRepetitions (const juce::File& articulationFile,
                                            int repetitions)
{
    if (repetitions <= 0 || ! articulationFile.existsAsFile())
        return;

    auto art = ArticulationFormIo::load (articulationFile);
    art.repetitionsOverride = repetitions;
    ArticulationFormIo::save (articulationFile, art);
}

int ChecksPage::findNewestWavIndex (const std::vector<juce::File>& files) noexcept
{
    for (int i = static_cast<int> (files.size()) - 1; i >= 0; --i)
    {
        if (files[static_cast<std::size_t> (i)].hasFileExtension (".wav"))
            return i;
    }
    return -1;
}

void ChecksPage::refreshArticulationCombo()
{
    const auto previousFile = currentArticulationFile();

    articulationBox.clear (juce::dontSendNotification);
    const auto files = project.articulationFiles();
    int selectedId = files.empty() ? 0 : 1;
    for (int i = 0; i < static_cast<int> (files.size()); ++i)
    {
        articulationBox.addItem (files[static_cast<std::size_t> (i)].getFileNameWithoutExtension(),
                                    i + 1);
        if (previousFile.existsAsFile()
            && files[static_cast<std::size_t> (i)] == previousFile)
            selectedId = i + 1;
    }
    if (selectedId > 0)
        articulationBox.setSelectedId (selectedId, juce::dontSendNotification);

    updateButtonStates();

    if (! busy)
    {
        statusLabel.setColour (juce::Label::textColourId, theme::textDim());
        if (firstLoadedPluginId() == 0)
            statusLabel.setText ("Load a plugin on the Configure step before running checks.",
                                  juce::dontSendNotification);
        else if (files.empty())
            statusLabel.setText ("Create at least one articulation before running checks.",
                                  juce::dontSendNotification);
        else
            statusLabel.setText ("Ready.", juce::dontSendNotification);
    }
}

void ChecksPage::updateButtonStates()
{
    const bool ready = ! busy
                       && firstLoadedPluginId() != 0
                       && ! project.articulationFiles().empty();
    metronomeButton.setEnabled (ready);
    rrButton       .setEnabled (ready);
    prefixButton   .setEnabled (ready);
    prefixAllButton.setEnabled (ready);
    articulationBox.setEnabled (! busy);
    updateApplySuggestedButton();
}

void ChecksPage::setBusy (bool nowBusy, const juce::String& statusText)
{
    busy = nowBusy;
    if (statusText.isNotEmpty())
        statusLabel.setText (statusText, juce::dontSendNotification);
    statusLabel.setColour (juce::Label::textColourId,
                            busy ? theme::accent() : theme::textDim());
    updateButtonStates();
    repaint();
}

void ChecksPage::updateApplySuggestedButton()
{
    const bool hasMatch = suggestedRepetitions > 0
                          && suggestedRepetitionsFile.existsAsFile()
                          && suggestedRepetitionsFile == currentArticulationFile();
    const bool wasVisible = applySuggestedRepsButton.isVisible();
    applySuggestedRepsButton.setVisible (hasMatch);
    applySuggestedRepsButton.setEnabled (hasMatch && ! busy);
    if (hasMatch)
    {
        applySuggestedRepsButton.setButtonText (
            "Apply suggested repetitions (" + juce::String (suggestedRepetitions) + ")");
    }
    if (wasVisible != hasMatch)
        resized();
}

void ChecksPage::applySuggestedRepetitionsClicked()
{
    if (busy || suggestedRepetitions <= 0 || ! suggestedRepetitionsFile.existsAsFile())
        return;

    const int reps = suggestedRepetitions;
    const auto targetFile = suggestedRepetitionsFile;
    try
    {
        applySuggestedRepetitions (targetFile, reps);
        suggestedRepetitions     = 0;
        suggestedRepetitionsFile = juce::File();
        updateApplySuggestedButton();
        statusLabel.setColour (juce::Label::textColourId, theme::textDim());
        statusLabel.setText ("Applied repetitions = " + juce::String (reps)
                                  + " to " + targetFile.getFileNameWithoutExtension() + ".",
                              juce::dontSendNotification);
        if (onProjectMutated)
            onProjectMutated();
    }
    catch (const std::exception& e)
    {
        statusLabel.setColour (juce::Label::textColourId, theme::textDim());
        statusLabel.setText (juce::String ("Failed to apply suggested repetitions: ") + e.what(),
                              juce::dontSendNotification);
    }
}

void ChecksPage::refreshOutputList()
{
    outputsList.updateContent();
    outputsList.repaint();
}

void ChecksPage::selectNewestWavOutput()
{
    std::vector<juce::File> files;
    files.reserve (outputs.size());
    for (const auto& row : outputs)
        files.push_back (row.wav);

    const int idx = findNewestWavIndex (files);
    if (idx < 0)
        return;

    outputsList.selectRow (idx);
    outputsList.scrollToEnsureRowIsOnscreen (idx);
    const auto& wav = outputs[static_cast<std::size_t> (idx)].wav;
    if (wav.existsAsFile())
        waveform.setSourceFile (wav);
}

std::uint32_t ChecksPage::firstLoadedPluginId() const
{
    const auto ids = manager.getPluginIds();
    return ids.empty() ? 0u : ids.front();
}

juce::File ChecksPage::currentArticulationFile() const
{
    const auto files = project.articulationFiles();
    const int  idx = articulationBox.getSelectedId() - 1;
    if (idx < 0 || idx >= static_cast<int> (files.size()))
        return {};
    return files[static_cast<std::size_t> (idx)];
}

juce::File ChecksPage::makeOutputDir() const
{
    const auto stamp = juce::Time::getCurrentTime().toISO8601 (true)
                            .replaceCharacter (':', '-');
    const auto dir = project.root().getChildFile ("checks").getChildFile (stamp);
    dir.createDirectory();
    return dir;
}

void ChecksPage::appendOutput (const juce::File& wav, const juce::String& summary)
{
    outputs.push_back ({ wav, summary });
    refreshOutputList();
    if (wav.hasFileExtension (".wav"))
        selectNewestWavOutput();
}

void ChecksPage::playFile (const juce::File& f)
{
    stopPlayback();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->numChannels == 0)
        return;

    const int numChannels = static_cast<int> (reader->numChannels);
    const int numSamples  = static_cast<int> (reader->lengthInSamples);
    juce::AudioBuffer<float> buffer (numChannels, numSamples);
    if (! reader->read (&buffer, 0, numSamples, 0, true, true))
        return;

    hosting::PreviewAudioPlayer::PlayOptions opts;
    opts.sampleRate   = reader->sampleRate;
    opts.startSeconds = 0.0;
    opts.loop         = true;  // requested: Play loops until Stop

    waveform.setSourceFile (f);
    manager.getPreviewPlayer().playBuffer (this, buffer, opts);
}

void ChecksPage::stopPlayback()
{
    manager.getPreviewPlayer().stop (this);
    waveform.clear();
}

// ── Run buttons ──────────────────────────────────────────────────────────────

void ChecksPage::runMetronome()
{
    if (busy)
        return;
    const auto pluginId = firstLoadedPluginId();
    const auto artFile  = currentArticulationFile();
    if (pluginId == 0 || ! artFile.existsAsFile())
        return;

    schemas::Articulation art;
    try
    {
        art = ArticulationFormIo::load (artFile);
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Articulation load failed: ") + e.what(),
                              juce::dontSendNotification);
        return;
    }

    setBusy (true, app::utf8 (u8"Running metronome…"));

    juce::Component::SafePointer<ChecksPage> safeSelf (this);
    juce::MessageManager::callAsync ([safeSelf, pluginId, artFile, capturedArt = std::move (art)]() mutable
    {
        if (safeSelf == nullptr)
            return;

        juce::String finalStatus;
        try
        {
            check::MetronomeCheck::Options opts;
            opts.sampleRate = static_cast<int> (safeSelf->manager.getCurrentSampleRate());
            opts.blockSize  = safeSelf->manager.getCurrentBlockSize();
            const auto result = check::MetronomeCheck::run (safeSelf->manager, pluginId, capturedArt,
                                                            /*velocity*/ 100, opts);
            const auto outDir = safeSelf->makeOutputDir();
            const auto wav = outDir.getChildFile ("metronome-" + artFile.getFileNameWithoutExtension() + ".wav");
            io::AudioIO::writeWav (wav, result.audio, static_cast<double> (opts.sampleRate));
            safeSelf->appendOutput (wav, juce::String (result.noteCount)
                                             + app::utf8 (u8" notes — listen on left, click on right"));
            finalStatus = "Metronome done.";
        }
        catch (const std::exception& e)
        {
            finalStatus = juce::String ("Metronome failed: ") + e.what();
        }

        safeSelf->setBusy (false, finalStatus);
    });
}

void ChecksPage::runRoundRobin()
{
    if (busy)
        return;
    const auto pluginId = firstLoadedPluginId();
    const auto artFile  = currentArticulationFile();
    if (pluginId == 0 || ! artFile.existsAsFile())
        return;

    schemas::Articulation art;
    try { art = ArticulationFormIo::load (artFile); }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Articulation load failed: ") + e.what(),
                              juce::dontSendNotification);
        return;
    }

    const auto note     = juce::roundToInt (probeNoteSlider    .getValue());
    const auto velocity = juce::roundToInt (probeVelocitySlider.getValue());

    setBusy (true, app::utf8 (u8"Running RR probe…"));

    juce::Component::SafePointer<ChecksPage> safeSelf (this);
    juce::MessageManager::callAsync ([safeSelf, pluginId, artFile, capturedArt = std::move (art), note, velocity]() mutable
    {
        if (safeSelf == nullptr)
            return;

        juce::String finalStatus;
        try
        {
            check::RoundRobinCheck::Options rrOpts;
            rrOpts.sampleRate = static_cast<int> (safeSelf->manager.getCurrentSampleRate());
            rrOpts.blockSize  = safeSelf->manager.getCurrentBlockSize();
            const auto result = check::RoundRobinCheck::run (safeSelf->manager, pluginId, capturedArt,
                                                             note, velocity, rrOpts);

            const auto orderingStr = juce::String (
                check::RoundRobinCheck::orderingToString (result.ordering));
            const auto noteName = juce::MidiMessage::getMidiNoteName (
                note, /*sharps*/ true, /*octave*/ true, /*middleC*/ 4);
            juce::String summary = juce::String ("Probed ") + noteName
                                      + " @ velocity " + juce::String (velocity) + ": tested "
                                      + juce::String (result.hitsProbed) + " hits, found "
                                      + juce::String (result.variantCount) + " distinct sample"
                                      + (result.variantCount == 1 ? "" : "s")
                                      + ", ordering: " + orderingStr;
            if (result.hitMaxWithoutStrike)
                summary += app::utf8 (u8" (could be ≥ ")
                              + juce::String (result.variantCount)
                              + " round robins or random sampling).";
            else
                summary += ".";
            summary += app::utf8 (u8"  Suggested repetitions per cell: ")
                          + juce::String (result.suggestedRepetitions) + ".";

            finalStatus = summary;
            if (result.suggestedRepetitions > 0)
            {
                safeSelf->suggestedRepetitions     = result.suggestedRepetitions;
                safeSelf->suggestedRepetitionsFile = artFile;
            }
            else
            {
                safeSelf->suggestedRepetitions     = 0;
                safeSelf->suggestedRepetitionsFile = juce::File();
            }

            const auto outDir = safeSelf->makeOutputDir();
            const auto txt = outDir.getChildFile ("rr-" + artFile.getFileNameWithoutExtension() + ".txt");
            txt.replaceWithText (summary);
            safeSelf->appendOutput (txt, summary);

            try
            {
                const auto stamp = juce::Time::getCurrentTime().toISO8601 (true).toStdString();
                io::YamlIO::mutate (artFile, [&] (YAML::Node& node)
                {
                    YAML::Node rr (YAML::NodeType::Map);
                    rr["count"]                  = result.variantCount;
                    rr["ordering"]               = std::string (orderingStr.toRawUTF8());
                    rr["hits_probed"]            = result.hitsProbed;
                    rr["strikes"]                = result.strikes;
                    rr["hit_max_without_strike"] = result.hitMaxWithoutStrike;
                    rr["last_probed_at"]         = stamp;
                    node["round_robin"] = rr;
                });
                if (safeSelf->onProjectMutated)
                    safeSelf->onProjectMutated();
            }
            catch (const std::exception& e)
            {
                finalStatus = summary + app::utf8 (u8"  — YAML write failed: ") + e.what();
            }
        }
        catch (const std::exception& e)
        {
            finalStatus = juce::String ("RR probe failed: ") + e.what();
        }

        safeSelf->setBusy (false, finalStatus);
    });
}

void ChecksPage::runPrefix()
{
    if (busy)
        return;
    const auto pluginId = firstLoadedPluginId();
    const auto artFile  = currentArticulationFile();
    if (pluginId == 0 || ! artFile.existsAsFile())
        return;

    schemas::Articulation art;
    try { art = ArticulationFormIo::load (artFile); }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Articulation load failed: ") + e.what(),
                              juce::dontSendNotification);
        return;
    }

    setBusy (true, app::utf8 (u8"Running prefix probe…"));

    juce::Component::SafePointer<ChecksPage> safeSelf (this);
    juce::MessageManager::callAsync ([safeSelf, pluginId, artFile, capturedArt = std::move (art)]() mutable
    {
        if (safeSelf == nullptr)
            return;

        juce::String finalStatus;
        try
        {
            check::PrefixCheck::Options pxOpts;
            pxOpts.sampleRate = static_cast<int> (safeSelf->manager.getCurrentSampleRate());
            pxOpts.blockSize  = safeSelf->manager.getCurrentBlockSize();
            const auto result = check::PrefixCheck::run (safeSelf->manager, pluginId, capturedArt, pxOpts);
            const auto outDir = safeSelf->makeOutputDir();
            const auto wav = outDir.getChildFile ("prefix-" + artFile.getFileNameWithoutExtension() + ".wav");
            io::AudioIO::writeWav (wav, result.audio, static_cast<double> (pxOpts.sampleRate));

            // String::formatted runs the literal through printf which mangles the
            // multi-byte em-dash on macOS.  Concatenate via juce::String + utf8()
            // so the em-dash stays UTF-8 all the way through.
            const auto summary = juce::String::formatted ("Peak %.1f dBFS", result.peakDbfs)
                                    + app::utf8 (u8" — ")
                                    + (result.silent ? juce::String ("silent (good)")
                                                       : juce::String ("audible (check prefix)"));
            finalStatus = summary;
            safeSelf->appendOutput (wav, summary);
        }
        catch (const std::exception& e)
        {
            finalStatus = juce::String ("Prefix probe failed: ") + e.what();
        }

        safeSelf->setBusy (false, finalStatus);
    });
}

void ChecksPage::runPrefixAll()
{
    if (busy)
        return;
    const auto pluginId = firstLoadedPluginId();
    const auto files    = project.articulationFiles();
    if (pluginId == 0 || files.empty())
        return;

    auto state      = std::make_shared<BatchPrefixState>();
    state->pluginId = pluginId;
    state->files    = files;
    state->outDir   = makeOutputDir();

    runNextBatchPrefixStep (std::move (state));
}

void ChecksPage::runNextBatchPrefixStep (std::shared_ptr<BatchPrefixState> state)
{
    if (state == nullptr || state->index >= state->files.size())
    {
        setBusy (false);
        return;
    }

    const auto total   = static_cast<int> (state->files.size());
    const auto current = static_cast<int> (state->index) + 1;
    const auto artFile = state->files[state->index];
    const auto stem    = artFile.getFileNameWithoutExtension();

    setBusy (true,
             "Running prefix check (" + juce::String (current) + "/" + juce::String (total)
                 + "): " + stem + app::utf8 (u8"…"));

    juce::Component::SafePointer<ChecksPage> safeSelf (this);
    juce::MessageManager::callAsync ([safeSelf, state]() mutable
    {
        if (safeSelf == nullptr)
            return;

        const auto file = state->files[state->index];
        const auto name = file.getFileNameWithoutExtension();

        try
        {
            const auto art = ArticulationFormIo::load (file);
            check::PrefixCheck::Options pxOpts;
            pxOpts.sampleRate = static_cast<int> (safeSelf->manager.getCurrentSampleRate());
            pxOpts.blockSize  = safeSelf->manager.getCurrentBlockSize();
            const auto result = check::PrefixCheck::run (safeSelf->manager, state->pluginId,
                                                         art, pxOpts);

            const auto wav = state->outDir.getChildFile ("prefix-" + name + ".wav");
            io::AudioIO::writeWav (wav, result.audio, static_cast<double> (pxOpts.sampleRate));

            const auto summary = name + ": "
                                    + juce::String::formatted ("Peak %.1f dBFS", result.peakDbfs)
                                    + app::utf8 (u8" — ")
                                    + (result.silent ? juce::String ("PASS (silent)")
                                                       : juce::String ("FAIL (audible)"));
            state->summaryLines.add (summary);
            if (result.silent)
                ++state->passed;
            else
                state->failedNames.push_back (name);

            safeSelf->appendOutput (wav, summary);
        }
        catch (const std::exception& e)
        {
            const auto errLine = name + ": ERROR (" + juce::String (e.what()) + ")";
            state->summaryLines.add (errLine);
            state->errorNames.push_back (name);
        }

        ++state->index;
        if (state->index < state->files.size())
        {
            safeSelf->runNextBatchPrefixStep (std::move (state));
            return;
        }

        // Batch complete: write summary log and report failing articulations clearly.
        const int totalCount = static_cast<int> (state->files.size());
        const auto txt = state->outDir.getChildFile ("prefix-all-summary.txt");
        txt.replaceWithText (state->summaryLines.joinIntoString ("\n") + "\n");

        juce::String finalStatus = "Prefix check complete: "
                                       + juce::String (state->passed) + "/"
                                       + juce::String (totalCount) + " passed";
        if (! state->failedNames.empty())
        {
            juce::StringArray failedArr;
            for (const auto& f : state->failedNames)
                failedArr.add (f);
            finalStatus += " | Audible: " + failedArr.joinIntoString (", ");
        }
        if (! state->errorNames.empty())
        {
            juce::StringArray errArr;
            for (const auto& e : state->errorNames)
                errArr.add (e);
            finalStatus += " | Errors: " + errArr.joinIntoString (", ");
        }
        if (state->failedNames.empty() && state->errorNames.empty())
            finalStatus += " (all silent).";

        safeSelf->appendOutput (txt, finalStatus);
        safeSelf->selectNewestWavOutput();
        safeSelf->setBusy (false, finalStatus);
    });
}

// ── WaveformView ─────────────────────────────────────────────────────────────

ChecksPage::WaveformView::WaveformView (ChecksPage&                  o,
                                          juce::AudioFormatManager&    /*fmt*/,
                                          hosting::PreviewAudioPlayer& player)
    : owner (o), previewPlayer (player)
{
    setOpaque (true);
}

ChecksPage::WaveformView::~WaveformView()
{
    stopTimer();
}

void ChecksPage::WaveformView::setSourceFile (const juce::File& f)
{
    if (std::unique_ptr<juce::AudioFormatReader> reader (owner.formats.createReaderFor (f));
        reader != nullptr)
    {
        sourceLengthSeconds = static_cast<double> (reader->lengthInSamples)
                                 / juce::jmax (1.0, reader->sampleRate);
        thumb.setSource (new juce::FileInputSource (f));
    }
    else
    {
        sourceLengthSeconds = 0.0;
        thumb.clear();
    }
    repaint();
    if (! isTimerRunning())
        startTimerHz (30);
}

void ChecksPage::WaveformView::clear()
{
    stopTimer();
    thumb.clear();
    sourceLengthSeconds = 0.0;
    repaint();
}

void ChecksPage::WaveformView::timerCallback()
{
    // Only the play cursor needs redrawing while playback advances.
    repaint();
}

void ChecksPage::WaveformView::paint (juce::Graphics& g)
{
    g.fillAll (theme::surface());

    auto area = getLocalBounds().reduced (4);
    if (area.isEmpty())
        return;

    if (thumb.getNumChannels() <= 0 || sourceLengthSeconds <= 0.0)
    {
        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (12.0f));
        g.drawText ("No preview", area, juce::Justification::centred);
        return;
    }

    const int channels = juce::jmin (2, thumb.getNumChannels());
    const int rowH = area.getHeight() / juce::jmax (1, channels);

    for (int ch = 0; ch < channels; ++ch)
    {
        auto row = area.removeFromTop (rowH);
        drawChannel (g, ch, row);

        // L / R label.
        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (10.0f));
        g.drawText (ch == 0 ? "L" : "R",
                      row.getX() + 4, row.getY() + 2, 14, 14,
                      juce::Justification::topLeft);
    }

    // Play cursor: only show while preview playback is running so a paused
    // view doesn't display a stale line in the middle of the waveform.
    if (previewPlayer.isPlaying (&owner) && sourceLengthSeconds > 0.0)
    {
        const auto fullArea = getLocalBounds().reduced (4);
        const double pos = std::fmod (previewPlayer.getPositionSeconds (&owner),
                                          sourceLengthSeconds);
        const double frac = juce::jlimit (0.0, 1.0, pos / sourceLengthSeconds);
        const int x = fullArea.getX()
                          + static_cast<int> (frac * fullArea.getWidth());
        g.setColour (theme::accent());
        g.fillRect (x, fullArea.getY(), 1, fullArea.getHeight());
    }
}

void ChecksPage::WaveformView::drawChannel (juce::Graphics& g, int channel,
                                              juce::Rectangle<int> area)
{
    g.setColour (theme::border());
    g.drawHorizontalLine (area.getCentreY(), static_cast<float> (area.getX()),
                            static_cast<float> (area.getRight()));

    g.setColour (theme::text());
    thumb.drawChannel (g, area, /*startTime*/ 0.0,
                          /*endTime*/ sourceLengthSeconds,
                          channel, /*verticalZoomFactor*/ 1.0f);
}

}  // namespace vstdelayest::ui::pages
