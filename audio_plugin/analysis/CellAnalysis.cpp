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
#include "CellAnalysis.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>

#include <juce_dsp/juce_dsp.h>

#include "../app/Utf8.h"
#include "../io/YamlIO.h"
#include "../measure/Features.h"
#include "../measure/Strategies.h"

namespace vstdelayest::analysis
{

namespace
{
constexpr int kPreRollMs   = 100;  ///< mirrors Strategies.cpp
constexpr int kRmsHopMs    = 1;
constexpr int kRmsWindowMs = 3;
}  // namespace

double midiToHz (int note) noexcept
{
    return 440.0 * std::pow (2.0, (note - 69) / 12.0);
}

std::vector<float> computeRmsEnvelope (const juce::AudioBuffer<float>& audio,
                                       int sampleRate, int hopSamples,
                                       int windowSamples)
{
    std::vector<float> out;
    const int n = audio.getNumSamples();
    if (n <= 0 || hopSamples <= 0 || windowSamples <= 0)
        return out;

    juce::AudioBuffer<float> mono (1, n);
    mono.clear();
    const int channels = std::max (1, audio.getNumChannels());
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        mono.addFrom (0, 0, audio, ch, 0, n, 1.0f / static_cast<float> (channels));
    const auto* x = mono.getReadPointer (0);

    for (int start = 0; start + windowSamples <= n; start += hopSamples)
    {
        double s = 0.0;
        for (int i = 0; i < windowSamples; ++i)
            s += static_cast<double> (x[start + i]) * x[start + i];
        out.push_back (static_cast<float> (std::sqrt (s / windowSamples)));
    }
    juce::ignoreUnused (sampleRate);
    return out;
}

juce::AudioBuffer<float> highPassCopy (const juce::AudioBuffer<float>& src,
                                       int sampleRate, double cutoffHz)
{
    const int totalSamples = src.getNumSamples();
    juce::AudioBuffer<float> out (src.getNumChannels(), totalSamples);
    if (src.getNumChannels() <= 0 || totalSamples <= 0 || sampleRate < 4)
    {
        out.clear();
        return out;
    }
    const double fs    = static_cast<double> (sampleRate);
    const double fc    = std::clamp (cutoffHz, 1.0, 0.49 * fs);
    const double omega = juce::MathConstants<double>::twoPi * fc / fs;
    const double cosW  = std::cos (omega);
    const double sinW  = std::sin (omega);
    const double q     = std::numbers::sqrt2 * 0.5;
    const double alpha = sinW / (2.0 * q);
    const double a0    = 1.0 + alpha;
    const double b0    =  ((1.0 + cosW) * 0.5) / a0;
    const double b1    = -(1.0 + cosW)         / a0;
    const double b2    =  ((1.0 + cosW) * 0.5) / a0;
    const double a1    = (-2.0 * cosW)         / a0;
    const double a2    = (1.0 - alpha)         / a0;

    std::vector<double> forward (static_cast<std::size_t> (totalSamples), 0.0);
    for (int ch = 0; ch < src.getNumChannels(); ++ch)
    {
        const auto* in = src.getReadPointer (ch);
        auto*       o  = out.getWritePointer (ch);
        double z1 = 0.0, z2 = 0.0;
        for (int i = 0; i < totalSamples; ++i)
        {
            const double x = static_cast<double> (in[i]);
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            forward[static_cast<std::size_t> (i)] = y;
        }
        z1 = 0.0;
        z2 = 0.0;
        for (int i = totalSamples - 1; i >= 0; --i)
        {
            const double x = forward[static_cast<std::size_t> (i)];
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            o[i] = static_cast<float> (y);
        }
    }
    return out;
}

StftSeries computeStftSeries (const juce::AudioBuffer<float>& audio,
                              int sampleRate,
                              int searchStartSample)
{
    constexpr int kFftSize = 1024;
    constexpr int kHopSize = 256;

    StftSeries s;
    if (audio.getNumSamples() < kFftSize || audio.getNumChannels() <= 0 || sampleRate <= 0)
        return s;

    juce::AudioBuffer<float> mono (1, audio.getNumSamples());
    mono.clear();
    const int channels = std::max (1, audio.getNumChannels());
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        mono.addFrom (0, 0, audio, ch, 0, audio.getNumSamples(), 1.0f / static_cast<float> (channels));

    const auto* x = mono.getReadPointer (0);
    const int numSamples   = mono.getNumSamples();
    const int clampedStart = std::clamp (searchStartSample, 0, numSamples);
    float peakAmp = 0.0f;
    for (int i = clampedStart; i < numSamples; ++i)
        peakAmp = std::max (peakAmp, std::abs (x[i]));
    if (peakAmp < 1.0e-6f)
        return s;
    const float invPeak = 1.0f / peakAmp;

    const int order = juce::roundToInt (std::log2 ((double) kFftSize));
    juce::dsp::FFT fft (order);
    constexpr std::size_t kNumBins = kFftSize / 2u;
    std::vector<float> work (kFftSize * 2u, 0.0f);
    std::vector<float> prevLogMag (kNumBins, 0.0f);
    std::vector<float> currLogMag (kNumBins, 0.0f);

    const double halfWinSec = (kFftSize * 0.5) / sampleRate;
    bool first = true;
    for (int start = 0; start + kFftSize <= numSamples; start += kHopSize)
    {
        for (int n = 0; n < kFftSize; ++n)
        {
            const float w = 0.5f
                - 0.5f * std::cos (juce::MathConstants<float>::twoPi
                                          * static_cast<float> (n)
                                          / static_cast<float> (kFftSize - 1));
            work[static_cast<std::size_t> (n)] = (x[start + n] * invPeak) * w;
        }
        std::fill (work.begin() + kFftSize, work.end(), 0.0f);
        fft.performRealOnlyForwardTransform (work.data());

        double frameHfc = 0.0;
        const float invCoherentGain = 4.0f / static_cast<float> (kFftSize);
        for (std::size_t k = 0; k < kNumBins; ++k)
        {
            const float re = work[2 * k];
            const float im = work[2 * k + 1];
            const float magSq = re * re + im * im;
            const float mag   = std::sqrt (magSq) * invCoherentGain;
            currLogMag[k] = std::log1p (100.0f * mag);
            if (k >= 1)
                frameHfc += static_cast<double> (k) * static_cast<double> (magSq);
        }

        float frameFlux = 0.0f;
        if (! first)
        {
            for (std::size_t k = 1; k < kNumBins; ++k)
            {
                float prevMax = prevLogMag[k];
                if (k > 0) prevMax = std::max (prevMax, prevLogMag[k - 1]);
                if (k + 1 < kNumBins) prevMax = std::max (prevMax, prevLogMag[k + 1]);
                const float diff = currLogMag[k] - prevMax;
                if (diff > 0.0f) frameFlux += diff;
            }
        }
        std::swap (prevLogMag, currLogMag);
        s.flux.push_back (frameFlux);
        s.hfc.push_back (static_cast<float> (frameHfc));
        s.timesSec.push_back (static_cast<double> (start) / sampleRate + halfWinSec);
        first = false;
    }
    return s;
}

juce::String formatDetectorLabel (const std::string& name,
                                  const measure::OnsetDetectorConfig& cfg)
{
    if (name == "absolute_threshold")
        return juce::String::formatted ("Absolute (%g dBFS)",
                                        static_cast<double> (cfg.absoluteDbfs));
    if (name == "peak_relative")
        return juce::String::formatted ("Peak Relative (%g dB)",
                                        static_cast<double> (cfg.peakRelativeDbBelowPeak));
    if (name == "rms_derivative")
        return juce::String::formatted ("RMS Derivative (%.0f %% of peak d/dt, %d ms)",
                                        cfg.rmsDtPeakFraction * 100.0,
                                        cfg.rmsWindowMs);
    if (name == "spectral_flux")
        return app::utf8 (u8"Spectral Flux (×")
               + juce::String::formatted ("%g)", cfg.spectralFluxRiseFactor);
    if (name == "hfc")
        return app::utf8 (u8"HFC (×")
               + juce::String::formatted ("%g)", cfg.hfcRiseFactor);
    if (name == "hp_rms_derivative")
        return juce::String::formatted ("HP-RMS Deriv (%g Hz, %.0f %% of peak d/dt)",
                                        cfg.highPassCutoffHz,
                                        cfg.rmsDtPeakFraction * 100.0);
    if (name == "perceptual_attack_time")
        return juce::String::formatted ("Perceptual Attack Time (%d ms)",
                                        cfg.rmsWindowMs);
    if (name == "early_peak_threshold")
        return juce::String::formatted ("Early-Peak Threshold (%g dB, %d ms)",
                                        static_cast<double> (cfg.earlyPeakDbBelow),
                                        cfg.earlyPeakWindowMs);
    return juce::String (name);
}

juce::String formatLegatoDetectorLabel (const std::string& name,
                                        const measure::LegatoOnsetDetectorConfig& cfg)
{
    if (name == "pitch_arrival")
        return app::utf8 (u8"Pitch Arrival (±")
               + juce::String::formatted ("%g", cfg.arrivalCentsTolerance)
               + app::utf8 (u8" ¢, ")
               + juce::String::formatted ("%d ms)", cfg.arrivalSustainMs);
    if (name == "pitch_departure")
        return app::utf8 (u8"Pitch Departure (±")
               + juce::String::formatted ("%g", cfg.departureCentsTolerance)
               + app::utf8 (u8" ¢)");
    if (name == "pitch_midpoint_crossing")
        return juce::String ("Pitch Midpoint Crossing");
    if (name == "pitch_slope_peak")
        return juce::String::formatted ("Pitch Slope Peak (%.0f %% of peak)",
                                        cfg.slopeDtPeakFraction * 100.0);
    if (name == "targeted_spectral_flux")
        return juce::String::formatted ("Targeted Spectral Flux (%d harm., %.0f %% of peak)",
                                        cfg.numHarmonics,
                                        cfg.fluxDtPeakFraction * 100.0);
    if (name == "harmonic_energy_balance")
        return juce::String::formatted ("Harmonic Energy Balance (%d harm., %.0f %%)",
                                        cfg.numHarmonics,
                                        static_cast<double> (cfg.balanceThreshold) * 100.0);
    return juce::String (name);
}

juce::String formatSustainDetectorLabel (const std::string& name,
                                         const measure::SustainOnsetDetectorConfig& cfg)
{
    if (name == "percent_of_sustain")
        return juce::String::formatted ("Percent of Sustain (%.0f %%)",
                                        cfg.sustainPercent * 100.0);
    if (name == "rms_derivative_peak")
        return juce::String::formatted ("Sustain RMS Deriv Peak (%.0f %% of peak, %d ms)",
                                        cfg.rmsDtPeakFraction * 100.0,
                                        cfg.rmsWindowMs);
    if (name == "pitch_arrival")
        return app::utf8 (u8"Sustain Pitch Arrival (±")
               + juce::String::formatted ("%g", cfg.arrivalCentsTolerance)
               + app::utf8 (u8" ¢, ")
               + juce::String::formatted ("%d ms)", cfg.arrivalSustainMs);
    if (name == "spectral_flux_peak")
        return juce::String::formatted ("Sustain Spectral Flux Peak (%.0f %% of peak)",
                                        cfg.fluxDtPeakFraction * 100.0);
    if (name == "perceptual_attack_time")
        return juce::String::formatted ("Sustain Perceptual Attack Time (%g dB floor)",
                                        static_cast<double> (cfg.rmsPeakFloorDb));
    if (name == "early_peak_threshold")
        return juce::String::formatted ("Early Peak Threshold (%g dB, %d ms)",
                                        static_cast<double> (cfg.earlyPeakDbBelow),
                                        cfg.earlyPeakWindowMs);
    return juce::String (name);
}

juce::String formatActiveDetectorLabel (const CellAnalysis& a)
{
    if (a.isLegato && ! a.activeLegatoOnsetDetector.empty())
        return formatLegatoDetectorLabel (a.activeLegatoOnsetDetector, a.legatoDetectorConfig);
    if (a.isSustain && ! a.activeSustainOnsetDetector.empty())
        return formatSustainDetectorLabel (a.activeSustainOnsetDetector, a.sustainDetectorConfig);
    if (! a.isLegato && ! a.isSustain && ! a.activeOnsetDetector.empty())
        return formatDetectorLabel (a.activeOnsetDetector, a.detectorConfig);
    return {};
}

CellAnalysis loadAndAnalyseCell (const CellAnalysisInput& cell,
                                 juce::AudioFormatManager& formats)
{
    CellAnalysis a;
    a.isLegatoAttack = (cell.type == schemas::ArticulationType::Legato && cell.inspectLegatoAttack);
    a.isLegato       = (cell.type == schemas::ArticulationType::Legato && ! cell.inspectLegatoAttack);
    a.isSustain      = (cell.type == schemas::ArticulationType::Sustain
                        || cell.type == schemas::ArticulationType::Trill
                        || cell.type == schemas::ArticulationType::FromPrefix
                        || a.isLegatoAttack);
    a.targetHz = a.isLegatoAttack
                     ? midiToHz (cell.startNote.value_or (cell.destinationNote))
                     : midiToHz (cell.destinationNote);
    if (cell.startNote.has_value() && ! a.isLegatoAttack)
        a.startHz = midiToHz (*cell.startNote);
    a.headerLabel                = cell.label;
    a.activeOnsetDetector        = cell.activeOnsetDetector;
    a.detectorConfig             = cell.detectorConfig;
    a.legatoDetectorConfig       = cell.legatoDetectorConfig;
    a.activeLegatoOnsetDetector  = cell.activeLegatoOnsetDetector;
    a.sustainDetectorConfig      = cell.sustainDetectorConfig;
    a.activeSustainOnsetDetector = cell.activeSustainOnsetDetector;
    a.note2MidiNote              = cell.destinationNote;
    a.note1MidiNote              = cell.startNote.value_or (cell.destinationNote);

    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (cell.wavFile));
    if (reader == nullptr)
        return a;

