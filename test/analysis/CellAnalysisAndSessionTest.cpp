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
#include <gtest/gtest.h>

#include <cmath>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <audio_plugin/analysis/AnalyzeSession.h>
#include <audio_plugin/analysis/CellAnalysis.h>
#include <audio_plugin/io/AudioIO.h>
#include <audio_plugin/io/YamlIO.h>

namespace
{

struct ScopedTempDir
{
    juce::File dir;
    ScopedTempDir()
        : dir (juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("vstdelayest_cell_analysis_test_" + juce::Uuid().toString()))
    {
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
};

juce::AudioBuffer<float> makeToneWithPreRoll (int sampleRate, double totalSec,
                                              double onsetSec, double freqHz, float amp = 0.5f)
{
    const int totalSamples = static_cast<int> (std::lround (totalSec * sampleRate));
    const int onsetSample  = static_cast<int> (std::lround (onsetSec * sampleRate));
    juce::AudioBuffer<float> buf (1, totalSamples);
    buf.clear();
    auto* dst = buf.getWritePointer (0);
    const double twoPi = juce::MathConstants<double>::twoPi;
    for (int i = onsetSample; i < totalSamples; ++i)
    {
        const double t = static_cast<double> (i - onsetSample) / static_cast<double> (sampleRate);
        const double env = std::min (1.0, t / 0.005);  // 5 ms ramp
        dst[i] = static_cast<float> (amp * env * std::sin (twoPi * freqHz * t));
    }
    return buf;
}

}  // namespace

TEST (CellAnalysis, HighPassCopyAttenuatesLowFreqAndPassesHighFreq)
{
    using namespace vstdelayest::analysis;
    constexpr int kSr = 48000;
    const auto lowTone  = makeToneWithPreRoll (kSr, 0.25, 0.0, 40.0,   0.5f);
    const auto highTone = makeToneWithPreRoll (kSr, 0.25, 0.0, 2000.0, 0.5f);

    const auto lowHp  = highPassCopy (lowTone,  kSr, 250.0);
    const auto highHp = highPassCopy (highTone, kSr, 250.0);

    const float lowRms  = lowHp .getRMSLevel (0, kSr / 20, kSr / 10);
    const float highRms = highHp.getRMSLevel (0, kSr / 20, kSr / 10);
    EXPECT_LT (lowRms,  0.02f);
    EXPECT_GT (highRms, 0.30f);
}

TEST (CellAnalysis, LoadAndAnalyseCellComputesTracesAndOnsets)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    constexpr int kSr = 48000;
    // Pre-roll is 100 ms; note starts at 150 ms (+50 ms after note-on).
    const auto wav = makeToneWithPreRoll (kSr, 0.6, 0.150, 440.0, 0.5f);
    const auto wavFile  = tmp.dir.getChildFile ("short.wav");
    const auto featFile = tmp.dir.getChildFile ("short.yaml");
    io::AudioIO::writeWav (wavFile, wav, kSr);

    YAML::Node root;
    root["pdc_samples"]      = 0;
    root["manual_anchor_ms"] = 52.0;
    root["metrics"]["onset_ms"]["rms_derivative"] = 50.0;
    io::YamlIO::saveAtomic (featFile, root);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    analysis::CellAnalysisInput input;
    input.wavFile             = wavFile;
    input.featuresFile        = featFile;
    input.label               = "spiccato_A4";
    input.type                = schemas::ArticulationType::Short;
    input.destinationNote     = 69;
    input.activeOnsetDetector = schemas::kDefaultShortOnsetDetector;

    const auto res = analysis::loadAndAnalyseCell (input, formats);
    EXPECT_EQ (res.sampleRate, kSr);
    EXPECT_GT (res.audio.getNumSamples(), 0);
    EXPECT_FALSE (res.rmsEnvelope.empty());
    EXPECT_FALSE (res.rmsDerivativeEnvelope.empty());
    EXPECT_FALSE (res.hpRmsEnvelope.empty());
    EXPECT_FALSE (res.spectralFluxFrames.empty());
    EXPECT_FALSE (res.pitchFrames.empty());
    ASSERT_TRUE (res.manualAnchorSec.has_value());
    EXPECT_NEAR (*res.manualAnchorSec, 0.152, 1e-4);

