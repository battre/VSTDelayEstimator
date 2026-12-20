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
#include "FindRangesDialog.h"

#include <algorithm>
#include <variant>

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../measure/OfflineRenderer.h"
#include "../../measure/RangeProber.h"
#include "../../project/ProjectIO.h"
#include "../pages/ArticulationFormIo.h"

namespace vstdelayest::ui::widgets
{

namespace
{
namespace find_ranges_dialog_detail
{

constexpr int kColName         = 1;
constexpr int kColType         = 2;
constexpr int kColCurrentRange = 3;
constexpr int kColNewRange     = 4;

constexpr int kStepKeepExistingId = 100;
constexpr int kStepAutoId         = 101;

juce::String formatNoteShort (int midiNote)
{
    return juce::MidiMessage::getMidiNoteName (
        std::clamp (midiNote, 0, 127), /*useSharps*/ true, /*includeOctave*/ true, /*middleC*/ 4);
}

juce::String formatRange (const schemas::PlayableRange& r)
{
    return formatNoteShort (r.low)
           + app::utf8 (u8"–")
           + formatNoteShort (r.high)
           + " (step " + juce::String (r.step) + ")";
}

juce::String typeLabel (schemas::ArticulationType t)
{
    switch (t)
    {
        case schemas::ArticulationType::Short:      return "Short";
        case schemas::ArticulationType::Sustain:    return "Sustain";
        case schemas::ArticulationType::Legato:     return "Legato";
        case schemas::ArticulationType::Trill:      return "Trill";
        case schemas::ArticulationType::FromPrefix: return "Auto";
    }
    return "Sustain";
}

}  // namespace find_ranges_dialog_detail
}  // namespace

// ── Construction / destruction ───────────────────────────────────────────────

FindRangesDialog::FindRangesDialog (project::Project&             proj,
                                    hosting::HostedPluginManager* mgr,
                                    std::function<void()>         onSavedCb,
                                    bool                          autoStart)
    : project (proj),
      manager (mgr),
      onSaved (std::move (onSavedCb))
{
    loadProjectArticulations();

    titleLabel.setText (
        app::utf8 (u8"Find Playable Ranges — ")
            + juce::String (rows.size())
            + (rows.size() == 1 ? " articulation" : " articulations"),
        juce::dontSendNotification);
    titleLabel.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    titleLabel.setColour (juce::Label::textColourId, theme::text());
    addAndMakeVisible (titleLabel);

    subtitleLabel.setText (
        "Probes the loaded plugin for each articulation's playable note range while preserving all other settings.",
        juce::dontSendNotification);
    subtitleLabel.setFont (juce::FontOptions (12.0f));
    subtitleLabel.setColour (juce::Label::textColourId, theme::textDim());
    addAndMakeVisible (subtitleLabel);

    // Table
    table.setColour (juce::ListBox::backgroundColourId, theme::surface());
    table.setColour (juce::ListBox::outlineColourId,    theme::border());
    table.setOutlineThickness (1);
    table.setRowHeight (26);
    table.setMultipleSelectionEnabled (false);

    auto& hdr = table.getHeader();
    hdr.addColumn ("Articulation",   find_ranges_dialog_detail::kColName,         210, 120, 400);
    hdr.addColumn ("Type",           find_ranges_dialog_detail::kColType,          72,  60, 100);
    hdr.addColumn ("Current Range",  find_ranges_dialog_detail::kColCurrentRange, 145, 110, 220);
    hdr.addColumn ("Detected Range", find_ranges_dialog_detail::kColNewRange,     180, 130, 320);
    hdr.setStretchToFitActive (true);
    addAndMakeVisible (table);

    // Step selector
    stepLabel.setText ("Step:", juce::dontSendNotification);
    stepLabel.setFont (juce::FontOptions (12.5f));
    stepLabel.setColour (juce::Label::textColourId, theme::textDim());
    addAndMakeVisible (stepLabel);

    stepBox.addItem ("Keep existing",               find_ranges_dialog_detail::kStepKeepExistingId);
    stepBox.addItem (app::utf8 (u8"Auto (4–7 semi)"), find_ranges_dialog_detail::kStepAutoId);
    for (int s = 1; s <= 12; ++s)
        stepBox.addItem (juce::String (s) + (s == 1 ? " semitone" : " semitones"), s);
    stepBox.setSelectedId (find_ranges_dialog_detail::kStepKeepExistingId, juce::dontSendNotification);
    stepBox.setTooltip (app::utf8 (
        u8"Keep each articulation's existing step size, let the range prober pick automatically (4–7 semitones), "
        u8"or apply a fixed semitone step to all updated articulations."));
    stepBox.onChange = [this] { table.repaint(); };
    addAndMakeVisible (stepBox);

    // Mute output toggle
    const bool hasPlugin = (firstLoadedPluginId() != 0);
    muteOutputToggle.setToggleState (true, juce::dontSendNotification);
    muteOutputToggle.setTooltip ("Mute live audio output while probing ranges so probing stays silent.");
    muteOutputToggle.setColour (juce::ToggleButton::textColourId, theme::text());
    muteOutputToggle.onClick = [this]
    {
        if (running && manager != nullptr)
        {
            if (muteOutputToggle.getToggleState())
            {
                if (! mutedByUs)
                {
                    wasLiveOutputMuted = manager->isLiveOutputMuted();
                    mutedByUs          = true;
                }
                manager->setLiveOutputMuted (true);
            }
            else
            {
                restoreLiveMuteIfNeeded();
            }
        }
    };
    addAndMakeVisible (muteOutputToggle);

    // Progress & footer
    progressBar.setPercentageDisplay (true);
    addAndMakeVisible (progressBar);

    statusLabel.setFont (juce::FontOptions (12.0f));
    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setText (
        hasPlugin
            ? (rows.empty() ? juce::String ("No articulations to probe.")
                            : juce::String ("Ready to probe."))
            : app::utf8 (u8"No plugin loaded — load an instrument on the Configure tab first."),
        juce::dontSendNotification);
    addAndMakeVisible (statusLabel);

    probeButton.onClick = [this] { beginAsyncProbe(); };
    cancelButton.onClick = [this]
    {
        if (running)
        {
            cancelFlag.store (true, std::memory_order_release);
            statusLabel.setText (app::utf8 (u8"Cancelling…"), juce::dontSendNotification);
            cancelButton.setEnabled (false);
        }
        else
        {
            closeModal();
        }
    };
    saveButton.onClick = [this]
    {
        if (running)
            return;
        commitToDisk();
        closeModal();
    };

    addAndMakeVisible (probeButton);
    addAndMakeVisible (cancelButton);
    addAndMakeVisible (saveButton);

    updateControlStates();
    table.updateContent();

    setSize (640, 480);

    if (autoStart && hasPlugin && ! rows.empty())
    {
        juce::Component::SafePointer<FindRangesDialog> safeSelf (this);
        juce::MessageManager::callAsync ([safeSelf]
        {
            if (safeSelf != nullptr && ! safeSelf->running)
                safeSelf->beginAsyncProbe();
        });
    }
}

FindRangesDialog::~FindRangesDialog()
{
    cancelFlag.store (true, std::memory_order_release);
    restoreLiveMuteIfNeeded();
}

// ── Layout & paint ───────────────────────────────────────────────────────────

void FindRangesDialog::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg());
}