    a.sampleRate = static_cast<int> (reader->sampleRate);
    a.audio.setSize (static_cast<int> (reader->numChannels),
                     static_cast<int> (reader->lengthInSamples));
    reader->read (&a.audio, 0,
                  static_cast<int> (reader->lengthInSamples), 0, true, true);

    double timeTo90Ms    = 0.0;  bool has90    = false;
    double timeToPitchMs = 0.0;  bool hasPitch = false;
    std::map<std::string, double> onsetMs;
    std::map<std::string, double> legatoOnsetMs;
    std::map<std::string, double> sustainOnsetMs;
    std::optional<double> sustainLevelDbfs;
    std::optional<double> manualAnchorMs;
    try
    {
        const auto root = io::YamlIO::load (cell.featuresFile);
        if (root["pdc_samples"]) a.pdcSamples = root["pdc_samples"].as<int>();
        const char* manualKey = a.isLegatoAttack ? "manual_attack_anchor_ms" : "manual_anchor_ms";
        if (root[manualKey])
            manualAnchorMs = root[manualKey].as<double>();
        if (auto m = root["metrics"]; m)
        {
            if (m["time_to_90pct_sustain_ms"]) { timeTo90Ms    = m["time_to_90pct_sustain_ms"].as<double>(); has90    = true; }
            if (m["time_to_pitch_arrival_ms"]) { timeToPitchMs = m["time_to_pitch_arrival_ms"].as<double>(); hasPitch = true; }
            if (m["sustain_level_dbfs"])       { sustainLevelDbfs = m["sustain_level_dbfs"].as<double>(); }
            if (auto onset = m["onset_ms"]; onset && onset.IsMap())
            {
                for (auto it = onset.begin(); it != onset.end(); ++it)
                    onsetMs.emplace (it->first.as<std::string>(),
                                     it->second.as<double>());
            }
            if (auto legato = m["legato_onset_ms"]; legato && legato.IsMap())
            {
                for (auto it = legato.begin(); it != legato.end(); ++it)
                    legatoOnsetMs.emplace (it->first.as<std::string>(),
                                           it->second.as<double>());
            }
            if (auto sustain = m["sustain_onset_ms"]; sustain && sustain.IsMap())
            {
                for (auto it = sustain.begin(); it != sustain.end(); ++it)
                    sustainOnsetMs.emplace (it->first.as<std::string>(),
                                            it->second.as<double>());
            }
        }
    }
    catch (...) { /* leave defaults */ }

