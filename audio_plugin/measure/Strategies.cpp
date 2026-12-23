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
#include "Strategies.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "Features.h"
#include "LegatoOnsetDetector.h"
#include "OnsetDetector.h"
#include "SampleConv.h"
#include "SustainOnsetDetector.h"
#include "../analysis/ArrivalDetector.h"
#include "../analysis/YinPitchDetector.h"

namespace vstdelayest::measure
{

namespace
{

constexpr int    kPreRollMs           = 100;
constexpr float  kShortThresholdDbfs  = -40.0f;
constexpr float  kSustainThresholdDbfs = -60.0f;
constexpr int    kRmsWindowMs        = 10;
constexpr int    kSilenceMinMs       = 50;

constexpr int    kShortHoldMs   = 100;
constexpr int    kShortTailMs   = 1'000;

constexpr int    kSustainHoldMs       = 3'000;
constexpr int    kSustainReleaseMs    = 600;

constexpr int    kLegatoSecondHoldMs = 2'000;
constexpr int    kLegatoTailMs       = 500;
/** Milliseconds the previous note stays held *after* the transitioning
 *  note's note-on.  Without this overlap the host sends note-off and the
 *  new note-on at the same sample, which scripted libraries (Kontakt's
 *  legato patches in particular) interpret as two separate articulations
 *  rather than a slur — the legato transition sample never fires and
 *  voice-limited patches may drop the second note entirely. */
constexpr int    kLegatoOverlapMs    = 50;

/** Peak amplitude (dBFS) of the entire rendered cell.  -200 dBFS for a
 *  buffer of all zeros (`linearToDbfs` floor). */
float wholeBufferPeakDbfs (const juce::AudioBuffer<float>& audio) noexcept
{
    if (audio.getNumSamples() <= 0 || audio.getNumChannels() <= 0)
        return -200.0f;
    return features::linearToDbfs (
        features::peak (audio, 0, audio.getNumSamples()));
}

/** Convert a sample index in the audio buffer to milliseconds relative to
 *  the PDC-compensated measurement note-on. */
double sampleToMsAfterNoteOn (int sample, int noteOnSample, int pdcSamples, int sampleRate) noexcept
{
    // A plugin with `pdcSamples` of internal latency delays its raw audio
    // output by `+pdcSamples`, so the PDC-compensated zero point in the
    // rendered buffer is `noteOnSample + pdcSamples`.
    const auto reference = noteOnSample + pdcSamples;
    return (static_cast<double> (sample) - reference) * 1'000.0 / sampleRate;
}

void appendNote (juce::MidiBuffer& midi,
                  int channel, int note, int velocity,
                  int onSample, int offSample)
{
    midi.addEvent (juce::MidiMessage::noteOn  (channel, note,
                                                  juce::uint8 (juce::jlimit (1, 127, velocity))),
                    onSample);
    midi.addEvent (juce::MidiMessage::noteOff (channel, note), offSample);
}

void appendCcRamp (juce::MidiBuffer&            midi,
                   int                          channel,
                   const schemas::CcRampConfig& ramp,
                   int                          noteOnSample,
                   int                          sampleRate)
{
    constexpr int kCcRampStepMs = 10;
    const int ccNum      = juce::jlimit (0, 127, ramp.ccNumber);
    const int startVal   = juce::jlimit (0, 127, ramp.startValue);
    const int peakVal    = juce::jlimit (0, 127, ramp.peakValue);
    const int rampUpMs   = ramp.rampUpMs;
    const int rampDownMs = std::max (0, ramp.rampDownMs);

    midi.addEvent (juce::MidiMessage::controllerEvent (channel, ccNum, startVal),
                   noteOnSample);
    int lastVal = startVal;

    if (rampUpMs > 0)
    {
        for (int t = kCcRampStepMs; ; t += kCcRampStepMs)
        {
            const int clampedT = std::min (t, rampUpMs);
            const double frac  = static_cast<double> (clampedT) / static_cast<double> (rampUpMs);
            const int val = juce::jlimit (
                0, 127,
                static_cast<int> (std::lround (static_cast<double> (startVal)
                                               + frac * static_cast<double> (peakVal - startVal))));
            if (val != lastVal)
            {
                midi.addEvent (juce::MidiMessage::controllerEvent (channel, ccNum, val),
                               noteOnSample + msToSamples (clampedT, sampleRate));
                lastVal = val;
            }
            if (clampedT >= rampUpMs)
                break;
        }
    }

    if (rampDownMs > 0)
    {
        const int downStartMs = std::max (0, rampUpMs);
        for (int dt = kCcRampStepMs; ; dt += kCcRampStepMs)
        {
            const int clampedDt = std::min (dt, rampDownMs);
            const double frac   = static_cast<double> (clampedDt) / static_cast<double> (rampDownMs);
            const int val = juce::jlimit (
                0, 127,
                static_cast<int> (std::lround (static_cast<double> (peakVal)
                                               + frac * static_cast<double> (startVal - peakVal))));
            if (val != lastVal)
            {
                midi.addEvent (juce::MidiMessage::controllerEvent (channel, ccNum, val),
                               noteOnSample + msToSamples (downStartMs + clampedDt, sampleRate));
                lastVal = val;
            }
            if (clampedDt >= rampDownMs)
                break;
        }
    }
}
// Per-cell CC1/CC11 emission lives in Pipeline / MidiBuilders so the
// values land BEFORE the articulation prefix's keyswitch — patches that
// use CC1 to select a dynamic layer would otherwise see the layer pick
// happen first against the previous cell's CC values.

}  // namespace

// ── ShortStrategy ────────────────────────────────────────────────────────────

class ShortStrategy final : public Strategy
{
public:
    StrategyOutput prepare (const Cell& cell, const StrategyConfig& cfg) const override
    {
        StrategyOutput out;
        const int sr  = cfg.sampleRate;
        const int onS = msToSamples (kPreRollMs, sr);
        const int offS = onS + msToSamples (kShortHoldMs, sr);
        appendNote (out.midi, /*channel*/ 1, cell.midiNote, cell.velocity, onS, offS);

        out.measurementNoteOnSample  = onS;
        out.measurementNoteOffSample = offS;
        out.targetMidiNote           = cell.midiNote;
        out.totalSamples             = onS + msToSamples (kShortTailMs, sr)
                                       + std::max (0, cfg.pdcSamples);
        return out;
    }

