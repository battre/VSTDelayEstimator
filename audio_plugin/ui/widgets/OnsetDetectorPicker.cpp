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
#include "OnsetDetectorPicker.h"

#include "../../app/Theme.h"
#include "../../app/Utf8.h"
#include "../PageCommon.h"

namespace vstdelayest::ui::widgets
{

// Helpers wrapped in a uniquely-named inner namespace because the
// project builds with unity-include semantics — every `*Picker.cpp`
// ends up in the same translation unit, so plain `namespace { ... }`
// would collide with the legato picker's identical helper names.
namespace short_picker_detail
{

using common::styleField;
using K = measure::OnsetDetectorKind;
using P = OnsetDetectorPicker::Param;

constexpr int kShortPickerRowH   = 26;
constexpr int kShortPickerGap      = 4;
constexpr int kShortPickerComboH = 28;

/** Combo IDs are 1-based.  ID 1 is reserved for "Auto" when the picker
 *  was constructed with includeAuto = true; otherwise IDs start from 1
 *  on the first kind in @ref measure::allOnsetDetectorKinds. */
constexpr int kShortPickerAutoId = 1;

[[nodiscard]] static int comboIdFor (K k, bool includeAuto)
{
    int id = includeAuto ? 2 : 1;
    for (const auto kk : measure::allOnsetDetectorKinds())
    {
        if (kk == k)
            return id;
        ++id;
    }
    return id;
}

[[nodiscard]] static std::optional<K> kindForComboId (int id, bool includeAuto)
{
    if (includeAuto && id == kShortPickerAutoId)
        return std::nullopt;
    int next = includeAuto ? 2 : 1;
    for (const auto kk : measure::allOnsetDetectorKinds())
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
        case K::AbsoluteThreshold:        return "Absolute threshold";
        case K::PeakRelative:             return "Peak-relative (percussive)";
        case K::RmsDerivative:            return "RMS derivative (general)";
        case K::SpectralFlux:             return "Spectral flux (tonal)";
        case K::HighFrequencyContent:     return "HFC (transient / drums)";
        case K::HighPassRmsDerivative:    return "HP-RMS (low-pitched / bass)";
        case K::PerceptualAttackTime:     return "Perceptual attack time (Gordon)";
        case K::EarlyPeakThreshold:       return "Early-peak threshold (recommended)";
    }
    return {};
}

struct ParamSpec
{
    const char*    labelText;
    double         lo, hi, step, init;
    /** Tooltip stored as `const char8_t*` so non-ASCII glyphs (− ≈ × …)
     *  reach JUCE through `app::utf8` rather than the `juce::String
     *  (const char*)` ctor — which only accepts ASCII and would assert
     *  in debug / silently truncate in release. */
    const char8_t* tooltip;
};

constexpr std::array<ParamSpec, static_cast<std::size_t> (P::Count)> kSpecs { {
    { "Threshold (dBFS)",                 -80.0, 0.0,    1.0,  -40.0,
      u8"Absolute-threshold detector: the loudness, in dBFS, that a 3 ms RMS window must reach "
      u8"for the detector to declare the onset.  This is an absolute level on the same scale as "
      u8"the inspector's hover RMS readout — a number of −40 dBFS triggers when the running RMS "
      u8"first crosses 1 % full-scale.  Lower the threshold for quiet patches, raise it if the "
      u8"detector trips on broadband noise floor before the actual note.  Double-click to reset." },
    { "Peak below (dB)",                  -60.0, -1.0,   1.0,  -18.0,
      u8"Peak-relative detector: how far below the cell's peak 1 ms RMS envelope (in dB) the "
      u8"detector looks for the first crossing.  Negative values only — −18 dB ≈ 12 % of peak "
      u8"RMS is Bello et al.'s recommendation for percussive / plucked sources where the "
      u8"loudest moment sits 2–3 ms after first contact.  Move toward 0 for slower-attack "
      u8"sources, toward −30..−40 for very impulsive hits.  Double-click to reset." },
    { "RMS window (ms)",                    1.0, 20.0,   1.0,    3.0,
      u8"Length of the sliding RMS window used by the RMS-derivative and perceptual-attack-time "
      u8"detectors.  Shorter windows (1–2 ms) react faster but are noisier; longer windows "
      u8"(5–10 ms) smooth out the rise but report later.  3 ms matches the inspector's RMS "
      u8"overlay so tuning here moves the detector against the same trace you see on screen.  "
      u8"Double-click to reset." },
    { "RMS d/dt threshold (peak frac)",     0.05, 0.9,   0.01,  0.3,
      u8"Fraction of the cell's peak RMS rate-of-rise that the RMS-derivative detector treats "
      u8"as \"the attack has begun\".  The detector measures d/dt across the whole search "
      u8"region and triggers at this fraction of its peak — so the threshold scales with the "
      u8"attack's prominence rather than with where the noise floor sits.  Lower (0.1–0.2) "
      u8"fires earlier in the rise; higher (0.5–0.8) fires closer to the steepest moment.  "
      u8"Double-click to reset." },
    { "Floor (dB below peak)",            -60.0, -3.0,   1.0,  -20.0,
      u8"Adaptive noise-floor for the RMS-derivative and perceptual-attack-time detectors, "
      u8"expressed in dB *below the cell's eventual peak*.  Suppresses early firings that "
      u8"happen below this level — even if the slope is large, the detector waits until the "
      u8"signal sits this close to peak.  −20 dB (≈ 10 % of peak) is the audible-onset "
      u8"threshold for typical sampled instruments; drop to −30..−40 for impulsive attacks "
      u8"where the rise is steep, raise to −10..−15 for slow swells.  The inspector draws the "
      u8"resulting absolute floor as a faint dashed line on the RMS trace.  Double-click to reset." },
    { "HFC rise factor",                    1.1, 10.0,   0.1,    2.5,
      u8"Controls the peak-fraction threshold for the HFC novelty curve (higher = stricter, "
      u8"firing closer to the HFC peak; lower = more sensitive).  The HFC curve sums STFT "
      u8"power weighted by bin index, so it spikes on broadband transients (drum-like attacks).  "
      u8"2.5 is a robust general-purpose default; lower for soft transients, raise for noisy "
      u8"materials.  Double-click to reset." },
    { "Flux rise factor",                   1.1, 10.0,   0.1,    2.0,
      u8"Controls the peak-fraction threshold for the SuperFlux novelty curve (higher = stricter, "
      u8"firing closer to the flux peak; lower = more sensitive).  SuperFlux uses log-compressed "
      u8"STFT magnitudes with a 3-bin frequency max-filter to suppress vibrato, catching "
      u8"tonal-but-soft attacks (winds, bowed strings) where amplitude changes little but the "
      u8"spectrum does.  Double-click to reset." },
    { "HP cutoff (Hz)",                    20.0, 2000.0, 5.0,  200.0,
      u8"Cut-off frequency of the zero-phase 24 dB/oct Butterworth high-pass filter applied "
      u8"before the RMS-derivative for the HP-RMS detector variant.  Strips low-frequency "
      u8"content whose first cycle would otherwise smear the RMS rise without adding group "
      u8"delay — the goal is for the derivative to lock onto attack noise rather than the slow "
      u8"swell of a long-period fundamental.  200 Hz is sensible for piano-bass / kick / "
      u8"bass-pizz; raise it for higher-pitched sources.  Double-click to reset." },
    { "Early-peak threshold (dB)",        -30.0, -3.0,   1.0,  -10.0,
      u8"How far below the local early peak (in dB) the Early-peak threshold detector fires.  "
      u8"Default −10 dB (~32 % of early peak) tracks perceived onset across percussive hits, "
      u8"low strings, brass sforzandos, and short swells.  Double-click to reset." },
    { "Early-peak window (ms)",            30.0, 400.0,  5.0,  150.0,
      u8"Duration after initial emergence (+10 dB above pre-roll floor) over which the local "
      u8"early peak is measured.  Default 150 ms captures the initial attack while ignoring "
      u8"later brass/string blooms or crescendos.  Double-click to reset." },
} };

}  // namespace short_picker_detail

