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
// Translation-unit aggregator for the audio_plugin JUCE module.
//
// JUCE's module system expects exactly one .cpp file at the module root that
// pulls in every other source file the module owns.

#include "audio_plugin.h"

#include "schemas/Plugin.cpp"
#include "schemas/Patch.cpp"
#include "schemas/Articulation.cpp"
#include "schemas/Manifest.cpp"
#include "schemas/Project.cpp"
#include "io/YamlIO.cpp"
#include "io/AudioIO.cpp"
#include "io/ExpressionMapIO.cpp"

#include "project/Project.cpp"
#include "project/ProjectIO.cpp"
#include "project/ProjectScaffold.cpp"
#include "app/Recents.cpp"

#include "project/ProjectDuplicator.cpp"

// Plugin + patch restore on project open.
#include "project/PluginLoader.cpp"

#include "hosting/PluginScanner.cpp"
#include "hosting/PluginScanWorker.cpp"

#include "hosting/PreviewAudioPlayer.cpp"
#include "hosting/HostedPluginManager.cpp"

#include "measure/OfflineRenderer.cpp"

#include "measure/Features.cpp"

#include "analysis/YinPitchDetector.cpp"
#include "analysis/ArrivalDetector.cpp"

#include "analysis/Thresholds.cpp"
#include "analysis/Aggregate.cpp"
#include "analysis/Recommend.cpp"
#include "analysis/HtmlReport.cpp"

#include "measure/Cell.cpp"
#include "measure/MidiBuilders.cpp"
#include "measure/OnsetDetector.cpp"
#include "measure/LegatoOnsetDetector.cpp"
#include "measure/SustainOnsetDetector.cpp"
#include "measure/Strategies.cpp"
#include "measure/PlanExpansion.cpp"

#include "measure/Pipeline.cpp"
#include "measure/BatchRunner.cpp"
#include "measure/RangeProber.cpp"
#include "measure/DynamicsProber.cpp"

#include "check/PrefixCheck.cpp"
#include "check/RoundRobinCheck.cpp"
#include "check/MetronomeCheck.cpp"

// MIDI Learn coordinator (used by RangeNotePicker; fed by PluginProcessor).
#include "app/MidiLearn.cpp"

#include "audition/Phrases.cpp"
#include "audition/PhraseBuilder.cpp"
#include "audition/AuditionEngine.cpp"

#include "app/Workflow.cpp"
#include "ui/shell/SidebarComponent.cpp"
#include "ui/widgets/BatchQueueDialog.cpp"
#include "ui/pages/WelcomePage.cpp"

#include "project/PatchIO.cpp"
#include "ui/widgets/PluginBrowser.cpp"
#include "ui/widgets/PluginEditorWindow.cpp"
#include "ui/pages/ConfigurePage.cpp"

#include "ui/widgets/RangeNotePicker.cpp"
#include "ui/widgets/MidiEventListEditor.cpp"
#include "ui/widgets/OnsetDetectorPicker.cpp"
#include "ui/widgets/LegatoOnsetDetectorPicker.cpp"
#include "ui/widgets/SustainOnsetDetectorPicker.cpp"
#include "ui/pages/ArticulationFormIo.cpp"
#include "ui/widgets/ExpressionMapImportDialog.cpp"
#include "ui/widgets/FindRangesDialog.cpp"
#include "ui/pages/ArticulationsPage.cpp"

#include "ui/pages/ChecksPage.cpp"

#include "ui/widgets/LogView.cpp"
#include "ui/pages/MeasurePage.cpp"

#include "ui/widgets/CellInspectorWindow.cpp"
#include "ui/pages/AnalyzePage.cpp"

#include "ui/pages/AuditionPage.cpp"

// AppShell pulls in every page; include it last so the types are in scope.
#include "app/AppShell.cpp"
