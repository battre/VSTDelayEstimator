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
// Tests for Cell, Strategies, and PlanExpansion.
//
// All tests are pure / no-plugin: synthetic audio buffers feed Strategy::
// extract, and we assert each strategy reports the expected metric set.

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <numbers>

#include <juce_audio_basics/juce_audio_basics.h>

#include <audio_plugin/measure/Cell.h>
#include <audio_plugin/measure/MidiBuilders.h>
#include <audio_plugin/measure/PlanExpansion.h>
#include <audio_plugin/measure/Strategies.h>
#include <audio_plugin/schemas/Articulation.h>

namespace
{

constexpr int kSampleRate = 48'000;

vstdelayest::schemas::Articulation makeArticulation (const std::string& name,
                                                       vstdelayest::schemas::ArticulationType type)
{
    vstdelayest::schemas::Articulation a;
    a.name = name;
    a.type = type;
    a.range = vstdelayest::schemas::PlayableRange { 60, 64, 2 };  // 60, 62, 64
    if (type == vstdelayest::schemas::ArticulationType::Legato)
    {
        vstdelayest::schemas::LegatoConfig l;
        l.holdFirstMs = 200;
        l.intervals   = { 2, 5 };
        l.directions  = { vstdelayest::schemas::LegatoDirection::Up,
                            vstdelayest::schemas::LegatoDirection::Down };
        a.legato = l;
    }
    return a;
}

/** Make an audio buffer with a synthetic exponential attack starting at
 *  @a attackStart and decaying back to silence near the end. */
juce::AudioBuffer<float> makeExponentialAttack (int totalSamples,
                                                 int attackStart,
                                                 float peakLinear)
{
    juce::AudioBuffer<float> b (1, totalSamples);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < totalSamples; ++i)
    {
        if (i < attackStart) { d[i] = 0.0f; continue; }
        const float t = static_cast<float> (i - attackStart);
        // Tight attack ~10 ms, exponential decay over rest of buffer.
        const float attackEnv = 1.0f - std::exp (-t / (kSampleRate * 0.010f));
        const float decayEnv  = std::exp (-t / (kSampleRate * 0.20f));
        d[i] = peakLinear * attackEnv * decayEnv;
    }
    return b;
}

/** Make an audio buffer that ramps from silence to @a sustainLevel over
 *  @a attackSamples then holds, then drops to silence at @a noteOffSample. */
juce::AudioBuffer<float> makeStepSustain (int totalSamples,
                                           int noteOnSample,
                                           int attackSamples,
                                           int noteOffSample,
                                           float sustainLevel)
{
    juce::AudioBuffer<float> b (1, totalSamples);
    auto* d = b.getWritePointer (0);
    for (int i = 0; i < totalSamples; ++i)
    {
        if (i < noteOnSample) { d[i] = 0.0f; continue; }
        if (i >= noteOffSample) { d[i] = 0.0f; continue; }
        const int into = i - noteOnSample;
        if (into < attackSamples)
            d[i] = sustainLevel * (static_cast<float> (into) / static_cast<float> (attackSamples));
        else
            d[i] = sustainLevel;
    }
    return b;
}

/** Make a sine that switches frequency at @a switchSample.  Used to
 *  exercise the legato pitch-arrival branch. */
juce::AudioBuffer<float> makePitchSwitch (int totalSamples,
                                            int switchSample,
                                            double freqBeforeHz,
                                            double freqAfterHz,
                                            float amp = 0.5f)
{
    juce::AudioBuffer<float> b (1, totalSamples);
    auto* d = b.getWritePointer (0);
    double phase = 0.0;
    for (int i = 0; i < totalSamples; ++i)
    {
        const double f = (i < switchSample) ? freqBeforeHz : freqAfterHz;
        phase += 2.0 * std::numbers::pi * f / kSampleRate;
        d[i] = amp * static_cast<float> (std::sin (phase));
    }
    return b;
}

}  // namespace

// ── Cell ID formatting ───────────────────────────────────────────────────────

TEST (Cell, IdEncodesAllFields)
{
    using namespace vstdelayest::measure;
    Cell c;
    c.articulationName = "Sustain";
    c.midiNote         = 60;
    c.velocity         = 80;
    c.repetitionIndex  = 2;
    EXPECT_EQ (cellId (c), "sustain__n60__v80__c1_80__c11_127__r2");
}

TEST (Cell, IdMarksWarmup)
{
    using namespace vstdelayest::measure;
    Cell c;
    c.articulationName = "short";
    c.midiNote         = 36;
    c.velocity         = 110;
    c.isWarmup         = true;
    EXPECT_EQ (cellId (c), "short__n36__v110__c1_80__c11_127__r0__warmup");
}

TEST (Cell, IdEncodesLegatoPrevAndDirection)
{
    using namespace vstdelayest::measure;
    using vstdelayest::schemas::LegatoDirection;
    Cell c;
    c.articulationName = "Leg-Up";
    c.midiNote         = 67;
    c.previousNote     = 60;
    c.direction        = LegatoDirection::Up;
    c.velocity         = 80;
    EXPECT_EQ (cellId (c), "leg-up__n67from60_up__v80__c1_80__c11_127__r0");
}

TEST (Cell, IdSanitisesUnsafeCharacters)
{
    using namespace vstdelayest::measure;
    Cell c;
    c.articulationName = "Strings/Violin Legato";
    c.midiNote         = 60;
    c.velocity         = 80;
    EXPECT_EQ (cellId (c), "stringsviolinlegato__n60__v80__c1_80__c11_127__r0");
}

