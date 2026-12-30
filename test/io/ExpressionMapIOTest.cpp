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

#include <atomic>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>

#include <audio_plugin/hosting/HostedPluginManager.h>
#include <audio_plugin/io/ExpressionMapIO.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/measure/Cell.h>
#include <audio_plugin/measure/DynamicsProber.h>
#include <audio_plugin/measure/MidiBuilders.h>
#include <audio_plugin/measure/PlanExpansion.h>
#include <audio_plugin/measure/RangeProber.h>
#include <audio_plugin/project/Project.h>
#include <audio_plugin/project/ProjectScaffold.h>
#include <audio_plugin/ui/pages/ArticulationFormIo.h>
#include <audio_plugin/ui/widgets/FindRangesDialog.h>
#include <audio_plugin/ui/widgets/ExpressionMapImportDialog.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_exprmap").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }

private:
    juce::File dir;
};

/** Realistic Cubase / Babylon Waves Art Conductor XML fixture. */
juce::String makeSampleExpressionMapXml (bool multiChannel = false, int articulationTypeAttr = 1)
{
    const juce::String chLong = multiChannel ? "0" : "-1";
    const juce::String chSpic = multiChannel ? "1" : "-1";
    const juce::String chLeg  = multiChannel ? "2" : "-1";

    return R"(<?xml version="1.0" encoding="utf-8"?>
<InstrumentMap>
   <string name="name" value="CSS Violins I" wide="true"/>
   <member name="slots">
      <int name="ownership" value="1"/>
      <list name="obj" type="obj">
         <obj class="PSoundSlot" ID="1">
            <obj class="PSlotMidiAction" name="action" ID="10">
               <member name="midiMessages">
                  <int name="ownership" value="1"/>
                  <list name="obj" type="obj">
                     <obj class="POutputEvent" ID="101">
                        <int name="status" value="144"/>
                        <int name="data1" value="24"/>
                        <int name="data2" value="1"/>
                     </obj>
                     <obj class="POutputEvent" ID="102">
                        <int name="status" value="176"/>
                        <int name="data1" value="58"/>
                        <int name="data2" value="81
"/>
                     </obj>
                  </list>
               </member>
               <int name="channel" value=")" + chLong + R"("/>
            </obj>
            <member name="sv">
               <list name="obj" type="obj">
                  <obj class="USlotVisuals" ID="103">
                     <int name="articulationtype" value=")" + juce::String (articulationTypeAttr) + R"("/>
                     <string name="description" value="Long" wide="true"/>
                  </obj>
               </list>
            </member>
            <member name="name">
               <string name="s" value="Long" wide="true"/>
            </member>
         </obj>
         <obj class="PSoundSlot" ID="2">
            <obj class="PSlotMidiAction" name="action" ID="20">
               <member name="midiMessages">
                  <list name="obj" type="obj"/>
               </member>
               <int name="channel" value="-1"/>
            </obj>
            <member name="name">
               <string name="s" value="---" wide="true"/>
            </member>
         </obj>
         <obj class="PSoundSlot" ID="3">
            <obj class="PSlotMidiAction" name="action" ID="30">
               <member name="midiMessages">
                  <list name="obj" type="obj">
                     <obj class="POutputEvent" ID="301">
                        <int name="status" value="144"/>
                        <int name="data1" value="27"/>
                        <int name="data2" value="100"/>
                     </obj>
                  </list>
               </member>
               <int name="channel" value=")" + chSpic + R"("/>
            </obj>
            <member name="name">
               <string name="s" value="Spiccato" wide="true"/>
            </member>
         </obj>
         <obj class="PSoundSlot" ID="4">
            <obj class="PSlotMidiAction" name="action" ID="40">
               <member name="midiMessages">
                  <list name="obj" type="obj">
                     <obj class="POutputEvent" ID="401">
                        <int name="status" value="144"/>
                        <int name="data1" value="35"/>
                        <int name="data2" value="1"/>
                     </obj>
                     <obj class="POutputEvent" ID="402">
                        <int name="status" value="192"/>
                        <int name="data1" value="7"/>
                        <int name="data2" value="0"/>
                     </obj>
                  </list>
               </member>
               <int name="channel" value=")" + chLeg + R"("/>
            </obj>
            <member name="name">
               <string name="s" value="Legato Marcato" wide="true"/>
            </member>
         </obj>
         <obj class="PSoundSlot" ID="5">
            <obj class="PSlotMidiAction" name="action" ID="50">
               <member name="midiMessages">
                  <list name="obj" type="obj"/>
               </member>
               <int name="channel" value="-1"/>
            </obj>
            <member name="name">
               <string name="s" value="Empty Slot" wide="true"/>
            </member>
         </obj>
      </list>
   </member>
</InstrumentMap>)";
}

/** Mock instrument plugin that only produces a sine wave for notes in
 *  [playableLow, playableHigh] and stays completely silent for all other
 *  notes (including keyswitch notes 24..35) or when silentMode is true. */
class RangeMockPlugin final : public juce::AudioPluginInstance
{
public:
    RangeMockPlugin (int low, int high, bool silent = false,
                     float amp = 0.35f, int maxBurstMs = 0)
        : juce::AudioPluginInstance (BusesProperties()
                                         .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          playableLow (low),
          playableHigh (high),
          silentMode (silent),
          amplitude (amp),
          burstMs (maxBurstMs)
    {
    }

    const juce::String getName() const override { return "RangeMockPlugin"; }
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name              = "RangeMockPlugin";
        d.pluginFormatName  = "RangeMockFormat";
        d.isInstrument      = true;
        d.numInputChannels  = 0;
        d.numOutputChannels = 2;
    }

    void prepareToPlay (double sampleRate, int) override
    {
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        activeNote = -1;
        phase = 0.0;
    }
    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        buffer.clear();
        for (const auto metadata : midi)
        {
            const auto msg = metadata.getMessage();
            if (msg.isController()
                && (msg.getControllerNumber() == 120 || msg.getControllerNumber() == 123))
            {
                activeNote = -1;
            }
            else if (msg.isNoteOn())
            {
                const int n = msg.getNoteNumber();
                // Ignore keyswitch pitches (24..35)
                if (n >= 24 && n <= 35)
                    continue;
                activeNote = n;
                phase = 0.0;
                samplesSinceNoteOn = 0;
            }
            else if (msg.isNoteOff())
            {
                if (msg.getNoteNumber() == activeNote)
                    activeNote = -1;
            }
        }

        if (silentMode || activeNote < playableLow || activeNote > playableHigh)
            return;

        const double freq = 440.0 * std::pow (2.0, (activeNote - 69) / 12.0);
        const double inc  = 2.0 * juce::MathConstants<double>::pi * freq / sr;
        const int numSamples   = buffer.getNumSamples();
        const int numCh        = buffer.getNumChannels();
        const int burstSamples = (burstMs > 0) ? static_cast<int> ((burstMs * sr) / 1000.0) : 0;
        for (int i = 0; i < numSamples; ++i)
        {
            const bool inBurst = (burstSamples <= 0 || samplesSinceNoteOn < burstSamples);
            const float sample = inBurst ? (amplitude * static_cast<float> (std::sin (phase))) : 0.0f;
            phase += inc;
            ++samplesSinceNoteOn;
            for (int ch = 0; ch < numCh; ++ch)
                buffer.setSample (ch, i, sample);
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
    int    playableLow        { 55 };
    int    playableHigh       { 88 };
    bool   silentMode         { false };
    float  amplitude          { 0.35f };
    int    burstMs            { 0 };
    double sr                 { 48000.0 };
    int    activeNote         { -1 };
    double phase              { 0.0 };
    int    samplesSinceNoteOn { 0 };
};

class RangeMockFormat final : public juce::AudioPluginFormat
{
public:
    RangeMockFormat (int low, int high, bool silent = false,
                     float amp = 0.35f, int maxBurstMs = 0)
        : playableLow (low), playableHigh (high), silentMode (silent),
          amplitude (amp), burstMs (maxBurstMs) {}