// Each member function below brings the inner namespace in by `using` so
// we don't pollute `vstdelayest::ui::widgets` at file scope — which
// would collide with LegatoOnsetDetectorPicker.cpp's identically-named
// helpers under the project's unity-include build.

// ── Construction ────────────────────────────────────────────────────────────

OnsetDetectorPicker::OnsetDetectorPicker (bool autoEntry)
    : includeAuto (autoEntry)
{
    using namespace short_picker_detail;
    styleField (kindLabel, "Detector");
    addAndMakeVisible (kindLabel);

    if (includeAuto)
        kindCombo.addItem ("Articulation default", kShortPickerAutoId);
    int id = includeAuto ? 2 : 1;
    for (const auto k : measure::allOnsetDetectorKinds())
    {
        kindCombo.addItem (shortLabelFor (k), id++);
    }

    kindCombo.setSelectedId (
        includeAuto ? kShortPickerAutoId : comboIdFor (K::EarlyPeakThreshold, /*includeAuto*/ false),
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
        styleField (r.label, spec.labelText);
        // Mirror the slider's tooltip on the label so hovering the
        // explanatory text (often easier to land on than a thin slider
        // track) surfaces the same description.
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
        // Double-click anywhere on the slider snaps back to the
        // measure-side default, matching JUCE's standard "reset" gesture.
        r.slider.setDoubleClickReturnValue (true, spec.init);
        r.slider.onValueChange = [this, i]
        {
            if (i == static_cast<std::size_t> (P::RmsWindowMs))
                rmsWindowEdited = true;
            notifyChanged();
        };
        addAndMakeVisible (r.slider);
    }

    refreshVisibility();
}