    auto it = res.onsetByDetectorSec.find (schemas::kDefaultShortOnsetDetector);
    ASSERT_NE (it, res.onsetByDetectorSec.end());
    EXPECT_NEAR (it->second, 0.150, 0.010);

    EXPECT_TRUE (analysis::formatActiveDetectorLabel (res).contains ("Early-Peak Threshold"));
}

TEST (AnalyzeSession, ReadFeaturesSilentGuardAndMetricSelection)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto featFile = tmp.dir.getChildFile ("cell.yaml");
    YAML::Node root;
    root["metrics"]["peak_dbfs"] = -18.0;
    root["metrics"]["onset_ms"]["rms_derivative"]               = 32.5;
    root["metrics"]["onset_ms"]["spectral_flux"]                = 28.0;
    root["metrics"]["legato_onset_ms"]["targeted_spectral_flux"]  = 191.0;
    root["metrics"]["legato_onset_ms"]["harmonic_energy_balance"] = 328.0;
    root["metrics"]["sustain_onset_ms"]["perceptual_attack_time"] = 64.0;
    root["manual_anchor_ms"]        = 190.0;
    root["manual_attack_anchor_ms"] = 62.0;
    io::YamlIO::saveAtomic (featFile, root);

    const auto m = analysis::readCellFeatures (featFile);
    ASSERT_TRUE (m.has_value());
    EXPECT_FALSE (analysis::isSilentCell (*m));
    ASSERT_TRUE (m->manualAnchorMs.has_value());
    EXPECT_DOUBLE_EQ (*m->manualAnchorMs, 190.0);
    ASSERT_TRUE (m->manualAttackAnchorMs.has_value());
    EXPECT_DOUBLE_EQ (*m->manualAttackAnchorMs, 62.0);

    // Default Legato picks targeted_spectral_flux (191 ms), not harmonic_energy_balance (328 ms).
    schemas::Articulation legArt;
    legArt.type = schemas::ArticulationType::Legato;
    const auto legDefault = analysis::pickPrimaryMetric (legArt, *m);
    ASSERT_TRUE (legDefault.has_value());
    EXPECT_DOUBLE_EQ (*legDefault, 191.0);

    // Explicit override switches to harmonic_energy_balance.
    const auto legOverride = analysis::pickPrimaryMetric (legArt, *m, {}, "harmonic_energy_balance", {});
    ASSERT_TRUE (legOverride.has_value());
    EXPECT_DOUBLE_EQ (*legOverride, 328.0);

    // Legacy feature files without early_peak_threshold fall back to perceptual_attack_time.
    const auto legAtkLegacy = analysis::pickLegatoAttackMetric (legArt, *m);
    ASSERT_TRUE (legAtkLegacy.has_value());
    EXPECT_DOUBLE_EQ (*legAtkLegacy, 64.0);

    // When early_peak_threshold is present, it is preferred as the default sustain detector.
    auto withEarlyPeak = *m;
    withEarlyPeak.sustainOnsetByDetector["early_peak_threshold"] = 48.0;
    const auto legAtkDefault = analysis::pickLegatoAttackMetric (legArt, withEarlyPeak);
    ASSERT_TRUE (legAtkDefault.has_value());
    EXPECT_DOUBLE_EQ (*legAtkDefault, 48.0);

    // Silent cell floor matches schemas::kSilentCellFloorDbfs (-60 dBFS).
    auto quiet = *m;
    quiet.peakDbfs = -61.0;
    EXPECT_TRUE (analysis::isSilentCell (quiet));
}

TEST (AnalyzeSession, RecomputeShortOnsetMsTracksAudioOnset)
{
    using namespace vstdelayest;
    analysis::CachedCellAudio cell;
    cell.sampleRate = 48000;
    cell.pdcSamples = 0;
    // Pre-roll is 100 ms; tone starts at 140 ms (+40 ms after note-on).
    cell.audio = makeToneWithPreRoll (cell.sampleRate, 0.5, 0.140, 440.0, 0.5f);

    measure::OnsetDetectorConfig cfg;
    const auto ms = analysis::recomputeShortOnsetMs (
        cell, measure::OnsetDetectorKind::RmsDerivative, cfg);
    ASSERT_TRUE (ms.has_value());
    EXPECT_NEAR (*ms, 40.0, 8.0);
}
