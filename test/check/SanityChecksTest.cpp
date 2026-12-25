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
// Tests for PrefixCheck, RoundRobinCheck, and MetronomeCheck.
//
// Always-on tests exercise the argument-validation paths and basic shape
// assertions.  Integration tests (gated by VSTDELAYEST_TEST_PLUGIN) load a
// real plugin and verify: prefix-only render is silent for an empty prefix,
// metronome WAV has the expected number of beats, RR probe classifies a
// non-RR patch as None.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

#include <audio_plugin/check/MetronomeCheck.h>
#include <audio_plugin/check/PrefixCheck.h>
#include <audio_plugin/check/RoundRobinCheck.h>
#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/io/AudioIO.h>
#include <audio_plugin/schemas/Articulation.h>

namespace
{

juce::String getEnvPluginPath()
{
    if (const char* env = std::getenv ("VSTDELAYEST_TEST_PLUGIN"))
        return juce::String (juce::CharPointer_UTF8 (env));
    return {};
}

vstdelayest::schemas::Articulation makeSustain (int low, int high, int step)
{
    using namespace vstdelayest::schemas;
    Articulation a;
    a.name  = "sustain";
    a.type  = ArticulationType::Sustain;
    a.range = PlayableRange { low, high, step };
    return a;
}

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_check").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }

private:
    juce::File dir;
};

bool loadFirstPluginType (vstdelayest::hosting::HostedPluginManager& mgr,
                            const juce::String& path,
                            std::uint32_t&       outId,
                            juce::PluginDescription& outDesc)
{
    auto& fm = mgr.getFormatManager();
    juce::OwnedArray<juce::PluginDescription> descs;
    for (int i = 0; i < fm.getNumFormats(); ++i)
    {
        fm.getFormat (i)->findAllTypesForFile (descs, path);
        if (! descs.isEmpty()) break;
    }
    if (descs.isEmpty())
        return false;
    outDesc = *descs.getFirst();
    outId   = mgr.loadPlugin (outDesc);
    return outId != 0;
}

}  // namespace

// ── PrefixCheck always-on ────────────────────────────────────────────────────

TEST (PrefixCheck, ThrowsWhenPluginNotLoaded)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    EXPECT_THROW (check::PrefixCheck::run (mgr, /*id*/ 99u, makeSustain (60, 60, 1)),
                   std::runtime_error);
}

// ── RoundRobinCheck always-on ────────────────────────────────────────────────

TEST (RoundRobinCheck, RejectsMaxHitsBelowTwo)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    check::RoundRobinCheck::Options opts;
    opts.maxHits = 1;
    EXPECT_THROW (check::RoundRobinCheck::run (mgr, /*id*/ 1u, makeSustain (60, 60, 1),
                                                  60, 100, opts),
                   std::runtime_error);
}

TEST (RoundRobinCheck, ThrowsWhenPluginNotLoaded)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    EXPECT_THROW (check::RoundRobinCheck::run (mgr, /*id*/ 99u, makeSustain (60, 60, 1),
                                                  60, 100),
                   std::runtime_error);
}

// ── classifyHits — pure-function probe logic ──────────────────────────────────

namespace
{

/** Build a synthetic envelope of length @c len whose sample values are a
 *  scaled sine — different @c seed values produce envelopes with NCC well
 *  below 0.97.  Used to exercise the classifier without the hosting stack. */
std::vector<float> makeEnvelope (std::size_t len, int seed)
{
    std::vector<float> out (len);
    const double freq = 0.05 + 0.07 * seed;       // distinct per seed
    const double phase = 0.31 * seed;
    for (std::size_t i = 0; i < len; ++i)
        out[i] = static_cast<float> (0.5 + 0.5 * std::sin (freq * static_cast<double> (i) + phase));
    return out;
}

}  // namespace

TEST (RrProbe, StopsAfterThreeStrikesOnSingleVariantPatch)
{
    using namespace vstdelayest::check;
    const auto e = makeEnvelope (200, 0);
    // 4 hits of the same envelope: hit 1 = new variant, hits 2/3/4 = strikes,
    // and the loop should stop at the third strike (after hit 4).
    const std::vector<std::vector<float>> hits { e, e, e, e };
    const auto r = RoundRobinCheck::classifyHits (hits);
    EXPECT_EQ (r.variantCount, 1);
    EXPECT_EQ (r.strikes,      3);
    EXPECT_EQ (r.hitsProbed,   4);
    EXPECT_EQ (r.ordering,     RoundRobinCheck::Ordering::Cyclic);
    EXPECT_EQ (r.suggestedRepetitions, 1);
    EXPECT_EQ (r.verdict, RoundRobinCheck::Verdict::None);
}

