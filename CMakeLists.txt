cmake_minimum_required(VERSION 3.24)
project(ecg_analyzer VERSION 0.1.0 LANGUAGES CXX)

include(CTest)
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build configuration" FORCE)
endif()

function(ecg_target target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

add_library(ecg_core STATIC src/core/analyzer.cpp src/core/evaluation.cpp src/core/multilead.cpp src/dsp/qrs_detector.cpp)
target_include_directories(ecg_core PUBLIC include)
ecg_target(ecg_core)

add_library(ecg_io STATIC src/io/csv.cpp src/io/wfdb.cpp src/io/report.cpp)
target_link_libraries(ecg_io PUBLIC ecg_core)
ecg_target(ecg_io)

add_executable(ecg_cli apps/ecg_cli/main.cpp)
target_link_libraries(ecg_cli PRIVATE ecg_io)
ecg_target(ecg_cli)
if(MINGW)
    target_link_options(ecg_cli PRIVATE -municode)
endif()

if(BUILD_TESTING)
    add_executable(ecg_tests tests/ecg_tests.cpp)
    target_link_libraries(ecg_tests PRIVATE ecg_io)
    ecg_target(ecg_tests)
    add_test(NAME ecg_unit COMMAND ecg_tests)
    add_test(NAME ecg_cli_integration COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:ecg_cli> -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_test.cmake)
endif()
