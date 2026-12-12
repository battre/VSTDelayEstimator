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
#include "AnalyzePage.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ArticulationFormIo.h"

#include "../PageCommon.h"
#include "../../analysis/Aggregate.h"
#include "../../analysis/HtmlReport.h"
#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../io/YamlIO.h"
#include "../../analysis/YinPitchDetector.h"
#include "../../measure/Cell.h"
#include "../../measure/LegatoOnsetDetector.h"
#include "../../measure/OnsetDetector.h"
#include "../../measure/Strategies.h"
#include "../../schemas/Manifest.h"

namespace vstdelayest::ui::pages
{

using common::styleField;
using common::styleHeader;

namespace
{

constexpr int kColName       = 1;
constexpr int kColType       = 2;
constexpr int kColVelocity   = 3;
constexpr int kColCc1        = 4;
constexpr int kColCc11       = 5;
constexpr int kColNote       = 6;
constexpr int kColDir        = 7;
constexpr int kColN          = 8;
constexpr int kColMedian     = 9;
constexpr int kColIqr        = 10;
constexpr int kColCi95       = 11;
constexpr int kColRec        = 12;
constexpr int kColManualAvg  = 13;
constexpr int kColManualN    = 14;
constexpr int kColNotes      = 15;

// ── Schema → measure-detector config translators ───────────────────────────
//
// Used by the Run-analysis staleness path so the same article-form
// settings the user typed get fed straight into the detectors when
// re-running cached audio.  Mirror the translations the measurement
// pipeline does in `Strategies.cpp::extract` at measure time.
measure::OnsetDetectorConfig toOnsetCfg (const schemas::ShortOnsetConfig& s)
{
    measure::OnsetDetectorConfig c;
    c.absoluteDbfs              = s.absoluteDbfs;
    c.peakRelativeDbBelowPeak   = s.peakRelativeDbBelowPeak;
    c.rmsWindowMs               = s.rmsWindowMs;
    c.rmsHopMs                  = s.rmsHopMs;
    c.rmsRiseRatio              = s.rmsRiseRatio;
    c.rmsDtPeakFraction         = s.rmsDtPeakFraction;
    c.rmsPeakFloorDb            = s.rmsPeakFloorDb;
    c.spectralFftSize           = s.spectralFftSize;
    c.spectralHopSize           = s.spectralHopSize;
    c.spectralFluxRiseFactor    = s.spectralFluxRiseFactor;
    c.hfcRiseFactor             = s.hfcRiseFactor;
    c.highPassCutoffHz          = s.highPassCutoffHz;
    return c;
}

measure::LegatoOnsetDetectorConfig toLegatoCfg (const schemas::LegatoOnsetConfig& s)
{
    measure::LegatoOnsetDetectorConfig c;
    c.pitchConfidence         = s.pitchConfidence;
    c.arrivalCentsTolerance   = s.arrivalCentsTolerance;
    c.arrivalSustainMs        = s.arrivalSustainMs;
    c.departureCentsTolerance = s.departureCentsTolerance;
    c.slopeDtPeakFraction     = s.slopeDtPeakFraction;
    c.spectralFftSize         = s.spectralFftSize;
    c.spectralHopSize         = s.spectralHopSize;
    c.numHarmonics            = s.numHarmonics;
    c.bandwidthCents          = s.bandwidthCents;
    c.fluxDtPeakFraction      = s.fluxDtPeakFraction;
    c.balanceThreshold        = s.balanceThreshold;
    return c;
}

measure::SustainOnsetDetectorConfig toSustainCfg (const schemas::SustainOnsetConfig& s)
{
    measure::SustainOnsetDetectorConfig c;
    c.rmsWindowMs           = s.rmsWindowMs;
    c.sustainPercent        = s.sustainPercent;
    c.rmsDtPeakFraction     = s.rmsDtPeakFraction;
    c.rmsPeakFloorDb        = s.rmsPeakFloorDb;
    c.pitchConfidence       = s.pitchConfidence;
    c.arrivalCentsTolerance = s.arrivalCentsTolerance;
    c.arrivalSustainMs      = s.arrivalSustainMs;
    c.spectralFftSize       = s.spectralFftSize;
    c.spectralHopSize       = s.spectralHopSize;
    c.fluxDtPeakFraction    = s.fluxDtPeakFraction;
    return c;
}

using measure::ParsedCellId;
using measure::parseCellId;

std::string sanitiseForCellId (const std::string& s)
{
    return measure::sanitiseArticulationKey (s);
}

/** Convert a MIDI note to a display string like "C4" / "F#3". */
juce::String midiNoteName (int n)
{
    return juce::MidiMessage::getMidiNoteName (n,
                                                  /*useSharps*/        true,
                                                  /*includeOctaveNum*/ true,
                                                  /*octaveForMiddleC*/ 4);
}

struct CellMetricsRead
{
    std::optional<double> threshold;
    std::optional<double> peak;
    std::optional<double> ninetyPct;
    std::optional<double> pitch;
    /** Onset-detector results keyed by detector name (e.g.
     *  "rms_derivative", "spectral_flux", …). */
    std::map<std::string, double> onsetByDetector;
    /** Legato-onset-detector results keyed by detector name (e.g.
     *  "pitch_slope_peak", "pitch_arrival", …). */
    std::map<std::string, double> legatoOnsetByDetector;
    /** Sustain-onset-detector results keyed by detector name (e.g.
     *  "rms_derivative_peak", "percent_of_sustain", …). */
    std::map<std::string, double> sustainOnsetByDetector;
    /** Sustain level (dBFS), reused by the PercentOfSustain detector
     *  during live recompute on slider drags. */
    std::optional<double> sustainLevelDbfs;
    /** Peak amplitude across the whole rendered cell (dBFS).  When
     *  absent the cell pre-dates this field — treat as "unknown" and
     *  let the metric-based filtering decide.  When present and very
     *  low (silent / out-of-range), the cell is dropped from medians
     *  so empty recordings can't skew the recommendation. */
    std::optional<double> peakDbfs;
    std::optional<double> timeToSilenceMs;
    std::optional<double> postAttackPitchConfidence;

