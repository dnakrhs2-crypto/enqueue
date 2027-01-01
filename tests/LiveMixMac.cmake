# Production UI and engine wiring, including the actual recording sink.
juce_add_console_app(LiveMixTests PRODUCT_NAME "LiveMixTests" VERSION ${LIVEMIX_VERSION})
gocue_add_app_version(LiveMixTests)
target_sources(LiveMixTests PRIVATE
    TestMain.cpp MixSessionTests.cpp MixDocumentTests.cpp MixEngineTests.cpp LiveMixMacDeviceTests.cpp
    LiveMixShellPluginTests.cpp LiveMixBundledPluginsTests.cpp
    PluginSearchTests.cpp PluginPresetTests.cpp PluginSetTests.cpp AuditL1Tests.cpp
    LiveMixPluginTransitionTests.cpp LiveMixPluginGroupWindowsTests.cpp
    LiveMixTransportTests.cpp LiveMixSilentPluginEditsTests.cpp
    LiveMixCollabProtocolTests.cpp LiveMixCollabRoomV2Tests.cpp LiveMixCollabRosterTests.cpp
    LiveMixCollabSenderTests.cpp LiveMixCollabTransportTests.cpp LiveMixCollabV2Tests.cpp
    LiveMixCollabPlayoutTests.cpp LiveMixCollabPlcTests.cpp LiveMixCollabPlcRecoveryTests.cpp
    reference/CollabPlayout0176.cpp reference/CollabPlayoutW1a.cpp
    LiveMixCollabEngineTests.cpp LiveMixCollabSourcesTests.cpp LiveMixCollabSessionTests.cpp
    LiveMixCollabRawProtocolTests.cpp LiveMixCollabRawSubscriptionTests.cpp
    LiveMixCollabRawSenderTests.cpp LiveMixCollabRawPlayoutTests.cpp
    LiveMixCollabStudioTests.cpp LiveMixCollabTakeClockTests.cpp LiveMixCollabPauseTests.cpp
    LiveMixWebGuestSignalingTests.cpp LiveMixWebGuestTransportTests.cpp
    LiveMixStudioTests.cpp LiveMixStudioMarkerTests.cpp LiveMixStudioFileTests.cpp LiveMixStudioPartnerTests.cpp
    LiveMixMonitorOffTests.cpp LiveMixTrackOnOffTests.cpp LiveMixMuteButtonTests.cpp
    LiveMixRecorderTests.cpp LiveMixWavSinkTests.cpp LiveMixMp3SinkTests.cpp
    LiveMixRecordingEngineTests.cpp LiveMixRecordingSettingsTests.cpp
    LiveMixAsrcTests.cpp "${_asrc_probe}" LiveMixObsSenderTests.cpp LiveMixObsMetadataTests.cpp
    LiveMixLocalisationTests.cpp
    ControlProtocolTests.cpp ControlPluginParamsTests.cpp ControlDispatcherTests.cpp
    ControlStateTests.cpp ControlServerTests.cpp)
target_compile_definitions(LiveMixTests PRIVATE JUCE_APPLICATION_NAME_STRING="LiveMixTests"
    GOCUE_HAS_WINSPARKLE=0 LIVEMIX_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}")
target_link_libraries(LiveMixTests PRIVATE LiveMixUI "-framework CoreFoundation")
add_dependencies(LiveMixTests LiveMix)
set_property(SOURCE LiveMixShellPluginTests.cpp LiveMixBundledPluginsTests.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS LM_SCAN_HEADLESS=1 "LM_SCAN_WORKER_EXE=\"$<TARGET_FILE:LiveMix>\"")

# The normal fixtures follow the host. The two thin bundles exercise CPU mismatch
# even when both the runner and its worker are universal binaries.
function(livemix_test_vst3 name kind architectures)
    set(target "LiveMixVst3${name}")
    set(filename "LiveMix Test ${name}")
    add_library(${target} MODULE EXCLUDE_FROM_ALL LiveMixVst3Fixture.cpp)
    target_include_directories(${target} PRIVATE
        "${JUCE_SOURCE_DIR}/modules/juce_audio_processors_headless/format_types/VST3_SDK")
    target_compile_definitions(${target} PRIVATE LM_FIXTURE_KIND=${kind})
    set(plist "${CMAKE_CURRENT_BINARY_DIR}/${target}.plist")
    file(CONFIGURE OUTPUT "${plist}" CONTENT [=[
<plist version="1.0"><dict>
    <key>CFBundleExecutable</key><string>@filename@</string>
    <key>CFBundlePackageType</key><string>BNDL</string>
    <key>CFBundleIdentifier</key><string>local.livemix.test.@name@</string>
</dict></plist>
]=] @ONLY)
    set_target_properties(${target} PROPERTIES
        BUNDLE TRUE BUNDLE_EXTENSION vst3 PREFIX "" OUTPUT_NAME "${filename}"
        MACOSX_BUNDLE_INFO_PLIST "${plist}" LINK_DEPENDS "${plist}"
        OSX_ARCHITECTURES "${architectures}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/vst3-fixtures/$<CONFIG>")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_DIR:${target}>"
        COMMAND /usr/bin/codesign --verify --strict --all-architectures "$<TARGET_BUNDLE_DIR:${target}>"
        VERBATIM)
    add_dependencies(LiveMixTests ${target})
    string(TOUPPER "${name}" upper)
    set(consumers LiveMixShellPluginTests.cpp)
    if(name STREQUAL "Shell" OR name STREQUAL "Empty")
        list(APPEND consumers LiveMixBundledPluginsTests.cpp)
    elseif(name STREQUAL "Params")
        set(consumers ControlPluginParamsTests.cpp ControlServerTests.cpp)
    elseif(name STREQUAL "Resume")
        set(consumers MixEngineTests.cpp)
    endif()
    set_property(SOURCE ${consumers} APPEND PROPERTY
        COMPILE_DEFINITIONS "LM_VST3_${upper}=\"$<TARGET_BUNDLE_DIR:${target}>\"")