TEST (Cell, SanitiseCollapsesDoubleAndTrailingUnderscoresAndRoundTripsParseCellId)
{
    using namespace vstdelayest::measure;
    using vstdelayest::schemas::LegatoDirection;

    EXPECT_EQ (sanitiseArticulationKey ("foo__bar"),    "foo_bar");
    EXPECT_EQ (sanitiseArticulationKey ("foo___bar_"),  "foo_bar");
    EXPECT_EQ (sanitiseArticulationKey ("___"),         "art");
    EXPECT_EQ (sanitiseArticulationKey ("leg__up_"),    "leg_up");

    Cell c;
    c.articulationName = "Violins__Legato_";
    c.midiNote         = 67;
    c.previousNote     = 60;
    c.direction        = LegatoDirection::Up;
    c.velocity         = 96;
    c.cc1              = 64;
    c.cc11             = 120;
    c.repetitionIndex  = 1;
    c.isWarmup         = true;

    const auto id     = cellId (c);
    const auto parsed = parseCellId (id);
    ASSERT_TRUE (parsed.has_value());
    EXPECT_EQ (parsed->articulationKey, sanitiseArticulationKey (c.articulationName));
    EXPECT_EQ (parsed->articulationKey, "violins_legato");
    EXPECT_EQ (parsed->note,            67);
    ASSERT_TRUE (parsed->startNote.has_value());
    EXPECT_EQ (*parsed->startNote,      60);
    ASSERT_TRUE (parsed->direction.has_value());
    EXPECT_EQ (*parsed->direction,      "up");
    EXPECT_EQ (parsed->velocity,        96);
    ASSERT_TRUE (parsed->cc1.has_value());
    EXPECT_EQ (*parsed->cc1,            64);
    ASSERT_TRUE (parsed->cc11.has_value());
    EXPECT_EQ (*parsed->cc11,           120);
    EXPECT_EQ (parsed->repetition,      1);
    EXPECT_TRUE (parsed->warmup);

    const auto p2 = parseCellId ("x__n60__v80__c1_64__c11_127__r3");
    ASSERT_TRUE (p2.has_value());
    EXPECT_EQ (p2->repetition, 3);
    EXPECT_FALSE (p2->warmup);
}

TEST (ArticulationExpansion, ClampsOutOfRangeMidiAndSkipsNonPositiveIntervals)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    auto art = makeArticulation ("leg", schemas::ArticulationType::Legato);
    art.range = { -5, 130, 64 };
    schemas::LegatoConfig leg;
    leg.intervals  = { -2, 0, 5 };
    leg.directions = { schemas::LegatoDirection::Up };
    art.legato     = leg;

    schemas::MeasurementDefaults defaults;
    defaults.velocities        = { 0, 200 };
    defaults.cc1Values         = { -10 };
    defaults.cc11Values        = { 300 };
    defaults.repetitions       = 1;
    defaults.warmupRepetitions = 0;

    const auto cells = expandArticulations ({ art }, defaults);
    // Clamped range [0, 127] with step 64 -> notes {0, 64}.
    // Only interval 5 is positive (0+5 <= 127, 64+5 <= 127) -> 2 notes * 2 velocities = 4 cells.
    ASSERT_EQ (cells.size(), 4u);
    for (const auto& c : cells)
    {
        EXPECT_GE (c.midiNote, 0);
        EXPECT_LE (c.midiNote, 127);
        EXPECT_GE (c.velocity, 1);
        EXPECT_LE (c.velocity, 127);
        EXPECT_EQ (c.cc1, -1);   // negative CC clamps to -1 ("don't modify" sentinel)
        EXPECT_EQ (c.cc11, 127);
        ASSERT_TRUE (c.previousNote.has_value());
        EXPECT_EQ (c.midiNote - *c.previousNote, 5);
    }
}

// ── Articulation expansion ──────────────────────────────────────────────────

TEST (ArticulationExpansion, NonLegatoCrossProduct)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    auto art = makeArticulation ("sustain", schemas::ArticulationType::Sustain);
    schemas::MeasurementDefaults defaults;
    defaults.velocities        = { 80, 110 };
    defaults.repetitions       = 2;
    defaults.warmupRepetitions = 1;

    const auto cells = expandArticulations ({ art }, defaults);

    // 3 notes (60, 62, 64) × 2 velocities × (1 warmup + 2 measurements) = 18
    ASSERT_EQ (cells.size(), 18u);

    int warmupCount = 0;
    for (const auto& c : cells)
        if (c.isWarmup) ++warmupCount;
    EXPECT_EQ (warmupCount, 6);  // 3 notes × 2 velocities × 1 warmup
}

TEST (ArticulationExpansion, LegatoExpandsIntervalsAndDirections)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    auto art = makeArticulation ("legato", schemas::ArticulationType::Legato);
    art.range = schemas::PlayableRange { 40, 80, 2 };  // 21 notes
    schemas::MeasurementDefaults defaults;
    defaults.velocities        = { 80 };
    defaults.repetitions       = 1;
    defaults.warmupRepetitions = 0;

    const auto cells = expandArticulations ({ art }, defaults);

    // The grid note is the *lower* note of each slur pair; the higher note
    // sits `interval` semitones above.  Up plays lower → higher, Down
    // plays higher → lower.  A pair survives iff the upper note still fits
    // inside the playable range (both directions are kept or skipped
    // together).
    int expected = 0;
    for (int n = art.range.low; n <= art.range.high; n += art.range.step)
        for (int interval : { 2, 5 })
            if (n + interval <= art.range.high)
                expected += 2;   // one cell per direction
    EXPECT_EQ (cells.size(), static_cast<std::size_t> (expected));
    for (const auto& c : cells)
    {
        ASSERT_TRUE (c.previousNote.has_value());
        ASSERT_TRUE (c.direction.has_value());
        const int delta = c.midiNote - *c.previousNote;
        if (*c.direction == schemas::LegatoDirection::Up)
            EXPECT_GT (delta, 0);
        else
            EXPECT_LT (delta, 0);
        EXPECT_GE (*c.previousNote, art.range.low);
        EXPECT_LE (*c.previousNote, art.range.high);
        EXPECT_GE (c.midiNote, art.range.low);
        EXPECT_LE (c.midiNote, art.range.high);
    }
}

TEST (ArticulationExpansion, LegatoSkipsPairsWhereUpperFallsOutOfRange)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    auto art = makeArticulation ("leg", schemas::ArticulationType::Legato);
    art.range  = schemas::PlayableRange { 60, 70, 5 };
    art.legato = schemas::LegatoConfig { 200, { 2 },
                                            { schemas::LegatoDirection::Up,
                                              schemas::LegatoDirection::Down } };
    schemas::MeasurementDefaults defaults;
    defaults.velocities        = { 80 };
    defaults.repetitions       = 1;
    defaults.warmupRepetitions = 0;

    const auto cells = expandArticulations ({ art }, defaults);

    EXPECT_EQ (cells.size(), 4u);
    int upCount = 0, downCount = 0;
    for (const auto& c : cells)
    {
        ASSERT_TRUE (c.previousNote.has_value());
        ASSERT_TRUE (c.direction.has_value());
        EXPECT_GE (*c.previousNote, art.range.low);
        EXPECT_LE (*c.previousNote, art.range.high);
        EXPECT_GE (c.midiNote,      art.range.low);
        EXPECT_LE (c.midiNote,      art.range.high);
        const int lower = std::min (c.midiNote, *c.previousNote);
        const int upper = std::max (c.midiNote, *c.previousNote);
        EXPECT_EQ (upper - lower, 2);
        EXPECT_TRUE (lower == 60 || lower == 65);   // 70 was dropped
        if (*c.direction == schemas::LegatoDirection::Up)
        {
            EXPECT_EQ (*c.previousNote, lower);
            EXPECT_EQ (c.midiNote,      upper);
            ++upCount;
        }
        else
        {
            EXPECT_EQ (*c.previousNote, upper);
            EXPECT_EQ (c.midiNote,      lower);
            ++downCount;
        }
    }
    EXPECT_EQ (upCount,   2);
    EXPECT_EQ (downCount, 2);
}

