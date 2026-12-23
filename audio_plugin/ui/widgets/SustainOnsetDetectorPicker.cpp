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
#include "SustainOnsetDetectorPicker.h"

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../PageCommon.h"

namespace vstdelayest::ui::widgets
{

// Uniquely-named inner namespace because the project builds with
// unity-include semantics — see OnsetDetectorPicker.cpp /
// LegatoOnsetDetectorPicker.cpp for the full rationale.
namespace sustain_picker_detail
{

using common::styleField;
using K = measure::SustainOnsetDetectorKind;
using P = SustainOnsetDetectorPicker::Param;

constexpr int kSustainPickerRowH    = 26;
constexpr int kSustainPickerGap     = 4;
constexpr int kSustainPickerComboH  = 28;
constexpr int kSustainPickerAutoId  = 1;

[[nodiscard]] static int comboIdFor (K k, bool includeAuto)
{
    int id = includeAuto ? 2 : 1;
    for (const auto kk : measure::allSustainOnsetDetectorKinds())
    {
        if (kk == k) return id;
        ++id;
    }
    return id;
}

[[nodiscard]] static std::optional<K> kindForComboId (int id, bool includeAuto)
{
    if (includeAuto && id == kSustainPickerAutoId)
        return std::nullopt;
    int next = includeAuto ? 2 : 1;
    for (const auto kk : measure::allSustainOnsetDetectorKinds())
    {
        if (next == id) return kk;
        ++next;
    }
    return std::nullopt;
}

[[nodiscard]] static juce::String shortLabelFor (K k)
{
    switch (k)
    {
        case K::PercentOfSustain:     return "% of sustain";
        case K::RmsDerivativePeak:    return "RMS d/dt peak";
        case K::PitchArrival:         return "Pitch arrival";
        case K::SpectralFluxPeak:     return "Spectral flux peak";
        case K::PerceptualAttackTime: return "Perceptual attack time (recommended)";
        case K::EarlyPeakThreshold:   return "Early peak threshold";
    }
    return {};
}

struct ParamSpec
{
    const char*    labelText;
    double         lo, hi, step, init;
    const char8_t* tooltip;
};

constexpr std::array<ParamSpec, static_cast<std::size_t> (P::Count)> kSpecs { {
    { "Sustain percent",          0.05, 1.0,  0.01, 0.90,
      u8"Fraction of the cell's measured sustain level the RMS envelope must reach for the "
      u8"%-of-sustain detector to fire.  0.9 reproduces the legacy 90 %-of-sustain marker exactly; "
      u8"lower values fire earlier — a useful tweak for slow swells where 90 % lands far past where "
      u8"the note is already audible.  Double-click to reset." },
    { "RMS d/dt (peak frac)",     0.05, 0.9,  0.01, 0.30,
      u8"RMS-derivative detector: fraction of the search-region peak |dRMS/dt| at which the "
      u8"detector fires.  Threshold scales with the attack's prominence rather than absolute units.  "
      u8"Lower (0.1–0.2) fires earlier in the rise; higher (0.5–0.8) fires closer to the steepest "
      u8"moment.  Double-click to reset." },
    { "Floor (dB below peak)",   -60.0, -3.0, 1.0,  -40.0,
      u8"Adaptive noise floor for the RMS-derivative and Perceptual Attack Time detectors, expressed "
      u8"in dB *below the cell's peak RMS*.  Suppresses early firings / slope weights that happen "
      u8"below this absolute level — even if the rate-of-rise is large, the detector waits until "
      u8"the signal sits this close to peak.  −40 dB is generous (catches very gradual swells); "
      u8"raise to −20..−15 for impulsive sustains.  Double-click to reset." },
    { "Cents tolerance",          1.0, 200.0, 1.0,  50.0,
      u8"Pitch-arrival detector: half-width of the cents window around the sustained note's nominal "
      u8"pitch.  Wider than the legato default (50 vs 20 ¢) because long sustains often have stronger "
      u8"vibrato.  Double-click to reset." },
    { "Sustain (ms)",             0.0, 500.0, 5.0, 100.0,
      u8"Pitch-arrival detector: how long (ms) the pitch must stay inside the tolerance window before "
      u8"the detector commits.  Filters transient overshoot and vibrato dips on the way to a stable "
      u8"note.  100 ms is a good default for sustains; lower for fast attacks, higher for slow swells.  "
      u8"Double-click to reset." },
    { "Flux d/dt (peak frac)",    0.05, 0.9, 0.01,  0.30,
      u8"SuperFlux detector: fraction of the search-region peak log-compressed STFT flux (with "
      u8"3-bin frequency max-filter vibrato suppression) at which the detector fires.  Same scaling "
      u8"logic as the slope / d/dt detectors — lower fires earlier, higher fires at the steepest "
      u8"moment.  Catches tonal swells whose harmonic content evolves abruptly.  Double-click to reset." },
    { "Threshold (dB below early peak)", -30.0, -3.0, 1.0, -12.0,
      u8"Early-peak threshold detector: fires when the smoothed RMS reaches this many dB below the "
      u8"local peak P measured in the early window after emergence.  −12 dB is the cross-validated "
      u8"default; lower (e.g. −15 dB) fires earlier, higher (e.g. −9 dB) fires later.  Double-click to reset." },
    { "Early-peak window (ms)",   50.0, 400.0, 10.0, 150.0,
      u8"Early-peak threshold detector: duration (ms) after initial emergence over which the local "
      u8"early peak P is measured.  150 ms isolates the attack from later crescendos and overblown "
      u8"harmonic surges.  Double-click to reset." },
} };

}  // namespace sustain_picker_detail

// ── Construction ────────────────────────────────────────────────────────────

SustainOnsetDetectorPicker::SustainOnsetDetectorPicker (bool autoEntry)
    : includeAuto (autoEntry)
{
    using namespace sustain_picker_detail;
    styleField (kindLabel, "Detector");
    addAndMakeVisible (kindLabel);

    if (includeAuto)
        kindCombo.addItem ("Articulation default", kSustainPickerAutoId);
    int id = includeAuto ? 2 : 1;
    for (const auto k : measure::allSustainOnsetDetectorKinds())
        kindCombo.addItem (shortLabelFor (k), id++);

    kindCombo.setSelectedId (
        includeAuto ? kSustainPickerAutoId : comboIdFor (K::PerceptualAttackTime, /*includeAuto*/ false),
        juce::dontSendNotification);
    kindCombo.onChange = [this]
    {
        refreshVisibility();
        notifyChanged();
        notifySizeChanged();
    };
    addAndMakeVisible (kindCombo);

    guideLabel.setColour (juce::Label::textColourId, theme::textDim());
    guideLabel.setFont (juce::FontOptions (11.0f));
    guideLabel.setJustificationType (juce::Justification::topLeft);
    addAndMakeVisible (guideLabel);

    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        auto& r = rows[i];
        const auto& spec = kSpecs[i];
        // Cents-tolerance label uses ± so route through app::utf8.
        const juce::String text =
            (i == (size_t) P::CentsTolerance) ? app::utf8 (u8"Cents tolerance (±)")
                                                : juce::String (spec.labelText);
        styleField (r.label, text);
        r.label.setTooltip (app::utf8 (spec.tooltip));
        addAndMakeVisible (r.label);

        r.slider.setSliderStyle (juce::Slider::LinearHorizontal);
        r.slider.setRange (spec.lo, spec.hi, spec.step);
        r.slider.setValue (spec.init, juce::dontSendNotification);
        r.slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 20);
        r.slider.setColour (juce::Slider::textBoxTextColourId,       theme::text());
        r.slider.setColour (juce::Slider::textBoxBackgroundColourId, theme::surface());
        r.slider.setColour (juce::Slider::textBoxOutlineColourId,    theme::border());
        r.slider.setTooltip (app::utf8 (spec.tooltip));
        r.slider.setDoubleClickReturnValue (true, spec.init);
        r.slider.onValueChange = [this] { notifyChanged(); };
        addAndMakeVisible (r.slider);
    }

    refreshVisibility();
}

