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
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include "YinPitchDetector.h"
#include "../measure/LegatoOnsetDetector.h"
#include "../measure/OnsetDetector.h"
#include "../measure/SustainOnsetDetector.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::analysis
{

// ── Schema → measure-detector config translators ─────────────────────────────

[[nodiscard]] measure::OnsetDetectorConfig        toOnsetCfg   (const schemas::ShortOnsetConfig& s);
[[nodiscard]] measure::LegatoOnsetDetectorConfig  toLegatoCfg  (const schemas::LegatoOnsetConfig& s);
[[nodiscard]] measure::SustainOnsetDetectorConfig toSustainCfg (const schemas::SustainOnsetConfig& s);

// ── Feature YAML reading & metric selection ──────────────────────────────────

/** Parsed subset of a cell's `features/<cell_id>.yaml` used by the Analyze
 *  tab, HTML report generator, and batch runner. */
struct CellMetricsRead
{
    std::optional<double>         threshold;
    std::optional<double>         peak;
    std::optional<double>         ninetyPct;
    std::optional<double>         pitch;
    std::map<std::string, double> onsetByDetector;
    std::map<std::string, double> legatoOnsetByDetector;
    std::map<std::string, double> sustainOnsetByDetector;
    std::optional<double>         sustainLevelDbfs;
    std::optional<double>         peakDbfs;
    std::optional<double>         timeToSilenceMs;
    std::optional<double>         postAttackPitchConfidence;

    schemas::ShortOnsetConfig     shortOnsetConfigSnapshot   {};
    schemas::SustainOnsetConfig   sustainOnsetConfigSnapshot {};
    schemas::LegatoOnsetConfig    legatoOnsetConfigSnapshot  {};

    std::optional<double>         manualAnchorMs;
    std::optional<double>         manualAttackAnchorMs;
};

/** Load a cell's features YAML.  Returns std::nullopt on missing/invalid file. */
[[nodiscard]] std::optional<CellMetricsRead> readCellFeatures (const juce::File& file);

/** True when `peak_dbfs` is present and falls below `schemas::kSilentCellFloorDbfs`. */
[[nodiscard]] bool isSilentCell (const CellMetricsRead& m) noexcept;

/** Pick the headline metric (ms) for an articulation's primary row (Short,
 *  Sustain, Trill, or Legato transition), honoring any explicit detector
 *  override, then the articulation's saved detector, then shared schema
 *  defaults, with legacy metric fallbacks. */
[[nodiscard]] std::optional<double> pickPrimaryMetric (
    const schemas::Articulation& art,
    const CellMetricsRead&       m,
    const std::string&           shortDetectorOverride   = {},
    const std::string&           legatoDetectorOverride  = {},
    const std::string&           sustainDetectorOverride = {});

/** Pick the Legato Note-1 (attack) metric (ms) from `sustainOnsetByDetector`. */
[[nodiscard]] std::optional<double> pickLegatoAttackMetric (
    const schemas::Articulation& art,
    const CellMetricsRead&       m,
    const std::string&           sustainDetectorOverride = {});

// ── Cached audio + headless onset recomputation ──────────────────────────────

/** Decoded WAV + cached YIN pitch frames for one cell, reused across live
 *  detector slider drags without hitting disk repeatedly. */
struct CachedCellAudio
{
    juce::AudioBuffer<float> audio;
    int                      sampleRate { 48000 };
    int                      pdcSamples { 0 };
    std::vector<PitchFrame>  pitchFrames;
};

[[nodiscard]] std::optional<double> recomputeShortOnsetMs (
    const CachedCellAudio&              cell,
    measure::OnsetDetectorKind          kind,
    const measure::OnsetDetectorConfig& cfg);

[[nodiscard]] std::optional<double> recomputeLegatoOnsetMs (
    const CachedCellAudio&                    cell,
    measure::LegatoOnsetDetectorKind          kind,
    const measure::LegatoOnsetDetectorConfig& cfg,
    int note1MidiNote, int note2MidiNote,
    int holdFirstMs = 1000);

[[nodiscard]] std::optional<double> recomputeSustainOnsetMs (
    const CachedCellAudio&                     cell,
    measure::SustainOnsetDetectorKind          kind,
    const measure::SustainOnsetDetectorConfig& cfg,
    int midiNote, float sustainLevelDbfs);

[[nodiscard]] std::optional<double> recomputeLegatoAttackOnsetMs (
    const CachedCellAudio&                     cell,
    measure::SustainOnsetDetectorKind          kind,
    const measure::SustainOnsetDetectorConfig& cfg,
    int note1MidiNote, int holdFirstMs = 1000);

}  // namespace vstdelayest::analysis