    juce::String getName() const override { return "RangeMockFormat"; }
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("rangemock://"); }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }

protected:
    void createPluginInstance (const juce::PluginDescription&,
                               double, int,
                               PluginCreationCallback cb) override
    {
        cb (std::make_unique<RangeMockPlugin> (playableLow, playableHigh, silentMode,
                                               amplitude, burstMs), {});
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }

private:
    int   playableLow;
    int   playableHigh;
    bool  silentMode;
    float amplitude;
    int   burstMs;
};

}  // namespace

// ── XML Parser Tests ─────────────────────────────────────────────────────────

TEST (ExpressionMapIO, ParsesCubaseBabylonWavesXmlAndSkipsSeparators)
{
    using namespace vstdelayest;
    const auto parsed = io::ExpressionMapIO::parseXml (makeSampleExpressionMapXml (/*multiChannel*/ false));
    ASSERT_TRUE (parsed.ok()) << parsed.errorMessage;
    EXPECT_EQ (parsed.mapName, "CSS Violins I");
    EXPECT_FALSE (parsed.hasMultiChannel);

    // "---" separator and "Empty Slot" (no MIDI, channel -1) must both be skipped.
    ASSERT_EQ (parsed.slots.size(), 3u);

    // Slot 0: Long (Note 24 v1 + CC58=81 with trailing newline)
    EXPECT_EQ (parsed.slots[0].name, "Long");
    EXPECT_EQ (parsed.slots[0].suggestedType, schemas::ArticulationType::Sustain);
    ASSERT_EQ (parsed.slots[0].prefix.events.size(), 2u);
    {
        const auto* ne = std::get_if<schemas::NoteEvent> (&parsed.slots[0].prefix.events[0]);
        ASSERT_NE (ne, nullptr);
        EXPECT_EQ (ne->channel, 1);
        EXPECT_EQ (ne->note, 24);
        EXPECT_EQ (ne->velocity, 1);
        EXPECT_EQ (ne->durationMs, 50);

        const auto* cc = std::get_if<schemas::CcEvent> (&parsed.slots[0].prefix.events[1]);
        ASSERT_NE (cc, nullptr);
        EXPECT_EQ (cc->channel, 1);
        EXPECT_EQ (cc->controller, 58);
        EXPECT_EQ (cc->value, 81);
    }
    EXPECT_EQ (io::ExpressionMapIO::formatPrefixSummary (parsed.slots[0].prefix),
               "Note C1 (24) v1, CC58=81");

    // Slot 1: Spiccato
    EXPECT_EQ (parsed.slots[1].name, "Spiccato");
    EXPECT_EQ (parsed.slots[1].suggestedType, schemas::ArticulationType::Short);

    // Slot 2: Legato Marcato (Note 35 v1 + Program Change 7)
    EXPECT_EQ (parsed.slots[2].name, "Legato Marcato");
    EXPECT_EQ (parsed.slots[2].suggestedType, schemas::ArticulationType::Legato);
    ASSERT_EQ (parsed.slots[2].prefix.events.size(), 2u);
    {
        const auto* pc = std::get_if<schemas::ProgramChangeEvent> (&parsed.slots[2].prefix.events[1]);
        ASSERT_NE (pc, nullptr);
        EXPECT_EQ (pc->program, 7);
    }

    // Keyswitch notes collected across the whole map
    const std::set<int> expectedKs { 24, 27, 35 };
    EXPECT_EQ (parsed.keyswitchNotes, expectedKs);
}

TEST (ExpressionMapIO, DetectsMultiChannelAndTreatsAttributesAndDirectionsEqually)
{
    using namespace vstdelayest::io::ExpressionMapIO;

    const auto mc = parseXml (makeSampleExpressionMapXml (/*multiChannel*/ true));
    ASSERT_TRUE (mc.ok());
    EXPECT_TRUE (mc.hasMultiChannel);
    ASSERT_EQ (mc.slots.size(), 3u);
    EXPECT_EQ (mc.slots[0].midiChannel, 0);
    EXPECT_EQ (mc.slots[1].midiChannel, 1);
    EXPECT_EQ (mc.slots[2].midiChannel, 2);

    // Attributes (articulationtype=0) vs Directions (articulationtype=1) parse identically.
    const auto attrMap = parseXml (makeSampleExpressionMapXml (false, /*articulationTypeAttr*/ 0));
    const auto dirMap  = parseXml (makeSampleExpressionMapXml (false, /*articulationTypeAttr*/ 1));
    ASSERT_TRUE (attrMap.ok());
    ASSERT_TRUE (dirMap.ok());
    ASSERT_EQ (attrMap.slots.size(), dirMap.slots.size());
    for (std::size_t i = 0; i < attrMap.slots.size(); ++i)
    {
        EXPECT_EQ (attrMap.slots[i].name,          dirMap.slots[i].name);
        EXPECT_EQ (attrMap.slots[i].suggestedType, dirMap.slots[i].suggestedType);
        EXPECT_EQ (attrMap.slots[i].prefix,        dirMap.slots[i].prefix);
    }
}

TEST (ExpressionMapIO, RejectsInvalidXml)
{
    using namespace vstdelayest::io::ExpressionMapIO;
    EXPECT_FALSE (parseXml ("").ok());
    EXPECT_FALSE (parseXml ("<NotAnInstrumentMap/>").ok());
    EXPECT_FALSE (parseXml ("<InstrumentMap><broken").ok());
}

// ── Logic Pro Articulation Set (.plist) Tests ────────────────────────────────