    CellMetrics extract (const juce::AudioBuffer<float>& audio,
                          const StrategyOutput& prepared,
                          const StrategyConfig& cfg) const override
    {
        CellMetrics m;
        const int sr        = cfg.sampleRate;
        const int reference = prepared.measurementNoteOnSample + cfg.pdcSamples;
        const int searchLen = std::max (1, audio.getNumSamples() - reference);

        m.peakDbfs = wholeBufferPeakDbfs (audio);

        if (const auto p = features::timeToPeak (audio, reference, searchLen); p.has_value())
            m.timeToPeakMs = sampleToMsAfterNoteOn (*p, prepared.measurementNoteOnSample,
                                                       cfg.pdcSamples, sr);
        if (const auto t = features::firstSampleAbove (audio, kShortThresholdDbfs,
                                                        reference, searchLen); t.has_value())
            m.timeToThresholdMs = sampleToMsAfterNoteOn (*t, prepared.measurementNoteOnSample,
                                                           cfg.pdcSamples, sr);

        // Onset estimates from every registered detector.  We translate
        // the articulation's `shortOnset` parameters into the detector
        // config and run them all so the analyze page can switch which
        // value drives the recommendation without re-rendering audio.
        OnsetDetectorConfig dcfg;
        if (cfg.articulation.shortOnset.has_value())
        {
            const auto& cs = *cfg.articulation.shortOnset;
            dcfg.absoluteDbfs              = cs.absoluteDbfs;
            dcfg.peakRelativeDbBelowPeak   = cs.peakRelativeDbBelowPeak;
            dcfg.rmsWindowMs               = cs.rmsWindowMs;
            dcfg.rmsHopMs                  = cs.rmsHopMs;
            dcfg.rmsRiseRatio              = cs.rmsRiseRatio;
            dcfg.rmsDtPeakFraction         = cs.rmsDtPeakFraction;
            dcfg.rmsPeakFloorDb            = cs.rmsPeakFloorDb;
            dcfg.spectralFftSize           = cs.spectralFftSize;
            dcfg.spectralHopSize           = cs.spectralHopSize;
            dcfg.spectralFluxRiseFactor    = cs.spectralFluxRiseFactor;
            dcfg.hfcRiseFactor             = cs.hfcRiseFactor;
            dcfg.highPassCutoffHz          = cs.highPassCutoffHz;
        }
        for (const auto kind : allOnsetDetectorKinds())
        {
            const auto detector = makeOnsetDetector (kind, dcfg);
            if (const auto idx = detector->findOnset (audio, reference, searchLen, sr);
                idx.has_value())
            {
                const auto ms = sampleToMsAfterNoteOn (
                    *idx, prepared.measurementNoteOnSample, cfg.pdcSamples, sr);
                m.onsetMsByDetector.emplace (detector->name(), ms);
            }
        }
        return m;
    }
};

// ── SustainStrategy ──────────────────────────────────────────────────────────

class SustainStrategy : public Strategy
{
public:
    StrategyOutput prepare (const Cell& cell, const StrategyConfig& cfg) const override
    {
        StrategyOutput out;
        const int sr   = cfg.sampleRate;
        const int onS  = msToSamples (kPreRollMs, sr);
        int holdMs     = kSustainHoldMs;
        if (cfg.articulation.ccRamp.has_value())
        {
            const auto& r = *cfg.articulation.ccRamp;
            holdMs = std::max (holdMs, std::max (0, r.rampUpMs) + std::max (0, r.rampDownMs));
        }
        const int offS = onS + msToSamples (holdMs, sr);
        if (cfg.articulation.ccRamp.has_value())
            appendCcRamp (out.midi, 1, *cfg.articulation.ccRamp, onS, sr);
        appendNote (out.midi, 1, cell.midiNote, cell.velocity, onS, offS);

        out.measurementNoteOnSample  = onS;
        out.measurementNoteOffSample = offS;
        out.targetMidiNote           = cell.midiNote;
        out.totalSamples             = offS + msToSamples (kSustainReleaseMs, sr)
                                       + std::max (0, cfg.pdcSamples);
        return out;
    }

