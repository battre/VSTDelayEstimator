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
#include "AuditionEngine.h"

#include <algorithm>
#include <cmath>
#include <variant>

namespace vstdelayest::audition
{

namespace
{

constexpr float kClickFrequencyHz       = 1000.0f;
constexpr float kClickAccentFrequencyHz = 1500.0f;
constexpr float kClickAccentGain        = 1.25f;
constexpr int   kClickDurationMs        = 10;
constexpr float kClickAmplitude         = 0.18f;
constexpr int   kBeatsPerBar            = 4;

}  // namespace

AuditionEngine::AuditionEngine()
{
    stagedPhrase = defaultPhraseFor (schemas::ArticulationType::Sustain);
    std::scoped_lock lock (stateMutex);
    publishSnapshotLocked();
    activeSnapshot                 = publishedSnapshot;
    lastGenerationSeen             = activeSnapshot->generation;
    lastArticulationGenerationSeen = activeSnapshot->articulationGeneration;
}

void AuditionEngine::publishSnapshotLocked()
{
    auto snap                    = std::make_shared<Snapshot>();
    snap->phrase                 = stagedPhrase;
    snap->prefixEvents           = stagedPrefixEvents;
    snap->resetCcs               = stagedResetCcs;
    snap->settleMs               = stagedSettleMs;
    snap->generation             = nextGeneration++;
    snap->articulationGeneration = nextArticulationGeneration;

    if (publishedSnapshot != nullptr)
        retiredSnapshots.push_back (std::move (publishedSnapshot));
    publishedSnapshot = std::move (snap);

    // Reclaim any retired snapshots that the audio thread is no longer holding.
    std::erase_if (retiredSnapshots, [] (const std::shared_ptr<const Snapshot>& p)
    {
        return p.use_count() == 1;
    });
}

// ── Message-thread setters ──────────────────────────────────────────────────

void AuditionEngine::setArticulation (const schemas::Articulation& art)
{
    std::scoped_lock lock (stateMutex);
    stagedPrefixEvents = art.prefix.events;
    stagedResetCcs     = art.resetCcs;
    stagedSettleMs     = art.prefix.settleMs;
    ++nextArticulationGeneration;
    publishSnapshotLocked();
}

void AuditionEngine::setPhrase (Phrase p)
{
    std::scoped_lock lock (stateMutex);
    stagedPhrase = std::move (p);
    publishSnapshotLocked();
}

void AuditionEngine::setBpm (double b)
{
    bpm.store (std::max (20.0, std::min (300.0, b)), std::memory_order_release);
}

void AuditionEngine::setDelayMs (double d)
{
    delayMs.store (d, std::memory_order_release);
}

void AuditionEngine::play()
{
    playing.store (true, std::memory_order_release);
}

void AuditionEngine::pause()
{
    playing.store (false, std::memory_order_release);
}

void AuditionEngine::rewind()
{
    rewindPending.store (true, std::memory_order_release);
}

void AuditionEngine::allNotesOff()
{
    panicPending.store (true, std::memory_order_release);
}

// ── Audio-thread entry ──────────────────────────────────────────────────────

void AuditionEngine::processBlock (juce::AudioBuffer<float>& outBuffer,
                                     juce::MidiBuffer&         midiOut,
                                     double                    sampleRate)
{
    if (sampleRate <= 0.0)
        return;

    // Pull the latest immutable snapshot if the message thread published one.
    // Copying a shared_ptr here performs zero heap allocation, and the old
    // activeSnapshot stays alive in retiredSnapshots (use_count >= 2 -> >= 1),
    // so zero deallocation occurs on the audio thread.
    {
        std::unique_lock<std::mutex> lock (stateMutex, std::try_to_lock);
        if (lock.owns_lock()
            && publishedSnapshot != nullptr
            && publishedSnapshot->generation != lastGenerationSeen)
        {
            const bool articulationChanged =
                (publishedSnapshot->articulationGeneration != lastArticulationGenerationSeen);
            const bool lengthChanged =
                (activeSnapshot == nullptr
                 || std::abs (publishedSnapshot->phrase.lengthBeats
                              - activeSnapshot->phrase.lengthBeats) > 1e-6);

            activeSnapshot                 = publishedSnapshot;
            lastGenerationSeen             = activeSnapshot->generation;
            lastArticulationGenerationSeen = activeSnapshot->articulationGeneration;

            // Only restart the loop and re-emit the keyswitch prefix when the
            // articulation or phrase length actually changed.  Tweaking the
            // Note-1 / Note-2 delay sliders updates the phrase in place without
            // resetting samplePosInLoop or dropping Note 1.
            if (articulationChanged || lengthChanged)
            {
                samplePosInLoop        = 0;
                clickSamplePos         = 0;
                countInArmed           = articulationChanged;
                hasLoopedOnce          = false;
                prefixEmitted          = false;
                settleSamplesRemaining = 0;
                clickRemainingSamples  = 0;
            }
        }
    }

    if (rewindPending.exchange (false, std::memory_order_acq_rel))
    {
        samplePosInLoop        = 0;
        clickSamplePos         = 0;
        countInArmed           = true;
        hasLoopedOnce          = false;
        prefixEmitted          = false;
        settleSamplesRemaining = 0;
        clickRemainingSamples  = 0;
    }

    // Drain a pending panic regardless of play state so Stop / Pause can
    // actually flush held notes even while the engine isn't generating
    // new phrase MIDI.
    if (panicPending.exchange (false, std::memory_order_acq_rel))
    {
        for (int ch = 1; ch <= 16; ++ch)
        {
            midiOut.addEvent (juce::MidiMessage::allSoundOff       (ch), 0);
            midiOut.addEvent (juce::MidiMessage::allNotesOff       (ch), 0);
            midiOut.addEvent (juce::MidiMessage::allControllersOff (ch), 0);
        }
    }

    if (! playing.load (std::memory_order_acquire) || activeSnapshot == nullptr)
        return;

    const auto& snap = *activeSnapshot;
    const int numSamples = outBuffer.getNumSamples();
    if (numSamples <= 0 || snap.phrase.lengthBeats <= 0.0)
        return;

    // Emit any pending prefix events at the very start of the block.
    if (! prefixEmitted && (! snap.prefixEvents.empty() || ! snap.resetCcs.empty()))
    {
        emitPrefix (midiOut, /*sampleOffset*/ 0, numSamples, snap);
        // Schedule a settle window before the phrase starts.
        settleSamplesRemaining = static_cast<std::int64_t> (
            (snap.settleMs / 1000.0) * sampleRate);
        prefixEmitted = true;
    }

    if (settleSamplesRemaining > 0)
    {
        const auto consume = std::min<std::int64_t> (settleSamplesRemaining, numSamples);
        settleSamplesRemaining -= consume;
        // Emit no click / phrase events during settle; the plugin needs the
        // keyswitch to land before we start measuring anything.
        return;
    }

    const double currentBpm     = std::max (1.0, bpm.load (std::memory_order_acquire));
    const double samplesPerBeat = (60.0 / currentBpm) * sampleRate;
    const double currentDelayMs = delayMs.load (std::memory_order_acquire);
    const double delaySamples   = (currentDelayMs / 1000.0) * sampleRate;

    const std::int64_t loopLengthSamples =
        static_cast<std::int64_t> (snap.phrase.lengthBeats * samplesPerBeat);
    if (loopLengthSamples <= 0)
        return;

    // On the first block after start/rewind, start `samplePosInLoop` at
    // `-countInBeats * samplesPerBeat` so the user hears the count-in clicks
    // before beat 0 (and negative track delays on beat 0 fire inside beat 4
    // of the count-in).
    if (countInArmed)
    {
        const int ciBeats = countInBeats.load (std::memory_order_acquire);
        samplePosInLoop = -static_cast<std::int64_t> (
            std::llround (static_cast<double> (ciBeats) * samplesPerBeat));
        clickSamplePos  = 0;
        hasLoopedOnce   = false;
        countInArmed    = false;
    }

    const std::int64_t blockStart      = samplePosInLoop;
    const std::int64_t blockEnd        = blockStart + numSamples;
    const std::int64_t clickBlockStart = clickSamplePos;
    const std::int64_t clickBlockEnd   = clickBlockStart + numSamples;

    // Find every beat tick (whole-beat boundaries) that falls inside this
    // block — that's where the click sounds.  Beat 1 of every 4/4 bar
    // (beat % 4 == 0) plays an accented higher-pitched click.
    const auto firstBeatIndex = static_cast<std::int64_t> (
        std::floor ((static_cast<double> (clickBlockStart) - 0.5) / samplesPerBeat));
    const auto lastBeatIndex  = static_cast<std::int64_t> (
        std::ceil ((static_cast<double> (clickBlockEnd) - 0.5) / samplesPerBeat));
    const int clickTotalSamples = static_cast<int> ((kClickDurationMs / 1000.0) * sampleRate);
    int clickCursor = 0;

    for (std::int64_t beat = std::max<std::int64_t> (0, firstBeatIndex);
         beat <= lastBeatIndex; ++beat)
    {
        const auto beatSample = static_cast<std::int64_t> (
            std::llround (static_cast<double> (beat) * samplesPerBeat));
        const int offset = static_cast<int> (beatSample - clickBlockStart);
        if (offset < clickCursor || offset >= numSamples)
            continue;

        if (offset > clickCursor && clickRemainingSamples > 0)
            emitClick (outBuffer, clickCursor, offset - clickCursor, sampleRate);

        const bool isBarDownbeat = ((beat % kBeatsPerBar) == 0);
        clickFreqHz           = isBarDownbeat ? kClickAccentFrequencyHz : kClickFrequencyHz;
        clickAmpScale         = isBarDownbeat ? kClickAccentGain        : 1.0f;
        clickRemainingSamples = clickTotalSamples;
        clickPhase            = 0;
        clickCursor           = offset;
    }

    // Render any remaining click from `clickCursor` to the end of this block.
    if (clickCursor < numSamples && clickRemainingSamples > 0)
        emitClick (outBuffer, clickCursor, numSamples - clickCursor, sampleRate);

    // Schedule phrase MIDI: for each event, compute its sample position
    // inside the current loop iteration plus the delay offset, then emit
    // if it falls inside this block.  During the initial count-in / first
    // pass (`!hasLoopedOnce`), omit `iteration = -1` so tail notes from a
    // previous loop don't fire during the count-in.
    const int minIter = hasLoopedOnce ? -1 : 0;
    for (int iteration = minIter; iteration <= 1; ++iteration)
    {
        const std::int64_t iterStart = static_cast<std::int64_t> (iteration) * loopLengthSamples;
        for (const auto& e : snap.phrase.events)
        {
            const double perEventOffsetSamples =
                (e.delayOffsetMs / 1000.0) * sampleRate;
            const auto eventSample = static_cast<std::int64_t> (
                std::llround (e.beats * samplesPerBeat + delaySamples
                                + perEventOffsetSamples)) + iterStart;
            if (eventSample < blockStart || eventSample >= blockEnd)
                continue;
            const int offset = static_cast<int> (eventSample - blockStart);
            emitNote (midiOut, offset, e);
        }
    }

    clickSamplePos  = clickBlockEnd;
    samplePosInLoop = blockEnd;
    if (samplePosInLoop >= loopLengthSamples)
    {
        samplePosInLoop -= loopLengthSamples;
        hasLoopedOnce = true;
    }
}

// ── Helpers ────────────────────────────────────────────────────────────────

void AuditionEngine::emitClick (juce::AudioBuffer<float>& outBuffer,
                                  int offsetInBlock,
                                  int numSamples,
                                  double sampleRate)
{
    if (clickRemainingSamples <= 0 || numSamples <= 0 || offsetInBlock < 0)
        return;

    const int available = outBuffer.getNumSamples() - offsetInBlock;
    if (available <= 0)
        return;

    const double phaseInc = juce::MathConstants<double>::twoPi
                              * clickFreqHz / sampleRate;
    const int numCh = outBuffer.getNumChannels();
    const int toRender = std::min ({ numSamples, available, clickRemainingSamples });
    const int clickTotal = static_cast<int> ((kClickDurationMs / 1000.0) * sampleRate);

    // Decide which output channel(s) get the click for this monitor mode.
    // Overlay: every channel.  Split modes restrict to one channel; the
    // hosted plugin's output is routed to the complementary channel via
    // HostedPluginManager::setLiveOutputChannelMask (driven from
    // PluginProcessor::processBlock).
    const auto mode = monitorMode.load (std::memory_order_acquire);
    const bool toCh0 = (mode != MonitorMode::ClickRightInstrumentLeft);
    const bool toCh1 = (mode != MonitorMode::ClickLeftInstrumentRight);
    const float baseAmp = kClickAmplitude * clickAmpScale;
    const float amp  = (toCh0 != toCh1) ? (baseAmp * 1.41421356f) : baseAmp;

    for (int s = 0; s < toRender; ++s)
    {
        const float phase  = static_cast<float> (clickPhase * phaseInc);
        const float remain = static_cast<float> (clickRemainingSamples - s);
        const float env    = remain / static_cast<float> (std::max (1, clickTotal));
        const float sample = std::sin (phase) * env * amp;
        if (numCh > 0 && toCh0) outBuffer.addSample (0, offsetInBlock + s, sample);
        if (numCh > 1 && toCh1) outBuffer.addSample (1, offsetInBlock + s, sample);
        ++clickPhase;
    }
    clickRemainingSamples -= toRender;
}

void AuditionEngine::emitNote (juce::MidiBuffer& midiOut,
                                 int sampleOffset,
                                 const PhraseEvent& e)
{
    const int note = juce::jlimit (0, 127, e.note);
    const int vel  = juce::jlimit (1, 127, e.velocity);
    if (e.noteOn)
        midiOut.addEvent (juce::MidiMessage::noteOn (1, note, static_cast<juce::uint8> (vel)),
                            sampleOffset);
    else
        midiOut.addEvent (juce::MidiMessage::noteOff (1, note), sampleOffset);
}

void AuditionEngine::emitPrefix (juce::MidiBuffer& midiOut,
                                    int sampleOffset,
                                    int numSamples,
                                    const Snapshot& snap)
{
    const int maxOffset = std::max (0, numSamples - 1);
    int offset = juce::jlimit (0, maxOffset, sampleOffset);
    for (const auto& r : snap.resetCcs)
    {
        midiOut.addEvent (juce::MidiMessage::controllerEvent (
                               1,
                               juce::jlimit (0, 127, r.controller),
                               juce::jlimit (0, 127, r.value)),
                            offset);
        offset = std::min (offset + 1, maxOffset);
    }
    for (const auto& ev : snap.prefixEvents)
    {
        std::visit ([&] (const auto& e)
        {
            using T = std::decay_t<decltype (e)>;
            if constexpr (std::is_same_v<T, schemas::CcEvent>)
            {
                midiOut.addEvent (juce::MidiMessage::controllerEvent (
                                       juce::jlimit (1, 16, e.channel),
                                       juce::jlimit (0, 127, e.controller),
                                       juce::jlimit (0, 127, e.value)),
                                    offset);
            }
            else if constexpr (std::is_same_v<T, schemas::NoteEvent>)
            {
                const int ch   = juce::jlimit (1, 16, e.channel);
                const int note = juce::jlimit (0, 127, e.note);
                midiOut.addEvent (juce::MidiMessage::noteOn (
                                       ch, note,
                                       static_cast<juce::uint8> (juce::jlimit (1, 127, e.velocity))),
                                    offset);
                // Sample-rate-agnostic: place the note-off one block-internal
                // sample after the note-on so this stays a tidy short
                // keyswitch; settleSamplesRemaining absorbs the proper gap
                // before the phrase begins.
                midiOut.addEvent (juce::MidiMessage::noteOff (ch, note),
                                    std::min (offset + 1, maxOffset));
            }
            else if constexpr (std::is_same_v<T, schemas::ProgramChangeEvent>)
            {
                midiOut.addEvent (juce::MidiMessage::programChange (
                                       juce::jlimit (1, 16, e.channel),
                                       juce::jlimit (0, 127, e.program)),
                                    offset);
            }
        }, ev);
        offset = std::min (offset + 1, maxOffset);
    }
}

}  // namespace vstdelayest::audition
