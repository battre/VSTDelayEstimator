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
#pragma once

#include <array>
#include <functional>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../measure/OnsetDetector.h"
#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::widgets
{

/** Combined detector-kind combo + per-kind parameter sliders for the
 *  "short" articulation detectors.
 *
 *  Single source of truth for every page that exposes onset detectors:
 *  the AnalyzePage's run-level override and the ArticulationsPage's
 *  per-articulation default both embed this widget so they cannot drift
 *  apart.  Detector list, parameter list, parameter ranges, slider
 *  styles, and per-kind visibility live here only — adding a new
 *  detector or a new parameter is a one-place change.
 *
 *  Layout: combo on the first row (with an optional "Auto
 *  (per-articulation)" entry), an optional descriptive guide line
 *  below it, then one row per parameter visible for the active
 *  detector kind.  The widget owns all child controls; the parent
 *  positions the picker as a single rectangle and consults
 *  @ref getPreferredHeight to size that rectangle. */
class OnsetDetectorPicker final : public juce::Component
{
public:
    /** @param includeAuto  add an "Articulation default" entry that
     *  maps to nullopt in @ref getKind.  Used by the AnalyzePage. */
    explicit OnsetDetectorPicker (bool includeAuto);
    ~OnsetDetectorPicker() override = default;

    /** Fired on every combo or slider change. */
    std::function<void()> onChanged;
    /** Fired when the visible-row count changes (kind change).  Parent
     *  should re-run its layout in response. */
    std::function<void()> onSizeChanged;

    /** Currently-selected detector kind, or nullopt for "Auto". */
    [[nodiscard]] std::optional<measure::OnsetDetectorKind> getKind() const;
    /** Set the active kind.  Pass nullopt to select "Auto" — only valid
     *  when constructed with includeAuto = true; otherwise the call is
     *  treated as a no-op. */
    void setKind (std::optional<measure::OnsetDetectorKind>);

    /** Read every slider into a measure-side config struct. */
    [[nodiscard]] measure::OnsetDetectorConfig getParams() const;
    /** Push every numeric field of @p cfg into the matching slider. */
    void setParams (const measure::OnsetDetectorConfig& cfg);

    /** Convenience: round-trip the schema struct used by Articulation
     *  YAML.  When the picker is in "Auto" mode, the returned config
     *  carries the default kind ("rms_derivative"); callers that don't
     *  want that should check getKind().has_value() first. */
    void                                setFromSchema (const schemas::ShortOnsetConfig&);
    [[nodiscard]] schemas::ShortOnsetConfig toSchema() const;

    /** Show / hide the descriptive caption under the combo. */
    void setShowGuide (bool show);

    /** Width reserved for the parameter labels.  Pages with limited width
     *  (the right-rail sliders inside ArticulationsPage's form) can dial
     *  this down. */
    void setLabelWidth (int px);

    /** Total height needed given the current detector kind and
     *  guide-visibility.  Use this in the parent's resized(). */
    [[nodiscard]] int getPreferredHeight() const;

    void resized() override;
    void paint (juce::Graphics&) override {}

    /** One parameter slider + its label.  Indexed by the per-kind
     *  visibility table so resized() can hide rows that don't apply to
     *  the active detector.  Public so the .cpp file's ParamSpec table
     *  and the implementation file's free helpers can index by it. */
    enum class Param
    {
        AbsDb,
        PeakDb,
        RmsWindowMs,
        RmsDtPeakFraction,
        RmsPeakFloorDb,
        HfcRiseFactor,
        FluxRiseFactor,
        HpCutoffHz,
        EarlyPeakDbBelow,
        EarlyPeakWindowMs,
        Count
    };

private:
    struct Row
    {
        juce::Label  label;
        juce::Slider slider;
    };

    void rebuildLabels();
    void refreshVisibility();
    void notifyChanged();
    void notifySizeChanged();
    /** Re-measure the wrapped height of @ref guideLabel for the picker's
     *  current width.  Updates @ref measuredGuideHeight and fires
     *  @ref onSizeChanged if the value changed — so the parent re-runs
     *  layout with the new preferred height. */
    void remeasureGuideHeight();

    [[nodiscard]] bool paramVisibleForKind (Param, std::optional<measure::OnsetDetectorKind>) const;

    bool                                     includeAuto;
    juce::Label                              kindLabel;
    juce::ComboBox                           kindCombo;
    juce::Label                              guideLabel;
    bool                                     showGuide { true };
    int                                      labelWidth { 220 };
    /** Wrapped height of the guide caption at the current picker width.
     *  Recomputed whenever the kind (and therefore the caption text) or
     *  the width changes. */
    int                                      measuredGuideHeight { 60 };

    std::array<Row, static_cast<std::size_t> (Param::Count)> rows;
    measure::OnsetDetectorConfig             baseConfig {};
    bool                                     rmsWindowEdited { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OnsetDetectorPicker)
};

}  // namespace vstdelayest::ui::widgets
