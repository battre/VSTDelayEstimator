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
#include "AnalyzeSession.h"

#include <algorithm>

#include "../io/YamlIO.h"
#include "../measure/Strategies.h"

namespace vstdelayest::analysis
{

measure::OnsetDetectorConfig toOnsetCfg (const schemas::ShortOnsetConfig& s)
{
    measure::OnsetDetectorConfig c;
    c.absoluteDbfs            = s.absoluteDbfs;
    c.peakRelativeDbBelowPeak = s.peakRelativeDbBelowPeak;
    c.rmsWindowMs             = s.rmsWindowMs;
    c.rmsHopMs                = s.rmsHopMs;
    c.rmsRiseRatio            = s.rmsRiseRatio;
    c.rmsDtPeakFraction       = s.rmsDtPeakFraction;
    c.rmsPeakFloorDb          = s.rmsPeakFloorDb;
    c.spectralFftSize         = s.spectralFftSize;
    c.spectralHopSize         = s.spectralHopSize;
    c.spectralFluxRiseFactor  = s.spectralFluxRiseFactor;
    c.hfcRiseFactor           = s.hfcRiseFactor;
    c.highPassCutoffHz        = s.highPassCutoffHz;
    c.earlyPeakDbBelow        = s.earlyPeakDbBelow;
    c.earlyPeakWindowMs       = s.earlyPeakWindowMs;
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
    c.earlyPeakDbBelow      = s.earlyPeakDbBelow;
    c.earlyPeakWindowMs     = s.earlyPeakWindowMs;
    return c;
}

std::optional<CellMetricsRead> readCellFeatures (const juce::File& file)
{
    try
    {
        auto root = io::YamlIO::load (file);
        auto m    = root["metrics"];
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
                r.onsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());
        }
        if (auto legato = m["legato_onset_ms"]; legato && legato.IsMap())
        {
            for (auto it = legato.begin(); it != legato.end(); ++it)
                r.legatoOnsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());
        }
        if (auto sustain = m["sustain_onset_ms"]; sustain && sustain.IsMap())
        {
            for (auto it = sustain.begin(); it != sustain.end(); ++it)
                r.sustainOnsetByDetector.emplace (it->first.as<std::string>(), it->second.as<double>());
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
            r.shortOnsetConfigSnapshot = m["short_onset_config"].as<schemas::ShortOnsetConfig>();
        if (m["sustain_onset_config"])
            r.sustainOnsetConfigSnapshot = m["sustain_onset_config"].as<schemas::SustainOnsetConfig>();
        if (m["legato_onset_config"])
            r.legatoOnsetConfigSnapshot = m["legato_onset_config"].as<schemas::LegatoOnsetConfig>();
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

bool isSilentCell (const CellMetricsRead& m) noexcept
{
    return m.peakDbfs.has_value() && *m.peakDbfs < schemas::kSilentCellFloorDbfs;
}

std::optional<double> pickPrimaryMetric (const schemas::Articulation& art,
                                         const CellMetricsRead&       m,
                                         const std::string&           shortDetectorOverride,
                                         const std::string&           legatoDetectorOverride,
                                         const std::string&           sustainDetectorOverride)
{
    using T = schemas::ArticulationType;
    switch (art.type)
    {
        case T::Short:
        {
            std::string kindName = shortDetectorOverride;
            if (kindName.empty())
                kindName = (art.shortOnset.has_value() && ! art.shortOnset->kind.empty())
                               ? art.shortOnset->kind
                               : std::string (schemas::kDefaultShortOnsetDetector);
            if (auto it = m.onsetByDetector.find (kindName); it != m.onsetByDetector.end())
                return it->second;
            // Legacy feature files recorded before early_peak_threshold was
            // added for Shorts only contain rms_derivative; fall back to it
            // when using the default detector so older projects remain readable.
            if (shortDetectorOverride.empty()
                && kindName == schemas::kDefaultShortOnsetDetector)
            {
                if (const auto it = m.onsetByDetector.find ("rms_derivative");
                    it != m.onsetByDetector.end())
                    return it->second;
            }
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
                kindName = (art.sustainOnset.has_value() && ! art.sustainOnset->kind.empty())
                               ? art.sustainOnset->kind
                               : std::string (schemas::kDefaultSustainOnsetDetector);
            if (auto it = m.sustainOnsetByDetector.find (kindName);
                it != m.sustainOnsetByDetector.end())
                return it->second;
            // Legacy feature files recorded before early_peak_threshold was
            // added only contain perceptual_attack_time; fall back to it when
            // using the default detector so older projects remain readable.
            if (sustainDetectorOverride.empty()
                && kindName == schemas::kDefaultSustainOnsetDetector)
            {
                if (const auto it = m.sustainOnsetByDetector.find ("perceptual_attack_time");
                    it != m.sustainOnsetByDetector.end())
                    return it->second;
            }
            return m.ninetyPct;
        }
        case T::Legato:
        {
            std::string kindName = legatoDetectorOverride;
            if (kindName.empty())
                kindName = (art.legatoOnset.has_value() && ! art.legatoOnset->kind.empty())
                               ? art.legatoOnset->kind
                               : std::string (schemas::kDefaultLegatoOnsetDetector);
            if (auto it = m.legatoOnsetByDetector.find (kindName);
                it != m.legatoOnsetByDetector.end())
                return it->second;
            if (m.ninetyPct.has_value() && m.pitch.has_value())
                return std::max (*m.ninetyPct, *m.pitch);
            if (m.ninetyPct.has_value()) return m.ninetyPct;
            return m.pitch;
        }
    }
    return std::nullopt;
}

std::optional<double> pickLegatoAttackMetric (const schemas::Articulation& art,
                                              const CellMetricsRead&       m,
                                              const std::string&           sustainDetectorOverride)
{
    std::string kindName = sustainDetectorOverride;
    if (kindName.empty())
        kindName = (art.sustainOnset.has_value() && ! art.sustainOnset->kind.empty())
                       ? art.sustainOnset->kind
                       : std::string (schemas::kDefaultSustainOnsetDetector);
    if (const auto it = m.sustainOnsetByDetector.find (kindName);
        it != m.sustainOnsetByDetector.end())
        return it->second;
    if (sustainDetectorOverride.empty()
        && kindName == schemas::kDefaultSustainOnsetDetector)
    {
        if (const auto it = m.sustainOnsetByDetector.find ("perceptual_attack_time");
            it != m.sustainOnsetByDetector.end())
            return it->second;
    }
    return std::nullopt;
}

std::optional<double> recomputeShortOnsetMs (const CachedCellAudio&              cell,
                                             measure::OnsetDetectorKind          kind,
                                             const measure::OnsetDetectorConfig& cfg)
{
    if (cell.audio.getNumSamples() <= 0 || cell.sampleRate <= 0)
        return std::nullopt;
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

std::optional<double> recomputeLegatoOnsetMs (const CachedCellAudio&                    cell,
                                              measure::LegatoOnsetDetectorKind          kind,
                                              const measure::LegatoOnsetDetectorConfig& cfg,
                                              int note1MidiNote, int note2MidiNote,
                                              int holdFirstMs)
{
    if (cell.audio.getNumSamples() <= 0 || cell.sampleRate <= 0)
        return std::nullopt;
    const bool needsPitch = (kind != measure::LegatoOnsetDetectorKind::TargetedSpectralFlux
                             && kind != measure::LegatoOnsetDetectorKind::HarmonicEnergyBalance);
    if (needsPitch && cell.pitchFrames.empty())
        return std::nullopt;
    constexpr int kPreRollMs = 100;
    const int note2OnSample = ((kPreRollMs + std::max (50, holdFirstMs)) * cell.sampleRate) / 1'000;
    const int reference     = note2OnSample + cell.pdcSamples;

    const auto det = measure::makeLegatoOnsetDetector (kind, cfg);
    const auto idx = det->findOnset (cell.pitchFrames, cell.audio,
                                     note1MidiNote, note2MidiNote,
                                     reference, cell.sampleRate);
    if (! idx.has_value())
        return std::nullopt;
    return (static_cast<double> (*idx) - reference) * 1'000.0 / cell.sampleRate;
}

std::optional<double> recomputeSustainOnsetMs (const CachedCellAudio&                     cell,
                                               measure::SustainOnsetDetectorKind          kind,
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

std::optional<double> recomputeLegatoAttackOnsetMs (const CachedCellAudio&                     cell,
                                                    measure::SustainOnsetDetectorKind          kind,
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
    const int   searchLen = std::max (1, endSample - reference);
    const float levelDbfs = measure::findSustainPlateau (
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

}  // namespace vstdelayest::analysis