    CellMetrics extract (const juce::AudioBuffer<float>& audio,
                          const StrategyOutput& prepared,
                          const StrategyConfig& cfg) const override
    {
        CellMetrics m;
        const int sr        = cfg.sampleRate;
        const int reference = prepared.measurementNoteOnSample + cfg.pdcSamples;
        const int rmsWin    = msToSamples (kRmsWindowMs, sr);

        m.peakDbfs = wholeBufferPeakDbfs (audio);

        // Sustain level: dynamically locate the steadiest 500 ms plateau
        // between note-on and note-off (falls back to the highest-energy
        // post-attack window on naturally decaying sustains like piano/harp).
        const int noteOffRef   = prepared.measurementNoteOffSample + cfg.pdcSamples;
        const auto plateau     = findSustainPlateau (audio, reference, noteOffRef, sr);
        const float sustainLin = (plateau.levelDbfs > -199.0f)
                                     ? features::dbfsToLinear (plateau.levelDbfs)
                                     : 0.0f;
        m.sustainLevelDbfs = plateau.levelDbfs;

        if (const auto t = features::firstSampleAbove (audio, kSustainThresholdDbfs,
                                                        reference,
                                                        std::max (1, audio.getNumSamples() - reference));
            t.has_value())
            m.timeToThresholdMs = sampleToMsAfterNoteOn (*t, prepared.measurementNoteOnSample,
                                                           cfg.pdcSamples, sr);

        if (sustainLin > 0.0f)
        {
            if (const auto t90 = features::timeToNinetyPctSustain (
                    audio, reference,
                    std::max (1, audio.getNumSamples() - reference),
                    sustainLin, rmsWin);
                t90.has_value())
                m.timeToNinetyPctSustainMs = sampleToMsAfterNoteOn (
                    *t90, prepared.measurementNoteOnSample, cfg.pdcSamples, sr);

            m.sustainDriftSlope = features::sustainDriftSlope (
                audio, plateau.startSample, plateau.numSamples, rmsWin);
        }

        // Release: time to silence after note-off (PDC-compensated reference).
        if (noteOffRef >= 0 && noteOffRef < audio.getNumSamples())
        {
            const auto silence = features::timeToSilence (
                audio, noteOffRef, kSustainThresholdDbfs,
                msToSamples (kSilenceMinMs, sr), rmsWin);
            if (silence.has_value())
                m.timeToSilenceMs = (static_cast<double> (*silence) - noteOffRef)
                                       * 1'000.0 / sr;
        }

        // Sustain-onset estimates from every registered detector.  Same
        // post-hoc-switching story as Short / Legato: we compute every
        // detector at measure time and persist the map so the Analyze
        // tab can change which one drives the recommendation without
        // re-rendering audio.
        SustainOnsetDetectorConfig sdcfg;
        if (cfg.articulation.sustainOnset.has_value())
        {
            const auto& cs = *cfg.articulation.sustainOnset;
            sdcfg.rmsWindowMs           = cs.rmsWindowMs;
            sdcfg.sustainPercent        = cs.sustainPercent;
            sdcfg.rmsDtPeakFraction     = cs.rmsDtPeakFraction;
            sdcfg.rmsPeakFloorDb        = cs.rmsPeakFloorDb;
            sdcfg.pitchConfidence       = cs.pitchConfidence;
            sdcfg.arrivalCentsTolerance = cs.arrivalCentsTolerance;
            sdcfg.arrivalSustainMs      = cs.arrivalSustainMs;
            sdcfg.spectralFftSize       = cs.spectralFftSize;
            sdcfg.spectralHopSize       = cs.spectralHopSize;
            sdcfg.fluxDtPeakFraction    = cs.fluxDtPeakFraction;
            sdcfg.earlyPeakDbBelow      = cs.earlyPeakDbBelow;
            sdcfg.earlyPeakWindowMs     = cs.earlyPeakWindowMs;
        }

        // PitchArrival needs YIN frames; the other three don't.  Only
        // run YIN when at least one mono channel of audio is present
        // (always true here) and when the frame computation might
        // matter — cheapest to just always compute, ~10 ms per cell.
        const int searchLen = std::max (1, audio.getNumSamples() - reference);
        int effOffset = cfg.articulation.soundingOffsetSemitones;
        if (effOffset == 0 && plateau.numSamples > 0 && sr > 0)
        {
            effOffset = detectSoundingOctaveOffsetSemitones (
                audio, prepared.targetMidiNote, plateau.startSample, plateau.numSamples, sr);
        }
        const int soundingTargetNote = std::clamp (prepared.targetMidiNote + effOffset, 0, 127);

        std::vector<analysis::PitchFrame> pitchFrames;
        {
            juce::AudioBuffer<float> mono (1, audio.getNumSamples());
            mono.clear();
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                mono.addFrom (0, 0, audio, ch, 0, audio.getNumSamples(),
                                1.0f / static_cast<float> (std::max (1, audio.getNumChannels())));
            const int yinWindow = analysis::YinPitchDetector::recommendedWindowSizeForMidiNote (
                soundingTargetNote, sr);
            analysis::YinPitchDetector det (yinWindow);
            pitchFrames = det.analyse (mono, sr, msToSamples (10, sr));
        }

        if (! pitchFrames.empty() && sr > 0)
        {
            const double startSec = static_cast<double> (reference) / static_cast<double> (sr) + 0.150;
            const double endSec   = (noteOffRef > reference)
                                        ? static_cast<double> (noteOffRef) / static_cast<double> (sr)
                                        : -1.0;
            m.postAttackPitchConfidence = medianPitchConfidenceInWindow (pitchFrames, startSec, endSec);
        }

        for (const auto kind : allSustainOnsetDetectorKinds())
        {
            const auto detector = makeSustainOnsetDetector (kind, sdcfg);
            if (const auto idx = detector->findOnset (
                    audio, pitchFrames, soundingTargetNote,
                    reference, searchLen, sr,
                    m.sustainLevelDbfs.value_or (0.0f));
                idx.has_value())
            {
                const auto ms = sampleToMsAfterNoteOn (
                    *idx, prepared.measurementNoteOnSample, cfg.pdcSamples, sr);
                m.sustainOnsetMsByDetector.emplace (detector->name(), ms);
            }
        }
        return m;
    }
};

// ── LegatoStrategy ───────────────────────────────────────────────────────────

class LegatoStrategy final : public Strategy
{
public:
    StrategyOutput prepare (const Cell& cell, const StrategyConfig& cfg) const override
    {
        StrategyOutput out;
        const int sr           = cfg.sampleRate;
        const int holdFirstMs  = cell.previousNote.has_value()
                                    && cfg.articulation.legato.has_value()
                                  ? cfg.articulation.legato->holdFirstMs
                                  : 1'000;
        const int holdSecondMs = cfg.articulation.legato.has_value()
                                  ? std::clamp (cfg.articulation.legato->holdSecondMs, 500, 10'000)
                                  : kLegatoSecondHoldMs;

        const int firstOnS    = msToSamples (kPreRollMs, sr);
        const int secondOnS   = firstOnS + msToSamples (holdFirstMs, sr);
        const int secondOffS  = secondOnS + msToSamples (holdSecondMs, sr);
        const int overlap     = msToSamples (kLegatoOverlapMs, sr);

        const int prevNote = cell.previousNote.value_or (
            std::max (0, cell.midiNote - 2));

        // Note-1 (the held note): velocity = the cell's velocity for symmetry.
        // Its release lands AFTER note-2's note-on so the library sees a
        // legato transition instead of two staccato notes.
        appendNote (out.midi, 1, prevNote, cell.velocity, firstOnS, secondOnS + overlap);
        // Note-2 (the transitioning note).
        appendNote (out.midi, 1, cell.midiNote, cell.velocity, secondOnS, secondOffS);

        out.measurementNoteOnSample  = secondOnS;
        out.note1OnSample            = firstOnS;
        out.measurementNoteOffSample = secondOffS;
        out.targetMidiNote           = cell.midiNote;
        out.note1MidiNote            = prevNote;
        out.totalSamples             = secondOffS + msToSamples (kLegatoTailMs, sr)
                                       + std::max (0, cfg.pdcSamples);
        return out;
    }

    CellMetrics extract (const juce::AudioBuffer<float>& audio,
                          const StrategyOutput& prepared,
                          const StrategyConfig& cfg) const override
    {
        CellMetrics m;
        const int sr        = cfg.sampleRate;
        const int reference = prepared.measurementNoteOnSample + cfg.pdcSamples;
        const int rmsWin    = msToSamples (kRmsWindowMs, sr);

        m.peakDbfs = wholeBufferPeakDbfs (audio);

        // Attack metrics for note 2 (same plateau-based logic as SustainStrategy,
        // measured between note 2's onset and note-off).
        const int noteOffRef   = prepared.measurementNoteOffSample + cfg.pdcSamples;
        const auto plateau     = findSustainPlateau (audio, reference, noteOffRef, sr);
        const float sustainLin = (plateau.levelDbfs > -199.0f)
                                     ? features::dbfsToLinear (plateau.levelDbfs)
                                     : 0.0f;
        m.sustainLevelDbfs = plateau.levelDbfs;

        if (sustainLin > 0.0f)
        {
            if (const auto t90 = features::timeToNinetyPctSustain (
                    audio, reference,
                    std::max (1, audio.getNumSamples() - reference),
                    sustainLin, rmsWin);
                t90.has_value())
                m.timeToNinetyPctSustainMs = sampleToMsAfterNoteOn (
                    *t90, prepared.measurementNoteOnSample, cfg.pdcSamples, sr);
        }

        // Pitch-arrival on note 2.  Flatten audio to mono first; YIN treats
        // the buffer as channel 0 only.  The frames are then reused by every
        // pitch-based legato detector below so we don't pay YIN twice.
        if (audio.getNumSamples() > 0 && audio.getNumChannels() > 0)
        {
            juce::AudioBuffer<float> mono (1, audio.getNumSamples());
            mono.clear();
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                mono.addFrom (0, 0, audio, ch, 0, audio.getNumSamples(),
                               1.0f / static_cast<float> (audio.getNumChannels()));

            const int minMidi = std::min (prepared.note1MidiNote, prepared.targetMidiNote);
            const int yinWindow = analysis::YinPitchDetector::recommendedWindowSizeForMidiNote (
                minMidi, sr);
            analysis::YinPitchDetector det (yinWindow);
            const auto frames = det.analyse (mono, sr, msToSamples (10, sr));
            const double noteOnTimeS = static_cast<double> (reference) / sr;

            if (! frames.empty() && sr > 0)
            {
                const double startSec = noteOnTimeS + 0.150;
                const double endSec   = (noteOffRef > reference)
                                            ? static_cast<double> (noteOffRef) / static_cast<double> (sr)
                                            : -1.0;
                m.postAttackPitchConfidence = medianPitchConfidenceInWindow (frames, startSec, endSec);
            }

            analysis::ArrivalDetector::Options opts;
            const auto arrival = analysis::ArrivalDetector::firstArrivalTime (
                frames, prepared.targetMidiNote, noteOnTimeS, opts);
            if (arrival.has_value())
                m.timeToPitchArrivalMs = *arrival * 1'000.0;

            // Run every legato detector with the articulation's
            // `legatoOnset` config (defaults when absent) and persist
            // each result.  The analyze tab can switch between detectors
            // without re-rendering.
            LegatoOnsetDetectorConfig lcfg;
            if (cfg.articulation.legatoOnset.has_value())
            {
                const auto& cs = *cfg.articulation.legatoOnset;
                lcfg.pitchConfidence         = cs.pitchConfidence;
                lcfg.arrivalCentsTolerance   = cs.arrivalCentsTolerance;
                lcfg.arrivalSustainMs        = cs.arrivalSustainMs;
                lcfg.departureCentsTolerance = cs.departureCentsTolerance;
                lcfg.slopeDtPeakFraction     = cs.slopeDtPeakFraction;
                lcfg.spectralFftSize         = cs.spectralFftSize;
                lcfg.spectralHopSize         = cs.spectralHopSize;
                lcfg.numHarmonics            = cs.numHarmonics;
                lcfg.bandwidthCents          = cs.bandwidthCents;
                lcfg.fluxDtPeakFraction      = cs.fluxDtPeakFraction;
                lcfg.balanceThreshold        = cs.balanceThreshold;
            }
            int effOffset = cfg.articulation.soundingOffsetSemitones;
            if (effOffset == 0 && reference > 0 && sr > 0)
            {
                const int winLen   = (sr * 300) / 1000;
                const int winStart = std::max (0, reference - winLen);
                effOffset = detectSoundingOctaveOffsetSemitones (
                    audio, prepared.note1MidiNote, winStart, reference - winStart, sr);
            }
            // Notes are already shifted to sounding pitch below, so leave
            // lcfg.soundingOffsetSemitones = 0 to avoid double-shifting.
            lcfg.soundingOffsetSemitones = 0;
            const int soundingNote1 = std::clamp (prepared.note1MidiNote + effOffset, 0, 127);
            const int soundingNote2 = std::clamp (prepared.targetMidiNote + effOffset, 0, 127);

            for (const auto kind : allLegatoOnsetDetectorKinds())
            {
                const auto detector = makeLegatoOnsetDetector (kind, lcfg);
                if (const auto idx = detector->findOnset (
                        frames, audio,
                        soundingNote1, soundingNote2,
                        reference, sr);
                    idx.has_value())
                {
                    const auto ms = sampleToMsAfterNoteOn (
                        *idx, prepared.measurementNoteOnSample,
                        cfg.pdcSamples, sr);
                    m.legatoOnsetMsByDetector.emplace (detector->name(), ms);
                }
            }

            // Note-1 (phrase-start attack) measurement using the Sustain
            // onset detectors, strictly bounded to [note1Ref, note2Ref) so
            // Note 2's transition energy never bleeds into Note 1's plateau
            // or onset search.
            const int note1OnS = (prepared.note1OnSample > 0)
                                     ? prepared.note1OnSample
                                     : msToSamples (kPreRollMs, sr);
            const int note1Ref = note1OnS + cfg.pdcSamples;
            if (reference > note1Ref && note1Ref < audio.getNumSamples())
            {
                const int note1EndRef    = std::min (reference, audio.getNumSamples());
                const int note1SearchLen = std::max (1, note1EndRef - note1Ref);
                const auto note1Plateau  = findSustainPlateau (audio, note1Ref, note1EndRef, sr);

                SustainOnsetDetectorConfig sdcfg;
                if (cfg.articulation.sustainOnset.has_value())
                {
                    const auto& cs = *cfg.articulation.sustainOnset;
                    sdcfg.rmsWindowMs           = cs.rmsWindowMs;
                    sdcfg.sustainPercent        = cs.sustainPercent;
                    sdcfg.rmsDtPeakFraction     = cs.rmsDtPeakFraction;
                    sdcfg.rmsPeakFloorDb        = cs.rmsPeakFloorDb;
                    sdcfg.pitchConfidence       = cs.pitchConfidence;
                    sdcfg.arrivalCentsTolerance = cs.arrivalCentsTolerance;
                    sdcfg.arrivalSustainMs      = cs.arrivalSustainMs;
                    sdcfg.spectralFftSize       = cs.spectralFftSize;
                    sdcfg.spectralHopSize       = cs.spectralHopSize;
                    sdcfg.fluxDtPeakFraction    = cs.fluxDtPeakFraction;
                    sdcfg.earlyPeakDbBelow      = cs.earlyPeakDbBelow;
                    sdcfg.earlyPeakWindowMs     = cs.earlyPeakWindowMs;
                }

                for (const auto kind : allSustainOnsetDetectorKinds())
                {
                    const auto detector = makeSustainOnsetDetector (kind, sdcfg);
                    if (const auto idx = detector->findOnset (
                            audio, frames, prepared.note1MidiNote,
                            note1Ref, note1SearchLen, sr,
                            note1Plateau.levelDbfs);
                        idx.has_value())
                    {
                        const auto ms = sampleToMsAfterNoteOn (
                            *idx, note1OnS, cfg.pdcSamples, sr);
                        m.sustainOnsetMsByDetector.emplace (detector->name(), ms);
                    }
                }
            }
        }
        return m;
    }
};

// ── Dynamic Sustain Plateau Finder ───────────────────────────────────────────

SustainPlateau findSustainPlateau (const juce::AudioBuffer<float>& buf,
                                   int                             searchStart,
                                   int                             noteOffSample,
                                   int                             sampleRate)
{
    SustainPlateau result;
    const int bufLen = buf.getNumSamples();
    if (bufLen <= 0 || buf.getNumChannels() <= 0 || sampleRate <= 0)
        return result;

    const int clampedStart = std::clamp (searchStart, 0, bufLen);
    const int clampedEnd   = (noteOffSample > clampedStart)
                                 ? std::min (noteOffSample, bufLen)
                                 : bufLen;
    const int avail        = clampedEnd - clampedStart;
    if (avail <= 0)
        return result;

    // Skip the initial 50 ms transient when the buffer is long enough to hold
    // a full 500 ms plateau afterwards; on short/trimmed buffers keep the
    // entire available span.
    constexpr int   kPlateauWindowMs           = 500;
    constexpr int   kFrameWindowMs             = 100;
    constexpr int   kFrameHopMs                = 50;
    constexpr int   kBodySkipMs                = 50;
    constexpr int   kMinAvailForSkipMs         = 600;
    constexpr float kPeakGateDb                = 18.0f;
    constexpr float kSilenceFloorDb            = -120.0f;
    constexpr double kMaxFlatSlopeDbPerSec     = 3.0;
    constexpr double kFlatSlopeTieToleranceDbS = 0.5;

    const int skipSamples = (avail >= msToSamples (kMinAvailForSkipMs, sampleRate))
                                ? msToSamples (kBodySkipMs, sampleRate)
                                : 0;
    const int bodyStart = clampedStart + skipSamples;
    const int bodyLen   = clampedEnd - bodyStart;

    const int plateauSamples = std::min (msToSamples (kPlateauWindowMs, sampleRate), bodyLen);
    const int frameWin       = std::max (1, std::min (msToSamples (kFrameWindowMs, sampleRate), plateauSamples));
    const int frameHop       = std::max (1, msToSamples (kFrameHopMs, sampleRate));

    if (bodyLen <= plateauSamples || plateauSamples <= frameWin)
    {
        const float rmsLin = features::rms (buf, bodyStart, bodyLen);
        result.startSample = bodyStart;
        result.numSamples  = bodyLen;
        result.levelDbfs   = features::linearToDbfs (rmsLin);
        return result;
    }

    std::vector<int>   frameStarts;
    std::vector<float> frameDb;
    const int estFrames = (bodyLen - frameWin) / frameHop + 1;
    frameStarts.reserve (static_cast<std::size_t> (std::max (0, estFrames)));
    frameDb.reserve     (static_cast<std::size_t> (std::max (0, estFrames)));

    float peakFrameDb = -200.0f;
    for (int s = bodyStart; s + frameWin <= clampedEnd; s += frameHop)
    {
        const float db = features::linearToDbfs (features::rms (buf, s, frameWin));
        frameStarts.push_back (s);
        frameDb.push_back (db);
        peakFrameDb = std::max (peakFrameDb, db);
    }

    if (peakFrameDb <= kSilenceFloorDb)
    {
        result.startSample = bodyStart;
        result.numSamples  = plateauSamples;
        result.levelDbfs   = -200.0f;
        return result;
    }

    const int framesPerPlateau = std::max (2, (plateauSamples - frameWin) / frameHop + 1);
    const int numFrames        = static_cast<int> (frameDb.size());
    if (numFrames < framesPerPlateau)
    {
        const float rmsLin = features::rms (buf, bodyStart, bodyLen);
        result.startSample = bodyStart;
        result.numSamples  = bodyLen;
        result.levelDbfs   = features::linearToDbfs (rmsLin);
        return result;
    }

    const double hopSec = static_cast<double> (frameHop) / static_cast<double> (sampleRate);
    const double meanX  = 0.5 * static_cast<double> (framesPerPlateau - 1) * hopSec;
    double denX = 0.0;
    for (int j = 0; j < framesPerPlateau; ++j)
    {
        const double dx = static_cast<double> (j) * hopSec - meanX;
        denX += dx * dx;
    }

    struct Candidate
    {
        int    startSample { 0 };
        int    numSamples  { 0 };
        float  levelDbfs   { -200.0f };
        double absSlopeDbS { 0.0 };
    };

    const float minAcceptableDb = peakFrameDb - kPeakGateDb;
    std::vector<Candidate> candidates;
    candidates.reserve (static_cast<std::size_t> (numFrames - framesPerPlateau + 1));

    double minSlope = std::numeric_limits<double>::infinity();
    for (int w = 0; w <= numFrames - framesPerPlateau; ++w)
    {
        const int   winStart = frameStarts[static_cast<std::size_t> (w)];
        const int   winLen   = std::min (plateauSamples, clampedEnd - winStart);
        const float winDb    = features::linearToDbfs (features::rms (buf, winStart, winLen));
        if (winDb < minAcceptableDb)
            continue;

        double sumY = 0.0;
        for (int j = 0; j < framesPerPlateau; ++j)
            sumY += static_cast<double> (frameDb[static_cast<std::size_t> (w + j)]);
        const double meanY = sumY / static_cast<double> (framesPerPlateau);

        double numXY = 0.0;
        for (int j = 0; j < framesPerPlateau; ++j)
        {
            const double dx = static_cast<double> (j) * hopSec - meanX;
            const double dy = static_cast<double> (frameDb[static_cast<std::size_t> (w + j)]) - meanY;
            numXY += dx * dy;
        }
        const double absSlope = (denX > 0.0) ? std::abs (numXY / denX) : 0.0;
        minSlope = std::min (minSlope, absSlope);
        candidates.push_back ({ winStart, winLen, winDb, absSlope });
    }

    if (candidates.empty())
    {
        const float rmsLin = features::rms (buf, bodyStart, bodyLen);
        result.startSample = bodyStart;
        result.numSamples  = bodyLen;
        result.levelDbfs   = features::linearToDbfs (rmsLin);
        return result;
    }

    const Candidate* best = nullptr;
    if (minSlope <= kMaxFlatSlopeDbPerSec)
    {
        // A genuine flat plateau exists (classic sustain or slow swell that
        // settles).  Among candidates within a small tolerance of the flattest
        // slope, pick the highest-energy window (ties broken by earliest) so
        // pre-swell shelves never beat the main sustain plateau.
        const double slopeLimit = minSlope + kFlatSlopeTieToleranceDbS;
        for (const auto& c : candidates)
        {
            if (c.absSlopeDbS > slopeLimit)
                continue;
            if (best == nullptr || c.levelDbfs > best->levelDbfs + 0.05f)
                best = &c;
        }
    }
    else
    {
        // No flat plateau (e.g. naturally decaying piano/harp sustain): pick
        // the highest-energy 500 ms window (ties broken by earliest) so
        // PercentOfSustain references the true post-attack level rather than
        // a late decayed tail.
        for (const auto& c : candidates)
        {
            if (best == nullptr || c.levelDbfs > best->levelDbfs + 0.05f)
                best = &c;
        }
    }

    if (best != nullptr)
    {
        result.startSample = best->startSample;
        result.numSamples  = best->numSamples;
        result.levelDbfs   = best->levelDbfs;
    }
    return result;
}

float findSustainPlateauDbfs (const juce::AudioBuffer<float>& buf,
                              int                             searchStart,
                              int                             noteOffSample,
                              int                             sampleRate)
{
    return findSustainPlateau (buf, searchStart, noteOffSample, sampleRate).levelDbfs;
}

std::optional<double> medianPitchConfidenceInWindow (
    const std::vector<analysis::PitchFrame>& frames,
    double                                   startTimeSec,
    double                                   endTimeSec)
{
    std::vector<double> confs;
    confs.reserve (frames.size());
    for (const auto& f : frames)
    {
        if (f.timeSeconds < startTimeSec)
            continue;
        if (endTimeSec > 0.0 && f.timeSeconds > endTimeSec)
            continue;
        if (std::isfinite (f.confidence))
            confs.push_back (static_cast<double> (f.confidence));
    }
    if (confs.empty())
        return std::nullopt;
    std::sort (confs.begin(), confs.end());
    const std::size_t n = confs.size();
    if ((n % 2u) == 1u)
        return confs[n / 2u];
    return 0.5 * (confs[n / 2u - 1u] + confs[n / 2u]);
}

// ── TrillStrategy ────────────────────────────────────────────────────────────

/** Two-note trill strategy (e.g. CSS Trills): presses Note 1 (start note) and
 *  Note 2 (trill target note, specifying direction + interval) 15 ms apart,
 *  holds both together for the sustain duration, then releases both.
 *  Reuses SustainStrategy::extract so all sustain onset detectors measure the
 *  trill's attack relative to Note 1. */
class TrillStrategy final : public SustainStrategy
{
public:
    static constexpr int kTrillSecondNoteDelayMs = 15;