TEST (RrProbe, TwoCyclicVariantsClassifyCorrectly)
{
    using namespace vstdelayest::check;
    const auto a = makeEnvelope (200, 0);
    const auto b = makeEnvelope (200, 1);
    // 6 hits of an alternating ABABAB cycle.  With the default
    // maxStrikes=4 the loop stops at hit 6 (= 4th strike).
    const std::vector<std::vector<float>> hits { a, b, a, b, a, b };
    const auto r = RoundRobinCheck::classifyHits (hits);
    EXPECT_EQ (r.variantCount, 2);
    EXPECT_EQ (r.strikes,      4);
    EXPECT_EQ (r.hitsProbed,   6);
    EXPECT_EQ (r.ordering,     RoundRobinCheck::Ordering::Cyclic);
    EXPECT_EQ (r.suggestedRepetitions, 2);
}

TEST (RrProbe, RandomOrderingDetected)
{
    using namespace vstdelayest::check;
    const auto a = makeEnvelope (200, 0);
    const auto b = makeEnvelope (200, 1);
    // Strike sequence breaks the cycle: cyclic would be a, b, a, b, ...
    // Here hit 4 is `b` (cycle expects `b`), hit 5 is `b` (cycle expects `a`)
    // — that mismatch flips the verdict to Random.
    const std::vector<std::vector<float>> hits { a, b, a, b, b };
    const auto r = RoundRobinCheck::classifyHits (hits);
    EXPECT_EQ (r.variantCount, 2);
    EXPECT_EQ (r.strikes,      3);
    EXPECT_EQ (r.ordering,     RoundRobinCheck::Ordering::Random);
    EXPECT_GE (r.suggestedRepetitions, 6);
}

TEST (RrProbe, AllUniqueIsInconclusive)
{
    using namespace vstdelayest::check;
    std::vector<std::vector<float>> hits;
    for (int s = 0; s < 12; ++s)
        hits.push_back (makeEnvelope (200, s));
    const auto r = RoundRobinCheck::classifyHits (hits);
    EXPECT_EQ (r.variantCount,         12);
    EXPECT_EQ (r.strikes,              0);
    EXPECT_TRUE (r.hitMaxWithoutStrike);
    EXPECT_EQ (r.ordering,             RoundRobinCheck::Ordering::Inconclusive);
}

TEST (RrProbe, OneStrikeOnlyIsInconclusive)
{
    using namespace vstdelayest::check;
    // 11 distinct envelopes + 1 strike on the last hit (matching variant 1).
    // Only 1 strike means we don't have enough data to commit to cyclic /
    // random — the classifier should hold its tongue.
    RoundRobinCheck::Options opts;
    opts.maxStrikes = 5;   // raise so we don't short-circuit early
    std::vector<std::vector<float>> hits;
    for (int s = 0; s < 11; ++s)
        hits.push_back (makeEnvelope (200, s));
    hits.push_back (makeEnvelope (200, 0));   // matches variant 1
    const auto r = RoundRobinCheck::classifyHits (hits, opts);
    EXPECT_EQ (r.variantCount, 11);
    EXPECT_EQ (r.strikes,      1);
    EXPECT_EQ (r.ordering,     RoundRobinCheck::Ordering::Inconclusive);
}