endfunction()
livemix_test_vst3(Shell   0 "${CMAKE_OSX_ARCHITECTURES}")
livemix_test_vst3(Crasher 1 "${CMAKE_OSX_ARCHITECTURES}")
livemix_test_vst3(Hang    2 "${CMAKE_OSX_ARCHITECTURES}")
livemix_test_vst3(Empty   3 "${CMAKE_OSX_ARCHITECTURES}")
livemix_test_vst3(Params  4 "${CMAKE_OSX_ARCHITECTURES}")
livemix_test_vst3(Resume  5 "${CMAKE_OSX_ARCHITECTURES}")
livemix_test_vst3(Large   6 "${CMAKE_OSX_ARCHITECTURES}")
livemix_test_vst3(Intel   4 x86_64)
livemix_test_vst3(Arm     4 arm64)
set_target_properties(LiveMixTests PROPERTIES EXCLUDE_FROM_ALL TRUE)
add_test(NAME LiveMixTests COMMAND LiveMixTests)
# Interactive and real-bundle checks are opt-ins on the filtered executable.
# Keep CTest local even if the caller has a manual QA environment.
set_property(TEST LiveMixTests PROPERTY ENVIRONMENT
    LIVEMIX_COLLAB_LOOPBACK=1 LIVEMIX_COLLAB_NO_UPNP=1 LIVEMIX_COLLAB_SERVER=http://127.0.0.1:1
    LIVEMIX_TEST_GUI= LIVEMIX_TEST_LAN= LIVEMIX_TEST_MIC_PERMISSION= LIVEMIX_RECALL_VST3_DIR=)

# No window, audio stream, microphone request, or network access.
juce_add_console_app(LiveMixAudioTests PRODUCT_NAME "LiveMixAudioTests" VERSION ${LIVEMIX_VERSION})
target_sources(LiveMixAudioTests PRIVATE TestMain.cpp LiveMixMonitorTests.cpp LiveMixCoreAudioTests.cpp
    ../livemix/src/AudioBackends.cpp ../livemix/src/Localisation.cpp
    ../livemix/src/MonitorOutput.cpp ../livemix/shared/lm_asrc.c)
target_include_directories(LiveMixAudioTests PRIVATE ../livemix/src ../livemix/shared ../src)
target_compile_definitions(LiveMixAudioTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(LiveMixAudioTests PRIVATE LiveMixCoreAudio LiveMixTranslations juce::juce_audio_devices
    juce::juce_recommended_config_flags)
set_target_properties(LiveMixAudioTests PROPERTIES EXCLUDE_FROM_ALL TRUE)
add_test(NAME LiveMixAudioTests COMMAND LiveMixAudioTests)

juce_add_console_app(LiveMixSessionTests PRODUCT_NAME "LiveMixSessionTests" VERSION ${LIVEMIX_VERSION})
target_sources(LiveMixSessionTests PRIVATE TestMain.cpp MixSessionTests.cpp WebDavBackupTests.cpp
    ../livemix/src/MixModel.cpp ../livemix/src/Localisation.cpp ../livemix/src/LiveMixSettings.cpp
    ../livemix/src/CollabProtocol.cpp ../livemix/src/WebDavBackup.cpp)
target_include_directories(LiveMixSessionTests PRIVATE ../livemix/src ../livemix/shared)
target_compile_definitions(LiveMixSessionTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(LiveMixSessionTests PRIVATE LiveMixSharedModel LiveMixTranslations LiveMixMacBackup
    juce::juce_cryptography juce::juce_recommended_config_flags)
set_target_properties(LiveMixSessionTests PROPERTIES EXCLUDE_FROM_ALL TRUE)
add_test(NAME LiveMixSessionTests COMMAND LiveMixSessionTests)

add_executable(LiveMixCollabPlcBurstTest EXCLUDE_FROM_ALL LiveMixCollabPlcBurstTests.cpp ../livemix/src/CollabPlc.cpp)
target_compile_definitions(LiveMixCollabPlcBurstTest PRIVATE LM_PLC_BURST_STANDALONE=1)
target_include_directories(LiveMixCollabPlcBurstTest PRIVATE ../livemix/src)
add_test(NAME LiveMixCollabPlcBurstTest COMMAND LiveMixCollabPlcBurstTest)

# Keep the global allocation hooks out of the four CTest executables.
add_executable(LiveMixCollabPlcRealtimeTest EXCLUDE_FROM_ALL LiveMixCollabPlcRealtime.cpp ../livemix/src/CollabPlc.cpp)
target_include_directories(LiveMixCollabPlcRealtimeTest PRIVATE ../livemix/src)
