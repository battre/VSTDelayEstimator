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
// Tests for ArticulationFormIo.
//
// Load/save round-trips that touch disk; verifies that save preserves
// analyze / audition fields already present in the YAML.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/app/MidiLearn.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/ui/PageCommon.h>
#include <audio_plugin/ui/pages/ArticulationFormIo.h>
#include <audio_plugin/ui/widgets/LegatoOnsetDetectorPicker.h>
#include <audio_plugin/ui/widgets/MidiEventListEditor.h>
#include <audio_plugin/ui/widgets/RangeNotePicker.h>
#include <audio_plugin/ui/widgets/OnsetDetectorPicker.h>
#include <audio_plugin/ui/widgets/SustainOnsetDetectorPicker.h>

namespace
{
class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_formio").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File file (const juce::String& name) const
    {
        return dir.getChildFile (name);
    }
private:
    juce::File dir;
};
}  // namespace

// ── ArticulationFormIo ───────────────────────────────────────────────────────

TEST (ArticulationFormIo, NewFileWritesEverythingThrough)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto path = tmp.file ("legato.yaml");

    schemas::Articulation art;
    art.name      = "legato";
    art.type      = schemas::ArticulationType::Legato;
    art.prefix.events    = { schemas::CcEvent { 1, 1, 64, "" } };
    art.prefix.settleMs  = 250;
    art.range = { 60, 84, 2 };

    ui::pages::ArticulationFormIo::save (path, art);
    EXPECT_TRUE (path.existsAsFile());

    const auto reloaded = ui::pages::ArticulationFormIo::load (path);
    EXPECT_EQ (reloaded.name, "legato");
    EXPECT_EQ (reloaded.type, schemas::ArticulationType::Legato);
    EXPECT_EQ (reloaded.prefix.settleMs, 250);
    EXPECT_EQ (reloaded.range.high, 84);
    ASSERT_EQ (reloaded.prefix.events.size(), 1u);
}

TEST (ArticulationFormIo, SavePreservesAnalyzeAndAuditionFields)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto path = tmp.file ("art.yaml");

    // Pre-populate with non-form fields the form must NOT touch.
    {
        schemas::Articulation seed;
        seed.patch = "../patch.yaml";
        seed.name = "user-edited";
        seed.type = schemas::ArticulationType::Sustain;
        seed.range = { 60, 84, 2 };
        schemas::RoundRobinReport rr;
        rr.count               = 4;
        rr.ordering            = "cyclic";
        rr.hitsProbed          = 12;
        rr.strikes             = 3;
        rr.hitMaxWithoutStrike = false;
        rr.lastProbedAt        = "2026-04-01T12:00:00Z";
        seed.roundRobin = rr;
        seed.recommendedTrackDelayMs = -38;
        seed.recommendedTrackDelayMsByVelocity = { { 40, -52 }, { 80, -38 } };
        seed.chosenTrackDelayMs = -34;
        io::YamlIO::saveAtomic (path, YAML::convert<schemas::Articulation>::encode (seed));
    }

    // The form changes the user-editable fields only.
    schemas::Articulation formView;
    formView.name = "user-edited";
    formView.type = schemas::ArticulationType::Sustain;
    formView.range = { 55, 90, 3 };       // user widened the range
    formView.prefix.settleMs = 400;       // and bumped the settle time
    // patch / round_robin / recommended_* / chosen_* are not populated in
    // formView at all — that's the whole point: the form doesn't own them.

    ui::pages::ArticulationFormIo::save (path, formView);

    const auto reloaded = ui::pages::ArticulationFormIo::load (path);
    EXPECT_EQ   (reloaded.patch,                                "../patch.yaml");
    EXPECT_EQ   (reloaded.name,                                 "user-edited");
    EXPECT_EQ   (reloaded.range.low,                            55);
    EXPECT_EQ   (reloaded.range.high,                           90);
    EXPECT_EQ   (reloaded.prefix.settleMs,                      400);
    ASSERT_TRUE (reloaded.roundRobin.has_value());
    EXPECT_EQ   (reloaded.roundRobin->count,                    4);
    EXPECT_EQ   (reloaded.roundRobin->ordering,                 "cyclic");
    EXPECT_EQ   (reloaded.roundRobin->hitsProbed,               12);
    EXPECT_EQ   (reloaded.roundRobin->strikes,                  3);
    EXPECT_FALSE (reloaded.roundRobin->hitMaxWithoutStrike);
    EXPECT_EQ   (reloaded.roundRobin->lastProbedAt,             "2026-04-01T12:00:00Z");
    EXPECT_EQ   (reloaded.recommendedTrackDelayMs.value_or (0), -38);
    EXPECT_EQ   (reloaded.chosenTrackDelayMs.value_or (0),      -34);
    ASSERT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.size(), 2u);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (80), -38);
}