TEST (ExpressionMapIO, ParsesLogicProPlistSingleAndArrayOutputs)
{
    using namespace vstdelayest;

    const juce::String plistXml = R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Name</key>
  <string>Synthetic Solo Cello</string>
  <key>Switches</key>
  <array>
    <dict>
      <key>Status</key>
      <string>Note On</string>
      <key>MB1</key>
      <integer>12</integer>
    </dict>
  </array>
  <key>Articulations</key>
  <array>
    <dict>
      <key>Name</key>
      <string>---</string>
      <key>ArticulationID</key>
      <integer>0</integer>
    </dict>
    <dict>
      <key>Name</key>
      <string>Sustain</string>
      <key>ArticulationID</key>
      <integer>1</integer>
      <key>Output</key>
      <dict>
        <key>Status</key>
        <string>Note On</string>
        <key>MB1</key>
        <integer>24</integer>
        <key>ValueLow</key>
        <integer>64</integer>
      </dict>
    </dict>
    <dict>
      <key>Name</key>
      <string>Spiccato</string>
      <key>ArticulationID</key>
      <integer>2</integer>
      <key>Output</key>
      <array>
        <dict>
          <key>Status</key>
          <string>Note On</string>
          <key>MB1</key>
          <integer>26</integer>
        </dict>
        <dict>
          <key>Status</key>
          <string>Controller</string>
          <key>MB1</key>
          <integer>58</integer>
          <key>ValueLow</key>
          <integer>42</integer>
        </dict>
        <dict>
          <key>Status</key>
          <string>Note Off</string>
          <key>MB1</key>
          <integer>99</integer>
        </dict>
      </array>
    </dict>
    <dict>
      <key>Name</key>
      <string>Legato Expressive</string>
      <key>ArticulationID</key>
      <integer>3</integer>
      <key>Output</key>
      <array>
        <dict>
          <key>Status</key>
          <string>Program</string>
          <key>MB1</key>
          <integer>5</integer>
          <key>Channel</key>
          <integer>3</integer>
        </dict>
        <dict>
          <key>Status</key>
          <string>Channel Pressure</string>
          <key>MB1</key>
          <integer>80</integer>
        </dict>
      </array>
    </dict>
  </array>
</dict>
</plist>)";

    const auto parsed = io::ExpressionMapIO::parseXml (plistXml);
    ASSERT_TRUE (parsed.ok()) << parsed.errorMessage;
    EXPECT_EQ (parsed.mapName, "Synthetic Solo Cello");
    EXPECT_FALSE (parsed.hasMultiChannel);
    ASSERT_EQ (parsed.slots.size(), 3u);

    // Slot 0: Sustain — single <dict> Output (Note On 24 vel 64)
    EXPECT_EQ (parsed.slots[0].name, "Sustain");
    EXPECT_EQ (parsed.slots[0].suggestedType, schemas::ArticulationType::Sustain);
    ASSERT_EQ (parsed.slots[0].prefix.events.size(), 1u);
    {
        const auto* ne = std::get_if<schemas::NoteEvent> (&parsed.slots[0].prefix.events[0]);
        ASSERT_NE (ne, nullptr);
        EXPECT_EQ (ne->channel, 1);
        EXPECT_EQ (ne->note, 24);
        EXPECT_EQ (ne->velocity, 64);
    }

    // Slot 1: Spiccato — <array> Output (Note On 26 default vel 100 + CC58=42; Note Off ignored)
    EXPECT_EQ (parsed.slots[1].name, "Spiccato");
    EXPECT_EQ (parsed.slots[1].suggestedType, schemas::ArticulationType::Short);
    ASSERT_EQ (parsed.slots[1].prefix.events.size(), 2u);
    {
        const auto* ne = std::get_if<schemas::NoteEvent> (&parsed.slots[1].prefix.events[0]);
        ASSERT_NE (ne, nullptr);
        EXPECT_EQ (ne->note, 26);
        EXPECT_EQ (ne->velocity, 100);

        const auto* cc = std::get_if<schemas::CcEvent> (&parsed.slots[1].prefix.events[1]);
        ASSERT_NE (cc, nullptr);
        EXPECT_EQ (cc->controller, 58);
        EXPECT_EQ (cc->value, 42);
    }

    // Slot 2: Legato Expressive — Program Change 5 on Channel 3 (0-based midiChannel 2)
    EXPECT_EQ (parsed.slots[2].name, "Legato Expressive");
    EXPECT_EQ (parsed.slots[2].suggestedType, schemas::ArticulationType::Legato);
    EXPECT_EQ (parsed.slots[2].midiChannel, 2);
    ASSERT_EQ (parsed.slots[2].prefix.events.size(), 1u);
    {
        const auto* pc = std::get_if<schemas::ProgramChangeEvent> (&parsed.slots[2].prefix.events[0]);
        ASSERT_NE (pc, nullptr);
        EXPECT_EQ (pc->channel, 3);
        EXPECT_EQ (pc->program, 5);
    }

    // Keyswitch notes include top-level Switches (12) + Output Note Ons (24, 26), NOT Note Off (99)
    const std::set<int> expectedKs { 12, 24, 26 };
    EXPECT_EQ (parsed.keyswitchNotes, expectedKs);
}

TEST (ExpressionMapIO, LogicProPlistMultiChannelAndAutoDetectLoadFromDisk)
{
    using namespace vstdelayest;

    const auto tmpDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("vde_plist_test_" + juce::Uuid().toString());
    ASSERT_TRUE (tmpDir.createDirectory());

    // Multi-channel plist without top-level Name (should fall back to filename)
    const auto plistFile = tmpDir.getChildFile ("My_Strings_MC.plist");
    const juce::String mcPlist = R"(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>Articulations</key>
  <array>
    <dict>
      <key>Name</key>
      <string>Long</string>
      <key>Output</key>
      <dict>
        <key>Status</key>
        <string>Note On</string>
        <key>MB1</key>
        <integer>36</integer>
        <key>Channel</key>
        <integer>1</integer>
      </dict>
    </dict>
    <dict>
      <key>Name</key>
      <string>Pizzicato</string>
      <key>Output</key>
      <dict>
        <key>Status</key>
        <string>Note On</string>
        <key>MB1</key>
        <integer>38</integer>
        <key>Channel</key>
        <integer>2</integer>
      </dict>
    </dict>
  </array>
</dict>
</plist>)";
    ASSERT_TRUE (plistFile.replaceWithText (mcPlist));

    const auto parsedPlist = io::ExpressionMapIO::load (plistFile);
    ASSERT_TRUE (parsedPlist.ok()) << parsedPlist.errorMessage;
    EXPECT_EQ (parsedPlist.mapName, "My_Strings_MC");
    EXPECT_TRUE (parsedPlist.hasMultiChannel);
    ASSERT_EQ (parsedPlist.slots.size(), 2u);
    EXPECT_EQ (parsedPlist.slots[0].midiChannel, 0);
    EXPECT_EQ (parsedPlist.slots[1].midiChannel, 1);

    // Cubase .expressionmap auto-detected via load() as well
    const auto cubaseFile = tmpDir.getChildFile ("Sample.expressionmap");
    ASSERT_TRUE (cubaseFile.replaceWithText (makeSampleExpressionMapXml (false)));
    const auto parsedCubase = io::ExpressionMapIO::load (cubaseFile);
    ASSERT_TRUE (parsedCubase.ok()) << parsedCubase.errorMessage;
    EXPECT_EQ (parsedCubase.mapName, "CSS Violins I");
    EXPECT_EQ (parsedCubase.slots.size(), 3u);

    // Binary plist (bplist00) returns a clear plutil conversion hint
    const auto bplistFile = tmpDir.getChildFile ("Binary.plist");
    const char bplistBytes[] = { 'b', 'p', 'l', 'i', 's', 't', '0', '0', 0x00, 0x01, 0x02 };
    ASSERT_TRUE (bplistFile.replaceWithData (bplistBytes, sizeof (bplistBytes)));
    const auto parsedBinary = io::ExpressionMapIO::load (bplistFile);
    EXPECT_FALSE (parsedBinary.ok());
    EXPECT_TRUE (parsedBinary.errorMessage.containsIgnoreCase ("bplist00"));
    EXPECT_TRUE (parsedBinary.errorMessage.containsIgnoreCase ("plutil"));

    tmpDir.deleteRecursively();
}

