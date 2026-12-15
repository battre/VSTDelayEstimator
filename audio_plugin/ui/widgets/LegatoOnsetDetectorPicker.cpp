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
#include "LegatoOnsetDetectorPicker.h"

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../PageCommon.h"

namespace vstdelayest::ui::widgets
{

// See OnsetDetectorPicker.cpp — uniquely-named inner namespace because
// of the project's unity-include build.
namespace legato_picker_detail
{

using common::styleField;
using K = measure::LegatoOnsetDetectorKind;
using P = LegatoOnsetDetectorPicker::Param;

constexpr int kLegatoPickerRowH   = 26;
constexpr int kLegatoPickerGap      = 4;
constexpr int kLegatoPickerComboH = 28;
constexpr int kLegatoPickerAutoId      = 1;

[[nodiscard]] static int comboIdFor (K k, bool includeAuto)
{
    int id = includeAuto ? 2 : 1;
    for (const auto kk : measure::allLegatoOnsetDetectorKinds())
    {
        if (kk == k)
            return id;
        ++id;
    }
    return id;
}

[[nodiscard]] static std::optional<K> kindForComboId (int id, bool includeAuto)
{
    if (includeAuto && id == kLegatoPickerAutoId)
        return std::nullopt;
    int next = includeAuto ? 2 : 1;
    for (const auto kk : measure::allLegatoOnsetDetectorKinds())
    {
        if (next == id)
            return kk;
        ++next;
    }
    return std::nullopt;
}

[[nodiscard]] static juce::String shortLabelFor (K k)
{
    switch (k)
    {
        case K::PitchArrival:           return "Pitch arrival";
        case K::PitchDeparture:         return "Pitch departure";
        case K::PitchMidpointCrossing:  return "Pitch midpoint crossing";
        case K::PitchSlopePeak:         return "Pitch slope peak";
        case K::TargetedSpectralFlux:   return "Targeted spectral flux (recommended)";
        case K::HarmonicEnergyBalance:  return "Harmonic energy balance";
    }
    return {};
}

struct ParamSpec
{
    const char*    labelText;
    double         lo, hi, step, init;
    /** Tooltip routed through `app::utf8` — see the comment in
     *  OnsetDetectorPicker.cpp for why this isn't a plain `const char*`. */
    const char8_t* tooltip;
};

constexpr std::array<ParamSpec, static_cast<std::size_t> (P::Count)> kSpecs { {
    { "Cents tolerance",       1.0, 100.0, 1.0,  20.0,
      u8"Half-width of the cents window around note 1 / note 2 used by the Pitch arrival and "
      u8"Pitch departure detectors.  Arrival fires when YIN reports a pitch within ±N cents of "
      u8"note 2 and stays there; departure fires when the pitch first leaves the same window "
      u8"around note 1.  Default ±20 ¢ (≈ a fifth-of-a-semitone band, wide enough "
      u8"to ride out vibrato but narrow enough to lock onto the destination).  Double-click to "
      u8"reset." },
    { "Sustain (ms)",          0.0, 200.0, 5.0,  50.0,
      u8"Pitch arrival detector: how long (in ms) the pitch must stay inside the destination "
      u8"tolerance window before the detector commits.  Filters out transient overshoot and "
      u8"vibrato dips on the way to a stable note.  50 ms is the PRD default; raise it to "
      u8"wait for fully-settled pitch, lower it for short fast slurs.  Double-click to reset." },
    { "Slope d/dt (peak frac)", 0.05, 0.9, 0.01,  0.3,
      u8"Pitch slope-peak detector: fraction of the slide's peak |Δcents/Δt| at which the "
      u8"detector fires.  The detector measures pitch slope (in cents per ms) across the whole "
      u8"slide and triggers at this fraction of its peak — so the threshold scales with the "
      u8"slide's prominence, not with absolute cents tolerances.  Lower (0.1–0.2) fires earlier "
      u8"in the slide; higher (0.5–0.8) fires closer to the steepest moment.  Double-click "
      u8"to reset." },
    { "Flux d/dt (peak frac)",  0.05, 1.0, 0.01,  1.0,
      u8"Targeted-spectral-flux detector: anchor placement inside the confirmed transition flux "
      u8"lobe, as a fraction of that lobe's peak.  Default 1.0 fires at the lobe peak (moment of "
      u8"fastest note-2 harmonic emergence), which stays unbiased across low and high pitches "
      u8"when the adaptive FFT window widens.  Lower values (e.g. 0.5–0.85) pull the anchor "
      u8"earlier onto the rising edge without skipping the transition lobe.  Double-click to "
      u8"reset." },
    { "Balance threshold",      0.1, 0.9, 0.01,  0.5,
      u8"Harmonic-energy-balance detector: crossing threshold on R(t) = E2 / (E1 + E2), where "
      u8"E1 and E2 are the STFT energy in note 1's and note 2's first harmonics.  Default 0.5 "
      u8"(equal energy between the two notes); lower (0.2–0.4) fires earlier in the crossfade, "
      u8"higher (0.6–0.8) waits until note 2 dominates.  Double-click to reset." },
} };

}  // namespace legato_picker_detail

// See OnsetDetectorPicker.cpp — `using namespace` is per-method to
// avoid colliding with the short picker's identical helper names under
// the unity build.

// ── Construction ────────────────────────────────────────────────────────────

LegatoOnsetDetectorPicker::LegatoOnsetDetectorPicker (bool autoEntry)
    : includeAuto (autoEntry)
{
    using namespace legato_picker_detail;
    styleField (kindLabel, "Detector");
    addAndMakeVisible (kindLabel);

    if (includeAuto)
        kindCombo.addItem ("Articulation default", kLegatoPickerAutoId);
    int id = includeAuto ? 2 : 1;
    for (const auto k : measure::allLegatoOnsetDetectorKinds())
        kindCombo.addItem (shortLabelFor (k), id++);

    kindCombo.setSelectedId (
        includeAuto ? kLegatoPickerAutoId : comboIdFor (K::TargetedSpectralFlux, /*includeAuto*/ false),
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
        // The cents-tolerance field has a non-ASCII glyph in its
        // human-readable label; route it through app::utf8 so the ± is
        // rendered correctly.  All other labels are pure ASCII.
        const juce::String text =
            (i == (size_t) P::CentsTolerance) ? app::utf8 (u8"Cents tolerance (±)")
                                                : juce::String (spec.labelText);
        styleField (r.label, text);
        // Mirror the slider tooltip on the label so hovering the
        // descriptive text also surfaces the explanation.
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
        // Double-click anywhere on the slider snaps back to the default.
        r.slider.setDoubleClickReturnValue (true, spec.init);
        r.slider.onValueChange = [this, i]
        {
            if (i == static_cast<std::size_t> (P::CentsTolerance))
                centsSliderEdited = true;
            notifyChanged();
        };
        addAndMakeVisible (r.slider);
    }

    refreshVisibility();
}

// ── Public state ────────────────────────────────────────────────────────────

std::optional<measure::LegatoOnsetDetectorKind> LegatoOnsetDetectorPicker::getKind() const
{
    using namespace legato_picker_detail;
    return kindForComboId (kindCombo.getSelectedId(), includeAuto);
}

void LegatoOnsetDetectorPicker::setKind (std::optional<measure::LegatoOnsetDetectorKind> k)
{
    using namespace legato_picker_detail;
    if (! k.has_value())
    {
        if (includeAuto)
            kindCombo.setSelectedId (kLegatoPickerAutoId, juce::dontSendNotification);
        refreshVisibility();
        notifySizeChanged();
        return;
    }
    kindCombo.setSelectedId (comboIdFor (*k, includeAuto), juce::dontSendNotification);
    refreshVisibility();
    notifySizeChanged();
}

measure::LegatoOnsetDetectorConfig LegatoOnsetDetectorPicker::getParams() const
{
    using P = LegatoOnsetDetectorPicker::Param;
    measure::LegatoOnsetDetectorConfig cfg = baseConfig;
    const float cents = static_cast<float> (rows[(size_t) P::CentsTolerance].slider.getValue());
    cfg.arrivalCentsTolerance   = cents;
    if (centsSliderEdited)
        cfg.departureCentsTolerance = cents;
    cfg.arrivalSustainMs        = static_cast<int>   (rows[(size_t) P::SustainMs       ].slider.getValue());
    cfg.slopeDtPeakFraction     = static_cast<float> (rows[(size_t) P::SlopeFraction   ].slider.getValue());
    cfg.fluxDtPeakFraction      = static_cast<float> (rows[(size_t) P::FluxFraction    ].slider.getValue());
    cfg.balanceThreshold        = static_cast<float> (rows[(size_t) P::BalanceThreshold].slider.getValue());
    if (auto k = getKind(); k.has_value())
        cfg.kind = *k;
    return cfg;
}

void LegatoOnsetDetectorPicker::setParams (const measure::LegatoOnsetDetectorConfig& cfg)
{
    using P = LegatoOnsetDetectorPicker::Param;
    baseConfig = cfg;
    centsSliderEdited = false;
    // Use arrivalCents as the displayed value when the two diverge — the
    // UI exposes a single tolerance slider, mirroring the AnalyzePage's
    // existing convention.
    rows[(size_t) P::CentsTolerance  ].slider.setValue (cfg.arrivalCentsTolerance, juce::dontSendNotification);
    rows[(size_t) P::SustainMs       ].slider.setValue (cfg.arrivalSustainMs,      juce::dontSendNotification);
    rows[(size_t) P::SlopeFraction   ].slider.setValue (cfg.slopeDtPeakFraction,   juce::dontSendNotification);
    rows[(size_t) P::FluxFraction    ].slider.setValue (cfg.fluxDtPeakFraction,    juce::dontSendNotification);
    rows[(size_t) P::BalanceThreshold].slider.setValue (cfg.balanceThreshold,      juce::dontSendNotification);
}

void LegatoOnsetDetectorPicker::setFromSchema (const schemas::LegatoOnsetConfig& s)
{
    measure::LegatoOnsetDetectorConfig cfg;
    cfg.pitchConfidence         = s.pitchConfidence;
    cfg.arrivalCentsTolerance   = s.arrivalCentsTolerance;
    cfg.arrivalSustainMs        = s.arrivalSustainMs;
    cfg.departureCentsTolerance = s.departureCentsTolerance;
    cfg.slopeDtPeakFraction     = s.slopeDtPeakFraction;
    cfg.spectralFftSize         = s.spectralFftSize;
    cfg.spectralHopSize         = s.spectralHopSize;
    cfg.numHarmonics            = s.numHarmonics;
    cfg.bandwidthCents          = s.bandwidthCents;
    cfg.fluxDtPeakFraction      = s.fluxDtPeakFraction;
    cfg.balanceThreshold        = s.balanceThreshold;
    setParams (cfg);

    if (auto k = measure::legatoOnsetDetectorKindFromString (s.kind); k.has_value())
        setKind (*k);
    else
        setKind (measure::LegatoOnsetDetectorKind::TargetedSpectralFlux);
}

schemas::LegatoOnsetConfig LegatoOnsetDetectorPicker::toSchema() const
{
    const auto cfg = getParams();
    schemas::LegatoOnsetConfig out;
    if (auto k = getKind(); k.has_value())
        out.kind = measure::toString (*k);
    out.pitchConfidence         = cfg.pitchConfidence;
    out.arrivalCentsTolerance   = cfg.arrivalCentsTolerance;
    out.arrivalSustainMs        = cfg.arrivalSustainMs;
    out.departureCentsTolerance = cfg.departureCentsTolerance;
    out.slopeDtPeakFraction     = cfg.slopeDtPeakFraction;
    out.spectralFftSize         = cfg.spectralFftSize;
    out.spectralHopSize         = cfg.spectralHopSize;
    out.numHarmonics            = cfg.numHarmonics;
    out.bandwidthCents          = cfg.bandwidthCents;
    out.fluxDtPeakFraction      = cfg.fluxDtPeakFraction;
    out.balanceThreshold        = cfg.balanceThreshold;
    return out;
}

void LegatoOnsetDetectorPicker::setShowGuide (bool show)
{
    if (showGuide == show) return;
    showGuide = show;
    guideLabel.setVisible (show);
    notifySizeChanged();
}

void LegatoOnsetDetectorPicker::setLabelWidth (int px)
{
    labelWidth = juce::jmax (60, px);
    resized();
}

// ── Layout ──────────────────────────────────────────────────────────────────

bool LegatoOnsetDetectorPicker::paramVisibleForKind (
    Param p, std::optional<measure::LegatoOnsetDetectorKind> k) const
{
    using K = measure::LegatoOnsetDetectorKind;
    using P = LegatoOnsetDetectorPicker::Param;
    if (! k.has_value())
        return false;
    switch (p)
    {
        case P::CentsTolerance: return *k == K::PitchArrival || *k == K::PitchDeparture;
        case P::SustainMs:      return *k == K::PitchArrival;
        case P::SlopeFraction:    return *k == K::PitchSlopePeak;
        case P::FluxFraction:     return *k == K::TargetedSpectralFlux;
        case P::BalanceThreshold: return *k == K::HarmonicEnergyBalance;
        case P::Count:            return false;
    }
    return false;
}

void LegatoOnsetDetectorPicker::refreshVisibility()
{
    using P = LegatoOnsetDetectorPicker::Param;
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
            ? measure::describeLegatoOnsetDetectorKind (*k)
            : juce::String ("Each legato articulation uses its own saved detector. "
                              "Override here to compare detectors on the same recording "
                              "without re-rendering.");
        guideLabel.setText (text, juce::dontSendNotification);
    }
    guideLabel.setVisible (showGuide);

