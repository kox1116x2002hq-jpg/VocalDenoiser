cmake_minimum_required (VERSION 3.22)

project (VocalDenoiser VERSION 0.1.0 LANGUAGES C CXX)

set (CMAKE_CXX_STANDARD 20)
set (CMAKE_CXX_STANDARD_REQUIRED ON)
set (CMAKE_POSITION_INDEPENDENT_CODE ON)

if (APPLE)
    set (CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()

option (VD_BUILD_PLUGIN "Build the JUCE plugin (needs JUCE_DIR)" ON)
option (VD_BUILD_TOOLS "Build the command-line tools and tests" ON)
set (JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE" CACHE PATH "Path to a JUCE 8 checkout")

# ---------------------------------------------------------------- DSP library (no JUCE)
add_library (vd_dsp STATIC
    dsp/src/Ar.cpp
    dsp/src/Denoiser.cpp
    dsp/src/Engine.cpp
    dsp/src/FeedbackSuppressor.cpp
    dsp/src/Fft.cpp
    dsp/src/HumRemover.cpp
    dsp/src/LowBand.cpp
    dsp/src/Restorer.cpp)
target_include_directories (vd_dsp PUBLIC dsp/include)
if (MSVC)
    target_compile_options (vd_dsp PRIVATE /W4 /fp:fast)
else()
    target_compile_options (vd_dsp PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------- tools and tests
if (VD_BUILD_TOOLS)
    add_executable (vd_process tools/vd_process.cpp)
    target_link_libraries (vd_process PRIVATE vd_dsp)
    target_include_directories (vd_process PRIVATE tools)

    enable_testing()
    add_executable (vd_tests tests/test_dsp.cpp)
    target_link_libraries (vd_tests PRIVATE vd_dsp)
    add_test (NAME dsp COMMAND vd_tests)
endif()

# ---------------------------------------------------------------- plugin
if (VD_BUILD_PLUGIN)
    if (NOT EXISTS "${JUCE_DIR}/CMakeLists.txt")
        message (FATAL_ERROR "JUCE not found at ${JUCE_DIR}. Pass -DJUCE_DIR=/path/to/JUCE or -DVD_BUILD_PLUGIN=OFF.")
    endif()
    add_subdirectory ("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE")
    add_subdirectory (plugin)
endif()