// ── Public state ────────────────────────────────────────────────────────────

std::optional<measure::SustainOnsetDetectorKind> SustainOnsetDetectorPicker::getKind() const
{
    using namespace sustain_picker_detail;
    return kindForComboId (kindCombo.getSelectedId(), includeAuto);
}

void SustainOnsetDetectorPicker::setKind (std::optional<measure::SustainOnsetDetectorKind> k)
{
    using namespace sustain_picker_detail;
    if (! k.has_value())
    {
        if (includeAuto)
            kindCombo.setSelectedId (kSustainPickerAutoId, juce::dontSendNotification);
        refreshVisibility();
        notifySizeChanged();
        return;
    }
    kindCombo.setSelectedId (comboIdFor (*k, includeAuto), juce::dontSendNotification);
    refreshVisibility();
    notifySizeChanged();
}

measure::SustainOnsetDetectorConfig SustainOnsetDetectorPicker::getParams() const
{
    using P = SustainOnsetDetectorPicker::Param;
    measure::SustainOnsetDetectorConfig cfg = baseConfig;
    cfg.sustainPercent        = static_cast<float> (rows[(size_t) P::SustainPercent].slider.getValue());
    cfg.rmsDtPeakFraction     = static_cast<float> (rows[(size_t) P::RmsDtFraction ].slider.getValue());
    cfg.rmsPeakFloorDb        = static_cast<float> (rows[(size_t) P::FloorDb       ].slider.getValue());
    cfg.arrivalCentsTolerance = static_cast<float> (rows[(size_t) P::CentsTolerance].slider.getValue());
    cfg.arrivalSustainMs      = static_cast<int>   (rows[(size_t) P::SustainMs     ].slider.getValue());
    cfg.fluxDtPeakFraction    = static_cast<float> (rows[(size_t) P::FluxFraction     ].slider.getValue());
    cfg.earlyPeakDbBelow      = static_cast<float> (rows[(size_t) P::EarlyPeakDbBelow ].slider.getValue());
    cfg.earlyPeakWindowMs     = static_cast<int>   (rows[(size_t) P::EarlyPeakWindowMs].slider.getValue());
    if (auto k = getKind(); k.has_value())
        cfg.kind = *k;
    return cfg;
}