TEST (ArticulationFormIo, SaveRenamedPreservesNonFormFieldsAndDeletesSource)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto oldPath = tmp.file ("old-name.yaml");
    const auto newPath = tmp.file ("new-name.yaml");

    {
        schemas::Articulation seed;
        seed.patch = "../patch.yaml";
        seed.name  = "old-name";
        seed.type  = schemas::ArticulationType::Sustain;
        seed.range = { 60, 84, 2 };
        schemas::RoundRobinReport rr;
        rr.count        = 3;
        rr.ordering     = "random";
        rr.hitsProbed   = 10;
        rr.strikes      = 2;
        rr.lastProbedAt = "2026-04-02T15:30:00Z";
        seed.roundRobin = rr;
        seed.recommendedTrackDelayMs = -42;
        seed.recommendedTrackDelayMsByVelocity = { { 40, -55 }, { 100, -36 } };
        seed.chosenTrackDelayMs = -40;
        io::YamlIO::saveAtomic (oldPath, YAML::convert<schemas::Articulation>::encode (seed));
    }

    schemas::Articulation formView;
    formView.name            = "new-name";
    formView.type            = schemas::ArticulationType::Short;
    formView.range           = { 48, 72, 1 };
    formView.prefix.settleMs = 350;

    ui::pages::ArticulationFormIo::saveRenamed (oldPath, newPath, formView);

    EXPECT_FALSE (oldPath.existsAsFile());
    ASSERT_TRUE  (newPath.existsAsFile());

    const auto reloaded = ui::pages::ArticulationFormIo::load (newPath);
    EXPECT_EQ   (reloaded.patch,                                "../patch.yaml");
    EXPECT_EQ   (reloaded.name,                                 "new-name");
    EXPECT_EQ   (reloaded.type,                                 schemas::ArticulationType::Short);
    EXPECT_EQ   (reloaded.range.low,                            48);
    EXPECT_EQ   (reloaded.range.high,                           72);
    EXPECT_EQ   (reloaded.prefix.settleMs,                      350);
    ASSERT_TRUE (reloaded.roundRobin.has_value());
    EXPECT_EQ   (reloaded.roundRobin->count,                    3);
    EXPECT_EQ   (reloaded.roundRobin->ordering,                 "random");
    EXPECT_EQ   (reloaded.roundRobin->hitsProbed,               10);
    EXPECT_EQ   (reloaded.roundRobin->strikes,                  2);
    EXPECT_EQ   (reloaded.roundRobin->lastProbedAt,             "2026-04-02T15:30:00Z");
    EXPECT_EQ   (reloaded.recommendedTrackDelayMs.value_or (0), -42);
    EXPECT_EQ   (reloaded.chosenTrackDelayMs.value_or (0),      -40);
    ASSERT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.size(), 2u);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (40),  -55);
    EXPECT_EQ   (reloaded.recommendedTrackDelayMsByVelocity.at (100), -36);
}

TEST (ArticulationFormIo, SaveDropsLegatoBlockWhenFormSwitchesAwayFromLegato)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto path = tmp.file ("art.yaml");

    schemas::Articulation seed;
    seed.name = "morph";
    seed.type = schemas::ArticulationType::Legato;
    schemas::LegatoConfig l;
    l.holdFirstMs = 1'000;
    l.intervals = { 1, 2 };
    l.directions = { schemas::LegatoDirection::Up };
    seed.legato = l;
    io::YamlIO::saveAtomic (path, YAML::convert<schemas::Articulation>::encode (seed));

    // User flips to sustain — legato block should drop.
    schemas::Articulation formView;
    formView.name = "morph";
    formView.type = schemas::ArticulationType::Sustain;
    formView.range = seed.range;
    ui::pages::ArticulationFormIo::save (path, formView);

    const auto reloaded = ui::pages::ArticulationFormIo::load (path);
    EXPECT_EQ   (reloaded.type, schemas::ArticulationType::Sustain);
    EXPECT_FALSE (reloaded.legato.has_value());
}

