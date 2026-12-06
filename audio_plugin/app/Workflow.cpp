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
#include "Workflow.h"

namespace vstdelayest::app
{

const char* stepName (Step s) noexcept
{
    switch (s)
    {
        case Step::Configure:     return "Configure";
        case Step::Articulations: return "Articulations";
        case Step::Checks:        return "Sanity Checks";
        case Step::Measure:       return "Measure";
        case Step::Analyze:       return "Analyze";
        case Step::Audition:      return "Audition";
    }
    return "Configure";
}

const char* stepId (Step s) noexcept
{
    switch (s)
    {
        case Step::Configure:     return "configure";
        case Step::Articulations: return "articulations";
        case Step::Checks:        return "checks";
        case Step::Measure:       return "measure";
        case Step::Analyze:       return "analyze";
        case Step::Audition:      return "audition";
    }
    return "configure";
}

bool isStepRequired (Step step) noexcept
{
    switch (step)
    {
        case Step::Checks:
        case Step::Audition:
            return false;
        case Step::Configure:
        case Step::Articulations:
        case Step::Measure:
        case Step::Analyze:
            return true;
    }
    return true;
}

bool isStepComplete (const project::Project& project, Step step)
{
    switch (step)
    {
        case Step::Configure:
            // The headline of "configure" is having a captured patch; just
            // having a plugin file selected isn't enough to proceed.
            return project.hasPlugin() && project.hasPatch();

        case Step::Articulations: return project.hasArticulations();
        case Step::Measure:       return project.hasRun();
        case Step::Analyze:       return project.hasReport();

        case Step::Checks:
        case Step::Audition:
            // Optional steps: the sidebar shows them as neutral so users
            // don't feel guilted into clicking steps they don't need.
            return false;
    }
    return false;
}

}  // namespace vstdelayest::app
