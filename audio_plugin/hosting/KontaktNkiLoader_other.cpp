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
#include "KontaktNkiLoader.h"

namespace vstdelayest::hosting
{

bool KontaktNkiLoader::isSyntheticDropSupported() noexcept
{
    return false;
}

bool KontaktNkiLoader::trySyntheticDrop (juce::Component*, const juce::File&)
{
    return false;
}

void KontaktNkiLoader::pumpDispatchLoopUntil (int millisecondsToRunFor)
{
    if (millisecondsToRunFor <= 0)
        return;
#if JUCE_MODAL_LOOPS_PERMITTED
    if (auto* mm = juce::MessageManager::getInstanceWithoutCreating())
        mm->runDispatchLoopUntil (millisecondsToRunFor);
#else
    juce::Thread::sleep (millisecondsToRunFor);
#endif
}

void KontaktNkiLoader::drainPendingMessages (int)
{
#if JUCE_MODAL_LOOPS_PERMITTED
    if (auto* mm = juce::MessageManager::getInstanceWithoutCreating())
        mm->runDispatchLoopUntil (0);
#endif
}

}  // namespace vstdelayest::hosting