void FindRangesDialog::resized()
{
    auto b = getLocalBounds().reduced (14);

    titleLabel.setBounds (b.removeFromTop (22));
    b.removeFromTop (2);
    subtitleLabel.setBounds (b.removeFromTop (18));
    b.removeFromTop (10);

    // Bottom footer
    auto footerRow = b.removeFromBottom (32);
    b.removeFromBottom (8);
    progressBar.setBounds (b.removeFromBottom (18));
    b.removeFromBottom (10);

    // Options row above progress bar
    auto optRow = b.removeFromBottom (26);
    b.removeFromBottom (10);

    stepLabel.setBounds (optRow.removeFromLeft (42));
    stepBox  .setBounds (optRow.removeFromLeft (160));
    optRow.removeFromLeft (16);
    muteOutputToggle.setBounds (optRow.removeFromLeft (130));

    saveButton  .setBounds (footerRow.removeFromRight (90));
    footerRow.removeFromRight (8);
    cancelButton.setBounds (footerRow.removeFromRight (90));
    footerRow.removeFromRight (8);
    probeButton .setBounds (footerRow.removeFromRight (100));
    footerRow.removeFromRight (10);
    statusLabel .setBounds (footerRow);

    table.setBounds (b);
}

// ── TableListBoxModel ────────────────────────────────────────────────────────

