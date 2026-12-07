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

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "../../app/Workflow.h"
#include "../../project/Project.h"

namespace vstdelayest::ui::shell
{

/** Vertical step list shown along the left edge of `AppShell`.
 *  Renders one row per `app::Step`; the active step is highlighted, complete
 *  steps get a check mark, required-but-pending steps get a warm circle,
 *  optional steps get a cool dot.
 *
 *  Click handling: each row reports its step via `onStepClicked`; AppShell
 *  decides whether to navigate. */
class SidebarComponent final : public juce::Component
{
public:
    SidebarComponent();

    /** Drive the highlight + per-row icons.  @a project may be nullptr when
     *  no project is open; in that case all rows render as inactive. */
    void setProject (const project::Project* project);
    void setActiveStep (app::Step step);

    /** Invoked on the message thread when the user clicks a row. */
    std::function<void (app::Step)> onStepClicked;

    /** Invoked on the message thread when the user clicks "Clone for Next Patch…"
     *  in the sidebar footer. */
    std::function<void()> onCloneForNextPatchClicked;

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent& e) override;

    /** Width the sidebar wants to occupy.  AppShell uses this for layout. */
    static constexpr int kPreferredWidth = 220;

private:
    struct Row
    {
        app::Step step;
        juce::Rectangle<int> bounds;
    };

    void rebuildRows();
    void paintRow (juce::Graphics& g, const Row& row);

    const project::Project* projectPtr { nullptr };
    app::Step               activeStep { app::Step::Configure };
    std::vector<Row>        rows;
    juce::TextButton        cloneForNextPatchButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SidebarComponent)
};

}  // namespace vstdelayest::ui::shell
