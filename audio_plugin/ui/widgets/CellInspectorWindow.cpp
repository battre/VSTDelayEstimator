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
#include "CellInspectorWindow.h"

#include <juce_dsp/juce_dsp.h>
#include "../../measure/Features.h"
#include "../../measure/Strategies.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "../../analysis/YinPitchDetector.h"
#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../../io/YamlIO.h"

namespace vstdelayest::ui::widgets
{

namespace
{

constexpr int    kPreRollMs        = 100;  ///< mirrors Strategies.cpp
// Inspection-grade RMS resolution: 1 ms hop, 3 ms window.  We deliberately
// keep the window short — broader windows smooth the curve nicely but
// the resulting trace leads the waveform by half-a-window, which is
// fatal when the whole point of the page is to dial VDC to the ms.
constexpr int    kRmsHopMs         = 1;
constexpr int    kRmsWindowMs      = 3;
constexpr float  kTargetBandCents  = 20.0f;

double midiToHz (int note) noexcept
{
    return 440.0 * std::pow (2.0, (note - 69) / 12.0);
}

/** Linear pixel-x for a time value inside a [tStart, tEnd] viewport. */
float timeToX (double t, double tStart, double tEnd, juce::Rectangle<int> area) noexcept
{
    if (tEnd <= tStart)
        return static_cast<float> (area.getX());
    const auto f = (t - tStart) / (tEnd - tStart);
    return static_cast<float> (area.getX() + f * area.getWidth());
}

/** Compute a per-hop RMS envelope of the mono mix.  Result is the linear
 *  RMS at each hop position; convert to dBFS at the call site if needed. */
std::vector<float> computeRmsEnvelope (const juce::AudioBuffer<float>& audio,
                                        int sampleRate, int hopSamples,
                                        int windowSamples)
{
    std::vector<float> out;
    const int n = audio.getNumSamples();
    if (n <= 0 || hopSamples <= 0)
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

/** Zero-phase (forward + backward) 2nd-order Butterworth high-pass filter
 *  applied per-channel into a fresh buffer; mirrors the inner filter used by
 *  HighPassRmsDerivativeOnsetDetector so the inspector trace lines up with
 *  what the detector actually sees. */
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

/** Compute spectral flux + HFC frame series alongside their common time
 *  axis (centred on each STFT frame so the trace doesn't lead the audio
 *  by half a window). */
struct StftSeries
{
    std::vector<double> timesSec;
    std::vector<float>  flux;
    std::vector<float>  hfc;
};

StftSeries computeStftSeries (const juce::AudioBuffer<float>& audio,
                                int sampleRate,
                                int searchStartSample = 0)
{
    constexpr int kFftSize  = 1024;
    constexpr int kHopSize  = 256;

    StftSeries s;
    if (audio.getNumSamples() < kFftSize || audio.getNumChannels() <= 0)
        return s;

    // Mix multichannel down to mono so we work on a single trace.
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
    // Match SpectralFlux detectors: normalise by peak absolute amplitude in
    // the search window before log1p compression for velocity invariance and
    // pre-roll immunity.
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

        // SuperFlux: 3-bin frequency max-filter vibrato suppression on log-magnitudes.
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

/** Format the per-detector vline label with the parameter that drives it,
 *  so the inspector tells the user "Peak Relative (-10 dB)" instead of
 *  the raw YAML key "peak_relative".  Mirrors the convention used by the
 *  literature plus the Articulations form so users can pattern-match
 *  what changed. */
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
    return juce::String (name);
}

/** Parallel formatter for the legato-detector family.  Lifts the same
 *  ±/¢ / × glyphs out of `juce::String::formatted` calls so the UTF-8
 *  characters round-trip cleanly. */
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

/** Parallel formatter for the sustain-detector family. */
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
    return juce::String (name);
}

// ── Per-cell analysis bundle ────────────────────────────────────────────────

struct CellAnalysis
{
    juce::AudioBuffer<float>            audio;
    int                                  sampleRate { 48000 };
    int                                  pdcSamples { 0 };

    std::vector<analysis::PitchFrame>    pitchFrames;
    std::vector<float>                   rmsEnvelope;
    int                                  rmsHopSamples { 0 };

    // Additional traces — one per detector flavour — so the inspector
    // can visualise the underlying signal feeding each onset detector.
    // Each pair: sample-rate-independent timestamps + values aligned
    // index-by-index.
    std::vector<float>                   rmsDerivativeEnvelope;   ///< Δrms between adjacent hops
    std::vector<float>                   patWeightEnvelope;       ///< squared positive Δlog(1+100·rms) up to attack end (PAT centroid weight)
    std::vector<float>                   hpRmsEnvelope;           ///< RMS of HP-filtered signal
    std::vector<double>                  stftTimesSec;            ///< common x for flux + HFC
    std::vector<float>                   spectralFluxFrames;
    std::vector<float>                   hfcFrames;

    // Markers in seconds, anchored at the start of the rendered (sliced) WAV.
    double note1OnSec    { 0.0 };
    double note2OnSec    { 0.0 };
    std::optional<double> time90PctSec;
    std::optional<double> timePitchArrivalSec;
    /** Per-detector onset times (seconds from buffer start).  Keys are
     *  the detector strings written into features YAML — used to draw a
     *  marker per detector + show them in the hover readout. */
    std::map<std::string, double> onsetByDetectorSec;
    /** The detector parameters used to compute @ref onsetByDetectorSec.
     *  Passed through from the Analyze tab so the per-detector vlines can
     *  carry parameter-aware labels (e.g. "Peak Relative (-10 dB)"). */
    measure::OnsetDetectorConfig detectorConfig {};
    /** RMS-Derivative detector's adaptive noise floor in linear units.
     *  Drawn as a horizontal dashed line on the analysis lane when the
     *  RMS trace is visible, so the user can see at a glance how far
     *  the signal needs to rise before the detector is allowed to fire. */
    float rmsDerivativeFloor { 0.0f };
    double  targetHz   { 0.0 };
    /** Frequency of the held (previous) note for legato cells.  0 when
     *  the cell has no distinct start note (sustain / short / missing
     *  cellId metadata) — the pitch lane then falls back to its tight
     *  ±100 ¢ window around the destination. */
    double  startHz    { 0.0 };
    bool    isLegato       { false };
    bool    isSustain      { false };
    bool    isLegatoAttack { false };
    juce::String headerLabel;
    /** Name of the detector whose onset represents the recommendation
     *  for this row; drawn as a thicker yellow line over the regular
     *  per-detector markers. */
    std::string  activeOnsetDetector;
    /** Hand-set "this is when I heard the note" point.  Stored in the
     *  features YAML as `manual_anchor_ms` (relative to note 2 for
     *  legato, note 1 for everything else); the inspector translates
     *  back to absolute seconds inside the WAV for drawing. */
    std::optional<double> manualAnchorSec;

    // ── Legato detection ────────────────────────────────────────────────
    /** Per-detector legato onset times (seconds from buffer start).
     *  Drawn as per-detector vlines on Legato cells, parallel to
     *  @ref onsetByDetectorSec for short cells. */
    std::map<std::string, double> legatoOnsetByDetectorSec;
    measure::LegatoOnsetDetectorConfig legatoDetectorConfig {};
    std::string activeLegatoOnsetDetector;
    /** YIN pitch frames keyed by frame-centre time in seconds.  Computed
     *  once for legato cells, reused by both pitch trace and detector
     *  re-runs. */
    std::vector<analysis::PitchFrame> pitchFramesForLegato;
    /** Pitch slope envelope (|Δcents/Δt|) — analysis-lane trace. */
    std::vector<float> pitchSlopeEnvelope;
    /** Legato spectral traces — shared directly with LegatoOnsetDetector. */
    std::vector<measure::LegatoTraceFrame> targetedFluxFrames;
    std::vector<measure::LegatoTraceFrame> harmonicBalanceFrames;
    /** Note numbers extracted from cell metadata for legato. */
    int note1MidiNote { 60 };
    int note2MidiNote { 60 };

    // ── Sustain detection ───────────────────────────────────────────────
    /** Per-detector sustain onset times (seconds from buffer start). */
    std::map<std::string, double> sustainOnsetByDetectorSec;
    measure::SustainOnsetDetectorConfig sustainDetectorConfig {};
    std::string activeSustainOnsetDetector;
};

/** Format the active onset detector name + parameters for the given cell. */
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

CellAnalysis loadAndAnalyse (const CellInspectorEntry& cell,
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
    a.headerLabel = cell.label;
    a.activeOnsetDetector        = cell.activeOnsetDetector;
    a.detectorConfig             = cell.detectorConfig;
    a.legatoDetectorConfig       = cell.legatoDetectorConfig;
    a.activeLegatoOnsetDetector  = cell.activeLegatoOnsetDetector;
    a.sustainDetectorConfig      = cell.sustainDetectorConfig;
    a.activeSustainOnsetDetector = cell.activeSustainOnsetDetector;
    a.note2MidiNote = cell.destinationNote;
    a.note1MidiNote = cell.startNote.value_or (cell.destinationNote);

    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (cell.wavFile));
    if (reader == nullptr)
        return a;

    a.sampleRate = static_cast<int> (reader->sampleRate);
    a.audio.setSize (static_cast<int> (reader->numChannels),
                      static_cast<int> (reader->lengthInSamples));
    reader->read (&a.audio, 0,
                    static_cast<int> (reader->lengthInSamples), 0, true, true);

    // Read pdc + metric times from features YAML.  The strategy anchors
    // its measurement at note-2's note-on plus pdc (the plugin delays its
    // raw audio output by +pdc); the persisted time_to_*_ms is relative to
    // that anchor.
    double timeTo90Ms     = 0.0;  bool has90       = false;
    double timeToPitchMs  = 0.0;  bool hasPitch    = false;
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

    // Marker positions in seconds inside the sliced WAV.  The strategy
    // places note-1 at kPreRollMs; note-2 at kPreRollMs + hold_first_ms.
    a.note1OnSec = kPreRollMs / 1000.0;
    a.note2OnSec = (kPreRollMs + cell.holdFirstMs) / 1000.0;
    if (! a.isLegato && ! a.isLegatoAttack)
        a.note2OnSec = a.note1OnSec;   // single-note cells have no note-1