TEST (ExpressionMapIO, LogicProPlistRejectsMalformedAndBinary)
{
    using namespace vstdelayest::io::ExpressionMapIO;

    // Binary header passed directly to parseXml
    const auto binRes = parseXml ("bplist00\x01\x02");
    EXPECT_FALSE (binRes.ok());
    EXPECT_TRUE (binRes.errorMessage.containsIgnoreCase ("plutil"));

    // Missing top-level <dict>
    EXPECT_FALSE (parseXml ("<plist version=\"1.0\"></plist>").ok());

    // Missing Articulations array
    EXPECT_FALSE (parseXml ("<plist version=\"1.0\"><dict><key>Name</key><string>X</string></dict></plist>").ok());

    // Broken XML
    EXPECT_FALSE (parseXml ("<plist version=\"1.0\"><dict><broken").ok());

    // Malformed dict with consecutive <key> elements, plus <true/>/<false/> booleans,
    // MB2 velocity fallback, and "Program Change" status variant.
    const juce::String edgePlist = R"(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
  <key>OrphanKey</key>
  <key>Enabled</key>
  <true/>
  <key>Disabled</key>
  <false/>
  <key>Name</key>
  <string>Edge Case Set</string>
  <key>Articulations</key>
  <array>
    <dict>
      <key>MissingVal</key>
      <key>Name</key>
      <string>Marcato</string>
      <key>Output</key>
      <array>
        <dict>
          <key>Status</key>
          <string>Note On</string>
          <key>MB1</key>
          <integer>28</integer>
          <key>MB2</key>
          <integer>77</integer>
        </dict>
        <dict>
          <key>Status</key>
          <string>Program Change</string>
          <key>MB1</key>
          <integer>9</integer>
        </dict>
      </array>
    </dict>
  </array>
</dict>
</plist>)";
    const auto edge = parseXml (edgePlist);
    ASSERT_TRUE (edge.ok()) << edge.errorMessage;
    EXPECT_EQ (edge.mapName, "Edge Case Set");
    ASSERT_EQ (edge.slots.size(), 1u);
    EXPECT_EQ (edge.slots[0].name, "Marcato");
    ASSERT_EQ (edge.slots[0].prefix.events.size(), 2u);
    {
        const auto* ne = std::get_if<vstdelayest::schemas::NoteEvent> (&edge.slots[0].prefix.events[0]);
        ASSERT_NE (ne, nullptr);
        EXPECT_EQ (ne->note, 28);
        EXPECT_EQ (ne->velocity, 77);

        const auto* pc = std::get_if<vstdelayest::schemas::ProgramChangeEvent> (&edge.slots[0].prefix.events[1]);
        ASSERT_NE (pc, nullptr);
        EXPECT_EQ (pc->program, 9);
    }
}

// ── Auto-Classifier Tests ────────────────────────────────────────────────────

TEST (ExpressionMapIO, ClassifiesArtConductorArticulationNames)
{
    using namespace vstdelayest::schemas;
    using vstdelayest::io::ExpressionMapIO::classifyArticulationName;

    // Legato (takes precedence over Marcato / Tremolo / Harmonics)
    EXPECT_EQ (classifyArticulationName ("Legato"),            ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Leg Expressive"),    ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Leg Marcato"),       ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Legato Marcato"),    ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Leg Trem"),          ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Legato Harmonics"),  ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Portamento"),        ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Port Expressive"),   ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Glissando"),         ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Slurred Fast"),      ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Fingered"),          ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Lyrical"),           ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Long Lyrical Vibrato"), ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Legato Lyrical Vibrato"), ArticulationType::Legato);

    // Short (including Col Legno / Col Leg guard!)
    EXPECT_EQ (classifyArticulationName ("Col Legno"),         ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Col Leg Cs"),        ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Spiccato"),          ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Spicc"),             ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Staccato"),          ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Staccatissimo"),     ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Pizzicato"),         ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Bartok Pizz"),       ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Marcato"),           ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Marcato Longer"),    ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Marcato Martele"),   ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Marcato Shorter"),   ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Crescendo Longer"),  ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Crescendo Shorter"), ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Decrescendo Longer"), ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Swell Longer"),      ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Swells Short"),      ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Sustains Swell"),    ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Glissandi Cluster"), ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Glissandi Up"),      ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("FX Glissando"),      ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Glissando Beds Major"), ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Octave Rips"),       ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Upbeats"),           ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Legato Playable Runs"), ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Long Playable Runs"),   ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Octave Runs Maj"),      ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Stabs Longer"),         ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Stabs Long"),           ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("FX Shepard Tones"),     ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Shephard Tone"),        ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Half-Note-down"),       ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Half-Note-Down Cluster Tight"), ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Fortepiano Cluster Wide"),      ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Multiphonics Jet Whistle"), ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Drake Piano"),       ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Staccato Piano"),    ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Martele"),           ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Sforzando"),         ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("sfz"),               ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("fp"),                ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Ricochet"),          ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Detache"),           ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Double Tongue"),     ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Repetitions"),       ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Repetition"),        ArticulationType::Short);
    EXPECT_EQ (classifyArticulationName ("Legato Repetitions"), ArticulationType::Legato);

    // Sustain (default + explicit long/sustain articulations)
    EXPECT_EQ (classifyArticulationName ("Long"),                 ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Repetitions Measured"), ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Measured Repetitions"), ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Tremolo Measured"),     ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Sustain Con Sord"),  ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Harmonics"),         ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Tremolo"),           ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Trill Half"),        ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Flautando"),         ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Sul Ponticello"),    ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Non Vibrato"),       ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Portato"),           ArticulationType::Sustain);
    EXPECT_EQ (classifyArticulationName ("Portamento"),        ArticulationType::Legato);
    EXPECT_EQ (classifyArticulationName ("Port"),              ArticulationType::Legato);
}

// ── RangeProber Tests ────────────────────────────────────────────────────────

TEST (RangeProber, FindsExactPlayableRangeFastAndSkipsKeyswitches)
{
    using namespace vstdelayest;

    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<RangeMockFormat> (55, 88, /*silent*/ false));
    mgr.prepareToPlay (48000.0, 512);

    juce::PluginDescription desc;
    desc.name             = "RangeMockPlugin";
    desc.pluginFormatName = "RangeMockFormat";
    desc.fileOrIdentifier = "rangemock://strings";
    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    schemas::Articulation art;
    art.name = "Long";
    art.type = schemas::ArticulationType::Sustain;
    art.prefix.settleMs = 20;

    measure::RangeProber::Options opts;
    opts.sampleRate = 48000;
    opts.blockSize  = 512;
    for (int ks = 24; ks <= 35; ++ks)
        opts.excludedNotes.insert (ks);

    const auto res = measure::RangeProber::probe (mgr, pluginId, art, opts);
    EXPECT_TRUE (res.found);
    EXPECT_FALSE (res.cancelled);
    EXPECT_EQ (res.low, 55);
    EXPECT_EQ (res.high, 88);
    EXPECT_LE (res.probesRun, 25);
    EXPECT_GT (res.probesRun, 0);
}

TEST (RangeProber, ReportsNotFoundOnSilentArticulation)
{
    using namespace vstdelayest;

    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<RangeMockFormat> (55, 88, /*silent*/ true));
    mgr.prepareToPlay (48000.0, 512);

    juce::PluginDescription desc;
    desc.name             = "RangeMockPlugin";
    desc.pluginFormatName = "RangeMockFormat";
    desc.fileOrIdentifier = "rangemock://silent";
    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    schemas::Articulation art;
    art.name = "Unmapped";
    art.prefix.settleMs = 10;

    measure::RangeProber::Options opts;
    opts.sampleRate = 48000;
    opts.blockSize  = 512;

    const auto res = measure::RangeProber::probe (mgr, pluginId, art, opts);
    EXPECT_FALSE (res.found);
    EXPECT_FALSE (res.cancelled);
}