TEST (ArticulationExpansion, EmptyArticulationListProducesNoCells)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    schemas::MeasurementDefaults defaults;
    defaults.velocities        = { 80 };
    defaults.repetitions       = 1;
    EXPECT_TRUE (expandArticulations ({}, defaults).empty());
}

TEST (ArticulationExpansion, PerArticulationOverridesBeatProjectDefaults)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    auto art = makeArticulation ("sustain", schemas::ArticulationType::Sustain);
    art.velocitiesOverride        = std::vector<int> { 90 };  // override defaults velocities
    art.repetitionsOverride       = 4;
    art.warmupRepetitionsOverride = 0;

    schemas::MeasurementDefaults defaults;
    defaults.velocities        = { 60, 80, 100 };
    defaults.repetitions       = 2;
    defaults.warmupRepetitions = 1;

    const auto cells = expandArticulations ({ art }, defaults);
    // 3 notes × 1 velocity × (0 warmup + 4 reps) = 12 cells, all velocity 90
    ASSERT_EQ (cells.size(), 12u);
    for (const auto& c : cells)
    {
        EXPECT_EQ (c.velocity, 90);
        EXPECT_FALSE (c.isWarmup);
    }
}

// ── Short strategy ───────────────────────────────────────────────────────────

TEST (ShortStrategy, PrepareSchedulesNoteOnAndOff)
{
    using namespace vstdelayest::measure;
    auto art  = makeArticulation ("sh", vstdelayest::schemas::ArticulationType::Short);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "sh";
    cell.midiNote         = 60;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Short);
    const auto out = strat->prepare (cell, cfg);

    EXPECT_GT (out.measurementNoteOnSample,  0);
    EXPECT_GT (out.totalSamples,             out.measurementNoteOnSample);

    int onCount = 0, offCount = 0;
    for (const auto m : out.midi)
    {
        if (m.getMessage().isNoteOn())  ++onCount;
        if (m.getMessage().isNoteOff()) ++offCount;
    }
    EXPECT_EQ (onCount,  1);
    EXPECT_EQ (offCount, 1);
}

TEST (ShortStrategy, ExtractsTimeToPeakOnExponentialAttack)
{
    using namespace vstdelayest::measure;
    auto art  = makeArticulation ("sh", vstdelayest::schemas::ArticulationType::Short);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "sh";
    cell.midiNote         = 60;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Short);
    const auto prepared = strat->prepare (cell, cfg);

    // Peak ~25 ms after note-on.
    const int attackStart = prepared.measurementNoteOnSample;
    auto audio = makeExponentialAttack (prepared.totalSamples, attackStart, 0.7f);

    const auto m = strat->extract (audio, prepared, cfg);
    ASSERT_TRUE (m.timeToPeakMs.has_value());
    EXPECT_GT (*m.timeToPeakMs, 5.0);    // not at note-on itself
    EXPECT_LT (*m.timeToPeakMs, 80.0);   // bounded by the synthesis envelope

    ASSERT_TRUE (m.timeToThresholdMs.has_value());
    EXPECT_GE (*m.timeToThresholdMs, 0.0);
}

// ── Sustain strategy ─────────────────────────────────────────────────────────

TEST (SustainStrategy, ExtractsSustainAndAttackOnStep)
{
    using namespace vstdelayest::measure;
    auto art  = makeArticulation ("sus", vstdelayest::schemas::ArticulationType::Sustain);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "sus";
    cell.midiNote         = 60;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Sustain);
    const auto prepared = strat->prepare (cell, cfg);

    // 30 ms attack ramp, hold to noteOff, then silence.
    const int attackSamples = (kSampleRate * 30) / 1'000;
    auto audio = makeStepSustain (prepared.totalSamples,
                                    prepared.measurementNoteOnSample,
                                    attackSamples,
                                    prepared.measurementNoteOffSample,
                                    0.5f);

    const auto m = strat->extract (audio, prepared, cfg);

    ASSERT_TRUE (m.sustainLevelDbfs.has_value());
    EXPECT_NEAR (*m.sustainLevelDbfs, -6.0206f, 0.5f);  // 0.5 linear

    ASSERT_TRUE (m.timeToNinetyPctSustainMs.has_value());
    EXPECT_GE (*m.timeToNinetyPctSustainMs, 25.0);
    EXPECT_LE (*m.timeToNinetyPctSustainMs, 80.0);

    ASSERT_TRUE (m.timeToThresholdMs.has_value());
    EXPECT_GE (*m.timeToThresholdMs, 0.0);

    // Release window after note-off should reach silence quickly.
    ASSERT_TRUE (m.timeToSilenceMs.has_value());
    EXPECT_LE (*m.timeToSilenceMs, 100.0);
}

// ── Legato strategy ──────────────────────────────────────────────────────────

TEST (LegatoStrategy, PrepareSchedulesTwoNotes)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("leg", vstdelayest::schemas::ArticulationType::Legato);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "leg";
    cell.midiNote         = 67;       // G4
    cell.previousNote     = 60;       // C4
    cell.direction        = vstdelayest::schemas::LegatoDirection::Up;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Legato);
    const auto prepared = strat->prepare (cell, cfg);

    int onCount = 0, offCount = 0;
    for (const auto m : prepared.midi)
    {
        if (m.getMessage().isNoteOn())  ++onCount;
        if (m.getMessage().isNoteOff()) ++offCount;
    }
    EXPECT_EQ (onCount,  2);
    EXPECT_EQ (offCount, 2);
    EXPECT_EQ (prepared.targetMidiNote, 67);
    EXPECT_GT (prepared.measurementNoteOnSample, 0);
}

