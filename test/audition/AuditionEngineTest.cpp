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
#include <cmath>
#include <cstdint>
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

    const std::vector<std::int64_t> expected { 2400, kLoopSamples + 2400 };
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