int FindRangesDialog::getNumRows()
{
    return static_cast<int> (rows.size());
}

void FindRangesDialog::paintRowBackground (juce::Graphics& g, int row,
                                           int /*w*/, int /*h*/, bool selected)
{
    if (selected)
        g.fillAll (theme::surfaceHi());
    else if ((row % 2) == 1)
        g.fillAll (theme::surface().brighter (0.04f));
    else
        g.fillAll (theme::surface());
}

void FindRangesDialog::paintCell (juce::Graphics& g, int row, int columnId,
                                  int width, int height, bool /*selected*/)
{
    if (row < 0 || row >= static_cast<int> (rows.size()))
        return;

    const auto& r = rows[static_cast<std::size_t> (row)];
    g.setFont (juce::FontOptions (12.5f));

    if (columnId == find_ranges_dialog_detail::kColName)
    {
        g.setColour (theme::text());
        const auto name = r.art.name.empty()
                              ? r.file.getFileNameWithoutExtension()
                              : juce::String (r.art.name);
        g.drawText (name, 6, 0, width - 10, height,
                    juce::Justification::centredLeft, true);
    }
    else if (columnId == find_ranges_dialog_detail::kColType)
    {
        g.setColour (theme::textDim());
        g.drawText (find_ranges_dialog_detail::typeLabel (r.art.type), 6, 0, width - 10, height,
                    juce::Justification::centredLeft, true);
    }
    else if (columnId == find_ranges_dialog_detail::kColCurrentRange)
    {
        g.setColour (theme::textDim());
        g.drawText (r.currentRangeText, 6, 0, width - 10, height,
                    juce::Justification::centredLeft, true);
    }
    else if (columnId == find_ranges_dialog_detail::kColNewRange)
    {
        juce::String text = r.status;
        if (r.found)
        {
            schemas::PlayableRange preview = r.newRange;
            preview.step = resolveStepForRow (r);
            text = find_ranges_dialog_detail::formatRange (preview);
            if (r.detectedTrill)
                text += " (2-note trill)";
            g.setColour (theme::success());
        }
        else if (r.status.startsWith ("Error") || r.status.startsWith ("No sound"))
        {
            g.setColour (juce::Colour (0xffe0a458));
        }
        else if (r.status.startsWith ("Probing"))
        {
            g.setColour (theme::accent());
        }
        else
        {
            g.setColour (theme::textDim());
        }
        g.drawText (text, 6, 0, width - 10, height,
                    juce::Justification::centredLeft, true);
    }
}

// ── Setup & helpers ──────────────────────────────────────────────────────────

