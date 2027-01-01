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
#include <iostream>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "DemonstratorModel.h"
#include "DemonstratorWindow.h"

namespace
{

class VstDelayDemonstratorApp final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "VstDelayDemonstrator"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override          { return true; }

    void initialise (const juce::String& /*commandLine*/) override
    {
        const auto args = getCommandLineParameterArray();
        auto config = vstdelayest::demonstrator::parseDemonstratorArgs (args);

        if (config.showHelp)
        {
            std::cout << vstdelayest::demonstrator::demonstratorUsageText();
            quit();
            return;
        }
        if (! config.parseError.empty())
        {
            std::cerr << "Error: " << config.parseError << "\n\n"
                      << vstdelayest::demonstrator::demonstratorUsageText();
            setApplicationReturnValue (1);
            quit();
            return;
        }
        if (config.planInputs.empty())
        {
            std::cerr << "Error: Provide at least one directory containing batch_plan.yaml.\n\n"
                      << vstdelayest::demonstrator::demonstratorUsageText();
            setApplicationReturnValue (1);
            quit();
            return;
        }

        vstdelayest::demonstrator::DemonstratorCatalog catalog;
        const auto stats = catalog.loadFromInputs (
            config.planInputs, config.filter, config.roles, config.tier);
        std::cout << "[VstDelayDemonstrator] Scanned " << stats.plansScanned
                  << " plan(s), loaded " << stats.instrumentsLoaded
                  << " instrument(s), " << stats.poolEntries
                  << " (instrument, articulation, role) pool entries ("
                  << stats.totalCells << " cells).\n";

        if (catalog.empty())
        {
            std::cerr << "Error: No measured articulations with recorded WAVs found.\n";
            setApplicationReturnValue (1);
            quit();
            return;
        }

        mainWindow = std::make_unique<vstdelayest::demonstrator::DemonstratorWindow> (
            std::move (config), std::move (catalog));
    }

    void shutdown() override
    {
        mainWindow.reset();
    }

    void systemRequestedQuit() override
    {
        quit();
    }

private:
    std::unique_ptr<vstdelayest::demonstrator::DemonstratorWindow> mainWindow;
};

}  // namespace

START_JUCE_APPLICATION (VstDelayDemonstratorApp)