    const double anchorSec = (a.isLegato ? a.note2OnSec : a.note1OnSec)
                                + (a.pdcSamples / static_cast<double> (a.sampleRate));
    if (has90)
        a.time90PctSec        = anchorSec + timeTo90Ms / 1000.0;
    if (hasPitch)
        a.timePitchArrivalSec = anchorSec + timeToPitchMs / 1000.0;
    // Re-run every detector on the loaded audio with the parameters the
    // Analyze tab passed in.  This guarantees the lines the inspector
    // draws line up with the numbers the Analyze table is currently
    // showing, even after the user moves the slider — the alternative
    // (reading `onset_ms` from the YAML) would be frozen at the values
    // computed at measurement time.
    {
        const int referenceSample = static_cast<int> (
            std::round (anchorSec * a.sampleRate));
        const int searchLength = std::max (
            1, a.audio.getNumSamples() - referenceSample);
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

        // ── Legato detection ─────────────────────────────────────────────
        // Pitch frames are only meaningful for legato cells, so skip the
        // YIN pass entirely otherwise (saves ~50 ms per non-legato cell).
        if (a.isLegato && a.audio.getNumSamples() > 0)
        {
            juce::AudioBuffer<float> monoForPitch (1, a.audio.getNumSamples());
            monoForPitch.clear();
            const int channels = std::max (1, a.audio.getNumChannels());
            for (int ch = 0; ch < a.audio.getNumChannels(); ++ch)
                monoForPitch.addFrom (0, 0, a.audio, ch, 0, a.audio.getNumSamples(),
                                         1.0f / static_cast<float> (channels));
            // Use the same adaptive window floor (512 samples for treble,
            // scaling up automatically for bass/contrabass notes down to A0)
            // as the pitch lane below so the detector stays aligned with what
            // the user sees on the pitch chart.
            const int minMidi = std::min (a.note1MidiNote, a.note2MidiNote);
            const int yinWindow = analysis::YinPitchDetector::recommendedWindowSizeForMidiNote (
                minMidi, a.sampleRate, /*minWindowSize*/ 512);
            analysis::YinPitchDetector det (yinWindow);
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

        // ── Sustain detection ────────────────────────────────────────────
        if (a.isSustain && a.audio.getNumSamples() > 0)
        {
            juce::AudioBuffer<float> monoForPitch (1, a.audio.getNumSamples());
            monoForPitch.clear();
            const int channels = std::max (1, a.audio.getNumChannels());
            for (int ch = 0; ch < a.audio.getNumChannels(); ++ch)
                monoForPitch.addFrom (0, 0, a.audio, ch, 0, a.audio.getNumSamples(),
                                         1.0f / static_cast<float> (channels));
            const int sustainMidiNote = a.isLegatoAttack ? a.note1MidiNote : a.note2MidiNote;
            const int yinWindow = analysis::YinPitchDetector::recommendedWindowSizeForMidiNote (
                sustainMidiNote, a.sampleRate);
            analysis::YinPitchDetector det (yinWindow);
            const int hopSamples = std::max (1, (10 * a.sampleRate) / 1'000);
            const auto sustainPitchFrames = det.analyse (monoForPitch, a.sampleRate, hopSamples);

            int sustainSearchLen = searchLength;
            float levelDbfs      = static_cast<float> (sustainLevelDbfs.value_or (0.0));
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
    // Fall back to the YAML-stored onset times for any detector we
    // couldn't reproduce (e.g. corrupt audio file) so the inspector
    // still has something to show.
    for (const auto& [name, ms] : onsetMs)
        a.onsetByDetectorSec.try_emplace (name, anchorSec + ms / 1000.0);
    for (const auto& [name, ms] : legatoOnsetMs)
        a.legatoOnsetByDetectorSec.try_emplace (name, anchorSec + ms / 1000.0);
    for (const auto& [name, ms] : sustainOnsetMs)
        a.sustainOnsetByDetectorSec.try_emplace (name, anchorSec + ms / 1000.0);
    if (manualAnchorMs.has_value())
        a.manualAnchorSec = anchorSec + *manualAnchorMs / 1000.0;

    // RMS envelope.
    a.rmsHopSamples = static_cast<int> ((kRmsHopMs / 1000.0) * a.sampleRate);
    const int rmsWin = static_cast<int> ((kRmsWindowMs / 1000.0) * a.sampleRate);
    a.rmsEnvelope = computeRmsEnvelope (a.audio, a.sampleRate, a.rmsHopSamples, rmsWin);

    // RMS derivative — what the RmsDerivative detector latches onto.
    // Negative slopes are clamped to 0 (half-wave rectified) since the
    // detector only cares about rises.  A 1 ms hop on a 3 ms window
    // produces a spiky raw derivative because adjacent windows share
    // most of their samples; a short 5-tap boxcar moving average tames
    // that without smearing real attacks (5 ms of smoothing).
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

    // PAT weight — squared positive slope of compressed loudness
    // `max(0, Δlog(1 + 100·RMS))²` over the gated attack region.  The PAT
    // onset marker is the centre of mass (centroid) of this curve, so
    // plotting it in Lane 3 makes it immediately obvious which parts of a
    // swell or attack are pulling the PAT earlier or later.
    {
        const auto nFrames = a.rmsEnvelope.size();
        a.patWeightEnvelope.assign (nFrames, 0.0f);
        if (nFrames >= 2 && a.rmsHopSamples > 0 && a.sampleRate > 0)
        {
            std::vector<float> env = a.rmsEnvelope;
            if (a.isSustain)
            {
                // 3-pass symmetric boxcar (~25 ms effective width, cubic B-spline
                // ≈ Gaussian), matching SustainOnsetDetector::smoothMovingAverage
                // so pitch-cycle ripple (e.g. 185 Hz on F#3) doesn't comb the
                // half-wave derivative down to 0 every fundamental period.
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

    // HP-filtered RMS — what the HighPassRmsDerivative detector sees.
    {
        const auto hp = highPassCopy (a.audio, a.sampleRate, a.detectorConfig.highPassCutoffHz);
        a.hpRmsEnvelope = computeRmsEnvelope (hp, a.sampleRate, a.rmsHopSamples, rmsWin);
    }

    // Spectral flux + HFC frame series.
    {
        const int referenceSample = static_cast<int> (
            std::round (anchorSec * a.sampleRate));
        auto stft = computeStftSeries (a.audio, a.sampleRate, referenceSample);
        a.stftTimesSec        = std::move (stft.timesSec);
        a.spectralFluxFrames  = std::move (stft.flux);
        a.hfcFrames           = std::move (stft.hfc);
    }

    // YIN pitch + confidence.
    if (a.audio.getNumSamples() > 0)
    {
        juce::AudioBuffer<float> mono (1, a.audio.getNumSamples());
        mono.clear();
        const int channels = std::max (1, a.audio.getNumChannels());
        for (int ch = 0; ch < a.audio.getNumChannels(); ++ch)
            mono.addFrom (0, 0, a.audio, ch, 0, a.audio.getNumSamples(),
                           1.0f / static_cast<float> (channels));
        // Inspection-grade YIN: start from a 512-sample floor for sharp visual
        // alignment on mid/high pitches, and automatically widen to 1024/2048/
        // 4096 for lower notes (down to A0 = 27.5 Hz) so bass instruments still
        // track cleanly.  Timestamps are lag-compensated to frameStart + (W+τ)/2.
        const int minMidi = std::min (a.note1MidiNote, a.note2MidiNote);
        const int yinWindow = analysis::YinPitchDetector::recommendedWindowSizeForMidiNote (
            minMidi, a.sampleRate, /*minWindowSize*/ 512);
        analysis::YinPitchDetector det (yinWindow);
        const int hop = static_cast<int> ((kRmsHopMs / 1000.0) * a.sampleRate);
        a.pitchFrames = det.analyse (mono, a.sampleRate, hop);
    }

    return a;
}

// ── Plot ────────────────────────────────────────────────────────────────────

class CellPlot final : public juce::Component
{
public:
    /** Identifiers for the per-detector traces in the analysis lane.
     *  Visibility is controlled externally by the inspector toolbar. */
    enum class TraceKind { Rms, RmsDerivative, HpRms, SpectralFlux, Hfc, YinConfidence, PitchSlope, PatWeight, TargetedFlux, HarmonicBalance };

    void setTraceVisible (TraceKind t, bool v)
    {
        traceVisible[static_cast<std::size_t> (t)] = v;
        repaint();
    }

    [[nodiscard]] bool isTraceVisible (TraceKind t) const noexcept
    {
        return traceVisible[static_cast<std::size_t> (t)];
    }

    /** Master switch for the analysis-onset vlines (and the yellow
     *  recommendation line that depends on them).  When false the plot
     *  shows only the note-on markers and the manual anchor. */
    void setAnalysisOnsetsVisible (bool v)
    {
        showAnalysisOnsets = v;
        repaint();
    }

    /** Per-detector visibility mask, indexed by `OnsetDetectorKind`.
     *  Only consulted when `setAnalysisOnsetsVisible(true)`. */
    void setDetectorVisible (std::size_t kindIndex, bool v)
    {
        if (kindIndex < detectorVisible.size())
            detectorVisible[kindIndex] = v;
        repaint();
    }

    /** Parallel mask for the six legato detectors, indexed by
     *  `LegatoOnsetDetectorKind`.  Same gating: only consulted when
     *  analysis onsets are visible at all. */
    void setLegatoDetectorVisible (std::size_t kindIndex, bool v)
    {
        if (kindIndex < legatoDetectorVisible.size())
            legatoDetectorVisible[kindIndex] = v;
        repaint();
    }

    /** Parallel mask for the five sustain detectors, indexed by
     *  `SustainOnsetDetectorKind`.  Same gating: only consulted when
     *  analysis onsets are visible at all. */
    void setSustainDetectorVisible (std::size_t kindIndex, bool v)
    {
        if (kindIndex < sustainDetectorVisible.size())
            sustainDetectorVisible[kindIndex] = v;
        repaint();
    }

    void setAnalysis (const CellAnalysis* an)
    {
        const bool hadAnalysis    = (analysis != nullptr);
        const double prevStart    = viewStart;
        const double prevEnd      = viewEnd;
        // Capture both the view range and the loop region in coordinates
        // relative to the *previous* cell's anchor so we can re-place them
        // on the new cell.  Cells have wildly different lengths and the
        // anchor (note 2 for legato, note 1 otherwise) is at a different
        // absolute time in each — re-anchoring keeps the user's zoom +
        // looping focused on the same musical position across navigations.
        std::optional<double> prevAnchor;
        std::optional<std::pair<double, double>> savedRelLoop;
        if (hadAnalysis)
        {
            prevAnchor = offsetAnchorSec();
            if (loopStart.has_value() && loopEnd.has_value() && *loopEnd > *loopStart)
                savedRelLoop = std::pair { *loopStart - *prevAnchor, *loopEnd - *prevAnchor };
        }

        analysis = an;
        const double total = (analysis != nullptr && analysis->audio.getNumSamples() > 0)
                                ? analysis->audio.getNumSamples()
                                      / static_cast<double> (analysis->sampleRate)
                                : 1.0;

        if (! hadAnalysis || analysis == nullptr)
        {
            // First cell: fit to file.
            viewStart = 0.0;
            viewEnd   = total;
        }
        else
        {
            // Subsequent cells: preserve the user's zoom width and shift the
            // window so the offset from the anchor stays the same.  If that
            // would clip past either end, slide back inside the file; if the
            // previous width is wider than the whole new file, just fit.
            const double prevWidth = std::max (1e-4, prevEnd - prevStart);
            const double newAnchor = offsetAnchorSec();
            const double relStart  = prevStart - *prevAnchor;
            if (prevWidth >= total)
            {
                viewStart = 0.0;
                viewEnd   = total;
            }
            else
            {
                viewStart = juce::jlimit (0.0, total - prevWidth, newAnchor + relStart);
                viewEnd   = viewStart + prevWidth;
            }
        }

        // Re-anchor the loop region the same way: if the user dragged a
        // selection around the anchor in cell A, that selection follows the
        // anchor when they Next → into cell B, so they can keep auditioning
        // the same musical region as the manual-anchor click chimes in.
        // On the very first cell opened in the inspector, pre-select a sensible
        // default loop region so pressing Play immediately loops the attack or
        // legato transition without a manual drag:
        //   - Short / Sustain / Legato attack: [0.0 s, 1.0 s] (60 BPM pulse
        //     starting at t=0 ms with the pre-roll before Note 1; if Note 1 is
        //     unusually late, shifts to start 200 ms before Note 1).
        //   - Legato transition: [Note 2 - 500 ms, max(Note 2, est. transition) + 1.0 s]
        //     so Note 1 is heard for at least 500 ms and Note 2 for at least ~1 s.
        loopStart.reset();
        loopEnd  .reset();
        if (savedRelLoop.has_value() && analysis != nullptr)
        {
            const double newAnchor = offsetAnchorSec();
            const double s = juce::jlimit (0.0, total, newAnchor + savedRelLoop->first);
            const double e = juce::jlimit (0.0, total, newAnchor + savedRelLoop->second);
            if (e - s > 1e-4)
            {
                loopStart = s;
                loopEnd   = e;
            }
        }
        else if (! hadAnalysis && analysis != nullptr && total > 1e-4)
        {
            constexpr double kDefaultAttackLoopSec = 1.0;  // 60 BPM pulse
            const double anchor = offsetAnchorSec();
            double s = 0.0;
            double e = 0.0;
            if (analysis->isLegato)
            {
                double estEndBase = anchor;
                if (! analysis->activeLegatoOnsetDetector.empty())
                {
                    if (const auto it = analysis->legatoOnsetByDetectorSec.find (
                            analysis->activeLegatoOnsetDetector);
                        it != analysis->legatoOnsetByDetectorSec.end())
                    {
                        estEndBase = std::max (anchor, it->second);
                    }
                }
                s = juce::jlimit (0.0, total, anchor - 0.5);
                e = juce::jlimit (0.0, total, estEndBase + 1.0);
            }
            else
            {
                // Start at t=0 ms so the pre-roll before Note 1 is included;
                // only shift later if Note 1 sits unusually far into the file.
                s = (anchor <= 0.5) ? 0.0 : juce::jlimit (0.0, total, anchor - 0.2);
                e = std::min (total, s + kDefaultAttackLoopSec);
            }
            if (e - s > 1e-4)
            {
                loopStart = s;
                loopEnd   = e;
            }
        }
        repaint();
    }

    void setPlayheadSec (double s) noexcept { playheadSec = s; }

    [[nodiscard]] double getViewStart() const noexcept { return viewStart; }
    [[nodiscard]] double getViewEnd()   const noexcept { return viewEnd; }
    [[nodiscard]] std::optional<std::pair<double, double>> getLoopRegion() const
    {
        if (loopStart.has_value() && loopEnd.has_value() && *loopEnd > *loopStart)
            return std::pair { *loopStart, *loopEnd };
        return std::nullopt;
    }

    /** Time under the hover cursor in seconds, or nullopt when the mouse
     *  has left the plot.  Used by the Set-anchor toolbar button so the
     *  user can hover where they hear the note and click. */
    [[nodiscard]] std::optional<double> getHoverTimeSec() const
    {
        if (! hoverX.has_value()) return std::nullopt;
        return pixelToTime (*hoverX);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        hoverX = e.x;
        repaint();
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        // Intentionally keep hoverX so the user can hover over the plot,
        // then move the mouse up to the "Set anchor" toolbar button —
        // the anchor lands at the last position inside the plot.  The
        // hairline + info box stay drawn as a visual confirmation.
        repaint();
    }

    void setViewRange (double start, double end)
    {
        const auto total = totalSeconds();
        const auto requestedWidth = std::max (1e-4, end - start);
        // Preserve the requested width when one edge would clip past a
        // boundary — clamping each edge independently collapses the
        // window into a zoom, which made a plain drag-scroll look like a
        // zoom whenever it ran into the start / end of the file.
        if (requestedWidth > total)
        {
            viewStart = 0.0;
            viewEnd   = total;
        }
        else if (start < 0.0)
        {
            viewStart = 0.0;
            viewEnd   = requestedWidth;
        }
        else if (end > total)
        {
            viewEnd   = total;
            viewStart = total - requestedWidth;
        }
        else
        {
            viewStart = start;
            viewEnd   = end;
        }
        repaint();
    }

    void zoomBy (double factor, double centreSec)
    {
        const auto width = viewEnd - viewStart;
        const auto newWidth = juce::jlimit (0.001, totalSeconds(), width / factor);
        const auto frac = (centreSec - viewStart) / std::max (1e-9, width);
        const auto newStart = centreSec - frac * newWidth;
        setViewRange (newStart, newStart + newWidth);
    }

    void resetZoom() { setViewRange (0.0, totalSeconds()); }

    // ── Mouse interactions: shift+drag → loop region; plain drag → scroll. ──
    void mouseDown (const juce::MouseEvent& e) override
    {
        dragStartSec = pixelToTime (e.x);
        if (e.mods.isShiftDown())
        {
            loopStart = dragStartSec;
            loopEnd   = dragStartSec;
            settingLoop = true;
        }
        else
        {
            settingLoop = false;
            scrollAnchor = viewStart;
            scrollAnchorX = e.x;
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        hoverX = e.x;
        if (settingLoop)
        {
            loopEnd = pixelToTime (e.x);
            if (*loopEnd < *loopStart)
                std::swap (*loopEnd, *loopStart);
            repaint();
            return;
        }
        const auto dx = e.x - scrollAnchorX;
        const auto width = viewEnd - viewStart;
        const auto shift = -dx / static_cast<double> (juce::jmax (1, getWidth()))
                              * width;
        setViewRange (scrollAnchor + shift, scrollAnchor + shift + width);
    }

    void mouseWheelMove (const juce::MouseEvent& e,
                          const juce::MouseWheelDetails& w) override
    {
        // Wheel always zooms around the cursor; scrolling stays on the
        // click-drag path so a casual wheel tick can't slide the viewport
        // out from under the user.
        const auto delta = std::abs (w.deltaY) > std::abs (w.deltaX)
                              ? w.deltaY : w.deltaX;
        if (delta == 0.0f)
            return;
        const auto centre = pixelToTime (e.x);
        if (delta > 0.0f) zoomBy (1.2,        centre);
        else              zoomBy (1.0 / 1.2,  centre);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg());

        if (analysis == nullptr || analysis->audio.getNumSamples() == 0)
        {
            g.setColour (theme::textDim());
            g.setFont (juce::FontOptions (13.0f));
            g.drawText ("No cell loaded.", getLocalBounds(),
                          juce::Justification::centred);
            return;
        }

        auto bounds = getLocalBounds().reduced (4);
        const int rowGap = 4;
        const int laneH = (bounds.getHeight() - 2 * rowGap) / 3;
        auto waveLane  = bounds.removeFromTop (laneH);   bounds.removeFromTop (rowGap);
        auto pitchLane = bounds.removeFromTop (laneH);   bounds.removeFromTop (rowGap);
        auto rmsLane   = bounds;

        drawWaveform (g, waveLane);
        drawPitch    (g, pitchLane);
        drawRms      (g, rmsLane);

        // Time markers + loop region span all three lanes.
        const auto fullArea = getLocalBounds().reduced (4);
        drawGrid    (g, fullArea);
        drawMarkers (g, fullArea);
        drawLoop    (g, fullArea);
        drawPlayhead(g, fullArea);
        drawHover   (g, fullArea);
    }

private:
    const CellAnalysis* analysis { nullptr };
    double viewStart { 0.0 };
    double viewEnd   { 1.0 };
    double playheadSec { 0.0 };

    std::optional<double> loopStart;
    std::optional<double> loopEnd;
    bool   settingLoop  { false };
    double dragStartSec { 0.0 };
    double scrollAnchor { 0.0 };
    int    scrollAnchorX { 0 };

    /** Current mouse cursor x in plot pixels (empty when the cursor left
     *  the component).  Drives the hover line + info-box overlay. */
    std::optional<int> hoverX;

    /** Which analysis-lane traces are currently drawn.  Indexed by
     *  `TraceKind`.  Default-on: plain RMS + YIN confidence (matches
     *  the previous behaviour). */
    std::array<bool, 10> traceVisible { true, false, false, false, false, true, false, false, false, false };

    // Analysis-onset display state — driven by the toolbar's Onsets button
    // and the per-detector subset picker on its context menu.
    bool                showAnalysisOnsets { false };
    std::array<bool, 7> detectorVisible        { false, false, false, false, false, false, false };
    std::array<bool, 6> legatoDetectorVisible  { false, false, false, false, false, false };
    std::array<bool, 5> sustainDetectorVisible { false, false, false, false, false };

    [[nodiscard]] double totalSeconds() const noexcept
    {
        if (analysis == nullptr) return 1.0;
        return std::max (1e-3,
                          analysis->audio.getNumSamples()
                              / static_cast<double> (analysis->sampleRate));
    }

    [[nodiscard]] double pixelToTime (int x) const
    {
        const auto frac = (x - 4) / static_cast<double> (juce::jmax (1, getWidth() - 8));
        return viewStart + juce::jlimit (0.0, 1.0, frac) * (viewEnd - viewStart);
    }

    void drawWaveform (juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.setColour (theme::surface());
        g.fillRect (area);

        const auto* x = analysis->audio.getReadPointer (0);
        const int n   = analysis->audio.getNumSamples();
        const int sr  = analysis->sampleRate;
        const int startSample = juce::jlimit (0, n - 1,
                                                static_cast<int> (viewStart * sr));
        const int endSample   = juce::jlimit (startSample + 1, n,
                                                static_cast<int> (viewEnd   * sr));
        const auto numPixels  = area.getWidth();
        const float midY      = static_cast<float> (area.getCentreY());
        const float halfH     = static_cast<float> (area.getHeight()) / 2.0f - 2.0f;

        // Normalise so the waveform fills the lane.  Quiet patches were
        // appearing as a flat line because the raw amplitude (<<1) made
        // the rendered curve invisibly small — scaling by 1/peak makes
        // every cell readable while preserving relative dynamics within
        // the cell.  The peak is taken over the entire buffer (channel 0)
        // so the scale doesn't change as the user pans the viewport.
        float peakAbs = 0.0f;
        for (int s = 0; s < n; ++s)
            peakAbs = std::max (peakAbs, std::abs (x[s]));
        const float scale = peakAbs > 1.0e-6f ? 1.0f / peakAbs : 1.0f;

        g.setColour (theme::accent());
        for (int p = 0; p < numPixels; ++p)
        {
            const int s0 = startSample
                              + (p * (endSample - startSample)) / numPixels;
            const int s1 = startSample
                              + ((p + 1) * (endSample - startSample)) / numPixels;
            if (s1 <= s0) continue;
            float lo = 0.0f, hi = 0.0f;
            // Use channel 0 for simplicity; multi-channel callers can pre-mix.
            for (int s = s0; s < s1; ++s)
            {
                lo = std::min (lo, x[s]);
                hi = std::max (hi, x[s]);
            }
            const float xpx = static_cast<float> (area.getX() + p);
            g.drawLine (xpx, midY - hi * scale * halfH,
                          xpx, midY - lo * scale * halfH);
        }

        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (10.0f));
        g.drawText (peakAbs > 0.0f
                        ? juce::String::formatted ("waveform (peak %.3f, normalised)", peakAbs)
                        : juce::String ("waveform"),
                      area.removeFromTop (12).withTrimmedLeft (4),
                      juce::Justification::topLeft);
    }

    void drawPitch (juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.setColour (theme::surface());
        g.fillRect (area);

        const double target = analysis->targetHz;
        if (target <= 0.0) return;

        // Cents-vs-destination axis.  When the cell has a distinct start
        // note (legato), widen the y-axis so both notes' reference lines
        // are visible and the held-note pitch trajectory shows up.
        const double startCents = analysis->startHz > 0.0
                                      ? 1200.0 * std::log2 (analysis->startHz / target)
                                      : 0.0;
        const double margin     = 40.0;     // headroom above/below the outer note
        const double maxAbs     = std::max (100.0, std::abs (startCents) + margin);
        const double yMinCents  = std::min (-100.0, startCents - margin);
        const double yMaxCents  = std::max (+100.0, startCents + margin);
        const double yRange     = yMaxCents - yMinCents;

        const float topY    = static_cast<float> (area.getY() + 14);  // leave room for label
        const float botY    = static_cast<float> (area.getBottom() - 2);
        const float laneH   = botY - topY;

        auto centsToY = [&] (double cents)
        {
            const double f = (cents - yMinCents) / yRange;
            return botY - static_cast<float> (juce::jlimit (0.0, 1.0, f)) * laneH;
        };
        auto drawBand = [&] (double centreCents, juce::Colour col)
        {
            g.setColour (col.withAlpha (0.18f));
            const float top    = centsToY (centreCents + kTargetBandCents);
            const float bottom = centsToY (centreCents - kTargetBandCents);
            g.fillRect (juce::Rectangle<float> (
                            static_cast<float> (area.getX()), top,
                            static_cast<float> (area.getWidth()), bottom - top));
            g.setColour (col.withAlpha (0.7f));
            g.drawHorizontalLine (static_cast<int> (centsToY (centreCents)),
                                    static_cast<float> (area.getX()),
                                    static_cast<float> (area.getRight()));
        };

        // Destination (note 2) — bright accent.
        drawBand (0.0, theme::accent());
        // Start (note 1) — muted blue, when present and not coinciding.
        const bool hasStart = analysis->startHz > 0.0
                                  && std::abs (startCents) > 1.0;
        if (hasStart)
        {
            drawBand (startCents, juce::Colours::skyblue);
            // Midpoint reference line in cents — half-way between note 1
            // and note 2 in semitone (= cents) space.  Drawn dashed so it
            // doesn't compete with the two real reference lines, but
            // makes the midpoint-crossing detector readable by eye on
            // the existing pitch trace.
            const double midpointCents = startCents * 0.5;
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            const float midY = centsToY (midpointCents);
            const float dashes[] = { 4.0f, 4.0f };
            g.drawDashedLine (juce::Line<float> (
                                  static_cast<float> (area.getX()), midY,
                                  static_cast<float> (area.getRight()), midY),
                              dashes, 2, 1.0f);
        }

        // Pitch frames mapped to cents-vs-destination, clipped to the
        // visible y-range.
        g.setColour (juce::Colours::lightyellow);
        const auto fullRect = getLocalBounds().reduced (4);
        for (const auto& f : analysis->pitchFrames)
        {
            if (f.frequencyHz <= 0.0f) continue;
            const double cents = 1200.0 * std::log2 (f.frequencyHz / target);
            if (cents < yMinCents || cents > yMaxCents) continue;
            const float xpx = timeToX (f.timeSeconds, viewStart, viewEnd, fullRect);
            const float ypx = centsToY (cents);
            g.fillEllipse (xpx - 1.5f, ypx - 1.5f, 3.0f, 3.0f);
        }

        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (10.0f));
        const juce::String head = hasStart
            ? juce::String::formatted ("pitch (cents vs %.1f Hz; start %.1f Hz at %.0f",
                                          target, analysis->startHz, startCents)
                  + app::utf8 (u8" ¢)")
            : juce::String ("pitch (cents vs target ")
                  + juce::String (target, 1) + " Hz)";
        g.drawText (head, area.removeFromTop (12).withTrimmedLeft (4),
                      juce::Justification::topLeft);

        juce::ignoreUnused (maxAbs);
    }

    void drawRms (juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.setColour (theme::surface());
        g.fillRect (area);

        const auto fullRect = getLocalBounds().reduced (4);
        const float baseY  = static_cast<float> (area.getBottom() - 2);
        const float height = static_cast<float> (area.getHeight()) - 14.0f;  // leave room for label

        const int hop = std::max (1, analysis->rmsHopSamples);
        const int rmsWinSamples = static_cast<int> ((kRmsWindowMs / 1000.0)
                                                       * analysis->sampleRate);
        const int halfWin = rmsWinSamples / 2;

        struct TraceSpec
        {
            TraceKind kind;
            juce::String  name;
            juce::Colour  colour;
            float         strokeWidth;
            bool          usesStftTimes;   // false = RMS-hop indexing
            const std::vector<float>* values;
        };

        const std::vector<TraceSpec> specs {
            { TraceKind::Rms,           "RMS",            juce::Colours::white,                1.5f, false, &analysis->rmsEnvelope },
            { TraceKind::RmsDerivative, "RMS d/dt",       juce::Colours::lightblue,             1.5f, false, &analysis->rmsDerivativeEnvelope },
            { TraceKind::HpRms,         "HP-RMS",         juce::Colours::violet,                1.5f, false, &analysis->hpRmsEnvelope },
            { TraceKind::SpectralFlux,  "Spectral flux",  juce::Colours::magenta,               1.5f, true,  &analysis->spectralFluxFrames },
            { TraceKind::Hfc,           "HFC",            juce::Colours::orange,                1.5f, true,  &analysis->hfcFrames },
            { TraceKind::YinConfidence, "YIN confidence", juce::Colours::cyan.withAlpha (0.8f), 1.0f, false, nullptr },   // sourced from pitchFrames
            { TraceKind::PitchSlope,    "Pitch slope",    juce::Colours::lime.withAlpha (0.8f), 1.5f, false, nullptr },   // sourced from pitchSlopeEnvelope + pitchFramesForLegato
            { TraceKind::PatWeight,       "PAT weight",     juce::Colours::coral,                 1.5f, false, &analysis->patWeightEnvelope },
            { TraceKind::TargetedFlux,    "Target flux",    juce::Colours::cyan,                  1.5f, false, nullptr },   // sourced from targetedFluxFrames
            { TraceKind::HarmonicBalance, "Harm. bal.",     juce::Colours::mediumspringgreen,     1.5f, false, nullptr },   // sourced from harmonicBalanceFrames [0, 1]
        };

        juce::StringArray legendParts;
        for (const auto& spec : specs)
        {
            if (! traceVisible[static_cast<std::size_t> (spec.kind)])
                continue;

            // YIN confidence is a special case — values live on
            // pitchFrames, already normalised to [0, 1].
            if (spec.kind == TraceKind::YinConfidence)
            {
                g.setColour (spec.colour);
                juce::Path p;
                bool first = true;
                for (const auto& f : analysis->pitchFrames)
                {
                    const float xpx = timeToX (f.timeSeconds, viewStart, viewEnd, fullRect);
                    const float ypx = baseY - juce::jlimit (0.0f, 1.0f, f.confidence) * height;
                    if (first) { p.startNewSubPath (xpx, ypx); first = false; }
                    else         p.lineTo          (xpx, ypx);
                }
                g.strokePath (p, juce::PathStrokeType (spec.strokeWidth));
                legendParts.add (spec.name + " (" + spec.colour.toDisplayString (false) + ")");
                continue;
            }

            // Pitch slope is a per-viewport-normalised signed Δcents/Δt curve
            // sourced from the legato pitch frames.  Only visible on
            // Legato cells where pitchFramesForLegato was actually
            // computed; otherwise the toggle just shows nothing.
            if (spec.kind == TraceKind::PitchSlope)
            {
                if (analysis->pitchSlopeEnvelope.empty()
                    || analysis->pitchFramesForLegato.size() != analysis->pitchSlopeEnvelope.size())
                    continue;
                // Per-viewport peak normalisation, same idea as the other
                // amplitude traces.
                const double padSec = 0.005;
                float maxSlope = 1e-9f;
                for (std::size_t i = 0; i < analysis->pitchFramesForLegato.size(); ++i)
                {
                    const auto t = analysis->pitchFramesForLegato[i].timeSeconds;
                    if (t < viewStart - padSec || t > viewEnd + padSec) continue;
                    maxSlope = std::max (maxSlope, analysis->pitchSlopeEnvelope[i]);
                }
                g.setColour (spec.colour);
                juce::Path p;
                bool first = true;
                for (std::size_t i = 0; i < analysis->pitchFramesForLegato.size(); ++i)
                {
                    const float xpx = timeToX (
                        analysis->pitchFramesForLegato[i].timeSeconds,
                        viewStart, viewEnd, fullRect);
                    const float ypx = baseY
                        - juce::jlimit (0.0f, 1.0f, analysis->pitchSlopeEnvelope[i] / maxSlope)
                              * height;
                    if (first) { p.startNewSubPath (xpx, ypx); first = false; }
                    else         p.lineTo          (xpx, ypx);
                }
                g.strokePath (p, juce::PathStrokeType (spec.strokeWidth));
                legendParts.add (spec.name);
                continue;
            }

            if (spec.kind == TraceKind::TargetedFlux)
            {
                if (analysis->targetedFluxFrames.empty())
                    continue;
                const double padSec = 0.005;
                float maxFlux = 1e-9f;
                for (const auto& f : analysis->targetedFluxFrames)
                {
                    if (f.timeSeconds < viewStart - padSec || f.timeSeconds > viewEnd + padSec)
                        continue;
                    maxFlux = std::max (maxFlux, f.value);
                }
                g.setColour (spec.colour);
                juce::Path p;
                bool first = true;
                for (const auto& f : analysis->targetedFluxFrames)
                {
                    const float xpx = timeToX (f.timeSeconds, viewStart, viewEnd, fullRect);
                    const float ypx = baseY
                        - juce::jlimit (0.0f, 1.0f, f.value / maxFlux) * height;
                    if (first) { p.startNewSubPath (xpx, ypx); first = false; }
                    else         p.lineTo          (xpx, ypx);
                }
                g.strokePath (p, juce::PathStrokeType (spec.strokeWidth));
                legendParts.add (spec.name);
                continue;
            }

            if (spec.kind == TraceKind::HarmonicBalance)
            {
                if (analysis->harmonicBalanceFrames.empty())
                    continue;
                // Natural [0, 1] scale with dashed threshold line at balanceThreshold.
                const float thresh = std::clamp (
                    analysis->legatoDetectorConfig.balanceThreshold, 0.1f, 0.9f);
                const float threshY = baseY - thresh * height;
                g.setColour (spec.colour.withAlpha (0.45f));
                const float dashes[2] = { 4.0f, 4.0f };
                g.drawDashedLine (
                    juce::Line<float> (static_cast<float> (fullRect.getX()), threshY,
                                       static_cast<float> (fullRect.getRight()), threshY),
                    dashes, 2, 1.0f);

                g.setColour (spec.colour);
                juce::Path p;
                bool first = true;
                for (const auto& f : analysis->harmonicBalanceFrames)
                {
                    const float xpx = timeToX (f.timeSeconds, viewStart, viewEnd, fullRect);
                    const float ypx = baseY - juce::jlimit (0.0f, 1.0f, f.value) * height;
                    if (first) { p.startNewSubPath (xpx, ypx); first = false; }
                    else         p.lineTo          (xpx, ypx);
                }
                g.strokePath (p, juce::PathStrokeType (spec.strokeWidth));
                legendParts.add (spec.name);
                continue;
            }

            const auto* values = spec.values;
            if (values == nullptr || values->empty())
                continue;

            // Normalise against the largest value *inside the current
            // viewport* (with a tiny pad so adjacent samples are
            // included).  Buffer-wide normalisation made the trace look
            // flat whenever a single huge spike outside the viewport
            // (a note-1 attack, say) anchored the y-axis — zooming into
            // a legato transition was useless because the transition's
            // smaller-but-real flux got squashed.  Per-viewport scaling
            // makes whatever you're looking at fill the lane.
            const double padSec = 0.005;  // 5 ms of slop on each side
            const double winStart = viewStart - padSec;
            const double winEnd   = viewEnd   + padSec;
            float maxV = 1e-9f;
            for (std::size_t i = 0; i < values->size(); ++i)
            {
                double t = 0.0;
                if (spec.usesStftTimes)
                {
                    if (i >= analysis->stftTimesSec.size())
                        break;
                    t = analysis->stftTimesSec[i];
                }
                else
                {
                    const auto sampleIndex = static_cast<std::size_t> (hop) * i
                                                  + static_cast<std::size_t> (halfWin);
                    t = static_cast<double> (sampleIndex)
                            / static_cast<double> (analysis->sampleRate);
                }
                if (t < winStart || t > winEnd) continue;
                maxV = std::max (maxV, (*values)[i]);
            }

            g.setColour (spec.colour);
            juce::Path p;
            bool first = true;
            for (std::size_t i = 0; i < values->size(); ++i)
            {
                double t = 0.0;
                if (spec.usesStftTimes)
                {
                    if (i >= analysis->stftTimesSec.size())
                        break;
                    t = analysis->stftTimesSec[i];
                }
                else
                {
                    const auto sampleIndex = static_cast<std::size_t> (hop) * i
                                                  + static_cast<std::size_t> (halfWin);
                    t = static_cast<double> (sampleIndex)
                            / static_cast<double> (analysis->sampleRate);
                }
                const float xpx = timeToX (t, viewStart, viewEnd, fullRect);
                const float ypx = baseY - ((*values)[i] / maxV) * height;
                if (first) { p.startNewSubPath (xpx, ypx); first = false; }
                else         p.lineTo          (xpx, ypx);
            }
            g.strokePath (p, juce::PathStrokeType (spec.strokeWidth));
            legendParts.add (spec.name);

            // When drawing the plain RMS trace, overlay a faint dashed
            // horizontal line at the RMS-Derivative detector's adaptive
            // floor (the absolute level below which the detector refuses
            // to fire).  Same y-scale as the RMS trace so the user can
            // see exactly where the signal needs to climb before the
            // detector is allowed to trigger.
            if (spec.kind == TraceKind::Rms
                && analysis->rmsDerivativeFloor > 0.0f
                && maxV > 0.0f)
            {
                const float frac  = juce::jlimit (0.0f, 1.0f,
                                                       analysis->rmsDerivativeFloor / maxV);
                const float floorY = baseY - frac * height;
                g.setColour (spec.colour.withAlpha (0.45f));
                const float dashes[] = { 5.0f, 4.0f };
                g.drawDashedLine (juce::Line<float> (
                                       static_cast<float> (fullRect.getX()), floorY,
                                       static_cast<float> (fullRect.getRight()), floorY),
                                   dashes, 2, 1.0f);
                const float floorDb = 20.0f * std::log10 (
                    std::max (1.0e-9f, analysis->rmsDerivativeFloor));
                g.setFont (juce::FontOptions (10.0f));
                g.drawText (juce::String::formatted ("floor %+0.0f dBFS", floorDb),
                              juce::Rectangle<int> (
                                  fullRect.getX() + 4,
                                  static_cast<int> (floorY) - 11,
                                  120, 11),
                              juce::Justification::bottomLeft);
            }
        }

        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (10.0f));
        const auto label = legendParts.isEmpty()
                              ? app::utf8 (u8"(no traces visible — toggle some on the toolbar)")
                              : juce::String ("traces: ") + legendParts.joinIntoString (", ");
        g.drawText (label, area.removeFromTop (12).withTrimmedLeft (4),
                      juce::Justification::topLeft);
    }

    /** Faint vertical grid centered on the cell anchor (note 2 for legato,
     *  note 1 otherwise).  Picks a "nice" spacing (1, 2, 5, 10, 20, … ms)
     *  so that gridlines stay roughly 50–100 px apart at any zoom level.
     *  Every fifth line is drawn a bit brighter and labelled with its
     *  offset in ms, so the user can read a time off the plot directly. */
    void drawGrid (juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (analysis == nullptr) return;
        const double anchorSec = offsetAnchorSec();
        const double viewWidthMs = std::max (1e-6, (viewEnd - viewStart) * 1000.0);
        const int    plotPxW     = juce::jmax (1, area.getWidth());

        // Target ~70 px per minor gridline; clamp to the "nice" 1/2/5 series.
        static constexpr double niceSteps[] = {
            0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0,
            100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0
        };
        const double targetMs = viewWidthMs * 70.0 / plotPxW;
        double stepMs = niceSteps[0];
        for (const auto s : niceSteps) { if (s >= targetMs) { stepMs = s; break; } stepMs = s; }

        const double stepSec = stepMs / 1000.0;
        const int firstK = static_cast<int> (std::floor ((viewStart - anchorSec) / stepSec));
        const int lastK  = static_cast<int> (std::ceil  ((viewEnd   - anchorSec) / stepSec));

        const auto minorColour = theme::textDim().withAlpha (0.18f);
        const auto majorColour = theme::textDim().withAlpha (0.35f);
        const auto labelColour = theme::textDim().withAlpha (0.7f);

        g.setFont (juce::FontOptions (10.0f));

        for (int k = firstK; k <= lastK; ++k)
        {
            const double t = anchorSec + k * stepSec;
            if (t < viewStart || t > viewEnd) continue;
            const auto frac = (t - viewStart) / (viewEnd - viewStart);
            const int x = area.getX() + static_cast<int> (frac * area.getWidth());
            const bool major = (k % 5) == 0;
            g.setColour (major ? majorColour : minorColour);
            g.drawVerticalLine (x, static_cast<float> (area.getY()),
                                  static_cast<float> (area.getBottom()));
            if (major)
            {
                const double offsetMs = k * stepMs;
                juce::String label;
                if (std::abs (offsetMs) < 1e-6)
                    label = "0";
                else if (stepMs >= 1.0)
                    label = juce::String::formatted ("%+0.0f ms", offsetMs);
                else
                    label = juce::String::formatted ("%+0.1f ms", offsetMs);
                g.setColour (labelColour);
                g.drawText (label, juce::Rectangle<int> (x + 2, area.getBottom() - 14,
                                                              60, 12),
                              juce::Justification::topLeft);
            }
        }
    }

    void drawMarkers (juce::Graphics& g, juce::Rectangle<int> area)
    {
        auto vline = [&] (double t, juce::Colour col, const juce::String& label)
        {
            if (t < viewStart || t > viewEnd) return;
            const float x = timeToX (t, viewStart, viewEnd, area);
            g.setColour (col);
            g.drawLine (x, static_cast<float> (area.getY()),
                           x, static_cast<float> (area.getBottom()), 1.5f);
            g.setColour (col.brighter (0.4f));
            g.setFont (juce::FontOptions (10.0f));
            g.drawText (label, juce::Rectangle<int> (
                                   static_cast<int> (x) + 3, area.getY() + 2,
                                   200, 12),
                          juce::Justification::topLeft);
        };

        if (analysis->isLegato || analysis->isLegatoAttack)
        {
            vline (analysis->note1OnSec,
                   analysis->isLegatoAttack ? juce::Colours::orange.brighter (0.3f) : juce::Colours::orange,
                   "note 1 on");
            vline (analysis->note2OnSec,
                   analysis->isLegato ? juce::Colours::orange.brighter (0.3f) : juce::Colours::orange,
                   "note 2 on");
        }
        else
        {
            vline (analysis->note1OnSec, juce::Colours::orange.brighter (0.3f), "note on");
        }
        // Per-detector onset markers for short cells.  Distinct colours
        // so the user can tell at a glance which detector lands where.
        auto detectorColour = [] (const std::string& name) -> juce::Colour
        {
            if (name == "absolute_threshold")     return juce::Colours::grey;
            if (name == "peak_relative")          return juce::Colours::cyan;
            if (name == "rms_derivative")         return juce::Colours::limegreen;
            if (name == "spectral_flux")          return juce::Colours::magenta;
            if (name == "hfc")                    return juce::Colours::orange;
            if (name == "hp_rms_derivative")      return juce::Colours::violet;
            if (name == "perceptual_attack_time") return juce::Colours::gold;
            return juce::Colours::white;
        };
        // Map a detector's YAML key back to its OnsetDetectorKind enum
        // index so the visibility array (indexed by enum) can be consulted.
        auto detectorKindIndex = [] (const std::string& name) -> std::optional<std::size_t>
        {
            using K = measure::OnsetDetectorKind;
            if (name == "absolute_threshold")     return static_cast<std::size_t> (K::AbsoluteThreshold);
            if (name == "peak_relative")          return static_cast<std::size_t> (K::PeakRelative);
            if (name == "rms_derivative")         return static_cast<std::size_t> (K::RmsDerivative);
            if (name == "spectral_flux")          return static_cast<std::size_t> (K::SpectralFlux);
            if (name == "hfc")                    return static_cast<std::size_t> (K::HighFrequencyContent);
            if (name == "hp_rms_derivative")      return static_cast<std::size_t> (K::HighPassRmsDerivative);
            if (name == "perceptual_attack_time") return static_cast<std::size_t> (K::PerceptualAttackTime);
            return std::nullopt;
        };
        if (showAnalysisOnsets)
        {
            for (const auto& [name, sec] : analysis->onsetByDetectorSec)
            {
                if (const auto idx = detectorKindIndex (name);
                    idx.has_value() && ! detectorVisible[*idx])
                    continue;
                vline (sec, detectorColour (name),
                         formatDetectorLabel (name, analysis->detectorConfig));
            }

            // Parallel palette for the legato-detector family so they
            // don't collide visually with the short-onset markers.
            auto legatoColour = [] (const std::string& name) -> juce::Colour
            {
                if (name == "pitch_arrival")           return juce::Colours::yellowgreen;
                if (name == "pitch_departure")         return juce::Colours::orangered;
                if (name == "pitch_midpoint_crossing") return juce::Colours::magenta;
                if (name == "pitch_slope_peak")        return juce::Colours::lime;
                if (name == "targeted_spectral_flux")  return juce::Colours::cyan;
                if (name == "harmonic_energy_balance") return juce::Colours::gold;
                return juce::Colours::white;
            };
            auto legatoKindIndex = [] (const std::string& name) -> std::optional<std::size_t>
            {
                using LK = measure::LegatoOnsetDetectorKind;
                if (name == "pitch_arrival")           return static_cast<std::size_t> (LK::PitchArrival);
                if (name == "pitch_departure")         return static_cast<std::size_t> (LK::PitchDeparture);
                if (name == "pitch_midpoint_crossing") return static_cast<std::size_t> (LK::PitchMidpointCrossing);
                if (name == "pitch_slope_peak")        return static_cast<std::size_t> (LK::PitchSlopePeak);
                if (name == "targeted_spectral_flux")  return static_cast<std::size_t> (LK::TargetedSpectralFlux);
                if (name == "harmonic_energy_balance") return static_cast<std::size_t> (LK::HarmonicEnergyBalance);
                return std::nullopt;
            };
            for (const auto& [name, sec] : analysis->legatoOnsetByDetectorSec)
            {
                if (const auto idx = legatoKindIndex (name);
                    idx.has_value() && ! legatoDetectorVisible[*idx])
                    continue;
                vline (sec, legatoColour (name),
                         formatLegatoDetectorLabel (name, analysis->legatoDetectorConfig));
            }

            // Parallel palette for the sustain-detector family.
            auto sustainColour = [] (const std::string& name) -> juce::Colour
            {
                if (name == "percent_of_sustain")     return juce::Colours::gold;
                if (name == "rms_derivative_peak")    return juce::Colours::deepskyblue;
                if (name == "pitch_arrival")          return juce::Colours::mediumspringgreen;
                if (name == "spectral_flux_peak")     return juce::Colours::violet;
                if (name == "perceptual_attack_time") return juce::Colours::coral;
                return juce::Colours::white;
            };
            auto sustainKindIndex = [] (const std::string& name) -> std::optional<std::size_t>
            {
                using SK = measure::SustainOnsetDetectorKind;
                if (name == "percent_of_sustain")     return static_cast<std::size_t> (SK::PercentOfSustain);
                if (name == "rms_derivative_peak")    return static_cast<std::size_t> (SK::RmsDerivativePeak);
                if (name == "pitch_arrival")          return static_cast<std::size_t> (SK::PitchArrival);
                if (name == "spectral_flux_peak")     return static_cast<std::size_t> (SK::SpectralFluxPeak);
                if (name == "perceptual_attack_time") return static_cast<std::size_t> (SK::PerceptualAttackTime);
                return std::nullopt;
            };
            for (const auto& [name, sec] : analysis->sustainOnsetByDetectorSec)
            {
                if (const auto idx = sustainKindIndex (name);
                    idx.has_value() && ! sustainDetectorVisible[*idx])
                    continue;
                vline (sec, sustainColour (name),
                         formatSustainDetectorLabel (name, analysis->sustainDetectorConfig));
            }
        }

        // Highlight the time that drives this cell's recommendation as a
        // thick yellow line — visible across all lanes and labelled with
        // its source.  For Short cells we point at the active detector's
        // onset; for Sustain we point at the active sustain detector (or
        // the 90 %-sustain fallback); for Legato we point at the active
        // legato detector (or later of pitch-arrival and 90 % sustain).
        std::optional<double> recommendedSec;
        juce::String           recommendedLabel;
        // For Legato cells, the active legato detector drives the
        // recommendation; for Sustain cells it's the active sustain detector;
        // for Short cells it's the active short detector.
        if (analysis->isLegato
            && ! analysis->legatoOnsetByDetectorSec.empty()
            && ! analysis->activeLegatoOnsetDetector.empty())
        {
            if (auto it = analysis->legatoOnsetByDetectorSec.find (
                              analysis->activeLegatoOnsetDetector);
                it != analysis->legatoOnsetByDetectorSec.end())
            {
                recommendedSec   = it->second;
                recommendedLabel = "recommended ("
                                       + formatLegatoDetectorLabel (
                                              analysis->activeLegatoOnsetDetector,
                                              analysis->legatoDetectorConfig)
                                       + ")";
            }
        }
        if (! recommendedSec.has_value()
            && analysis->isSustain
            && ! analysis->sustainOnsetByDetectorSec.empty()
            && ! analysis->activeSustainOnsetDetector.empty())
        {
            if (auto it = analysis->sustainOnsetByDetectorSec.find (
                              analysis->activeSustainOnsetDetector);
                it != analysis->sustainOnsetByDetectorSec.end())
            {
                recommendedSec   = it->second;
                recommendedLabel = "recommended ("
                                       + formatSustainDetectorLabel (
                                              analysis->activeSustainOnsetDetector,
                                              analysis->sustainDetectorConfig)
                                       + ")";
            }
        }
        if (! recommendedSec.has_value()
            && ! analysis->isLegato
            && ! analysis->isSustain
            && ! analysis->onsetByDetectorSec.empty()
            && ! analysis->activeOnsetDetector.empty())
        {
            if (auto it = analysis->onsetByDetectorSec.find (analysis->activeOnsetDetector);
                it != analysis->onsetByDetectorSec.end())
            {
                recommendedSec   = it->second;
                recommendedLabel = "recommended ("
                                       + formatDetectorLabel (analysis->activeOnsetDetector,
                                                                 analysis->detectorConfig)
                                       + ")";
            }
        }
        if (! recommendedSec.has_value())
        {
            // Sustain / legacy-legato fallback.
            const bool haveBoth = analysis->time90PctSec.has_value()
                                       && analysis->timePitchArrivalSec.has_value();
            if (haveBoth)
            {
                recommendedSec = std::max (*analysis->time90PctSec,
                                              *analysis->timePitchArrivalSec);
                recommendedLabel = "recommended (later of 90% RMS / pitch arrival)";
            }
            else if (analysis->time90PctSec.has_value())
            {
                recommendedSec   = analysis->time90PctSec;
                recommendedLabel = "recommended (90% RMS)";
            }
            else if (analysis->timePitchArrivalSec.has_value())
            {
                recommendedSec   = analysis->timePitchArrivalSec;
                recommendedLabel = "recommended (pitch arrival)";
            }
        }

        if (showAnalysisOnsets
            && recommendedSec.has_value()
            && *recommendedSec >= viewStart && *recommendedSec <= viewEnd)
        {
            const float x = timeToX (*recommendedSec, viewStart, viewEnd, area);
            g.setColour (juce::Colours::yellow);
            g.drawLine (x, static_cast<float> (area.getY()),
                           x, static_cast<float> (area.getBottom()), 3.0f);
            g.setColour (juce::Colours::yellow.darker (0.2f));
            g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
            g.drawText (recommendedLabel,
                          juce::Rectangle<int> (
                              static_cast<int> (x) + 4, area.getY() + 14,
                              260, 12),
                          juce::Justification::topLeft);
        }

        if (analysis->manualAnchorSec.has_value())
        {
            // Thick lime-green bar for the hand-set anchor so it stands
            // out from the algorithmic markers — labelled with its
            // offset from the per-cell anchor (note 2 for legato, note 1
            // otherwise) so the value is readable without consulting
            // the hover box.
            const double offsetMs = (*analysis->manualAnchorSec - offsetAnchorSec()) * 1000.0;
            const float x = timeToX (*analysis->manualAnchorSec, viewStart, viewEnd, area);
            g.setColour (juce::Colours::lime);
            g.drawLine (x, static_cast<float> (area.getY()),
                           x, static_cast<float> (area.getBottom()), 3.0f);
            g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
            g.drawText (juce::String::formatted ("manual anchor %+0.2f ms", offsetMs),
                          juce::Rectangle<int> (
                              static_cast<int> (x) + 4, area.getY() + 28, 240, 12),
                          juce::Justification::topLeft);
        }

        // The legacy 90% RMS and pitch-arrival markers used to be drawn
        // unconditionally here.  Those signals are now exposed via the
        // pluggable detectors (RmsDerivative covers the amplitude side;
        // PitchArrival covers the pitch side) so the user opts in via
        // the Onsets-button subset menu instead — avoids cluttering
        // every newly opened cell with two coloured vlines.
    }

    void drawLoop (juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (! loopStart.has_value() || ! loopEnd.has_value() || *loopEnd <= *loopStart)
            return;
        const float xa = timeToX (*loopStart, viewStart, viewEnd, area);
        const float xb = timeToX (*loopEnd,   viewStart, viewEnd, area);
        g.setColour (juce::Colours::yellow.withAlpha (0.18f));
        g.fillRect (juce::Rectangle<float> (xa, static_cast<float> (area.getY()),
                                              xb - xa,
                                              static_cast<float> (area.getHeight())));
        g.setColour (juce::Colours::yellow);
        g.drawLine (xa, static_cast<float> (area.getY()),
                       xa, static_cast<float> (area.getBottom()), 1.0f);
        g.drawLine (xb, static_cast<float> (area.getY()),
                       xb, static_cast<float> (area.getBottom()), 1.0f);
    }

    void drawPlayhead (juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (playheadSec < viewStart || playheadSec > viewEnd) return;
        const float x = timeToX (playheadSec, viewStart, viewEnd, area);
        g.setColour (juce::Colours::red);
        g.drawLine (x, static_cast<float> (area.getY()),
                       x, static_cast<float> (area.getBottom()), 1.2f);
    }

    /** Find the RMS-envelope value at or just before time @a t (linear).
     *  The envelope stores rms(buf, hop*idx, win) — i.e. one rms per window
     *  STARTING at idx*hop.  The plot draws each value at its window's
     *  CENTRE (start + win/2), and the AbsoluteThreshold detector reports
     *  the centre too, so the lookup translates cursor-centre back to the
     *  matching start-hop index.  Without the half-window shift the lookup
     *  would return the next hop's window, which can differ by >10 dB
     *  right at the leading edge of a percussive attack. */
    std::optional<float> lookupRms (double t) const
    {
        if (analysis == nullptr || analysis->rmsEnvelope.empty()
            || analysis->rmsHopSamples <= 0)
            return std::nullopt;
        const double centerSample = t * analysis->sampleRate;
        const int    winSamples   = static_cast<int> ((kRmsWindowMs / 1000.0)
                                                          * analysis->sampleRate);
        const auto idx = static_cast<int> ((centerSample - winSamples / 2.0)
                                              / analysis->rmsHopSamples);
        if (idx < 0 || idx >= static_cast<int> (analysis->rmsEnvelope.size()))
            return std::nullopt;
        return analysis->rmsEnvelope[static_cast<std::size_t> (idx)];
    }

    /** Find the YIN frame closest to time @a t. */
    const analysis::PitchFrame* lookupPitch (double t) const
    {
        if (analysis == nullptr || analysis->pitchFrames.empty())
            return nullptr;
        const auto& frames = analysis->pitchFrames;
        const analysis::PitchFrame* best = &frames.front();
        double bestDt = std::abs (best->timeSeconds - t);
        for (const auto& f : frames)
        {
            const auto d = std::abs (f.timeSeconds - t);
            if (d < bestDt) { best = &f; bestDt = d; }
        }
        return best;
    }

    /** Anchor for the "Δ from note" readout.  For legato cells the user
     *  measures latency relative to note 2 (the transitioning note); for
     *  every other articulation there's only one note so we anchor at
     *  it (note 1). */
    double offsetAnchorSec() const noexcept
    {
        if (analysis == nullptr) return 0.0;
        const double base = analysis->isLegato ? analysis->note2OnSec : analysis->note1OnSec;
        const double pdcSec = (analysis->sampleRate > 0)
            ? (analysis->pdcSamples / static_cast<double> (analysis->sampleRate))
            : 0.0;
        return base + pdcSec;
    }

    void drawHover (juce::Graphics& g, juce::Rectangle<int> area)
    {
        if (! hoverX.has_value() || analysis == nullptr) return;
        const double t = pixelToTime (*hoverX);
        if (t < viewStart || t > viewEnd) return;

        const float x = timeToX (t, viewStart, viewEnd, area);
        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.drawLine (x, static_cast<float> (area.getY()),
                       x, static_cast<float> (area.getBottom()), 1.0f);

        // Compose the readout.  Layout: time + anchor delta + RMS dBFS +
        // pitch (Hz + cents) + YIN confidence.  Missing values are
        // rendered as "—".
        const double anchor = offsetAnchorSec();
        const double deltaMs = (t - anchor) * 1000.0;
        const auto rms = lookupRms (t);
        const auto* pitchFrame = lookupPitch (t);

        juce::StringArray lines;
        lines.add (juce::String::formatted ("t = %.3f s", t));
        lines.add ((analysis->isLegato ? app::utf8 (u8"Δ note 2: ")
                                          : app::utf8 (u8"Δ note 1: "))
                      + juce::String::formatted ("%+0.2f ms", deltaMs));
        if (rms.has_value() && *rms > 0.0f)
            lines.add (juce::String::formatted ("RMS: %.2f dBFS",
                                                  20.0 * std::log10 (*rms)));
        else
            lines.add (app::utf8 (u8"RMS: —"));
        if (pitchFrame != nullptr && pitchFrame->frequencyHz > 0.0f
            && analysis->targetHz > 0.0)
        {
            const double cents = 1200.0 * std::log2 (pitchFrame->frequencyHz
                                                         / analysis->targetHz);
            lines.add (juce::String::formatted ("pitch: %.2f Hz (%+0.0f",
                                                  pitchFrame->frequencyHz, cents)
                          + app::utf8 (u8" ¢)"));
            lines.add (juce::String::formatted (
                "conf: %.2f", pitchFrame->confidence));
        }
        else
        {
            lines.add (app::utf8 (u8"pitch: —"));
            lines.add (app::utf8 (u8"conf:  —"));
        }

        // Each short-onset detector's offset relative to the anchor (note 2
        // for legato, note 1 for everything else).  Lets the user compare
        // detector outputs without leaving the plot.
        if (showAnalysisOnsets && ! analysis->onsetByDetectorSec.empty())
        {
            using K = measure::OnsetDetectorKind;
            auto idxOf = [] (const std::string& n) -> std::optional<std::size_t>
            {
                if (n == "absolute_threshold")     return static_cast<std::size_t> (K::AbsoluteThreshold);
                if (n == "peak_relative")          return static_cast<std::size_t> (K::PeakRelative);
                if (n == "rms_derivative")         return static_cast<std::size_t> (K::RmsDerivative);
                if (n == "spectral_flux")          return static_cast<std::size_t> (K::SpectralFlux);
                if (n == "hfc")                    return static_cast<std::size_t> (K::HighFrequencyContent);
                if (n == "hp_rms_derivative")      return static_cast<std::size_t> (K::HighPassRmsDerivative);
                if (n == "perceptual_attack_time") return static_cast<std::size_t> (K::PerceptualAttackTime);
                return std::nullopt;
            };
            bool addedHeader = false;
            for (const auto& [name, sec] : analysis->onsetByDetectorSec)
            {
                if (const auto idx = idxOf (name); idx.has_value() && ! detectorVisible[*idx])
                    continue;
                if (! addedHeader) { lines.add ("onsets:"); addedHeader = true; }
                const double offsetMs = (sec - anchor) * 1000.0;
                lines.add (juce::String ("  ")
                              + formatDetectorLabel (name, analysis->detectorConfig)
                              + juce::String::formatted (": %+0.2f ms", offsetMs));
            }
            auto legatoIdxOf = [] (const std::string& n) -> std::optional<std::size_t>
            {
                using LK = measure::LegatoOnsetDetectorKind;
                if (n == "pitch_arrival")           return static_cast<std::size_t> (LK::PitchArrival);
                if (n == "pitch_departure")         return static_cast<std::size_t> (LK::PitchDeparture);
                if (n == "pitch_midpoint_crossing") return static_cast<std::size_t> (LK::PitchMidpointCrossing);
                if (n == "pitch_slope_peak")        return static_cast<std::size_t> (LK::PitchSlopePeak);
                if (n == "targeted_spectral_flux")  return static_cast<std::size_t> (LK::TargetedSpectralFlux);
                if (n == "harmonic_energy_balance") return static_cast<std::size_t> (LK::HarmonicEnergyBalance);
                return std::nullopt;
            };
            bool addedLegatoHeader = false;
            for (const auto& [name, sec] : analysis->legatoOnsetByDetectorSec)
            {
                if (const auto idx = legatoIdxOf (name);
                    idx.has_value() && ! legatoDetectorVisible[*idx])
                    continue;
                if (! addedLegatoHeader)
                {
                    lines.add ("legato onsets:");
                    addedLegatoHeader = true;
                }
                const double offsetMs = (sec - anchor) * 1000.0;
                lines.add (juce::String ("  ")
                              + formatLegatoDetectorLabel (name, analysis->legatoDetectorConfig)
                              + juce::String::formatted (": %+0.2f ms", offsetMs));
            }
            auto sustainIdxOf = [] (const std::string& n) -> std::optional<std::size_t>
            {
                using SK = measure::SustainOnsetDetectorKind;
                if (n == "percent_of_sustain")     return static_cast<std::size_t> (SK::PercentOfSustain);
                if (n == "rms_derivative_peak")    return static_cast<std::size_t> (SK::RmsDerivativePeak);
                if (n == "pitch_arrival")          return static_cast<std::size_t> (SK::PitchArrival);
                if (n == "spectral_flux_peak")     return static_cast<std::size_t> (SK::SpectralFluxPeak);
                if (n == "perceptual_attack_time") return static_cast<std::size_t> (SK::PerceptualAttackTime);
                return std::nullopt;
            };
            bool addedSustainHeader = false;
            for (const auto& [name, sec] : analysis->sustainOnsetByDetectorSec)
            {
                if (const auto idx = sustainIdxOf (name);
                    idx.has_value() && ! sustainDetectorVisible[*idx])
                    continue;
                if (! addedSustainHeader)
                {
                    lines.add ("sustain onsets:");
                    addedSustainHeader = true;
                }
                const double offsetMs = (sec - anchor) * 1000.0;
                lines.add (juce::String ("  ")
                              + formatSustainDetectorLabel (name, analysis->sustainDetectorConfig)
                              + juce::String::formatted (": %+0.2f ms", offsetMs));
            }
        }

        // Box on the side opposite the cursor so it doesn't overlap the
        // line.  Keep it inside the plot.
        const int padding = 8;
        const int boxW    = 220;
        const int lineH   = 14;
        const int boxH    = padding * 2 + lineH * lines.size();
        int boxX = static_cast<int> (x) + 12;
        if (boxX + boxW > area.getRight() - 4)
            boxX = static_cast<int> (x) - boxW - 12;
        boxX = juce::jlimit (area.getX() + 4, area.getRight() - boxW - 4, boxX);
        const int boxY = juce::jlimit (area.getY() + 4,
                                          area.getBottom() - boxH - 4,
                                          area.getY() + 4);

        g.setColour (theme::surface().withAlpha (0.92f));
        g.fillRoundedRectangle (static_cast<float> (boxX),
                                    static_cast<float> (boxY),
                                    static_cast<float> (boxW),
                                    static_cast<float> (boxH), 4.0f);
        g.setColour (theme::border());
        g.drawRoundedRectangle (static_cast<float> (boxX),
                                    static_cast<float> (boxY),
                                    static_cast<float> (boxW),
                                    static_cast<float> (boxH), 4.0f, 1.0f);

        g.setColour (theme::text());
        g.setFont (juce::FontOptions (12.0f));
        for (int i = 0; i < lines.size(); ++i)
            g.drawText (lines[i],
                          boxX + padding,
                          boxY + padding + i * lineH,
                          boxW - padding * 2, lineH,
                          juce::Justification::centredLeft);
    }
};

// ── Inspector view ─────────────────────────────────────────────────────────

class CellInspectorView final : public juce::Component, private juce::Timer
{
public:
    CellInspectorView (std::vector<CellInspectorEntry> entries,
                       hosting::PreviewAudioPlayer*    player)
        : cells (std::move (entries)), previewPlayer (player)
    {
        formats.registerBasicFormats();

        addAndMakeVisible (plot);

        addAndMakeVisible (prevButton);
        addAndMakeVisible (nextButton);
        addAndMakeVisible (playButton);
        addAndMakeVisible (clickButton);
        addAndMakeVisible (zoomInButton);
        addAndMakeVisible (zoomOutButton);
        addAndMakeVisible (resetZoomButton);
        addAndMakeVisible (onsetsButton);
        // Keep keyboard focus on the inspector view so Space / A / PageUp /
        // PageDown work reliably even right after clicking a toolbar button.
        for (auto* b : std::initializer_list<juce::Button*> {
                 &prevButton, &nextButton, &playButton, &clickButton,
                 &zoomInButton, &zoomOutButton, &resetZoomButton, &onsetsButton })
        {
            b->setWantsKeyboardFocus (false);
        }
        addAndMakeVisible (setAnchorButton);
        addAndMakeVisible (clearAnchorButton);

        setAnchorButton.setTooltip (
            app::utf8 (u8"Workflow: 1) move the mouse over the plot to the moment "
                          "you hear the note start (a hairline marks the position and "
                          "stays drawn even after you leave the plot), 2) press the "
                          "'A' key or click this button — the anchor is saved at that "
                          "hairline position. Persisted per cell, shown as a thick "
                          "green line.  The Analyze tab averages every cell's manual "
                          "anchor so you can use your ears as the source of truth."));
        clearAnchorButton.setTooltip (
            app::utf8 (u8"Remove the manual anchor for this cell."));

        setAnchorButton.onClick   = [this] { setAnchorAtCursor(); };
        clearAnchorButton.onClick = [this] { clearAnchor(); };

        // Trace-visibility row.
        traceRowLabel.setColour (juce::Label::textColourId, theme::textDim());
        traceRowLabel.setFont (juce::FontOptions (12.0f));
        addAndMakeVisible (traceRowLabel);

        auto wireToggle = [this] (juce::ToggleButton& t, CellPlot::TraceKind kind,
                                     bool defaultOn, const juce::String& tip)
        {
            t.setColour (juce::ToggleButton::textColourId, theme::textDim());
            t.setToggleState (defaultOn, juce::dontSendNotification);
            t.setWantsKeyboardFocus (false);
            t.setTooltip (tip);
            plot.setTraceVisible (kind, defaultOn);
            t.onClick = [this, &t, kind]
            {
                userSelectedTraces = true;
                plot.setTraceVisible (kind, t.getToggleState());
            };
            addAndMakeVisible (t);
        };
        wireToggle (traceRmsToggle,      CellPlot::TraceKind::Rms, true,
            app::utf8 (u8"RMS — short-term loudness of the audio.  Think of it as a smoothed "
                          "volume meter: the trace rises as the note gets louder.  Use it to "
                          "see when sound first becomes audible, and to read off where the "
                          "loudness reaches its plateau.  Lags by half a window relative to "
                          "the waveform; the inspector uses a 3 ms window so the lag is tiny. "
                          " A faint dashed horizontal line marks the RMS-Derivative detector's "
                          "adaptive noise floor (−20 dB below the cell's peak by default, "
                          "tunable on the Analyze tab) — the detector can't fire until the "
                          "RMS climbs above this line."));
        wireToggle (traceRmsDeltaToggle, CellPlot::TraceKind::RmsDerivative, false,
            app::utf8 (u8"RMS d/dt — how fast the loudness is rising.  Half-wave rectified "
                          "(negative slopes are clipped to the baseline) and smoothed with "
                          "a short moving average, so the baseline 0 means \"flat or "
                          "falling\".  Spikes upward at attack transients — the louder + "
                          "faster the attack, the higher the bump.  The RMS-Derivative "
                          "detector finds the peak of this trace and fires at the first "
                          "hop reaching a configurable fraction of that peak (default "
                          "30 %), so its threshold scales with the attack's prominence "
                          "rather than with where the noise floor happens to sit."));
        wireToggle (traceHpRmsToggle,    CellPlot::TraceKind::HpRms, false,
            app::utf8 (u8"HP-RMS — same as RMS but computed on a high-pass-filtered copy "
                          "of the audio (default cutoff 200 Hz, set on the Articulations "
                          "form).  Low-pitched notes (kick, bass pizz, low piano) have such "
                          "long fundamental periods that broadband RMS lags the attack by "
                          "tens of ms — high-passing strips that low energy so the trace "
                          "locks onto the attack noise.  Use for short articulations whose "
                          "fundamental sits below ~200 Hz."));
        wireToggle (traceFluxToggle,     CellPlot::TraceKind::SpectralFlux, false,
            app::utf8 (u8"Spectral flux — how much the harmonic content of the signal "
                          "changes from one short window to the next.  Spikes when new "
                          "frequencies appear, regardless of how loud they are.  Great for "
                          "tonal sounds (pitched winds, soft bowed strings) where the "
                          "amplitude barely changes at note start but the spectrum does. "
                          "Bello et al.'s \"gold standard\" onset feature."));
        wireToggle (traceHfcToggle,      CellPlot::TraceKind::Hfc, false,
            app::utf8 (u8"HFC — high-frequency content per window.  The signal's "
                          "magnitude spectrum weighted by frequency, so a burst of "
                          "treble counts much more than a burst of bass.  Spikes at "
                          "transient-heavy onsets (drums, claves, marcato hits) ahead of "
                          "the body settling in.  Less useful for slow / sustained attacks."));
        wireToggle (traceConfToggle,     CellPlot::TraceKind::YinConfidence, true,
            app::utf8 (u8"YIN confidence — how sure the pitch detector is about its "
                          "answer at each moment, on a 0..1 scale.  Goes from low / noisy "
                          "during silence and attack-noise to ~1.0 once the note's pitch "
                          "has settled.  Use it together with the pitch lane to spot where "
                          "the destination note's frequency has locked in (which is the "
                          "moment a listener hears the note as pitched)."));
        wireToggle (tracePitchSlopeToggle, CellPlot::TraceKind::PitchSlope, false,
            app::utf8 (u8"Pitch slope — rate of pitch change in cents per millisecond, "
                          "computed from the YIN frames.  Spikes during the legato slide "
                          "between note 1 and note 2.  Drives the Pitch-Slope-Peak legato "
                          "detector: the peak of this curve marks the steepest moment of "
                          "the transition.  Only populated for Legato cells; toggling it "
                          "on Short / Sustain cells shows nothing."));
        wireToggle (tracePatToggle, CellPlot::TraceKind::PatWeight, false,
            app::utf8 (u8"PAT weight — squared rising slope of compressed loudness "
                          "(max(0, Δlog(1 + 100·RMS))²) over the gated attack region.  "
                          "The Perceptual Attack Time (PAT) marker is the centre of mass "
                          "of this curve: use it to see whether early bow/breath noise or "
                          "a late swell bump is pulling the PAT marker."));
        wireToggle (traceTargetedFluxToggle, CellPlot::TraceKind::TargetedFlux, false,
            app::utf8 (u8"Targeted spectral flux — SuperFlux accumulated only in the "
                          "non-shared harmonic bands of note 2 (with pre-transition "
                          "template subtraction on octaves).  Drives the Targeted "
                          "Spectral Flux legato detector.  Only populated for Legato cells."));
        wireToggle (traceHarmonicBalanceToggle, CellPlot::TraceKind::HarmonicBalance, false,
            app::utf8 (u8"Harmonic energy balance — R(t) = E2 / (E1 + E2) on a 0..1 scale "
                          "across Note 1 vs Note 2's non-shared harmonic bands, with a "
                          "dashed horizontal threshold line (default 0.5).  Drives the "
                          "Harmonic Energy Balance legato detector.  Only populated for Legato cells."));

        prevButton     .onClick = [this] { navigate (-1); };
        nextButton     .onClick = [this] { navigate (+1); };
        prevButton.setTooltip (app::utf8 (u8"Previous cell (shortcut: Page Up)"));
        nextButton.setTooltip (app::utf8 (u8"Next cell (shortcut: Page Down)"));
        playButton.setClickingTogglesState (true);
        playButton.setColour (juce::TextButton::buttonOnColourId,
                              juce::Colour::fromRGB (0x32, 0x6e, 0xc8));
        playButton.setColour (juce::TextButton::textColourOnId,
                              juce::Colours::white);
        playButton.onClick = [this]
        {
            if (playButton.getToggleState())
                startPlayback();
            else
                stopPlayback();
        };
        playButton.setTooltip (app::utf8 (u8"Play / stop preview (shortcut: Space)."));

        clickButton.onClick = [this] { showMonitorMenu(); };
        clickButton.setTooltip (app::utf8 (u8"Choose monitor mode (overlay vs. split L/R) and "
                                              "click position (active analysis detector by default; "
                                              "manual anchor, note markers, or any other detector "
                                              "also available)."));

        zoomInButton   .onClick = [this]
        {
            const auto centre = (plot.getViewStart() + plot.getViewEnd()) / 2.0;
            plot.zoomBy (1.5, centre);
        };
        zoomOutButton  .onClick = [this]
        {
            const auto centre = (plot.getViewStart() + plot.getViewEnd()) / 2.0;
            plot.zoomBy (1.0 / 1.5, centre);
        };
        resetZoomButton.onClick = [this] { plot.resetZoom(); };

        onsetsButton.onClick = [this] { showOnsetsMenu(); };
        onsetsButton.onPopup = [this] { showOnsetsMenu(); };
        plot.setAnalysisOnsetsVisible (true);
        for (std::size_t i = 0; i < detectorVisible().size(); ++i)
            plot.setDetectorVisible (i, detectorVisible()[i]);
        for (std::size_t i = 0; i < legatoDetectorVisible().size(); ++i)
            plot.setLegatoDetectorVisible (i, legatoDetectorVisible()[i]);
        for (std::size_t i = 0; i < sustainDetectorVisible().size(); ++i)
            plot.setSustainDetectorVisible (i, sustainDetectorVisible()[i]);
        onsetsButton.setTooltip (app::utf8 (u8"Choose which onset detectors are displayed on the plot."));

        statusLabel.setColour (juce::Label::textColourId, theme::textDim());
        statusLabel.setFont (juce::FontOptions (12.0f));
        addAndMakeVisible (statusLabel);

        if (! cells.empty())
            loadCurrent();
        else
            statusLabel.setText ("No cells in this bucket.",
                                  juce::dontSendNotification);

        setWantsKeyboardFocus (true);
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::spaceKey)
        {
            togglePlayback();
            return true;
        }
        if (k.getTextCharacter() == 'a' || k.getTextCharacter() == 'A')
        {
            setAnchorAtCursor();
            return true;
        }
        if (k == juce::KeyPress::pageUpKey)
        {
            navigate (-1);
            return true;
        }
        if (k == juce::KeyPress::pageDownKey)
        {
            navigate (+1);
            return true;
        }
        return false;
    }

    ~CellInspectorView() override
    {
        stopTimer();
        if (previewPlayer != nullptr)
            previewPlayer->stop (this);
    }

    void resized() override
    {
        auto bounds = getLocalBounds().reduced (8);

        auto top = bounds.removeFromTop (32);
        prevButton.setBounds (top.removeFromLeft (60));   top.removeFromLeft (4);
        nextButton.setBounds (top.removeFromLeft (60));   top.removeFromLeft (12);
        playButton.setBounds (top.removeFromLeft (80));   top.removeFromLeft (4);
        clickButton.setBounds (top.removeFromLeft (60));  top.removeFromLeft (12);
        onsetsButton.setBounds (top.removeFromLeft (70)); top.removeFromLeft (12);
        zoomInButton    .setBounds (top.removeFromLeft (40));  top.removeFromLeft (4);
        zoomOutButton   .setBounds (top.removeFromLeft (40));  top.removeFromLeft (4);
        resetZoomButton .setBounds (top.removeFromLeft (60));  top.removeFromLeft (12);
        setAnchorButton .setBounds (top.removeFromLeft (90));  top.removeFromLeft (4);
        clearAnchorButton.setBounds (top.removeFromLeft (90)); top.removeFromLeft (12);
        statusLabel    .setBounds (top);
        bounds.removeFromTop (4);

        auto traceRow = bounds.removeFromTop (28);
        traceRowLabel      .setBounds (traceRow.removeFromLeft (56));
        traceRmsToggle     .setBounds (traceRow.removeFromLeft (62));
        traceRmsDeltaToggle.setBounds (traceRow.removeFromLeft (86));
        traceHpRmsToggle   .setBounds (traceRow.removeFromLeft (76));
        traceFluxToggle    .setBounds (traceRow.removeFromLeft (62));
        traceHfcToggle     .setBounds (traceRow.removeFromLeft (62));
        traceConfToggle    .setBounds (traceRow.removeFromLeft (126));
        tracePitchSlopeToggle.setBounds (traceRow.removeFromLeft (102));
        tracePatToggle            .setBounds (traceRow.removeFromLeft (58));
        traceTargetedFluxToggle   .setBounds (traceRow.removeFromLeft (98));
        traceHarmonicBalanceToggle.setBounds (traceRow.removeFromLeft (92));
        bounds.removeFromTop (8);

        plot.setBounds (bounds);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg());
    }

private:
    std::vector<CellInspectorEntry> cells;
    int                              currentIndex { 0 };
    CellAnalysis                     analysis;

    CellPlot         plot;
    juce::TextButton prevButton    { app::utf8 (u8"← Prev") };
    juce::TextButton nextButton    { app::utf8 (u8"Next →") };
    /** TextButton variant that fires `onPopup` on right-click / ctrl-click
     *  so the Play button can carry a Monitor-mode context menu. */
    struct PopupTextButton : juce::TextButton
    {
        using juce::TextButton::TextButton;
        std::function<void()> onPopup;
        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() && onPopup) { onPopup(); return; }
            juce::TextButton::mouseDown (e);
        }
    };

