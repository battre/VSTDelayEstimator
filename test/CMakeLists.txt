enable_testing()

add_executable(VSTDelayEstimatorTest
  main.cpp
  smoke/SmokeTest.cpp
  schemas/SchemaRoundTripTest.cpp
  io/YamlIOTest.cpp
  io/ExpressionMapIOTest.cpp
  project/ProjectTest.cpp
  project/ProjectDuplicatorTest.cpp
  project/PatchIOTest.cpp
  app/RecentsTest.cpp
  app/WorkflowTest.cpp
  app/AppShellTest.cpp
  app/MidiLearnTest.cpp
  hosting/PluginScannerTest.cpp
  hosting/HostedPluginManagerTest.cpp
  measure/OfflineRendererTest.cpp
  measure/FeaturesTest.cpp
  measure/StrategiesTest.cpp
  measure/AdaptiveRepetitionsTest.cpp
  measure/PipelineTest.cpp
  measure/BatchRunnerTest.cpp
  measure/OnsetDetectorTest.cpp
  measure/SustainOnsetDetectorTest.cpp
  measure/LegatoOnsetDetectorTest.cpp
  measure/VelocityZoneProberTest.cpp
  measure/Cc1ZoneProberTest.cpp
  measure/RangeProberTest.cpp
  analysis/PitchTest.cpp
  analysis/RecommendTest.cpp
  analysis/AggregateStratificationTest.cpp
  analysis/SuggestionsTest.cpp
  analysis/HtmlReportTest.cpp
  analysis/CellAnalysisAndSessionTest.cpp
  check/SanityChecksTest.cpp
  ui/FormIoTest.cpp
  ui/MeasurePageTest.cpp
  ui/ChecksAndAuditionPageTest.cpp
  ui/WelcomeAndSidebarTest.cpp
  audition/AuditionEngineTest.cpp
  audition/PhraseBuilderTest.cpp
  BatchPlanTest.cpp
  VstPresetLoaderTest.cpp
  KontaktNkiLoaderTest.cpp
  OpusPresetLoaderTest.cpp
  CaptureSprintTest.cpp
  MasterReportTest.cpp
  demonstrator/DemonstratorModelTest.cpp
)

target_link_libraries(VSTDelayEstimatorTest PRIVATE
  vstdelayest_ui
  vstdelayest_cli_lib
  vstdelayest_demonstrator_lib
  GTest::gtest
)
target_compile_options(VSTDelayEstimatorTest PRIVATE ${PROJECT_WARNINGS_CXX})

# On macOS, AU plugin hosting (enabled in audio_plugin via JUCE_PLUGINHOST_AU=1)
# pulls in CoreAudioKit / AudioUnit / AudioToolbox / CoreAudio at link time.
if(APPLE)
  target_link_libraries(VSTDelayEstimatorTest PRIVATE
    "-framework CoreAudioKit"
    "-framework AudioUnit"
    "-framework AudioToolbox"
    "-framework CoreAudio"
  )
endif()

target_compile_definitions(VSTDelayEstimatorTest PRIVATE
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
)

target_include_directories(VSTDelayEstimatorTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../audio_plugin
  ${CMAKE_SOURCE_DIR}     # makes <audio_plugin/audio_plugin.h> resolvable
)

include(GoogleTest)

if(CMAKE_GENERATOR STREQUAL "Xcode")
  gtest_discover_tests(VSTDelayEstimatorTest
    DISCOVERY_TIMEOUT 60
    DISCOVERY_MODE PRE_TEST
  )
else()
  gtest_discover_tests(VSTDelayEstimatorTest)
endif()