    /** Snapshot of the detector config that produced this cell's
     *  `*_onset_ms` map.  Run analysis compares this against the
     *  articulation's current YAML config and re-runs the detectors
     *  only when they differ.  The Pipeline always emits these blocks
     *  at measure time; a YAML missing the field implicitly compares
     *  as default-config (== article's defaults → no re-run). */
    schemas::ShortOnsetConfig   shortOnsetConfigSnapshot   {};
    schemas::SustainOnsetConfig sustainOnsetConfigSnapshot {};
    schemas::LegatoOnsetConfig  legatoOnsetConfigSnapshot  {};
    /** Hand-set anchor in ms-since-cell-anchor.  None when the user
     *  hasn't dropped a manual marker on this cell yet. */
    std::optional<double> manualAnchorMs;
    /** Legato-only: hand-set anchor for Note 1 (attack) in ms-since-note-1-on. */
    std::optional<double> manualAttackAnchorMs;
};

std::optional<CellMetricsRead> readFeatures (const juce::File& f)
{
    try
    {
        auto root = io::YamlIO::load (f);
        auto m = root["metrics"];
        if (! m)
            return std::nullopt;
        CellMetricsRead r;
        if (m["time_to_threshold_ms"])     r.threshold = m["time_to_threshold_ms"].as<double>();
        if (m["time_to_peak_ms"])          r.peak      = m["time_to_peak_ms"].as<double>();
        if (m["time_to_90pct_sustain_ms"]) r.ninetyPct = m["time_to_90pct_sustain_ms"].as<double>();
        if (m["time_to_pitch_arrival_ms"]) r.pitch     = m["time_to_pitch_arrival_ms"].as<double>();
        if (auto onset = m["onset_ms"]; onset && onset.IsMap())
        {
            for (auto it = onset.begin(); it != onset.end(); ++it)
                r.onsetByDetector.emplace (
                    it->first.as<std::string>(), it->second.as<double>());
        }
        if (auto legato = m["legato_onset_ms"]; legato && legato.IsMap())
        {
            for (auto it = legato.begin(); it != legato.end(); ++it)
                r.legatoOnsetByDetector.emplace (
                    it->first.as<std::string>(), it->second.as<double>());
        }
        if (auto sustain = m["sustain_onset_ms"]; sustain && sustain.IsMap())
        {
            for (auto it = sustain.begin(); it != sustain.end(); ++it)
                r.sustainOnsetByDetector.emplace (
                    it->first.as<std::string>(), it->second.as<double>());
        }
        if (m["sustain_level_dbfs"])
            r.sustainLevelDbfs = m["sustain_level_dbfs"].as<double>();
        if (m["peak_dbfs"])
            r.peakDbfs = m["peak_dbfs"].as<double>();
        if (m["time_to_silence_ms"])
            r.timeToSilenceMs = m["time_to_silence_ms"].as<double>();
        if (m["post_attack_pitch_confidence"])
            r.postAttackPitchConfidence = m["post_attack_pitch_confidence"].as<double>();
        if (m["short_onset_config"])
            r.shortOnsetConfigSnapshot
                = m["short_onset_config"].as<schemas::ShortOnsetConfig>();
        if (m["sustain_onset_config"])
            r.sustainOnsetConfigSnapshot
                = m["sustain_onset_config"].as<schemas::SustainOnsetConfig>();
        if (m["legato_onset_config"])
            r.legatoOnsetConfigSnapshot
                = m["legato_onset_config"].as<schemas::LegatoOnsetConfig>();
        // manual_anchor_ms lives at the root of features.yaml, not under
        // `metrics`, because it's user-supplied, not measured.
        if (root["manual_anchor_ms"])
            r.manualAnchorMs = root["manual_anchor_ms"].as<double>();
        if (root["manual_attack_anchor_ms"])
            r.manualAttackAnchorMs = root["manual_attack_anchor_ms"].as<double>();
        return r;
    }
    catch (...)
    {
        return std::nullopt;
    }
}

/** Pick the headline metric for an articulation type per PRD policy.
 *
 *  For Short cells the choice depends on which detector the user (or
 *  the articulation's saved preference) wants: the AnalyzePage threads
 *  the active detector name in through @a shortDetectorOverride.  Empty
 *  string falls back to the articulation's saved `shortOnset.kind` (or
 *  rms_derivative when absent).  Legacy runs without an `onset_ms` map
 *  fall back to peak / threshold so existing measurements still
 *  produce a number. */
std::optional<double> pickPrimaryMetric (const schemas::Articulation& art,
                                            const CellMetricsRead&        m,
                                            const std::string&            shortDetectorOverride,
                                            const std::string&            legatoDetectorOverride,
                                            const std::string&            sustainDetectorOverride)
{
    using T = schemas::ArticulationType;
    switch (art.type)
    {
        case T::Short:
        {
            std::string kindName = shortDetectorOverride;
            if (kindName.empty())
                kindName = art.shortOnset.has_value() ? art.shortOnset->kind
                                                          : std::string (schemas::kDefaultShortOnsetDetector);
            if (auto it = m.onsetByDetector.find (kindName); it != m.onsetByDetector.end())
                return it->second;
            // Legacy fallback chain.  `time_to_peak_ms` returns the first
            // sample of the search window when the audio is silent (the
            // peak-finder initialises bestAbs to -1, so any 0-valued
            // sample "wins"), so a `peak` value with no `threshold`
            // crossing means the cell never produced an audible signal —
            // typically a note out of the patch's range.  Refuse to feed
            // that 0 into the median.
            if (m.peak.has_value() && m.threshold.has_value())
                return m.peak;
            return m.threshold;
        }
        case T::Sustain:
        case T::Trill:
        case T::FromPrefix:
        {
            std::string kindName = sustainDetectorOverride;
            if (kindName.empty())
                kindName = art.sustainOnset.has_value() ? art.sustainOnset->kind
                                                            : std::string (schemas::kDefaultSustainOnsetDetector);
            if (auto it = m.sustainOnsetByDetector.find (kindName);
                it != m.sustainOnsetByDetector.end())
                return it->second;
            // Legacy fallback: 90 % RMS sustain (existing behaviour).
            return m.ninetyPct;
        }
        case T::Legato:
        {
            std::string kindName = legatoDetectorOverride;
            if (kindName.empty())
                kindName = art.legatoOnset.has_value() ? art.legatoOnset->kind
                                                            : std::string (schemas::kDefaultLegatoOnsetDetector);
            if (auto it = m.legatoOnsetByDetector.find (kindName);
                it != m.legatoOnsetByDetector.end())
                return it->second;
            // Legacy fallback: max(90 % RMS, pitch arrival).
            if (m.ninetyPct.has_value() && m.pitch.has_value())
                return std::max (*m.ninetyPct, *m.pitch);
            if (m.ninetyPct.has_value()) return m.ninetyPct;
            return m.pitch;
        }
    }
    return std::nullopt;
}

/** Pick the Legato Note-1 (attack) metric from `m.sustainOnsetByDetector`. */
std::optional<double> pickLegatoAttackMetric (const schemas::Articulation& art,
                                              const CellMetricsRead&       m,
                                              const std::string&           sustainDetectorOverride)
{
    std::string kindName = sustainDetectorOverride;
    if (kindName.empty())
        kindName = art.sustainOnset.has_value() ? art.sustainOnset->kind
                                                : std::string (schemas::kDefaultSustainOnsetDetector);
    if (const auto it = m.sustainOnsetByDetector.find (kindName);
        it != m.sustainOnsetByDetector.end())
        return it->second;
    return std::nullopt;
}

}  // namespace

// ── Construction / layout ───────────────────────────────────────────────────

AnalyzePage::AnalyzePage (project::Project&            p,
                          hosting::PreviewAudioPlayer* player)
    : project (p), previewPlayer (player)
{
    // Scrollable wrap — every control lives inside `contentHolder`,
    // which the viewport scrolls.  AnalyzePage itself owns the
    // viewport and just sets its bounds to the full page area in
    // resized().
    addAndMakeVisible (scrollViewport);
    scrollViewport.setScrollBarsShown (true, false);  // vertical only
    scrollViewport.setViewedComponent (&contentHolder, /*deleteWhenNoLongerNeeded*/ false);

    styleField (runDirLabel, "Run dir");
    contentHolder.addAndMakeVisible (runDirLabel);
    contentHolder.addAndMakeVisible (runDirEditor);
    runDirEditor.onTextChange = [this] { refreshState(); };

    browseButton.onClick      = [this] { browseRunDir(); };
    reloadButton.onClick      = [this] { reload(); };
    runAnalysisButton.onClick = [this] { runAnalysis(); };
    exportReportButton.setButtonText (app::utf8 (u8"Export Report…"));
    exportReportButton.setTooltip (
        "Export a self-contained HTML analysis report with overview charts and per-articulation drilldowns.");
    exportReportButton.onClick = [this] { exportHtmlReport(); };
    inspectButton.onClick     = [this] { openInspectorForSelectedRow(); };
    contentHolder.addAndMakeVisible (browseButton);
    contentHolder.addAndMakeVisible (reloadButton);
    contentHolder.addAndMakeVisible (runAnalysisButton);
    contentHolder.addAndMakeVisible (exportReportButton);
    contentHolder.addAndMakeVisible (inspectButton);

    statusLabel.setColour (juce::Label::textColourId, theme::textDim());
    statusLabel.setFont (juce::FontOptions (12.0f));
    contentHolder.addAndMakeVisible (statusLabel);

    // "Newer measurement available" banner.  Hidden by default; shown
    // by refreshState() when the project's last_run_dir doesn't match
    // what's in the editor.
    newerRunLabel.setColour (juce::Label::textColourId, theme::accent());
    newerRunLabel.setFont (juce::FontOptions (12.0f).withStyle ("Bold"));
    newerRunLabel.setJustificationType (juce::Justification::centredLeft);
    contentHolder.addChildComponent (newerRunLabel);
    useLatestRunButton.onClick = [this] { loadLatestRun(); };
    contentHolder.addChildComponent (useLatestRunButton);

    overrideStatusLabel.setColour (juce::Label::textColourId, theme::accent());
    overrideStatusLabel.setFont (juce::FontOptions (12.0f).withStyle ("Italic"));
    overrideStatusLabel.setJustificationType (juce::Justification::centredLeft);
    contentHolder.addChildComponent (overrideStatusLabel);

    progressBar = std::make_unique<juce::ProgressBar> (progressFraction);
    contentHolder.addChildComponent (*progressBar);   // hidden until reload is running
    progressLabel.setColour (juce::Label::textColourId, theme::textDim());
    progressLabel.setFont (juce::FontOptions (11.0f));
    contentHolder.addChildComponent (progressLabel);

    styleField (splitLabel, "Split by");
    contentHolder.addAndMakeVisible (splitLabel);
    for (auto* t : { &splitByVelocityToggle, &splitByPitchToggle, &splitByDirectionToggle,
                       &splitByCc1Toggle, &splitByCc11Toggle })
    {
        t->setColour (juce::ToggleButton::textColourId, theme::textDim());
        t->onClick = [this] { reload(); };
        contentHolder.addAndMakeVisible (*t);
    }

    // Detector pickers: same widget the ArticulationsPage uses, just
    // configured with an "Articulation default" entry so the run-level
    // override here can leave per-row defaults alone.
    //
    // Picker / slider changes do NOT auto-trigger a reload (per user
    // request).  They update the status hint instead, and the user
    // chooses between *Reload* (re-applies page overrides in-memory,
    // no disk write) and *Run analysis* (uses article configs from
    // disk to re-run + persist stale cells, then writes
    // recommendations).
    styleField (onsetDetectorLabel,  "Short onset");
    contentHolder.addAndMakeVisible (onsetDetectorLabel);
    contentHolder.addAndMakeVisible (onsetPicker);
    onsetPicker.onChanged     = [this] { refreshOverrideStatus(); };
    onsetPicker.onSizeChanged = [this] { resized(); };

    styleField (legatoDetectorLabel, "Legato onset");
    contentHolder.addAndMakeVisible (legatoDetectorLabel);
    contentHolder.addAndMakeVisible (legatoPicker);
    legatoPicker.onChanged     = [this] { refreshOverrideStatus(); };
    legatoPicker.onSizeChanged = [this] { resized(); };

    styleField (sustainDetectorLabel, "Sustain onset");
    contentHolder.addAndMakeVisible (sustainDetectorLabel);
    contentHolder.addAndMakeVisible (sustainPicker);
    sustainPicker.onChanged     = [this] { refreshOverrideStatus(); };
    sustainPicker.onSizeChanged = [this] { resized(); };

    auto& header = table.getHeader();
    header.addColumn ("Articulation",     kColName,     180);
    header.addColumn ("Type",             kColType,      80);
    header.addColumn ("Vel",              kColVelocity,  60);
    header.addColumn ("CC1",              kColCc1,       60);
    header.addColumn ("CC11",             kColCc11,      60);
    header.addColumn ("Note",             kColNote,      70);
    header.addColumn ("Dir",              kColDir,       60);
    header.addColumn ("N",                kColN,         50);
    header.addColumn ("Median (ms)",      kColMedian,   100);
    header.addColumn ("IQR (ms)",         kColIqr,       90);
    header.addColumn ("95% CI (ms)",      kColCi95,     110);
    header.addColumn ("Recommended (ms)", kColRec,      130);
    header.addColumn ("Manual avg (ms)",  kColManualAvg, 120);
    header.addColumn ("Manual N",         kColManualN,    70);
    header.addColumn ("Notes",            kColNotes,    280);
    header.setSortColumnId (kColName, true);

    table.setColour (juce::ListBox::backgroundColourId, theme::surface());
    table.setHeaderHeight (24);
    table.setRowHeight (22);
    if (auto* vp = table.getViewport())
    {
        // Keep vertical wheel gestures from being remapped to horizontal scroll
        // by JUCE's Viewport when the table fits all rows vertically; forward
        // them to the outer page scrollViewport instead.  Shift+wheel and
        // horizontal trackpad swipes still scroll the table horizontally.
        vp->setScrollBarsShown (/*showVert*/ false, /*showHorz*/ true,
                                /*allowVertWheel*/ true, /*allowHorzWheel*/ true);
        vp->addMouseListener (&tableWheelForwarder, /*wantsNested*/ true);
    }
    contentHolder.addAndMakeVisible (table);

    contentHolder.addAndMakeVisible (log);

    runDirEditor.setText (currentRunDir().getFullPathName(),
                            juce::dontSendNotification);
    refreshState();
    refreshOverrideStatus();
}

std::optional<measure::OnsetDetectorKind> AnalyzePage::currentDetectorKind() const
{
    return onsetPicker.getKind();
}

measure::OnsetDetectorConfig AnalyzePage::currentDetectorConfig() const
{
    return onsetPicker.getParams();
}

std::optional<double> AnalyzePage::recomputeOnsetMs (const CachedCell& cell,
                                                       measure::OnsetDetectorKind kind,
                                                       const measure::OnsetDetectorConfig& cfg)
{
    if (cell.audio.getNumSamples() <= 0 || cell.sampleRate <= 0)
        return std::nullopt;
    // The measurement pipeline writes the WAV starting at `kPreRollMs` of
    // silence before the strategy's note-on; a plugin with `pdcSamples` of
    // internal latency delays its output by `+pdcSamples`, so the strategy's
    // PDC-compensated `reference` for ms-conversion is `noteOnSample + pdcSamples`.
    // Mirror that here so post-hoc results align with the original `time_to_*_ms`
    // values exactly.
    constexpr int kPreRollMs = 100;
    const int noteOnSample = (kPreRollMs * cell.sampleRate) / 1'000;
    const int reference    = noteOnSample + cell.pdcSamples;
    const int searchLen    = std::max (1, cell.audio.getNumSamples() - reference);

    const auto det = measure::makeOnsetDetector (kind, cfg);
    const auto idx = det->findOnset (cell.audio, reference, searchLen, cell.sampleRate);
    if (! idx.has_value())
        return std::nullopt;
    return (static_cast<double> (*idx) - reference) * 1'000.0 / cell.sampleRate;
}

std::optional<measure::LegatoOnsetDetectorKind> AnalyzePage::currentLegatoDetectorKind() const
{
    return legatoPicker.getKind();
}

measure::LegatoOnsetDetectorConfig AnalyzePage::currentLegatoDetectorConfig() const
{
    return legatoPicker.getParams();
}

std::optional<double> AnalyzePage::recomputeLegatoOnsetMs (
    const CachedCell& cell,
    measure::LegatoOnsetDetectorKind kind,
    const measure::LegatoOnsetDetectorConfig& cfg,
    int note1MidiNote, int note2MidiNote)
{
    if (cell.audio.getNumSamples() <= 0 || cell.sampleRate <= 0)
        return std::nullopt;
    if (cell.pitchFrames.empty())
        return std::nullopt;
    constexpr int kPreRollMs = 100;
    // LegatoStrategy holds note 1 for `kLegatoFirstHoldMs` (=1000 ms by
    // default) so the measurement reference (= note 2's PDC-compensated
    // on-time) lands well past the pre-roll.  Pull `hold_first_ms` from
    // the articulation when available; for the analyze tab we don't have
    // it cheaply so default to the same 1000 ms.  Worst case the search
    // window is slightly off — acceptable since the inspector uses the
    // real value.
    constexpr int kLegatoHoldMs = 1'000;
    const int note2OnSample = ((kPreRollMs + kLegatoHoldMs) * cell.sampleRate) / 1'000;
    const int reference     = note2OnSample + cell.pdcSamples;

    const auto det = measure::makeLegatoOnsetDetector (kind, cfg);
    const auto idx = det->findOnset (cell.pitchFrames, cell.audio,
                                        note1MidiNote, note2MidiNote,
                                        reference, cell.sampleRate);
    if (! idx.has_value())
        return std::nullopt;
    return (static_cast<double> (*idx) - reference) * 1'000.0 / cell.sampleRate;
}

std::optional<measure::SustainOnsetDetectorKind> AnalyzePage::currentSustainDetectorKind() const
{
    return sustainPicker.getKind();
}

measure::SustainOnsetDetectorConfig AnalyzePage::currentSustainDetectorConfig() const
{
    return sustainPicker.getParams();
}

std::optional<double> AnalyzePage::recomputeSustainOnsetMs (
    const CachedCell& cell,
    measure::SustainOnsetDetectorKind kind,
    const measure::SustainOnsetDetectorConfig& cfg,
    int midiNote, float sustainLevelDbfs)
{
    if (cell.audio.getNumSamples() <= 0 || cell.sampleRate <= 0)
        return std::nullopt;
    constexpr int kPreRollMs = 100;
    const int noteOnSample = (kPreRollMs * cell.sampleRate) / 1'000;
    const int reference    = noteOnSample + cell.pdcSamples;
    const int searchLen    = std::max (1, cell.audio.getNumSamples() - reference);

    const auto det = measure::makeSustainOnsetDetector (kind, cfg);
    const auto idx = det->findOnset (cell.audio, cell.pitchFrames,
                                        midiNote, reference, searchLen,
                                        cell.sampleRate, sustainLevelDbfs);
    if (! idx.has_value())
        return std::nullopt;
    return (static_cast<double> (*idx) - reference) * 1'000.0 / cell.sampleRate;
}

std::optional<double> AnalyzePage::recomputeLegatoAttackOnsetMs (
    const CachedCell& cell,
    measure::SustainOnsetDetectorKind kind,
    const measure::SustainOnsetDetectorConfig& cfg,
    int note1MidiNote, int holdFirstMs)
{
    if (cell.audio.getNumSamples() <= 0 || cell.sampleRate <= 0)
        return std::nullopt;
    constexpr int kPreRollMs = 100;
    const int note1OnSample = (kPreRollMs * cell.sampleRate) / 1'000;
    const int note2OnSample = ((kPreRollMs + std::max (50, holdFirstMs)) * cell.sampleRate) / 1'000;
    const int reference     = note1OnSample + cell.pdcSamples;
    const int endSample     = std::clamp (note2OnSample + cell.pdcSamples,
                                          reference + 1, cell.audio.getNumSamples());
    if (reference >= cell.audio.getNumSamples())
        return std::nullopt;
    const int searchLen     = std::max (1, endSample - reference);
    const float levelDbfs   = measure::findSustainPlateau (
                                  cell.audio, reference, endSample, cell.sampleRate)
                                  .levelDbfs;

    const auto det = measure::makeSustainOnsetDetector (kind, cfg);
    const auto idx = det->findOnset (cell.audio, cell.pitchFrames,
                                     note1MidiNote, reference, searchLen,
                                     cell.sampleRate, levelDbfs);
    if (! idx.has_value())
        return std::nullopt;
    return (static_cast<double> (*idx) - reference) * 1'000.0 / cell.sampleRate;
}

void AnalyzePage::refreshParamVisibility()
{
    // Picker widgets own their own per-kind visibility; just re-flow.
    resized();
}

void AnalyzePage::refreshOnsetGuideLabel()
{
    // Picker widgets own their guide caption; nothing to do here.
}

void AnalyzePage::paint (juce::Graphics& g) { g.fillAll (theme::bg()); }

void AnalyzePage::resized()
{
    scrollViewport.setBounds (getLocalBounds());
    layoutContent();
}

void AnalyzePage::layoutContent()
{
    // Width available for content = viewport width minus the vertical
    // scrollbar's column.  getMaximumVisibleWidth handles that
    // bookkeeping for us; falls back to the viewport's own width when
    // no scrollbar is showing.
    const int width = std::max (200, scrollViewport.getMaximumVisibleWidth());

    constexpr int kMargin = 16;
    constexpr int kHugePlaceholder = 100'000;  // generous virtual canvas
    auto bounds = juce::Rectangle<int> (0, 0, width, kHugePlaceholder)
                      .reduced (kMargin);
    const int startY = bounds.getY();

    auto row1 = bounds.removeFromTop (32);
    runDirLabel  .setBounds (row1.removeFromLeft (60));
    browseButton .setBounds (row1.removeFromRight (90));
    row1.removeFromRight (8);
    reloadButton .setBounds (row1.removeFromRight (90));
    row1.removeFromRight (8);
    runDirEditor .setBounds (row1);
    bounds.removeFromTop (8);

    // "Newer run available" banner sits right under the run-dir row so the
    // user sees it next to the path it's promoting.  Only takes vertical
    // space when visible.
    if (newerRunLabel.isVisible() || useLatestRunButton.isVisible())
    {
        auto bannerRow = bounds.removeFromTop (28);
        useLatestRunButton.setBounds (bannerRow.removeFromRight (140));
        bannerRow.removeFromRight (8);
        newerRunLabel.setBounds (bannerRow);
        bounds.removeFromTop (4);
    }

    // Detector pickers first — each is a combo + descriptive guide +
    // any per-kind parameter sliders.  Full content width; let
    // getPreferredHeight() decide how tall each block needs to be.
    auto layoutPicker = [&] (juce::Label& label, juce::Component& picker, int height)
    {
        auto row = bounds.removeFromTop (height);
        label.setBounds (row.removeFromLeft (90).withTrimmedTop (4));
        picker.setBounds (row);
        bounds.removeFromTop (8);
    };
    layoutPicker (onsetDetectorLabel,   onsetPicker,   onsetPicker  .getPreferredHeight());
    layoutPicker (legatoDetectorLabel,  legatoPicker,  legatoPicker .getPreferredHeight());
    layoutPicker (sustainDetectorLabel, sustainPicker, sustainPicker.getPreferredHeight());

    if (overrideStatusLabel.isVisible())
    {
        overrideStatusLabel.setBounds (bounds.removeFromTop (20));
        bounds.removeFromTop (4);
    }

    // *Run analysis* and *Export Report…* sit directly under the detector pickers.
    auto runRow = bounds.removeFromTop (32);
    runAnalysisButton.setBounds (runRow.removeFromLeft (140));
    runRow.removeFromLeft (8);
    exportReportButton.setBounds (runRow.removeFromLeft (140));
    bounds.removeFromTop (8);

    auto statusRow = bounds.removeFromTop (22);
    // Progress bar overlays the right end of the status row when a worker
    // is alive (made visible by spawnReloadJob, hidden by applyReloadOutput).
    if (progressBar != nullptr)
        progressBar->setBounds (statusRow.removeFromRight (200));
    progressLabel.setBounds (statusRow.removeFromRight (200));
    statusLabel  .setBounds (statusRow);
    bounds.removeFromTop (8);

    // *View cells* and the *Split by* row hug the top of the table so
    // they look like its own toolbar — the controls that immediately
    // shape what's in the rows below.
    auto viewRow = bounds.removeFromTop (32);
    inspectButton.setBounds (viewRow.removeFromLeft (110));
    bounds.removeFromTop (4);

    auto rowSplit = bounds.removeFromTop (28);
    splitLabel             .setBounds (rowSplit.removeFromLeft (70));
    splitByVelocityToggle  .setBounds (rowSplit.removeFromLeft (100));
    splitByPitchToggle     .setBounds (rowSplit.removeFromLeft (80));
    splitByDirectionToggle .setBounds (rowSplit.removeFromLeft (160));
    splitByCc1Toggle       .setBounds (rowSplit.removeFromLeft (70));
    splitByCc11Toggle      .setBounds (rowSplit.removeFromLeft (70));
    bounds.removeFromTop (8);

    // Table: tall enough to fit every row (no inner scroll) so the
    // outer viewport handles all scrolling.  Always at least 8 rows
    // worth so an empty table still feels like a real surface.
    const int headerH = table.getHeader().getHeight();
    const int rowH    = std::max (16, table.getRowHeight());
    const int desiredRows = std::max (8, getNumRows());
    const int tableHeight = headerH + desiredRows * rowH + 8;
    table.setBounds (bounds.removeFromTop (tableHeight));
    bounds.removeFromTop (12);

    // Log block lives at the very bottom of the scrollable canvas.
    log.setBounds (bounds.removeFromTop (140));

    const int usedY = bounds.getY();
    juce::ignoreUnused (startY);
    contentHolder.setSize (width, usedY + kMargin);
}

void AnalyzePage::visibilityChanged()
{
    if (! isVisible())
        return;

    // Re-seed the run-dir editor from the project's `last_run_dir` if the
    // user hasn't typed anything in.  MeasurePage updates that field after
    // a successful run, but the AnalyzePage was already constructed (with
    // an empty value) when the project opened — so without this refresh
    // the editor stays blank until the user picks Browse.
    if (runDirEditor.getText().trim().isEmpty())
    {
        const auto lastRun = project.lastRunDir();
        if (lastRun.isDirectory())
            runDirEditor.setText (lastRun.getFullPathName(),
                                    juce::dontSendNotification);
    }

    if (rows.empty() && reloadJob == nullptr && currentRunDir().isDirectory())
        reload();
    refreshState();
}

void AnalyzePage::loadLatestRun()
{
    const auto latest = project.lastRunDir();
    if (! latest.isDirectory())
        return;
    runDirEditor.setText (latest.getFullPathName(), juce::dontSendNotification);
    rows.clear();
    clearAudioCache();
    table.updateContent();
    refreshState();
    if (currentRunDir().isDirectory())
        reload();
}

juce::File AnalyzePage::currentRunDir() const
{
    const auto fromEditor = runDirEditor.getText().trim();
    if (fromEditor.isNotEmpty())
        return juce::File (fromEditor);
    return project.lastRunDir();
}

void AnalyzePage::refreshOverrideStatus()
{
    // The picker exposes a kind only when the user selected an explicit
    // entry — *Articulation default* leaves it empty.  Whenever any of
    // the three pickers is explicit, page-level params override the
    // article's saved config for that detector kind.  Surface a hint so
    // the user knows those overrides don't get written back when they
    // hit *Run analysis*.
    const bool overriding = currentDetectorKind().has_value()
                              || currentLegatoDetectorKind().has_value()
                              || currentSustainDetectorKind().has_value();
    if (overriding)
        overrideStatusLabel.setText (app::utf8 (
            u8"Detector overrides on this page are not persisted — change Articulations to persist."),
            juce::dontSendNotification);
    else
        overrideStatusLabel.setText ({}, juce::dontSendNotification);
    overrideStatusLabel.setVisible (overriding);
    resized();
}

void AnalyzePage::refreshState()
{
    const bool dirValid = currentRunDir().isDirectory()
                              && currentRunDir().getChildFile ("manifest.yaml").existsAsFile();
    reloadButton.setEnabled (dirValid);
    runAnalysisButton.setEnabled (dirValid && ! rows.empty());
    exportReportButton.setEnabled (dirValid && ! rows.empty());

    if (! dirValid)
        statusLabel.setText ("Pick a run directory containing manifest.yaml.",
                              juce::dontSendNotification);

    // Surface a banner when the project's last_run_dir doesn't match
    // what's in the editor — i.e. a fresh measurement happened against
    // a different path and the Analyze tab is still pointed at the old
    // one.  Only show when the latest path is actually a real run
    // (manifest.yaml present); otherwise we'd nag the user about
    // half-finished or deleted runs.
    const auto latest = project.lastRunDir();
    const bool latestValid = latest.isDirectory()
                                && latest.getChildFile ("manifest.yaml").existsAsFile();
    const bool diverged = latestValid
                              && latest.getFullPathName()
                                     != juce::File (runDirEditor.getText().trim()).getFullPathName();
    if (diverged)
    {
        newerRunLabel.setText (
            juce::String ("Newer run available: ") + latest.getFileName(),
            juce::dontSendNotification);
        newerRunLabel.setVisible (true);
        useLatestRunButton.setVisible (true);
    }
    else
    {
        newerRunLabel.setVisible (false);
        useLatestRunButton.setVisible (false);
    }
    resized();  // banner appearance changes the row layout
}

void AnalyzePage::browseRunDir()
{
    runDirChooser = std::make_unique<juce::FileChooser> (
        app::utf8 (u8"Pick a run directory…"),
        currentRunDir().exists() ? currentRunDir() : project.root(),
        "*");
    juce::Component::SafePointer<AnalyzePage> safeThis (this);
    runDirChooser->launchAsync (
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis] (const juce::FileChooser& fc)
        {
            if (safeThis == nullptr)
                return;
            const auto dir = fc.getResult();
            if (dir.getFullPathName().isEmpty())
                return;
            safeThis->runDirEditor.setText (dir.getFullPathName(), juce::dontSendNotification);
            safeThis->rows.clear();
            safeThis->clearAudioCache();
            safeThis->table.updateContent();
            safeThis->refreshState();
        });
}