    StrategyOutput prepare (const Cell& cell, const StrategyConfig& cfg) const override
    {
        StrategyOutput out;
        const int sr   = cfg.sampleRate;
        const int onS  = msToSamples (kPreRollMs, sr);
        const int on2S = onS + msToSamples (kTrillSecondNoteDelayMs, sr);
        int holdMs     = kSustainHoldMs;
        if (cfg.articulation.ccRamp.has_value())
        {
            const auto& r = *cfg.articulation.ccRamp;
            holdMs = std::max (holdMs, std::max (0, r.rampUpMs) + std::max (0, r.rampDownMs));
        }
        const int offS = onS + msToSamples (holdMs, sr);
        if (cfg.articulation.ccRamp.has_value())
            appendCcRamp (out.midi, 1, *cfg.articulation.ccRamp, onS, sr);

        const int note1 = cell.previousNote.value_or (cell.midiNote);
        const int note2 = (cell.previousNote.has_value() && cell.midiNote != note1)
                              ? cell.midiNote
                              : std::min (127, note1 + 2);

        appendNote (out.midi, 1, note1, cell.velocity, onS,  offS);
        appendNote (out.midi, 1, note2, cell.velocity, on2S, offS);

        out.measurementNoteOnSample  = onS;
        out.note1OnSample            = onS;
        out.measurementNoteOffSample = offS;
        out.note1MidiNote            = note1;
        out.targetMidiNote           = note2;
        out.totalSamples             = offS + msToSamples (kSustainReleaseMs, sr)
                                       + std::max (0, cfg.pdcSamples);
        return out;
    }
};

// ── Factory ──────────────────────────────────────────────────────────────────

std::unique_ptr<Strategy> makeStrategy (schemas::ArticulationType type)
{
    switch (type)
    {
        case schemas::ArticulationType::Short:      return std::make_unique<ShortStrategy>();
        case schemas::ArticulationType::Sustain:    return std::make_unique<SustainStrategy>();
        case schemas::ArticulationType::Legato:     return std::make_unique<LegatoStrategy>();
        case schemas::ArticulationType::Trill:      return std::make_unique<TrillStrategy>();
        case schemas::ArticulationType::FromPrefix: return std::make_unique<SustainStrategy>();
    }
    return std::make_unique<SustainStrategy>();
}

}  // namespace vstdelayest::measure
