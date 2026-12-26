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
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include <audio_plugin/audition/AuditionEngine.h>
#include <audio_plugin/audition/Phrases.h>
#include <audio_plugin/schemas/Articulation.h>

using vstdelayest::audition::AuditionEngine;
using vstdelayest::audition::Phrase;
using vstdelayest::audition::PhraseEvent;
using vstdelayest::schemas::Articulation;

namespace
{

constexpr double kSampleRate = 48000.0;
constexpr double kBpm        = 120.0;   // 24,000 samples per beat at 48 kHz
constexpr int    kClickSamples = 480;   // 10 ms at 48 kHz

Articulation makeSilentArticulation()
{
    Articulation a;
    a.name = "test";
    a.prefix.settleMs = 0.0;
    return a;
}

}  // namespace

TEST (AuditionEngine, MetronomeClickStartsAtExactMidBlockOffset)
{
    AuditionEngine engine;
    Phrase p;
    p.lengthBeats = 4.0;
    engine.setArticulation (makeSilentArticulation());
    engine.setPhrase (p);
    engine.setBpm (kBpm);
    engine.setDelayMs (0.0);
    engine.play();

    // Advance to sample 23700 (300 samples before beat 1 at sample 24000).
    // Beat 0's 480-sample click finishes well before sample 23700.
    {
        juce::AudioBuffer<float> warmup (2, 23700);
        warmup.clear();
        juce::MidiBuffer midi;
        engine.processBlock (warmup, midi, kSampleRate);
    }

    // Next 512-sample block spans [23700, 24212): beat 1 lands at offset 300.
    juce::AudioBuffer<float> block (2, 512);
    block.clear();
    juce::MidiBuffer midi;
    engine.processBlock (block, midi, kSampleRate);

    // Samples 0..299 must be strictly silent on both channels.
    for (int s = 0; s < 300; ++s)
    {
        EXPECT_FLOAT_EQ (block.getSample (0, s), 0.0f) << "ch0 sample " << s;
        EXPECT_FLOAT_EQ (block.getSample (1, s), 0.0f) << "ch1 sample " << s;
    }

    // Click begins at offset 300: phase 0 gives sin(0) == 0, phase 1+ is non-zero.
    EXPECT_FLOAT_EQ (block.getSample (0, 300), 0.0f);
    EXPECT_GT (std::abs (block.getSample (0, 301)), 1.0e-3f);
    EXPECT_FLOAT_EQ (block.getSample (0, 301), block.getSample (1, 301));

    // Remaining click tail (480 - 212 = 268 samples) finishes in the next block.
    juce::AudioBuffer<float> nextBlock (2, 512);
    nextBlock.clear();
    midi.clear();
    engine.processBlock (nextBlock, midi, kSampleRate);

    // Verify tail is still active near the start and strictly silent after 268 samples.
    EXPECT_GT (std::abs (nextBlock.getSample (0, 1)), 1.0e-4f);
    for (int s = 268; s < 512; ++s)
    {
        EXPECT_FLOAT_EQ (nextBlock.getSample (0, s), 0.0f) << "tail ch0 sample " << s;
        EXPECT_FLOAT_EQ (nextBlock.getSample (1, s), 0.0f) << "tail ch1 sample " << s;
    }
}

TEST (AuditionEngine, MultipleBeatsInSingleBlockPlaceEachClickAccurately)
{
    AuditionEngine engine;
    Phrase p;
    p.lengthBeats = 4.0;
    engine.setArticulation (makeSilentArticulation());
    engine.setPhrase (p);
    engine.setBpm (kBpm);
    engine.setDelayMs (0.0);
    engine.play();

    // One large block covering beat 0 (0), beat 1 (24000), and beat 2 (48000).
    juce::AudioBuffer<float> block (2, 50000);
    block.clear();
    juce::MidiBuffer midi;
    engine.processBlock (block, midi, kSampleRate);

    // Beat 0 click: active at 1, silent after 480 up to 23999.
    EXPECT_GT (std::abs (block.getSample (0, 1)), 1.0e-3f);
    for (int s = kClickSamples; s < 24000; ++s)
        ASSERT_FLOAT_EQ (block.getSample (0, s), 0.0f) << "gap0 sample " << s;

    // Beat 1 click: starts at 24000, active at 24001, silent from 24480 to 47999.
    EXPECT_FLOAT_EQ (block.getSample (0, 24000), 0.0f);
    EXPECT_GT (std::abs (block.getSample (0, 24001)), 1.0e-3f);
    for (int s = 24000 + kClickSamples; s < 48000; ++s)
        ASSERT_FLOAT_EQ (block.getSample (0, s), 0.0f) << "gap1 sample " << s;

    // Beat 2 click: starts at 48000, active at 48001, silent from 48480 to 49999.
    EXPECT_FLOAT_EQ (block.getSample (0, 48000), 0.0f);
    EXPECT_GT (std::abs (block.getSample (0, 48001)), 1.0e-3f);
    for (int s = 48000 + kClickSamples; s < 50000; ++s)
        ASSERT_FLOAT_EQ (block.getSample (0, s), 0.0f) << "gap2 sample " << s;
}