TEST (RrProbe, JitteredIdenticalEnvelopesRecognisedAsSingleVariant)
{
    using namespace vstdelayest::check;
    // Sharp percussive envelope (20 frames = 200 ms at 10 ms hop) starting at
    // frame 3, then shifted by +1, -1, +2, -2 frames across hits.
    auto makePercussiveEnv = [] (int onsetFrame)
    {
        std::vector<float> env (20, 0.0f);
        for (int i = onsetFrame; i < 20; ++i)
        {
            const double dt = static_cast<double> (i - onsetFrame);
            env[static_cast<std::size_t> (i)] = static_cast<float> (std::exp (-dt / 2.2));
        }
        return env;
    };

    const std::vector<std::vector<float>> hits {
        makePercussiveEnv (3),
        makePercussiveEnv (4),  // +1 frame
        makePercussiveEnv (2),  // -1 frame
        makePercussiveEnv (5),  // +2 frames
        makePercussiveEnv (1),  // -2 frames
    };

    // With default ±2 frame lag tolerance, all jittered hits collapse to 1 RR.
    const auto r = RoundRobinCheck::classifyHits (hits);
    EXPECT_EQ (r.variantCount,         1);
    EXPECT_EQ (r.verdict,              RoundRobinCheck::Verdict::None);
    EXPECT_EQ (r.suggestedRepetitions, 1);

    // Sanity check: disabling lag tolerance (0 frames) would have falsely
    // inflated the RR count on these exact jittered hits.
    RoundRobinCheck::Options zeroLagOpts;
    zeroLagOpts.envelopeMaxLagFrames = 0;
    const auto rZeroLag = RoundRobinCheck::classifyHits (hits, zeroLagOpts);
    EXPECT_GT (rZeroLag.variantCount, 1);
}

TEST (RrProbe, LegatoTransitionProbesNote2WindowWithOverlap)
{
    using namespace vstdelayest;

    // Mock plugin where Note-1 attacks cycle through 4 distinct harmonic
    // spectra while overlapping legato Note-2 transitions always render the
    // exact same 440 Hz tone.
    class MockLegatoRrPlugin final : public juce::AudioPluginInstance
    {
    public:
        MockLegatoRrPlugin()
            : juce::AudioPluginInstance (
                  BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true))
        {}

        const juce::String getName() const override { return "MockLegatoRr"; }
        void fillInPluginDescription (juce::PluginDescription& d) const override
        {
            d.name              = "MockLegatoRr";
            d.pluginFormatName  = "MockLegatoRrFmt";
            d.isInstrument      = true;
            d.numOutputChannels = 2;
        }
        void prepareToPlay (double sampleRate, int) override { sr = sampleRate > 0.0 ? sampleRate : 48'000.0; }
        void releaseResources() override {}

        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
        {
            buffer.clear();
            const int n = buffer.getNumSamples();
            auto it = midi.cbegin();
            for (int i = 0; i < n; ++i)
            {
                while (it != midi.cend() && (*it).samplePosition <= i)
                {
                    const auto msg = (*it).getMessage();
                    if (msg.isNoteOn())
                    {
                        const bool isLegato = (activeNotes > 0);
                        ++activeNotes;
                        if (isLegato)
                        {
                            freq  = 440.0;
                            phase = 0.0;
                            sawOverlappingNote2 = true;
                        }
                        else
                        {
                            static constexpr double kAtkFreqs[4] = { 220.0, 330.0, 550.0, 770.0 };
                            freq  = kAtkFreqs[attackCounter++ % 4];
                            phase = 0.0;
                        }
                    }
                    else if (msg.isNoteOff())
                    {
                        activeNotes = std::max (0, activeNotes - 1);
                    }
                    else if (msg.isAllNotesOff() || msg.isAllSoundOff())
                    {
                        activeNotes = 0;
                    }
                    ++it;
                }
                const float sample = (activeNotes > 0)
                                         ? static_cast<float> (0.4 * std::sin (phase))
                                         : 0.0f;
                phase += 2.0 * juce::MathConstants<double>::pi * freq / sr;
                for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                    buffer.getWritePointer (ch)[i] = sample;
            }
        }

        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return true; }
        bool producesMidi() const override { return false; }
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 1; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram (int) override {}
        const juce::String getProgramName (int) override { return {}; }
        void changeProgramName (int, const juce::String&) override {}
        void getStateInformation (juce::MemoryBlock&) override {}
        void setStateInformation (const void*, int) override {}

        bool sawOverlappingNote2 { false };

    private:
        double sr { 48'000.0 };
        double freq { 440.0 };
        double phase { 0.0 };
        int    activeNotes { 0 };
        int    attackCounter { 0 };
    };

    class MockLegatoRrFormat final : public juce::AudioPluginFormat
    {
    public:
        juce::String getName() const override { return "MockLegatoRrFmt"; }
        void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
        bool fileMightContainThisPluginType (const juce::String& s) override { return s.startsWith ("mock://"); }
        juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
        bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
        juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
        bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
        juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
        bool canScanForPlugins() const override { return false; }
        bool isTrivialToScan() const override { return true; }
        void createPluginInstance (const juce::PluginDescription&, double sr, int bs,
                                   PluginCreationCallback cb) override
        {
            auto p = std::make_unique<MockLegatoRrPlugin>();
            p->prepareToPlay (sr, bs);
            cb (std::move (p), {});
        }
        bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
    };

    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<MockLegatoRrFormat>());
    mgr.prepareToPlay (48'000.0, 256);

    juce::PluginDescription desc;
    desc.name              = "MockLegatoRr";
    desc.pluginFormatName  = "MockLegatoRrFmt";
    desc.fileOrIdentifier  = "mock://legatorr";
    desc.isInstrument      = true;
    desc.numOutputChannels = 2;

    const auto id = mgr.loadPlugin (desc);
    ASSERT_NE (id, 0u);

    schemas::Articulation art;
    art.name = "Perf Legato";
    art.type = schemas::ArticulationType::Legato;

    // 1. Attack probe sees 4 distinct variants
    check::RoundRobinCheck::Options atkOpts;
    atkOpts.blockSize         = 256;
    atkOpts.noteHoldMs        = 120;
    atkOpts.tailMs            = 50;
    atkOpts.compareWindowMs   = 120;
    atkOpts.warmupHits        = 0;
    const auto atkRes = check::RoundRobinCheck::run (mgr, id, art, 62, 100, atkOpts);
    EXPECT_EQ (atkRes.variantCount, 4);

    // 2. Legato-transition probe sends overlapping Note 1 -> Note 2 and sees 1 variant!
    check::RoundRobinCheck::Options trOpts = atkOpts;
    trOpts.legatoTransition  = true;
    trOpts.legatoHoldFirstMs = 150;
    const auto trRes = check::RoundRobinCheck::run (mgr, id, art, 62, 100, trOpts);
    EXPECT_EQ (trRes.variantCount, 1);
    EXPECT_EQ (trRes.suggestedRepetitions, 1);
    EXPECT_EQ (trRes.verdict, check::RoundRobinCheck::Verdict::None);

    auto* rawPlug = dynamic_cast<MockLegatoRrPlugin*> (mgr.getPluginInstance (id));
    ASSERT_NE (rawPlug, nullptr);
    EXPECT_TRUE (rawPlug->sawOverlappingNote2);

    mgr.unloadPlugin (id);
}