    // Caption text just changed — re-measure so the wrapped height
    // reflects the new content on the next layout pass.
    remeasureGuideHeight();
}

void LegatoOnsetDetectorPicker::remeasureGuideHeight()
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

int LegatoOnsetDetectorPicker::getPreferredHeight() const
{
    using namespace legato_picker_detail;
    int h = kLegatoPickerComboH + kLegatoPickerGap;
    if (showGuide)
        h += measuredGuideHeight + kLegatoPickerGap;
    const auto k = getKind();
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (paramVisibleForKind (static_cast<P> (i), k))
            h += kLegatoPickerRowH + kLegatoPickerGap;
    return h;
}

void LegatoOnsetDetectorPicker::resized()
{
    using namespace legato_picker_detail;
    // Width changed: re-measure the guide caption to track the
    // parent's allocation.  See the matching note in
    // OnsetDetectorPicker::resized.
    remeasureGuideHeight();
    auto bounds = getLocalBounds();

    auto comboRow = bounds.removeFromTop (kLegatoPickerComboH);
    kindLabel.setBounds (comboRow.removeFromLeft (labelWidth));
    kindCombo.setBounds (comboRow);
    bounds.removeFromTop (kLegatoPickerGap);

    if (showGuide)
    {
        guideLabel.setBounds (bounds.removeFromTop (measuredGuideHeight));
        bounds.removeFromTop (kLegatoPickerGap);
    }

    const auto k = getKind();
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        if (! paramVisibleForKind (static_cast<P> (i), k))
            continue;
        auto row = bounds.removeFromTop (kLegatoPickerRowH);
        rows[i].label .setBounds (row.removeFromLeft (labelWidth));
        rows[i].slider.setBounds (row);
        bounds.removeFromTop (kLegatoPickerGap);
    }
}

void LegatoOnsetDetectorPicker::notifyChanged()    { if (onChanged)     onChanged();     }
void LegatoOnsetDetectorPicker::notifySizeChanged()
{
    // Defer to avoid recursing into the parent's resized() mid-pass —
    // see the matching note on SustainOnsetDetectorPicker.
    if (! onSizeChanged) return;
    juce::Component::SafePointer<LegatoOnsetDetectorPicker> safe (this);
    juce::MessageManager::callAsync ([safe]
    {
        if (safe != nullptr && safe->onSizeChanged)
            safe->onSizeChanged();
    });
}

}  // namespace vstdelayest::ui::widgets