TEST (AuditionEngine, PositiveDelayWrappingAcrossLoopBoundaryEmitsEvent)
{
    AuditionEngine engine;
    Phrase p;
    p.lengthBeats = 4.0;  // 96,000 samples at 120 BPM, 48 kHz
    p.events.push_back (PhraseEvent { .beats = 3.9, .noteOn = true, .note = 60, .velocity = 100, .delayOffsetMs = 0.0 });

    engine.setArticulation (makeSilentArticulation());
    engine.setPhrase (p);
    engine.setBpm (kBpm);
    engine.setCountInBeats (0);
    // Beat 3.9 = 93,600 samples.  +100 ms (+4,800 samples) -> 98,400 -> wraps to 2,400.
    engine.setDelayMs (100.0);
    engine.play();

    constexpr std::int64_t kLoopSamples  = 96000;
    constexpr std::int64_t kTotalSamples = kLoopSamples * 2;
    constexpr int          kBlockSize    = 512;

    std::vector<std::int64_t> noteOnSamples;
    std::int64_t totalProcessed = 0;

    while (totalProcessed < kTotalSamples)
    {
        const int n = static_cast<int> (std::min<std::int64_t> (kBlockSize, kTotalSamples - totalProcessed));
        juce::AudioBuffer<float> buf (2, n);
        buf.clear();
        juce::MidiBuffer midi;
        engine.processBlock (buf, midi, kSampleRate);

        for (const auto metadata : midi)
        {
            const auto msg = metadata.getMessage();
            if (msg.isNoteOn() && msg.getNoteNumber() == 60)
                noteOnSamples.push_back (totalProcessed + metadata.samplePosition);
        }
        totalProcessed += n;
    }

    // First pass emits beat 3.9 + 100 ms at sample 98,400 (2,400 into loop 2).
    const std::vector<std::int64_t> expected { kLoopSamples + 2400 };
    EXPECT_EQ (noteOnSamples, expected);
}

TEST (AuditionEngine, NegativeDelayWrappingAcrossLoopBoundaryEmitsEvent)
{
    AuditionEngine engine;
    Phrase p;
    p.lengthBeats = 4.0;  // 96,000 samples at 120 BPM, 48 kHz
    p.events.push_back (PhraseEvent { .beats = 0.0, .noteOn = true, .note = 64, .velocity = 90, .delayOffsetMs = 0.0 });

    engine.setArticulation (makeSilentArticulation());
    engine.setPhrase (p);
    engine.setBpm (kBpm);
    // Beat 0.0 = 0 samples.  -100 ms (-4,800 samples) -> wraps to 91,200.
    engine.setDelayMs (-100.0);
    engine.play();

    constexpr std::int64_t kLoopSamples  = 96000;
    constexpr std::int64_t kTotalSamples = kLoopSamples * 2;
    constexpr int          kBlockSize    = 512;

    std::vector<std::int64_t> noteOnSamples;
    std::int64_t totalProcessed = 0;

    while (totalProcessed < kTotalSamples)
    {
        const int n = static_cast<int> (std::min<std::int64_t> (kBlockSize, kTotalSamples - totalProcessed));
        juce::AudioBuffer<float> buf (2, n);
        buf.clear();
        juce::MidiBuffer midi;
        engine.processBlock (buf, midi, kSampleRate);

        for (const auto metadata : midi)
        {
            const auto msg = metadata.getMessage();
            if (msg.isNoteOn() && msg.getNoteNumber() == 64)
                noteOnSamples.push_back (totalProcessed + metadata.samplePosition);
        }
        totalProcessed += n;
    }

    const std::vector<std::int64_t> expected { 91200, kLoopSamples + 91200 };
    EXPECT_EQ (noteOnSamples, expected);
}

