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

# ── Engine module ─────────────────────────────────────────────────────────────
#
# audio_plugin/ is a JUCE module containing all engine + UI code: project model,
# schemas, hosting, measurement, analysis, audition, and the AppShell.
# PluginProcessor and PluginEditor live in src/ and are compiled only into the
# plugin target so test executables can link against the engine without
# pulling in plugin-client dependencies.

juce_add_module(audio_plugin ALIAS_NAMESPACE vstdelayest)

# Forward yaml-cpp and compiler warnings to all consumers of the module.
target_link_libraries(audio_plugin INTERFACE yaml-cpp::yaml-cpp)
target_compile_options(audio_plugin INTERFACE ${PROJECT_WARNINGS_CXX})

# Re-export plugin compile-time flags to the module so the engine sees the
# same JUCE definitions as the plugin binary itself, and enable plugin hosting.
target_compile_definitions(
  audio_plugin
  INTERFACE
    JUCE_PLUGIN_NAME="$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_PLUGIN_NAME>"
    JUCE_IS_MIDI_EFFECT=$<BOOL:$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_IS_MIDI_EFFECT>>
    JUCE_IS_SYNTH=$<BOOL:$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_IS_SYNTH>>
    JUCE_NEEDS_MIDI_INPUT=$<BOOL:$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_NEEDS_MIDI_INPUT>>
    JUCE_NEEDS_MIDI_OUTPUT=$<BOOL:$<TARGET_PROPERTY:VSTDelayEstimator,JUCE_NEEDS_MIDI_OUTPUT>>
    # Enable VST3 and AU plugin hosting in the engine module.
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
)

# ── Assemble the plugin ───────────────────────────────────────────────────────

target_compile_definitions(VSTDelayEstimator PRIVATE
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  # Provide our own JUCEApplication (StandaloneApp.cpp) instead of JUCE's
  # built-in StandaloneFilterApp so the standalone executable can grow extra
  # entry-point modes (e.g. a future --scan-plugin helper) without forking
  # juce_audio_plugin_client.
  JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1
)

# PluginProcessor, PluginEditor, and the custom standalone app entry point are
# plugin-only; they are not part of the engine module so that tests can link
# the engine without pulling in GUI or plugin-client dependencies.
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
  audio_plugin/
  ${CMAKE_SOURCE_DIR}   # makes <audio_plugin/audio_plugin.h> resolvable
)

target_link_libraries(VSTDelayEstimator
  PRIVATE
    vstdelayest::audio_plugin
    VSTDelayEstimator_BinaryData
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_audio_devices
    juce::juce_audio_utils
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# ── Tests ─────────────────────────────────────────────────────────────────────

enable_testing()
add_subdirectory(test)

# ── Third-party warning suppression ──────────────────────────────────────────
#
# These JUCE module files are compiled as sources of our own targets and
# inherit our -Wconversion / -Wdeprecated flags.  Since we cannot modify the
# vendor code, suppress the specific warnings at the source-file level.

set(_juce_warn_files
    ${LIB_DIR}/juce/modules/juce_audio_processors/juce_audio_processors.mm
    ${LIB_DIR}/juce/modules/juce_audio_processors_headless/juce_audio_processors_headless.mm
)
set_source_files_properties(${_juce_warn_files}
    TARGET_DIRECTORY VSTDelayEstimator VSTDelayEstimatorTest
    PROPERTIES COMPILE_OPTIONS
        "-Wno-unnecessary-virtual-specifier;-Wno-deprecated-declarations"
)
set_source_files_properties(
    ${LIB_DIR}/juce/modules/juce_audio_plugin_client/VST3/juce_VST3ManifestHelper.mm
    TARGET_DIRECTORY VSTDelayEstimator_vst3_helper
    PROPERTIES COMPILE_OPTIONS
        "-Wno-deprecated-declarations"
)