TEST (RrProbe, DistinctAttackShapesRemainSeparatedWithLagTolerance)
{
    using namespace vstdelayest::check;
    // Two distinct envelope shapes: sharp percussive decay vs slow swell.
    std::vector<float> fastDecay (20, 0.0f);
    std::vector<float> slowSwell (20, 0.0f);
    for (std::size_t i = 0; i < 20; ++i)
    {
        const double t = static_cast<double> (i);
        fastDecay[i] = static_cast<float> (std::exp (-t / 2.0));
        slowSwell[i] = static_cast<float> (t / 19.0);
    }

    const std::vector<std::vector<float>> hits {
        fastDecay, slowSwell, fastDecay, slowSwell, fastDecay, slowSwell
    };
    const auto r = RoundRobinCheck::classifyHits (hits);
    EXPECT_EQ (r.variantCount,         2);
    EXPECT_EQ (r.ordering,             RoundRobinCheck::Ordering::Cyclic);
    EXPECT_EQ (r.suggestedRepetitions, 2);
}

// ── Mock-plugin RoundRobinCheck tests (PDC, multi-out, jitter, distinct RRs) ─

namespace
{

struct MockHitSpec
{
    double freqHz        { 440.0 };
    double harmonic2Amp  { 0.0 };
    double harmonic3Amp  { 0.0 };
    double attackMs      { 2.0 };
    double decayMs       { 60.0 };
    int    jitterSamples { 0 };
};

/** Configurable synthetic AudioPluginInstance for RoundRobinCheck and
 *  PrefixCheck unit tests.  Supports arbitrary output channel count (writing
 *  audio only to channels 0..1), realistic PDC delay line + getLatencySamples,
 *  and per-hit RR variant cycling (frequency/harmonics/envelope/jitter). */
class MockRrPlugin final : public juce::AudioPluginInstance
{
public:
    MockRrPlugin (int numOutputsIn, int pdcSamplesIn, std::vector<MockHitSpec> specsIn)
        : juce::AudioPluginInstance (
              BusesProperties().withOutput (
                  "Out", juce::AudioChannelSet::discreteChannels (numOutputsIn), true)),
          numOutputs (numOutputsIn),
          pdcSamples (std::max (0, pdcSamplesIn)),
          specs (std::move (specsIn))
    {
        setLatencySamples (pdcSamples);
    }