    enum class MonitorMode
    {
        Overlay,                  ///< click + instrument on both channels
        ClickLeftInstrumentRight, ///< click on L, instrument summed to mono on R
        ClickRightInstrumentLeft, ///< instrument summed to mono on L, click on R
    };
    MonitorMode monitorMode { MonitorMode::Overlay };

    /** Where in the cell the metronome click is placed during playback.
     *  Defaults to the active analysis detector for the cell (and follows
     *  detector changes from the Analyze tab until the user explicitly picks
     *  a different click source in the Play menu). */
    enum class ClickSource
    {
        ManualAnchor,
        Note1,
        Note2,
        AbsoluteThreshold,
        PeakRelative,
        RmsDerivative,
        SpectralFlux,
        Hfc,
        HpRmsDerivative,
        PerceptualAttackTime,
        LegatoPitchArrival,
        LegatoPitchDeparture,
        LegatoPitchMidpointCrossing,
        LegatoPitchSlopePeak,
        LegatoTargetedSpectralFlux,
        LegatoHarmonicEnergyBalance,
        SustainPercentOfSustain,
        SustainRmsDerivativePeak,
        SustainPitchArrival,
        SustainSpectralFluxPeak,
        SustainPerceptualAttackTime,
    };
    ClickSource clickSource { ClickSource::ManualAnchor };
    bool        userSelectedClickSource { false };