// ── Public state ────────────────────────────────────────────────────────────

std::optional<measure::OnsetDetectorKind> OnsetDetectorPicker::getKind() const
{
    using namespace short_picker_detail;
    return kindForComboId (kindCombo.getSelectedId(), includeAuto);
}

void OnsetDetectorPicker::setKind (std::optional<measure::OnsetDetectorKind> k)
{
    using namespace short_picker_detail;
    if (! k.has_value())
    {
        if (includeAuto)
            kindCombo.setSelectedId (kShortPickerAutoId, juce::dontSendNotification);
        refreshVisibility();
        notifySizeChanged();
        return;
    }
    kindCombo.setSelectedId (comboIdFor (*k, includeAuto), juce::dontSendNotification);
    refreshVisibility();
    notifySizeChanged();
}

measure::OnsetDetectorConfig OnsetDetectorPicker::getParams() const
{
    using P = OnsetDetectorPicker::Param;
    measure::OnsetDetectorConfig cfg = baseConfig;
    cfg.absoluteDbfs            = static_cast<float> (rows[(size_t) P::AbsDb            ].slider.getValue());
    cfg.peakRelativeDbBelowPeak = static_cast<float> (rows[(size_t) P::PeakDb           ].slider.getValue());
    cfg.rmsWindowMs             = static_cast<int>   (rows[(size_t) P::RmsWindowMs      ].slider.getValue());
    if (rmsWindowEdited)
        cfg.rmsHopMs            = std::max (1, cfg.rmsWindowMs / 3);
    cfg.rmsDtPeakFraction       =                    rows[(size_t) P::RmsDtPeakFraction].slider.getValue();
    cfg.rmsPeakFloorDb          =                    rows[(size_t) P::RmsPeakFloorDb   ].slider.getValue();
    cfg.hfcRiseFactor           =                    rows[(size_t) P::HfcRiseFactor    ].slider.getValue();
    cfg.spectralFluxRiseFactor  =                    rows[(size_t) P::FluxRiseFactor   ].slider.getValue();
    cfg.highPassCutoffHz        =                    rows[(size_t) P::HpCutoffHz       ].slider.getValue();
    cfg.earlyPeakDbBelow        = static_cast<float> (rows[(size_t) P::EarlyPeakDbBelow ].slider.getValue());
    cfg.earlyPeakWindowMs       = static_cast<int>   (rows[(size_t) P::EarlyPeakWindowMs].slider.getValue());
    if (auto k = getKind(); k.has_value())
        cfg.kind = *k;
    return cfg;
}

