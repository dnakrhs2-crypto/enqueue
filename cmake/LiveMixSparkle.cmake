set(LIVEMIX_MAC_BUILD_VERSION "" CACHE STRING "CFBundleVersion (defaults to LiveMix's display version)")
set(LIVEMIX_SPARKLE_ROOT "" CACHE PATH "Unpacked Sparkle 2.11.2 SDK containing Sparkle.framework and LICENSE")
set(LIVEMIX_APPCAST_URL "" CACHE STRING "LiveMix Sparkle appcast URL (empty disables update checks)")
set(GOCUE_EDDSA_PUBLIC_KEY "" CACHE STRING "Base64 EdDSA public key that verifies signed updates")

# JUCE defaults BUILD_VERSION to VERSION. Leave the cache empty so a new
# marketing version also reaches existing build trees without an override.
if(NOT LIVEMIX_MAC_BUILD_VERSION STREQUAL "")
    if(NOT LIVEMIX_MAC_BUILD_VERSION MATCHES "^[0-9]+[.][0-9]+[.][0-9]+([.][0-9]+)?$")
        message(FATAL_ERROR "LIVEMIX_MAC_BUILD_VERSION must have three or four numeric components")
    endif()
    set(_livemix_mac_build_option BUILD_VERSION "${LIVEMIX_MAC_BUILD_VERSION}")
endif()

if(LIVEMIX_APPCAST_URL AND GOCUE_EDDSA_PUBLIC_KEY)
    set(_sparkle "${LIVEMIX_SPARKLE_ROOT}/Sparkle.framework")
    if(NOT IS_ABSOLUTE "${LIVEMIX_SPARKLE_ROOT}" OR NOT EXISTS "${_sparkle}/Headers/SPUUpdater.h"
       OR NOT EXISTS "${_sparkle}/Sparkle" OR NOT EXISTS "${LIVEMIX_SPARKLE_ROOT}/LICENSE")
        message(FATAL_ERROR "Set LIVEMIX_SPARKLE_ROOT to the extracted Sparkle 2.11.2 SDK")
    endif()
    string(LENGTH "${GOCUE_EDDSA_PUBLIC_KEY}" _key_length)
    if(NOT _key_length EQUAL 44 OR NOT GOCUE_EDDSA_PUBLIC_KEY MATCHES "^[A-Za-z0-9+/]+=$")
        message(FATAL_ERROR "GOCUE_EDDSA_PUBLIC_KEY must be a Base64 encoded 32-byte public key")
    endif()
    string(REPLACE "&" "&amp;" _feed "${LIVEMIX_APPCAST_URL}")
    # LiveMix owns the launch/daily timer. An unattended download can start
    # installing at quit without going through the document questions.
    string(CONCAT _livemix_sparkle_plist
        "<key>SUFeedURL</key><string>${_feed}</string>"
        "<key>SUPublicEDKey</key><string>${GOCUE_EDDSA_PUBLIC_KEY}</string>"
        "<key>SUEnableAutomaticChecks</key><false/>"
        "<key>SUAllowsAutomaticUpdates</key><false/>")
endif()

function(livemix_link_sparkle target)
    # Changing only CFBundleVersion regenerates the plist at configure time.
    # Relink so the post-build signature also covers the new plist.
    get_target_property(plist ${target} MACOSX_BUNDLE_INFO_PLIST)
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${plist}")
    set(contents "$<TARGET_BUNDLE_CONTENT_DIR:${target}>")
    if(NOT _livemix_sparkle_plist)
        # An existing build directory may have had updates enabled before.
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "${contents}/Frameworks/Sparkle.framework"
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${contents}/Resources/Sparkle-LICENSE.txt"
            VERBATIM)
        return()
    endif()
    target_sources(${target} PRIVATE src/app/UpdaterMac.mm)
    set_source_files_properties(src/app/UpdaterMac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_compile_definitions(${target} PRIVATE GOCUE_HAS_SPARKLE=1)
    target_link_libraries(${target} PRIVATE "${_sparkle}" "-framework DiskArbitration")
    # ditto preserves Versions/Current, the nested helpers and their signatures.
    # This runs before the outer bundle is signed in livemix_sign_mac_app.
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND /usr/bin/ditto "${_sparkle}" "${contents}/Frameworks/Sparkle.framework"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${LIVEMIX_SPARKLE_ROOT}/LICENSE"
                "${contents}/Resources/Sparkle-LICENSE.txt"
        VERBATIM)
endfunction()