TEST (ArticulationFormIo, SaveAndSaveRenamedPreserveCcRamp)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    const auto oldPath = tmp.file ("swell.yaml");
    const auto newPath = tmp.file ("swell-renamed.yaml");

    schemas::CcRampConfig ramp;
    ramp.ccNumber   = 1;
    ramp.startValue = 25;
    ramp.peakValue  = 125;
    ramp.rampUpMs   = 900;
    ramp.rampDownMs = 600;

    {
        schemas::Articulation seed;
        seed.name   = "swell";
        seed.type   = schemas::ArticulationType::Sustain;
        seed.ccRamp = ramp;
        io::YamlIO::saveAtomic (oldPath, YAML::convert<schemas::Articulation>::encode (seed));
    }

    // Form save without ccRamp populated must preserve cc_ramp on disk.
    schemas::Articulation formView;
    formView.name            = "swell";
    formView.type            = schemas::ArticulationType::Sustain;
    formView.prefix.settleMs = 300;
    ui::pages::ArticulationFormIo::save (oldPath, formView);

    const auto afterSave = ui::pages::ArticulationFormIo::load (oldPath);
    ASSERT_TRUE (afterSave.ccRamp.has_value());
    EXPECT_EQ (*afterSave.ccRamp, ramp);
    EXPECT_EQ (afterSave.prefix.settleMs, 300);

    // saveRenamed must also preserve cc_ramp on the new file.
    formView.name = "swell-renamed";
    ui::pages::ArticulationFormIo::saveRenamed (oldPath, newPath, formView);
    EXPECT_FALSE (oldPath.existsAsFile());
    const auto afterRename = ui::pages::ArticulationFormIo::load (newPath);
    ASSERT_TRUE (afterRename.ccRamp.has_value());
    EXPECT_EQ (*afterRename.ccRamp, ramp);
}

// ── OnsetDetectorPicker round-trip preservation ──────────────────────────────

TEST (LegatoOnsetDetectorPicker, RoundTripPreservesUnexposedFieldsAndBalanceThreshold)
{
    using namespace vstdelayest;
    ui::widgets::LegatoOnsetDetectorPicker picker (/*includeAuto*/ false);

    schemas::LegatoOnsetConfig in;
    in.kind                    = "harmonic_energy_balance";
    in.pitchConfidence         = 0.65f;
    in.arrivalCentsTolerance   = 18.0f;
    in.arrivalSustainMs        = 65;
    in.departureCentsTolerance = 32.0f;
    in.slopeDtPeakFraction     = 0.42f;
    in.spectralFftSize         = 4096;
    in.spectralHopSize         = 512;
    in.numHarmonics            = 8;
    in.bandwidthCents          = 35.0f;
    in.fluxDtPeakFraction      = 0.27f;
    in.balanceThreshold        = 0.68f;

    picker.setFromSchema (in);

    // Selecting HarmonicEnergyBalance exposes the BalanceThreshold slider,
    // so preferred height should exceed PitchMidpointCrossing (which has no
    // parameter sliders).
    const int balanceHeight = picker.getPreferredHeight();
    picker.setKind (measure::LegatoOnsetDetectorKind::PitchMidpointCrossing);
    const int midpointHeight = picker.getPreferredHeight();
    EXPECT_GT (balanceHeight, midpointHeight);
    picker.setKind (measure::LegatoOnsetDetectorKind::HarmonicEnergyBalance);

    const auto out = picker.toSchema();
    EXPECT_EQ       (out.kind,                    in.kind);
    EXPECT_FLOAT_EQ (out.pitchConfidence,         in.pitchConfidence);
    EXPECT_FLOAT_EQ (out.arrivalCentsTolerance,   in.arrivalCentsTolerance);
    EXPECT_EQ       (out.arrivalSustainMs,        in.arrivalSustainMs);
    EXPECT_FLOAT_EQ (out.departureCentsTolerance, in.departureCentsTolerance);
    EXPECT_FLOAT_EQ (out.slopeDtPeakFraction,     in.slopeDtPeakFraction);
    EXPECT_EQ       (out.spectralFftSize,         in.spectralFftSize);
    EXPECT_EQ       (out.spectralHopSize,         in.spectralHopSize);
    EXPECT_EQ       (out.numHarmonics,            in.numHarmonics);
    EXPECT_FLOAT_EQ (out.bandwidthCents,          in.bandwidthCents);
    EXPECT_FLOAT_EQ (out.fluxDtPeakFraction,      in.fluxDtPeakFraction);
    EXPECT_FLOAT_EQ (out.balanceThreshold,        in.balanceThreshold);

    const auto params = picker.getParams();
    EXPECT_FLOAT_EQ (params.balanceThreshold, in.balanceThreshold);
    EXPECT_FLOAT_EQ (params.pitchConfidence,  in.pitchConfidence);
    EXPECT_EQ       (params.spectralFftSize,  in.spectralFftSize);
    EXPECT_EQ       (params.numHarmonics,     in.numHarmonics);
}