TEST (RangeProber, DetectsQuietShortPercussiveColLegnoHits)
{
    using namespace vstdelayest;

    // Simulate a quiet, ultra-short Col Legno hit: 15 ms burst at -42 dBFS peak
    // (~0.00794 linear), whose 200 ms average RMS would be ~-56 dBFS and would
    // previously have been missed by a -55 dBFS whole-window RMS check.
    const float colLegnoAmp = std::pow (10.0f, -42.0f / 20.0f);

    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (
        std::make_unique<RangeMockFormat> (55, 93, /*silent*/ false, colLegnoAmp, /*burstMs*/ 15));
    mgr.prepareToPlay (48000.0, 512);

    juce::PluginDescription desc;
    desc.name             = "RangeMockPlugin";
    desc.pluginFormatName = "RangeMockFormat";
    desc.fileOrIdentifier = "rangemock://collegno";
    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    schemas::Articulation art;
    art.name = "Col Legno";
    art.type = schemas::ArticulationType::Short;
    art.prefix.settleMs = 20;

    measure::RangeProber::Options opts;
    opts.sampleRate = 48000;
    opts.blockSize  = 512;

    const auto res = measure::RangeProber::probe (mgr, pluginId, art, opts);
    EXPECT_TRUE (res.found);
    EXPECT_EQ (res.low, 55);
    EXPECT_EQ (res.high, 93);
}

// ── ExpressionMapImportDialog Tests ──────────────────────────────────────────

TEST (ExpressionMapImportDialog, FilteringSelectionAndAddVsReplace)
{
    using namespace vstdelayest;

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "CSS Violins");

    // Pre-existing articulation with a measured delay (should be preserved in Add/Update mode)
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();
    {
        schemas::Articulation existing;
        existing.name                    = "Long";
        existing.type                    = schemas::ArticulationType::Sustain;
        existing.recommendedTrackDelayMs = 142;
        existing.chosenTrackDelayMs      = 140;
        io::YamlIO::saveAtomic (artDir.getChildFile ("Long.yaml"),
                                YAML::convert<schemas::Articulation>::encode (existing));

        schemas::Articulation extra;
        extra.name = "OldCustom";
        extra.type = schemas::ArticulationType::Short;
        io::YamlIO::saveAtomic (artDir.getChildFile ("OldCustom.yaml"),
                                YAML::convert<schemas::Articulation>::encode (extra));
    }

    auto parsed = io::ExpressionMapIO::parseXml (makeSampleExpressionMapXml (/*multiChannel*/ false));
    ASSERT_TRUE (parsed.ok());

    int callbackCount = 0;
    ui::widgets::ExpressionMapImportDialog dlg (proj, nullptr, parsed, [&] { ++callbackCount; });
    dlg.setBounds (0, 0, 820, 585);
    dlg.resized();

    EXPECT_EQ (dlg.getTotalRowCount(), 3);
    EXPECT_EQ (dlg.getVisibleRowCount(), 3);
    EXPECT_EQ (dlg.getSelectedCount(), 3);

    // Filter to "spic" → only Spiccato visible
    dlg.setFilterText ("spic");
    EXPECT_EQ (dlg.getVisibleRowCount(), 1);
    dlg.deselectVisible();
    EXPECT_EQ (dlg.getSelectedCount(), 2);

    // Clear filter → 3 visible, 2 selected (Long + Legato Marcato)
    dlg.setFilterText ("");
    EXPECT_EQ (dlg.getVisibleRowCount(), 3);
    EXPECT_EQ (dlg.getSelectedCount(), 2);

    // Mode 1: Add / update matching names (preserve existing delays)
    dlg.setReplaceExistingMode (false);
    dlg.executeImportSynchronously();

    EXPECT_EQ (callbackCount, 1);
    // OldCustom still exists, Long updated (preserving delays!), Legato Marcato created
    EXPECT_TRUE (artDir.getChildFile ("OldCustom.yaml").existsAsFile());
    EXPECT_TRUE (artDir.getChildFile ("Long.yaml").existsAsFile());
    EXPECT_TRUE (artDir.getChildFile ("Legato Marcato.yaml").existsAsFile());
    EXPECT_FALSE (artDir.getChildFile ("Spiccato.yaml").existsAsFile());

    const auto updatedLong = ui::pages::ArticulationFormIo::load (artDir.getChildFile ("Long.yaml"));
    EXPECT_EQ (updatedLong.recommendedTrackDelayMs, 142);
    EXPECT_EQ (updatedLong.chosenTrackDelayMs, 140);
    EXPECT_EQ (updatedLong.prefix.events.size(), 2u);

    // Mode 2: Replace all existing articulations with explicit step + dynamics overrides
    dlg.selectAll();
    dlg.setReplaceExistingMode (true);
    dlg.setRangeStepOverride (2);
    dlg.setVelocitiesText ("30, 80, 127, 80, 200");
    dlg.setCc1Text ("0, 64, 127");
    dlg.setCc11Text ("");  // blank -> inherit project default
    dlg.executeImportSynchronously();

    EXPECT_EQ (callbackCount, 2);
    EXPECT_FALSE (artDir.getChildFile ("OldCustom.yaml").existsAsFile());
    EXPECT_TRUE (artDir.getChildFile ("Long.yaml").existsAsFile());
    EXPECT_TRUE (artDir.getChildFile ("Spiccato.yaml").existsAsFile());
    EXPECT_TRUE (artDir.getChildFile ("Legato Marcato.yaml").existsAsFile());

    const auto spicc = ui::pages::ArticulationFormIo::load (artDir.getChildFile ("Spiccato.yaml"));
    EXPECT_EQ (spicc.range.step, 2);
    ASSERT_TRUE (spicc.velocitiesOverride.has_value());
    EXPECT_EQ (*spicc.velocitiesOverride, (std::vector<int> { 30, 80, 127 }));
    ASSERT_TRUE (spicc.cc1Override.has_value());
    EXPECT_EQ (*spicc.cc1Override, (std::vector<int> { 0, 64, 127 }));
    EXPECT_FALSE (spicc.cc11Override.has_value());
    EXPECT_TRUE (dlg.getStatusText().contains ("Imported 3 articulations ("));
    EXPECT_TRUE (dlg.getStatusText().contains ("samples to measure)"));

    // Per-row AxisChoice::One collapses Vel / CC1 to the maximum of the list.
    dlg.setRowVelChoice (1, ui::widgets::ExpressionMapImportDialog::AxisChoice::One);
    dlg.setRowCc1Choice (1, ui::widgets::ExpressionMapImportDialog::AxisChoice::One);
    dlg.executeImportSynchronously();
    const auto spiccCollapsed = ui::pages::ArticulationFormIo::load (artDir.getChildFile ("Spiccato.yaml"));
    ASSERT_TRUE (spiccCollapsed.velocitiesOverride.has_value());
    EXPECT_EQ (*spiccCollapsed.velocitiesOverride, (std::vector<int> { 127 }));
    ASSERT_TRUE (spiccCollapsed.cc1Override.has_value());
    EXPECT_EQ (*spiccCollapsed.cc1Override, (std::vector<int> { 127 }));
}

// ── DynamicsProber Tests ─────────────────────────────────────────────────────

