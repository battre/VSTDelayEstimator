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

    metronomeButton.onClick = [this] { runMetronome(); };
    rrButton       .onClick = [this] { runRoundRobin(); };
    prefixButton   .onClick = [this] { runPrefix(); };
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
    addAndMakeVisible (metronomeButton);
    addAndMakeVisible (rrButton);
    addAndMakeVisible (prefixButton);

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
    metronomeButton.setBounds (buttonRow.removeFromLeft (160));
    buttonRow.removeFromLeft (8);
    rrButton       .setBounds (buttonRow.removeFromLeft (160));
    buttonRow.removeFromLeft (8);
    prefixButton   .setBounds (buttonRow.removeFromLeft (160));
    bounds.removeFromTop (8);

    statusLabel.setBounds (bounds.removeFromTop (24));
    bounds.removeFromTop (16);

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

void ChecksPage::refreshArticulationCombo()
{
    articulationBox.clear (juce::dontSendNotification);
    const auto files = project.articulationFiles();
    for (int i = 0; i < static_cast<int> (files.size()); ++i)
        articulationBox.addItem (files[static_cast<std::size_t> (i)].getFileNameWithoutExtension(),
                                    i + 1);
    if (! files.empty())
        articulationBox.setSelectedId (1, juce::dontSendNotification);

    const bool ready = firstLoadedPluginId() != 0 && ! files.empty();
    metronomeButton.setEnabled (ready);
    rrButton       .setEnabled (ready);
    prefixButton   .setEnabled (ready);

    if (firstLoadedPluginId() == 0)
        statusLabel.setText ("Load a plugin on the Configure step before running checks.",
                              juce::dontSendNotification);
    else if (files.empty())
        statusLabel.setText ("Create at least one articulation before running checks.",
                              juce::dontSendNotification);
    else
        statusLabel.setText ("Ready.", juce::dontSendNotification);
}

void ChecksPage::refreshOutputList()
{
    outputsList.updateContent();
    outputsList.repaint();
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

    statusLabel.setText (app::utf8 (u8"Running metronome…"), juce::dontSendNotification);
    repaint();

    try
    {
        check::MetronomeCheck::Options opts;
        opts.sampleRate = static_cast<int> (manager.getCurrentSampleRate());
        opts.blockSize  = manager.getCurrentBlockSize();
        const auto result = check::MetronomeCheck::run (manager, pluginId, art, /*velocity*/ 100, opts);
        const auto outDir = makeOutputDir();
        const auto wav = outDir.getChildFile ("metronome-" + artFile.getFileNameWithoutExtension() + ".wav");
        io::AudioIO::writeWav (wav, result.audio, static_cast<double> (opts.sampleRate));
        appendOutput (wav, juce::String (result.noteCount)
                              + app::utf8 (u8" notes — listen on left, click on right"));
        statusLabel.setText ("Metronome done.", juce::dontSendNotification);
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Metronome failed: ") + e.what(),
                              juce::dontSendNotification);
    }
}

void ChecksPage::runRoundRobin()
{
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

    statusLabel.setText (app::utf8 (u8"Running RR probe…"), juce::dontSendNotification);
    repaint();

    try
    {
        const auto note     = juce::roundToInt (probeNoteSlider    .getValue());
        const auto velocity = juce::roundToInt (probeVelocitySlider.getValue());
        check::RoundRobinCheck::Options rrOpts;
        rrOpts.sampleRate = static_cast<int> (manager.getCurrentSampleRate());
        rrOpts.blockSize  = manager.getCurrentBlockSize();
        const auto result   = check::RoundRobinCheck::run (manager, pluginId, art, note, velocity, rrOpts);

        const auto orderingStr = juce::String (
            check::RoundRobinCheck::orderingToString (result.ordering));
        const auto noteName = juce::MidiMessage::getMidiNoteName (
            note, /*sharps*/ true, /*octave*/ true, /*middleC*/ 4);
        // Spell out what each number means — "5 hits / 2 variants / cyclic"
        // is too cryptic for someone seeing the result for the first time.
        // Echo the (note, velocity) used so the user can tell at a glance
        // which sample zone was probed.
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

        statusLabel.setText (summary, juce::dontSendNotification);
        // RR doesn't produce a WAV; write the human-readable summary as a
        // .txt alongside other check outputs AND persist a structured
        // `round_robin:` block to the articulation YAML so the rest of
        // the system (analysis, future tooling) can consume it.
        const auto outDir = makeOutputDir();
        const auto txt = outDir.getChildFile ("rr-" + artFile.getFileNameWithoutExtension() + ".txt");
        txt.replaceWithText (summary);
        appendOutput (txt, summary);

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
            if (onProjectMutated)
                onProjectMutated();
        }
        catch (const std::exception& e)
        {
            statusLabel.setText (summary + app::utf8 (u8"  — YAML write failed: ") + e.what(),
                                  juce::dontSendNotification);
        }
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("RR probe failed: ") + e.what(),
                              juce::dontSendNotification);
    }
}

void ChecksPage::runPrefix()
{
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

    statusLabel.setText (app::utf8 (u8"Running prefix probe…"), juce::dontSendNotification);
    repaint();

    try
    {
        check::PrefixCheck::Options pxOpts;
        pxOpts.sampleRate = static_cast<int> (manager.getCurrentSampleRate());
        pxOpts.blockSize  = manager.getCurrentBlockSize();
        const auto result = check::PrefixCheck::run (manager, pluginId, art, pxOpts);
        const auto outDir = makeOutputDir();
        const auto wav = outDir.getChildFile ("prefix-" + artFile.getFileNameWithoutExtension() + ".wav");
        io::AudioIO::writeWav (wav, result.audio, static_cast<double> (pxOpts.sampleRate));

        // String::formatted runs the literal through printf which mangles the
        // multi-byte em-dash on macOS.  Concatenate via juce::String + utf8()
        // so the em-dash stays UTF-8 all the way through.
        const auto summary = juce::String::formatted ("Peak %.1f dBFS", result.peakDbfs)
                                + app::utf8 (u8" — ")
                                + (result.silent ? juce::String ("silent (good)")
                                                   : juce::String ("audible (check prefix)"));
        statusLabel.setText (summary, juce::dontSendNotification);
        appendOutput (wav, summary);
    }
    catch (const std::exception& e)
    {
        statusLabel.setText (juce::String ("Prefix probe failed: ") + e.what(),
                              juce::dontSendNotification);
    }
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