void SustainOnsetDetectorPicker::setParams (const measure::SustainOnsetDetectorConfig& cfg)
{
    using P = SustainOnsetDetectorPicker::Param;
    baseConfig = cfg;
    rows[(size_t) P::SustainPercent   ].slider.setValue (cfg.sustainPercent,        juce::dontSendNotification);
    rows[(size_t) P::RmsDtFraction    ].slider.setValue (cfg.rmsDtPeakFraction,     juce::dontSendNotification);
    rows[(size_t) P::FloorDb          ].slider.setValue (cfg.rmsPeakFloorDb,        juce::dontSendNotification);
    rows[(size_t) P::CentsTolerance   ].slider.setValue (cfg.arrivalCentsTolerance, juce::dontSendNotification);
    rows[(size_t) P::SustainMs        ].slider.setValue (cfg.arrivalSustainMs,      juce::dontSendNotification);
    rows[(size_t) P::FluxFraction     ].slider.setValue (cfg.fluxDtPeakFraction,    juce::dontSendNotification);
    rows[(size_t) P::EarlyPeakDbBelow ].slider.setValue (cfg.earlyPeakDbBelow,      juce::dontSendNotification);
    rows[(size_t) P::EarlyPeakWindowMs].slider.setValue (cfg.earlyPeakWindowMs,     juce::dontSendNotification);
}