namespace
{

enum class DynMockMode
{
    VelocityOnly,
    Cc1Only,
    LegatoVelocitySpeedOnly,
};

class DynamicsMockPlugin final : public juce::AudioPluginInstance
{
public:
    explicit DynamicsMockPlugin (DynMockMode m)
        : juce::AudioPluginInstance (
              BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          mode (m)
    {}

    const juce::String getName() const override { return "DynamicsMockPlugin"; }
    void prepareToPlay (double sr, int) override { sampleRateHz = sr; }
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        buffer.clear();
        const int numSamples = buffer.getNumSamples();
        const int numCh      = buffer.getNumChannels();

        // Simple 4-step RR jitter (±0.35 dB)
        static constexpr float kRrGains[4] = { 0.96f, 1.00f, 1.04f, 0.98f };

        for (const auto meta : midi)
        {
            const auto msg = meta.getMessage();
            if (msg.isController() && msg.getControllerNumber() == 1)
                currentCc1 = msg.getControllerValue();
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            {
                activeNotes = 0;
                delayRemaining = 0;
            }
            else if (msg.isNoteOn() && msg.getVelocity() > 0)
            {
                const bool isLegatoTransition = (activeNotes > 0);
                ++activeNotes;
                currentVel = msg.getVelocity();
                rrGain     = kRrGains[rrCounter++ % 4];
                if (mode == DynMockMode::LegatoVelocitySpeedOnly && isLegatoTransition)
                {
                    // Same loudness, but slow (90 ms) at low velocity vs fast (15 ms) at high velocity
                    const int delayMs = (currentVel < 70) ? 90 : 15;
                    delayRemaining = static_cast<int> ((delayMs * sampleRateHz) / 1000.0);
                }
                else
                {
                    delayRemaining = 0;
                }
            }
            else if (msg.isNoteOff())
            {
                activeNotes = std::max (0, activeNotes - 1);
            }
        }

        if (activeNotes <= 0)
            return;

        float amp = 0.25f * rrGain;
        if (mode == DynMockMode::VelocityOnly)
            amp *= (0.15f + 0.85f * (static_cast<float> (currentVel) / 127.0f));
        else if (mode == DynMockMode::Cc1Only)
            amp *= (0.15f + 0.85f * (static_cast<float> (currentCc1) / 127.0f));

        const double phaseInc = 2.0 * juce::MathConstants<double>::pi * 440.0 / sampleRateHz;
        for (int i = 0; i < numSamples; ++i)
        {
            float sample = 0.0f;
            if (delayRemaining > 0)
            {
                --delayRemaining;
            }
            else
            {
                sample = amp * static_cast<float> (std::sin (phase));
                phase += phaseInc;
            }
            for (int ch = 0; ch < numCh; ++ch)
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
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name             = "DynamicsMockPlugin";
        d.pluginFormatName = "DynamicsMockFormat";
        d.fileOrIdentifier = "dynmock://test";
        d.isInstrument     = true;
    }

private:
    DynMockMode mode;
    double      sampleRateHz   { 48000.0 };
    double      phase          { 0.0 };
    int         activeNotes    { 0 };
    int         currentVel     { 100 };
    int         currentCc1     { 100 };
    int         delayRemaining { 0 };
    int         rrCounter      { 0 };
    float       rrGain         { 1.0f };
};

class DynamicsMockFormat final : public juce::AudioPluginFormat
{
public:
    explicit DynamicsMockFormat (DynMockMode m) : mode (m) {}
    juce::String getName() const override { return "DynamicsMockFormat"; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("dynmock://"); }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }

protected:
    void createPluginInstance (const juce::PluginDescription&, double, int,
                               PluginCreationCallback cb) override
    {
        cb (std::make_unique<DynamicsMockPlugin> (mode), {});
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override
    {
        return false;
    }

private:
    DynMockMode mode;
};

}  // namespace

TEST (DynamicsProber, DetectsVelocityOnlyAndCc1OnlyDespiteRoundRobins)
{
    using namespace vstdelayest;

    auto runWithMode = [] (DynMockMode mode, schemas::ArticulationType type)
    {
        hosting::HostedPluginManager mgr;
        mgr.getFormatManager().addFormat (std::make_unique<DynamicsMockFormat> (mode));
        mgr.prepareToPlay (48000.0, 512);

        juce::PluginDescription desc;
        desc.name             = "DynamicsMockPlugin";
        desc.pluginFormatName = "DynamicsMockFormat";
        desc.fileOrIdentifier = "dynmock://test";
        const auto pluginId = mgr.loadPlugin (desc);
        EXPECT_NE (pluginId, 0u);

        schemas::Articulation art;
        art.name            = "TestArt";
        art.type            = type;
        art.range           = schemas::PlayableRange { 55, 79, 6 };
        art.prefix.settleMs = 10;

        measure::DynamicsProber::Options opts;
        opts.sampleRate      = 48000;
        opts.blockSize       = 512;
        opts.roundRobinCount = 4;
        opts.velocities      = { 30, 80, 120 };
        opts.cc1Values       = { 25, 75, 125 };
        return measure::DynamicsProber::probe (mgr, pluginId, art, opts);
    };

    // Velocity-only Short patch
    const auto velOnly = runWithMode (DynMockMode::VelocityOnly, schemas::ArticulationType::Short);
    EXPECT_TRUE  (velOnly.velocityProbed);
    EXPECT_TRUE  (velOnly.velocitySensitive);
    EXPECT_TRUE  (velOnly.cc1Probed);
    EXPECT_FALSE (velOnly.cc1Sensitive);

    // CC1-only Sustain patch
    const auto cc1Only = runWithMode (DynMockMode::Cc1Only, schemas::ArticulationType::Sustain);
    EXPECT_TRUE  (cc1Only.velocityProbed);
    EXPECT_FALSE (cc1Only.velocitySensitive);
    EXPECT_TRUE  (cc1Only.cc1Probed);
    EXPECT_TRUE  (cc1Only.cc1Sensitive);

    // Legato velocity-to-speed patch (same loudness, different transition delay)
    const auto legSpeed = runWithMode (DynMockMode::LegatoVelocitySpeedOnly, schemas::ArticulationType::Legato);
    EXPECT_TRUE  (legSpeed.velocityProbed);
    EXPECT_TRUE  (legSpeed.velocitySensitive);
    EXPECT_TRUE  (legSpeed.cc1Probed);
    EXPECT_FALSE (legSpeed.cc1Sensitive);
}

TEST (MidiBuildersAndImport, NegativeOneCcOmitsControllerEventsAndAutoProtectsPrefixCc)
{
    using namespace vstdelayest;

    // 1. appendCellCcs omits CC1/CC11 when -1 and emits when >= 0
    measure::Cell c;
    c.articulationName = "CSS Staccato";
    c.midiNote         = 60;
    c.velocity         = 80;
    c.cc1              = -1;
    c.cc11             = 127;

    juce::MidiBuffer midi;
    measure::appendCellCcs (midi, c, 0);
    int cc1Count  = 0;
    int cc11Count = 0;
    for (const auto meta : midi)
    {
        const auto msg = meta.getMessage();
        if (msg.isController() && msg.getControllerNumber() == 1)  ++cc1Count;
        if (msg.isController() && msg.getControllerNumber() == 11) ++cc11Count;
    }
    EXPECT_EQ (cc1Count,  0);
    EXPECT_EQ (cc11Count, 1);

    // 2. cellId omits __c1_ when cc1 == -1 and parseCellId decodes cc1 as nullopt
    const auto id = measure::cellId (c);
    EXPECT_EQ (id.find ("__c1_"), std::string::npos);
    EXPECT_NE (id.find ("__c11_127"), std::string::npos);
    const auto parsedId = measure::parseCellId (id);
    ASSERT_TRUE (parsedId.has_value());
    EXPECT_FALSE (parsedId->cc1.has_value());
    EXPECT_EQ (parsedId->cc11, 127);

    // 3. PlanExpansion preserves -1 without clamping to 0
    schemas::Articulation art;
    art.name         = "CSS Spiccato";
    art.type         = schemas::ArticulationType::Short;
    art.range        = schemas::PlayableRange { 60, 60, 1 };
    art.cc1Override  = std::vector<int> { -1 };
    art.cc11Override = std::vector<int> { -1 };
    schemas::MeasurementDefaults defs;
    defs.velocities        = { 80 };
    defs.repetitions       = 1;
    defs.warmupRepetitions = 0;

    const auto expanded = measure::expandArticulations ({ art }, defs);
    ASSERT_EQ (expanded.size(), 1u);
    EXPECT_EQ (expanded[0].cc1,  -1);
    EXPECT_EQ (expanded[0].cc11, -1);

    // 4. ExpressionMapImportDialog auto-sets cc1Override = {-1} when prefix sets CC1
    io::ParsedExpressionMap map;
    map.mapName = "CSS Shorts";
    io::ExpressionMapSlot slot;
    slot.name          = "Staccatissimo";
    slot.suggestedType = schemas::ArticulationType::Short;
    slot.prefix.events.push_back (schemas::CcEvent { 1, 1, 20, {} });  // CC1=20 switches articulation
    map.slots.push_back (slot);

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "CSS");
    ui::widgets::ExpressionMapImportDialog dlg (proj, nullptr, map);
    dlg.setCc1Text ("40, 80, 120");  // user typed a CC1 sweep, but prefix uses CC1 -> must stay -1!

