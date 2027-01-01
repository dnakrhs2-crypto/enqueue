# Standalone SDK build. Do not run the template's dependency download, copy
# libobs into the bundle or install anything into the developer's OBS profile.
set(LIVEMIX_OBS_SDK "" CACHE PATH "OBS 31.1.1 SDK with libobs/, config/obsconfig.h and lib/libobs.tbd")
set(LIVEMIX_OBS_TEST_FRAMEWORKS "" CACHE PATH "Local OBS.app/Contents/Frameworks for the test host only")
foreach(file libobs/obs-module.h config/obsconfig.h lib/libobs.tbd)
  if(NOT EXISTS "${LIVEMIX_OBS_SDK}/${file}")
    message(FATAL_ERROR "Set LIVEMIX_OBS_SDK to the prepared macOS SDK (missing ${file})")
  endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/buildspec.json")
add_library(OBS::libobs INTERFACE IMPORTED)
set_target_properties(OBS::libobs PROPERTIES
  INTERFACE_INCLUDE_DIRECTORIES "${LIVEMIX_OBS_SDK}/libobs;${LIVEMIX_OBS_SDK}/config"
  INTERFACE_LINK_LIBRARIES "${LIVEMIX_OBS_SDK}/lib/libobs.tbd")

function(livemix_macos_plugin target)
  string(JSON display_name GET "${buildspec}" displayName)
  configure_file(src/plugin-support.c.in plugin-support.c @ONLY)
  set(locales data/locale/en-US.ini data/locale/ko-KR.ini)
  set_source_files_properties(${locales} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/locale)
  target_sources(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/plugin-support.c" ${locales})
  set_target_properties(${target} PROPERTIES
    BUNDLE TRUE BUNDLE_EXTENSION plugin PREFIX "" SUFFIX ""
    SKIP_BUILD_RPATH TRUE INSTALL_RPATH "" C_VISIBILITY_PRESET hidden
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/macos/resources/LiveMix.plist.in"
    MACOSX_BUNDLE_BUNDLE_NAME "${display_name}"
    MACOSX_BUNDLE_GUI_IDENTIFIER "${MACOS_BUNDLEID}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_COPYRIGHT "${PLUGIN_AUTHOR}"
    XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED NO)
  # A change confined to a resource must also rerun the signing step.
  foreach(resource IN ITEMS ${locales} cmake/macos/resources/LiveMix.plist.in)
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${resource}")
  endforeach()
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND /usr/bin/codesign --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:${target}>"
    COMMAND /usr/bin/codesign --verify --strict --all-architectures "$<TARGET_BUNDLE_DIR:${target}>"
    VERBATIM)
endfunction()