    /** Whether to draw the per-detector analysis onset lines + the yellow
     *  recommendation line.  Enabled by default so the active analysis
     *  detector's onset line is visible immediately on open. */
    bool showAnalysisOnsets { true };
    /** Per-detector visibility mask, indexed by `OnsetDetectorKind`.  Only
     *  consulted when `showAnalysisOnsets` is true.  Right-click the
     *  Onsets button to pick a subset.  Static so the user's last subset
     *  survives closing and reopening the inspector — they shouldn't have
     *  to re-pick the same detectors every time they look at a new row. */
    static std::array<bool, 7>& detectorVisible()
    {
        // Empty by default — the user opts into showing detector vlines
        // via the Onsets-button right-click subset menu.  Avoids
        // overwhelming a freshly-opened cell with overlapping coloured
        // lines.
        static std::array<bool, 7> v { false, false, false, false, false, false, false };
        return v;
    }
    /** Same idea, separate state for the legato-detector family.  Indexed
     *  by `LegatoOnsetDetectorKind` (6 entries). */
    static std::array<bool, 6>& legatoDetectorVisible()
    {
        // Same default-empty rationale as the short-detector mask.
        static std::array<bool, 6> v { false, false, false, false, false, false };
        return v;
    }
    /** Same idea, separate state for the sustain-detector family.  Indexed
     *  by `SustainOnsetDetectorKind` (5 entries). */
    static std::array<bool, 5>& sustainDetectorVisible()
    {
        static std::array<bool, 5> v { false, false, false, false, false };
        return v;
    }