void OnsetDetectorPicker::setParams (const measure::OnsetDetectorConfig& cfg)
{
    using P = OnsetDetectorPicker::Param;
    baseConfig = cfg;
    rmsWindowEdited = false;
    rows[(size_t) P::AbsDb            ].slider.setValue (cfg.absoluteDbfs,            juce::dontSendNotification);
    rows[(size_t) P::PeakDb           ].slider.setValue (cfg.peakRelativeDbBelowPeak, juce::dontSendNotification);
    rows[(size_t) P::RmsWindowMs      ].slider.setValue (cfg.rmsWindowMs,             juce::dontSendNotification);
    rows[(size_t) P::RmsDtPeakFraction].slider.setValue (cfg.rmsDtPeakFraction,       juce::dontSendNotification);
    rows[(size_t) P::RmsPeakFloorDb   ].slider.setValue (cfg.rmsPeakFloorDb,          juce::dontSendNotification);
    rows[(size_t) P::HfcRiseFactor    ].slider.setValue (cfg.hfcRiseFactor,           juce::dontSendNotification);
    rows[(size_t) P::FluxRiseFactor   ].slider.setValue (cfg.spectralFluxRiseFactor,  juce::dontSendNotification);
    rows[(size_t) P::HpCutoffHz       ].slider.setValue (cfg.highPassCutoffHz,        juce::dontSendNotification);
    rows[(size_t) P::EarlyPeakDbBelow ].slider.setValue (cfg.earlyPeakDbBelow,        juce::dontSendNotification);
    rows[(size_t) P::EarlyPeakWindowMs].slider.setValue (cfg.earlyPeakWindowMs,       juce::dontSendNotification);
}

void OnsetDetectorPicker::setFromSchema (const schemas::ShortOnsetConfig& s)
{
    measure::OnsetDetectorConfig cfg;
    cfg.absoluteDbfs            = s.absoluteDbfs;
    cfg.peakRelativeDbBelowPeak = s.peakRelativeDbBelowPeak;
    cfg.rmsWindowMs             = s.rmsWindowMs;
    cfg.rmsHopMs                = s.rmsHopMs;
    cfg.rmsRiseRatio            = s.rmsRiseRatio;
    cfg.rmsDtPeakFraction       = s.rmsDtPeakFraction;
    cfg.rmsPeakFloorDb          = s.rmsPeakFloorDb;
    cfg.spectralFftSize         = s.spectralFftSize;
    cfg.spectralHopSize         = s.spectralHopSize;
    cfg.spectralFluxRiseFactor  = s.spectralFluxRiseFactor;
    cfg.hfcRiseFactor           = s.hfcRiseFactor;
    cfg.highPassCutoffHz        = s.highPassCutoffHz;
    cfg.earlyPeakDbBelow        = s.earlyPeakDbBelow;
    cfg.earlyPeakWindowMs       = s.earlyPeakWindowMs;
    setParams (cfg);

    // Decode the kind string; fall back to EarlyPeakThreshold on unknown.
    if (auto k = measure::onsetDetectorKindFromString (s.kind); k.has_value())
        setKind (*k);
    else
        setKind (measure::OnsetDetectorKind::EarlyPeakThreshold);
}

schemas::ShortOnsetConfig OnsetDetectorPicker::toSchema() const
{
    const auto cfg = getParams();
    schemas::ShortOnsetConfig out;
    if (auto k = getKind(); k.has_value())
        out.kind = measure::toString (*k);
    out.absoluteDbfs            = cfg.absoluteDbfs;
    out.peakRelativeDbBelowPeak = cfg.peakRelativeDbBelowPeak;
    out.rmsWindowMs             = cfg.rmsWindowMs;
    out.rmsHopMs                = cfg.rmsHopMs;
    out.rmsRiseRatio            = cfg.rmsRiseRatio;
    out.rmsDtPeakFraction       = cfg.rmsDtPeakFraction;
    out.rmsPeakFloorDb          = cfg.rmsPeakFloorDb;
    out.spectralFftSize         = cfg.spectralFftSize;
    out.spectralHopSize         = cfg.spectralHopSize;
    out.spectralFluxRiseFactor  = cfg.spectralFluxRiseFactor;
    out.hfcRiseFactor           = cfg.hfcRiseFactor;
    out.highPassCutoffHz        = cfg.highPassCutoffHz;
    out.earlyPeakDbBelow        = cfg.earlyPeakDbBelow;
    out.earlyPeakWindowMs       = cfg.earlyPeakWindowMs;
    return out;
}

void OnsetDetectorPicker::setShowGuide (bool show)
{
    if (showGuide == show) return;
    showGuide = show;
    guideLabel.setVisible (show);
    notifySizeChanged();
}

void OnsetDetectorPicker::setLabelWidth (int px)
{
    labelWidth = juce::jmax (60, px);
    resized();
}

// ── Layout ──────────────────────────────────────────────────────────────────

