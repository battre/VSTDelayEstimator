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

#include "../../measure/LegatoOnsetDetector.h"
#include "../../schemas/Articulation.h"

namespace vstdelayest::ui::widgets
{

/** Sibling of @ref OnsetDetectorPicker for the legato-transition
 *  detectors.  Same shape, same single-source-of-truth role: AnalyzePage
 *  and ArticulationsPage both embed this widget so the detector list,
 *  parameter list, and parameter ranges only ever live here.  See
 *  @ref OnsetDetectorPicker for the full design rationale. */
class LegatoOnsetDetectorPicker final : public juce::Component
{
public:
    explicit LegatoOnsetDetectorPicker (bool includeAuto);
    ~LegatoOnsetDetectorPicker() override = default;

    std::function<void()> onChanged;
    std::function<void()> onSizeChanged;

    [[nodiscard]] std::optional<measure::LegatoOnsetDetectorKind> getKind() const;
    void setKind (std::optional<measure::LegatoOnsetDetectorKind>);

    [[nodiscard]] measure::LegatoOnsetDetectorConfig getParams() const;
    void setParams (const measure::LegatoOnsetDetectorConfig& cfg);

    void                                 setFromSchema (const schemas::LegatoOnsetConfig&);
    [[nodiscard]] schemas::LegatoOnsetConfig toSchema() const;

    void setShowGuide (bool show);
    void setLabelWidth (int px);

    [[nodiscard]] int getPreferredHeight() const;

    void resized() override;
    void paint (juce::Graphics&) override {}

    enum class Param
    {
        CentsTolerance,
        SustainMs,
        SlopeFraction,
        FluxFraction,
        BalanceThreshold,
        Count
    };

private:
    struct Row
    {
        juce::Label  label;
        juce::Slider slider;
    };

    void refreshVisibility();
    void notifyChanged();
    void notifySizeChanged();
    /** Re-measure the wrapped height of @ref guideLabel for the picker's
     *  current width.  See the matching helper on
     *  @ref OnsetDetectorPicker for the rationale. */
    void remeasureGuideHeight();
    [[nodiscard]] bool paramVisibleForKind (Param,
                                              std::optional<measure::LegatoOnsetDetectorKind>) const;

    bool                                     includeAuto;
    juce::Label                              kindLabel;
    juce::ComboBox                           kindCombo;
    juce::Label                              guideLabel;
    bool                                     showGuide { true };
    int                                      labelWidth { 220 };
    int                                      measuredGuideHeight { 60 };

    std::array<Row, static_cast<std::size_t> (Param::Count)> rows;
    measure::LegatoOnsetDetectorConfig       baseConfig {};
    bool                                     centsSliderEdited { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LegatoOnsetDetectorPicker)
};

}  // namespace vstdelayest::ui::widgets