void FindRangesDialog::loadProjectArticulations()
{
    rows.clear();
    keyswitchNotes.clear();

    project.refresh();
    const auto files = project.articulationFiles();
    rows.reserve (files.size());

    for (const auto& f : files)
    {
        Row row;
        row.file = f;
        try
        {
            row.art              = pages::ArticulationFormIo::load (f);
            row.loaded           = true;
            row.currentRangeText = find_ranges_dialog_detail::formatRange (row.art.range);

            for (const auto& ev : row.art.prefix.events)
            {
                if (const auto* n = std::get_if<schemas::NoteEvent> (&ev))
                    keyswitchNotes.insert (n->note);
            }
        }
        catch (const std::exception& e)
        {
            row.art.name         = f.getFileNameWithoutExtension().toStdString();
            row.loaded           = false;
            row.currentRangeText = app::utf8 (u8"—");
            row.status           = juce::String ("Error: ") + e.what();
        }
        rows.push_back (std::move (row));
    }
}

std::uint32_t FindRangesDialog::firstLoadedPluginId() const
{
    if (manager == nullptr)
        return 0u;
    const auto ids = manager->getPluginIds();
    return ids.empty() ? 0u : ids.front();
}

int FindRangesDialog::getFoundCount() const noexcept
{
    int n = 0;
    for (const auto& r : rows)
        if (r.found)
            ++n;
    return n;
}

void FindRangesDialog::setStepMode (int stepSemitones)
{
    if (stepSemitones == 0)
        stepBox.setSelectedId (find_ranges_dialog_detail::kStepKeepExistingId, juce::dontSendNotification);
    else if (stepSemitones < 0)
        stepBox.setSelectedId (find_ranges_dialog_detail::kStepAutoId, juce::dontSendNotification);
    else
        stepBox.setSelectedId (std::clamp (stepSemitones, 1, 12), juce::dontSendNotification);
}

int FindRangesDialog::resolveStepForRow (const Row& row) const noexcept
{
    const int id = stepBox.getSelectedId();
    if (id == find_ranges_dialog_detail::kStepKeepExistingId)
        return std::max (1, row.art.range.step);
    if (id == find_ranges_dialog_detail::kStepAutoId || id <= 0)
        return std::max (1, row.newRange.step);
    return id;
}

void FindRangesDialog::updateControlStates()
{
    const bool hasPlugin = (firstLoadedPluginId() != 0);
    const bool canEdit   = ! running;

    stepBox         .setEnabled (canEdit);
    muteOutputToggle.setEnabled (hasPlugin);
    probeButton     .setEnabled (canEdit && hasPlugin && ! rows.empty());
    cancelButton    .setEnabled (! running || ! cancelFlag.load (std::memory_order_acquire));
    saveButton      .setEnabled (canEdit && getFoundCount() > 0);
}

// ── Probing execution ────────────────────────────────────────────────────────

bool FindRangesDialog::probeOneRow (std::size_t rowIdx, std::uint32_t pluginId)
{
    if (rowIdx >= rows.size())
        return false;

    auto& row = rows[rowIdx];
    row.probed        = true;
    row.found         = false;
    row.detectedTrill = false;

    if (! row.loaded)
        return false;

    if (manager == nullptr || pluginId == 0)
    {
        row.status = "Error: no plugin loaded";
        return false;
    }

    try
    {
        measure::RangeProber::Options opts;
        opts.sampleRate    = static_cast<int> (manager->getCurrentSampleRate());
        opts.blockSize     = std::max (64, manager->getCurrentBlockSize());
        opts.excludedNotes = keyswitchNotes;
        opts.cancelFlag    = &cancelFlag;

        auto r = measure::RangeProber::probe (*manager, pluginId, row.art, opts);
        if (r.cancelled)
            return false;

        if (! r.found && row.art.type != schemas::ArticulationType::Trill)
        {
            // Fallback: some patches (e.g. CSS Trill / Legato Trill) stay
            // silent on a single note and only sound when two notes are
            // pressed in quick succession.
            auto trillProbeArt = row.art;
            trillProbeArt.type = schemas::ArticulationType::Trill;
            const auto trillRes = measure::RangeProber::probe (*manager, pluginId, trillProbeArt, opts);
            if (trillRes.cancelled)
                return false;
            if (trillRes.found)
            {
                // Re-verify single-note silence in case the first probe ran while
                // the sampler was still asynchronously preloading samples.
                const auto singleRetry = measure::RangeProber::probe (*manager, pluginId, row.art, opts);
                if (singleRetry.cancelled)
                    return false;
                if (singleRetry.found)
                {
                    r = singleRetry;
                }
                else
                {
                    r                 = trillRes;
                    row.detectedTrill = true;
                }
            }
        }

        if (r.found)
        {
            row.found             = true;
            row.newRange          = schemas::PlayableRange { r.low, r.high, r.step };
            row.newSoundingOffset = r.soundingOffsetSemitones;
            row.status            = find_ranges_dialog_detail::formatRange (row.newRange);
            if (r.soundingOffsetSemitones != 0)
            {
                row.status += " (" + juce::String (r.soundingOffsetSemitones > 0 ? "+" : "")
                              + juce::String (r.soundingOffsetSemitones) + " st)";
            }
            return true;
        }

        row.status = "No sound detected";
        return false;
    }
    catch (const std::exception& e)
    {
        row.status = juce::String ("Error: ") + e.what();
        return false;
    }
}

