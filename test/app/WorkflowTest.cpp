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
// Tests for app/Workflow.

#include <gtest/gtest.h>

#include <juce_core/juce_core.h>

#include <audio_plugin/app/Workflow.h>
#include <audio_plugin/io/YamlIO.h>
#include <audio_plugin/project/Project.h>
#include <audio_plugin/project/ProjectScaffold.h>
#include <audio_plugin/schemas/Articulation.h>
#include <audio_plugin/schemas/Project.h>

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        dir = juce::File::createTempFile ("vstdelayest_workflow").getNonexistentSibling();
        dir.createDirectory();
    }
    ~ScopedTempDir() { dir.deleteRecursively(); }
    [[nodiscard]] juce::File root() const { return dir; }
private:
    juce::File dir;
};

void writeStub (const juce::File& f)
{
    YAML::Node n;
    n["schema"] = "vstdelay/stub/v1";
    vstdelayest::io::YamlIO::saveAtomic (f, n);
}

}  // namespace

TEST (Workflow, StepNamesAreStable)
{
    using namespace vstdelayest::app;
    EXPECT_STREQ (stepName (Step::Configure),     "Configure");
    EXPECT_STREQ (stepName (Step::Articulations), "Articulations");
    EXPECT_STREQ (stepName (Step::Audition),      "Audition");
    EXPECT_STREQ (stepId   (Step::Audition),      "audition");
}

TEST (Workflow, RequiredVsOptionalSteps)
{
    using namespace vstdelayest::app;
    EXPECT_TRUE  (isStepRequired (Step::Configure));
    EXPECT_TRUE  (isStepRequired (Step::Articulations));
    EXPECT_TRUE  (isStepRequired (Step::Measure));
    EXPECT_TRUE  (isStepRequired (Step::Analyze));
    EXPECT_FALSE (isStepRequired (Step::Checks));
    EXPECT_FALSE (isStepRequired (Step::Audition));
}

TEST (Workflow, FreshProjectMarksEverythingIncomplete)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    auto project = project::ProjectScaffold::create (
        tmp.root().getChildFile ("p"), "p");

    for (const auto step : app::kAllSteps)
        EXPECT_FALSE (app::isStepComplete (project, step))
            << "Fresh project should not satisfy step " << app::stepId (step);
}

TEST (Workflow, ConfigureNeedsBothPluginAndPatch)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    auto project = project::ProjectScaffold::create (
        tmp.root().getChildFile ("p"), "p");

    writeStub (project.root().getChildFile ("plugin.yaml"));
    EXPECT_FALSE (app::isStepComplete (project, app::Step::Configure))
        << "Plugin without patch should not complete Configure";

    project.data().patchYaml = "patch.yaml";
    writeStub (project.root().getChildFile ("patch.yaml"));
    EXPECT_TRUE (app::isStepComplete (project, app::Step::Configure));
}

TEST (Workflow, ArticulationsCompleteOnceFilesExist)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    auto project = project::ProjectScaffold::create (
        tmp.root().getChildFile ("p"), "p");

    EXPECT_FALSE (app::isStepComplete (project, app::Step::Articulations));

    writeStub (project.root().getChildFile ("articulations/sustain.yaml"));
    project.refresh();
    EXPECT_TRUE (app::isStepComplete (project, app::Step::Articulations));
}

TEST (Workflow, OptionalStepsNeverReportComplete)
{
    using namespace vstdelayest;
    ScopedTempDir tmp;
    auto project = project::ProjectScaffold::create (
        tmp.root().getChildFile ("p"), "p");

    EXPECT_FALSE (app::isStepComplete (project, app::Step::Checks));
    EXPECT_FALSE (app::isStepComplete (project, app::Step::Audition));
}