TEST (LegatoStrategy, DetectsPitchArrivalAfterTransition)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("leg", vstdelayest::schemas::ArticulationType::Legato);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "leg";
    cell.midiNote         = 69;       // A4 (440 Hz)
    cell.previousNote     = 60;       // C4 (~261.6 Hz)
    cell.direction        = vstdelayest::schemas::LegatoDirection::Up;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Legato);
    const auto prepared = strat->prepare (cell, cfg);

    auto audio = makePitchSwitch (prepared.totalSamples,
                                    prepared.measurementNoteOnSample,
                                    261.6256, 440.0);

    const auto m = strat->extract (audio, prepared, cfg);
    ASSERT_TRUE (m.timeToPitchArrivalMs.has_value());
    // The switch is instantaneous, so arrival should be small (< 100 ms);
    // YIN's window centring puts the first detected frame partway in.
    EXPECT_GT (*m.timeToPitchArrivalMs, 0.0);
    EXPECT_LT (*m.timeToPitchArrivalMs, 200.0);
}

TEST (LegatoStrategy, ExtractsNote1AttackAndNote2TransitionIndependently)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("leg", vstdelayest::schemas::ArticulationType::Legato);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "leg";
    cell.midiNote         = 69;       // A4 (440 Hz)
    cell.previousNote     = 60;       // C4 (~261.6 Hz)
    cell.direction        = vstdelayest::schemas::LegatoDirection::Up;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Legato);
    const auto prepared = strat->prepare (cell, cfg);
    EXPECT_GT (prepared.note1OnSample, 0);
    EXPECT_GT (prepared.measurementNoteOnSample, prepared.note1OnSample);

    // Synthesize a clean Note 1 (261.6 Hz) starting 60 ms after note1OnSample
    // with a 40 ms linear ramp, then switching to Note 2 (440 Hz) 120 ms after
    // measurementNoteOnSample.
    juce::AudioBuffer<float> audio (2, prepared.totalSamples);
    audio.clear();
    const int n1Start    = prepared.note1OnSample + (kSampleRate * 60) / 1'000;
    const int n1RampLen  = (kSampleRate * 40) / 1'000;
    const int n2Switch   = prepared.measurementNoteOnSample + (kSampleRate * 120) / 1'000;
    double phase = 0.0;
    for (int i = n1Start; i < prepared.measurementNoteOffSample && i < prepared.totalSamples; ++i)
    {
        const double freq = (i < n2Switch) ? 261.6256 : 440.0;
        const float env   = (i < n1Start + n1RampLen)
                                ? static_cast<float> (i - n1Start) / static_cast<float> (n1RampLen)
                                : 1.0f;
        const float s = 0.5f * env * static_cast<float> (std::sin (phase));
        phase += 2.0 * juce::MathConstants<double>::pi * freq / kSampleRate;
        audio.setSample (0, i, s);
        audio.setSample (1, i, s);
    }

    const auto m = strat->extract (audio, prepared, cfg);
    // Note 1 attack detectors (Sustain family) populated and near ~60-100 ms
    ASSERT_FALSE (m.sustainOnsetMsByDetector.empty());
    ASSERT_TRUE (m.sustainOnsetMsByDetector.count ("perceptual_attack_time") > 0);
    const double atkMs = m.sustainOnsetMsByDetector.at ("perceptual_attack_time");
    EXPECT_GE (atkMs, 40.0);
    EXPECT_LE (atkMs, 150.0);

    // Note 2 transition detectors (Legato family) populated and near ~120 ms
    ASSERT_FALSE (m.legatoOnsetMsByDetector.empty());
    ASSERT_TRUE (m.legatoOnsetMsByDetector.count ("targeted_spectral_flux") > 0);
    const double trMs = m.legatoOnsetMsByDetector.at ("targeted_spectral_flux");
    EXPECT_GE (trMs, 80.0);
    EXPECT_LE (trMs, 200.0);
}

TEST (Strategies, FactoryReturnsCorrectTypes)
{
    using namespace vstdelayest::measure;
    using vstdelayest::schemas::ArticulationType;
    EXPECT_NE (makeStrategy (ArticulationType::Short).get(),     nullptr);
    EXPECT_NE (makeStrategy (ArticulationType::Sustain).get(),   nullptr);
    EXPECT_NE (makeStrategy (ArticulationType::Legato).get(),    nullptr);
    EXPECT_NE (makeStrategy (ArticulationType::FromPrefix).get(), nullptr);
}

// ── PDC compensation ─────────────────────────────────────────────────────────

TEST (ShortStrategy, CompensatesPositivePdc)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("sh", vstdelayest::schemas::ArticulationType::Short);
    // 200 ms PDC (> kPreRollMs = 100 ms) to verify both the sign and that
    // totalSamples accommodates the PDC-delayed audio.
    constexpr int kPdcMs     = 200;
    constexpr int kDelayMs   = 10;
    const int pdcSamples     = (kSampleRate * kPdcMs) / 1'000;
    const int delaySamples   = (kSampleRate * kDelayMs) / 1'000;
    StrategyConfig cfg { art, kSampleRate, pdcSamples };

    Cell cell;
    cell.articulationName = "sh";
    cell.midiNote         = 60;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Short);
    const auto prepared = strat->prepare (cell, cfg);

    // Raw audio from a plugin with `pdcSamples` latency plus `kDelayMs` of
    // instrument attack delay places the impulse at noteOn + pdc + delay.
    const int impulseIdx = prepared.measurementNoteOnSample + pdcSamples + delaySamples;
    ASSERT_LT (impulseIdx, prepared.totalSamples);

    juce::AudioBuffer<float> audio (1, prepared.totalSamples);
    audio.clear();
    audio.setSample (0, impulseIdx, 0.9f);

    const auto m = strat->extract (audio, prepared, cfg);
    ASSERT_TRUE (m.timeToPeakMs.has_value());
    EXPECT_NEAR (*m.timeToPeakMs, static_cast<double> (kDelayMs), 0.1);

    ASSERT_TRUE (m.timeToThresholdMs.has_value());
    EXPECT_NEAR (*m.timeToThresholdMs, static_cast<double> (kDelayMs), 0.1);

    // Every detector that fires should report ~10 ms, not 10 + 2*200 = 410 ms.
    ASSERT_TRUE (m.onsetMsByDetector.count ("peak_relative") > 0);
    EXPECT_NEAR (m.onsetMsByDetector.at ("peak_relative"), static_cast<double> (kDelayMs), 2.0);
    ASSERT_TRUE (m.onsetMsByDetector.count ("absolute_threshold") > 0);
    EXPECT_NEAR (m.onsetMsByDetector.at ("absolute_threshold"), static_cast<double> (kDelayMs), 3.0);
}