    const juce::String getName() const override { return "MockRrPlugin"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name              = "MockRrPlugin";
        d.pluginFormatName  = "MockRrFormat";
        d.isInstrument      = true;
        d.numOutputChannels = numOutputs;
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr = sampleRate > 0.0 ? sampleRate : 48'000.0;
        delayLine.assign (static_cast<std::size_t> (pdcSamples), 0.0f);
        delayPos = 0;
    }
    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer,
                       juce::MidiBuffer&         midi) override
    {
        buffer.clear();
        const int numSamples = buffer.getNumSamples();
        auto it = midi.cbegin();

        for (int i = 0; i < numSamples; ++i)
        {
            while (it != midi.cend() && (*it).samplePosition <= i)
            {
                const auto msg = (*it).getMessage();
                if (msg.isAllNotesOff() || msg.isAllSoundOff())
                {
                    voiceActive = false;
                }
                else if (msg.isNoteOn() && ! specs.empty())
                {
                    activeSpec   = specs[hitCounter % specs.size()];
                    ++hitCounter;
                    voiceActive  = true;
                    voiceSample  = -std::max (0, activeSpec.jitterSamples);
                    phase        = 0.0;
                }
                ++it;
            }

            float dry = 0.0f;
            if (voiceActive)
            {
                if (voiceSample >= 0)
                {
                    const double tMs = static_cast<double> (voiceSample) * 1000.0 / sr;
                    const double env = (tMs < activeSpec.attackMs && activeSpec.attackMs > 0.0)
                                           ? (tMs / activeSpec.attackMs)
                                           : std::exp (-(tMs - activeSpec.attackMs)
                                                       / std::max (1.0, activeSpec.decayMs));
                    const double sig = std::sin (phase)
                                     + activeSpec.harmonic2Amp * std::sin (2.0 * phase)
                                     + activeSpec.harmonic3Amp * std::sin (3.0 * phase);
                    dry = static_cast<float> (0.4 * env * sig);
                    phase += 2.0 * juce::MathConstants<double>::pi * activeSpec.freqHz / sr;
                }
                ++voiceSample;
            }

            float outSample = dry;
            if (pdcSamples > 0)
            {
                outSample = delayLine[delayPos];
                delayLine[delayPos] = dry;
                delayPos = (delayPos + 1) % delayLine.size();
            }

            if (buffer.getNumChannels() > 0) buffer.setSample (0, i, outSample);
            if (buffer.getNumChannels() > 1) buffer.setSample (1, i, outSample);
        }
    }

    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override  { return true; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

private:
    int                      numOutputs  { 2 };
    int                      pdcSamples  { 0 };
    std::vector<MockHitSpec> specs;
    std::size_t              hitCounter  { 0 };
    MockHitSpec              activeSpec  {};
    bool                     voiceActive { false };
    int                      voiceSample { 0 };
    double                   sr          { 48'000.0 };
    double                   phase       { 0.0 };
    std::vector<float>       delayLine;
    std::size_t              delayPos    { 0 };
};

class MockRrPluginFormat final : public juce::AudioPluginFormat
{
public:
    using Factory = std::function<std::unique_ptr<juce::AudioPluginInstance>()>;
    explicit MockRrPluginFormat (Factory f) : factory (std::move (f)) {}

    juce::String getName() const override { return "MockRrFormat"; }
    bool fileMightContainThisPluginType (const juce::String& id) override
    {
        return id.startsWith ("mockrr://");
    }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&,
                              const juce::String&) override {}
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }

protected:
    void createPluginInstance (const juce::PluginDescription& desc,
                               double,
                               int,
                               PluginCreationCallback callback) override
    {
        if (desc.pluginFormatName == "MockRrFormat")
            callback (factory(), {});
        else
            callback (nullptr, "unsupported format");
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override
    {
        return false;
    }

private:
    Factory factory;
};

std::uint32_t loadMockRrPlugin (vstdelayest::hosting::HostedPluginManager& mgr,
                                int                                        numOutputs,
                                int                                        pdcSamples,
                                std::vector<MockHitSpec>                   specs)
{
    mgr.getFormatManager().addFormat (std::make_unique<MockRrPluginFormat> (
        [numOutputs, pdcSamples, capturedSpecs = std::move (specs)]()
        {
            return std::make_unique<MockRrPlugin> (numOutputs, pdcSamples, capturedSpecs);
        }));
    mgr.prepareToPlay (48'000.0, 64);

    juce::PluginDescription desc;
    desc.name               = "MockRrPlugin";
    desc.pluginFormatName   = "MockRrFormat";
    desc.fileOrIdentifier   = "mockrr://test";
    desc.isInstrument       = true;
    desc.numOutputChannels  = numOutputs;
    return mgr.loadPlugin (desc);
}

}  // namespace

TEST (RoundRobinCheck, HighPdcPluginSlicesAccuratelyAndDetectsTwoCyclicRRs)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;

