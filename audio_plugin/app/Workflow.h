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

#include "../project/Project.h"

namespace vstdelayest::app
{

/** The six workflow steps that drive the sidebar in the project view.
 *  Order is the order shown to the user. */
enum class Step
{
    Configure,
    Articulations,
    Checks,
    Measure,
    Analyze,
    Audition
};

/** All steps in display order. */
inline constexpr std::array<Step, 6> kAllSteps {
    Step::Configure,
    Step::Articulations,
    Step::Checks,
    Step::Measure,
    Step::Analyze,
    Step::Audition
};

/** Human-readable name shown in the sidebar. */
[[nodiscard]] const char* stepName (Step s) noexcept;

/** Short identifier suitable for telemetry / logging. */
[[nodiscard]] const char* stepId (Step s) noexcept;

/** True when @a project's on-disk state satisfies the requirements of
 *  @a step.  Used by the sidebar to draw a check vs an empty circle.
 *
 *  Optional steps (Checks, Audition) are reported "complete" only when
 *  there is concrete on-disk evidence the user has used them; the sidebar
 *  draws those as "neutral" via `isStepRequired()` so users don't feel
 *  guilted into clicking optional steps. */
[[nodiscard]] bool isStepComplete (const project::Project& project, Step step);

/** True when the step blocks the workflow if not done.  Configure /
 *  Articulations / Measure / Analyze are required; Checks / Audition are
 *  advisory.  The sidebar uses this to decide whether an unfinished step
 *  appears as "pending" (warm) or "neutral" (cold). */
[[nodiscard]] bool isStepRequired (Step step) noexcept;

}  // namespace vstdelayest::app