    a.note1OnSec = kPreRollMs / 1000.0;
    a.note2OnSec = (kPreRollMs + cell.holdFirstMs) / 1000.0;
    if (! a.isLegato && ! a.isLegatoAttack)
        a.note2OnSec = a.note1OnSec;

    const double anchorSec = (a.isLegato ? a.note2OnSec : a.note1OnSec)
                             + (a.pdcSamples / static_cast<double> (a.sampleRate));
    if (has90)
        a.time90PctSec        = anchorSec + timeTo90Ms / 1000.0;
    if (hasPitch)
        a.timePitchArrivalSec = anchorSec + timeToPitchMs / 1000.0;

    // Resolve sounding octave transposition (explicit or auto-detected from
    // the steady audio segment) so Lane 2 pitch reference lines, YIN window
    // sizing, and all pitch/spectral detectors align with the sounding octave.
    {
        int effOffset = cell.soundingOffsetSemitones;
        if (effOffset == 0 && a.audio.getNumSamples() > 0 && a.sampleRate > 0)
        {
            const int refSample = static_cast<int> (std::round (anchorSec * a.sampleRate));
            if (a.isLegato && refSample > 0)
            {
                const int winLen   = (a.sampleRate * 300) / 1000;
                const int winStart = std::max (0, refSample - winLen);
                effOffset = measure::detectSoundingOctaveOffsetSemitones (
                    a.audio, a.note1MidiNote, winStart, refSample - winStart, a.sampleRate);
            }
            else if (a.isSustain)
            {
                const int sustainMidi = a.isLegatoAttack ? a.note1MidiNote : a.note2MidiNote;
                const int winStart    = std::min (a.audio.getNumSamples(),
                                                  refSample + (a.sampleRate * 200) / 1000);
                const int winEnd      = std::min (a.audio.getNumSamples(),
                                                  refSample + (a.sampleRate * 700) / 1000);
                if (winEnd > winStart)
                    effOffset = measure::detectSoundingOctaveOffsetSemitones (
                        a.audio, sustainMidi, winStart, winEnd - winStart, a.sampleRate);
            }
        }
        if (effOffset != 0)
        {
            a.note1MidiNote = std::clamp (a.note1MidiNote + effOffset, 0, 127);
            a.note2MidiNote = std::clamp (a.note2MidiNote + effOffset, 0, 127);
            a.targetHz = a.isLegatoAttack ? midiToHz (a.note1MidiNote) : midiToHz (a.note2MidiNote);
            if (cell.startNote.has_value() && ! a.isLegatoAttack)
                a.startHz = midiToHz (a.note1MidiNote);
            a.legatoDetectorConfig.soundingOffsetSemitones = 0;
        }
    }