    // Probing/staging alone must NOT touch disk until Save is clicked.
    dlg.probeSelectedSynchronously();
    EXPECT_FALSE (proj.root().getChildFile ("articulations/Staccatissimo.yaml").existsAsFile());

    // Committing writes the staged articulation to disk.
    dlg.commitStagedToDisk();
    const auto loaded = ui::pages::ArticulationFormIo::load (
        proj.root().getChildFile ("articulations/Staccatissimo.yaml"));
    ASSERT_TRUE (loaded.cc1Override.has_value());
    EXPECT_EQ (*loaded.cc1Override, (std::vector<int> { -1 }));
}

namespace
{

/** Mock plugin that stays silent on 1 held note and only produces sound when
 *  >= 2 notes are held simultaneously inside [55, 79] (like CSS Trills). */
class TwoNoteTrillOnlyMockPlugin final : public juce::AudioPluginInstance
{
public:
    TwoNoteTrillOnlyMockPlugin()
        : juce::AudioPluginInstance (
              BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true))
    {}

    const juce::String getName() const override { return "TwoNoteTrillOnlyMockPlugin"; }
    void prepareToPlay (double sr, int) override { sampleRateHz = sr; }
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        buffer.clear();
        for (const auto meta : midi)
        {
            const auto msg = meta.getMessage();
            if (msg.isAllNotesOff() || msg.isAllSoundOff())
                heldNotes.clear();
            else if (msg.isNoteOn() && msg.getVelocity() > 0)
            {
                const int n = msg.getNoteNumber();
                if (n >= 55 && n <= 79)
                    heldNotes.insert (n);
            }
            else if (msg.isNoteOff())
                heldNotes.erase (msg.getNoteNumber());
        }

        if (heldNotes.size() < 2u)
            return;

        const double phaseInc = 2.0 * juce::MathConstants<double>::pi * 440.0 / sampleRateHz;
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float s = 0.25f * static_cast<float> (std::sin (phase));
            phase += phaseInc;
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                buffer.setSample (ch, i, s);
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
    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name             = "TwoNoteTrillOnlyMockPlugin";
        d.pluginFormatName = "TwoNoteTrillOnlyFormat";
        d.fileOrIdentifier = "trillmock://test";
        d.isInstrument     = true;
    }

private:
    double        sampleRateHz { 48000.0 };
    double        phase        { 0.0 };
    std::set<int> heldNotes;
};

class TwoNoteTrillOnlyFormat final : public juce::AudioPluginFormat
{
public:
    juce::String getName() const override { return "TwoNoteTrillOnlyFormat"; }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool fileMightContainThisPluginType (const juce::String& id) override { return id.startsWith ("trillmock://"); }
    juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }

protected:
    void createPluginInstance (const juce::PluginDescription&, double, int,
                               PluginCreationCallback cb) override
    {
        cb (std::make_unique<TwoNoteTrillOnlyMockPlugin>(), {});
    }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
};

}  // namespace

TEST (ExpressionMapImportDialog, FallsBackToTwoNoteTrillWhenSingleNoteProbeIsSilent)
{
    using namespace vstdelayest;

    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<TwoNoteTrillOnlyFormat>());
    mgr.prepareToPlay (48000.0, 512);

    juce::PluginDescription desc;
    desc.name             = "TwoNoteTrillOnlyMockPlugin";
    desc.pluginFormatName = "TwoNoteTrillOnlyFormat";
    desc.fileOrIdentifier = "trillmock://test";
    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    io::ParsedExpressionMap map;
    map.mapName = "CSS Trills";
    io::ExpressionMapSlot slot;
    slot.name          = "Legato Trill";
    slot.suggestedType = schemas::ArticulationType::Legato;  // initially classified as Legato!
    map.slots.push_back (slot);

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "CSS");
    ui::widgets::ExpressionMapImportDialog dlg (proj, &mgr, map);
    dlg.setProbeRangeEnabled (true);
    dlg.setProbeRoundRobinEnabled (false);
    dlg.setPruneDynamicsEnabled (false);
    dlg.executeImportSynchronously();

    const auto loaded = ui::pages::ArticulationFormIo::load (
        proj.root().getChildFile ("articulations/Legato Trill.yaml"));
    EXPECT_EQ (loaded.type, schemas::ArticulationType::Trill);
    EXPECT_EQ (loaded.range.low,  55);
    EXPECT_EQ (loaded.range.high, 79);
    ASSERT_TRUE (loaded.legato.has_value());
    EXPECT_EQ (loaded.legato->intervals, (std::vector<int> { 2 }));
}