bool OnsetDetectorPicker::paramVisibleForKind (Param p,
                                                  std::optional<measure::OnsetDetectorKind> k) const
{
    using K = measure::OnsetDetectorKind;
    using P = OnsetDetectorPicker::Param;
    if (! k.has_value())
        return false;   // Auto: hide every parameter; pages still drive the run with per-row defaults.
    switch (p)
    {
        case P::AbsDb:             return *k == K::AbsoluteThreshold;
        case P::PeakDb:            return *k == K::PeakRelative;
        case P::RmsWindowMs:       return *k == K::RmsDerivative || *k == K::HighPassRmsDerivative
                                           || *k == K::PerceptualAttackTime;
        case P::RmsDtPeakFraction: return *k == K::RmsDerivative || *k == K::HighPassRmsDerivative;
        case P::RmsPeakFloorDb:    return *k == K::RmsDerivative || *k == K::HighPassRmsDerivative
                                           || *k == K::PerceptualAttackTime;
        case P::HfcRiseFactor:     return *k == K::HighFrequencyContent;
        case P::FluxRiseFactor:    return *k == K::SpectralFlux;
        case P::HpCutoffHz:        return *k == K::HighPassRmsDerivative;
        case P::EarlyPeakDbBelow:
        case P::EarlyPeakWindowMs: return *k == K::EarlyPeakThreshold;
        case P::Count:             return false;
    }
    return false;
}

void OnsetDetectorPicker::refreshVisibility()
{
    using P = OnsetDetectorPicker::Param;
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
            ? measure::describeOnsetDetectorKind (*k)
            : juce::String ("Each short articulation uses its own saved detector. "
                              "Override here to compare detectors on the same recording "
                              "without re-rendering.");
        guideLabel.setText (text, juce::dontSendNotification);
    }
    guideLabel.setVisible (showGuide);

    // Caption text just changed — re-measure so the wrapped height
    // reflects the new content for the parent's next layout pass.
    remeasureGuideHeight();
}

void OnsetDetectorPicker::remeasureGuideHeight()
{
    using namespace short_picker_detail;
    if (! showGuide || guideLabel.getText().isEmpty())
    {
        if (measuredGuideHeight != 0)
        {
            measuredGuideHeight = 0;
            notifySizeChanged();
        }
        return;
    }

    // Need a real width to wrap against; before the parent has sized us
    // we just keep the previous estimate.  The parent will call us
    // again from its resized() once it has allocated bounds.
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

int OnsetDetectorPicker::getPreferredHeight() const
{
    using namespace short_picker_detail;
    int h = kShortPickerComboH + kShortPickerGap;
    if (showGuide)
        h += measuredGuideHeight + kShortPickerGap;
    const auto k = getKind();
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (paramVisibleForKind (static_cast<P> (i), k))
            h += kShortPickerRowH + kShortPickerGap;
    return h;
}

void OnsetDetectorPicker::resized()
{
    using namespace short_picker_detail;
    // Width changed: re-measure the guide caption so the wrapped height
    // tracks the parent's allocation.  May fire onSizeChanged() and
    // trigger another resized() pass from the parent — that pass will
    // measure the same width again and short-circuit on equality.
    remeasureGuideHeight();
    auto bounds = getLocalBounds();

    auto comboRow = bounds.removeFromTop (kShortPickerComboH);
    kindLabel.setBounds (comboRow.removeFromLeft (labelWidth));
    kindCombo.setBounds (comboRow);
    bounds.removeFromTop (kShortPickerGap);

    if (showGuide)
    {
        guideLabel.setBounds (bounds.removeFromTop (measuredGuideHeight));
        bounds.removeFromTop (kShortPickerGap);
    }

    const auto k = getKind();
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        if (! paramVisibleForKind (static_cast<P> (i), k))
            continue;
        auto row = bounds.removeFromTop (kShortPickerRowH);
        rows[i].label .setBounds (row.removeFromLeft (labelWidth));
        rows[i].slider.setBounds (row);
        bounds.removeFromTop (kShortPickerGap);
    }
}

void OnsetDetectorPicker::notifyChanged()
{
    if (onChanged) onChanged();
}

void OnsetDetectorPicker::notifySizeChanged()
{
    // Defer to avoid recursing into the parent's resized() mid-pass —
    // see the matching note on SustainOnsetDetectorPicker.
    if (! onSizeChanged) return;
    juce::Component::SafePointer<OnsetDetectorPicker> safe (this);
    juce::MessageManager::callAsync ([safe]
    {
        if (safe != nullptr && safe->onSizeChanged)
            safe->onSizeChanged();
    });
}

}  // namespace vstdelayest::ui::widgets