    juce::TextButton playButton    { "Play" };
    juce::TextButton clickButton   { "Click" };
    juce::TextButton zoomInButton  { app::utf8 (u8"Zoom +") };
    juce::TextButton zoomOutButton { app::utf8 (u8"Zoom −") };
    juce::TextButton resetZoomButton { "Fit" };
    PopupTextButton    onsetsButton   { "Onsets" };
    juce::TextButton setAnchorButton   { "Set anchor"   };
    juce::TextButton clearAnchorButton { "Clear anchor" };
    juce::Label      statusLabel;

    // Per-trace toggles for the analysis lane.  Order must match
    // CellPlot::TraceKind.
    juce::Label        traceRowLabel    { {}, "Lane 3:" };
    juce::ToggleButton traceRmsToggle      { "RMS" };
    juce::ToggleButton traceRmsDeltaToggle { "RMS d/dt" };
    juce::ToggleButton traceHpRmsToggle    { "HP-RMS" };
    juce::ToggleButton traceFluxToggle     { "Flux" };
    juce::ToggleButton traceHfcToggle        { "HFC" };
    juce::ToggleButton traceConfToggle       { "YIN Confidence" };
    juce::ToggleButton tracePitchSlopeToggle { "Pitch slope" };
    juce::ToggleButton tracePatToggle             { "PAT" };
    juce::ToggleButton traceTargetedFluxToggle    { "Target flux" };
    juce::ToggleButton traceHarmonicBalanceToggle { "Harm. bal." };
    bool               userSelectedTraces         { false };

