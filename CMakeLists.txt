# Copyright 2022 The DDSP-VST Authors.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

cmake_minimum_required(VERSION 3.22)

# Allow legacy fetched third-party dependencies (e.g. FP16/psimd) to configure cleanly under CMake 4.x.
if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
    set(CMAKE_POLICY_VERSION_MINIMUM "3.5" CACHE STRING "Minimum CMake policy version for third-party dependencies")
endif()
set(ENV{CMAKE_POLICY_VERSION_MINIMUM} "${CMAKE_POLICY_VERSION_MINIMUM}")

include(cmake/Config.cmake)
include(cmake/FileList.cmake)
include(cmake/Util.cmake)

project(${DDSP_PROJECT_NAME}
    VERSION ${DDSP_PROJECT_VERSION}
    DESCRIPTION ${DDSP_PROJECT_DESC}
)

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# -------------------------------- JUCE ------------------------------- #

option(JUCE_BUILD_EXTRAS "Build JUCE Extras" OFF)
option(JUCE_BUILD_EXAMPLES "Build JUCE Examples" OFF)
option(JUCE_ENABLE_MODULE_SOURCE_GROUPS "Show all module sources in IDE projects" ON)
option(JUCE_DISABLE_ASSERTIONS "Disable JUCE assertions / DBG even in debug mode" OFF)

if(JUCE_DISABLE_ASSERTIONS)
    list(APPEND DDSP_JUCE_COMPILE_DEFS JUCE_DISABLE_ASSERTIONS=1)
endif()

add_subdirectory(externals/JUCE "${CMAKE_CURRENT_BINARY_DIR}/juce-bin" EXCLUDE_FROM_ALL)

# ------------------------------ CLAP --------------------------------- #

include(FetchContent)
option(DDSP_BUILD_CLAP "Build CLAP plugin format" ON)
if(DDSP_BUILD_CLAP)
    set(CMAKE_CXX_STANDARD 20)
    set(CLAP_JUCE_EXTENSIONS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        clap-juce-extensions
        GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
        GIT_TAG 3837f4a6ed2ab0ba46aba69ae5b7041c7c64ce74
        GIT_SUBMODULES_RECURSE TRUE
    )
    FetchContent_MakeAvailable(clap-juce-extensions)
endif()

# ------------------------------- TFLite ------------------------------ #

add_subdirectory(externals/tensorflow/tensorflow/lite "${CMAKE_CURRENT_BINARY_DIR}/tensorflow-lite-bin" EXCLUDE_FROM_ALL)
# TFLite CXX std needs to be explicitly set to C++20 in Visual Studio.
target_compile_features(tensorflow-lite PUBLIC ${DDSP_CXX_STD})
target_compile_definitions(tensorflow-lite PUBLIC
    TF_MAJOR_VERSION=2
    TF_MINOR_VERSION=20
    TF_PATCH_VERSION=0
    TF_VERSION_SUFFIX=""
)
if(APPLE)
    target_compile_options(tensorflow-lite PUBLIC -stdlib=libc++)
endif()
# Exclude unused TFLite experimental model_building.cc which fails to compile under MSVC (C2248).
get_target_property(_tflite_sources tensorflow-lite SOURCES)
if(_tflite_sources)
    list(FILTER _tflite_sources EXCLUDE REGEX "model_building\\.cc$")
    set_target_properties(tensorflow-lite PROPERTIES SOURCES "${_tflite_sources}")
endif()

# ------------------------- DDSP Binary Assets ------------------------ #

juce_add_binary_data(Assets SOURCES ${DDSP_ASSETS})

# ---------------------------- DDSP Effect ---------------------------- #

set(DDSP_EFFECT_TARGET DDSPEffect)

juce_add_plugin(${DDSP_EFFECT_TARGET}
    PRODUCT_NAME "DDSP Effect"
    COMPANY_NAME ${DDSP_COMPANY_NAME}
    MICROPHONE_PERMISSION_ENABLED TRUE
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD ${DDSP_COPY_PLUGIN}
    PLUGIN_MANUFACTURER_CODE ${DDSP_PLUGIN_MANU_CODE}
    PLUGIN_CODE Ranj
    LV2URI "https://github.com/cwmoriarty/ddsp-vst/effect"
    FORMATS ${DDSP_PLUGIN_FORMATS}
)

