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

set(DDSP_PROJECT_NAME DDSP)
# This is the version number displayed on the plugin UI.
set(DDSP_PROJECT_VERSION 1.3.0)
set(DDSP_PROJECT_DESC "DDSP audio effect and synthesis plugins")
set(DDSP_COMPANY_NAME "Magenta")
set(DDSP_PLUGIN_MANU_CODE Mage)
if(APPLE)
    set(DDSP_PLUGIN_FORMATS AU VST3 Standalone)
elseif(WIN32)
    set(DDSP_PLUGIN_FORMATS VST3 Standalone)
else()
    set(DDSP_PLUGIN_FORMATS VST3 LV2 Standalone)
endif()
set(DDSP_CXX_STD cxx_std_20)
option(DDSP_COPY_PLUGIN "Copy built plugins into system plugin directories after build" OFF)

message(STATUS "~~~~~~~~~ DDSP VST ~~~~~~~~~")
message(STATUS "VERSION: ${DDSP_PROJECT_VERSION}")
message(STATUS "~~~~~~~~~~~~~~~~~~~~~~~~~~~~")

set(DDSP_JUCE_COMPILE_DEFS

    DONT_SET_USING_JUCE_NAMESPACE=1
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

set(DDSP_PRIVATE_LIBS
    # DDSP libs.
    Assets
    tensorflow-lite

    # JUCE libs.
    juce::juce_core
    juce::juce_audio_utils
    juce::juce_dsp
)

set(DDSP_PUBLIC_LIBS

    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

if(APPLE)
    # Xcode: Disable automatic build scheme generation globally.
    set(CMAKE_XCODE_GENERATE_SCHEME OFF)

    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}" CACHE STRING "macOS build architecture(s)")
    endif()
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS deployment version")
    endif()

    if(NOT CMAKE_OSX_SYSROOT)
        execute_process(
            COMMAND xcrun --show-sdk-path
            OUTPUT_VARIABLE DDSP_MACOS_SDK_PATH
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(DDSP_MACOS_SDK_PATH)
            set(CMAKE_OSX_SYSROOT "${DDSP_MACOS_SDK_PATH}" CACHE PATH "macOS SDK sysroot")
        endif()
    endif()

    # XNNPACK is incompatible with Xcode, use it only during development.
    # Build with CMake or Ninja for release.
    if(CMAKE_GENERATOR STREQUAL "Xcode")
        option(TFLITE_ENABLE_XNNPACK "XNNPACK" OFF)
    endif()
elseif(WIN32)
    # Static linking on Windows.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
elseif(UNIX)
    # Static dependencies (TFLite, Assets) must be PIC to link into Linux .vst3 shared objects.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()