    // Owning tooltip window so JUCE will surface the setTooltip() text
    // when the user hovers any control nested inside this view.
    juce::TooltipWindow tooltipWindow { this, /*delayMs*/ 400 };

    juce::AudioFormatManager       formats;
    hosting::PreviewAudioPlayer*   previewPlayer { nullptr };
    /** Audio actually fed to the preview player: a copy of the cell's WAV with a
     *  short metronome-style click pre-mixed in at the manual anchor (when
     *  one is set).  Lets the user loop a region and hear whether the click
     *  lines up with the perceived note onset.  Rebuilt on every cell load
     *  and on every Set / Clear-anchor action. */
    juce::AudioBuffer<float>       playbackBuffer;
    juce::AudioBuffer<float>       pristinePlaybackBuffer;

    void rebuildPlaybackBuffer()
    {
        const int origCh = analysis.audio.getNumChannels();
        const int numS   = analysis.audio.getNumSamples();
        const int sr     = analysis.sampleRate;

        // Split modes always produce a 2-channel buffer; overlay preserves
        // the original channel layout.
        const bool split = (monitorMode != MonitorMode::Overlay);
        const int numCh  = split ? 2 : std::max (1, origCh);
        playbackBuffer.setSize (numCh, numS, /*keepExistingContent*/ false,
                                  /*clearExtraSpace*/ true,
                                  /*avoidReallocating*/ true);
        playbackBuffer.clear();
        if (numS == 0)
        {
            pristinePlaybackBuffer = playbackBuffer;
            return;
        }

        if (! split)
        {
            for (int ch = 0; ch < numCh; ++ch)
                playbackBuffer.copyFrom (ch, 0, analysis.audio, ch, 0, numS);
        }
        else
        {
            // Sum the first two channels of the original to mono (matches the
            // audition tab's behaviour for split monitoring; multi-out plugin
            // bundles past channel 1 are typically silent aux sends anyway).
            const int instCh = (monitorMode == MonitorMode::ClickLeftInstrumentRight) ? 1 : 0;
            const int chToSum = std::min (2, origCh);
            const float gain  = (chToSum > 0) ? (1.0f / static_cast<float> (chToSum)) : 1.0f;
            for (int ch = 0; ch < chToSum; ++ch)
                playbackBuffer.addFrom (instCh, 0, analysis.audio, ch, 0, numS, gain);
        }

        if (const auto clickSec = clickSourceSec(); clickSec.has_value())
        {
            // Hann-windowed sine burst — same recipe MetronomeCheck uses so the
            // sound is familiar.  Short (~6 ms) and bright (1.8 kHz) so it cuts
            // through whatever the instrument is doing at the anchor.
            const int len    = std::max (1, static_cast<int> (0.006 * sr));
            const double f   = 1800.0;
            const float amp  = 0.45f;
            const auto start = static_cast<int> (std::round (*clickSec * sr));

            // Channel mask for the click: overlay → every channel; split →
            // whichever channel was reserved for the click.
            const auto clickOnChannel = [&] (int ch) -> bool
            {
                if (! split) return true;
                const int instCh  = (monitorMode == MonitorMode::ClickLeftInstrumentRight) ? 1 : 0;
                return ch == (1 - instCh);
            };

            for (int i = 0; i < len; ++i)
            {
                const int dst = start + i;
                if (dst < 0 || dst >= numS) continue;
                const double t   = static_cast<double> (i) / sr;
                const double win = 0.5 * (1.0 - std::cos (2.0 * juce::MathConstants<double>::pi
                                                              * i / std::max (1, len - 1)));
                const float v    = static_cast<float> (amp * win
                                                          * std::sin (2.0
                                                                        * juce::MathConstants<double>::pi
                                                                        * f * t));
                for (int ch = 0; ch < numCh; ++ch)
                    if (clickOnChannel (ch))
                        playbackBuffer.addSample (ch, dst, v);
            }
        }

        pristinePlaybackBuffer = playbackBuffer;
    }

    void applyLoopFades (const std::pair<double, double>& region)
    {
        const int sr          = analysis.sampleRate;
        const int fadeSamples = juce::roundToInt (0.010 * static_cast<double> (sr));
        if (fadeSamples < 2) return;

        const int loopStartSample = juce::roundToInt (region.first  * static_cast<double> (sr));
        const int loopEndSample   = juce::roundToInt (region.second * static_cast<double> (sr));
        const int numSamples      = playbackBuffer.getNumSamples();
        const int numChannels     = playbackBuffer.getNumChannels();

        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto* data = playbackBuffer.getWritePointer (ch);

            // Linear fade-in over the first fadeSamples starting at loopStart.
            for (int i = 0; i < fadeSamples; ++i)
            {
                const int idx = loopStartSample + i;
                if (idx < 0) continue;
                if (idx >= numSamples) break;
                data[idx] *= static_cast<float> (i) / static_cast<float> (fadeSamples);
            }

            // Linear fade-out over the last fadeSamples ending at loopEnd.
            for (int i = 0; i < fadeSamples; ++i)
            {
                const int idx = loopEndSample - fadeSamples + i;
                if (idx < 0 || idx >= numSamples) continue;
                data[idx] *= static_cast<float> (fadeSamples - 1 - i)
                                 / static_cast<float> (fadeSamples - 1);
            }

            // The 30 Hz timer can fire up to ~33 ms after the loop point is
            // crossed, and one more audio block (~20 ms) may play before the
            // position change takes effect — so the transport can overshoot
            // loopEnd by ~50 ms before jumping.  A fixed silence window is
            // too easy to exceed under load, so zero everything from loopEnd
            // to the end of the buffer.  This guarantees silence at the jump
            // regardless of timer jitter, and the content after loopEnd is
            // irrelevant during looped playback anyway.
            const int zeroStart = std::max (0, loopEndSample);
            for (int idx = zeroStart; idx < numSamples; ++idx)
                data[idx] = 0.0f;
        }
    }