TEST (OnsetDetectorPicker, RoundTripPreservesUnexposedFields)
{
    using namespace vstdelayest;
    ui::widgets::OnsetDetectorPicker picker (/*includeAuto*/ false);

    schemas::ShortOnsetConfig in;
    in.kind                    = "spectral_flux";
    in.absoluteDbfs            = -35.0f;
    in.peakRelativeDbBelowPeak = -14.0f;
    in.rmsWindowMs             = 6;
    in.rmsHopMs                = 3;      // custom, not rmsWindowMs / 3
    in.rmsRiseRatio            = 3.25;   // unexposed
    in.rmsDtPeakFraction       = 0.45;
    in.rmsPeakFloorDb          = -24.0;
    in.spectralFftSize         = 2048;   // unexposed
    in.spectralHopSize         = 512;    // unexposed
    in.spectralFluxRiseFactor  = 2.5;
    in.hfcRiseFactor           = 3.0;
    in.highPassCutoffHz        = 250.0;

    picker.setFromSchema (in);
    const auto out = picker.toSchema();

    EXPECT_EQ       (out.kind,                    in.kind);
    EXPECT_FLOAT_EQ (out.absoluteDbfs,            in.absoluteDbfs);
    EXPECT_FLOAT_EQ (out.peakRelativeDbBelowPeak, in.peakRelativeDbBelowPeak);
    EXPECT_EQ       (out.rmsWindowMs,             in.rmsWindowMs);
    EXPECT_EQ       (out.rmsHopMs,                in.rmsHopMs);
    EXPECT_DOUBLE_EQ (out.rmsRiseRatio,           in.rmsRiseRatio);
    EXPECT_DOUBLE_EQ (out.rmsDtPeakFraction,      in.rmsDtPeakFraction);
    EXPECT_DOUBLE_EQ (out.rmsPeakFloorDb,         in.rmsPeakFloorDb);
    EXPECT_EQ       (out.spectralFftSize,         in.spectralFftSize);
    EXPECT_EQ       (out.spectralHopSize,         in.spectralHopSize);
    EXPECT_DOUBLE_EQ (out.spectralFluxRiseFactor, in.spectralFluxRiseFactor);
    EXPECT_DOUBLE_EQ (out.hfcRiseFactor,          in.hfcRiseFactor);
    EXPECT_DOUBLE_EQ (out.highPassCutoffHz,       in.highPassCutoffHz);
}

TEST (SustainOnsetDetectorPicker, RoundTripPreservesUnexposedFields)
{
    using namespace vstdelayest;
    ui::widgets::SustainOnsetDetectorPicker picker (/*includeAuto*/ false);

    schemas::SustainOnsetConfig in;
    in.kind                  = "spectral_flux_peak";
    in.rmsWindowMs           = 16;     // unexposed
    in.sustainPercent        = 0.85f;
    in.rmsDtPeakFraction     = 0.40f;
    in.rmsPeakFloorDb        = -36.0f;
    in.pitchConfidence       = 0.72f;  // unexposed
    in.arrivalCentsTolerance = 35.0f;
    in.arrivalSustainMs      = 80;
    in.spectralFftSize       = 4096;   // unexposed
    in.spectralHopSize       = 512;    // unexposed
    in.fluxDtPeakFraction    = 0.35f;

    picker.setFromSchema (in);
    const auto out = picker.toSchema();

    EXPECT_EQ       (out.kind,                  in.kind);
    EXPECT_EQ       (out.rmsWindowMs,           in.rmsWindowMs);
    EXPECT_FLOAT_EQ (out.sustainPercent,        in.sustainPercent);
    EXPECT_FLOAT_EQ (out.rmsDtPeakFraction,     in.rmsDtPeakFraction);
    EXPECT_FLOAT_EQ (out.rmsPeakFloorDb,        in.rmsPeakFloorDb);
    EXPECT_FLOAT_EQ (out.pitchConfidence,       in.pitchConfidence);
    EXPECT_FLOAT_EQ (out.arrivalCentsTolerance, in.arrivalCentsTolerance);
    EXPECT_EQ       (out.arrivalSustainMs,      in.arrivalSustainMs);
    EXPECT_EQ       (out.spectralFftSize,       in.spectralFftSize);
    EXPECT_EQ       (out.spectralHopSize,       in.spectralHopSize);
    EXPECT_FLOAT_EQ (out.fluxDtPeakFraction,    in.fluxDtPeakFraction);
}