TEST (SustainStrategy, CompensatesPositivePdc)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("sus", vstdelayest::schemas::ArticulationType::Sustain);
    constexpr int kPdcMs   = 200;
    constexpr int kDelayMs = 10;
    const int pdcSamples   = (kSampleRate * kPdcMs) / 1'000;
    const int delaySamples = (kSampleRate * kDelayMs) / 1'000;
    StrategyConfig cfg { art, kSampleRate, pdcSamples };

    Cell cell;
    cell.articulationName = "sus";
    cell.midiNote         = 60;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Sustain);
    const auto prepared = strat->prepare (cell, cfg);

    // 20 ms ramp starting at noteOn + pdc + 10 ms, dropping to silence at noteOff + pdc.
    const int attackSamples = (kSampleRate * 20) / 1'000;
    auto audio = makeStepSustain (prepared.totalSamples,
                                    prepared.measurementNoteOnSample + pdcSamples + delaySamples,
                                    attackSamples,
                                    prepared.measurementNoteOffSample + pdcSamples,
                                    0.5f);

    const auto m = strat->extract (audio, prepared, cfg);
    ASSERT_TRUE (m.timeToThresholdMs.has_value());
    EXPECT_NEAR (*m.timeToThresholdMs, static_cast<double> (kDelayMs), 1.5);

    ASSERT_TRUE (m.timeToNinetyPctSustainMs.has_value());
    EXPECT_GE (*m.timeToNinetyPctSustainMs, 25.0);
    EXPECT_LE (*m.timeToNinetyPctSustainMs, 50.0);

    ASSERT_TRUE (m.timeToSilenceMs.has_value());
    EXPECT_LE (*m.timeToSilenceMs, 100.0);
}

TEST (LegatoStrategy, CompensatesPositivePdc)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("leg", vstdelayest::schemas::ArticulationType::Legato);
    constexpr int kPdcMs   = 200;
    constexpr int kDelayMs = 10;
    const int pdcSamples   = (kSampleRate * kPdcMs) / 1'000;
    const int delaySamples = (kSampleRate * kDelayMs) / 1'000;
    StrategyConfig cfg { art, kSampleRate, pdcSamples };

    Cell cell;
    cell.articulationName = "leg";
    cell.midiNote         = 69;  // A4 (440 Hz)
    cell.previousNote     = 60;  // C4 (~261.6 Hz)
    cell.direction        = vstdelayest::schemas::LegatoDirection::Up;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Legato);
    const auto prepared = strat->prepare (cell, cfg);

    auto audio = makePitchSwitch (prepared.totalSamples,
                                    prepared.measurementNoteOnSample + pdcSamples + delaySamples,
                                    261.6256, 440.0);

    const auto m = strat->extract (audio, prepared, cfg);
    ASSERT_TRUE (m.timeToPitchArrivalMs.has_value());
    // Instantaneous switch 10 ms after PDC-compensated note-2: arrival should
    // land well below 150 ms (not ~410 ms as with an inverted PDC sign).
    EXPECT_GT (*m.timeToPitchArrivalMs, 0.0);
    EXPECT_LT (*m.timeToPitchArrivalMs, 150.0);
}

// ── MidiBuilders::appendPrefix ───────────────────────────────────────────────