    /** Look up the chosen click position inside the WAV.  Returns nullopt
     *  when the source is unavailable (e.g. ManualAnchor with no anchor
     *  set, or a detector that didn't fire on this cell). */
    std::optional<double> clickSourceSec() const
    {
        switch (clickSource)
        {
            case ClickSource::ManualAnchor: return analysis.manualAnchorSec;
            case ClickSource::Note1:        return analysis.note1OnSec;
            case ClickSource::Note2:        return analysis.note2OnSec;
            case ClickSource::AbsoluteThreshold:
            case ClickSource::PeakRelative:
            case ClickSource::RmsDerivative:
            case ClickSource::SpectralFlux:
            case ClickSource::Hfc:
            case ClickSource::HpRmsDerivative:
            case ClickSource::PerceptualAttackTime:
            {
                const auto kind = clickSourceToDetectorKind (clickSource);
                if (! kind.has_value()) return std::nullopt;
                const auto key = std::string (measure::toString (*kind));
                if (auto it = analysis.onsetByDetectorSec.find (key);
                    it != analysis.onsetByDetectorSec.end())
                    return it->second;
                return std::nullopt;
            }
            case ClickSource::LegatoPitchArrival:
            case ClickSource::LegatoPitchDeparture:
            case ClickSource::LegatoPitchMidpointCrossing:
            case ClickSource::LegatoPitchSlopePeak:
            case ClickSource::LegatoTargetedSpectralFlux:
            case ClickSource::LegatoHarmonicEnergyBalance:
            {
                const auto kind = clickSourceToLegatoDetectorKind (clickSource);
                if (! kind.has_value()) return std::nullopt;
                const auto key = std::string (measure::toString (*kind));
                if (auto it = analysis.legatoOnsetByDetectorSec.find (key);
                    it != analysis.legatoOnsetByDetectorSec.end())
                    return it->second;
                return std::nullopt;
            }
            case ClickSource::SustainPercentOfSustain:
            case ClickSource::SustainRmsDerivativePeak:
            case ClickSource::SustainPitchArrival:
            case ClickSource::SustainSpectralFluxPeak:
            case ClickSource::SustainPerceptualAttackTime:
            {
                const auto kind = clickSourceToSustainDetectorKind (clickSource);
                if (! kind.has_value()) return std::nullopt;
                const auto key = std::string (measure::toString (*kind));
                if (auto it = analysis.sustainOnsetByDetectorSec.find (key);
                    it != analysis.sustainOnsetByDetectorSec.end())
                    return it->second;
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    static std::optional<measure::OnsetDetectorKind>
    clickSourceToDetectorKind (ClickSource s) noexcept
    {
        using K = measure::OnsetDetectorKind;
        switch (s)
        {
            case ClickSource::AbsoluteThreshold:    return K::AbsoluteThreshold;
            case ClickSource::PeakRelative:         return K::PeakRelative;
            case ClickSource::RmsDerivative:        return K::RmsDerivative;
            case ClickSource::SpectralFlux:         return K::SpectralFlux;
            case ClickSource::Hfc:                  return K::HighFrequencyContent;
            case ClickSource::HpRmsDerivative:      return K::HighPassRmsDerivative;
            case ClickSource::PerceptualAttackTime: return K::PerceptualAttackTime;
            // Non-short-detector sources — nothing to map.  Listed
            // explicitly so -Wswitch-enum keeps us honest when a new
            // ClickSource lands.
            case ClickSource::ManualAnchor:
            case ClickSource::Note1:
            case ClickSource::Note2:
            case ClickSource::LegatoPitchArrival:
            case ClickSource::LegatoPitchDeparture:
            case ClickSource::LegatoPitchMidpointCrossing:
            case ClickSource::LegatoPitchSlopePeak:
            case ClickSource::LegatoTargetedSpectralFlux:
            case ClickSource::LegatoHarmonicEnergyBalance:
            case ClickSource::SustainPercentOfSustain:
            case ClickSource::SustainRmsDerivativePeak:
            case ClickSource::SustainPitchArrival:
            case ClickSource::SustainSpectralFluxPeak:
            case ClickSource::SustainPerceptualAttackTime:
                return std::nullopt;
        }
        return std::nullopt;
    }

    static std::optional<measure::LegatoOnsetDetectorKind>
    clickSourceToLegatoDetectorKind (ClickSource s) noexcept
    {
        using LK = measure::LegatoOnsetDetectorKind;
        switch (s)
        {
            case ClickSource::LegatoPitchArrival:           return LK::PitchArrival;
            case ClickSource::LegatoPitchDeparture:         return LK::PitchDeparture;
            case ClickSource::LegatoPitchMidpointCrossing:  return LK::PitchMidpointCrossing;
            case ClickSource::LegatoPitchSlopePeak:         return LK::PitchSlopePeak;
            case ClickSource::LegatoTargetedSpectralFlux:   return LK::TargetedSpectralFlux;
            case ClickSource::LegatoHarmonicEnergyBalance:  return LK::HarmonicEnergyBalance;
            case ClickSource::ManualAnchor:
            case ClickSource::Note1:
            case ClickSource::Note2:
            case ClickSource::AbsoluteThreshold:
            case ClickSource::PeakRelative:
            case ClickSource::RmsDerivative:
            case ClickSource::SpectralFlux:
            case ClickSource::Hfc:
            case ClickSource::HpRmsDerivative:
            case ClickSource::PerceptualAttackTime:
            case ClickSource::SustainPercentOfSustain:
            case ClickSource::SustainRmsDerivativePeak:
            case ClickSource::SustainPitchArrival:
            case ClickSource::SustainSpectralFluxPeak:
            case ClickSource::SustainPerceptualAttackTime:
                return std::nullopt;
        }
        return std::nullopt;
    }

    static std::optional<measure::SustainOnsetDetectorKind>
    clickSourceToSustainDetectorKind (ClickSource s) noexcept
    {
        using SK = measure::SustainOnsetDetectorKind;
        switch (s)
        {
            case ClickSource::SustainPercentOfSustain:     return SK::PercentOfSustain;
            case ClickSource::SustainRmsDerivativePeak:    return SK::RmsDerivativePeak;
            case ClickSource::SustainPitchArrival:         return SK::PitchArrival;
            case ClickSource::SustainSpectralFluxPeak:     return SK::SpectralFluxPeak;
            case ClickSource::SustainPerceptualAttackTime: return SK::PerceptualAttackTime;
            case ClickSource::ManualAnchor:
            case ClickSource::Note1:
            case ClickSource::Note2:
            case ClickSource::AbsoluteThreshold:
            case ClickSource::PeakRelative:
            case ClickSource::RmsDerivative:
            case ClickSource::SpectralFlux:
            case ClickSource::Hfc:
            case ClickSource::HpRmsDerivative:
            case ClickSource::PerceptualAttackTime:
            case ClickSource::LegatoPitchArrival:
            case ClickSource::LegatoPitchDeparture:
            case ClickSource::LegatoPitchMidpointCrossing:
            case ClickSource::LegatoPitchSlopePeak:
            case ClickSource::LegatoTargetedSpectralFlux:
            case ClickSource::LegatoHarmonicEnergyBalance:
                return std::nullopt;
        }
        return std::nullopt;
    }

    /** Pick the Lane-3 analysis trace that directly drives the active onset
     *  detector for @a a, falling back to RMS when unknown. */
    static CellPlot::TraceKind defaultTraceForAnalysis (const CellAnalysis& a) noexcept
    {
        using TK = CellPlot::TraceKind;
        if (a.isLegato && ! a.activeLegatoOnsetDetector.empty())
        {
            if (const auto k = measure::legatoOnsetDetectorKindFromString (a.activeLegatoOnsetDetector))
            {
                using LK = measure::LegatoOnsetDetectorKind;
                switch (*k)
                {
                    case LK::PitchArrival:
                    case LK::PitchDeparture:
                    case LK::PitchMidpointCrossing: return TK::YinConfidence;
                    case LK::PitchSlopePeak:        return TK::PitchSlope;
                    case LK::TargetedSpectralFlux:  return TK::TargetedFlux;
                    case LK::HarmonicEnergyBalance: return TK::HarmonicBalance;
                }
            }
        }
        if (a.isSustain && ! a.activeSustainOnsetDetector.empty())
        {
            if (const auto k = measure::sustainOnsetDetectorKindFromString (a.activeSustainOnsetDetector))
            {
                using SK = measure::SustainOnsetDetectorKind;
                switch (*k)
                {
                    case SK::PercentOfSustain:     return TK::Rms;
                    case SK::RmsDerivativePeak:    return TK::RmsDerivative;
                    case SK::PitchArrival:         return TK::YinConfidence;
                    case SK::SpectralFluxPeak:     return TK::SpectralFlux;
                    case SK::PerceptualAttackTime: return TK::PatWeight;
                }
            }
        }
        if (! a.isLegato && ! a.isSustain && ! a.activeOnsetDetector.empty())
        {
            if (const auto k = measure::onsetDetectorKindFromString (a.activeOnsetDetector))
            {
                using K = measure::OnsetDetectorKind;
                switch (*k)
                {
                    case K::AbsoluteThreshold:
                    case K::PeakRelative:          return TK::Rms;
                    case K::RmsDerivative:         return TK::RmsDerivative;
                    case K::SpectralFlux:          return TK::SpectralFlux;
                    case K::HighFrequencyContent:  return TK::Hfc;
                    case K::HighPassRmsDerivative: return TK::HpRms;
                    case K::PerceptualAttackTime:  return TK::PatWeight;
                }
            }
        }
        return TK::Rms;
    }

    void applyDefaultTracesForAnalysis (const CellAnalysis& a)
    {
        const auto active = defaultTraceForAnalysis (a);
        auto setTrace = [this, active] (juce::ToggleButton& btn, CellPlot::TraceKind kind)
        {
            const bool on = (kind == active);
            btn.setToggleState (on, juce::dontSendNotification);
            plot.setTraceVisible (kind, on);
        };
        setTrace (traceRmsToggle,             CellPlot::TraceKind::Rms);
        setTrace (traceRmsDeltaToggle,        CellPlot::TraceKind::RmsDerivative);
        setTrace (traceHpRmsToggle,           CellPlot::TraceKind::HpRms);
        setTrace (traceFluxToggle,            CellPlot::TraceKind::SpectralFlux);
        setTrace (traceHfcToggle,             CellPlot::TraceKind::Hfc);
        setTrace (traceConfToggle,            CellPlot::TraceKind::YinConfidence);
        setTrace (tracePitchSlopeToggle,      CellPlot::TraceKind::PitchSlope);
        setTrace (tracePatToggle,             CellPlot::TraceKind::PatWeight);
        setTrace (traceTargetedFluxToggle,    CellPlot::TraceKind::TargetedFlux);
        setTrace (traceHarmonicBalanceToggle, CellPlot::TraceKind::HarmonicBalance);
    }

    static ClickSource defaultClickSourceForAnalysis (const CellAnalysis& a) noexcept
    {
        if (a.isLegato && ! a.activeLegatoOnsetDetector.empty())
        {
            if (const auto k = measure::legatoOnsetDetectorKindFromString (a.activeLegatoOnsetDetector))
            {
                using LK = measure::LegatoOnsetDetectorKind;
                switch (*k)
                {
                    case LK::PitchArrival:          return ClickSource::LegatoPitchArrival;
                    case LK::PitchDeparture:        return ClickSource::LegatoPitchDeparture;
                    case LK::PitchMidpointCrossing: return ClickSource::LegatoPitchMidpointCrossing;
                    case LK::PitchSlopePeak:        return ClickSource::LegatoPitchSlopePeak;
                    case LK::TargetedSpectralFlux:  return ClickSource::LegatoTargetedSpectralFlux;
                    case LK::HarmonicEnergyBalance: return ClickSource::LegatoHarmonicEnergyBalance;
                }
            }
        }
        if (a.isSustain && ! a.activeSustainOnsetDetector.empty())
        {
            if (const auto k = measure::sustainOnsetDetectorKindFromString (a.activeSustainOnsetDetector))
            {
                using SK = measure::SustainOnsetDetectorKind;
                switch (*k)
                {
                    case SK::PercentOfSustain:     return ClickSource::SustainPercentOfSustain;
                    case SK::RmsDerivativePeak:    return ClickSource::SustainRmsDerivativePeak;
                    case SK::PitchArrival:         return ClickSource::SustainPitchArrival;
                    case SK::SpectralFluxPeak:     return ClickSource::SustainSpectralFluxPeak;
                    case SK::PerceptualAttackTime: return ClickSource::SustainPerceptualAttackTime;
                }
            }
        }
        if (! a.isLegato && ! a.isSustain && ! a.activeOnsetDetector.empty())
        {
            if (const auto k = measure::onsetDetectorKindFromString (a.activeOnsetDetector))
            {
                using K = measure::OnsetDetectorKind;
                switch (*k)
                {
                    case K::AbsoluteThreshold:     return ClickSource::AbsoluteThreshold;
                    case K::PeakRelative:          return ClickSource::PeakRelative;
                    case K::RmsDerivative:         return ClickSource::RmsDerivative;
                    case K::SpectralFlux:          return ClickSource::SpectralFlux;
                    case K::HighFrequencyContent:  return ClickSource::Hfc;
                    case K::HighPassRmsDerivative: return ClickSource::HpRmsDerivative;
                    case K::PerceptualAttackTime:  return ClickSource::PerceptualAttackTime;
                }
            }
        }
        return ClickSource::ManualAnchor;
    }

    void showMonitorMenu()
    {
        juce::PopupMenu m;
        const auto addMode = [&] (int id, const juce::String& label, MonitorMode mode)
        {
            m.addItem (id, label, /*isActive*/ true,
                          /*isTicked*/ monitorMode == mode);
        };
        m.addSectionHeader ("Monitor mode");
        addMode (1, "Overlay (click + instrument on both channels)", MonitorMode::Overlay);
        addMode (2, app::utf8 (u8"Click → Left, Instrument → Right"),
                                                       MonitorMode::ClickLeftInstrumentRight);
        addMode (3, app::utf8 (u8"Instrument → Left, Click → Right"),
                                                       MonitorMode::ClickRightInstrumentLeft);

        m.addSeparator();
        m.addSectionHeader (app::utf8 (u8"Click position — notes & anchor:"));
        const auto addSrc = [&] (int id, const juce::String& label,
                                    ClickSource s, bool available)
        {
            m.addItem (id, label, /*isActive*/ available,
                          /*isTicked*/ clickSource == s);
        };
        addSrc (10, "Manual anchor",  ClickSource::ManualAnchor,
                                          analysis.manualAnchorSec.has_value());
        addSrc (11, analysis.isLegato ? "Note 1 (held note)" : "Note 1 (note on)",
                                            ClickSource::Note1, true);
        addSrc (12, analysis.isLegato ? "Note 2 (destination note)" : "Note 2",
                                            ClickSource::Note2,
                                            analysis.isLegato);

        m.addSeparator();
        m.addSectionHeader ("Click on short-onset detector:");
        const auto addDetector = [&] (int id, ClickSource src,
                                          measure::OnsetDetectorKind k)
        {
            const auto key = std::string (measure::toString (k));
            const bool avail = analysis.onsetByDetectorSec.find (key)
                                  != analysis.onsetByDetectorSec.end();
            addSrc (id, formatDetectorLabel (key, analysis.detectorConfig), src, avail);
        };
        using K = measure::OnsetDetectorKind;
        addDetector (20, ClickSource::AbsoluteThreshold,    K::AbsoluteThreshold);
        addDetector (21, ClickSource::PeakRelative,         K::PeakRelative);
        addDetector (22, ClickSource::RmsDerivative,        K::RmsDerivative);
        addDetector (23, ClickSource::SpectralFlux,         K::SpectralFlux);
        addDetector (24, ClickSource::Hfc,                  K::HighFrequencyContent);
        addDetector (25, ClickSource::HpRmsDerivative,      K::HighPassRmsDerivative);
        addDetector (26, ClickSource::PerceptualAttackTime, K::PerceptualAttackTime);

        m.addSeparator();
        m.addSectionHeader ("Click on legato detector:");
        const auto addLegato = [&] (int id, ClickSource src,
                                       measure::LegatoOnsetDetectorKind k)
        {
            const auto key = std::string (measure::toString (k));
            const bool avail = analysis.legatoOnsetByDetectorSec.find (key)
                                  != analysis.legatoOnsetByDetectorSec.end();
            addSrc (id, formatLegatoDetectorLabel (key, analysis.legatoDetectorConfig),
                       src, avail);
        };
        using LK = measure::LegatoOnsetDetectorKind;
        addLegato (30, ClickSource::LegatoPitchArrival,           LK::PitchArrival);
        addLegato (31, ClickSource::LegatoPitchDeparture,         LK::PitchDeparture);
        addLegato (32, ClickSource::LegatoPitchMidpointCrossing,  LK::PitchMidpointCrossing);
        addLegato (33, ClickSource::LegatoPitchSlopePeak,         LK::PitchSlopePeak);
        addLegato (34, ClickSource::LegatoTargetedSpectralFlux,   LK::TargetedSpectralFlux);
        addLegato (35, ClickSource::LegatoHarmonicEnergyBalance,  LK::HarmonicEnergyBalance);

        m.addSeparator();
        m.addSectionHeader ("Click on sustain detector:");
        const auto addSustain = [&] (int id, ClickSource src,
                                        measure::SustainOnsetDetectorKind k)
        {
            const auto key = std::string (measure::toString (k));
            const bool avail = analysis.sustainOnsetByDetectorSec.find (key)
                                  != analysis.sustainOnsetByDetectorSec.end();
            addSrc (id, formatSustainDetectorLabel (key, analysis.sustainDetectorConfig),
                       src, avail);
        };
        using SK = measure::SustainOnsetDetectorKind;
        addSustain (40, ClickSource::SustainPercentOfSustain,     SK::PercentOfSustain);
        addSustain (41, ClickSource::SustainRmsDerivativePeak,    SK::RmsDerivativePeak);
        addSustain (42, ClickSource::SustainPitchArrival,         SK::PitchArrival);
        addSustain (43, ClickSource::SustainSpectralFluxPeak,     SK::SpectralFluxPeak);
        addSustain (44, ClickSource::SustainPerceptualAttackTime, SK::PerceptualAttackTime);

        juce::Component::SafePointer<CellInspectorView> safeThis (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&clickButton),
                          [safeThis] (int choice)
        {
            if (safeThis == nullptr)
                return;
            switch (choice)
            {
                case 1:  safeThis->monitorMode = MonitorMode::Overlay; break;
                case 2:  safeThis->monitorMode = MonitorMode::ClickLeftInstrumentRight; break;
                case 3:  safeThis->monitorMode = MonitorMode::ClickRightInstrumentLeft; break;
                case 10: safeThis->clickSource = ClickSource::ManualAnchor;     break;
                case 11: safeThis->clickSource = ClickSource::Note1;            break;
                case 12: safeThis->clickSource = ClickSource::Note2;            break;
                case 20: safeThis->clickSource = ClickSource::AbsoluteThreshold;    break;
                case 21: safeThis->clickSource = ClickSource::PeakRelative;         break;
                case 22: safeThis->clickSource = ClickSource::RmsDerivative;        break;
                case 23: safeThis->clickSource = ClickSource::SpectralFlux;         break;
                case 24: safeThis->clickSource = ClickSource::Hfc;                  break;
                case 25: safeThis->clickSource = ClickSource::HpRmsDerivative;      break;
                case 26: safeThis->clickSource = ClickSource::PerceptualAttackTime; break;
                case 30: safeThis->clickSource = ClickSource::LegatoPitchArrival;          break;
                case 31: safeThis->clickSource = ClickSource::LegatoPitchDeparture;        break;
                case 32: safeThis->clickSource = ClickSource::LegatoPitchMidpointCrossing; break;
                case 33: safeThis->clickSource = ClickSource::LegatoPitchSlopePeak;        break;
                case 34: safeThis->clickSource = ClickSource::LegatoTargetedSpectralFlux;  break;
                case 35: safeThis->clickSource = ClickSource::LegatoHarmonicEnergyBalance; break;
                case 40: safeThis->clickSource = ClickSource::SustainPercentOfSustain;     break;
                case 41: safeThis->clickSource = ClickSource::SustainRmsDerivativePeak;    break;
                case 42: safeThis->clickSource = ClickSource::SustainPitchArrival;         break;
                case 43: safeThis->clickSource = ClickSource::SustainSpectralFluxPeak;     break;
                case 44: safeThis->clickSource = ClickSource::SustainPerceptualAttackTime; break;
                default: return;
            }
            if (choice >= 10)
                safeThis->userSelectedClickSource = true;
            safeThis->refreshPlaybackSource();
        });
    }

    void showOnsetsMenu()
    {
        // Subset picker for the per-detector vlines.  Only meaningful while
        // the onsets display is enabled, so the menu items are inactive
        // when the toggle is off (the user can see the off state from the
        // button's depressed look).
        const bool enabled = showAnalysisOnsets;
        juce::PopupMenu m;
        m.addSectionHeader (enabled
                                ? "Show short-onset detectors:"
                                : "Onsets hidden (left-click button to enable)");
        using K = measure::OnsetDetectorKind;
        const auto addShort = [&] (int id, K k)
        {
            const auto idx = static_cast<std::size_t> (k);
            m.addItem (id,
                          formatDetectorLabel (std::string (measure::toString (k)),
                                                  analysis.detectorConfig),
                          enabled,
                          detectorVisible()[idx]);
        };
        addShort (1, K::AbsoluteThreshold);
        addShort (2, K::PeakRelative);
        addShort (3, K::RmsDerivative);
        addShort (4, K::SpectralFlux);
        addShort (5, K::HighFrequencyContent);
        addShort (6, K::HighPassRmsDerivative);
        addShort (7, K::PerceptualAttackTime);

        m.addSeparator();
        m.addSectionHeader ("Show legato detectors:");
        using LK = measure::LegatoOnsetDetectorKind;
        const auto addLegato = [&] (int id, LK k)
        {
            const auto idx = static_cast<std::size_t> (k);
            m.addItem (id,
                          formatLegatoDetectorLabel (std::string (measure::toString (k)),
                                                          analysis.legatoDetectorConfig),
                          enabled,
                          legatoDetectorVisible()[idx]);
        };
        addLegato (101, LK::PitchArrival);
        addLegato (102, LK::PitchDeparture);
        addLegato (103, LK::PitchMidpointCrossing);
        addLegato (104, LK::PitchSlopePeak);
        addLegato (105, LK::TargetedSpectralFlux);
        addLegato (106, LK::HarmonicEnergyBalance);

        m.addSeparator();
        m.addSectionHeader ("Show sustain detectors:");
        using SK = measure::SustainOnsetDetectorKind;
        const auto addSustain = [&] (int id, SK k)
        {
            const auto idx = static_cast<std::size_t> (k);
            m.addItem (id,
                          formatSustainDetectorLabel (std::string (measure::toString (k)),
                                                          analysis.sustainDetectorConfig),
                          enabled,
                          sustainDetectorVisible()[idx]);
        };
        addSustain (201, SK::PercentOfSustain);
        addSustain (202, SK::RmsDerivativePeak);
        addSustain (203, SK::PitchArrival);
        addSustain (204, SK::SpectralFluxPeak);
        addSustain (205, SK::PerceptualAttackTime);

        juce::Component::SafePointer<CellInspectorView> safeThis (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&onsetsButton),
                          [safeThis] (int choice)
        {
            if (safeThis == nullptr)
                return;
            if (choice >= 1 && choice <= 7)
            {
                const auto idx = static_cast<std::size_t> (choice - 1);
                detectorVisible()[idx] = ! detectorVisible()[idx];
                safeThis->plot.setDetectorVisible (idx, detectorVisible()[idx]);
            }
            else if (choice >= 101 && choice <= 106)
            {
                const auto idx = static_cast<std::size_t> (choice - 101);
                legatoDetectorVisible()[idx] = ! legatoDetectorVisible()[idx];
                safeThis->plot.setLegatoDetectorVisible (idx, legatoDetectorVisible()[idx]);
            }
            else if (choice >= 201 && choice <= 205)
            {
                const auto idx = static_cast<std::size_t> (choice - 201);
                sustainDetectorVisible()[idx] = ! sustainDetectorVisible()[idx];
                safeThis->plot.setSustainDetectorVisible (idx, sustainDetectorVisible()[idx]);
            }
        });
    }

    void refreshPlaybackSource()
    {
        const bool wasPlaying = previewPlayer != nullptr && previewPlayer->isPlaying (this);
        const double resumePos = wasPlaying ? previewPlayer->getPositionSeconds (this) : 0.0;
        if (previewPlayer != nullptr)
            previewPlayer->stop (this);
        rebuildPlaybackBuffer();
        if (playbackBuffer.getNumSamples() == 0)
            return;
        // Re-apply loop fades so the buffer stays in the faded state even
        // when the anchor is moved while playing.  Without this the pristine
        // (unfaded) buffer is sent to the preview player: the zeroing after
        // loopEnd disappears, the click at the new anchor plays unclipped,
        // and loop-end pops return.
        const auto loopRegion = plot.getLoopRegion();
        if (loopRegion.has_value())
            applyLoopFades (*loopRegion);
        if (wasPlaying && previewPlayer != nullptr)
        {
            hosting::PreviewAudioPlayer::PlayOptions opts;
            opts.sampleRate   = static_cast<double> (analysis.sampleRate);
            opts.startSeconds = resumePos;
            opts.loop         = loopRegion.has_value();
            if (loopRegion.has_value())
            {
                opts.loopStartSeconds = loopRegion->first;
                opts.loopEndSeconds   = loopRegion->second;
            }
            previewPlayer->playBuffer (this, playbackBuffer, opts);
        }
    }

    void setAnchorAtCursor()
    {
        if (cells.empty()) return;
        const auto hover = plot.getHoverTimeSec();
        if (! hover.has_value())
        {
            statusLabel.setText (app::utf8 (u8"Move the mouse over the plot first so a "
                                                  "hairline appears, then click Set anchor."),
                                  juce::dontSendNotification);
            return;
        }
        const auto& cellEntry = cells[static_cast<std::size_t> (currentIndex)];
        // Convert the absolute WAV time back to ms-since-anchor and
        // persist it on disk.  The anchor matches the strategy's
        // PDC-compensated measurement reference (note 2 + PDC for legato,
        // note 1 + PDC otherwise).
        const double baseSec = analysis.isLegato ? analysis.note2OnSec
                                                  : analysis.note1OnSec;
        const double pdcSec  = (analysis.sampleRate > 0)
            ? (analysis.pdcSamples / static_cast<double> (analysis.sampleRate))
            : 0.0;
        const double anchorSec = baseSec + pdcSec;
        const double ms = (*hover - anchorSec) * 1000.0;

        const char* manualKey = analysis.isLegatoAttack ? "manual_attack_anchor_ms"
                                                        : "manual_anchor_ms";
        try
        {
            io::YamlIO::mutate (cellEntry.featuresFile, [ms, manualKey] (YAML::Node& n)
            {
                n[manualKey] = ms;
            });
            analysis.manualAnchorSec = *hover;
            plot.repaint();
            refreshPlaybackSource();
            statusLabel.setText (juce::String::formatted ("Manual anchor: %+0.2f ms (saved)", ms),
                                  juce::dontSendNotification);
        }
        catch (const std::exception& e)
        {
            statusLabel.setText (juce::String ("Save failed: ") + e.what(),
                                  juce::dontSendNotification);
        }
    }

    void clearAnchor()
    {
        if (cells.empty()) return;
        const auto& cellEntry = cells[static_cast<std::size_t> (currentIndex)];
        const char* manualKey = analysis.isLegatoAttack ? "manual_attack_anchor_ms"
                                                        : "manual_anchor_ms";
        try
        {
            io::YamlIO::mutate (cellEntry.featuresFile, [manualKey] (YAML::Node& n)
            {
                n.remove (manualKey);
            });
            analysis.manualAnchorSec.reset();
            plot.repaint();
            refreshPlaybackSource();
            statusLabel.setText ("Manual anchor cleared.", juce::dontSendNotification);
        }
        catch (const std::exception& e)
        {
            statusLabel.setText (juce::String ("Clear failed: ") + e.what(),
                                  juce::dontSendNotification);
        }
    }

    void navigate (int delta)
    {
        // Carry the play state across the navigation so the user can
        // hold Page-Down (or click Next repeatedly) to audition each
        // cell with the metronome click in the same position — much
        // faster than Stop / Next / Play / Stop / Next / Play.
        const bool wasPlaying = previewPlayer != nullptr && previewPlayer->isPlaying (this);
        stopPlayback();
        const int newIndex = juce::jlimit (0,
                                              juce::jmax (0, static_cast<int> (cells.size()) - 1),
                                              currentIndex + delta);
        if (newIndex == currentIndex) return;
        currentIndex = newIndex;
        loadCurrent();
        if (wasPlaying)
            startPlayback();
    }

    void loadCurrent()
    {
        if (cells.empty()) return;
        const auto& cell = cells[static_cast<std::size_t> (currentIndex)];
        analysis = loadAndAnalyse (cell, formats);
        if (! userSelectedClickSource)
            clickSource = defaultClickSourceForAnalysis (analysis);
        if (! userSelectedTraces)
            applyDefaultTracesForAnalysis (analysis);
        plot.setAnalysis (&analysis);
        refreshPlaybackSource();

        statusLabel.setText (cell.label + "   "
                                + juce::String (currentIndex + 1)
                                + " / " + juce::String (cells.size()),
                              juce::dontSendNotification);
        prevButton.setEnabled (currentIndex > 0);
        nextButton.setEnabled (currentIndex + 1 < static_cast<int> (cells.size()));
        if (onDetectorLabelChanged)
            onDetectorLabelChanged (formatActiveDetectorLabel (analysis));
    }

public:
    std::function<void (const juce::String&)> onDetectorLabelChanged;

    [[nodiscard]] juce::String getActiveDetectorLabel() const
    {
        return formatActiveDetectorLabel (analysis);
    }

    /** Apply fresh detector parameters + active-detector name from the
     *  Analyze tab.  Updates every entry's stored config (so a Prev / Next
     *  navigation later picks up the new params too), then re-runs the
     *  analysis on the current cell so the lines and recommendation move
     *  immediately.  Playback is hot-swapped via refreshPlaybackSource so
     *  the click position follows when it tracks a detector marker. */
    void applyDetectorParams (const measure::OnsetDetectorConfig& cfg,
                                const std::string& activeDetector)
    {
        for (auto& cell : cells)
        {
            cell.detectorConfig = cfg;
            if (! activeDetector.empty())
                cell.activeOnsetDetector = activeDetector;
        }
        if (cells.empty()) return;
        analysis = loadAndAnalyse (cells[static_cast<std::size_t> (currentIndex)],
                                       formats);
        if (! userSelectedClickSource)
            clickSource = defaultClickSourceForAnalysis (analysis);
        if (! userSelectedTraces)
            applyDefaultTracesForAnalysis (analysis);
        plot.setAnalysis (&analysis);
        refreshPlaybackSource();
        if (onDetectorLabelChanged)
            onDetectorLabelChanged (formatActiveDetectorLabel (analysis));
    }

    void applyLegatoDetectorParams (const measure::LegatoOnsetDetectorConfig& cfg,
                                       const std::string& activeDetector)
    {
        for (auto& cell : cells)
        {
            cell.legatoDetectorConfig = cfg;
            if (! activeDetector.empty())
                cell.activeLegatoOnsetDetector = activeDetector;
        }
        if (cells.empty()) return;
        analysis = loadAndAnalyse (cells[static_cast<std::size_t> (currentIndex)],
                                       formats);
        if (! userSelectedClickSource)
            clickSource = defaultClickSourceForAnalysis (analysis);
        if (! userSelectedTraces)
            applyDefaultTracesForAnalysis (analysis);
        plot.setAnalysis (&analysis);
        refreshPlaybackSource();
        if (onDetectorLabelChanged)
            onDetectorLabelChanged (formatActiveDetectorLabel (analysis));
    }

    void applySustainDetectorParams (const measure::SustainOnsetDetectorConfig& cfg,
                                        const std::string& activeDetector)
    {
        for (auto& cell : cells)
        {
            cell.sustainDetectorConfig = cfg;
            if (! activeDetector.empty())
                cell.activeSustainOnsetDetector = activeDetector;
        }
        if (cells.empty()) return;
        analysis = loadAndAnalyse (cells[static_cast<std::size_t> (currentIndex)],
                                       formats);
        if (! userSelectedClickSource)
            clickSource = defaultClickSourceForAnalysis (analysis);
        if (! userSelectedTraces)
            applyDefaultTracesForAnalysis (analysis);
        plot.setAnalysis (&analysis);
        refreshPlaybackSource();
        if (onDetectorLabelChanged)
            onDetectorLabelChanged (formatActiveDetectorLabel (analysis));
    }

private:
    void togglePlayback()
    {
        if (previewPlayer != nullptr && previewPlayer->isPlaying (this))
            stopPlayback();
        else
            startPlayback();
    }

    void startPlayback()
    {
        stopPlayback();
        if (previewPlayer == nullptr || cells.empty() || pristinePlaybackBuffer.getNumSamples() == 0)
        {
            playButton.setToggleState (false, juce::dontSendNotification);
            return;
        }

        const auto loopRegion = plot.getLoopRegion();
        // Looping is always on when the user has dragged out a loop region.
        // Without a region we start from the current viewport.
        const double startSec = loopRegion.has_value()
                                    ? loopRegion->first : plot.getViewStart();

        // Restore pristine audio and bake 10 ms fade-in / fade-out at the
        // loop boundaries so loop wrap-around doesn't pop.
        playbackBuffer = pristinePlaybackBuffer;
        if (loopRegion.has_value())
            applyLoopFades (*loopRegion);

        hosting::PreviewAudioPlayer::PlayOptions opts;
        opts.sampleRate   = static_cast<double> (analysis.sampleRate);
        opts.startSeconds = startSec;
        opts.loop         = loopRegion.has_value();
        if (loopRegion.has_value())
        {
            opts.loopStartSeconds = loopRegion->first;
            opts.loopEndSeconds   = loopRegion->second;
        }

        previewPlayer->playBuffer (this, playbackBuffer, opts);
        playButton.setToggleState (true, juce::dontSendNotification);
        startTimerHz (30);
    }

    void stopPlayback()
    {
        stopTimer();
        if (previewPlayer != nullptr)
            previewPlayer->stop (this);
        playButton.setToggleState (false, juce::dontSendNotification);
        plot.setPlayheadSec (0.0);
        plot.repaint();
    }

    void timerCallback() override
    {
        if (previewPlayer == nullptr || ! previewPlayer->isPlaying (this))
        {
            stopTimer();
            playButton.setToggleState (false, juce::dontSendNotification);
            return;
        }
        const auto pos = previewPlayer->getPositionSeconds (this);
        plot.setPlayheadSec (pos);
        plot.repaint();
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CellInspectorView)
};

}  // namespace