void SustainOnsetDetectorPicker::setFromSchema (const schemas::SustainOnsetConfig& s)
{
    measure::SustainOnsetDetectorConfig cfg;
    cfg.rmsWindowMs           = s.rmsWindowMs;
    cfg.sustainPercent        = s.sustainPercent;
    cfg.rmsDtPeakFraction     = s.rmsDtPeakFraction;
    cfg.rmsPeakFloorDb        = s.rmsPeakFloorDb;
    cfg.pitchConfidence       = s.pitchConfidence;
    cfg.arrivalCentsTolerance = s.arrivalCentsTolerance;
    cfg.arrivalSustainMs      = s.arrivalSustainMs;
    cfg.spectralFftSize       = s.spectralFftSize;
    cfg.spectralHopSize       = s.spectralHopSize;
    cfg.fluxDtPeakFraction    = s.fluxDtPeakFraction;
    cfg.earlyPeakDbBelow      = s.earlyPeakDbBelow;
    cfg.earlyPeakWindowMs     = s.earlyPeakWindowMs;
    setParams (cfg);

    if (auto k = measure::sustainOnsetDetectorKindFromString (s.kind); k.has_value())
        setKind (*k);
    else
        setKind (measure::SustainOnsetDetectorKind::PerceptualAttackTime);
}

schemas::SustainOnsetConfig SustainOnsetDetectorPicker::toSchema() const
{
    const auto cfg = getParams();
    schemas::SustainOnsetConfig out;
    if (auto k = getKind(); k.has_value())
        out.kind = measure::toString (*k);
    out.rmsWindowMs           = cfg.rmsWindowMs;
    out.sustainPercent        = cfg.sustainPercent;
    out.rmsDtPeakFraction     = cfg.rmsDtPeakFraction;
    out.rmsPeakFloorDb        = cfg.rmsPeakFloorDb;
    out.pitchConfidence       = cfg.pitchConfidence;
    out.arrivalCentsTolerance = cfg.arrivalCentsTolerance;
    out.arrivalSustainMs      = cfg.arrivalSustainMs;
    out.spectralFftSize       = cfg.spectralFftSize;
    out.spectralHopSize       = cfg.spectralHopSize;
    out.fluxDtPeakFraction    = cfg.fluxDtPeakFraction;
    out.earlyPeakDbBelow      = cfg.earlyPeakDbBelow;
    out.earlyPeakWindowMs     = cfg.earlyPeakWindowMs;
    return out;
}

void SustainOnsetDetectorPicker::setShowGuide (bool show)
{
    if (showGuide == show) return;
    showGuide = show;
    guideLabel.setVisible (show);
    notifySizeChanged();
}

void SustainOnsetDetectorPicker::setLabelWidth (int px)
{
    labelWidth = juce::jmax (60, px);
    resized();
}

// ── Layout ──────────────────────────────────────────────────────────────────

bool SustainOnsetDetectorPicker::paramVisibleForKind (
    Param p, std::optional<measure::SustainOnsetDetectorKind> k) const
{
    using K = measure::SustainOnsetDetectorKind;
    using P = SustainOnsetDetectorPicker::Param;
    if (! k.has_value())
        return false;
    switch (p)
    {
        case P::SustainPercent: return *k == K::PercentOfSustain;
        case P::RmsDtFraction:  return *k == K::RmsDerivativePeak;
        case P::FloorDb:        return *k == K::RmsDerivativePeak || *k == K::PerceptualAttackTime;
        case P::CentsTolerance: return *k == K::PitchArrival;
        case P::SustainMs:         return *k == K::PitchArrival;
        case P::FluxFraction:      return *k == K::SpectralFluxPeak;
        case P::EarlyPeakDbBelow:  return *k == K::EarlyPeakThreshold;
        case P::EarlyPeakWindowMs: return *k == K::EarlyPeakThreshold;
        case P::Count:             return false;
    }
    return false;
}