// ── PageCommon CSV parsing & clamping ────────────────────────────────────────

TEST (PageCommon, CsvToIntsSkipsNonNumericTokens)
{
    using namespace vstdelayest::ui::common;
    EXPECT_EQ (csvToInts ("40, abc, 80, 12x, -5, +12, 99999999999999999999"),
               (std::vector<int> { 40, 80, -5, 12 }));
    EXPECT_TRUE (csvToInts ("abc, , ---, +").empty());
}

TEST (PageCommon, CsvToClampedIntsEnforcesBounds)
{
    using namespace vstdelayest::ui::common;
    // Velocities: 1..127
    EXPECT_EQ (csvToClampedInts ("0, 1, 64, 128, -10, nope", 1, 127),
               (std::vector<int> { 1, 1, 64, 127, 1 }));
    // CCs: 0..127
    EXPECT_EQ (csvToClampedInts ("-5, 0, 80, 200", 0, 127),
               (std::vector<int> { 0, 0, 80, 127 }));
    // Legato intervals: 1..127
    EXPECT_EQ (csvToClampedInts ("0, 2, 7, 200", 1, 127),
               (std::vector<int> { 1, 2, 7, 127 }));
}

// ── Copy range & Reset CCs to all articulations ──────────────────────────────

TEST (ArticulationFormIo, CopyRangeAndResetCcsToAllPreservesNonFormAndPerArticulationFields)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;

    const auto srcPath  = tmp.file ("sustain.yaml");
    const auto tgt1Path = tmp.file ("staccato.yaml");
    const auto tgt2Path = tmp.file ("legato.yaml");

    {
        schemas::Articulation src;
        src.name     = "Sustain";
        src.type     = schemas::ArticulationType::Sustain;
        src.range    = { 36, 72, 2 };
        src.resetCcs = { { 1, 10, "orig" } };
        io::YamlIO::saveAtomic (srcPath, YAML::convert<schemas::Articulation>::encode (src));
    }
    {
        schemas::Articulation t1;
        t1.patch          = "../patch.yaml";
        t1.name           = "Staccato";
        t1.type           = schemas::ArticulationType::Short;
        t1.prefix.events  = { schemas::NoteEvent { 1, 24, 100, 50, "ks" } };
        t1.range          = { 60, 72, 1 };
        t1.resetCcs       = { { 11, 127, "old" } };
        schemas::RoundRobinReport rr;
        rr.count          = 4;
        rr.ordering       = "cyclic";
        rr.hitsProbed     = 12;
        rr.strikes        = 3;
        rr.lastProbedAt   = "2026-04-01T12:00:00Z";
        t1.roundRobin     = rr;
        t1.recommendedTrackDelayMs = -35;
        t1.recommendedTrackDelayMsByVelocity = { { 40, -45 }, { 100, -30 } };
        t1.chosenTrackDelayMs = -32;
        io::YamlIO::saveAtomic (tgt1Path, YAML::convert<schemas::Articulation>::encode (t1));
    }
    {
        schemas::Articulation t2;
        t2.patch          = "../patch.yaml";
        t2.name           = "Legato";
        t2.type           = schemas::ArticulationType::Legato;
        t2.range          = { 60, 80, 2 };
        schemas::LegatoConfig leg;
        leg.holdFirstMs   = 1'200;
        leg.intervals     = { 2, 5, 7 };
        leg.directions    = { schemas::LegatoDirection::Up, schemas::LegatoDirection::Down };
        t2.legato         = leg;
        t2.recommendedTrackDelayMs = -120;
        io::YamlIO::saveAtomic (tgt2Path, YAML::convert<schemas::Articulation>::encode (t2));
    }

    const schemas::PlayableRange newRange { 48, 84, 3 };
    const std::vector<schemas::ResetCc> newResetCcs {
        { 64, 0, "sustain off" },
        { 1, 64, "mod mid" }
    };

    const auto outcome = ui::pages::ArticulationFormIo::copyRangeAndResetCcsToAll (
        srcPath, { srcPath, tgt1Path, tgt2Path }, newRange, newResetCcs);

    EXPECT_EQ (outcome.updated, 2);
    EXPECT_EQ (outcome.failed,  0);

    // Source file is skipped and stays untouched.
    const auto reloadedSrc = ui::pages::ArticulationFormIo::load (srcPath);
    EXPECT_EQ (reloadedSrc.range, (schemas::PlayableRange { 36, 72, 2 }));
    ASSERT_EQ (reloadedSrc.resetCcs.size(), 1u);
    EXPECT_EQ (reloadedSrc.resetCcs[0].controller, 1);

    // Target 1 gets new range & resetCcs while preserving its own form & non-form fields.
    const auto reloadedT1 = ui::pages::ArticulationFormIo::load (tgt1Path);
    EXPECT_EQ   (reloadedT1.range, newRange);
    EXPECT_EQ   (reloadedT1.resetCcs, newResetCcs);
    EXPECT_EQ   (reloadedT1.name,  "Staccato");
    EXPECT_EQ   (reloadedT1.type,  schemas::ArticulationType::Short);
    EXPECT_EQ   (reloadedT1.patch, "../patch.yaml");
    ASSERT_EQ   (reloadedT1.prefix.events.size(), 1u);
    ASSERT_TRUE (std::holds_alternative<schemas::NoteEvent> (reloadedT1.prefix.events[0]));
    EXPECT_EQ   (std::get<schemas::NoteEvent> (reloadedT1.prefix.events[0]).note, 24);
    ASSERT_TRUE (reloadedT1.roundRobin.has_value());
    EXPECT_EQ   (reloadedT1.roundRobin->count, 4);
    EXPECT_EQ   (reloadedT1.roundRobin->ordering, "cyclic");
    EXPECT_EQ   (reloadedT1.recommendedTrackDelayMs.value_or (0), -35);
    EXPECT_EQ   (reloadedT1.chosenTrackDelayMs.value_or (0),      -32);
    ASSERT_EQ   (reloadedT1.recommendedTrackDelayMsByVelocity.size(), 2u);
    EXPECT_EQ   (reloadedT1.recommendedTrackDelayMsByVelocity.at (40), -45);

    // Target 2 gets new range & resetCcs while preserving legato config & recommendation.
    const auto reloadedT2 = ui::pages::ArticulationFormIo::load (tgt2Path);
    EXPECT_EQ   (reloadedT2.range, newRange);
    EXPECT_EQ   (reloadedT2.resetCcs, newResetCcs);
    EXPECT_EQ   (reloadedT2.name, "Legato");
    EXPECT_EQ   (reloadedT2.type, schemas::ArticulationType::Legato);
    ASSERT_TRUE (reloadedT2.legato.has_value());
    EXPECT_EQ   (reloadedT2.legato->holdFirstMs, 1'200);
    EXPECT_EQ   (reloadedT2.recommendedTrackDelayMs.value_or (0), -120);
}

