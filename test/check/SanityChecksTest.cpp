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