void SustainOnsetDetectorPicker::refreshVisibility()
{
    using P = SustainOnsetDetectorPicker::Param;
    const auto k = getKind();
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const bool v = paramVisibleForKind (static_cast<P> (i), k);
        rows[i].label .setVisible (v);
        rows[i].slider.setVisible (v);
    }

    if (showGuide)
    {
        const auto text = k.has_value()
            ? measure::describeSustainOnsetDetectorKind (*k)
            : juce::String ("Each sustain articulation uses its own saved detector. "
                              "Override here to compare detectors on the same recording "
                              "without re-rendering.");
        guideLabel.setText (text, juce::dontSendNotification);
    }
    guideLabel.setVisible (showGuide);

    remeasureGuideHeight();
}

void SustainOnsetDetectorPicker::remeasureGuideHeight()
{
    if (! showGuide || guideLabel.getText().isEmpty())
    {
        if (measuredGuideHeight != 0)
        {
            measuredGuideHeight = 0;
            notifySizeChanged();
        }
        return;
    }

    const int w = getWidth();
    if (w <= 20)
        return;

    juce::AttributedString attr;
    attr.setText (guideLabel.getText());
    attr.setFont (guideLabel.getFont());
    attr.setJustification (guideLabel.getJustificationType());
    juce::TextLayout layout;
    layout.createLayout (attr, static_cast<float> (w));

    const int needed = juce::jmax (16,
                                       static_cast<int> (std::ceil (layout.getHeight())) + 4);
    if (needed != measuredGuideHeight)
    {
        measuredGuideHeight = needed;
        notifySizeChanged();
    }
}

int SustainOnsetDetectorPicker::getPreferredHeight() const
{
    using namespace sustain_picker_detail;
    int h = kSustainPickerComboH + kSustainPickerGap;
    if (showGuide)
        h += measuredGuideHeight + kSustainPickerGap;
    const auto k = getKind();
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (paramVisibleForKind (static_cast<P> (i), k))
            h += kSustainPickerRowH + kSustainPickerGap;
    return h;
}

void SustainOnsetDetectorPicker::resized()
{
    using namespace sustain_picker_detail;
    remeasureGuideHeight();
    auto bounds = getLocalBounds();

    auto comboRow = bounds.removeFromTop (kSustainPickerComboH);
    kindLabel.setBounds (comboRow.removeFromLeft (labelWidth));
    kindCombo.setBounds (comboRow);
    bounds.removeFromTop (kSustainPickerGap);

    if (showGuide)
    {
        guideLabel.setBounds (bounds.removeFromTop (measuredGuideHeight));
        bounds.removeFromTop (kSustainPickerGap);
    }

    const auto k = getKind();
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        if (! paramVisibleForKind (static_cast<P> (i), k))
            continue;
        auto row = bounds.removeFromTop (kSustainPickerRowH);
        rows[i].label .setBounds (row.removeFromLeft (labelWidth));
        rows[i].slider.setBounds (row);
        bounds.removeFromTop (kSustainPickerGap);
    }
}

void SustainOnsetDetectorPicker::notifyChanged()    { if (onChanged)     onChanged();     }
void SustainOnsetDetectorPicker::notifySizeChanged()
{
    // Defer to the next message-thread tick so we don't recurse into
    // the parent's resized() mid-pass — that races with the outer
    // layout's bounds-removal and leaves a gap before the picker that
    // sized below us.  juce::Component::SafePointer guards against the
    // picker disappearing between the trigger and the dispatch.
    if (! onSizeChanged) return;
    juce::Component::SafePointer<SustainOnsetDetectorPicker> safe (this);
    juce::MessageManager::callAsync ([safe]
    {
        if (safe != nullptr && safe->onSizeChanged)
            safe->onSizeChanged();
    });
}

}  // namespace vstdelayest::ui::widgets