// ── MidiEventListEditor ──────────────────────────────────────────────────────

namespace
{

juce::TextButton* findButtonByText (juce::Component& root, const juce::String& text)
{
    for (int i = 0; i < root.getNumChildComponents(); ++i)
    {
        auto* child = root.getChildComponent (i);
        if (auto* btn = dynamic_cast<juce::TextButton*> (child))
            if (btn->getButtonText() == text)
                return btn;
        if (auto* nested = findButtonByText (*child, text))
            return nested;
    }
    return nullptr;
}

}  // namespace

TEST (MidiEventListEditor, CcOnlyModeHidesNonCcButtonsAndFiltersEvents)
{
    using namespace vstdelayest;
    ui::widgets::MidiEventListEditor editor ("Reset CCs", /*ccOnly*/ true);
    EXPECT_TRUE (editor.isCcOnly());

    auto* addCc   = findButtonByText (editor, "+ CC");
    auto* addNote = findButtonByText (editor, "+ Note");
    auto* addPc   = findButtonByText (editor, "+ Program");
    ASSERT_NE (addCc,   nullptr);
    ASSERT_NE (addNote, nullptr);
    ASSERT_NE (addPc,   nullptr);

    EXPECT_TRUE  (addCc->isVisible());
    EXPECT_FALSE (addNote->isVisible());
    EXPECT_FALSE (addPc->isVisible());

    editor.setEvents ({
        schemas::CcEvent { 1, 64, 0, "sustain off" },
        schemas::NoteEvent { 1, 24, 100, 50, "ks" },
        schemas::ProgramChangeEvent { 1, 5, "pc" }
    });
    const auto filtered = editor.getEvents();
    ASSERT_EQ   (filtered.size(), 1u);
    ASSERT_TRUE (std::holds_alternative<schemas::CcEvent> (filtered[0]));
    EXPECT_EQ   (std::get<schemas::CcEvent> (filtered[0]).controller, 64);
    EXPECT_EQ   (std::get<schemas::CcEvent> (filtered[0]).comment, "sustain off");

    // Switching ccOnly off reveals all buttons and allows mixed events;
    // turning it back on strips non-CC rows.
    editor.setCcOnly (false);
    EXPECT_TRUE (addNote->isVisible());
    EXPECT_TRUE (addPc->isVisible());
    editor.setEvents ({
        schemas::CcEvent { 1, 1, 64, "" },
        schemas::NoteEvent { 1, 24, 100, 50, "" }
    });
    EXPECT_EQ (editor.getEvents().size(), 2u);

    editor.setCcOnly (true);
    EXPECT_FALSE (addNote->isVisible());
    EXPECT_FALSE (addPc->isVisible());
    ASSERT_EQ    (editor.getEvents().size(), 1u);
    EXPECT_TRUE  (std::holds_alternative<schemas::CcEvent> (editor.getEvents()[0]));
}

