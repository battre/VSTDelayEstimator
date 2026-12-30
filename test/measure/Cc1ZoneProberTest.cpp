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

#include <audio_plugin/measure/Cc1ZoneProber.h>
#include <audio_plugin/schemas/InstrumentSummary.h>

namespace
{

using vstdelayest::measure::Cc1ZoneBand;
using vstdelayest::measure::Cc1ZonePoint;
using vstdelayest::measure::Cc1ZoneProfile;
using vstdelayest::measure::Cc1ZoneProber::Cc1ModelKind;
using vstdelayest::measure::Cc1ZoneProber::classifyCc1Curve;

TEST (Cc1ZoneProber, ClassifiesDiscreteTwoZoneSwitch)
{
    // Simulates Sinphonica Perf. Short: 23 ms for CC1 <= 63, 42 ms for CC1 >= 64
    const std::vector<Cc1ZonePoint> pts = {
        {   1, 23.0, true },
        {  12, 23.5, true },
        {  24, 22.8, true },
        {  36, 23.2, true },
        {  48, 23.1, true },
        {  60, 23.4, true },
        {  72, 42.0, true },
        {  84, 41.5, true },
        {  96, 42.2, true },
        { 110, 41.8, true },
        { 127, 42.1, true },
    };

    const auto res = classifyCc1Curve (pts, 10.0);
    EXPECT_EQ (res.kind, Cc1ModelKind::Zones);
    ASSERT_EQ (res.zones.size(), 2u);
    EXPECT_EQ (res.zones[0].minCc1, 0);
    EXPECT_GE (res.zones[0].maxCc1, 60);
    EXPECT_LE (res.zones[0].maxCc1, 71);
    EXPECT_EQ (res.zones[1].minCc1, res.zones[0].maxCc1 + 1);
    EXPECT_EQ (res.zones[1].maxCc1, 127);

    const auto reps = vstdelayest::measure::representativeCc1ValuesForZones (res.zones);
    ASSERT_EQ (reps.size(), 2u);
    EXPECT_GT (reps[0], 0);
    EXPECT_LT (reps[0], res.zones[0].maxCc1);
    EXPECT_GT (reps[1], res.zones[1].minCc1);
}

TEST (Cc1ZoneProber, ClassifiesFlatCurveAndLinearRamp)
{
    const std::vector<Cc1ZonePoint> flat = {
        { 1, 30.0, true }, { 24, 31.0, true }, { 48, 29.5, true },
        { 72, 30.5, true }, { 96, 30.0, true }, { 127, 31.0, true },
    };
    EXPECT_EQ (classifyCc1Curve (flat, 10.0).kind, Cc1ModelKind::Flat);

    const std::vector<Cc1ZonePoint> ramp = {
        {   1, 100.0, true },
        {  12,  95.0, true },
        {  24,  89.0, true },
        {  36,  83.0, true },
        {  48,  77.0, true },
        {  60,  71.0, true },
        {  72,  65.0, true },
        {  84,  59.0, true },
        {  96,  53.0, true },
        { 110,  46.0, true },
        { 127,  38.0, true },
    };
    const auto rampRes = classifyCc1Curve (ramp, 10.0);
    EXPECT_EQ (rampRes.kind, Cc1ModelKind::LinearRamp);
    EXPECT_LT (rampRes.linearSlopeMsPerCc1, -0.3);
}

TEST (Cc1ZoneProber, YamlPersistenceRoundTrip)
{
    Cc1ZoneProfile prof;
    prof.articulationKey  = "perfshort";
    prof.articulationName = "Perf. Short";
    prof.probeNote        = 60;
    prof.startNote        = 60;
    prof.points           = { { 1, 24.0, true }, { 64, 45.0, true }, { 127, 45.5, true } };
    prof.zones            = { { 0, 63, 24.0, 6 }, { 64, 127, 45.2, 5 } };

    const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("cc1_zone_prober_test.yaml");
    tmp.deleteFile();
    vstdelayest::measure::saveCc1ZonesFile (tmp, { prof });
    const auto loaded = vstdelayest::measure::loadCc1ZonesFile (tmp);
    tmp.deleteFile();

    ASSERT_EQ (loaded.size(), 1u);
    EXPECT_EQ (loaded[0], prof);
}

TEST (Cc1ZoneProber, InstrumentSummaryCc1LayersYamlRoundTrip)
{
    vstdelayest::schemas::InstrumentSummary sum;
    sum.id         = "test_inst";
    sum.instrument = "Test Strings";
    vstdelayest::schemas::ArticulationSummary art;
    art.name = "Perf. Short";
    art.type = vstdelayest::schemas::ArticulationType::Short;
    art.cc1Layers = {
        { 32,  0,  63, -24, 24.0, 21.0, 27.0, 8.0, 60 },
        { 96, 64, 127, -45, 45.0, 42.0, 48.0, 9.0, 60 },
    };
    sum.articulations.push_back (art);

    const YAML::Node node (sum);
    const auto decoded = node.as<vstdelayest::schemas::InstrumentSummary>();
    ASSERT_EQ (decoded.articulations.size(), 1u);
    EXPECT_EQ (decoded.articulations[0].cc1Layers, art.cc1Layers);
}

TEST (Cc1ZoneProber, SilentLowCc1PointsDoNotCreateBogusZoneOrPullRepresentativeIntoNiente)
{
    // Case 1: CC1=1 and CC1=12 were muted/silent and marked invalid, while
    // audible CC1=24..127 are flat within < 10 ms -> must classify as Flat.
    const std::vector<Cc1ZonePoint> flatAboveNiente = {
        {   1,   0.0, false },
        {  12,   0.0, false },
        {  24, 204.0, true  },
        {  36, 201.3, true  },
        {  48, 201.3, true  },
        {  60, 201.3, true  },
        {  72, 206.7, true  },
        {  84, 206.7, true  },
        {  96, 206.7, true  },
        { 110, 206.7, true  },
        { 127, 206.7, true  },
    };
    const auto flatRes = classifyCc1Curve (flatAboveNiente, 10.0);
    EXPECT_EQ (flatRes.kind, Cc1ModelKind::Flat);
    ASSERT_EQ (flatRes.zones.size(), 1u);
    EXPECT_EQ (flatRes.zones[0].minCc1, 0);
    EXPECT_EQ (flatRes.zones[0].maxCc1, 127);

    // Case 2 (CSS Violas legato): CC1=1 and CC1=12 are muted/invalid, AND
    // there is a real +16 ms step at CC1=66 (201.3 ms -> 217.3 ms).  Zone 0's
    // minCc1 must start at 24 (the lowest audible CC1) so its representative
    // midpoint stays well inside the audible range (>= 24), never c1_7.
    const std::vector<Cc1ZonePoint> cssViolasAboveNiente = {
        {   1,   0.0, false },
        {  12,   0.0, false },
        {  24, 206.7, true  },
        {  36, 201.3, true  },
        {  48, 201.3, true  },
        {  60, 201.3, true  },
        {  72, 212.0, true  },
        {  84, 217.3, true  },
        {  96, 217.3, true  },
        { 110, 217.3, true  },
        { 127, 217.3, true  },
    };
    const auto zoneRes = classifyCc1Curve (cssViolasAboveNiente, 10.0);
    EXPECT_EQ (zoneRes.kind, Cc1ModelKind::Zones);
    ASSERT_EQ (zoneRes.zones.size(), 2u);
    EXPECT_EQ (zoneRes.zones[0].minCc1, 24);
    const auto reps = vstdelayest::measure::representativeCc1ValuesForZones (zoneRes.zones);
    ASSERT_EQ (reps.size(), 2u);
    EXPECT_GE (reps[0], 24);
    EXPECT_GE (reps[1], 72);
}

TEST (Cc1ZoneProber, YamlPersistenceRoundTripWithLegatoAttackZones)
{
    Cc1ZoneProfile prof;
    prof.articulationKey  = "legatomuted";
    prof.articulationName = "Legato Muted";
    prof.probeNote        = 56;
    prof.startNote        = 54;
    prof.points           = { { 12, 28.0, true }, { 38, 23.0, true }, { 39, 57.0, true }, { 110, 49.0, true } };
    prof.zones            = { { 0, 38, 28.0, 3 }, { 39, 127, 49.3, 7 } };
    prof.attackPoints     = { { 12, 36.0, true }, { 38, 36.5, true }, { 39, 56.0, true }, { 110, 56.2, true } };
    prof.attackZones      = { { 0, 38, 36.2, 3 }, { 39, 127, 56.1, 7 } };

    const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("cc1_zone_prober_attack_test.yaml");
    tmp.deleteFile();
    vstdelayest::measure::saveCc1ZonesFile (tmp, { prof });
    const auto loaded = vstdelayest::measure::loadCc1ZonesFile (tmp);
    tmp.deleteFile();

    ASSERT_EQ (loaded.size(), 1u);
    EXPECT_EQ (loaded[0], prof);
}

namespace
{

class MockCc1AttackLegatoSynth final : public juce::AudioPluginInstance
{
public:
    MockCc1AttackLegatoSynth()
        : AudioPluginInstance (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true))
    {}