TEST (MidiBuilders, AppendPrefixEmitsResetCcsBeforePrefixEvents)
{
    using namespace vstdelayest::measure;
    using namespace vstdelayest::schemas;

    Articulation art;
    art.name = "ks";
    art.resetCcs = {
        ResetCc { 64, 0,   "sustain pedal off" },
        ResetCc { 11, 127, "expression full" }
    };
    art.prefix.events = {
        CcEvent            { 2, 1, 80,        "" },
        NoteEvent          { 1, 24, 100, 50,  "" },
        ProgramChangeEvent { 3, 7,            "" }
    };
    art.prefix.settleMs = 200;

    juce::MidiBuffer midi;
    constexpr int kStartSample = 480;
    const int afterPrefix = appendPrefix (midi, art, kStartSample, kSampleRate);

    // NoteEvent lasts 50 ms = 2400 samples, then 200 ms = 9600 samples settle.
    EXPECT_EQ (afterPrefix, kStartSample + 2'400 + 9'600);

    std::vector<std::pair<int, juce::MidiMessage>> events;
    for (const auto m : midi)
        events.emplace_back (m.samplePosition, m.getMessage());

    // 2 reset CCs + 1 prefix CC + 1 note-on + 1 program change at kStartSample,
    // plus 1 note-off at kStartSample + 2400.
    ASSERT_EQ (events.size(), 6u);

    // Reset CCs come first, on channel 1, at kStartSample.
    EXPECT_EQ (events[0].first, kStartSample);
    EXPECT_TRUE (events[0].second.isController());
    EXPECT_EQ (events[0].second.getChannel(), 1);
    EXPECT_EQ (events[0].second.getControllerNumber(), 64);
    EXPECT_EQ (events[0].second.getControllerValue(), 0);

    EXPECT_EQ (events[1].first, kStartSample);
    EXPECT_TRUE (events[1].second.isController());
    EXPECT_EQ (events[1].second.getChannel(), 1);
    EXPECT_EQ (events[1].second.getControllerNumber(), 11);
    EXPECT_EQ (events[1].second.getControllerValue(), 127);

    // Prefix events follow in order.
    EXPECT_EQ (events[2].first, kStartSample);
    EXPECT_TRUE (events[2].second.isController());
    EXPECT_EQ (events[2].second.getChannel(), 2);
    EXPECT_EQ (events[2].second.getControllerNumber(), 1);
    EXPECT_EQ (events[2].second.getControllerValue(), 80);

    EXPECT_EQ (events[3].first, kStartSample);
    EXPECT_TRUE (events[3].second.isNoteOn());
    EXPECT_EQ (events[3].second.getNoteNumber(), 24);

    EXPECT_EQ (events[4].first, kStartSample);
    EXPECT_TRUE (events[4].second.isProgramChange());
    EXPECT_EQ (events[4].second.getChannel(), 3);
    EXPECT_EQ (events[4].second.getProgramChangeNumber(), 7);

    EXPECT_EQ (events[5].first, kStartSample + 2'400);
    EXPECT_TRUE (events[5].second.isNoteOff());
    EXPECT_EQ (events[5].second.getNoteNumber(), 24);
}

TEST (MidiBuilders, AppendPrefixWithOnlyResetCcsStillHonoursSettleMs)
{
    using namespace vstdelayest::measure;
    using namespace vstdelayest::schemas;

    Articulation art;
    art.name = "reset-only";
    art.resetCcs = { ResetCc { 64, 0, "" } };
    art.prefix.settleMs = 100;

    juce::MidiBuffer midi;
    const int afterPrefix = appendPrefix (midi, art, 0, kSampleRate);
    EXPECT_EQ (afterPrefix, 4'800);

    int ccCount = 0;
    for (const auto m : midi)
    {
        EXPECT_TRUE (m.getMessage().isController());
        EXPECT_EQ (m.getMessage().getChannel(), 1);
        EXPECT_EQ (m.getMessage().getControllerNumber(), 64);
        EXPECT_EQ (m.getMessage().getControllerValue(), 0);
        ++ccCount;
    }
    EXPECT_EQ (ccCount, 1);
}

// ── Proposal 3.5: Plateau-based dynamic sustain windowing ────────────────────

namespace
{

juce::AudioBuffer<float> makeArchetypeBuffer (int totalSamples,
                                              int noteOnSample,
                                              int noteOffSample,
                                              const std::function<float (double secSinceNoteOn)>& envFn)
{
    juce::AudioBuffer<float> b (1, totalSamples);
    b.clear();
    auto* d = b.getWritePointer (0);
    double phase = 0.0;
    for (int i = noteOnSample; i < noteOffSample && i < totalSamples; ++i)
    {
        const double sec = static_cast<double> (i - noteOnSample) / static_cast<double> (kSampleRate);
        const float  env = envFn (sec);
        // Use a 440 Hz sine scaled by sqrt(2) so RMS equals `env`.
        phase += 2.0 * std::numbers::pi * 440.0 / static_cast<double> (kSampleRate);
        d[i] = env * std::sqrt (2.0f) * static_cast<float> (std::sin (phase));
    }
    return b;
}

}  // namespace

TEST (SustainPlateau, ClassicFlatSustainMatchesTargetLevel)
{
    using namespace vstdelayest::measure;
    const int noteOn  = (kSampleRate * 100) / 1'000;
    const int noteOff = noteOn + (kSampleRate * 2'700) / 1'000;
    const int total   = noteOff + (kSampleRate * 300) / 1'000;
    const float level = std::pow (10.0f, -12.0f / 20.0f);  // -12 dBFS RMS

    // 200 ms linear attack -> flat -12 dBFS hold for 2.5 s.
    const auto buf = makeArchetypeBuffer (total, noteOn, noteOff, [level] (double sec) -> float
    {
        if (sec < 0.200)
            return level * static_cast<float> (sec / 0.200);
        return level;
    });

    const float plateauDb = findSustainPlateauDbfs (buf, noteOn, noteOff, kSampleRate);
    EXPECT_NEAR (plateauDb, -12.0f, 0.15f);
}

TEST (SustainPlateau, SlowSwellFindsPostSwellPlateau)
{
    using namespace vstdelayest::measure;
    const int noteOn  = (kSampleRate * 100) / 1'000;
    const int noteOff = noteOn + (kSampleRate * 2'800) / 1'000;
    const int total   = noteOff + (kSampleRate * 300) / 1'000;
    const float level = std::pow (10.0f, -12.0f / 20.0f);  // -12 dBFS RMS

    // 1500 ms slow swell -> flat -12 dBFS from 1500..2800 ms.
    const auto buf = makeArchetypeBuffer (total, noteOn, noteOff, [level] (double sec) -> float
    {
        if (sec < 1.500)
            return level * static_cast<float> (sec / 1.500);
        return level;
    });

    const auto plateau = findSustainPlateau (buf, noteOn, noteOff, kSampleRate);
    EXPECT_NEAR (plateau.levelDbfs, -12.0f, 0.15f);
    // Discovered plateau must start at or after the swell finishes (~1500 ms).
    EXPECT_GE (plateau.startSample, noteOn + (kSampleRate * 1'400) / 1'000);
}

TEST (SustainPlateau, DecayingPianoSustainPicksPostAttackBodyNotLateTail)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("piano", vstdelayest::schemas::ArticulationType::Sustain);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "piano";
    cell.midiNote         = 60;
    cell.velocity         = 100;

    auto strat          = makeStrategy (vstdelayest::schemas::ArticulationType::Sustain);
    const auto prepared = strat->prepare (cell, cfg);

    // 20 ms attack -> exponential decay from -12 dBFS down to -30 dBFS over 2.5 s.
    const float peakLin = std::pow (10.0f, -12.0f / 20.0f);
    const auto buf = makeArchetypeBuffer (
        prepared.totalSamples,
        prepared.measurementNoteOnSample,
        prepared.measurementNoteOffSample,
        [peakLin] (double sec) -> float
        {
            if (sec < 0.020)
                return peakLin * static_cast<float> (sec / 0.020);
            const double decayDb = -18.0 * ((sec - 0.020) / 2.5);
            return peakLin * std::pow (10.0f, static_cast<float> (decayDb) / 20.0f);
        });

    const float plateauDb = findSustainPlateauDbfs (
        buf, prepared.measurementNoteOnSample, prepared.measurementNoteOffSample, kSampleRate);

    // High-energy post-attack 500 ms window sits around -13..-14 dBFS
    // (old hardcoded 1500..2500 ms window would have returned ~ -26 dBFS!).
    EXPECT_GT (plateauDb, -15.5f);
    EXPECT_LT (plateauDb, -12.0f);

    // End-to-end SustainStrategy::extract + PercentOfSustain should fire promptly
    // near the 20 ms attack (not at 0 ms noise and not missing).
    const auto m = strat->extract (buf, prepared, cfg);
    ASSERT_TRUE (m.sustainLevelDbfs.has_value());
    EXPECT_NEAR (*m.sustainLevelDbfs, plateauDb, 0.05f);
    ASSERT_TRUE (m.sustainOnsetMsByDetector.count ("percent_of_sustain") > 0);
    const double pctOnsetMs = m.sustainOnsetMsByDetector.at ("percent_of_sustain");
    EXPECT_GE (pctOnsetMs, 5.0);
    EXPECT_LE (pctOnsetMs, 40.0);
}

TEST (SustainPlateau, ShortenedTrimmedBufferReturnsCleanLevel)
{
    using namespace vstdelayest::measure;
    const float level = std::pow (10.0f, -12.0f / 20.0f);

    // Case 1: 900 ms buffer (< 1500 ms old hardcoded start).
    {
        const int noteOn  = (kSampleRate * 100) / 1'000;
        const int noteOff = noteOn + (kSampleRate * 800) / 1'000;
        const auto buf = makeArchetypeBuffer (noteOff, noteOn, noteOff, [level] (double sec) -> float
        {
            return (sec < 0.050) ? level * static_cast<float> (sec / 0.050) : level;
        });
        const float db = findSustainPlateauDbfs (buf, noteOn, noteOff, kSampleRate);
        EXPECT_NEAR (db, -12.0f, 0.2f);
    }

    // Case 2: Very short 300 ms buffer (< 500 ms plateau window).
    {
        const int noteOn  = (kSampleRate * 50) / 1'000;
        const int noteOff = noteOn + (kSampleRate * 300) / 1'000;
        const auto buf = makeArchetypeBuffer (noteOff, noteOn, noteOff, [level] (double) -> float
        {
            return level;
        });
        const float db = findSustainPlateauDbfs (buf, noteOn, noteOff, kSampleRate);
        EXPECT_NEAR (db, -12.0f, 0.2f);
    }
}

// ── Proposal 3.8: Pitch health check & dynamic CC1/CC11 hairpin ramps ────────

TEST (SustainStrategy, PostAttackPitchConfidenceHighOnCleanToneAndLowOnDetunedEnsemble)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("sus-pitch", vstdelayest::schemas::ArticulationType::Sustain);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "sus-pitch";
    cell.midiNote         = 69;  // A4 (440 Hz)
    cell.velocity         = 100;

    auto strat          = makeStrategy (vstdelayest::schemas::ArticulationType::Sustain);
    const auto prepared = strat->prepare (cell, cfg);

    // 1. Clean harmonic 440 Hz tone -> YIN confidence well above 0.85.
    const auto cleanBuf = makeArchetypeBuffer (
        prepared.totalSamples,
        prepared.measurementNoteOnSample,
        prepared.measurementNoteOffSample,
        [] (double) -> float { return 0.35f; });
    const auto cleanMetrics = strat->extract (cleanBuf, prepared, cfg);
    ASSERT_TRUE (cleanMetrics.postAttackPitchConfidence.has_value());
    EXPECT_GT (*cleanMetrics.postAttackPitchConfidence, 0.85);

    // 2. Detuned / noisy ensemble patch (inharmonic cluster + broadband noise) -> YIN confidence < 0.65.
    juce::AudioBuffer<float> noisyBuf (1, prepared.totalSamples);
    noisyBuf.clear();
    auto* d = noisyBuf.getWritePointer (0);
    std::uint32_t rng = 0x12345678u;
    for (int i = prepared.measurementNoteOnSample;
         i < prepared.measurementNoteOffSample && i < prepared.totalSamples; ++i)
    {
        // Xorshift32 deterministic noise mixed with detuned cluster.
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        const float white = (static_cast<float> (rng & 0xFFFFu) / 32768.0f) - 1.0f;
        const double t = static_cast<double> (i) / static_cast<double> (kSampleRate);
        const float cluster = 0.08f * static_cast<float> (std::sin (2.0 * std::numbers::pi * 412.0 * t))
                            + 0.08f * static_cast<float> (std::sin (2.0 * std::numbers::pi * 440.0 * t))
                            + 0.08f * static_cast<float> (std::sin (2.0 * std::numbers::pi * 471.0 * t));
        d[i] = cluster + 0.35f * white;
    }
    const auto noisyMetrics = strat->extract (noisyBuf, prepared, cfg);
    ASSERT_TRUE (noisyMetrics.postAttackPitchConfidence.has_value());
    EXPECT_LT (*noisyMetrics.postAttackPitchConfidence, 0.65);
}

TEST (LegatoStrategy, PostAttackPitchConfidenceHighOnCleanToneAndLowOnDetunedEnsemble)
{
    using namespace vstdelayest::measure;
    auto art = makeArticulation ("leg-pitch", vstdelayest::schemas::ArticulationType::Legato);
    StrategyConfig cfg { art, kSampleRate, /*pdc*/ 0 };

    Cell cell;
    cell.articulationName = "leg-pitch";
    cell.midiNote         = 69;  // A4
    cell.previousNote     = 60;  // C4
    cell.direction        = vstdelayest::schemas::LegatoDirection::Up;
    cell.velocity         = 100;

    auto strat          = makeStrategy (vstdelayest::schemas::ArticulationType::Legato);
    const auto prepared = strat->prepare (cell, cfg);

    const auto cleanBuf = makePitchSwitch (
        prepared.totalSamples, prepared.measurementNoteOnSample + 480, 261.6256, 440.0);
    const auto cleanMetrics = strat->extract (cleanBuf, prepared, cfg);
    ASSERT_TRUE (cleanMetrics.postAttackPitchConfidence.has_value());
    EXPECT_GT (*cleanMetrics.postAttackPitchConfidence, 0.85);

    // Noisy/detuned note 2 -> low confidence.
    juce::AudioBuffer<float> noisyBuf (1, prepared.totalSamples);
    noisyBuf.clear();
    auto* d = noisyBuf.getWritePointer (0);
    std::uint32_t rng = 0x87654321u;
    for (int i = prepared.measurementNoteOnSample;
         i < prepared.measurementNoteOffSample && i < prepared.totalSamples; ++i)
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        const float white = (static_cast<float> (rng & 0xFFFFu) / 32768.0f) - 1.0f;
        d[i] = 0.4f * white;
    }
    const auto noisyMetrics = strat->extract (noisyBuf, prepared, cfg);
    ASSERT_TRUE (noisyMetrics.postAttackPitchConfidence.has_value());
    EXPECT_LT (*noisyMetrics.postAttackPitchConfidence, 0.65);
}

TEST (SustainStrategy, CcRampEmitsMonotonicUpAndHairpinDownClamped)
{
    using namespace vstdelayest::measure;

    Cell cell;
    cell.articulationName = "sus-ramp";
    cell.midiNote         = 60;
    cell.velocity         = 100;

    auto strat = makeStrategy (vstdelayest::schemas::ArticulationType::Sustain);

    // 1. Without ccRamp: zero CC events emitted by SustainStrategy::prepare.
    {
        auto art = makeArticulation ("sus-static", vstdelayest::schemas::ArticulationType::Sustain);
        StrategyConfig cfg { art, kSampleRate, 0 };
        const auto prepared = strat->prepare (cell, cfg);
        int ccCount = 0;
        for (const auto ev : prepared.midi)
            if (ev.getMessage().isController())
                ++ccCount;
        EXPECT_EQ (ccCount, 0);
    }

    // 2. Ramp-up + hairpin-down with out-of-range values clamped to [0, 127].
    {
        auto art = makeArticulation ("sus-ramp", vstdelayest::schemas::ArticulationType::Sustain);
        vstdelayest::schemas::CcRampConfig ramp;
        ramp.ccNumber   = 11;
        ramp.startValue = -10;   // clamps to 0
        ramp.peakValue  = 150;   // clamps to 127
        ramp.rampUpMs   = 500;
        ramp.rampDownMs = 400;
        art.ccRamp      = ramp;

        StrategyConfig cfg { art, kSampleRate, 0 };
        const auto prepared = strat->prepare (cell, cfg);

        const int peakSample = prepared.measurementNoteOnSample + (kSampleRate * 500) / 1'000;
        const int endSample  = prepared.measurementNoteOnSample + (kSampleRate * 900) / 1'000;

        std::vector<std::pair<int, int>> ccEvents;
        for (const auto ev : prepared.midi)
        {
            const auto msg = ev.getMessage();
            if (msg.isController())
            {
                EXPECT_EQ (msg.getControllerNumber(), 11);
                EXPECT_GE (msg.getControllerValue(), 0);
                EXPECT_LE (msg.getControllerValue(), 127);
                ccEvents.emplace_back (ev.samplePosition, msg.getControllerValue());
            }
        }

        ASSERT_GE (ccEvents.size(), 10u);
        EXPECT_EQ (ccEvents.front().first,  prepared.measurementNoteOnSample);
        EXPECT_EQ (ccEvents.front().second, 0);
        EXPECT_EQ (ccEvents.back().first,   endSample);
        EXPECT_EQ (ccEvents.back().second,  0);

        // Verify monotonic rise up to peakSample and monotonic fall after peakSample.
        bool reachedPeak = false;
        int prevVal = -1;
        for (const auto& [sample, val] : ccEvents)
        {
            if (sample <= peakSample)
            {
                if (prevVal >= 0)
                    EXPECT_GE (val, prevVal);
                if (val == 127)
                    reachedPeak = true;
            }
            else
            {
                EXPECT_LE (val, prevVal);
            }
            prevVal = val;
        }
        EXPECT_TRUE (reachedPeak);
    }
}

TEST (TrillStrategy, PressesTwoNotesFifteenMsApartAndHoldsBoth)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    schemas::Articulation art;
    art.name  = "Trill";
    art.type  = schemas::ArticulationType::Trill;
    art.range = schemas::PlayableRange { 72, 74, 2 };  // C5..D5
    schemas::LegatoConfig lc;
    lc.holdFirstMs = 15;
    lc.intervals   = { 2 };
    lc.directions  = { schemas::LegatoDirection::Up };
    art.legato     = lc;

    schemas::MeasurementDefaults defs;
    defs.velocities        = { 80 };
    defs.cc1Values         = { 80 };
    defs.cc11Values        = { 127 };
    defs.repetitions       = 1;
    defs.warmupRepetitions = 0;

    const auto cells = expandArticulations ({ art }, defs);
    ASSERT_EQ (cells.size(), 1u);
    EXPECT_EQ (cells[0].previousNote, 72);  // C5
    EXPECT_EQ (cells[0].midiNote,     74);  // D5

    StrategyConfig cfg;
    cfg.sampleRate   = 48'000;
    cfg.articulation = art;

    const auto strat    = makeStrategy (art.type);
    const auto prepared = strat->prepare (cells[0], cfg);

    int note1On = -1, note2On = -1, note1Off = -1, note2Off = -1;
    for (const auto ev : prepared.midi)
    {
        const auto m = ev.getMessage();
        if (m.isNoteOn() && m.getNoteNumber() == 72)  note1On  = ev.samplePosition;
        if (m.isNoteOn() && m.getNoteNumber() == 74)  note2On  = ev.samplePosition;
        if (m.isNoteOff() && m.getNoteNumber() == 72) note1Off = ev.samplePosition;
        if (m.isNoteOff() && m.getNoteNumber() == 74) note2Off = ev.samplePosition;
    }

    ASSERT_GE (note1On, 0);
    ASSERT_GE (note2On, 0);
    EXPECT_EQ (note1On, prepared.measurementNoteOnSample);
    EXPECT_EQ (note2On - note1On, (15 * 48'000) / 1000);  // 15 ms apart
    EXPECT_GT (note1Off, note2On);
    EXPECT_EQ (note1Off, note2Off);
}

TEST (LegatoStrategy, HoldsNote1OverlapLongEnoughForSlowScriptedLegato)
{
    using namespace vstdelayest;
    using namespace vstdelayest::measure;

    auto art = makeArticulation ("Legato Expressive", schemas::ArticulationType::Legato);
    art.legato->holdFirstMs  = 1'000;
    art.legato->holdSecondMs = 1'000;

    Cell cell;
    cell.articulationName = art.name;
    cell.previousNote     = 60;
    cell.midiNote         = 65;
    cell.velocity         = 32;

    StrategyConfig cfg;
    cfg.sampleRate   = kSampleRate;
    cfg.articulation = art;

    const auto strat    = makeStrategy (art.type);
    const auto prepared = strat->prepare (cell, cfg);

    int note1Off = -1, note2On = -1, note2Off = -1;
    for (const auto ev : prepared.midi)
    {
        const auto m = ev.getMessage();
        if (m.isNoteOff() && m.getNoteNumber() == 60) note1Off = ev.samplePosition;
        if (m.isNoteOn()  && m.getNoteNumber() == 65) note2On  = ev.samplePosition;
        if (m.isNoteOff() && m.getNoteNumber() == 65) note2Off = ev.samplePosition;
    }

    ASSERT_GE (note2On,  0);
    ASSERT_GE (note1Off, 0);
    ASSERT_GE (note2Off, 0);
    // Overlap must be >= 200 ms (well past CSW's ~57 ms pre-transition wait)
    // and strictly before Note 2 releases.
    const double overlapMs = (note1Off - note2On) * 1000.0 / kSampleRate;
    EXPECT_NEAR (overlapMs, 250.0, 1.0);
    EXPECT_LT (note1Off, note2Off);
}