// ── CellInspectorWindow ─────────────────────────────────────────────────────

CellInspectorWindow::CellInspectorWindow (juce::String                    title,
                                            std::vector<CellInspectorEntry> cells,
                                            std::function<void()>           onClose,
                                            hosting::PreviewAudioPlayer*    previewPlayer)
    : juce::DocumentWindow (title, theme::bg(), juce::DocumentWindow::closeButton),
      baseTitle (std::move (title)),
      onCloseRequested (std::move (onClose))
{
    setUsingNativeTitleBar (true);
    setResizable (true, true);
    auto* view = new CellInspectorView (std::move (cells), previewPlayer);
    view->onDetectorLabelChanged = [this] (const juce::String& label)
    {
        updateTitleWithDetector (label);
    };
    viewHandle = view;
    setContentOwned (view, false);
    updateTitleWithDetector (view->getActiveDetectorLabel());
    centreWithSize (1100, 700);
    setVisible (true);
}

void CellInspectorWindow::updateTitleWithDetector (const juce::String& detectorLabel)
{
    setName (detectorLabel.isNotEmpty()
                 ? (baseTitle + app::utf8 (u8" — ") + detectorLabel)
                 : baseTitle);
}

CellInspectorWindow::~CellInspectorWindow()
{
    viewHandle = nullptr;
    clearContentComponent();
}

void CellInspectorWindow::setDetectorParams (const measure::OnsetDetectorConfig& cfg,
                                                const std::string& activeDetector)
{
    if (viewHandle == nullptr) return;
    static_cast<CellInspectorView*> (viewHandle)->applyDetectorParams (cfg, activeDetector);
}

void CellInspectorWindow::setLegatoDetectorParams (
    const measure::LegatoOnsetDetectorConfig& cfg, const std::string& activeDetector)
{
    if (viewHandle == nullptr) return;
    static_cast<CellInspectorView*> (viewHandle)->applyLegatoDetectorParams (cfg, activeDetector);
}

void CellInspectorWindow::setSustainDetectorParams (
    const measure::SustainOnsetDetectorConfig& cfg, const std::string& activeDetector)
{
    if (viewHandle == nullptr) return;
    static_cast<CellInspectorView*> (viewHandle)->applySustainDetectorParams (cfg, activeDetector);
}

void CellInspectorWindow::closeButtonPressed()
{
    if (onCloseRequested == nullptr)
        return;
    auto cb = onCloseRequested;
    onCloseRequested = nullptr;
    juce::MessageManager::callAsync (std::move (cb));
}

}  // namespace vstdelayest::ui::widgets