    const juce::String getName() const override { return "MockCc1AttackLegato"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name              = "MockCc1AttackLegato";
        d.pluginFormatName  = "MockCc1Format";
        d.fileOrIdentifier  = "mock://cc1_attack_legato";
        d.isInstrument      = true;
        d.numOutputChannels = 2;
    }

    void prepareToPlay (double sr, int) override
    {
        sampleRate = sr > 0.0 ? sr : 48'000.0;
        resetState();
    }
    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        buffer.clear();
        const int numSamples = buffer.getNumSamples();
        auto it = midi.cbegin();
        const auto end = midi.cend();

        for (int i = 0; i < numSamples; ++i)
        {
            while (it != end && (*it).samplePosition <= i)
            {
                const auto msg = (*it).getMessage();
                if (msg.isController() && msg.getControllerNumber() == 1)
                {
                    currentCc1 = msg.getControllerValue();
                }
                else if (msg.isAllNotesOff() || msg.isAllSoundOff())
                {
                    resetState();
                }
                else if (msg.isNoteOn())
                {
                    const int note = msg.getNoteNumber();
                    if (! active)
                    {
                        // Note 1 (attack): 80 ms delay for CC1 <= 40, 30 ms for CC1 > 40.
                        active       = true;
                        currentNote  = note;
                        heldNotes    = 1;
                        pendingDelay = static_cast<int> (std::lround (
                            (currentCc1 <= 40 ? 0.080 : 0.030) * sampleRate));
                        sounding     = false;
                        inTransition = false;
                        phase        = 0.0;
                    }
                    else
                    {
                        // Note 2 (legato transition): flat 110 ms delay across all CC1 values.
                        ++heldNotes;
                        nextNote      = note;
                        transCountdown = static_cast<int> (std::lround (0.110 * sampleRate));
                        inTransition  = true;
                    }
                }
                else if (msg.isNoteOff())
                {
                    if (heldNotes > 0)
                        --heldNotes;
                    if (heldNotes == 0)
                    {
                        active       = false;
                        sounding     = false;
                        inTransition = false;
                    }
                }
                ++it;
            }

            float sample = 0.0f;
            if (active)
            {
                if (inTransition)
                {
                    if (transCountdown > 0)
                    {
                        --transCountdown;
                    }
                    else
                    {
                        currentNote  = nextNote;
                        inTransition = false;
                    }
                }
                if (! sounding)
                {
                    if (pendingDelay > 0)
                        --pendingDelay;
                    else
                        sounding = true;
                }
                if (sounding)
                {
                    const double freq = 440.0 * std::pow (2.0, (currentNote - 69) / 12.0);
                    sample = 0.35f * static_cast<float> (std::sin (phase));
                    phase += juce::MathConstants<double>::twoPi * freq / sampleRate;
                }
            }

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                buffer.setSample (ch, i, sample);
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

private:
    void resetState()
    {
        active = false;
        sounding = false;
        inTransition = false;
        heldNotes = 0;
        pendingDelay = 0;
        transCountdown = 0;
        phase = 0.0;
    }

    double sampleRate     { 48'000.0 };
    int    currentCc1     { 80 };
    bool   active         { false };
    bool   sounding       { false };
    bool   inTransition   { false };
    int    currentNote    { 60 };
    int    nextNote       { 62 };
    int    heldNotes      { 0 };
    int    pendingDelay   { 0 };
    int    transCountdown { 0 };
    double phase          { 0.0 };
};

class MockCc1Format final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "MockCc1Format"; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("mock://"); }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }

protected:
    void createPluginInstance (const juce::PluginDescription&, double sr, int bs, PluginCreationCallback cb) override
    {
        auto inst = std::make_unique<MockCc1AttackLegatoSynth>();
        inst->prepareToPlay (sr, bs);
        cb (std::move (inst), {});
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
};

}  // namespace