    // 2048-sample PDC with 2 genuinely distinct RR timbres (440 Hz vs 660 Hz).
    const std::vector<MockHitSpec> specs {
        MockHitSpec { /*freqHz*/ 440.0, 0.0, 0.0, 2.0, 50.0, 0 },
        MockHitSpec { /*freqHz*/ 660.0, 0.4, 0.2, 2.0, 50.0, 0 },
    };
    const auto id = loadMockRrPlugin (mgr, /*numOutputs*/ 2, /*pdcSamples*/ 2048, specs);
    ASSERT_NE (id, 0u);

    const auto r = check::RoundRobinCheck::run (mgr, id, makeSustain (60, 60, 1), 60, 100);
    EXPECT_EQ (r.variantCount,         2);
    EXPECT_EQ (r.ordering,             check::RoundRobinCheck::Ordering::Cyclic);
    EXPECT_EQ (r.suggestedRepetitions, 2);
    EXPECT_EQ (r.verdict,              check::RoundRobinCheck::Verdict::Partial);

    mgr.unloadPlugin (id);
}

TEST (RoundRobinCheck, PdcLargerThanCompareWindowStillCapturesHits)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;

    // 12000-sample PDC (250 ms @ 48 kHz) exceeds compareWindowMs (200 ms = 9600
    // samples).  Without PDC offset + duration extension, slicing at noteOn
    // would capture pure silence and fail to match any repeats.
    const std::vector<MockHitSpec> specs {
        MockHitSpec { /*freqHz*/ 440.0, 0.0, 0.0, 2.0, 60.0, 0 },
    };
    const auto id = loadMockRrPlugin (mgr, /*numOutputs*/ 2, /*pdcSamples*/ 12'000, specs);
    ASSERT_NE (id, 0u);

    const auto r = check::RoundRobinCheck::run (mgr, id, makeSustain (60, 60, 1), 60, 100);
    EXPECT_EQ (r.variantCount,         1);
    EXPECT_EQ (r.verdict,              check::RoundRobinCheck::Verdict::None);
    EXPECT_EQ (r.suggestedRepetitions, 1);

    mgr.unloadPlugin (id);
}

TEST (RoundRobinCheck, MultiOut16ChannelPluginTrimsToMainStereoAndDetectsThreeRRs)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;

    // 16-output plugin (like Kontakt) with audio only on channels 0..1 and
    // 3 genuinely distinct RR timbres sharing the exact same envelope shape.
    const std::vector<MockHitSpec> specs {
        MockHitSpec { /*freqHz*/ 330.0, 0.0, 0.0, 2.0, 60.0, 0 },
        MockHitSpec { /*freqHz*/ 440.0, 0.5, 0.0, 2.0, 60.0, 0 },
        MockHitSpec { /*freqHz*/ 554.37, 0.0, 0.5, 2.0, 60.0, 0 },
    };
    const auto id = loadMockRrPlugin (mgr, /*numOutputs*/ 16, /*pdcSamples*/ 512, specs);
    ASSERT_NE (id, 0u);

    const auto r = check::RoundRobinCheck::run (mgr, id, makeSustain (60, 60, 1), 60, 100);
    EXPECT_EQ (r.variantCount,         3);
    EXPECT_EQ (r.ordering,             check::RoundRobinCheck::Ordering::Cyclic);
    EXPECT_EQ (r.suggestedRepetitions, 3);
    EXPECT_EQ (r.verdict,              check::RoundRobinCheck::Verdict::Partial);

    // Consistency check: PrefixCheck also trims multi-out plugins to main stereo.
    const auto prefixRes = check::PrefixCheck::run (mgr, id, makeSustain (60, 60, 1));
    EXPECT_EQ (prefixRes.audio.getNumChannels(), 2);
    EXPECT_TRUE (prefixRes.silent);

    mgr.unloadPlugin (id);
}