TEST (MidiEventListEditor, NoteRowFormatsNoteNameAndWiresMidiLearn)
{
    using namespace vstdelayest;
    EXPECT_EQ (ui::widgets::MidiEventListEditor::formatMidiNote (24),  "24 (C1)");
    EXPECT_EQ (ui::widgets::MidiEventListEditor::formatMidiNote (60),  "60 (C4)");
    EXPECT_EQ (ui::widgets::MidiEventListEditor::formatMidiNote (0),   "0 (C-1)");
    EXPECT_EQ (ui::widgets::MidiEventListEditor::formatMidiNote (127), "127 (G9)");

    auto& learn = app::MidiLearn::getInstance();

    int changedCount = 0;
    {
        ui::widgets::MidiEventListEditor editor ("Prefix events");
        editor.setMidiLearn (&learn);
        editor.onChanged = [&] { ++changedCount; };

        editor.setEvents ({ schemas::NoteEvent { 1, 24, 100, 50, "" } });

        auto* learnBtn = findButtonByText (editor, "Learn");
        ASSERT_NE   (learnBtn, nullptr);
        EXPECT_TRUE (learnBtn->isVisible());

        // Verify the Note row's slider displays "24 (C1)".
        bool foundFormattedNoteSlider = false;
        std::function<void (juce::Component&)> scanSliders = [&] (juce::Component& root)
        {
            for (int i = 0; i < root.getNumChildComponents(); ++i)
            {
                auto* child = root.getChildComponent (i);
                if (auto* s = dynamic_cast<juce::Slider*> (child))
                    if (s->getTextFromValue (s->getValue()) == "24 (C1)")
                        foundFormattedNoteSlider = true;
                scanSliders (*child);
            }
        };
        scanSliders (editor);
        EXPECT_TRUE (foundFormattedNoteSlider);

        // Arm MIDI Learn via the row's Learn button (use setToggleState +
        // sendNotificationSync because triggerClick() requires isShowing()).
        learnBtn->setToggleState (true, juce::sendNotificationSync);
        EXPECT_TRUE (learnBtn->getToggleState());
        EXPECT_TRUE (learn.hasPendingLearn());

        // Deliver a MIDI note; the row updates and untoggles Learn.
        learn.feedNoteOn (36);
        learn.dispatchPending();

        EXPECT_FALSE (learn.hasPendingLearn());
        EXPECT_FALSE (learnBtn->getToggleState());
        EXPECT_GT    (changedCount, 0);

        const auto events = editor.getEvents();
        ASSERT_EQ   (events.size(), 1u);
        ASSERT_TRUE (std::holds_alternative<schemas::NoteEvent> (events[0]));
        EXPECT_EQ   (std::get<schemas::NoteEvent> (events[0]).note, 36);

        // Arm again, then destroy editor: pending Learn must cancel cleanly.
        learnBtn->setToggleState (true, juce::sendNotificationSync);
        EXPECT_TRUE (learn.hasPendingLearn());
    }

    EXPECT_FALSE (learn.hasPendingLearn());
}