TEST (Cc1ZoneProber, ProbeAdaptiveDetectsLegatoAttackCc1ZonesWhenTransitionIsFlat)
{
    vstdelayest::hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<MockCc1Format>());
    mgr.prepareToPlay (48'000.0, 256);

    juce::PluginDescription desc;
    desc.name              = "MockCc1AttackLegato";
    desc.pluginFormatName  = "MockCc1Format";
    desc.fileOrIdentifier  = "mock://cc1_attack_legato";
    desc.isInstrument      = true;
    desc.numOutputChannels = 2;

    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    vstdelayest::schemas::Articulation art;
    art.name  = "Legato Muted";
    art.type  = vstdelayest::schemas::ArticulationType::Legato;
    art.range = { 48, 72, 2 };
    vstdelayest::schemas::LegatoConfig lc;
    lc.holdFirstMs  = 450;
    lc.holdSecondMs = 450;
    art.legato      = lc;

    vstdelayest::measure::Cc1ZoneProber::AdaptiveOptions opts;
    opts.sampleRate       = 48'000;
    opts.blockSize        = 256;
    opts.roundRobinCount  = 1;
    opts.minStepMs        = 10.0;
    opts.refineBoundaries = true;

    const auto res = vstdelayest::measure::Cc1ZoneProber::probeAdaptive (mgr, pluginId, art, opts);
    mgr.unloadPlugin (pluginId);

    // Transition is flat (110 ms at all CC1s) -> transition gate fails.
    EXPECT_FALSE (res.gatePassed);
    // Attack switches at CC1 <= 40 (80 ms) vs CC1 > 40 (30 ms) -> attack gate passes & detects 2 zones.
    EXPECT_TRUE (res.attackGatePassed);
    EXPECT_EQ (res.attackModel.kind, Cc1ModelKind::Zones);
    ASSERT_EQ (res.attackModel.zones.size(), 2u);
    EXPECT_GE (res.attackModel.zones[0].maxCc1, 36);
    EXPECT_LE (res.attackModel.zones[0].maxCc1, 44);
    EXPECT_EQ (res.attackModel.zones[1].minCc1, res.attackModel.zones[0].maxCc1 + 1);
    EXPECT_GT (res.attackModel.zones[0].medianDelayMs, res.attackModel.zones[1].medianDelayMs + 30.0);
}

}  // namespace
