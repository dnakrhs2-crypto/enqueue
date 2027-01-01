# Only the shared sources used by LiveMix. The Enqueue devices, media reader,
# remote server and platform SDK discovery stay in the Windows build.
option(LIVEMIX_HOST_AU "Host Audio Units in addition to VST3" OFF)
set(GOCUE_HAS_WINSPARKLE 0)
include("${CMAKE_CURRENT_LIST_DIR}/LiveMixSparkle.cmake")
add_library(LiveMixCoreAudio INTERFACE)
target_sources(LiveMixCoreAudio INTERFACE livemix/src/AudioBackendsMac.mm)
target_link_libraries(LiveMixCoreAudio INTERFACE "-framework AVFoundation" "-framework CoreAudio")
set(_livemix_mac_app_options
    BUNDLE_ID com.gomtwigim.LiveMix
    ${_livemix_mac_build_option}
    PLIST_TO_MERGE "<plist><dict><key>LSMinimumSystemVersion</key><string>${CMAKE_OSX_DEPLOYMENT_TARGET}</string>${_livemix_sparkle_plist}</dict></plist>"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "LiveMix uses microphone input for mixing, recording and live broadcasts."
    LOCAL_NETWORK_PERMISSION_ENABLED TRUE
    LOCAL_NETWORK_PERMISSION_TEXT "LiveMix connects to other devices for collaboration and remote control.")

add_library(LiveMixSharedModel INTERFACE)
target_sources(LiveMixSharedModel INTERFACE
    src/app/ShortcutKeyInput.cpp
    src/model/AudioPatch.cpp
    src/model/Cue.cpp
    src/model/CueList.cpp
    src/model/CueNumbering.cpp
    src/model/FadeCurve.cpp
    src/model/LevelMatrix.cpp
    src/model/MidiTrigger.cpp
    src/model/ProjectSerializer.cpp
    src/model/SafeFileWrite.cpp)
target_include_directories(LiveMixSharedModel INTERFACE src)
target_link_libraries(LiveMixSharedModel INTERFACE juce::juce_gui_basics juce::juce_data_structures)

add_library(LiveMixMacBackup INTERFACE)
target_sources(LiveMixMacBackup INTERFACE livemix/src/BackupServerMac.cpp livemix/src/BackupPasswordMac.mm)
target_link_libraries(LiveMixMacBackup INTERFACE "-framework Security" "-framework Foundation")

add_library(GoCueCore INTERFACE)
target_sources(GoCueCore INTERFACE
    src/audio/HighQualityResampler.cpp
    src/audio/LoudnessMeter.cpp
    src/audio/PluginChain.cpp
    src/audio/PluginHost.cpp
    src/audio/PluginRuntimeCheck.cpp
    src/audio/PluginScan.cpp
    src/ui/PluginRuntimeHint.cpp)
target_include_directories(GoCueCore INTERFACE
    third_party/r8brain
    "${JUCE_SOURCE_DIR}/modules/juce_audio_processors_headless/format_types/VST3_SDK")
target_compile_definitions(GoCueCore INTERFACE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_USE_MP3AUDIOFORMAT=1 JUCE_USE_FLAC=1 JUCE_USE_OGGVORBIS=1
    JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_VST=0
    JUCE_PLUGINHOST_AU=$<BOOL:${LIVEMIX_HOST_AU}>
    JUCE_PLUGINHOST_LADSPA=0 JUCE_PLUGINHOST_LV2=0
    JUCE_MODAL_LOOPS_PERMITTED=0 JUCE_STRICT_REFCOUNTEDPOINTER=1 JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(GoCueCore INTERFACE
    LiveMixSharedModel LiveMixCoreAudio
    juce::juce_audio_basics juce::juce_audio_devices juce::juce_audio_formats
    juce::juce_audio_processors juce::juce_audio_utils juce::juce_core
    juce::juce_cryptography juce::juce_data_structures juce::juce_events
    juce::juce_graphics juce::juce_gui_basics juce::juce_gui_extra
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

set(LIVEMIX_LAME_ROOT "" CACHE PATH "LAME prefix with include/lame/lame.h and lib/libmp3lame.0.dylib")
set(_livemix_lame_dylib "${LIVEMIX_LAME_ROOT}/lib/libmp3lame.0.dylib")
if(NOT IS_ABSOLUTE "${LIVEMIX_LAME_ROOT}" OR NOT EXISTS "${LIVEMIX_LAME_ROOT}/include/lame/lame.h"
   OR NOT EXISTS "${_livemix_lame_dylib}")
    message(FATAL_ERROR "Set LIVEMIX_LAME_ROOT to the absolute path of the LiveMix LAME SDK.")
endif()
add_library(LiveMixLame SHARED IMPORTED)
set_target_properties(LiveMixLame PROPERTIES
    IMPORTED_LOCATION "${_livemix_lame_dylib}"
    INTERFACE_INCLUDE_DIRECTORIES "${LIVEMIX_LAME_ROOT}/include")

include("${CMAKE_CURRENT_LIST_DIR}/LiveMixDesktopMac.cmake")

function(livemix_sign_mac_app target)
    livemix_link_sparkle(${target})
    livemix_configure_desktop(${target})
    # Console tests keep CMake's build rpath to the SDK. The app must travel
    # independently and be signed after its nested library is in place.
    set_target_properties(${target} PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "@executable_path/../Frameworks")
    set(frameworks "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Frameworks")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${frameworks}"
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:LiveMixLame>" "${frameworks}/"
        COMMAND /usr/bin/codesign --force --sign - "${frameworks}/$<TARGET_FILE_NAME:LiveMixLame>"
        COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_DIR:${target}>"
        VERBATIM)
endfunction()