TEST (MidiEventListEditor, NoteRowLayoutFitsAt590PxAndParsesNoteNames)
{
    using namespace vstdelayest;
    using Editor = ui::widgets::MidiEventListEditor;

    // Note-name & integer parsing
    EXPECT_EQ (Editor::parseMidiNote ("24"),      24);
    EXPECT_EQ (Editor::parseMidiNote ("60 (C4)"), 60);
    EXPECT_EQ (Editor::parseMidiNote ("C4"),      60);
    EXPECT_EQ (Editor::parseMidiNote ("f#2"),     42);
    EXPECT_EQ (Editor::parseMidiNote ("Bb1"),     34);
    EXPECT_EQ (Editor::parseMidiNote ("C-1"),      0);
    EXPECT_EQ (Editor::parseMidiNote ("G9"),     127);
    EXPECT_FALSE (Editor::parseMidiNote ("garbage").has_value());
    EXPECT_FALSE (Editor::parseMidiNote ("24abc").has_value());
    EXPECT_FALSE (Editor::parseMidiNote ("").has_value());
    EXPECT_FALSE (Editor::parseMidiNote ("C12").has_value());

    Editor editor ("Prefix events");
    editor.setMidiLearn (&app::MidiLearn::getInstance());
    editor.setEvents ({ schemas::NoteEvent { 1, 24, 100, 50, "" } });
    editor.setBounds (0, 0, 590, editor.getPreferredHeight());

    auto* learnBtn  = findButtonByText (editor, "Learn");
    auto* removeBtn = findButtonByText (editor, "x");
    ASSERT_NE (learnBtn,  nullptr);
    ASSERT_NE (removeBtn, nullptr);

    auto* row = learnBtn->getParentComponent();
    ASSERT_NE (row, nullptr);
    EXPECT_EQ (row->getWidth(), 590);

    // Every visible child control in the Note row must have positive width
    // and stay completely within the row's bounds.
    juce::Slider* noteSlider = nullptr;
    int visibleControls = 0;
    for (int i = 0; i < row->getNumChildComponents(); ++i)
    {
        auto* c = row->getChildComponent (i);
        if (! c->isVisible())
            continue;
        ++visibleControls;
        EXPECT_GT (c->getWidth(),  0);
        EXPECT_GT (c->getHeight(), 0);
        EXPECT_GE (c->getX(),      0);
        EXPECT_LE (c->getRight(),  row->getWidth());

        if (auto* s = dynamic_cast<juce::Slider*> (c))
            if (s->getTextFromValue (s->getValue()) == "24 (C1)")
                noteSlider = s;
    }
    EXPECT_GE (visibleControls, 10);
    EXPECT_GE (removeBtn->getWidth(), 24);

    // Ensure no field-row control overlaps the remove button.
    for (int i = 0; i < row->getNumChildComponents(); ++i)
    {
        auto* c = row->getChildComponent (i);
        if (! c->isVisible() || c == removeBtn)
            continue;
        if (c->getBounds().getY() < removeBtn->getBottom())
            EXPECT_FALSE (c->getBounds().intersects (removeBtn->getBounds()));
    }

    // Slider valueFromTextFunction parses note names and falls back to current
    // value on unparseable text instead of resetting to 0.
    ASSERT_NE (noteSlider, nullptr);
    EXPECT_DOUBLE_EQ (noteSlider->getValueFromText ("C4"),         60.0);
    EXPECT_DOUBLE_EQ (noteSlider->getValueFromText ("F#2"),        42.0);
    EXPECT_DOUBLE_EQ (noteSlider->getValueFromText ("Bb1"),        34.0);
    EXPECT_DOUBLE_EQ (noteSlider->getValueFromText ("C-1"),         0.0);
    EXPECT_DOUBLE_EQ (noteSlider->getValueFromText ("not-a-note"), 24.0);
}

TEST (RangeNotePicker, ParsesTypedNoteNamesWithoutResettingToCMinus1)
{
    using namespace vstdelayest;
    ui::widgets::RangeNotePicker picker;
    picker.setRange ({ 55, 98, 4 });

    juce::Slider* lowSlider  = nullptr;
    juce::Slider* highSlider = nullptr;
    for (int i = 0; i < picker.getNumChildComponents(); ++i)
    {
        if (auto* s = dynamic_cast<juce::Slider*> (picker.getChildComponent (i)))
        {
            if (s->getTextFromValue (s->getValue()) == "G3")  lowSlider  = s;
            if (s->getTextFromValue (s->getValue()) == "D7")  highSlider = s;
        }
    }
    ASSERT_NE (lowSlider,  nullptr);
    ASSERT_NE (highSlider, nullptr);

    EXPECT_DOUBLE_EQ (lowSlider ->getValueFromText ("F3"),      53.0);
    EXPECT_DOUBLE_EQ (lowSlider ->getValueFromText ("f#3"),     54.0);
    EXPECT_DOUBLE_EQ (lowSlider ->getValueFromText ("60"),      60.0);
    EXPECT_DOUBLE_EQ (lowSlider ->getValueFromText ("invalid"), 55.0);
    EXPECT_DOUBLE_EQ (highSlider->getValueFromText ("E6"),      88.0);
    EXPECT_DOUBLE_EQ (highSlider->getValueFromText ("invalid"), 98.0);
}