TEST (RoundRobinCheck, JitteredIdenticalHitsRecognisedAsSingleRR)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;

    // Same sample played with ±1..2 envelope frames (10–20 ms = 480–960 samples
    // @ 48 kHz) of timing jitter across hits.
    const std::vector<MockHitSpec> specs {
        MockHitSpec { /*freqHz*/ 440.0, 0.2, 0.1, 2.0, 80.0, /*jitterSamples*/   0 },
        MockHitSpec { /*freqHz*/ 440.0, 0.2, 0.1, 2.0, 80.0, /*jitterSamples*/ 480 },
        MockHitSpec { /*freqHz*/ 440.0, 0.2, 0.1, 2.0, 80.0, /*jitterSamples*/ 960 },
        MockHitSpec { /*freqHz*/ 440.0, 0.2, 0.1, 2.0, 80.0, /*jitterSamples*/ 480 },
    };
    const auto id = loadMockRrPlugin (mgr, /*numOutputs*/ 2, /*pdcSamples*/ 256, specs);
    ASSERT_NE (id, 0u);

    const auto r = check::RoundRobinCheck::run (mgr, id, makeSustain (60, 60, 1), 60, 100);
    EXPECT_EQ (r.variantCount,         1);
    EXPECT_EQ (r.verdict,              check::RoundRobinCheck::Verdict::None);
    EXPECT_EQ (r.suggestedRepetitions, 1);

    mgr.unloadPlugin (id);
}

TEST (RoundRobinCheck, DelayedOnsetDetectsDistinctCyclicRRs)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;

    // 4 distinct RR timbres sharing an identical envelope shape, delayed by
    // 140 ms (6720 samples @ 48 kHz) after note-on (like Audio Imperia Areia
    // Pizzicato).  Requires peak-anchored FFT and >200 ms compare window.
    constexpr int kOnsetDelaySamples = 6720;
    const std::vector<MockHitSpec> specs {
        MockHitSpec { /*freqHz*/ 330.0,  0.0, 0.0, 10.0, 45.0, kOnsetDelaySamples },
        MockHitSpec { /*freqHz*/ 440.0,  0.5, 0.0, 10.0, 45.0, kOnsetDelaySamples },
        MockHitSpec { /*freqHz*/ 554.37, 0.0, 0.5, 10.0, 45.0, kOnsetDelaySamples },
        MockHitSpec { /*freqHz*/ 659.25, 0.4, 0.4, 10.0, 45.0, kOnsetDelaySamples },
    };
    const auto id = loadMockRrPlugin (mgr, /*numOutputs*/ 2, /*pdcSamples*/ 0, specs);
    ASSERT_NE (id, 0u);

    const auto r = check::RoundRobinCheck::run (mgr, id, makeSustain (60, 60, 1), 60, 100);
    EXPECT_EQ (r.variantCount,         4);
    EXPECT_EQ (r.ordering,             check::RoundRobinCheck::Ordering::Cyclic);
    EXPECT_EQ (r.suggestedRepetitions, 4);
    EXPECT_EQ (r.verdict,              check::RoundRobinCheck::Verdict::Partial);

    mgr.unloadPlugin (id);
}

// ── MetronomeCheck always-on ─────────────────────────────────────────────────

TEST (MetronomeCheck, RejectsNonPositiveBpm)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    check::MetronomeCheck::Options opts;
    opts.bpm = 0;
    EXPECT_THROW (check::MetronomeCheck::run (mgr, /*id*/ 1u, makeSustain (60, 64, 2),
                                                 100, opts),
                   std::runtime_error);
}

TEST (MetronomeCheck, ThrowsOnInvalidRange)
{
    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    auto art = makeSustain (60, 64, 2);
    art.range.step = 0;
    EXPECT_THROW (check::MetronomeCheck::run (mgr, /*id*/ 1u, art, 100),
                   std::runtime_error);
}

