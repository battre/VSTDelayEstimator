cmake_minimum_required(VERSION 3.25 FATAL_ERROR)

set(CMAKE_POLICY_DEFAULT_CMP0141 NEW CACHE STRING "" FORCE)

# macOS minimum deployment target (11.0+ required by modern Apple SDK libc++ and arm64)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "" FORCE)
# Build universal binary (Apple Silicon + Intel)
set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64" CACHE STRING "" FORCE)

project(VSTDelayEstimator VERSION 0.1.0)

if(PROJECT_IS_TOP_LEVEL)
  if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 23)
  endif()
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)  # -std=c++23, not -std=gnu++23

  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
      "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>"
      CACHE STRING "" FORCE)
endif()

set(LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/libs)

include(cmake/cpm.cmake)
include(cmake/CompilerWarnings.cmake)

# ── Dependencies ────────────────────────────────────────────────────────────

CPMAddPackage(
  NAME JUCE
  GIT_TAG 9.0.6
  GITHUB_REPOSITORY juce-framework/JUCE
  SOURCE_DIR ${LIB_DIR}/juce
)

CPMAddPackage(
  NAME yaml-cpp
  GITHUB_REPOSITORY jbeder/yaml-cpp
  GIT_TAG 0.8.0
  SOURCE_DIR ${LIB_DIR}/yaml-cpp
  OPTIONS
    "CMAKE_POLICY_VERSION_MINIMUM 3.10"
    "YAML_CPP_BUILD_TESTS OFF"
    "YAML_CPP_BUILD_TOOLS OFF"
    "YAML_CPP_BUILD_CONTRIB OFF"
    "YAML_CPP_INSTALL OFF"
)

CPMAddPackage(
  NAME GOOGLETEST
  GITHUB_REPOSITORY google/googletest
  VERSION 1.14.0
  SOURCE_DIR ${LIB_DIR}/googletest
  OPTIONS
    "INSTALL_GTEST OFF"
    "gtest_force_shared_crt ON"
)

if(TARGET gtest)
  target_compile_options(gtest PRIVATE -Wno-character-conversion)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
  set_directory_properties(PROPERTIES JUCE_VST3_COPY_DIR
    "$ENV{LOCALAPPDATA}/Programs/Common/VST3")
endif()

# ── Plugin target ────────────────────────────────────────────────────────────

juce_add_plugin(VSTDelayEstimator
  COMPANY_NAME             "VSTDelayEstimator"
  IS_SYNTH                 FALSE
  NEEDS_MIDI_INPUT         TRUE
  NEEDS_MIDI_OUTPUT        FALSE
  IS_MIDI_EFFECT           FALSE
  PLUGIN_MANUFACTURER_CODE Domi
  PLUGIN_CODE              VsDl
  FORMATS                  VST3 Standalone
  PRODUCT_NAME             "VST Delay Estimator"
  VERSION                  0.1.0
  COPY_PLUGIN_AFTER_BUILD  FALSE
  ICON_BIG "${CMAKE_CURRENT_LIST_DIR}/assets/icon_1024.png"
  ICON_SMALL "${CMAKE_CURRENT_LIST_DIR}/assets/icon_256.png"
)

# ── JUCE static runtime library ──────────────────────────────────────────────
#
# Compile the JUCE modules once into a single static library so neither
# vstdelayest_engine, vstdelayest_ui, VSTDelayEstimator, nor VSTDelayEstimatorTest
# re-compiles JUCE's .mm/.cpp translation units.

set(_vstdelayest_juce_modules
  juce::juce_audio_processors
  juce::juce_audio_devices
  juce::juce_audio_utils
  juce::juce_audio_formats
  juce::juce_gui_basics
  juce::juce_gui_extra
  juce::juce_data_structures
  juce::juce_dsp
)