target_include_directories(${DDSP_EFFECT_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_sources(${DDSP_EFFECT_TARGET} PRIVATE ${DDSP_SOURCES})
target_compile_features(${DDSP_EFFECT_TARGET} PUBLIC ${DDSP_CXX_STD})
target_compile_definitions(${DDSP_EFFECT_TARGET} PUBLIC ${DDSP_JUCE_COMPILE_DEFS})
target_link_libraries(${DDSP_EFFECT_TARGET}
    PRIVATE
    ${DDSP_PRIVATE_LIBS}
    PUBLIC
    ${DDSP_PUBLIC_LIBS}
)
juce_generate_juce_header(${DDSP_EFFECT_TARGET})
regroup_juce_target_sources(${DDSP_EFFECT_TARGET})

if(DDSP_BUILD_CLAP)
    clap_juce_extensions_plugin(TARGET ${DDSP_EFFECT_TARGET}
        CLAP_ID "org.magenta.ddsp-effect"
        CLAP_FEATURES audio-effect filter mono stereo
        CLAP_MANUAL_URL "https://github.com/cwmoriarty/ddsp-vst"
        CLAP_SUPPORT_URL "https://github.com/cwmoriarty/ddsp-vst/issues"
    )
endif()

if(APPLE)
    set_target_properties(${DDSP_EFFECT_TARGET}_AU PROPERTIES XCODE_GENERATE_SCHEME ON)
    set_target_properties(${DDSP_EFFECT_TARGET}_VST3 PROPERTIES XCODE_GENERATE_SCHEME ON)
    set_target_properties(${DDSP_EFFECT_TARGET}_Standalone PROPERTIES XCODE_GENERATE_SCHEME ON)
    if(DDSP_BUILD_CLAP)
        set_target_properties(${DDSP_EFFECT_TARGET}_CLAP PROPERTIES XCODE_GENERATE_SCHEME ON)
    endif()
endif()

# ---------------------------- DDSP Synth ----------------------------- #

set(DDSP_SYNTH_TARGET DDSPSynth)

juce_add_plugin(${DDSP_SYNTH_TARGET}
    PRODUCT_NAME "DDSP Synth"
    COMPANY_NAME ${DDSP_COMPANY_NAME}
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD ${DDSP_COPY_PLUGIN}
    PLUGIN_MANUFACTURER_CODE ${DDSP_PLUGIN_MANU_CODE}
    PLUGIN_CODE Ranb
    LV2URI "https://github.com/cwmoriarty/ddsp-vst/synth"
    FORMATS ${DDSP_PLUGIN_FORMATS}
)

target_include_directories(${DDSP_SYNTH_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_sources(${DDSP_SYNTH_TARGET} PRIVATE ${DDSP_SOURCES})
target_compile_features(${DDSP_SYNTH_TARGET} PUBLIC ${DDSP_CXX_STD})
target_compile_definitions(${DDSP_SYNTH_TARGET} PUBLIC ${DDSP_JUCE_COMPILE_DEFS})
target_link_libraries(${DDSP_SYNTH_TARGET}
    PRIVATE
    ${DDSP_PRIVATE_LIBS}
    PUBLIC
    ${DDSP_PUBLIC_LIBS}
)
juce_generate_juce_header(${DDSP_SYNTH_TARGET})
regroup_juce_target_sources(${DDSP_SYNTH_TARGET})

if(DDSP_BUILD_CLAP)
    clap_juce_extensions_plugin(TARGET ${DDSP_SYNTH_TARGET}
        CLAP_ID "org.magenta.ddsp-synth"
        CLAP_FEATURES instrument synthesizer mono stereo
        CLAP_MANUAL_URL "https://github.com/cwmoriarty/ddsp-vst"
        CLAP_SUPPORT_URL "https://github.com/cwmoriarty/ddsp-vst/issues"
    )
endif()

if(APPLE)
    set_target_properties(${DDSP_SYNTH_TARGET}_AU PROPERTIES XCODE_GENERATE_SCHEME ON)
    set_target_properties(${DDSP_SYNTH_TARGET}_VST3 PROPERTIES XCODE_GENERATE_SCHEME ON)
    set_target_properties(${DDSP_SYNTH_TARGET}_Standalone PROPERTIES XCODE_GENERATE_SCHEME ON)
    if(DDSP_BUILD_CLAP)
        set_target_properties(${DDSP_SYNTH_TARGET}_CLAP PROPERTIES XCODE_GENERATE_SCHEME ON)
    endif()
endif()

# ----------------------- DDSP Unit Test Runner ----------------------- #

enable_testing()

set(DDSP_UNIT_TEST_TARGET DDSPUnitTestRunner)

include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.zip
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

juce_add_console_app(${DDSP_UNIT_TEST_TARGET} PRODUCT_NAME "DDSP Unit Test Runner")
# DDSPEffect exports JUCE_STANDALONE_APPLICATION=JucePlugin_Build_Standalone;
# remove the duplicate definition added by juce_add_console_app to avoid macro redefinition warnings.
get_target_property(_test_compile_defs ${DDSP_UNIT_TEST_TARGET} COMPILE_DEFINITIONS)
if(_test_compile_defs)
    list(REMOVE_ITEM _test_compile_defs "JUCE_STANDALONE_APPLICATION=1")
    set_target_properties(${DDSP_UNIT_TEST_TARGET} PROPERTIES COMPILE_DEFINITIONS "${_test_compile_defs}")
endif()
target_compile_definitions(${DDSP_UNIT_TEST_TARGET} PRIVATE JucePlugin_Build_Standalone=1)
target_sources(${DDSP_UNIT_TEST_TARGET} PRIVATE ${DDSP_TEST_SOURCES})

target_include_directories(${DDSP_UNIT_TEST_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(${DDSP_UNIT_TEST_TARGET} PUBLIC ${DDSP_CXX_STD})
target_link_libraries(${DDSP_UNIT_TEST_TARGET}
    PRIVATE
    gtest_main
    ${DDSP_EFFECT_TARGET}
    ${DDSP_PRIVATE_LIBS}
    PUBLIC
    ${DDSP_PUBLIC_LIBS}
)
juce_generate_juce_header(${DDSP_UNIT_TEST_TARGET})
regroup_juce_target_sources(${DDSP_UNIT_TEST_TARGET})

set_target_properties(${DDSP_UNIT_TEST_TARGET} PROPERTIES XCODE_GENERATE_SCHEME ON)

include(GoogleTest)
gtest_discover_tests(${DDSP_UNIT_TEST_TARGET})

# -------------------- DDSP Synth Unit Test Runner -------------------- #

set(DDSP_SYNTH_UNIT_TEST_TARGET DDSPSynthUnitTestRunner)

juce_add_console_app(${DDSP_SYNTH_UNIT_TEST_TARGET} PRODUCT_NAME "DDSP Synth Unit Test Runner")
get_target_property(_synth_test_compile_defs ${DDSP_SYNTH_UNIT_TEST_TARGET} COMPILE_DEFINITIONS)
if(_synth_test_compile_defs)
    list(REMOVE_ITEM _synth_test_compile_defs "JUCE_STANDALONE_APPLICATION=1")
    set_target_properties(${DDSP_SYNTH_UNIT_TEST_TARGET} PROPERTIES COMPILE_DEFINITIONS "${_synth_test_compile_defs}")
endif()
target_compile_definitions(${DDSP_SYNTH_UNIT_TEST_TARGET} PRIVATE JucePlugin_Build_Standalone=1)
target_sources(${DDSP_SYNTH_UNIT_TEST_TARGET} PRIVATE ${DDSP_SYNTH_TEST_SOURCES})

target_include_directories(${DDSP_SYNTH_UNIT_TEST_TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(${DDSP_SYNTH_UNIT_TEST_TARGET} PUBLIC ${DDSP_CXX_STD})
target_link_libraries(${DDSP_SYNTH_UNIT_TEST_TARGET}
    PRIVATE
    gtest_main
    ${DDSP_SYNTH_TARGET}
    ${DDSP_PRIVATE_LIBS}
    PUBLIC
    ${DDSP_PUBLIC_LIBS}
)
juce_generate_juce_header(${DDSP_SYNTH_UNIT_TEST_TARGET})
regroup_juce_target_sources(${DDSP_SYNTH_UNIT_TEST_TARGET})

set_target_properties(${DDSP_SYNTH_UNIT_TEST_TARGET} PROPERTIES XCODE_GENERATE_SCHEME ON)

gtest_discover_tests(${DDSP_SYNTH_UNIT_TEST_TARGET})

# --------------------------------------------------------------------- #
