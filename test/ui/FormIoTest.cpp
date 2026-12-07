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

#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/ui/PageCommon.h>
#include <audio_plugin/ui/pages/ArticulationFormIo.h>
#include <audio_plugin/ui/widgets/LegatoOnsetDetectorPicker.h>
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

