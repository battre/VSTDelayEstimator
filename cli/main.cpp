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
#include <string>
#include <vector>

#include <juce_events/juce_events.h>

#include "CliRunner.h"
#include "../audio_plugin/measure/OfflineRenderer.h"

int main (int argc, char** argv)
{
    // Flush progress lines immediately even when stdout/stderr is piped
    // (e.g. when `run-batch` spawns `run-one` as a child process).
    std::cout.setf (std::ios::unitbuf);
    std::cerr.setf (std::ios::unitbuf);

    // VST3 / AudioUnit hosting on macOS requires JUCE's GUI/message-loop
    // initialisation so plugins and MessageManager singletons initialise and
    // tear down cleanly without leak assertions.
    const juce::ScopedJuceInitialiser_GUI juceInit;

    // The CLI renders on the message thread without ever running a dispatch
    // loop; pump it briefly before each offline render so plugins that apply
    // state asynchronously (e.g. EastWest Opus script parameters such as
    // TRUE LEGATO) behave the same as in the GUI.
    vstdelayest::measure::OfflineRenderer::setPumpMessageLoopBeforeRenders (true);

    std::vector<std::string> args;
    if (argc > 1)
    {
        args.reserve (static_cast<std::size_t> (argc - 1));
        for (int i = 1; i < argc; ++i)
            args.emplace_back (argv[i]);
    }

    return vstdelayest::cli::runCli (args, std::cout, std::cerr);
}