// ── Opt-in integration: VSTDELAYEST_TEST_PLUGIN ──────────────────────────────

TEST (PrefixCheck, IntegrationEmptyPrefixIsSilent)
{
    const auto pluginPath = getEnvPluginPath();
    if (pluginPath.isEmpty())
        GTEST_SKIP() << "VSTDELAYEST_TEST_PLUGIN env var not set";

    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.prepareToPlay (48'000.0, 64);

    std::uint32_t id = 0;
    juce::PluginDescription desc;
    if (! loadFirstPluginType (mgr, pluginPath, id, desc))
        GTEST_SKIP() << "Could not load plugin from " << pluginPath;

    auto art = makeSustain (60, 60, 1);  // empty prefix.events
    const auto result = check::PrefixCheck::run (mgr, id, art);
    EXPECT_TRUE (result.silent)
        << "Empty prefix produced audible output (peak " << result.peakDbfs << " dBFS)";
    EXPECT_LT (result.peakDbfs, -60.0f);

    mgr.unloadPlugin (id);
}

TEST (RoundRobinCheck, IntegrationDeterministicPatchClassifiesAsNone)
{
    const auto pluginPath = getEnvPluginPath();
    if (pluginPath.isEmpty())
        GTEST_SKIP() << "VSTDELAYEST_TEST_PLUGIN env var not set";

    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.prepareToPlay (48'000.0, 64);

    std::uint32_t id = 0;
    juce::PluginDescription desc;
    if (! loadFirstPluginType (mgr, pluginPath, id, desc))
        GTEST_SKIP() << "Could not load plugin from " << pluginPath;

    auto art = makeSustain (60, 60, 1);
    check::RoundRobinCheck::Options opts;
    opts.maxHits    = 4;   // small probe to keep the test fast
    opts.maxStrikes = 3;

    const auto result = check::RoundRobinCheck::run (mgr, id, art, /*note*/ 60,
                                                        /*velocity*/ 100, opts);
    EXPECT_GT (result.meanCorrelation, 0.99f)
        << "Non-RR plugin '" << desc.name << "' should produce identical renders; "
        << "mean correlation was " << result.meanCorrelation;
    // Either None (deterministic) or Partial (slight numeric jitter) is
    // acceptable; Distinct would mean the patch has true RR randomisation.
    EXPECT_NE (result.verdict, check::RoundRobinCheck::Verdict::Distinct);

    mgr.unloadPlugin (id);
}

TEST (MetronomeCheck, IntegrationProducesStereoSweepWritableToWav)
{
    const auto pluginPath = getEnvPluginPath();
    if (pluginPath.isEmpty())
        GTEST_SKIP() << "VSTDELAYEST_TEST_PLUGIN env var not set";

    using namespace vstdelayest;
    hosting::HostedPluginManager mgr;
    mgr.prepareToPlay (48'000.0, 64);

    std::uint32_t id = 0;
    juce::PluginDescription desc;
    if (! loadFirstPluginType (mgr, pluginPath, id, desc))
        GTEST_SKIP() << "Could not load plugin from " << pluginPath;

    auto art = makeSustain (60, 64, 2);  // 3 notes
    check::MetronomeCheck::Options opts;
    opts.bpm = 120;

    const auto result = check::MetronomeCheck::run (mgr, id, art, /*velocity*/ 100, opts);
    EXPECT_EQ (result.noteCount, 3);
    EXPECT_EQ (result.audio.getNumChannels(), 2);
    EXPECT_GT (result.audio.getNumSamples(), 0);

    // The right channel must carry the click track, so its peak is non-zero.
    const float rightPeak = result.audio.getMagnitude (1, 0, result.audio.getNumSamples());
    EXPECT_GT (rightPeak, 0.0f);

    // Verify writeWav round-trip lands a real file on disk.
    ScopedTempDir tmp;
    const auto wavPath = tmp.root().getChildFile ("metronome.wav");
    EXPECT_NO_THROW (
        io::AudioIO::writeWav (wavPath, result.audio, opts.sampleRate));
    EXPECT_TRUE (wavPath.existsAsFile());
    EXPECT_GT   (wavPath.getSize(), 0);

    mgr.unloadPlugin (id);
}
