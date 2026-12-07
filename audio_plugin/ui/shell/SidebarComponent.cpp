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
#include "SidebarComponent.h"

#include "../../app/Theme.h"
#include "../../app/Utf8.h"

namespace vstdelayest::ui::shell
{

namespace
{
constexpr int kRowHeight     = 48;
constexpr int kRowPaddingX   = 14;
constexpr int kIconSize      = 20;
constexpr int kOptionalIcon  = 16;
constexpr int kIconGap       = 10;
constexpr int kBadgeWidth    = 54;
constexpr int kBadgeHeight   = 18;
constexpr int kBadgeGap      = 6;
constexpr int kHeaderH       = 56;
constexpr int kFooterH       = 64;
constexpr int kFooterBtnH    = 34;
}

SidebarComponent::StepDisplayInfo SidebarComponent::stepDisplayInfo (app::Step step) noexcept
{
    switch (step)
    {
        case app::Step::Configure:     return { 1, false, ""         };
        case app::Step::Articulations: return { 2, false, ""         };
        case app::Step::Checks:        return { 0, true,  "Optional" };
        case app::Step::Measure:       return { 3, false, ""         };
        case app::Step::Analyze:       return { 4, false, ""         };
        case app::Step::Audition:      return { 0, true,  "Optional" };
    }
    return { 0, false, "" };
}

SidebarComponent::SidebarComponent()
{
    cloneForNextPatchButton.setButtonText (app::utf8 (u8"Clone for Next Patch…"));
    cloneForNextPatchButton.setTooltip (
        "Clone this project's plugin, defaults, and articulations for a new patch "
        "while keeping the plugin loaded.");
    juce::Component::SafePointer<SidebarComponent> safeSelf (this);
    cloneForNextPatchButton.onClick = [safeSelf]
    {
        if (safeSelf != nullptr && safeSelf->onCloneForNextPatchClicked)
            safeSelf->onCloneForNextPatchClicked();
    };
    addChildComponent (cloneForNextPatchButton);
    rebuildRows();
}

void SidebarComponent::setProject (const project::Project* p)
{
    projectPtr = p;
    cloneForNextPatchButton.setVisible (projectPtr != nullptr);
    repaint();
}

void SidebarComponent::setActiveStep (app::Step s)
{
    activeStep = s;
    repaint();
}

void SidebarComponent::resized()
{
    rebuildRows();
    auto footer = getLocalBounds().removeFromBottom (kFooterH);
    footer.removeFromRight (1);  // leave 1px right-edge separator clear
    const int padY = (kFooterH - kFooterBtnH) / 2;
    cloneForNextPatchButton.setBounds (footer.reduced (kRowPaddingX, padY));
}

void SidebarComponent::rebuildRows()
{
    rows.clear();
    int y = kHeaderH;
    for (const auto step : app::kAllSteps)
    {
        rows.push_back ({ step, juce::Rectangle<int> (0, y, getWidth(), kRowHeight) });
        y += kRowHeight;
    }
}

void SidebarComponent::paint (juce::Graphics& g)
{
    g.fillAll (theme::surface());

    g.setColour (theme::text());
    g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
    g.drawText ("Workflow",
                getLocalBounds().withHeight (kHeaderH).reduced (kRowPaddingX, 0),
                juce::Justification::centredLeft);

    for (const auto& row : rows)
        paintRow (g, row);

    if (projectPtr != nullptr && getHeight() > kFooterH)
    {
        g.setColour (theme::border());
        g.fillRect (kRowPaddingX, getHeight() - kFooterH, getWidth() - kRowPaddingX * 2 - 1, 1);
    }

    // Right-edge separator between sidebar and pages.
    g.setColour (theme::border());
    g.fillRect (getWidth() - 1, 0, 1, getHeight());
}

void SidebarComponent::paintRow (juce::Graphics& g, const Row& row)
{
    const bool isActive   = row.step == activeStep;
    const bool isComplete = projectPtr != nullptr
                              && app::isStepComplete (*projectPtr, row.step);
    const auto info       = stepDisplayInfo (row.step);

    if (isActive)
        g.setColour (theme::surfaceHi());
    else
        g.setColour (theme::surface());
    g.fillRect (row.bounds);

    // Status glyph column (aligned vertically across all rows).
    const auto iconBounds = juce::Rectangle<float> (
        static_cast<float> (kRowPaddingX),
        static_cast<float> (row.bounds.getY() + (kRowHeight - kIconSize) / 2),
        static_cast<float> (kIconSize),
        static_cast<float> (kIconSize));

    if (isComplete)
    {
        g.setColour (theme::success());
        g.fillEllipse (iconBounds);
        g.setColour (theme::bg());
        juce::Path tick;
        tick.startNewSubPath (iconBounds.getX() + iconBounds.getWidth() * 0.25f,
                              iconBounds.getY() + iconBounds.getHeight() * 0.52f);
        tick.lineTo          (iconBounds.getX() + iconBounds.getWidth() * 0.44f,
                              iconBounds.getY() + iconBounds.getHeight() * 0.71f);
        tick.lineTo          (iconBounds.getX() + iconBounds.getWidth() * 0.77f,
                              iconBounds.getY() + iconBounds.getHeight() * 0.31f);
        g.strokePath (tick, juce::PathStrokeType (2.0f));
    }
    else if (info.isOptional)
    {
        // Lighter dashed circle centered in the icon column for optional steps.
        const auto optBounds = iconBounds.withSizeKeepingCentre (
            static_cast<float> (kOptionalIcon),
            static_cast<float> (kOptionalIcon));
        juce::Path circle;
        circle.addEllipse (optBounds);

        const float dashLengths[2] = { 3.0f, 3.0f };
        juce::Path dashed;
        juce::PathStrokeType (1.5f).createDashedStroke (dashed, circle, dashLengths, 2);
        g.setColour (isActive ? theme::accent() : theme::textDim().withAlpha (0.55f));
        g.fillPath (dashed);
    }
    else
    {
        // Required step: numbered circle (1..4).
        if (isActive)
        {
            g.setColour (theme::accent().withAlpha (0.16f));
            g.fillEllipse (iconBounds);
        }

        const auto strokeCol = isActive ? theme::accent()
                                        : theme::textDim().brighter (0.15f);
        g.setColour (strokeCol);
        g.drawEllipse (iconBounds.reduced (0.75f), 1.6f);

        g.setColour (isActive ? theme::accent() : theme::text());
        g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
        g.drawText (juce::String (info.requiredNumber),
                    iconBounds.toNearestInt(),
                    juce::Justification::centred,
                    false);
    }

    // Optional pill badge on the right side for Checks / Audition.
    int rightReserve = kRowPaddingX;
    if (info.isOptional && info.badgeText[0] != '\0')
    {
        const auto badgeBounds = juce::Rectangle<int> (
            row.bounds.getRight() - kRowPaddingX - kBadgeWidth,
            row.bounds.getY() + (kRowHeight - kBadgeHeight) / 2,
            kBadgeWidth,
            kBadgeHeight);
        const auto badgeFloat = badgeBounds.toFloat();

        g.setColour (theme::surfaceHi().withAlpha (isActive ? 0.95f : 0.7f));
        g.fillRoundedRectangle (badgeFloat, badgeFloat.getHeight() * 0.5f);
        g.setColour (theme::border());
        g.drawRoundedRectangle (badgeFloat.reduced (0.5f), badgeFloat.getHeight() * 0.5f, 1.0f);

        g.setColour (theme::textDim());
        g.setFont (juce::FontOptions (10.5f));
        g.drawText (info.badgeText, badgeBounds, juce::Justification::centred, false);

        rightReserve = kRowPaddingX + kBadgeWidth + kBadgeGap;
    }

    // Step label: required steps carry stronger visual weight than optional steps.
    const auto textColour = isActive
        ? theme::accent()
        : (info.isOptional ? theme::textDim().brighter (0.2f) : theme::text());
    const float fontSize = info.isOptional ? 13.5f : 14.5f;
    const auto  fontStyle = isActive ? juce::Font::bold : juce::Font::plain;

    g.setColour (textColour);
    g.setFont (juce::FontOptions (fontSize, fontStyle));
    const int textX = kRowPaddingX + kIconSize + kIconGap;
    const int textW = juce::jmax (0, row.bounds.getWidth() - textX - rightReserve);
    const auto textBounds = juce::Rectangle<int> (
        textX,
        row.bounds.getY(),
        textW,
        row.bounds.getHeight());
    g.drawFittedText (app::stepName (row.step),
                      textBounds,
                      juce::Justification::centredLeft,
                      1,
                      0.8f);
}

void SidebarComponent::mouseUp (const juce::MouseEvent& e)
{
    if (! onStepClicked)
        return;
    for (const auto& row : rows)
        if (row.bounds.contains (e.getPosition()))
        {
            onStepClicked (row.step);
            return;
        }
}

}  // namespace vstdelayest::ui::shell
