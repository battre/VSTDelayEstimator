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
// Custom test entry point.
//
// Replaces GTest::gtest_main so we can wrap RUN_ALL_TESTS() in a
// ScopedJuceInitialiser_GUI.  Its destructor calls shutdownJuce_GUI() →
// DeletedAtShutdown::deleteAll() + MessageManager::deleteInstance(), which
// tears down the JUCE singletons (ShutdownDetector, MessageManager, …) that
// any Timer-using code lazily creates during tests.  Without this, those
// singletons leak at process exit and JUCE's leak detector asserts.

#include <gtest/gtest.h>
#include <juce_events/juce_events.h>

int main (int argc, char** argv)
{
    const juce::ScopedJuceInitialiser_GUI juceInit;
    testing::InitGoogleTest (&argc, argv);
    return RUN_ALL_TESTS();
}
