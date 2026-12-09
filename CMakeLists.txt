###############################################################################
#  Copyright (c) 2026 Joel de Guzman. All rights reserved.
#
#  Distributed under the MIT License (https://opensource.org/licenses/MIT)
###############################################################################
cmake_minimum_required(VERSION 3.21)
project(clap_bridge LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(CLAP_BRIDGE_BUILD_TESTS "build the clap-bridge tests"
   ${PROJECT_IS_TOP_LEVEL})

include(FetchContent)
if(NOT TARGET clap)
   FetchContent_Declare(
      clap
      GIT_REPOSITORY https://github.com/free-audio/clap.git
      GIT_TAG 1.2.2
   )
   FetchContent_MakeAvailable(clap)
endif()

###############################################################################
# Audio Units as CLAP plugins
if(APPLE)
   enable_language(OBJCXX)
   add_library(clap_bridge_au STATIC
      au/src/au.cpp au/src/au_plugin.cpp au/src/au_gui.mm)
   target_include_directories(clap_bridge_au PUBLIC
      ${CMAKE_CURRENT_SOURCE_DIR}/au/include)
   target_compile_options(clap_bridge_au PRIVATE
      $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
   target_link_libraries(clap_bridge_au PUBLIC clap
      "-framework AudioToolbox" "-framework CoreFoundation"
      "-framework AppKit" "-framework CoreAudioKit")

   # The bridge as a .clap, for any CLAP host.
   add_library(clap_bridge_clap MODULE entry/entry.cpp)
   target_link_libraries(clap_bridge_clap PRIVATE clap_bridge_au)
   set_target_properties(clap_bridge_clap PROPERTIES
      BUNDLE TRUE
      BUNDLE_EXTENSION clap
      OUTPUT_NAME "CLAP Bridge"
      MACOSX_BUNDLE_GUI_IDENTIFIER com.cycfi.clap-bridge
      MACOSX_BUNDLE_BUNDLE_NAME "CLAP Bridge"
      CXX_VISIBILITY_PRESET hidden
   )
endif()

###############################################################################
# Tests
if(CLAP_BRIDGE_BUILD_TESTS AND APPLE)
   enable_testing()

   # Where the CLAP builds of the plugins the tests compare with are.
   set(CLAP_BRIDGE_TEST_CLAP_DIR "$ENV{HOME}/Library/Audio/Plug-Ins/CLAP"
      CACHE PATH "the CLAP builds of QPlug Gain and Dexter")

   add_executable(test_au test/au.cpp)
   target_link_libraries(test_au PRIVATE clap_bridge_au)
   target_include_directories(test_au PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/infra/include)
   target_compile_definitions(test_au PRIVATE
      CLAP_DIR="${CLAP_BRIDGE_TEST_CLAP_DIR}"
      BRIDGE_CLAP="$<TARGET_BUNDLE_DIR:clap_bridge_clap>")
   add_dependencies(test_au clap_bridge_clap)
   add_test(NAME test_au COMMAND test_au)

   # The editors, apart: only the AU builds are loaded.
   add_executable(test_au_gui test/au_gui.mm)
   target_link_libraries(test_au_gui PRIVATE clap_bridge_au)
   target_include_directories(test_au_gui PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/infra/include)
   target_compile_options(test_au_gui PRIVATE -fobjc-arc)
   add_test(NAME test_au_gui COMMAND test_au_gui)
endif()
