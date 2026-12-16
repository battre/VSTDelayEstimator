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
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include "YinPitchDetector.h"
#include "../measure/LegatoOnsetDetector.h"
#include "../measure/OnsetDetector.h"
#include "../measure/SustainOnsetDetector.h"
#include "../schemas/Articulation.h"

namespace vstdelayest::analysis
{

/** Per-cell descriptor handed to `loadAndAnalyseCell` (and `CellInspectorWindow`).
 *  Carries everything needed to load the rendered WAV, parse the features YAML,
 *  re-run onset detectors with live parameters, and compute visualization traces. */
struct CellAnalysisInput
{
    juce::File              wavFile;
    juce::File              featuresFile;
    juce::String            label;
    schemas::ArticulationType type { schemas::ArticulationType::Sustain };
    int                     destinationNote { 60 };
    std::optional<int>      startNote;
    int                     holdFirstMs     { 1000 };  ///< legato only
    std::optional<std::string> direction;              ///< "up"/"down" for legato
    std::string             activeOnsetDetector;
    measure::OnsetDetectorConfig        detectorConfig {};
    measure::LegatoOnsetDetectorConfig  legatoDetectorConfig {};
    std::string             activeLegatoOnsetDetector;
    measure::SustainOnsetDetectorConfig sustainDetectorConfig {};
    std::string             activeSustainOnsetDetector;
    bool                    inspectLegatoAttack     { false };
    int                     soundingOffsetSemitones { 0 };
};

/** Spectral flux + HFC frame series alongside their common centred time axis. */
struct StftSeries
{
    std::vector<double> timesSec;
    std::vector<float>  flux;
    std::vector<float>  hfc;
};

/** Headless per-cell analysis bundle: audio buffer, detector onset markers,
 *  pitch/RMS/spectral traces, and metadata for UI inspection or unit testing. */
struct CellAnalysis
{
    juce::AudioBuffer<float>          audio;
    int                               sampleRate { 48000 };
    int                               pdcSamples { 0 };

    std::vector<PitchFrame>           pitchFrames;
    std::vector<float>                rmsEnvelope;
    int                               rmsHopSamples { 0 };

    std::vector<float>                rmsDerivativeEnvelope;
    std::vector<float>                patWeightEnvelope;
    std::vector<float>                hpRmsEnvelope;
    std::vector<double>               stftTimesSec;
    std::vector<float>                spectralFluxFrames;
    std::vector<float>                hfcFrames;

    // Markers in seconds, anchored at the start of the rendered (sliced) WAV.
    double                            note1OnSec { 0.0 };
    double                            note2OnSec { 0.0 };
    std::optional<double>             time90PctSec;
    std::optional<double>             timePitchArrivalSec;
    std::map<std::string, double>     onsetByDetectorSec;
    measure::OnsetDetectorConfig      detectorConfig {};
    float                             rmsDerivativeFloor { 0.0f };
    double                            targetHz { 0.0 };
    double                            startHz  { 0.0 };
    bool                              isLegato       { false };
    bool                              isSustain      { false };
    bool                              isLegatoAttack { false };
    juce::String                      headerLabel;
    std::string                       activeOnsetDetector;
    std::optional<double>             manualAnchorSec;

    // Legato detection
    std::map<std::string, double>       legatoOnsetByDetectorSec;
    measure::LegatoOnsetDetectorConfig  legatoDetectorConfig {};
    std::string                         activeLegatoOnsetDetector;
    std::vector<PitchFrame>             pitchFramesForLegato;
    std::vector<float>                  pitchSlopeEnvelope;
    std::vector<measure::LegatoTraceFrame> targetedFluxFrames;
    std::vector<measure::LegatoTraceFrame> harmonicBalanceFrames;
    int                                 note1MidiNote { 60 };
    int                                 note2MidiNote { 60 };

    // Sustain detection
    std::map<std::string, double>        sustainOnsetByDetectorSec;
    measure::SustainOnsetDetectorConfig  sustainDetectorConfig {};
    std::string                          activeSustainOnsetDetector;
};

[[nodiscard]] double midiToHz (int note) noexcept;

[[nodiscard]] std::vector<float> computeRmsEnvelope (
    const juce::AudioBuffer<float>& audio,
    int sampleRate, int hopSamples, int windowSamples);

[[nodiscard]] juce::AudioBuffer<float> highPassCopy (
    const juce::AudioBuffer<float>& src,
    int sampleRate, double cutoffHz);

[[nodiscard]] StftSeries computeStftSeries (
    const juce::AudioBuffer<float>& audio,
    int sampleRate, int searchStartSample = 0);

[[nodiscard]] juce::String formatDetectorLabel (
    const std::string& name, const measure::OnsetDetectorConfig& cfg);

[[nodiscard]] juce::String formatLegatoDetectorLabel (
    const std::string& name, const measure::LegatoOnsetDetectorConfig& cfg);

[[nodiscard]] juce::String formatSustainDetectorLabel (
    const std::string& name, const measure::SustainOnsetDetectorConfig& cfg);

[[nodiscard]] juce::String formatActiveDetectorLabel (const CellAnalysis& a);

[[nodiscard]] CellAnalysis loadAndAnalyseCell (
    const CellAnalysisInput& cell,
    juce::AudioFormatManager& formats);

}  // namespace vstdelayest::analysis