    {
        const int referenceSample = static_cast<int> (std::round (anchorSec * a.sampleRate));
        const int searchLength    = std::max (1, a.audio.getNumSamples() - referenceSample);
        for (const auto kind : measure::allOnsetDetectorKinds())
        {
            const auto det = measure::makeOnsetDetector (kind, a.detectorConfig);
            const auto idx = det->findOnset (a.audio, referenceSample,
                                             searchLength, a.sampleRate);
            if (idx.has_value())
                a.onsetByDetectorSec.emplace (
                    std::string (measure::toString (kind)),
                    static_cast<double> (*idx) / a.sampleRate);
        }
        a.rmsDerivativeFloor = measure::rmsDerivativeNoiseFloor (
            a.audio, referenceSample, searchLength, a.sampleRate, a.detectorConfig);

        if (a.isLegato && a.audio.getNumSamples() > 0)
        {
            juce::AudioBuffer<float> monoForPitch (1, a.audio.getNumSamples());
            monoForPitch.clear();
            const int channels = std::max (1, a.audio.getNumChannels());
            for (int ch = 0; ch < a.audio.getNumChannels(); ++ch)
                monoForPitch.addFrom (0, 0, a.audio, ch, 0, a.audio.getNumSamples(),
                                      1.0f / static_cast<float> (channels));
            const int minMidi   = std::min (a.note1MidiNote, a.note2MidiNote);
            const int yinWindow = YinPitchDetector::recommendedWindowSizeForMidiNote (
                minMidi, a.sampleRate, /*minWindowSize*/ 512);
            YinPitchDetector det (yinWindow);
            const int hopSamples = std::max (1, (10 * a.sampleRate) / 1'000);
            a.pitchFramesForLegato = det.analyse (monoForPitch, a.sampleRate, hopSamples);

            a.pitchSlopeEnvelope = measure::computePitchSlope (
                a.pitchFramesForLegato, a.note2MidiNote,
                a.legatoDetectorConfig.pitchConfidence, a.note1MidiNote);
            a.targetedFluxFrames = measure::computeTargetedSpectralFlux (
                a.audio, a.note1MidiNote, a.note2MidiNote,
                referenceSample, a.sampleRate, a.legatoDetectorConfig);
            a.harmonicBalanceFrames = measure::computeHarmonicEnergyBalance (
                a.audio, a.note1MidiNote, a.note2MidiNote,
                referenceSample, a.sampleRate, a.legatoDetectorConfig);

            for (const auto kind : measure::allLegatoOnsetDetectorKinds())
            {
                const auto detector = measure::makeLegatoOnsetDetector (
                    kind, a.legatoDetectorConfig);
                const auto idx = detector->findOnset (
                    a.pitchFramesForLegato, a.audio,
                    a.note1MidiNote, a.note2MidiNote,
                    referenceSample, a.sampleRate);
                if (idx.has_value())
                    a.legatoOnsetByDetectorSec.emplace (
                        std::string (measure::toString (kind)),
                        static_cast<double> (*idx) / a.sampleRate);
            }
        }

        if (a.isSustain && a.audio.getNumSamples() > 0)
        {
            juce::AudioBuffer<float> monoForPitch (1, a.audio.getNumSamples());
            monoForPitch.clear();
            const int channels = std::max (1, a.audio.getNumChannels());
            for (int ch = 0; ch < a.audio.getNumChannels(); ++ch)
                monoForPitch.addFrom (0, 0, a.audio, ch, 0, a.audio.getNumSamples(),
                                      1.0f / static_cast<float> (channels));
            const int sustainMidiNote = a.isLegatoAttack ? a.note1MidiNote : a.note2MidiNote;
            const int yinWindow = YinPitchDetector::recommendedWindowSizeForMidiNote (
                sustainMidiNote, a.sampleRate);
            YinPitchDetector det (yinWindow);
            const int hopSamples = std::max (1, (10 * a.sampleRate) / 1'000);
            const auto sustainPitchFrames = det.analyse (monoForPitch, a.sampleRate, hopSamples);

            int   sustainSearchLen = searchLength;
            float levelDbfs        = static_cast<float> (sustainLevelDbfs.value_or (0.0));
            if (a.isLegatoAttack)
            {
                const int note2RefSample = static_cast<int> (
                    std::round ((a.note2OnSec + (a.pdcSamples / static_cast<double> (a.sampleRate)))
                                * a.sampleRate));
                const int clampedEnd = std::clamp (note2RefSample, referenceSample + 1,
                                                   a.audio.getNumSamples());
                sustainSearchLen = std::max (1, clampedEnd - referenceSample);
                levelDbfs = measure::findSustainPlateau (
                                a.audio, referenceSample, clampedEnd, a.sampleRate)
                                .levelDbfs;
            }

            for (const auto kind : measure::allSustainOnsetDetectorKinds())
            {
                const auto detector = measure::makeSustainOnsetDetector (
                    kind, a.sustainDetectorConfig);
                const auto idx = detector->findOnset (
                    a.audio, sustainPitchFrames,
                    sustainMidiNote, referenceSample, sustainSearchLen,
                    a.sampleRate, levelDbfs);
                if (idx.has_value())
                    a.sustainOnsetByDetectorSec.emplace (
                        std::string (measure::toString (kind)),
                        static_cast<double> (*idx) / a.sampleRate);
            }
        }
    }

    for (const auto& [name, ms] : onsetMs)
        a.onsetByDetectorSec.try_emplace (name, anchorSec + ms / 1000.0);
    for (const auto& [name, ms] : legatoOnsetMs)
        a.legatoOnsetByDetectorSec.try_emplace (name, anchorSec + ms / 1000.0);
    for (const auto& [name, ms] : sustainOnsetMs)
        a.sustainOnsetByDetectorSec.try_emplace (name, anchorSec + ms / 1000.0);
    if (manualAnchorMs.has_value())
        a.manualAnchorSec = anchorSec + *manualAnchorMs / 1000.0;

    a.rmsHopSamples = static_cast<int> ((kRmsHopMs / 1000.0) * a.sampleRate);
    const int rmsWin = static_cast<int> ((kRmsWindowMs / 1000.0) * a.sampleRate);
    a.rmsEnvelope = computeRmsEnvelope (a.audio, a.sampleRate, a.rmsHopSamples, rmsWin);

    {
        std::vector<float> raw (a.rmsEnvelope.size(), 0.0f);
        for (std::size_t i = 1; i < a.rmsEnvelope.size(); ++i)
            raw[i] = std::max (0.0f, a.rmsEnvelope[i] - a.rmsEnvelope[i - 1]);

        a.rmsDerivativeEnvelope.assign (raw.size(), 0.0f);
        constexpr int kSmoothTaps = 5;
        for (std::size_t i = 0; i < raw.size(); ++i)
        {
            const auto lo = i >= (kSmoothTaps - 1) ? i - (kSmoothTaps - 1) : 0;
            float sum = 0.0f;
            int   cnt = 0;
            for (auto j = lo; j <= i; ++j) { sum += raw[j]; ++cnt; }
            a.rmsDerivativeEnvelope[i] = cnt > 0 ? sum / static_cast<float> (cnt) : 0.0f;
        }
    }

    {
        const auto nFrames = a.rmsEnvelope.size();
        a.patWeightEnvelope.assign (nFrames, 0.0f);
        if (nFrames >= 2 && a.rmsHopSamples > 0 && a.sampleRate > 0)
        {
            std::vector<float> env = a.rmsEnvelope;
            if (a.isSustain)
            {
                const int totalFrames = std::max (3, static_cast<int> (
                    std::lround (0.025 * a.sampleRate / a.rmsHopSamples)));
                const auto r = static_cast<std::size_t> (std::max (1, (totalFrames / 2) / 2));
                std::vector<float> nxt (nFrames, 0.0f);
                for (int pass = 0; pass < 3; ++pass)
                {
                    for (std::size_t i = 0; i < nFrames; ++i)
                    {
                        const auto lo = (i > r) ? i - r : 0;
                        const auto hi = std::min (nFrames - 1, i + r);
                        double sum = 0.0;
                        for (std::size_t j = lo; j <= hi; ++j) sum += env[j];
                        nxt[i] = static_cast<float> (sum / static_cast<double> (hi - lo + 1));
                    }
                    env.swap (nxt);
                }
            }

            const std::size_t refFrame = static_cast<std::size_t> (std::clamp (
                static_cast<int> (std::lround (anchorSec * a.sampleRate / a.rmsHopSamples)),
                0, static_cast<int> (nFrames) - 1));

            float peakRms = 0.0f;
            std::size_t peakIdx = refFrame;
            for (std::size_t i = refFrame; i < nFrames; ++i)
            {
                if (env[i] > peakRms)
                {
                    peakRms = env[i];
                    peakIdx = i;
                }
            }

            if (peakRms > 1.0e-6f)
            {
                std::size_t attackEndIdx = peakIdx;
                if (a.isSustain)
                {
                    const float minFirstPeak = 0.25f * peakRms;
                    const float ninetyPct    = 0.90f * peakRms;
                    float       runningMax    = 0.0f;
                    std::size_t runningMaxIdx = refFrame;
                    for (std::size_t i = refFrame; i <= peakIdx; ++i)
                    {
                        if (env[i] > runningMax)
                        {
                            runningMax    = env[i];
                            runningMaxIdx = i;
                        }
                        if (runningMax >= minFirstPeak && env[i] <= 0.95f * runningMax)
                        {
                            attackEndIdx = runningMaxIdx;
                            break;
                        }
                        if (env[i] >= ninetyPct)
                        {
                            attackEndIdx = i;
                            break;
                        }
                    }
                }

                const float floorDb = a.isSustain
                    ? a.sustainDetectorConfig.rmsPeakFloorDb
                    : static_cast<float> (a.detectorConfig.rmsPeakFloorDb);
                const float floorLin = peakRms * std::pow (10.0f, floorDb / 20.0f);
                const double invPeak = 1.0 / static_cast<double> (peakRms);

                for (std::size_t i = refFrame + 1; i <= attackEndIdx; ++i)
                {
                    if (env[i] <= floorLin) continue;
                    const double lCurr = std::log1p (100.0 * static_cast<double> (env[i]) * invPeak);
                    const double lPrev = std::log1p (100.0 * static_cast<double> (env[i - 1]) * invPeak);
                    const double dl    = std::max (0.0, lCurr - lPrev);
                    a.patWeightEnvelope[i] = static_cast<float> (dl * dl);
                }
            }
        }
    }

    {
        const auto hp = highPassCopy (a.audio, a.sampleRate, a.detectorConfig.highPassCutoffHz);
        a.hpRmsEnvelope = computeRmsEnvelope (hp, a.sampleRate, a.rmsHopSamples, rmsWin);
    }

    {
        const int referenceSample = static_cast<int> (std::round (anchorSec * a.sampleRate));
        auto stft = computeStftSeries (a.audio, a.sampleRate, referenceSample);
        a.stftTimesSec       = std::move (stft.timesSec);
        a.spectralFluxFrames = std::move (stft.flux);
        a.hfcFrames          = std::move (stft.hfc);
    }

    if (a.audio.getNumSamples() > 0)
    {
        juce::AudioBuffer<float> mono (1, a.audio.getNumSamples());
        mono.clear();
        const int channels = std::max (1, a.audio.getNumChannels());
        for (int ch = 0; ch < a.audio.getNumChannels(); ++ch)
            mono.addFrom (0, 0, a.audio, ch, 0, a.audio.getNumSamples(),
                          1.0f / static_cast<float> (channels));
        const int minMidi   = std::min (a.note1MidiNote, a.note2MidiNote);
        const int yinWindow = YinPitchDetector::recommendedWindowSizeForMidiNote (
            minMidi, a.sampleRate, /*minWindowSize*/ 512);
        YinPitchDetector det (yinWindow);
        const int hop = static_cast<int> ((kRmsHopMs / 1000.0) * a.sampleRate);
        a.pitchFrames = det.analyse (mono, a.sampleRate, hop);
    }

    return a;
}

}  // namespace vstdelayest::analysis
