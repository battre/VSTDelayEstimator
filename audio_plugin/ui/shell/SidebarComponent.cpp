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
constexpr int kRowHeight   = 48;
constexpr int kRowPaddingX = 16;
constexpr int kIconSize    = 14;
constexpr int kIconGap     = 12;
constexpr int kHeaderH     = 56;
constexpr int kFooterH     = 64;
constexpr int kFooterBtnH  = 34;
}

SidebarComponent::SidebarComponent()
{
    cloneForNextPatchButton.setButtonText (app::utf8 (u8"Clone for Next Patch…"));
    cloneForNextPatchButton.setTooltip (
        "Clone this project's plugin, defaults, and articulations for a new patch "
        "while keeping the plugin loaded.");
    cloneForNextPatchButton.onClick = [this]
    {
        if (onCloneForNextPatchClicked)
            onCloneForNextPatchClicked();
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
    const bool isRequired = app::isStepRequired (row.step);

    if (isActive)
        g.setColour (theme::surfaceHi());
    else
        g.setColour (theme::surface());
    g.fillRect (row.bounds);

    // Status glyph: filled disc / check / open circle.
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
        // Tick: simple two-line path inside the disc.
        juce::Path tick;
        tick.startNewSubPath (iconBounds.getX() + iconBounds.getWidth() * 0.25f,
                                iconBounds.getY() + iconBounds.getHeight() * 0.50f);
        tick.lineTo          (iconBounds.getX() + iconBounds.getWidth() * 0.45f,
                                iconBounds.getY() + iconBounds.getHeight() * 0.70f);
        tick.lineTo          (iconBounds.getX() + iconBounds.getWidth() * 0.78f,
                                iconBounds.getY() + iconBounds.getHeight() * 0.30f);
        g.strokePath (tick, juce::PathStrokeType (2.0f));
    }
    else
    {
        g.setColour (isActive ? theme::accent()
                              : isRequired ? theme::pending()
                                            : theme::textDim());
        g.drawEllipse (iconBounds, 2.0f);
    }

    g.setColour (isActive ? theme::accent() : theme::text());
    g.setFont (juce::FontOptions (15.0f, isActive ? juce::Font::bold : juce::Font::plain));
    const auto textBounds = juce::Rectangle<int> (
        kRowPaddingX + kIconSize + kIconGap,
        row.bounds.getY(),
        row.bounds.getWidth() - (kRowPaddingX + kIconSize + kIconGap) - kRowPaddingX,
        row.bounds.getHeight());
    g.drawText (app::stepName (row.step), textBounds, juce::Justification::centredLeft);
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
