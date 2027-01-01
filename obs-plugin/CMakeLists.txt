cmake_minimum_required(VERSION 3.28...3.30)

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version")
  set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "OBS host architectures")
  set(PLUGIN_BUILD_NUMBER 1) # No source-tree counter for the standalone build.
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" OFF)
option(ENABLE_QT "Use Qt functionality" OFF)
option(LIVEMIX_OBS_TESTS "Build the OBS-independent LiveMix receiver tests" ON)

if(APPLE)
  include(cmake/macos/livemix.cmake)
else()
  include(compilerconfig)
  include(defaults)
  include(helpers)
endif()

add_library(${CMAKE_PROJECT_NAME} MODULE)

if(APPLE)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)
else()
  find_package(libobs REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs advapi32)
endif()

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.c
    src/livemix-obs.h
    src/livemix-source.c
    src/livemix-filter.c
    src/receiver.h
    src/receiver.c
    src/ring-names.h
    src/ring-names.c
    ../livemix/shared/lm_asrc.c
)
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE src ../livemix/shared)

if(APPLE)
  livemix_macos_plugin(${CMAKE_PROJECT_NAME})
else()
  set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
endif()

if(LIVEMIX_OBS_TESTS)
  enable_testing()
  add_executable(livemix-obs-core-tests src/receiver.c src/ring-names.c ../livemix/shared/lm_asrc.c tests/core_tests.c)
  target_include_directories(livemix-obs-core-tests PRIVATE src ../livemix/shared)
  if(WIN32)
    target_link_libraries(livemix-obs-core-tests PRIVATE advapi32)
  endif()
  add_test(NAME livemix-obs-core-tests COMMAND livemix-obs-core-tests)

  # Load the real plugin in libobs, without launching the OBS application.
  add_executable(livemix-obs-peer-source-tests ../tests/livemix017/r7/ObsPeerSources.c)
  target_include_directories(livemix-obs-peer-source-tests PRIVATE src tests ../livemix/shared)
  target_link_libraries(livemix-obs-peer-source-tests PRIVATE OBS::libobs)
  target_compile_options(livemix-obs-peer-source-tests PRIVATE $<$<C_COMPILER_ID:MSVC>:/utf-8>)
  add_dependencies(livemix-obs-peer-source-tests ${CMAKE_PROJECT_NAME})
  if(APPLE AND LIVEMIX_OBS_TEST_FRAMEWORKS)
    set_property(TARGET livemix-obs-peer-source-tests PROPERTY BUILD_RPATH "${LIVEMIX_OBS_TEST_FRAMEWORKS}")
    add_test(NAME livemix-obs-peer-source-tests COMMAND livemix-obs-peer-source-tests
             "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>" "$<TARGET_BUNDLE_CONTENT_DIR:${CMAKE_PROJECT_NAME}>/Resources")
  endif()
endif()