void FindRangesDialog::probeSynchronously()
{
    cancelFlag.store (false, std::memory_order_release);
    const auto pluginId = firstLoadedPluginId();
    foundCount          = 0;
    silentCount         = 0;
    errorCount          = 0;

    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        if (probeOneRow (i, pluginId))
            ++foundCount;
        else if (rows[i].status.startsWith ("Error"))
            ++errorCount;
        else
            ++silentCount;
    }
    updateControlStates();
}

void FindRangesDialog::commitToDisk()
{
    int savedCount = 0;
    for (const auto& row : rows)
    {
        if (! row.found || ! row.loaded)
            continue;

        auto updated  = row.art;
        updated.range = schemas::PlayableRange {
            row.newRange.low,
            row.newRange.high,
            resolveStepForRow (row)
        };
        updated.soundingOffsetSemitones = row.newSoundingOffset;
        if (row.detectedTrill && updated.type != schemas::ArticulationType::Trill)
        {
            updated.type = schemas::ArticulationType::Trill;
            if (! updated.legato.has_value())
            {
                schemas::LegatoConfig lc;
                lc.holdFirstMs = 15;
                lc.intervals   = { 2 };
                lc.directions  = { schemas::LegatoDirection::Up };
                updated.legato = lc;
            }
        }

        try
        {
            pages::ArticulationFormIo::save (row.file, updated);
            ++savedCount;
        }
        catch (...) {}
    }

    if (savedCount > 0)
    {
        project::ProjectIO::save (project);
        if (onSaved)
            onSaved();
    }
}

void FindRangesDialog::beginAsyncProbe()
{
    if (running || rows.empty())
        return;

    activePluginId = firstLoadedPluginId();
    if (activePluginId == 0)
    {
        statusLabel.setText (app::utf8 (u8"No plugin loaded — load an instrument on the Configure tab first."),
                             juce::dontSendNotification);
        return;
    }

    for (auto& r : rows)
    {
        r.probed        = false;
        r.found         = false;
        r.detectedTrill = false;
        if (r.loaded)
            r.status.clear();
    }

    running       = true;
    cancelFlag.store (false, std::memory_order_release);
    cursor        = 0;
    foundCount    = 0;
    silentCount   = 0;
    errorCount    = 0;
    progressValue = 0.0;

    if (manager != nullptr && muteOutputToggle.getToggleState())
    {
        wasLiveOutputMuted = manager->isLiveOutputMuted();
        manager->setLiveOutputMuted (true);
        mutedByUs = true;
    }

    updateControlStates();
    table.repaint();

    runNextAsyncStep();
}

