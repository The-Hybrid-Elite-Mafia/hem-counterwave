cmake_minimum_required(VERSION 3.25)
project(HEMCounterWave VERSION 0.1.0 LANGUAGES CXX)

# HEM CounterWave — Omega Continuum
# Phase F/G/H foundation build. No third-party dependencies are required for
# this phase: everything below is first-party code (see docs/SBOM.md).

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(CW_ENABLE_SANITIZERS "Build with AddressSanitizer + UBSan (GCC/Clang only)" OFF)
option(CW_ENABLE_AVX2 "Compile with AVX2 code generation" OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /EHsc)
  if(CW_ENABLE_AVX2)
    add_compile_options(/arch:AVX2)
  endif()
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
  if(CW_ENABLE_AVX2)
    add_compile_options(-mavx2 -mfma)
  endif()
  if(CW_ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
  endif()
endif()

# ---------------------------------------------------------------- core library
add_library(cw_core STATIC
  core/audio/WavFile.cpp
  core/project/Sha256.cpp
  core/engine/Engine.cpp
  core/numerics/Linalg.cpp
  core/numerics/AutoRegressive.cpp
  core/numerics/Fft.cpp
  core/numerics/Stft.cpp
  core/analysis/SongAnalyzer.cpp
  core/validation/Metrics.cpp
  core/lab/DegradationLab.cpp
  core/lab/SpectralDefects.cpp
  core/continuum/RestorationPlan.cpp
  engines/declick/ClickDetector.cpp
  engines/declick/ArInterpolators.cpp
  engines/declick/DeclickEngine.cpp
  engines/declick/ZeroCrossTicks.cpp
  engines/clean/CleanStages.cpp
  engines/clean/AutoChain.cpp
)
target_include_directories(cw_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(cw_core PUBLIC CW_VERSION="${PROJECT_VERSION}")

# ---------------------------------------------------------------- apps
add_executable(counterwave_cli apps/cli/main.cpp)
target_link_libraries(counterwave_cli PRIVATE cw_core)

add_executable(cw_refdump tools/cw_refdump.cpp)
target_link_libraries(cw_refdump PRIVATE cw_core)

# ---------------------------------------------------------------- tests
enable_testing()
add_executable(counterwave_tests
  tests/TestMain.cpp
  tests/unit/test_wav.cpp
  tests/unit/test_sha256.cpp
  tests/unit/test_numerics.cpp
  tests/unit/test_engine_contract.cpp
  tests/integration/test_declick_lab.cpp
  tests/integration/test_pipeline.cpp
  tests/integration/test_artifact_genome.cpp
  tests/integration/test_autochain.cpp
)
target_link_libraries(counterwave_tests PRIVATE cw_core)
target_compile_definitions(counterwave_tests PRIVATE CW_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
add_test(NAME cpp_unit_and_integration COMMAND counterwave_tests)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME python_independent_reference
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/reference_python/verify_reference.py
            $<TARGET_FILE:cw_refdump> ${CMAKE_CURRENT_BINARY_DIR}/refdump)
endif()
