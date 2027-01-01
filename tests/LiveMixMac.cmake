# Production UI and engine wiring, including the actual recording sink.
juce_add_console_app(LiveMixTests PRODUCT_NAME "LiveMixTests" VERSION ${LIVEMIX_VERSION})
gocue_add_app_version(LiveMixTests)
target_sources(LiveMixTests PRIVATE TestMain.cpp MixSessionTests.cpp LiveMixCollabPlcRecoveryTests.cpp
    LiveMixMacDeviceTests.cpp)
target_compile_definitions(LiveMixTests PRIVATE JUCE_APPLICATION_NAME_STRING="LiveMixTests"
    GOCUE_HAS_WINSPARKLE=0 LIVEMIX_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}")
target_link_libraries(LiveMixTests PRIVATE LiveMixUI)
set_target_properties(LiveMixTests PROPERTIES EXCLUDE_FROM_ALL TRUE)
add_test(NAME LiveMixTests COMMAND LiveMixTests)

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