void FindRangesDialog::runNextAsyncStep()
{
    if (cancelFlag.load (std::memory_order_acquire))
    {
        finishProbe (/*cancelled*/ true);
        return;
    }

    if (cursor >= rows.size())
    {
        finishProbe (/*cancelled*/ false);
        return;
    }

    const auto rowIdx = cursor;
    rows[rowIdx].status = app::utf8 (u8"Probing…");
    const auto name = rows[rowIdx].art.name.empty()
                          ? rows[rowIdx].file.getFileNameWithoutExtension()
                          : juce::String (rows[rowIdx].art.name);
    statusLabel.setText (
        juce::String ("Probing ") + juce::String (cursor + 1)
            + " / " + juce::String (rows.size()) + ": " + name,
        juce::dontSendNotification);
    table.scrollToEnsureRowIsOnscreen (static_cast<int> (rowIdx));
    table.repaint();

    juce::Component::SafePointer<FindRangesDialog> safeSelf (this);
    juce::MessageManager::callAsync ([safeSelf, rowIdx]
    {
        if (safeSelf == nullptr)
            return;

        if (safeSelf->cancelFlag.load (std::memory_order_acquire))
        {
            safeSelf->finishProbe (/*cancelled*/ true);
            return;
        }

        if (safeSelf->probeOneRow (rowIdx, safeSelf->activePluginId))
            ++safeSelf->foundCount;
        else if (! safeSelf->cancelFlag.load (std::memory_order_acquire))
        {
            if (safeSelf->rows[rowIdx].status.startsWith ("Error"))
                ++safeSelf->errorCount;
            else
                ++safeSelf->silentCount;
        }

        ++safeSelf->cursor;
        safeSelf->progressValue = static_cast<double> (safeSelf->cursor)
                                  / static_cast<double> (std::max<std::size_t> (1, safeSelf->rows.size()));
        safeSelf->table.repaint();

        safeSelf->runNextAsyncStep();
    });
}

void FindRangesDialog::finishProbe (bool cancelled)
{
    restoreLiveMuteIfNeeded();
    running = false;
    if (! cancelled)
        progressValue = 1.0;

    juce::String msg;
    if (cancelled)
    {
        msg = app::utf8 (u8"Cancelled — no articulations were modified.");
    }
    else
    {
        msg = "Found ranges for " + juce::String (foundCount)
              + " / " + juce::String (rows.size()) + " articulation"
              + (rows.size() == 1 ? "" : "s");
        if (silentCount > 0)
            msg += " (" + juce::String (silentCount) + " silent)";
        if (errorCount > 0)
            msg += " (" + juce::String (errorCount) + " error" + (errorCount == 1 ? "" : "s") + ")";
        msg += (foundCount > 0) ? ". Click Save to apply." : ".";
    }
    statusLabel.setText (msg, juce::dontSendNotification);

    updateControlStates();
    table.repaint();
}

void FindRangesDialog::restoreLiveMuteIfNeeded()
{
    if (mutedByUs && manager != nullptr)
    {
        if (activePluginId != 0 && manager->getPluginInstance (activePluginId) != nullptr)
        {
            try
            {
                measure::OfflineRenderer::FlushOptions flushOpts;
                flushOpts.sampleRate    = manager->getCurrentSampleRate();
                flushOpts.blockSize     = std::max (64, manager->getCurrentBlockSize());
                flushOpts.numChannels   = std::min (
                    2, std::max (1, manager->getPluginInstance (activePluginId)->getTotalNumOutputChannels()));
                flushOpts.thresholdDbfs = -65.0f;
                flushOpts.holdMs        = 20.0;
                flushOpts.maxFlushMs    = 500.0;
                measure::OfflineRenderer::flushTail (*manager, activePluginId, flushOpts);
            }
            catch (...) {}
        }
        manager->setLiveOutputMuted (wasLiveOutputMuted);
        mutedByUs = false;
    }
}

void FindRangesDialog::closeModal()
{
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState (0);
}

}  // namespace vstdelayest::ui::widgets