TEST (AuditionEngine, ConcurrentConfigUpdatesWhileProcessingAreSafe)
{
    AuditionEngine engine;
    engine.setCountInBeats (0);
    engine.setBpm (120.0);
    engine.play();

    std::atomic<bool> stop { false };
    std::atomic<int>  blocksProcessed { 0 };

    std::thread audioThread ([&]
    {
        juce::AudioBuffer<float> buf (2, 128);
        juce::MidiBuffer midi;
        while (! stop.load (std::memory_order_acquire))
        {
            buf.clear();
            midi.clear();
            engine.processBlock (buf, midi, kSampleRate);
            blocksProcessed.fetch_add (1, std::memory_order_relaxed);
        }
    });

    for (int i = 0; i < 200; ++i)
    {
        Articulation art = makeSilentArticulation();
        art.prefix.settleMs = 5.0;
        art.resetCcs.push_back (vstdelayest::schemas::ResetCc { .controller = 11, .value = 100, .comment = {} });
        art.prefix.events.push_back (vstdelayest::schemas::NoteEvent { .channel = 1, .note = 24 + (i % 12), .velocity = 100, .comment = {} });
        engine.setArticulation (art);

        Phrase p;
        p.lengthBeats = 2.0;
        p.events.push_back (PhraseEvent { .beats = 0.0, .noteOn = true,  .note = 60 + (i % 12), .velocity = 90 });
        p.events.push_back (PhraseEvent { .beats = 1.0, .noteOn = false, .note = 60 + (i % 12), .velocity = 0 });
        engine.setPhrase (std::move (p));

        if (i % 10 == 0)
            engine.rewind();
    }

    stop.store (true, std::memory_order_release);
    audioThread.join();

    EXPECT_GT (blocksProcessed.load (std::memory_order_relaxed), 0);

    // After the storm, install a final deterministic phrase and verify it plays.
    Articulation finalArt = makeSilentArticulation();
    finalArt.prefix.settleMs = 0.0;
    finalArt.resetCcs.push_back (vstdelayest::schemas::ResetCc { .controller = 7, .value = 127, .comment = {} });
    engine.setArticulation (finalArt);

    Phrase finalPhrase;
    finalPhrase.lengthBeats = 4.0;
    finalPhrase.events.push_back (PhraseEvent { .beats = 0.0, .noteOn = true, .note = 72, .velocity = 110 });
    engine.setPhrase (finalPhrase);

    juce::AudioBuffer<float> out (2, 256);
    out.clear();
    juce::MidiBuffer midi;
    engine.processBlock (out, midi, kSampleRate);

    bool sawResetCc = false;
    bool sawNote72  = false;
    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        if (m.isControllerOfType (7) && m.getControllerValue() == 127)
            sawResetCc = true;
        if (m.isNoteOn() && m.getNoteNumber() == 72)
            sawNote72 = true;
    }
    EXPECT_TRUE (sawResetCc);
    EXPECT_TRUE (sawNote72);
}