add_library(vstdelayest_juce STATIC)
set_target_properties(vstdelayest_juce PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(vstdelayest_juce PRIVATE ${_vstdelayest_juce_modules})

# Forward JUCE include directories and compile definitions (without forwarding
# INTERFACE_SOURCES) to consumers of vstdelayest_juce.
target_include_directories(vstdelayest_juce PUBLIC
  ${LIB_DIR}/juce/modules
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/VST3_SDK
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/LV2_SDK
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/LV2_SDK/lv2
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/LV2_SDK/serd
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/LV2_SDK/sord
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/LV2_SDK/sord/src
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/LV2_SDK/sratom
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/LV2_SDK/lilv
  ${LIB_DIR}/juce/modules/juce_audio_processors_headless/format_types/LV2_SDK/lilv/src
)
target_compile_definitions(vstdelayest_juce PUBLIC
  JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
  $<IF:$<CONFIG:Debug>,DEBUG=1 _DEBUG=1,NDEBUG=1 _NDEBUG=1>
  JUCE_MODULE_AVAILABLE_juce_audio_basics=1
  JUCE_MODULE_AVAILABLE_juce_audio_devices=1
  JUCE_MODULE_AVAILABLE_juce_audio_formats=1
  JUCE_MODULE_AVAILABLE_juce_audio_processors=1
  JUCE_MODULE_AVAILABLE_juce_audio_processors_headless=1
  JUCE_MODULE_AVAILABLE_juce_audio_utils=1
  JUCE_MODULE_AVAILABLE_juce_core=1
  JUCE_MODULE_AVAILABLE_juce_data_structures=1
  JUCE_MODULE_AVAILABLE_juce_dsp=1
  JUCE_MODULE_AVAILABLE_juce_events=1
  JUCE_MODULE_AVAILABLE_juce_graphics=1
  JUCE_MODULE_AVAILABLE_juce_gui_basics=1
  JUCE_MODULE_AVAILABLE_juce_gui_extra=1
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_PLUGINHOST_VST3=1
  JUCE_PLUGINHOST_AU=1
  JUCE_PLUGIN_NAME="$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_PLUGIN_NAME>"
  JUCE_IS_MIDI_EFFECT=$<BOOL:$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_IS_MIDI_EFFECT>>
  JUCE_IS_SYNTH=$<BOOL:$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_IS_SYNTH>>
  JUCE_NEEDS_MIDI_INPUT=$<BOOL:$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_NEEDS_MIDI_INPUT>>
  JUCE_NEEDS_MIDI_OUTPUT=$<BOOL:$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_NEEDS_MIDI_OUTPUT>>
)

# ── Engine static library (headless DSP, hosting, measurement, analysis, IO) ─

add_library(vstdelayest_engine STATIC
  audio_plugin/schemas/Plugin.cpp
  audio_plugin/schemas/Patch.cpp
  audio_plugin/schemas/Articulation.cpp
  audio_plugin/schemas/Manifest.cpp
  audio_plugin/schemas/Project.cpp
  audio_plugin/schemas/BatchPlan.cpp
  audio_plugin/schemas/InstrumentSummary.cpp
  audio_plugin/io/YamlIO.cpp
  audio_plugin/io/AudioIO.cpp
  audio_plugin/io/ExpressionMapIO.cpp
  audio_plugin/project/Project.cpp
  audio_plugin/project/ProjectIO.cpp
  audio_plugin/project/ProjectScaffold.cpp
  audio_plugin/project/ProjectDuplicator.cpp
  audio_plugin/project/PluginLoader.cpp
  audio_plugin/project/PatchIO.cpp
  audio_plugin/project/CaptureSprintSession.cpp
  audio_plugin/app/Recents.cpp
  audio_plugin/app/MidiLearn.cpp
  audio_plugin/app/Workflow.cpp
  audio_plugin/hosting/PluginScanner.cpp
  audio_plugin/hosting/PluginScanWorker.cpp
  audio_plugin/hosting/PreviewAudioPlayer.cpp
  audio_plugin/hosting/HostedPluginManager.cpp
  audio_plugin/hosting/VstPresetLoader.cpp
  audio_plugin/hosting/NksPresetLoader.cpp
  audio_plugin/hosting/OpusPresetLoader.cpp
  audio_plugin/hosting/KontaktNkiLoader.cpp
  audio_plugin/measure/OfflineRenderer.cpp
  audio_plugin/measure/Features.cpp
  audio_plugin/measure/Cell.cpp
  audio_plugin/measure/MidiBuilders.cpp
  audio_plugin/measure/OnsetDetector.cpp
  audio_plugin/measure/LegatoOnsetDetector.cpp
  audio_plugin/measure/SustainOnsetDetector.cpp
  audio_plugin/measure/Strategies.cpp
  audio_plugin/measure/PlanExpansion.cpp
  audio_plugin/measure/MetricsRead.cpp
  audio_plugin/measure/AdaptiveRepetitions.cpp
  audio_plugin/measure/Pipeline.cpp
  audio_plugin/measure/BatchRunner.cpp
  audio_plugin/measure/RangeProber.cpp
  audio_plugin/measure/DynamicsProber.cpp
  audio_plugin/measure/VelocityZoneProber.cpp
  audio_plugin/measure/Cc1ZoneProber.cpp
  audio_plugin/analysis/YinPitchDetector.cpp
  audio_plugin/analysis/ArrivalDetector.cpp
  audio_plugin/analysis/Thresholds.cpp
  audio_plugin/analysis/Aggregate.cpp
  audio_plugin/analysis/Recommend.cpp
  audio_plugin/analysis/Suggestions.cpp
  audio_plugin/analysis/HtmlReport.cpp
  audio_plugin/analysis/MasterReport.cpp
  audio_plugin/analysis/CellAnalysis.cpp
  audio_plugin/analysis/AnalyzeSession.cpp
  audio_plugin/check/PrefixCheck.cpp
  audio_plugin/check/RoundRobinCheck.cpp
  audio_plugin/check/MetronomeCheck.cpp
  audio_plugin/audition/Phrases.cpp
  audio_plugin/audition/PhraseBuilder.cpp
  audio_plugin/audition/AuditionEngine.cpp
)
if(APPLE)
  target_sources(vstdelayest_engine PRIVATE audio_plugin/hosting/KontaktNkiLoader.mm)
  set_source_files_properties(audio_plugin/hosting/KontaktNkiLoader.mm
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
else()
  target_sources(vstdelayest_engine PRIVATE audio_plugin/hosting/KontaktNkiLoader_other.cpp)
endif()
set_target_properties(vstdelayest_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(vstdelayest_engine PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/audio_plugin
)
target_compile_options(vstdelayest_engine PRIVATE ${PROJECT_WARNINGS_CXX})
target_link_libraries(vstdelayest_engine PUBLIC
  vstdelayest_juce
  yaml-cpp::yaml-cpp
)

# ── UI static library (pages, widgets, shell, AppShell) ──────────────────────

add_library(vstdelayest_ui STATIC
  audio_plugin/ui/shell/SidebarComponent.cpp
  audio_plugin/ui/widgets/BatchQueueDialog.cpp
  audio_plugin/ui/widgets/CaptureSprintDialog.cpp
  audio_plugin/ui/widgets/PluginBrowser.cpp
  audio_plugin/ui/widgets/PluginEditorWindow.cpp
  audio_plugin/ui/widgets/RangeNotePicker.cpp
  audio_plugin/ui/widgets/MidiEventListEditor.cpp
  audio_plugin/ui/widgets/OnsetDetectorPicker.cpp
  audio_plugin/ui/widgets/LegatoOnsetDetectorPicker.cpp
  audio_plugin/ui/widgets/SustainOnsetDetectorPicker.cpp
  audio_plugin/ui/widgets/ExpressionMapImportDialog.cpp
  audio_plugin/ui/widgets/FindRangesDialog.cpp
  audio_plugin/ui/widgets/LogView.cpp
  audio_plugin/ui/widgets/CellInspectorWindow.cpp
  audio_plugin/ui/pages/WelcomePage.cpp
  audio_plugin/ui/pages/ConfigurePage.cpp
  audio_plugin/ui/pages/ArticulationFormIo.cpp
  audio_plugin/ui/pages/ArticulationsPage.cpp
  audio_plugin/ui/pages/ChecksPage.cpp
  audio_plugin/ui/pages/MeasurePage.cpp
  audio_plugin/ui/pages/AnalyzePage.cpp
  audio_plugin/ui/pages/AuditionPage.cpp
  audio_plugin/app/AppShell.cpp
)
set_target_properties(vstdelayest_ui PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_options(vstdelayest_ui PRIVATE ${PROJECT_WARNINGS_CXX})
target_link_libraries(vstdelayest_ui PUBLIC
  vstdelayest_engine
)

# ── Assemble the plugin ───────────────────────────────────────────────────────

target_compile_definitions(VSTDelayEstimator PRIVATE
  # Provide our own JUCEApplication (StandaloneApp.cpp) instead of JUCE's
  # built-in StandaloneFilterApp so the standalone executable can grow extra
  # entry-point modes (e.g. a future --scan-plugin helper) without forking
  # juce_audio_plugin_client.
  JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1
)

# PluginProcessor, PluginEditor, and the custom standalone app entry point are
# plugin-only; they are not part of vstdelayest_engine / vstdelayest_ui so
# tests can link directly without pulling in plugin-client dependencies.
target_sources(VSTDelayEstimator PRIVATE
  src/PluginProcessor.cpp
  src/PluginEditor.cpp
  src/StandaloneApp.cpp
)

# Embed the icon PNGs as BinaryData so the running standalone app can set the
# Dock/taskbar/window icon via JUCEApplication::getApplicationIconImage().
juce_add_binary_data(VSTDelayEstimator_BinaryData SOURCES
  assets/icon_256.png
  assets/icon_1024.png)

target_include_directories(VSTDelayEstimator PRIVATE
  src/
)

target_link_libraries(VSTDelayEstimator
  PRIVATE
    vstdelayest_ui
    VSTDelayEstimator_BinaryData
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# ── CLI library & executable ──────────────────────────────────────────────────

add_library(vstdelayest_cli_lib STATIC
  cli/CliRunner.cpp
)
set_target_properties(vstdelayest_cli_lib PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(vstdelayest_cli_lib PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/cli
)
target_compile_options(vstdelayest_cli_lib PRIVATE ${PROJECT_WARNINGS_CXX})
target_link_libraries(vstdelayest_cli_lib PUBLIC
  vstdelayest_engine
)

add_executable(vstdelayest-cli
  cli/main.cpp
)
set_target_properties(vstdelayest-cli PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/cli"
)
target_compile_options(vstdelayest-cli PRIVATE ${PROJECT_WARNINGS_CXX})
target_link_libraries(vstdelayest-cli PRIVATE
  vstdelayest_cli_lib
)
if(APPLE)
  target_link_libraries(vstdelayest-cli PRIVATE
    "-framework CoreAudioKit"
    "-framework AudioUnit"
    "-framework AudioToolbox"
    "-framework CoreAudio"
  )
endif()

# ── VstDelayDemonstrator GUI app ──────────────────────────────────────────────

add_library(vstdelayest_demonstrator_lib STATIC
  demonstrator/DemonstratorModel.cpp
  demonstrator/Mode2Renderer.cpp
  demonstrator/DemonstratorWindow.cpp
)
set_target_properties(vstdelayest_demonstrator_lib PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(vstdelayest_demonstrator_lib PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/demonstrator
)
target_compile_options(vstdelayest_demonstrator_lib PRIVATE ${PROJECT_WARNINGS_CXX})
target_link_libraries(vstdelayest_demonstrator_lib PUBLIC
  vstdelayest_ui
)

juce_add_gui_app(VstDelayDemonstrator
  COMPANY_NAME        "VSTDelayEstimator"
  PRODUCT_NAME        "VstDelayDemonstrator"
  VERSION             0.1.0
  ICON_BIG            "${CMAKE_CURRENT_LIST_DIR}/assets/icon_1024.png"
  ICON_SMALL          "${CMAKE_CURRENT_LIST_DIR}/assets/icon_256.png"
)
target_sources(VstDelayDemonstrator PRIVATE
  demonstrator/main.cpp
)
target_compile_options(VstDelayDemonstrator PRIVATE ${PROJECT_WARNINGS_CXX})
target_link_libraries(VstDelayDemonstrator
  PRIVATE
    vstdelayest_demonstrator_lib
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)
if(APPLE)
  target_link_libraries(VstDelayDemonstrator PRIVATE
    "-framework CoreAudioKit"
    "-framework AudioUnit"
    "-framework AudioToolbox"
    "-framework CoreAudio"
  )
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────

enable_testing()
add_subdirectory(test)

# ── Third-party warning suppression ──────────────────────────────────────────
#
# These JUCE module files are compiled inside vstdelayest_juce / vst3 helper.
# Suppress known vendor warnings at the source-file level.

set(_juce_warn_files
    ${LIB_DIR}/juce/modules/juce_audio_processors/juce_audio_processors.mm
    ${LIB_DIR}/juce/modules/juce_audio_processors_headless/juce_audio_processors_headless.mm
)
set_source_files_properties(${_juce_warn_files}
    TARGET_DIRECTORY vstdelayest_juce
    PROPERTIES COMPILE_OPTIONS
        "-Wno-unnecessary-virtual-specifier;-Wno-deprecated-declarations"
)
set_source_files_properties(
    ${LIB_DIR}/juce/modules/juce_audio_plugin_client/VST3/juce_VST3ManifestHelper.mm
    TARGET_DIRECTORY VSTDelayEstimator_vst3_helper
    PROPERTIES COMPILE_OPTIONS
        "-Wno-deprecated-declarations"
)