TEST (FindRangesDialog, UpdatesAllRangesAndPreservesStepAndMetadata)
{
    using namespace vstdelayest;

    // Mock Violas plugin: playable range C3 (48) .. C6 (84).
    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<RangeMockFormat> (48, 84));
    mgr.prepareToPlay (48000.0, 512);

    juce::PluginDescription desc;
    desc.name             = "ViolasMock";
    desc.pluginFormatName = "RangeMockFormat";
    desc.fileOrIdentifier = "rangemock://violas";
    const auto pluginId = mgr.loadPlugin (desc);
    ASSERT_NE (pluginId, 0u);

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "CSS Violas");
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();

    // Seed two articulations copied from Violins (G3=55 .. E6=88, step=5)
    // with overrides and non-form metadata that must survive.
    schemas::Articulation longArt;
    longArt.name               = "Long";
    longArt.type               = schemas::ArticulationType::Sustain;
    longArt.range              = { 55, 88, 5 };
    longArt.velocitiesOverride = std::vector<int> { 80 };
    longArt.prefix.events.emplace_back (schemas::NoteEvent { 1, 24, 1, 50, "" });
    const auto longFile = artDir.getChildFile ("Long.yaml");
    ui::pages::ArticulationFormIo::save (longFile, longArt);
    io::YamlIO::mutate (longFile, [] (YAML::Node& root) {
        root["chosen_track_delay_ms"] = 42.0;
    });

    schemas::Articulation spiccArt;
    spiccArt.name        = "Spiccato";
    spiccArt.type        = schemas::ArticulationType::Short;
    spiccArt.range       = { 55, 88, 3 };
    spiccArt.cc1Override = std::vector<int> { -1 };
    const auto spiccFile = artDir.getChildFile ("Spiccato.yaml");
    ui::pages::ArticulationFormIo::save (spiccFile, spiccArt);

    bool savedCallbackFired = false;
    ui::widgets::FindRangesDialog dlg (
        proj, &mgr, [&] { savedCallbackFired = true; }, /*autoStart*/ false);
    EXPECT_EQ (dlg.getRowCount(), 2);

    dlg.probeSynchronously();
    EXPECT_EQ (dlg.getFoundCount(), 2);

    // Transactional: disk is untouched until commitToDisk() is called.
    EXPECT_EQ (ui::pages::ArticulationFormIo::load (longFile).range.low, 55);
    EXPECT_FALSE (savedCallbackFired);

    dlg.commitToDisk();
    EXPECT_TRUE (savedCallbackFired);

    const auto loadedLong = ui::pages::ArticulationFormIo::load (longFile);
    EXPECT_EQ (loadedLong.range.low,  48);
    EXPECT_EQ (loadedLong.range.high, 84);
    EXPECT_EQ (loadedLong.range.step, 5);  // preserved by "Keep existing"
    ASSERT_TRUE (loadedLong.velocitiesOverride.has_value());
    EXPECT_EQ (*loadedLong.velocitiesOverride, (std::vector<int> { 80 }));
    ASSERT_TRUE (loadedLong.chosenTrackDelayMs.has_value());
    EXPECT_DOUBLE_EQ (*loadedLong.chosenTrackDelayMs, 42.0);

    const auto loadedSpicc = ui::pages::ArticulationFormIo::load (spiccFile);
    EXPECT_EQ (loadedSpicc.range.low,  48);
    EXPECT_EQ (loadedSpicc.range.high, 84);
    EXPECT_EQ (loadedSpicc.range.step, 3);
    ASSERT_TRUE (loadedSpicc.cc1Override.has_value());
    EXPECT_EQ (*loadedSpicc.cc1Override, (std::vector<int> { -1 }));
}

TEST (FindRangesDialog, ExplicitStepOverridesExistingStep)
{
    using namespace vstdelayest;

    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<RangeMockFormat> (48, 84));
    mgr.prepareToPlay (48000.0, 512);

    juce::PluginDescription desc;
    desc.name             = "ViolasMock";
    desc.pluginFormatName = "RangeMockFormat";
    desc.fileOrIdentifier = "rangemock://violas-step";
    ASSERT_NE (mgr.loadPlugin (desc), 0u);

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "CSS Violas");
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();

    schemas::Articulation art;
    art.name  = "Long";
    art.type  = schemas::ArticulationType::Sustain;
    art.range = { 55, 88, 7 };
    const auto artFile = artDir.getChildFile ("Long.yaml");
    ui::pages::ArticulationFormIo::save (artFile, art);

    ui::widgets::FindRangesDialog dlg (proj, &mgr, {}, /*autoStart*/ false);
    dlg.probeSynchronously();
    dlg.setStepMode (4);
    dlg.commitToDisk();

    const auto loaded = ui::pages::ArticulationFormIo::load (artFile);
    EXPECT_EQ (loaded.range.low,  48);
    EXPECT_EQ (loaded.range.high, 84);
    EXPECT_EQ (loaded.range.step, 4);
}

TEST (FindRangesDialog, SilentPluginLeavesExistingRangesUnchanged)
{
    using namespace vstdelayest;

    hosting::HostedPluginManager mgr;
    mgr.getFormatManager().addFormat (std::make_unique<RangeMockFormat> (48, 84, /*silent*/ true));
    mgr.prepareToPlay (48000.0, 512);

    juce::PluginDescription desc;
    desc.name             = "SilentMock";
    desc.pluginFormatName = "RangeMockFormat";
    desc.fileOrIdentifier = "rangemock://silent";
    ASSERT_NE (mgr.loadPlugin (desc), 0u);

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "CSS Violas");
    const auto artDir = proj.root().getChildFile ("articulations");
    artDir.createDirectory();

    schemas::Articulation art;
    art.name  = "Long";
    art.type  = schemas::ArticulationType::Sustain;
    art.range = { 55, 88, 6 };
    const auto artFile = artDir.getChildFile ("Long.yaml");
    ui::pages::ArticulationFormIo::save (artFile, art);

    ui::widgets::FindRangesDialog dlg (proj, &mgr, {}, /*autoStart*/ false);
    dlg.probeSynchronously();
    EXPECT_EQ (dlg.getFoundCount(), 0);
    dlg.commitToDisk();

    const auto loaded = ui::pages::ArticulationFormIo::load (artFile);
    EXPECT_EQ (loaded.range.low,  55);
    EXPECT_EQ (loaded.range.high, 88);
    EXPECT_EQ (loaded.range.step, 6);
}

TEST (ExpressionMapImportDialog, AppliesSamplingProfileAndProtectsCc1OffForShorts)
{
    using namespace vstdelayest;

    io::ParsedExpressionMap map;
    map.mapName = "Strings";

    io::ExpressionMapSlot shortSlot;
    shortSlot.name          = "Spiccato";
    shortSlot.suggestedType = schemas::ArticulationType::Short;
    map.slots.push_back (shortSlot);

    io::ExpressionMapSlot legatoSlot;
    legatoSlot.name          = "Legato";
    legatoSlot.suggestedType = schemas::ArticulationType::Legato;
    map.slots.push_back (legatoSlot);

    ScopedTempDir tmp;
    auto proj = project::ProjectScaffold::create (tmp.root(), "Strings");

    ui::widgets::ExpressionMapImportDialog dlg (proj, nullptr, map);
    dlg.setCc1OffForShorts();
    dlg.setSamplingProfile ("balanced");
    dlg.executeImportSynchronously();

    const auto artDir = proj.root().getChildFile ("articulations");
    const auto spicc  = ui::pages::ArticulationFormIo::load (artDir.getChildFile ("Spiccato.yaml"));
    const auto leg    = ui::pages::ArticulationFormIo::load (artDir.getChildFile ("Legato.yaml"));

    ASSERT_TRUE (spicc.velocitiesOverride.has_value());
    EXPECT_EQ (*spicc.velocitiesOverride, (std::vector<int> { 40, 80, 110 }));
    ASSERT_TRUE (spicc.cc1Override.has_value());
    EXPECT_EQ (*spicc.cc1Override, (std::vector<int> { -1 }));
    ASSERT_TRUE (spicc.repetitionsOverride.has_value());
    EXPECT_EQ (*spicc.repetitionsOverride, 4);
    ASSERT_TRUE (spicc.warmupRepetitionsOverride.has_value());
    EXPECT_EQ (*spicc.warmupRepetitionsOverride, 1);

    ASSERT_TRUE (leg.velocitiesOverride.has_value());
    EXPECT_EQ (*leg.velocitiesOverride, (std::vector<int> { 40, 80, 110 }));
    ASSERT_TRUE (leg.legato.has_value());
    EXPECT_EQ (leg.legato->intervals, (std::vector<int> { 2, 7 }));
}