// ── Async reload: ReloadJob ─────────────────────────────────────────────────
//
// The reload loop can run YIN on every legato cell when the user has
// picked an explicit legato detector — easily 1–3 seconds for a typical
// project.  We run it on a worker thread so the UI stays responsive,
// then post the result back to the message thread for swap-in.  Only
// one job is alive at a time: a new reload() cancels and waits for the
// previous worker before starting.

class AnalyzePage::ReloadJob : public juce::Thread
{
public:
    ReloadJob (ReloadSnapshot snap,
               std::shared_ptr<AudioCacheState> cache,
               std::shared_ptr<ReloadProgress> progress,
               std::function<void (ReloadOutput)> onDone)
        : juce::Thread ("AnalyzeReload"),
          input (std::move (snap)),
          audioCache (std::move (cache)),
          reloadProgress (std::move (progress)),
          onComplete (std::move (onDone)) {}

    void run() override
    {
        ReloadOutput out;
        const auto manifestFile = input.runDir.getChildFile ("manifest.yaml");
        if (! manifestFile.existsAsFile())
        {
            out.ok = false;
            out.errorMessage = "manifest.yaml not found.";
            postResult (std::move (out));
            return;
        }

        schemas::Manifest manifest;
        try { manifest = io::YamlIO::load (manifestFile).as<schemas::Manifest>(); }
        catch (const std::exception& e)
        {
            out.ok = false;
            out.errorMessage = juce::String ("Manifest load failed: ") + e.what();
            postResult (std::move (out));
            return;
        }

        struct ArtEntry { juce::File file; schemas::Articulation art; };
        std::unordered_map<std::string, ArtEntry> bySanitised;
        for (const auto& f : input.articulationFiles)
        {
            try
            {
                auto art = ArticulationFormIo::load (f);
                const auto key = sanitiseForCellId (art.name);
                bySanitised.emplace (key, ArtEntry { f, std::move (art) });
            }
            catch (...) { /* skip unreadable */ }
        }

        // GroupKey tuple ordering:
        //   articulationKey, velocity, startNote, destNote, direction, cc1, cc11.
        // Zero values stand in for "this split axis is off" — the
        // CellResult builder zeroes those positions when the corresponding
        // toggle is unchecked so cells collapse into one bucket on that
        // axis.  The 2nd tuple element (`bool isLegatoAttack`) separates
        // Legato Note-1 attack rows from Note-2 transition rows.
        using GroupKey = std::tuple<std::string, bool, int, int, int, std::string, int, int>;
        struct GroupValue
        {
            bool isLegatoAttack { false };
            std::vector<analysis::ArticulationSample> samples;
            std::vector<double> manualAnchorMs;
            std::optional<int>  velocity;
            std::optional<int>  cc1;
            std::optional<int>  cc11;
            std::optional<int>  note;
            std::optional<int>  noteStart;
            std::optional<std::string> direction;
        };
        std::map<GroupKey, GroupValue> groups;
        std::unordered_map<std::string, std::vector<analysis::ArticulationSample>> samplesPerArt;
        // Parallel bucket: every cell's metric computed strictly from
        // the article-config detector results (i.e. with no page-level
        // overrides applied), keyed by articulation.  Used to build a
        // separate per-article recommendation log line + the write-back
        // value, so the persistent YAML reflects what's actually on
        // disk under `metrics.*_onset_ms`.
        std::unordered_map<std::string, std::vector<analysis::ArticulationSample>> samplesPerArtArticle;
        std::unordered_map<std::string, std::vector<analysis::ArticulationSample>> attackSamplesPerArt;
        std::unordered_map<std::string, std::vector<analysis::ArticulationSample>> attackSamplesPerArtArticle;

        // ── Phase 2: parallel per-cell processing ─────────────────────
        //
        // Each cell's work (read features YAML, fetch + cache audio, run
        // YIN, run detectors) is independent.  Spread across a thread
        // pool that uses (hardware_concurrency − 1) workers — leave one
        // core for the message thread + the OS.  Per-cell results are
        // collected into a vector indexed by job slot, then folded into
        // groups sequentially.
        struct CellResult
        {
            bool          warmup    { false };
            bool          missing   { false };
            bool          contributed { false };
            GroupKey      key;
            /** Value the table shows: page-override result for the
             *  active detector kind when overrides are set, otherwise
             *  the article-config result.  Drives the on-screen
             *  median / IQR / recommendation. */
            double        metric { 0.0 };
            /** Value computed strictly from the article-config detector
             *  set (no page-level overrides).  Aggregated into
             *  `samplesPerArtArticle` so the writeRecommendations
             *  step can log + persist the article-config
             *  recommendation independently. */
            double        articleMetric { 0.0 };
            bool          hasArticleMetric { false };
            std::optional<double> manualAnchorMs;
            std::optional<double> postAttackPitchConfidence;
            std::optional<double> timeToSilenceMs;
            std::string   articulationKey;
            int           velocity { 0 };
            int           cellNote { 0 };
            std::optional<int>        cellStartNote;
            std::optional<int>        cellCc1;
            std::optional<int>        cellCc11;
            std::optional<int>        groupNote;
            std::optional<int>        groupNoteStart;
            std::optional<std::string> groupDirection;
            std::optional<int>        groupVelocity;
            std::optional<int>        groupCc1;
            std::optional<int>        groupCc11;

            // Legato Note-1 attack parallel contribution
            bool                  contributedAttack      { false };
            GroupKey              attackKey;
            double                attackMetric           { 0.0 };
            double                attackArticleMetric    { 0.0 };
            bool                  hasAttackArticleMetric { false };
            std::optional<double> manualAttackAnchorMs;
            std::optional<int>    attackGroupNote;
        };

        struct CellTask
        {
            schemas::ManifestCell cell;
            std::size_t   slot { 0 };
        };

        std::vector<CellTask> tasks;
        tasks.reserve (manifest.cells.size());
        for (const auto& c : manifest.cells)
            if (c.status == schemas::CellStatus::Done)
                tasks.push_back ({ c, tasks.size() });

        reloadProgress->total.store (static_cast<int> (tasks.size()));

        std::vector<CellResult> results (tasks.size());

        class CellJob : public juce::ThreadPoolJob
        {
        public:
            CellJob (ReloadJob& owner,
                       const CellTask& taskInfo,
                       const std::unordered_map<std::string, ArtEntry>& artMap,
                       CellResult& outSlot)
                : juce::ThreadPoolJob ("AnalyzeCell"),
                  parent (owner), task (taskInfo), articulations (artMap), result (outSlot) {}

            JobStatus runJob() override
            {
                process();
                parent.reloadProgress->done.fetch_add (1);
                return juce::ThreadPoolJob::jobHasFinished;
            }

        private:
            void process()
            {
                if (shouldExit()) return;
                const auto parsed = parseCellId (task.cell.cellId);
                if (! parsed.has_value()) return;
                if (parsed->warmup) { result.warmup = true; return; }
                const auto artIt = articulations.find (parsed->articulationKey);
                if (artIt == articulations.end()) return;

                const auto featPath = parent.input.runDir.getChildFile (task.cell.featuresPath);
                auto m = readFeatures (featPath);
                if (! m.has_value()) return;

                // Drop cells whose audio is effectively silent — typically
                // notes the patch couldn't play (out of the keyswitch's
                // range, velocity below threshold, etc.).  Without this
                // gate the median absorbs garbage values from detectors
                // firing on the noise floor.  -60 dBFS matches the strategy
                // threshold below which onset detection wouldn't have fired
                // anyway.  Cells from older runs that lack `peak_dbfs`
                // skip the gate and go through the legacy "no usable
                // metric" path instead.
                if (m->peakDbfs.has_value() && *m->peakDbfs < schemas::kSilentCellFloorDbfs)
                {
                    result.missing = true;
                    return;
                }

                auto fetchCached = [&] () -> std::shared_ptr<CachedCell>
                {
                    const auto wavPath = parent.input.runDir.getChildFile (task.cell.audioPath);
                    const auto key     = wavPath.getFullPathName().toStdString();
                    {
                        std::scoped_lock l (parent.audioCache->mutex);
                        auto it = parent.audioCache->entries.find (key);
                        if (it != parent.audioCache->entries.end()) return it->second;
                    }
                    // Cache miss: load audio outside the lock with a local
                    // AudioFormatManager so concurrent workers never race on
                    // a shared format manager or serialise on disk reads.
                    auto cc = std::make_shared<CachedCell>();
                    juce::AudioFormatManager localFormats;
                    localFormats.registerBasicFormats();
                    std::unique_ptr<juce::AudioFormatReader> reader (
                        localFormats.createReaderFor (wavPath));
                    if (reader != nullptr)
                    {
                        cc->sampleRate = static_cast<int> (reader->sampleRate);
                        cc->audio.setSize (static_cast<int> (reader->numChannels),
                                            static_cast<int> (reader->lengthInSamples));
                        reader->read (&cc->audio, 0,
                                        static_cast<int> (reader->lengthInSamples),
                                        0, true, true);
                        try
                        {
                            const auto rootNode = io::YamlIO::load (featPath);
                            if (rootNode["pdc_samples"])
                                cc->pdcSamples = rootNode["pdc_samples"].as<int>();
                        }
                        catch (...) {}
                    }
                    std::scoped_lock l (parent.audioCache->mutex);
                    return parent.audioCache->entries.try_emplace (key, std::move (cc)).first->second;
                };

                auto ensurePitchFrames = [&] (const std::shared_ptr<CachedCell>& cc)
                {
                    if (cc == nullptr || cc->audio.getNumSamples() <= 0
                        || ! cc->pitchFrames.empty())
                        return;
                    juce::AudioBuffer<float> mono (1, cc->audio.getNumSamples());
                    mono.clear();
                    for (int ch = 0; ch < cc->audio.getNumChannels(); ++ch)
                        mono.addFrom (0, 0, cc->audio, ch, 0, cc->audio.getNumSamples(),
                                       1.0f / static_cast<float> (cc->audio.getNumChannels()));
                    const int minMidi = parsed->startNote.has_value()
                                            ? std::min (*parsed->startNote, parsed->note)
                                            : parsed->note;
                    const int yinWindow = analysis::YinPitchDetector::recommendedWindowSizeForMidiNote (
                        minMidi, cc->sampleRate);
                    analysis::YinPitchDetector det (yinWindow);
                    const int hopSamples = std::max (1, (10 * cc->sampleRate) / 1'000);
                    cc->pitchFrames = det.analyse (mono, cc->sampleRate, hopSamples);
                };

                auto computePostAttackConfidence = [&] (const std::shared_ptr<CachedCell>& cc,
                                                        const schemas::Articulation&       art)
                    -> std::optional<double>
                {
                    if (cc == nullptr || cc->pitchFrames.empty() || cc->sampleRate <= 0)
                        return std::nullopt;
                    constexpr int kPreRollMs = 100;
                    if (art.type == schemas::ArticulationType::Legato)
                    {
                        const int holdFirstMs   = art.legato.has_value() ? art.legato->holdFirstMs : 1'000;
                        const int note2OnSample = ((kPreRollMs + holdFirstMs) * cc->sampleRate) / 1'000;
                        const int reference     = note2OnSample + cc->pdcSamples;
                        const int note2OffRef   = reference + (2'000 * cc->sampleRate) / 1'000;
                        const double startSec   = static_cast<double> (reference) / cc->sampleRate + 0.150;
                        const double endSec     = static_cast<double> (std::min (note2OffRef, cc->audio.getNumSamples()))
                                                  / cc->sampleRate;
                        return measure::medianPitchConfidenceInWindow (cc->pitchFrames, startSec, endSec);
                    }
                    if (art.type == schemas::ArticulationType::Sustain
                        || art.type == schemas::ArticulationType::Trill
                        || art.type == schemas::ArticulationType::FromPrefix)
                    {
                        const int noteOnSample = (kPreRollMs * cc->sampleRate) / 1'000;
                        const int reference    = noteOnSample + cc->pdcSamples;
                        int holdMs             = 3'000;
                        if (art.ccRamp.has_value())
                            holdMs = std::max (holdMs,
                                               std::max (0, art.ccRamp->rampUpMs)
                                                   + std::max (0, art.ccRamp->rampDownMs));
                        const int noteOffRef   = reference + (holdMs * cc->sampleRate) / 1'000;
                        const double startSec  = static_cast<double> (reference) / cc->sampleRate + 0.150;
                        const double endSec    = static_cast<double> (std::min (noteOffRef, cc->audio.getNumSamples()))
                                                 / cc->sampleRate;
                        return measure::medianPitchConfidenceInWindow (cc->pitchFrames, startSec, endSec);
                    }
                    return std::nullopt;
                };

                // ── Staleness path: re-run all detectors of the cell's
                //    type when the snapshot stored at measure / last-analysis
                //    time differs from the articulation's current YAML
                //    config, and persist the freshened map + snapshot back
                //    to the per-cell features YAML.
                //
                //    Only the article's config flows here — page-level
                //    overrides (set on the Analyze tab) do NOT get
                //    written back; they're applied in-memory by the
                //    overlay block below.
                if (parent.input.persistStaleConfigs)
                {
                    const auto& art = artIt->second.art;
                    using AT = schemas::ArticulationType;
                    if (art.type == AT::Short)
                    {
                        const auto cur = art.shortOnset.value_or (schemas::ShortOnsetConfig{});
                        if (m->shortOnsetConfigSnapshot != cur)
                        {
                            if (auto cc = fetchCached();
                                cc != nullptr && cc->audio.getNumSamples() > 0)
                            {
                                ensurePitchFrames (cc);
                                const auto mcfg = toOnsetCfg (cur);
                                std::map<std::string, double> fresh;
                                for (auto kind : measure::allOnsetDetectorKinds())
                                    if (auto ms = AnalyzePage::recomputeOnsetMs (*cc, kind, mcfg);
                                        ms.has_value())
                                        fresh.emplace (measure::toString (kind), *ms);
                                try
                                {
                                    io::YamlIO::mutate (featPath, [&] (YAML::Node& n)
                                    {
                                        if (! n["metrics"])
                                            n["metrics"] = YAML::Node (YAML::NodeType::Map);
                                        YAML::Node onset (YAML::NodeType::Map);
                                        for (const auto& [k, v] : fresh) onset[k] = v;
                                        n["metrics"]["onset_ms"]          = onset;
                                        n["metrics"]["short_onset_config"] = cur;
                                    });
                                    m->onsetByDetector            = std::move (fresh);
                                    m->shortOnsetConfigSnapshot   = cur;
                                }
                                catch (...) { /* keep in-memory result; persist failed */ }
                            }
                        }
                    }
                    else if (art.type == AT::Sustain || art.type == AT::FromPrefix)
                    {
                        const auto cur = art.sustainOnset.value_or (schemas::SustainOnsetConfig{});
                        if (m->sustainOnsetConfigSnapshot != cur)
                        {
                            if (auto cc = fetchCached();
                                cc != nullptr && cc->audio.getNumSamples() > 0)
                            {
                                ensurePitchFrames (cc);
                                const auto freshConf = computePostAttackConfidence (cc, art);
                                const auto mcfg = toSustainCfg (cur);
                                std::map<std::string, double> fresh;
                                for (auto kind : measure::allSustainOnsetDetectorKinds())
                                    if (auto ms = AnalyzePage::recomputeSustainOnsetMs (
                                            *cc, kind, mcfg, parsed->note,
                                            static_cast<float> (m->sustainLevelDbfs.value_or (0.0)));
                                        ms.has_value())
                                        fresh.emplace (measure::toString (kind), *ms);
                                try
                                {
                                    io::YamlIO::mutate (featPath, [&] (YAML::Node& n)
                                    {
                                        if (! n["metrics"])
                                            n["metrics"] = YAML::Node (YAML::NodeType::Map);
                                        YAML::Node sus (YAML::NodeType::Map);
                                        for (const auto& [k, v] : fresh) sus[k] = v;
                                        n["metrics"]["sustain_onset_ms"]    = sus;
                                        n["metrics"]["sustain_onset_config"] = cur;
                                        if (freshConf.has_value())
                                            n["metrics"]["post_attack_pitch_confidence"] = *freshConf;
                                    });
                                    m->sustainOnsetByDetector       = std::move (fresh);
                                    m->sustainOnsetConfigSnapshot   = cur;
                                    if (freshConf.has_value())
                                        m->postAttackPitchConfidence = freshConf;
                                }
                                catch (...) {}
                            }
                        }
                    }
                    else if (art.type == AT::Legato && parsed->startNote.has_value())
                    {
                        const auto cur = art.legatoOnset.value_or (schemas::LegatoOnsetConfig{});
                        if (m->legatoOnsetConfigSnapshot != cur)
                        {
                            if (auto cc = fetchCached();
                                cc != nullptr && cc->audio.getNumSamples() > 0)
                            {
                                ensurePitchFrames (cc);
                                const auto freshConf = computePostAttackConfidence (cc, art);
                                const auto mcfg = toLegatoCfg (cur);
                                std::map<std::string, double> fresh;
                                for (auto kind : measure::allLegatoOnsetDetectorKinds())
                                    if (auto ms = AnalyzePage::recomputeLegatoOnsetMs (
                                            *cc, kind, mcfg, *parsed->startNote, parsed->note);
                                        ms.has_value())
                                        fresh.emplace (measure::toString (kind), *ms);
                                try
                                {
                                    io::YamlIO::mutate (featPath, [&] (YAML::Node& n)
                                    {
                                        if (! n["metrics"])
                                            n["metrics"] = YAML::Node (YAML::NodeType::Map);
                                        YAML::Node leg (YAML::NodeType::Map);
                                        for (const auto& [k, v] : fresh) leg[k] = v;
                                        n["metrics"]["legato_onset_ms"]     = leg;
                                        n["metrics"]["legato_onset_config"] = cur;
                                        if (freshConf.has_value())
                                            n["metrics"]["post_attack_pitch_confidence"] = *freshConf;
                                    });
                                    m->legatoOnsetByDetector         = std::move (fresh);
                                    m->legatoOnsetConfigSnapshot     = cur;
                                    if (freshConf.has_value())
                                        m->postAttackPitchConfidence = freshConf;
                                }
                                catch (...) {}
                            }
                        }

                        // Also check Note-1 (attack) sustain-onset staleness / backfill.
                        const auto curSus = art.sustainOnset.value_or (schemas::SustainOnsetConfig{});
                        if (m->sustainOnsetByDetector.empty() || m->sustainOnsetConfigSnapshot != curSus)
                        {
                            if (auto cc = fetchCached();
                                cc != nullptr && cc->audio.getNumSamples() > 0)
                            {
                                ensurePitchFrames (cc);
                                const int holdFirstMs = art.legato.has_value() ? art.legato->holdFirstMs : 1'000;
                                const auto scfg = toSustainCfg (curSus);
                                std::map<std::string, double> freshSus;
                                for (auto kind : measure::allSustainOnsetDetectorKinds())
                                    if (auto ms = AnalyzePage::recomputeLegatoAttackOnsetMs (
                                            *cc, kind, scfg, *parsed->startNote, holdFirstMs);
                                        ms.has_value())
                                        freshSus.emplace (measure::toString (kind), *ms);
                                try
                                {
                                    io::YamlIO::mutate (featPath, [&] (YAML::Node& n)
                                    {
                                        if (! n["metrics"])
                                            n["metrics"] = YAML::Node (YAML::NodeType::Map);
                                        YAML::Node sus (YAML::NodeType::Map);
                                        for (const auto& [k, v] : freshSus) sus[k] = v;
                                        n["metrics"]["sustain_onset_ms"]     = sus;
                                        n["metrics"]["sustain_onset_config"] = curSus;
                                    });
                                    m->sustainOnsetByDetector     = std::move (freshSus);
                                    m->sustainOnsetConfigSnapshot = curSus;
                                }
                                catch (...) {}
                            }
                        }
                    }
                }

                // For legacy Legato runs that pre-date Note-1 attack storage,
                // lazily compute Note-1 sustain_onset_ms in-memory during reload
                // so the Attack row works retroactively without re-measuring.
                if (artIt->second.art.type == schemas::ArticulationType::Legato
                    && parsed->startNote.has_value()
                    && m->sustainOnsetByDetector.empty())
                {
                    if (auto cc = fetchCached(); cc != nullptr && cc->audio.getNumSamples() > 0)
                    {
                        const auto& art = artIt->second.art;
                        const auto curSus = art.sustainOnset.value_or (schemas::SustainOnsetConfig{});
                        const auto kindOpt = measure::sustainOnsetDetectorKindFromString (curSus.kind);
                        const auto kind = kindOpt.value_or (measure::SustainOnsetDetectorKind::PerceptualAttackTime);
                        if (kind == measure::SustainOnsetDetectorKind::PitchArrival)
                            ensurePitchFrames (cc);
                        const int holdFirstMs = art.legato.has_value() ? art.legato->holdFirstMs : 1'000;
                        if (auto ms = AnalyzePage::recomputeLegatoAttackOnsetMs (
                                *cc, kind, toSustainCfg (curSus), *parsed->startNote, holdFirstMs);
                            ms.has_value())
                        {
                            m->sustainOnsetByDetector[measure::toString (kind)] = *ms;
                        }
                    }
                }

                // Snapshot the metric value as computed from the
                // article-config detector results — i.e. before any
                // page-level overrides overlay their own value on top.
                // This is what the per-cell features YAML reflects
                // after the staleness pass, and what writeRecommendations
                // persists to the article YAML.
                if (const auto art = pickPrimaryMetric (artIt->second.art, *m,
                                                            std::string{}, std::string{}, std::string{});
                    art.has_value())
                {
                    result.articleMetric    = *art;
                    result.hasArticleMetric = true;
                }
                if (artIt->second.art.type == schemas::ArticulationType::Legato)
                {
                    if (const auto atk = pickLegatoAttackMetric (artIt->second.art, *m, std::string{});
                        atk.has_value())
                    {
                        result.attackArticleMetric    = *atk;
                        result.hasAttackArticleMetric = true;
                    }
                }

                if (! parent.input.shortDetectorName.empty()
                    && artIt->second.art.type == schemas::ArticulationType::Short)
                {
                    if (auto cc = fetchCached(); cc != nullptr && parent.input.shortKind.has_value())
                        if (const auto ms = AnalyzePage::recomputeOnsetMs (*cc, *parent.input.shortKind,
                                                                              parent.input.shortCfg);
                            ms.has_value())
                            m->onsetByDetector[parent.input.shortDetectorName] = *ms;
                }

                if (! parent.input.sustainDetectorName.empty()
                    && (artIt->second.art.type == schemas::ArticulationType::Sustain
                        || artIt->second.art.type == schemas::ArticulationType::Trill
                        || artIt->second.art.type == schemas::ArticulationType::FromPrefix)
                    && parent.input.sustainKind.has_value())
                {
                    auto cc = fetchCached();
                    if (cc != nullptr && cc->audio.getNumSamples() > 0)
                    {
                        // PitchArrival needs YIN frames; compute lazily
                        // (other detectors don't need them but the
                        // caching helper produces them once per cell so
                        // subsequent slider drags are cheap).
                        if (cc->pitchFrames.empty()
                            && *parent.input.sustainKind == measure::SustainOnsetDetectorKind::PitchArrival)
                        {
                            ensurePitchFrames (cc);
                        }
                        if (! m->postAttackPitchConfidence.has_value() && ! cc->pitchFrames.empty())
                            m->postAttackPitchConfidence = computePostAttackConfidence (cc, artIt->second.art);
                        if (shouldExit()) return;
                        if (const auto ms = AnalyzePage::recomputeSustainOnsetMs (
                                *cc, *parent.input.sustainKind, parent.input.sustainCfg,
                                parsed->note,
                                static_cast<float> (m->sustainLevelDbfs.value_or (0.0)));
                            ms.has_value())
                            m->sustainOnsetByDetector[parent.input.sustainDetectorName] = *ms;
                    }
                }

                if (! parent.input.legatoDetectorName.empty()
                    && artIt->second.art.type == schemas::ArticulationType::Legato
                    && parsed->startNote.has_value()
                    && parent.input.legatoKind.has_value())
                {
                    auto cc = fetchCached();
                    if (cc != nullptr && cc->audio.getNumSamples() > 0)
                    {
                        if (cc->pitchFrames.empty())
                        {
                            // YIN on the mono fold.  Each cell key is unique so
                            // we're the only writer to this `cc->pitchFrames`;
                            // no lock needed.
                            ensurePitchFrames (cc);
                        }
                        if (! m->postAttackPitchConfidence.has_value() && ! cc->pitchFrames.empty())
                            m->postAttackPitchConfidence = computePostAttackConfidence (cc, artIt->second.art);
                        if (shouldExit()) return;
                        if (const auto ms = AnalyzePage::recomputeLegatoOnsetMs (
                                *cc, *parent.input.legatoKind, parent.input.legatoCfg,
                                *parsed->startNote, parsed->note);
                            ms.has_value())
                            m->legatoOnsetByDetector[parent.input.legatoDetectorName] = *ms;
                    }
                }

                if (! parent.input.sustainDetectorName.empty()
                    && artIt->second.art.type == schemas::ArticulationType::Legato
                    && parsed->startNote.has_value()
                    && parent.input.sustainKind.has_value())
                {
                    auto cc = fetchCached();
                    if (cc != nullptr && cc->audio.getNumSamples() > 0)
                    {
                        if (cc->pitchFrames.empty()
                            && *parent.input.sustainKind == measure::SustainOnsetDetectorKind::PitchArrival)
                        {
                            ensurePitchFrames (cc);
                        }
                        if (shouldExit()) return;
                        const int holdFirstMs = artIt->second.art.legato.has_value()
                                                    ? artIt->second.art.legato->holdFirstMs
                                                    : 1'000;
                        if (const auto ms = AnalyzePage::recomputeLegatoAttackOnsetMs (
                                *cc, *parent.input.sustainKind, parent.input.sustainCfg,
                                *parsed->startNote, holdFirstMs);
                            ms.has_value())
                        {
                            m->sustainOnsetByDetector[parent.input.sustainDetectorName] = *ms;
                        }
                    }
                }

                const auto val = pickPrimaryMetric (artIt->second.art, *m,
                                                        parent.input.shortDetectorName,
                                                        parent.input.legatoDetectorName,
                                                        parent.input.sustainDetectorName);
                const std::optional<double> attackVal =
                    (artIt->second.art.type == schemas::ArticulationType::Legato)
                        ? pickLegatoAttackMetric (artIt->second.art, *m,
                                                  parent.input.sustainDetectorName)
                        : std::nullopt;

                if (! val.has_value() && ! attackVal.has_value())
                {
                    result.missing = true;
                    return;
                }

                const int keyStart = parent.input.byPit ? parsed->startNote.value_or (0) : 0;
                const int keyDest  = parent.input.byPit ? parsed->note                    : 0;
                const int keyCc1   = parent.input.byCc1  ? parsed->cc1 .value_or (0)      : 0;
                const int keyCc11  = parent.input.byCc11 ? parsed->cc11.value_or (0)      : 0;
                result.articulationKey = parsed->articulationKey;
                result.velocity        = parsed->velocity;
                result.cellNote        = parsed->note;
                result.cellStartNote   = parsed->startNote;
                result.cellCc1         = parsed->cc1;
                result.cellCc11        = parsed->cc11;
                if (parent.input.byVel)  result.groupVelocity = parsed->velocity;
                if (parent.input.byCc1
                    && parsed->cc1.has_value())  result.groupCc1  = parsed->cc1;
                if (parent.input.byCc11
                    && parsed->cc11.has_value()) result.groupCc11 = parsed->cc11;

                if (val.has_value())
                {
                    result.contributed     = true;
                    result.key             = { parsed->articulationKey,
                                               /*isLegatoAttack*/ false,
                                               parent.input.byVel ? parsed->velocity : 0,
                                               keyStart, keyDest,
                                               parent.input.byDir ? parsed->direction.value_or (std::string{})
                                                                  : std::string{},
                                               keyCc1, keyCc11 };
                    result.metric                    = *val;
                    result.manualAnchorMs            = m->manualAnchorMs;
                    result.postAttackPitchConfidence = m->postAttackPitchConfidence;
                    result.timeToSilenceMs           = m->timeToSilenceMs;
                    if (parent.input.byPit)
                    {
                        result.groupNote = parsed->note;
                        if (parsed->startNote.has_value())
                            result.groupNoteStart = parsed->startNote;
                    }
                    if (parent.input.byDir && parsed->direction.has_value())
                        result.groupDirection = parsed->direction;
                }

                if (attackVal.has_value())
                {
                    const int atkNote = parsed->startNote.value_or (parsed->note);
                    result.contributedAttack    = true;
                    result.attackKey            = { parsed->articulationKey,
                                                    /*isLegatoAttack*/ true,
                                                    parent.input.byVel ? parsed->velocity : 0,
                                                    /*keyStart*/ 0,
                                                    parent.input.byPit ? atkNote : 0,
                                                    /*direction*/ std::string{},
                                                    keyCc1, keyCc11 };
                    result.attackMetric         = *attackVal;
                    result.manualAttackAnchorMs = m->manualAttackAnchorMs;
                    if (parent.input.byPit)
                        result.attackGroupNote = atkNote;
                }
            }

            ReloadJob& parent;
            CellTask   task;
            const std::unordered_map<std::string, ArtEntry>& articulations;
            CellResult& result;
        };

        const int numThreads = std::max (1,
            static_cast<int> (std::thread::hardware_concurrency()) - 1);
        juce::ThreadPool pool (numThreads);
        std::vector<std::unique_ptr<CellJob>> jobs;
        jobs.reserve (tasks.size());
        for (std::size_t i = 0; i < tasks.size(); ++i)
        {
            jobs.push_back (std::make_unique<CellJob> (
                *this, tasks[i], bySanitised, results[i]));
            pool.addJob (jobs.back().get(), /*deleteWhenDone*/ false);
        }

        // Drain.  Block in 20 ms slices so we can react to cancel quickly.
        // Wait indefinitely (-1) on cancel so stack-owned `jobs`, `results`,
        // and `bySanitised` are never torn down while a worker is still running.
        while (pool.getNumJobs() > 0)
        {
            if (threadShouldExit())
            {
                pool.removeAllJobs (true, -1);
                return;
            }
            juce::Thread::sleep (20);
        }

        // ── Phase 3: aggregate ────────────────────────────────────────
        out.considered = static_cast<int> (tasks.size());
        for (const auto& r : results)
        {
            if (r.warmup)  ++out.droppedWarmup;
            if (r.missing) ++out.missing;
            if (r.contributed)
            {
                auto& g = groups[r.key];
                g.isLegatoAttack = false;
                analysis::ArticulationSample sample;
                sample.velocity      = r.velocity;
                sample.ms            = r.metric;
                sample.midiNote      = r.cellNote;
                sample.startMidiNote = r.cellStartNote;
                sample.cc1                       = r.cellCc1;
                sample.cc11                      = r.cellCc11;
                sample.postAttackPitchConfidence = r.postAttackPitchConfidence;
                sample.timeToSilenceMs           = r.timeToSilenceMs;
                g.samples.push_back (sample);
                if (r.manualAnchorMs.has_value())
                    g.manualAnchorMs.push_back (*r.manualAnchorMs);
                if (r.groupVelocity .has_value()) g.velocity  = r.groupVelocity;
                if (r.groupCc1      .has_value()) g.cc1       = r.groupCc1;
                if (r.groupCc11     .has_value()) g.cc11      = r.groupCc11;
                if (r.groupNote     .has_value()) g.note      = r.groupNote;
                if (r.groupNoteStart.has_value()) g.noteStart = r.groupNoteStart;
                if (r.groupDirection.has_value()) g.direction = r.groupDirection;
                samplesPerArt[r.articulationKey].push_back (sample);
                if (r.hasArticleMetric)
                {
                    auto artSample = sample;
                    artSample.ms = r.articleMetric;
                    samplesPerArtArticle[r.articulationKey].push_back (artSample);
                }
            }
            if (r.contributedAttack)
            {
                auto& ga = groups[r.attackKey];
                ga.isLegatoAttack = true;
                analysis::ArticulationSample atkSample;
                atkSample.velocity = r.velocity;
                atkSample.ms       = r.attackMetric;
                atkSample.midiNote = r.cellStartNote.value_or (r.cellNote);
                atkSample.cc1      = r.cellCc1;
                atkSample.cc11     = r.cellCc11;
                ga.samples.push_back (atkSample);
                if (r.manualAttackAnchorMs.has_value())
                    ga.manualAnchorMs.push_back (*r.manualAttackAnchorMs);
                if (r.groupVelocity  .has_value()) ga.velocity = r.groupVelocity;
                if (r.groupCc1       .has_value()) ga.cc1      = r.groupCc1;
                if (r.groupCc11      .has_value()) ga.cc11     = r.groupCc11;
                if (r.attackGroupNote.has_value()) ga.note     = r.attackGroupNote;
                attackSamplesPerArt[r.articulationKey].push_back (atkSample);
                if (r.hasAttackArticleMetric)
                {
                    auto atkArtSample = atkSample;
                    atkArtSample.ms = r.attackArticleMetric;
                    attackSamplesPerArtArticle[r.articulationKey].push_back (atkArtSample);
                }
            }
        }

        // Build perArticulation (page-override view → drives the
        // table) AND perArticulationArticle (article-config view →
        // gets logged + written back to disk).  Same set of articles
        // in the same order so writeRecommendations can pair them.
        for (const auto& [key, entry] : bySanitised)
        {
            ArticulationResult ar;
            ar.file        = entry.file;
            ar.displayName = juce::String (entry.art.name);
            const auto it = samplesPerArt.find (key);
            if (it != samplesPerArt.end() && ! it->second.empty())
            {
                const auto agg = analysis::aggregateArticulationSamples (it->second);
                ar.totalN = agg.totalN;
                ar.rec    = analysis::computeRecommendation (agg, {}, entry.art.type);
            }
            if (const auto itAtk = attackSamplesPerArt.find (key);
                itAtk != attackSamplesPerArt.end() && ! itAtk->second.empty())
            {
                const auto agg = analysis::aggregateArticulationSamples (itAtk->second);
                ar.attackTotalN = agg.totalN;
                ar.attackRec    = analysis::computeRecommendation (
                    agg, {}, schemas::ArticulationType::Sustain);
            }
            out.perArticulation.push_back (std::move (ar));

            ArticulationResult arArt;
            arArt.file        = entry.file;
            arArt.displayName = juce::String (entry.art.name);
            const auto itA = samplesPerArtArticle.find (key);
            if (itA != samplesPerArtArticle.end() && ! itA->second.empty())
            {
                const auto agg = analysis::aggregateArticulationSamples (itA->second);
                arArt.totalN = agg.totalN;
                arArt.rec    = analysis::computeRecommendation (agg, {}, entry.art.type);
            }
            if (const auto itAtkA = attackSamplesPerArtArticle.find (key);
                itAtkA != attackSamplesPerArtArticle.end() && ! itAtkA->second.empty())
            {
                const auto agg = analysis::aggregateArticulationSamples (itAtkA->second);
                arArt.attackTotalN = agg.totalN;
                arArt.attackRec    = analysis::computeRecommendation (
                    agg, {}, schemas::ArticulationType::Sustain);
            }
            out.perArticulationArticle.push_back (std::move (arArt));
        }

        // Build the visible rows: one per group, plus placeholders for any
        // articulation that contributed no samples.
        std::set<std::string> articulationsWithData;
        for (const auto& [key, g] : groups) articulationsWithData.insert (std::get<0> (key));

        for (const auto& [key, g] : groups)
        {
            const auto& artKey = std::get<0> (key);
            const auto artIt = bySanitised.find (artKey);
            if (artIt == bySanitised.end()) continue;
            const auto& entry = artIt->second;

            Row r;
            r.articulationFile = entry.file;
            r.displayName      = juce::String (entry.art.name);
            r.type             = entry.art.type;
            r.isLegatoAttack   = g.isLegatoAttack;
            r.velocity         = g.velocity;
            r.cc1              = g.cc1;
            r.cc11             = g.cc11;
            r.note             = g.note;
            r.noteStart        = g.noteStart;
            r.direction        = g.direction;

            const auto agg = analysis::aggregateArticulationSamples (g.samples);
            const auto recType = g.isLegatoAttack ? schemas::ArticulationType::Sustain
                                                  : entry.art.type;
            const auto rec = analysis::computeRecommendation (agg, {}, recType);
            r.totalN             = agg.totalN;
            r.medianMs           = agg.overallMedianMs;
            r.iqrMs              = agg.overallIqrMs();
            r.ci95LowMs          = agg.overallCi95LowMs;
            r.ci95HighMs         = agg.overallCi95HighMs;
            r.recommendedDelayMs = rec.recommendedTrackDelayMs;
            r.hasWarnings        = ! rec.warnings.empty();
            {
                juce::StringArray parts;
                if (rec.medianTimeToSilenceMs.has_value())
                    parts.add ("Release: ~" + juce::String (std::lround (*rec.medianTimeToSilenceMs)) + " ms");
                for (const auto& w : rec.warnings)
                    parts.add (juce::String::fromUTF8 (w.c_str()));
                r.notes = parts.joinIntoString ("; ");
            }
            if (! g.manualAnchorMs.empty())
            {
                double sum = 0.0;
                for (const auto v : g.manualAnchorMs) sum += v;
                r.manualAvgMs = sum / static_cast<double> (g.manualAnchorMs.size());
                r.manualN     = static_cast<int> (g.manualAnchorMs.size());
            }
            out.rows.push_back (std::move (r));
        }
        for (const auto& [key, entry] : bySanitised)
        {
            if (articulationsWithData.count (key) > 0) continue;
            Row r;
            r.articulationFile = entry.file;
            r.displayName      = juce::String (entry.art.name);
            r.type             = entry.art.type;
            out.rows.push_back (std::move (r));
        }
        std::sort (out.rows.begin(), out.rows.end(), [] (const Row& a, const Row& b)
        {
            if (auto c = a.displayName.compareIgnoreCase (b.displayName); c != 0)
                return c < 0;
            if (a.isLegatoAttack != b.isLegatoAttack)
                return a.isLegatoAttack;
            if (a.velocity  != b.velocity)
                return a.velocity .value_or (-1) < b.velocity .value_or (-1);
            if (a.noteStart != b.noteStart)
                return a.noteStart.value_or (-1) < b.noteStart.value_or (-1);
            if (a.note      != b.note)
                return a.note     .value_or (-1) < b.note     .value_or (-1);
            return a.direction.value_or (std::string{}) < b.direction.value_or (std::string{});
        });

        postResult (std::move (out));
    }

private:
    void postResult (ReloadOutput outResult)
    {
        if (! onComplete)
            return;
        juce::MessageManager::callAsync (
            [callback = std::move (onComplete), payload = std::move (outResult)]() mutable
        {
            callback (std::move (payload));
        });
    }

    ReloadSnapshot                     input;
    std::shared_ptr<AudioCacheState>   audioCache;
    std::shared_ptr<ReloadProgress>    reloadProgress;
    std::function<void (ReloadOutput)> onComplete;
};

AnalyzePage::~AnalyzePage()
{
    if (auto* vp = table.getViewport())
        vp->removeMouseListener (&tableWheelForwarder);
    // Stop the message-thread timer before tearing the bar down.
    stopTimer();
    // Cancel + join the worker before any AnalyzePage members are destroyed.
    stopReloadJob();
}

void AnalyzePage::stopReloadJob()
{
    if (reloadJob != nullptr)
    {
        reloadJob->signalThreadShouldExit();
        reloadJob->waitForThreadToExit (-1);
        reloadJob.reset();
    }
}

void AnalyzePage::clearAudioCache()
{
    ++reloadGeneration;
    stopTimer();
    stopReloadJob();
    if (progressBar != nullptr)
        progressBar->setVisible (false);
    progressLabel.setVisible (false);
    std::scoped_lock lock (audioCacheState->mutex);
    audioCacheState->entries.clear();
}

void AnalyzePage::reload()
{
    const auto runDir = currentRunDir();
    const auto manifestFile = runDir.getChildFile ("manifest.yaml");
    if (! manifestFile.existsAsFile())
    {
        statusLabel.setText ("manifest.yaml not found.", juce::dontSendNotification);
        return;
    }

    // Build a self-contained snapshot of every UI input the worker needs
    // so it can run without touching the message thread.
    ReloadSnapshot snap;
    snap.runDir             = runDir;
    snap.articulationFiles  = project.articulationFiles();
    snap.byVel              = splitByVelocityToggle .getToggleState();
    snap.byPit              = splitByPitchToggle    .getToggleState();
    snap.byDir              = splitByDirectionToggle.getToggleState();
    snap.byCc1              = splitByCc1Toggle      .getToggleState();
    snap.byCc11             = splitByCc11Toggle     .getToggleState();
    snap.shortCfg           = currentDetectorConfig();
    snap.legatoCfg          = currentLegatoDetectorConfig();
    snap.sustainCfg         = currentSustainDetectorConfig();
    snap.shortKind          = currentDetectorKind();
    snap.legatoKind         = currentLegatoDetectorKind();
    snap.sustainKind        = currentSustainDetectorKind();
    if (auto k = currentDetectorKind(); k.has_value())
        snap.shortDetectorName = measure::toString (*k);
    if (auto k = currentLegatoDetectorKind(); k.has_value())
        snap.legatoDetectorName = measure::toString (*k);
    if (auto k = currentSustainDetectorKind(); k.has_value())
        snap.sustainDetectorName = measure::toString (*k);

    spawnReloadJob (std::move (snap), ++reloadGeneration);
}

void AnalyzePage::spawnReloadJob (ReloadSnapshot snap, int generation)
{
    stopReloadJob();
    reloadProgress->done.store (0);
    reloadProgress->total.store (0);
    progressFraction = 0.0;
    if (progressBar != nullptr)
    {
        progressBar->setVisible (true);
        progressBar->repaint();
    }
    progressLabel.setVisible (true);
    progressLabel.setText (app::utf8 (u8"Reloading…"), juce::dontSendNotification);
    statusLabel.setText ("", juce::dontSendNotification);
    startTimerHz (15);

    juce::Component::SafePointer<AnalyzePage> safePage (this);
    reloadJob = std::make_unique<ReloadJob> (
        std::move (snap),
        audioCacheState,
        reloadProgress,
        [safePage, generation] (ReloadOutput out) mutable
        {
            if (auto* p = safePage.getComponent())
                p->applyReloadOutput (std::move (out), generation);
        });
    reloadJob->startThread();
}

void AnalyzePage::applyReloadOutput (ReloadOutput out, int generation)
{
    // Stale result from a cancelled run that won the race for the message
    // thread — ignore it; a newer ReloadJob is already queued.
    if (generation != reloadGeneration)
        return;

    stopTimer();
    if (progressBar != nullptr) progressBar->setVisible (false);
    progressLabel.setVisible (false);

    if (! out.ok)
    {
        statusLabel.setText (out.errorMessage, juce::dontSendNotification);
        return;
    }

    rows                  = std::move (out.rows);
    perArticulation       = std::move (out.perArticulation);
    perArticulationArticle = std::move (out.perArticulationArticle);
    sortRows();
    table.updateContent();
    table.repaint();
    // Row count drives table height inside the scrollable canvas; re-run
    // the content layout so contentHolder grows/shrinks to fit.
    layoutContent();

    // Chain the recommendation write-back when this reload was triggered
    // by `runAnalysis()` — the staleness re-run + persist has just
    // finished on the worker pool, so `perArticulation` reflects the
    // freshened-per-cell data.
    if (runAnalysisPending)
    {
        runAnalysisPending = false;
        writeRecommendations();
        return;
    }

    statusLabel.setText (
        juce::String ("Loaded ") + juce::String (out.considered) + " done cells, "
            + juce::String (rows.size()) + " articulations"
            + (out.droppedWarmup > 0
                ? juce::String (" (skipped ") + juce::String (out.droppedWarmup) + " warmup)"
                : juce::String())
            + (out.missing > 0
                ? app::utf8 (u8" — ") + juce::String (out.missing) + " cells had no usable metric"
                : juce::String()),
        juce::dontSendNotification);
    runAnalysisButton.setEnabled (! rows.empty());
    exportReportButton.setEnabled (! rows.empty());

    // Push fresh detector params to an open inspector so the lines + the
    // recommendation track the sliders / combo without the user having
    // to close and reopen the window.  Empty string for Auto so the
    // inspector keeps its per-articulation active-detector pick.
    if (inspectorWindow != nullptr)
    {
        std::string explicitDetector;
        if (auto k = currentDetectorKind(); k.has_value())
            explicitDetector = measure::toString (*k);
        inspectorWindow->setDetectorParams (currentDetectorConfig(), explicitDetector);

        std::string explicitLegato;
        if (auto k = currentLegatoDetectorKind(); k.has_value())
            explicitLegato = measure::toString (*k);
        inspectorWindow->setLegatoDetectorParams (currentLegatoDetectorConfig(),
                                                       explicitLegato);

        std::string explicitSustain;
        if (auto k = currentSustainDetectorKind(); k.has_value())
            explicitSustain = measure::toString (*k);
        inspectorWindow->setSustainDetectorParams (currentSustainDetectorConfig(),
                                                        explicitSustain);
    }
}

void AnalyzePage::pollReloadProgress()
{
    const int done  = reloadProgress->done.load();
    const int total = std::max (1, reloadProgress->total.load());
    progressFraction = std::min (1.0, static_cast<double> (done) / static_cast<double> (total));
    progressLabel.setText (
        juce::String::formatted ("Reloading %d / %d cells", done, reloadProgress->total.load())
            + app::utf8 (u8"…"),
        juce::dontSendNotification);
    if (progressBar != nullptr)
        progressBar->repaint();
}

void AnalyzePage::timerCallback()
{
    pollReloadProgress();
}

void AnalyzePage::openInspectorForSelectedRow()
{
    const int selected = table.getSelectedRow();
    if (selected < 0 || selected >= static_cast<int> (rows.size()))
    {
        statusLabel.setText ("Pick a row first to inspect its cells.",
                              juce::dontSendNotification);
        return;
    }
    const auto& r = rows[static_cast<std::size_t> (selected)];

    // Re-walk the manifest applying the same filter as the row so the
    // inspector steps through exactly the cells that contributed to it.
    const auto runDir = currentRunDir();
    schemas::Manifest manifest;
    try { manifest = io::YamlIO::load (runDir.getChildFile ("manifest.yaml"))
                              .as<schemas::Manifest>(); }
    catch (...) { return; }

    // Need the articulation's hold_first_ms so the inspector knows where
    // to draw the note-1 marker for legato cells.
    schemas::Articulation art;
    try { art = ArticulationFormIo::load (r.articulationFile); }
    catch (...) { return; }
    const int holdFirstMs = art.legato.has_value() ? art.legato->holdFirstMs : 1000;
    // Tell the inspector which onset detector represents this row's
    // recommendation: an explicit pick on the Analyze tab wins, else the
    // articulation's saved preference, else the default.
    const std::string activeOnset = currentDetectorKind().has_value()
        ? std::string (measure::toString (*currentDetectorKind()))
        : (art.shortOnset.has_value() ? art.shortOnset->kind
                                       : std::string (schemas::kDefaultShortOnsetDetector));
    const std::string activeLegato = currentLegatoDetectorKind().has_value()
        ? std::string (measure::toString (*currentLegatoDetectorKind()))
        : (art.legatoOnset.has_value() ? art.legatoOnset->kind
                                        : std::string (schemas::kDefaultLegatoOnsetDetector));
    const std::string activeSustain = currentSustainDetectorKind().has_value()
        ? std::string (measure::toString (*currentSustainDetectorKind()))
        : (art.sustainOnset.has_value() ? art.sustainOnset->kind
                                         : std::string (schemas::kDefaultSustainOnsetDetector));

    const auto wantKey = sanitiseForCellId (r.displayName.toStdString());

    std::vector<widgets::CellInspectorEntry> entries;
    std::vector<widgets::CellInspectorEntry> silentFallbackEntries;
    for (const auto& cell : manifest.cells)
    {
        if (cell.status != schemas::CellStatus::Done)
            continue;
        const auto parsed = parseCellId (cell.cellId);
        if (! parsed.has_value() || parsed->warmup)
            continue;
        if (parsed->articulationKey != wantKey)
            continue;
        if (r.velocity.has_value() && parsed->velocity != *r.velocity)
            continue;
        if (r.cc1.has_value() && parsed->cc1.value_or (-1) != *r.cc1)
            continue;
        if (r.cc11.has_value() && parsed->cc11.value_or (-1) != *r.cc11)
            continue;
        if (r.isLegatoAttack)
        {
            if (r.note.has_value()
                && parsed->startNote.value_or (parsed->note) != *r.note)
                continue;
        }
        else
        {
            if (r.note.has_value() && parsed->note != *r.note)
                continue;
            if (r.noteStart.has_value()
                && parsed->startNote.value_or (-1) != *r.noteStart)
                continue;
            if (r.direction.has_value()
                && parsed->direction.value_or (std::string{}) != *r.direction)
                continue;
        }

        const auto featFile = runDir.getChildFile (cell.featuresPath);
        bool isSilent = false;
        if (featFile.existsAsFile())
        {
            if (const auto m = readFeatures (featFile);
                m.has_value() && m->peakDbfs.has_value() && *m->peakDbfs < schemas::kSilentCellFloorDbfs)
            {
                isSilent = true;
            }
        }

        widgets::CellInspectorEntry e;
        e.wavFile         = runDir.getChildFile (cell.audioPath);
        e.featuresFile    = featFile;
        e.label           = juce::String (cell.cellId);
        e.type            = r.type;
        e.destinationNote = parsed->note;
        e.startNote       = parsed->startNote;
        e.holdFirstMs     = holdFirstMs;
        e.direction       = parsed->direction;
        e.activeOnsetDetector        = activeOnset;
        e.detectorConfig             = currentDetectorConfig();
        e.activeLegatoOnsetDetector  = activeLegato;
        e.legatoDetectorConfig       = currentLegatoDetectorConfig();
        e.activeSustainOnsetDetector = activeSustain;
        e.sustainDetectorConfig      = currentSustainDetectorConfig();
        e.inspectLegatoAttack        = r.isLegatoAttack;
        if (isSilent)
            silentFallbackEntries.push_back (std::move (e));
        else
            entries.push_back (std::move (e));
    }

    if (entries.empty())
        entries = std::move (silentFallbackEntries);

    if (entries.empty())
    {
        statusLabel.setText ("No cell WAVs match the selected row.",
                              juce::dontSendNotification);
        return;
    }

    auto noteTitle = juce::String();
    if (r.note.has_value())
    {
        if (r.noteStart.has_value())
            noteTitle = " note=" + midiNoteName (*r.noteStart)
                            + app::utf8 (u8"→") + midiNoteName (*r.note);
        else
            noteTitle = " note=" + midiNoteName (*r.note);
    }
    const juce::String title = r.displayName
                                  + (r.type == schemas::ArticulationType::Legato
                                        ? (r.isLegatoAttack ? juce::String (" (attack)")
                                                            : juce::String (" (transition)"))
                                        : juce::String())
                                  + (r.velocity.has_value()
                                        ? " vel=" + juce::String (*r.velocity) : juce::String())
                                  + noteTitle
                                  + (r.direction.has_value()
                                        ? juce::String (" ")
                                              + juce::String (juce::CharPointer_UTF8 (r.direction->c_str()))
                                        : juce::String());

    inspectorWindow.reset();
    juce::Component::SafePointer<AnalyzePage> safeSelf (this);
    inspectorWindow = std::make_unique<widgets::CellInspectorWindow> (
        title, std::move (entries),
        [safeSelf]
        {
            if (safeSelf != nullptr)
                safeSelf->inspectorWindow.reset();
        },
        previewPlayer);
}

void AnalyzePage::runAnalysis()
{
    // Run analysis is now a two-phase operation:
    //   1. Trigger a staleness-aware reload: per-cell, compare each
    //      cell's stored detector-config snapshot against the
    //      articulation's current YAML config and re-run + persist
    //      when stale.  The Analyze tab's page-level overrides do NOT
    //      participate in this persist step — they're applied
    //      in-memory by the existing overlay path.
    //   2. After the reload completes (asynchronously, via
    //      applyReloadOutput), write the per-articulation
    //      recommendation back to the article YAMLs (the original
    //      `runAnalysis` body, factored into `writeRecommendations`).
    runAnalysisPending = true;
    statusLabel.setText (app::utf8 (
        u8"Running analysis — re-running detectors on cells with stale parameters…"),
        juce::dontSendNotification);

    const auto runDir = currentRunDir();
    const auto manifestFile = runDir.getChildFile ("manifest.yaml");
    if (! manifestFile.existsAsFile())
    {
        statusLabel.setText ("manifest.yaml not found.", juce::dontSendNotification);
        runAnalysisPending = false;
        return;
    }

    ReloadSnapshot snap;
    snap.runDir             = runDir;
    snap.articulationFiles  = project.articulationFiles();
    snap.byVel              = splitByVelocityToggle .getToggleState();
    snap.byPit              = splitByPitchToggle    .getToggleState();
    snap.byDir              = splitByDirectionToggle.getToggleState();
    snap.byCc1              = splitByCc1Toggle      .getToggleState();
    snap.byCc11             = splitByCc11Toggle     .getToggleState();
    snap.shortCfg           = currentDetectorConfig();
    snap.legatoCfg          = currentLegatoDetectorConfig();
    snap.sustainCfg         = currentSustainDetectorConfig();
    snap.shortKind          = currentDetectorKind();
    snap.legatoKind         = currentLegatoDetectorKind();
    snap.sustainKind        = currentSustainDetectorKind();
    if (auto k = currentDetectorKind(); k.has_value())
        snap.shortDetectorName = measure::toString (*k);
    if (auto k = currentLegatoDetectorKind(); k.has_value())
        snap.legatoDetectorName = measure::toString (*k);
    if (auto k = currentSustainDetectorKind(); k.has_value())
        snap.sustainDetectorName = measure::toString (*k);
    snap.persistStaleConfigs = true;

    spawnReloadJob (std::move (snap), ++reloadGeneration);
}

void AnalyzePage::writeRecommendations()
{
    if (perArticulation.empty())
        return;

    // When the user picked an explicit detector in the combo, persist
    // that choice back to each articulation so the next session opens
    // with the same view default.  An "Auto" pick leaves the YAML alone.
    std::string explicitShortDetector;
    if (auto k = currentDetectorKind(); k.has_value())
        explicitShortDetector = measure::toString (*k);
    std::string explicitLegatoDetector;
    if (auto k = currentLegatoDetectorKind(); k.has_value())
        explicitLegatoDetector = measure::toString (*k);
    std::string explicitSustainDetector;
    if (auto k = currentSustainDetectorKind(); k.has_value())
        explicitSustainDetector = measure::toString (*k);

    int written = 0;
    int errors  = 0;
    // perArticulation (page-override view) and perArticulationArticle
    // (article-config view) come out of the same reload in matching
    // order — index into both with the same `i`.
    const auto numArts = std::min (perArticulation.size(),
                                     perArticulationArticle.size());
    for (std::size_t i = 0; i < numArts; ++i)
    {
        const auto& ar     = perArticulation[i];
        const auto& arArt  = perArticulationArticle[i];

        // Skip articulations that didn't produce any cells in the run —
        // we don't want to wipe a previously-good recommendation just
        // because the user re-analyzed a different run dir.
        if (arArt.totalN == 0 && arArt.attackTotalN == 0)
            continue;
        try
        {
            // Persist the *article-config* recommendation — that's the
            // value computed from each cell's stored detector results
            // (`metrics.*_onset_ms`) which the per-cell features YAML
            // already reflects after the staleness pass.  Page-level
            // overrides influence the on-screen table but never touch
            // disk, per the page-level "no persist" contract.
            if (arArt.totalN > 0)
            {
                analysis::writeBackRecommendation (arArt.file, arArt.rec);
                log.appendLine (arArt.displayName
                                    + app::utf8 (u8" — articulation config: recommended_track_delay_ms = ")
                                    + juce::String (arArt.rec.recommendedTrackDelayMs)
                                    + " (written to YAML)");
            }
            if (arArt.attackTotalN > 0 && arArt.attackRec.has_value())
            {
                analysis::writeBackAttackRecommendation (arArt.file, *arArt.attackRec);
                log.appendLine (arArt.displayName
                                    + app::utf8 (u8" (attack) — articulation config: recommended_attack_delay_ms = ")
                                    + juce::String (arArt.attackRec->recommendedTrackDelayMs)
                                    + " (written to YAML)");
            }
            if (! arArt.rec.warnings.empty() || arArt.rec.medianTimeToSilenceMs.has_value())
            {
                juce::StringArray parts;
                if (arArt.rec.medianTimeToSilenceMs.has_value())
                    parts.add ("Release: ~" + juce::String (std::lround (*arArt.rec.medianTimeToSilenceMs)) + " ms");
                for (const auto& w : arArt.rec.warnings)
                    parts.add (juce::String::fromUTF8 (w.c_str()));
                log.appendLine ("  notes: " + parts.joinIntoString ("; "));
            }
            // Only emit the second line when the page overrides
            // actually produced a different recommendation; otherwise
            // the log would be noisy with duplicates.
            if (ar.totalN > 0
                && ar.rec.recommendedTrackDelayMs != arArt.rec.recommendedTrackDelayMs)
            {
                log.appendLine (ar.displayName
                                    + app::utf8 (u8" — current Analyze-page overrides: recommended_track_delay_ms = ")
                                    + juce::String (ar.rec.recommendedTrackDelayMs)
                                    + " (preview only, not persisted)");
            }
            if (! explicitShortDetector.empty())
            {
                io::YamlIO::mutate (arArt.file, [&] (YAML::Node& n)
                {
                    YAML::Node so = n["short_onset"] ? n["short_onset"]
                                                         : YAML::Node (YAML::NodeType::Map);
                    so["kind"]      = explicitShortDetector;
                    n["short_onset"] = so;
                });
            }
            if (! explicitLegatoDetector.empty())
            {
                io::YamlIO::mutate (arArt.file, [&] (YAML::Node& n)
                {
                    YAML::Node lo = n["legato_onset"] ? n["legato_onset"]
                                                         : YAML::Node (YAML::NodeType::Map);
                    lo["kind"]        = explicitLegatoDetector;
                    n["legato_onset"] = lo;
                });
            }
            if (! explicitSustainDetector.empty())
            {
                io::YamlIO::mutate (arArt.file, [&] (YAML::Node& n)
                {
                    YAML::Node so = n["sustain_onset"] ? n["sustain_onset"]
                                                          : YAML::Node (YAML::NodeType::Map);
                    so["kind"]         = explicitSustainDetector;
                    n["sustain_onset"] = so;
                });
            }
            ++written;
        }
        catch (const std::exception& e)
        {
            log.appendLine (arArt.displayName + app::utf8 (u8": write-back failed — ") + e.what());
            ++errors;
        }
    }

    statusLabel.setText (
        juce::String ("Wrote ") + juce::String (written) + " recommendations"
            + (errors > 0 ? juce::String (", ") + juce::String (errors) + " errors"
                          : juce::String()),
        juce::dontSendNotification);

    if (onProjectMutated)
        onProjectMutated();
}

// ── TableListBoxModel ───────────────────────────────────────────────────────

int AnalyzePage::getNumRows() { return static_cast<int> (rows.size()); }

void AnalyzePage::cellDoubleClicked (int rowNumber, int /*columnId*/,
                                       const juce::MouseEvent& /*e*/)
{
    if (rowNumber < 0 || rowNumber >= static_cast<int> (rows.size()))
        return;
    // TableListBox already moved the selection to `rowNumber` before
    // dispatching the double-click, so the shared inspector helper
    // picks up the correct row on its own.
    openInspectorForSelectedRow();
}

void AnalyzePage::sortOrderChanged (int newSortColumnId, bool isForwards)
{
    if (newSortColumnId <= 0)
        return;
    sortColumnId = newSortColumnId;
    sortForwards = isForwards;
    sortRows();
    table.updateContent();
    table.repaint();
}

void AnalyzePage::sortRows()
{
    const int  col = sortColumnId;
    const bool asc = sortForwards;

    auto cmpDouble = [] (double a, double b) noexcept -> int
    {
        return (a < b) ? -1 : ((a > b) ? 1 : 0);
    };
    auto cmpInt = [] (int a, int b) noexcept -> int
    {
        return (a < b) ? -1 : ((a > b) ? 1 : 0);
    };

    std::stable_sort (rows.begin(), rows.end(), [&] (const Row& a, const Row& b)
    {
        // Keep missing / empty values at the bottom regardless of sort direction.
        auto cmpOptInt = [&] (const std::optional<int>& oa, const std::optional<int>& ob) -> std::optional<bool>
        {
            if (oa.has_value() != ob.has_value())
                return oa.has_value();
            if (! oa.has_value())
                return std::nullopt;
            const int c = cmpInt (*oa, *ob);
            if (c != 0)
                return asc ? (c < 0) : (c > 0);
            return std::nullopt;
        };

        auto cmpMetric = [&] (bool hasA, double va, bool hasB, double vb) -> std::optional<bool>
        {
            if (hasA != hasB)
                return hasA;
            if (! hasA)
                return std::nullopt;
            const int c = cmpDouble (va, vb);
            if (c != 0)
                return asc ? (c < 0) : (c > 0);
            return std::nullopt;
        };

        int primary = 0;
        switch (col)
        {
            case kColName:
                primary = a.displayName.compareIgnoreCase (b.displayName);
                if (primary == 0 && a.isLegatoAttack != b.isLegatoAttack)
                    primary = a.isLegatoAttack ? -1 : 1;
                break;
            case kColType:
                primary = juce::String (schemas::toString (a.type))
                              .compareIgnoreCase (schemas::toString (b.type));
                break;
            case kColVelocity:
                if (auto r = cmpOptInt (a.velocity, b.velocity); r.has_value()) return *r;
                break;
            case kColCc1:
                if (auto r = cmpOptInt (a.cc1, b.cc1); r.has_value()) return *r;
                break;
            case kColCc11:
                if (auto r = cmpOptInt (a.cc11, b.cc11); r.has_value()) return *r;
                break;
            case kColNote:
                if (a.note.has_value() != b.note.has_value())
                    return a.note.has_value();
                if (a.note.has_value())
                {
                    int c = cmpInt (a.noteStart.value_or (-1), b.noteStart.value_or (-1));
                    if (c == 0)
                        c = cmpInt (*a.note, *b.note);
                    primary = c;
                }
                break;
            case kColDir:
            {
                const bool ha = a.direction.has_value() && ! a.direction->empty();
                const bool hb = b.direction.has_value() && ! b.direction->empty();
                if (ha != hb)
                    return ha;
                if (ha)
                    primary = a.direction->compare (*b.direction);
                break;
            }
            case kColN:
                primary = cmpInt (a.totalN, b.totalN);
                break;
            case kColMedian:
                if (auto r = cmpMetric (a.totalN > 0, a.medianMs, b.totalN > 0, b.medianMs); r.has_value())
                    return *r;
                break;
            case kColIqr:
                if (auto r = cmpMetric (a.totalN > 0, a.iqrMs, b.totalN > 0, b.iqrMs); r.has_value())
                    return *r;
                break;
            case kColCi95:
                if (auto r = cmpMetric (a.totalN > 0, a.ci95HighMs - a.ci95LowMs,
                                        b.totalN > 0, b.ci95HighMs - b.ci95LowMs); r.has_value())
                    return *r;
                break;
            case kColRec:
                if (auto r = cmpMetric (a.totalN > 0, static_cast<double> (a.recommendedDelayMs),
                                        b.totalN > 0, static_cast<double> (b.recommendedDelayMs)); r.has_value())
                    return *r;
                break;
            case kColManualAvg:
                if (auto r = cmpMetric (a.manualAvgMs.has_value(), a.manualAvgMs.value_or (0.0),
                                        b.manualAvgMs.has_value(), b.manualAvgMs.value_or (0.0)); r.has_value())
                    return *r;
                break;
            case kColManualN:
                primary = cmpInt (a.manualN, b.manualN);
                break;
            case kColNotes:
            {
                const bool ha = a.notes.isNotEmpty();
                const bool hb = b.notes.isNotEmpty();
                if (ha != hb)
                    return ha;
                if (ha)
                    primary = a.notes.compareIgnoreCase (b.notes);
                break;
            }
            default:
                break;
        }

        if (primary != 0)
            return asc ? (primary < 0) : (primary > 0);

        // Deterministic tie-break: articulation name, attack-before-transition, split keys.
        if (const int c = a.displayName.compareIgnoreCase (b.displayName); c != 0)
            return c < 0;
        if (a.isLegatoAttack != b.isLegatoAttack)
            return a.isLegatoAttack;
        if (a.velocity != b.velocity)
            return a.velocity.value_or (-1) < b.velocity.value_or (-1);
        if (a.noteStart != b.noteStart)
            return a.noteStart.value_or (-1) < b.noteStart.value_or (-1);
        if (a.note != b.note)
            return a.note.value_or (-1) < b.note.value_or (-1);
        return a.direction.value_or (std::string{}) < b.direction.value_or (std::string{});
    });
}

void AnalyzePage::paintRowBackground (juce::Graphics& g, int row, int w, int h, bool selected)
{
    juce::ignoreUnused (row, w);
    g.fillAll (selected ? theme::accent().withAlpha (0.15f)
                          : theme::surface());
    g.setColour (theme::border());
    g.fillRect (0, h - 1, w, 1);
}

void AnalyzePage::paintCell (juce::Graphics& g, int row, int columnId,
                              int width, int height, bool /*selected*/)
{
    if (row < 0 || row >= static_cast<int> (rows.size()))
        return;
    const auto& r = rows[static_cast<std::size_t> (row)];

    g.setColour (theme::text());
    g.setFont (juce::FontOptions (12.0f));

    const auto pad = 6;
    juce::String text;
    auto justify = juce::Justification::centredLeft;

    auto fmtMs = [] (double v) { return juce::String (v, 2); };

    switch (columnId)
    {
        case kColName:
            text = r.displayName;
            if (r.type == schemas::ArticulationType::Legato)
                text += r.isLegatoAttack ? " (attack)" : " (transition)";
            break;
        case kColType:    text = juce::String (schemas::toString (r.type)); break;
        case kColVelocity:
            if (r.velocity.has_value())
                text = juce::String (*r.velocity);
            justify = juce::Justification::centredRight;
            break;
        case kColCc1:
            if (r.cc1.has_value())
                text = juce::String (*r.cc1);
            justify = juce::Justification::centredRight;
            break;
        case kColCc11:
            if (r.cc11.has_value())
                text = juce::String (*r.cc11);
            justify = juce::Justification::centredRight;
            break;
        case kColNote:
            if (r.note.has_value())
            {
                if (r.noteStart.has_value())
                    text = midiNoteName (*r.noteStart) + app::utf8 (u8"→")
                              + midiNoteName (*r.note);
                else
                    text = midiNoteName (*r.note);
            }
            justify = juce::Justification::centred;
            break;
        case kColDir:
            if (r.direction.has_value() && ! r.direction->empty())
                text = juce::String (juce::CharPointer_UTF8 (r.direction->c_str()));
            justify = juce::Justification::centred;
            break;
        case kColN:       text = juce::String (r.totalN);
                          justify = juce::Justification::centredRight; break;
        case kColMedian:  text = r.totalN > 0 ? fmtMs (r.medianMs) : juce::String();
                          justify = juce::Justification::centredRight; break;
        case kColIqr:     text = r.totalN > 0 ? fmtMs (r.iqrMs) : juce::String();
                          justify = juce::Justification::centredRight; break;
        case kColCi95:    text = r.totalN > 0
                              ? (juce::String (r.ci95LowMs, 1) + app::utf8 (u8"–")
                                 + juce::String (r.ci95HighMs, 1))
                              : juce::String();
                          justify = juce::Justification::centredRight; break;
        case kColRec:     text = r.totalN > 0 ? juce::String (r.recommendedDelayMs)
                                                  : juce::String();
                          justify = juce::Justification::centredRight; break;
        case kColManualAvg:
            if (r.manualAvgMs.has_value())
                text = juce::String (*r.manualAvgMs, 2);
            justify = juce::Justification::centredRight;
            break;
        case kColManualN:
            if (r.manualN > 0)
                text = juce::String (r.manualN);
            justify = juce::Justification::centredRight;
            break;
        case kColNotes:
            text = r.notes;
            if (text.isNotEmpty())
                g.setColour (r.hasWarnings ? theme::accent() : theme::textDim());
            break;
        default: break;
    }

    g.drawText (text, pad, 0, width - 2 * pad, height,
                  justify, true);
}

void AnalyzePage::exportHtmlReport()
{
    const auto runDir = currentRunDir();
    if (! runDir.isDirectory() || ! runDir.getChildFile ("manifest.yaml").existsAsFile())
    {
        statusLabel.setText ("Pick a valid run directory before exporting a report.",
                              juce::dontSendNotification);
        return;
    }

    const auto defaultFile = project.root().getChildFile ("report.html");
    reportChooser = std::make_unique<juce::FileChooser> (
        "Export HTML Analysis Report",
        defaultFile,
        "*.html");

    const auto flags = juce::FileBrowserComponent::saveMode
                       | juce::FileBrowserComponent::canSelectFiles
                       | juce::FileBrowserComponent::warnAboutOverwriting;

    juce::Component::SafePointer<AnalyzePage> safeSelf (this);
    reportChooser->launchAsync (flags, [safeSelf, runDir] (const juce::FileChooser& fc)
    {
        if (safeSelf == nullptr)
            return;
        auto target = fc.getResult();
        if (target == juce::File())
            return;
        if (! target.hasFileExtension (".html") && ! target.hasFileExtension (".htm"))
            target = target.withFileExtension (".html");

        analysis::HtmlReportOptions opts;
        if (const auto k = safeSelf->currentDetectorKind(); k.has_value())
            opts.shortDetectorOverride = measure::toString (*k);
        if (const auto k = safeSelf->currentLegatoDetectorKind(); k.has_value())
            opts.legatoDetectorOverride = measure::toString (*k);
        if (const auto k = safeSelf->currentSustainDetectorKind(); k.has_value())
            opts.sustainDetectorOverride = measure::toString (*k);

        const auto res = analysis::writeHtmlReport (safeSelf->project, runDir, target, opts);
        if (! res.ok)
        {
            safeSelf->log.appendLine ("Report export failed: " + res.errorMessage);
            safeSelf->statusLabel.setText ("Report export failed.", juce::dontSendNotification);
            return;
        }

        safeSelf->log.appendLine ("Exported HTML report ("
                                  + juce::String (res.articulationRowCount) + " rows, "
                                  + juce::String (res.totalCellsIncluded) + " cells): "
                                  + res.outputFile.getFullPathName());
        safeSelf->statusLabel.setText ("Exported " + res.outputFile.getFileName(),
                                       juce::dontSendNotification);
        res.outputFile.startAsProcess();
    });
}

}  // namespace vstdelayest::ui::pages