TEST (AuditionEngine, FourBeatCountInDelaysPhraseAndAccentsBeatOneOfEveryBar)
{
    AuditionEngine engine;
    Phrase p;
    p.lengthBeats = 4.0;  // 96,000 samples at 120 BPM, 48 kHz
    p.events.push_back (PhraseEvent { .beats = 0.0, .noteOn = true, .note = 60, .velocity = 100, .delayOffsetMs = 0.0 });

    engine.setArticulation (makeSilentArticulation());
    engine.setPhrase (p);
    engine.setBpm (kBpm);
    // Negative -100 ms delay (-4,800 samples) -> beat 0 note fires at 96,000 - 4,800 = 91,200
    // (inside beat 4 of the 4-beat count-in), then loops at 187,200 without re-counting in.
    engine.setDelayMs (-100.0);
    engine.play();

    constexpr std::int64_t kBeatSamples  = 24000;
    constexpr std::int64_t kBarSamples   = kBeatSamples * 4;
    constexpr std::int64_t kTotalSamples = kBarSamples * 2;
    constexpr int          kBlockSize    = 512;

    std::vector<std::int64_t> noteOnSamples;
    std::vector<float>        beatPeaks (8, 0.0f);
    std::int64_t totalProcessed = 0;

    while (totalProcessed < kTotalSamples)
    {
        const int n = static_cast<int> (std::min<std::int64_t> (kBlockSize, kTotalSamples - totalProcessed));
        juce::AudioBuffer<float> buf (2, n);
        buf.clear();
        juce::MidiBuffer midi;
        engine.processBlock (buf, midi, kSampleRate);

        for (int s = 0; s < n; ++s)
        {
            const std::int64_t globalS = totalProcessed + s;
            const std::size_t beatIdx = static_cast<std::size_t> (globalS / kBeatSamples);
            if (beatIdx < beatPeaks.size())
                beatPeaks[beatIdx] = std::max (beatPeaks[beatIdx], std::abs (buf.getSample (0, s)));
        }
        for (const auto metadata : midi)
        {
            const auto msg = metadata.getMessage();
            if (msg.isNoteOn() && msg.getNoteNumber() == 60)
                noteOnSamples.push_back (totalProcessed + metadata.samplePosition);
        }
        totalProcessed += n;
    }

    // Beat 0 of phrase fires at 91,200 (after count-in minus 100 ms) and 187,200 (loop 2).
    const std::vector<std::int64_t> expectedNotes { kBarSamples - 4800, 2 * kBarSamples - 4800 };
    EXPECT_EQ (noteOnSamples, expectedNotes);

    // Beat 1 of every 4/4 bar (indices 0 and 4) is accented louder than beats 2-4 (1, 2, 3, 5, 6, 7).
    EXPECT_GT (beatPeaks[0], beatPeaks[1] * 1.15f);
    EXPECT_GT (beatPeaks[4], beatPeaks[5] * 1.15f);
    EXPECT_NEAR (beatPeaks[0], beatPeaks[4], 1.0e-3f);
    EXPECT_NEAR (beatPeaks[1], beatPeaks[2], 1.0e-3f);
}

TEST (AuditionEngine, EmitPrefixClampsOutOfRangeMidiAndOffsets)
{
    AuditionEngine engine;
    Articulation art = makeSilentArticulation();
    art.prefix.settleMs = 0.0;
    // Out-of-range reset CC, CC event, NoteEvent, and ProgramChangeEvent,
    // plus more events than the 2-sample block size.
    art.resetCcs.push_back (vstdelayest::schemas::ResetCc { .controller = 200, .value = -5, .comment = {} });
    art.prefix.events.push_back (vstdelayest::schemas::CcEvent { .channel = 0, .controller = -1, .value = 300, .comment = {} });
    art.prefix.events.push_back (vstdelayest::schemas::NoteEvent { .channel = 99, .note = 200, .velocity = 0, .durationMs = 10, .comment = {} });
    art.prefix.events.push_back (vstdelayest::schemas::ProgramChangeEvent { .channel = -3, .program = 500, .comment = {} });
    engine.setArticulation (art);

    Phrase p;
    p.lengthBeats = 4.0;
    engine.setPhrase (p);
    engine.play();

    constexpr int kSmallBlock = 2;
    juce::AudioBuffer<float> out (2, kSmallBlock);
    out.clear();
    juce::MidiBuffer midi;
    engine.processBlock (out, midi, kSampleRate);

    int eventCount = 0;
    for (const auto meta : midi)
    {
        ++eventCount;
        EXPECT_GE (meta.samplePosition, 0);
        EXPECT_LT (meta.samplePosition, kSmallBlock);
        const auto m = meta.getMessage();
        EXPECT_GE (m.getChannel(), 1);
        EXPECT_LE (m.getChannel(), 16);
        if (m.isController())
        {
            EXPECT_GE (m.getControllerNumber(), 0);
            EXPECT_LE (m.getControllerNumber(), 127);
            EXPECT_GE (m.getControllerValue(), 0);
            EXPECT_LE (m.getControllerValue(), 127);
        }
        else if (m.isNoteOn())
        {
            EXPECT_EQ (m.getNoteNumber(), 127);
            EXPECT_EQ (m.getVelocity(), 1);
        }
        else if (m.isProgramChange())
        {
            EXPECT_EQ (m.getProgramChangeNumber(), 127);
        }
    }
    EXPECT_GE (eventCount, 5);  // reset CC + CC + noteOn + noteOff + programChange
}
