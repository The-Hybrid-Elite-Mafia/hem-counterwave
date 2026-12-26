cmake_minimum_required(VERSION 3.25)
project(HEMCounterWave VERSION 1.3.3 LANGUAGES CXX)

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
option(CW_ENABLE_TSAN "Build with ThreadSanitizer (GCC/Clang only; not together with CW_ENABLE_SANITIZERS)" OFF)
option(CW_ENABLE_AVX2 "Compile with AVX2 code generation" OFF)
if(CW_ENABLE_SANITIZERS AND CW_ENABLE_TSAN)
  message(FATAL_ERROR "CW_ENABLE_SANITIZERS and CW_ENABLE_TSAN cannot be combined")
endif()

# Windows: link the C++ runtime statically so the programs run without installing the Visual C++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The warning set every first-party target compiles with (the QA harness also treats warnings as errors).
if(MSVC)
  set(HEM_WARNINGS /W4 /permissive-)
else()
  set(HEM_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()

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
  if(CW_ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
  endif()
endif()

# ---------------------------------------------------------------- core library
add_library(cw_core STATIC
  core/audio/WavFile.cpp
  core/project/Sha256.cpp
  core/engine/Engine.cpp
  core/numerics/Linalg.cpp
  core/numerics/Parallel.cpp
  core/numerics/AutoRegressive.cpp
  core/numerics/Fft.cpp
  core/numerics/Stft.cpp
  core/numerics/StreamingStft.cpp
  core/analysis/SongAnalyzer.cpp
  core/validation/Metrics.cpp
  core/validation/Validation.cpp
  core/validation/ValidationSuite.cpp
  core/validation/Audible.cpp
  core/validation/RealSong.cpp
  core/diagnostics/Diagnostics.cpp
  core/lab/DegradationLab.cpp
  core/lab/SpectralDefects.cpp
  core/lab/ImpulseLab.cpp
  core/continuum/RestorationPlan.cpp
  core/continuum/Continuum.cpp
  core/budget/CorrectionBudget.cpp
  engines/declick/ClickDetector.cpp
  engines/declick/ArInterpolators.cpp
  engines/declick/DeclickEngine.cpp
  engines/declick/ZeroCrossTicks.cpp
  engines/declick/GapCandidates.cpp
  engines/declick/GapArbiter.cpp
  engines/declick/OneSidedClicks.cpp
  engines/declick/SideCheck.cpp
  engines/declick/OutlierDetectors.cpp
  core/competition/Competition.cpp
  core/benchmark/Benchmark.cpp
  core/listening/ListeningTest.cpp
  core/residual/CounterWave.cpp
  core/preservation/MusicalDna.cpp
  engines/clean/CleanStages.cpp
  engines/clean/ResonanceFit.cpp
  engines/clean/SteadyTone.cpp
  engines/clean/HatSibilance.cpp
  engines/clean/HazeFloor.cpp
  engines/clean/Sparkle.cpp
  engines/clean/FixedLeak.cpp
  engines/clean/AutoChain.cpp
  engines/decrackle/Decrackle.cpp
  engines/dethump/Dethump.cpp
  engines/denoise/Denoise.cpp
  engines/dereverb/Dereverb.cpp
  engines/transient/TransientForge.cpp
  engines/comb/CombGuard.cpp
  engines/glue/GlueBus.cpp
  engines/defizz/Defizz.cpp
  engines/defizz/SteadyHarmonics.cpp
  engines/air/Air.cpp
  engines/declip/Declip.cpp
  engines/surgeon/Surgeon.cpp
  engines/alias/MirrorFit.cpp
  engines/alias/AliasEngine.cpp
  engines/dropout/LevelDrop.cpp
  engines/dropout/DropoutEngine.cpp
  engines/stereo/StereoPhase.cpp
  engines/hum/HumNull.cpp
  engines/warble/HarmonicLock.cpp
  engines/warble/Warble.cpp
  engines/stems/StemSession.cpp
  engines/neural/AiRebuild.cpp
  engines/neural/OrtModel.cpp
)
target_include_directories(cw_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(cw_core PUBLIC CW_VERSION="${PROJECT_VERSION}")
find_package(Threads REQUIRED)
target_link_libraries(cw_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

# ---------------------------------------------------------------- AI Rebuild (optional, off by default at run time)
# Only the ONNX Runtime C API header is used at build time; the runtime library is loaded at run time from the
# AI_PACK folder, so the programs never depend on it. Pinned official release (MIT), checked by SHA-256.
option(CW_WITH_AI_REBUILD "Build the optional AI Rebuild (ONNX Runtime, loaded at run time)" ON)
set(CW_ORT_VERSION 1.32.0)
if(CW_WITH_AI_REBUILD)
  if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(CW_ORT_URL https://github.com/microsoft/onnxruntime/releases/download/v${CW_ORT_VERSION}/onnxruntime-win-x64-${CW_ORT_VERSION}.zip)
    set(CW_ORT_SHA256 aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127)
    set(CW_ORT_LIBFILE onnxruntime.dll)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(CW_ORT_URL https://github.com/microsoft/onnxruntime/releases/download/v${CW_ORT_VERSION}/onnxruntime-linux-x64-${CW_ORT_VERSION}.tgz)
    set(CW_ORT_SHA256 bb169b7e374731730d2ae406fb39de7be4b315f413a9132efe896261c31bb503)
    set(CW_ORT_LIBFILE libonnxruntime.so.${CW_ORT_VERSION})
  else()
    message(STATUS "AI Rebuild: no pinned ONNX Runtime for this platform; building without it")
  endif()
  if(CW_ORT_URL)
    include(FetchContent)
    FetchContent_Declare(cw_ort URL ${CW_ORT_URL} URL_HASH SHA256=${CW_ORT_SHA256} DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(cw_ort)
    target_include_directories(cw_core SYSTEM PRIVATE ${cw_ort_SOURCE_DIR}/include)
    target_compile_definitions(cw_core PRIVATE CW_HAVE_ORT_HEADERS=1)
    set(CW_ORT_RUNTIME ${cw_ort_SOURCE_DIR}/lib/${CW_ORT_LIBFILE})
    # The runtime half of the AI Vocal Pack, next to the programs (the model files are delivered separately).
    if(WIN32)
      set(CW_ORT_PACK_NAME onnxruntime.dll)
    else()
      set(CW_ORT_PACK_NAME libonnxruntime.so)
    endif()
    file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/AI_PACK)
    file(COPY_FILE ${CW_ORT_RUNTIME} ${CMAKE_BINARY_DIR}/AI_PACK/${CW_ORT_PACK_NAME} ONLY_IF_DIFFERENT)
    file(COPY_FILE ${cw_ort_SOURCE_DIR}/LICENSE ${CMAKE_BINARY_DIR}/AI_PACK/ONNXRUNTIME_LICENSE.txt ONLY_IF_DIFFERENT)
    file(COPY_FILE ${cw_ort_SOURCE_DIR}/ThirdPartyNotices.txt ${CMAKE_BINARY_DIR}/AI_PACK/ONNXRUNTIME_ThirdPartyNotices.txt ONLY_IF_DIFFERENT)
  endif()
endif()

# ---------------------------------------------------------------- apps
# Run facts for the competition laboratory reports (spec Section 34).
execute_process(COMMAND git rev-parse --short=12 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE CW_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT CW_GIT_COMMIT)
  set(CW_GIT_COMMIT unknown)
endif()
set_source_files_properties(core/competition/Competition.cpp PROPERTIES COMPILE_DEFINITIONS
  "CW_GIT_COMMIT=\"${CW_GIT_COMMIT}\";CW_BUILD_TYPE=\"${CMAKE_BUILD_TYPE}\"")

add_executable(counterwave_cli apps/cli/main.cpp apps/cli/AllocCounter.cpp)
target_link_libraries(counterwave_cli PRIVATE cw_core)

add_executable(cw_refdump tools/cw_refdump.cpp)
target_link_libraries(cw_refdump PRIVATE cw_core)

# ---------------------------------------------------------------- HEM CounterWave Studio (Phase U)
# GUI + live playback. Third-party code is downloaded once at configure time (pinned tags, see docs/SBOM.md);
# the built program never touches the network.
option(CW_BUILD_STUDIO "Build HEM CounterWave Studio (Dear ImGui + GLFW + OpenGL3 GUI, miniaudio playback)" ON)
if(CW_BUILD_STUDIO)
  enable_language(C)
  include(FetchContent)
  set(FETCHCONTENT_QUIET ON)
  FetchContent_Declare(cw_miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG 0.11.26
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR cw_download_only)
  FetchContent_Declare(cw_imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9b
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR cw_download_only)
  set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
  set(USE_MSVC_RUNTIME_LIBRARY_DLL OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(cw_glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(cw_miniaudio cw_imgui cw_glfw)
  # licence texts of everything compiled into the studio, shipped next to the programs (Phase Y)
  file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/LICENSES)
  file(COPY_FILE ${cw_miniaudio_SOURCE_DIR}/LICENSE ${CMAKE_BINARY_DIR}/LICENSES/miniaudio_LICENSE.txt ONLY_IF_DIFFERENT)
  file(COPY_FILE ${cw_imgui_SOURCE_DIR}/LICENSE.txt ${CMAKE_BINARY_DIR}/LICENSES/DearImGui_LICENSE.txt ONLY_IF_DIFFERENT)
  file(COPY_FILE ${cw_glfw_SOURCE_DIR}/LICENSE.md ${CMAKE_BINARY_DIR}/LICENSES/GLFW_LICENSE.txt ONLY_IF_DIFFERENT)
  file(COPY_FILE ${CMAKE_CURRENT_SOURCE_DIR}/docs/licenses/Apache-2.0.txt ${CMAKE_BINARY_DIR}/LICENSES/Roboto_font_Apache-2.0.txt ONLY_IF_DIFFERENT)
  # third-party code: build quietly, our own warning set is for our code
  if(MSVC)
    target_compile_options(glfw PRIVATE /w)
  else()
    target_compile_options(glfw PRIVATE -w)
  endif()

  # miniaudio (C, single file). Decoding (WAV/MP3/FLAC) + playback only.
  add_library(cw_miniaudio STATIC ${cw_miniaudio_SOURCE_DIR}/miniaudio.c)
  target_include_directories(cw_miniaudio SYSTEM PUBLIC ${cw_miniaudio_SOURCE_DIR})
  target_compile_definitions(cw_miniaudio PUBLIC MA_NO_ENCODING MA_NO_GENERATION MA_NO_ENGINE MA_NO_NODE_GRAPH MA_NO_RESOURCE_MANAGER)
  set_target_properties(cw_miniaudio PROPERTIES C_STANDARD 11)
  if(MSVC)
    target_compile_options(cw_miniaudio PRIVATE /w)
  else()
    target_compile_options(cw_miniaudio PRIVATE -w)
    find_package(Threads REQUIRED)
    target_link_libraries(cw_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
  endif()

  # Studio model + playback engine + media layer (no GUI; covered by studio_tests).
  add_library(cw_studio STATIC
    apps/studio/PlaybackEngine.cpp
    apps/studio/StudioSession.cpp
    apps/studio/Media.cpp
    apps/studio/RestorationModel.cpp
    apps/studio/SpectrumImage.cpp
    apps/studio/BoxEditor.cpp
    apps/studio/ListeningLabModel.cpp
    apps/studio/CompetitionLabModel.cpp
  )
  target_link_libraries(cw_studio PUBLIC cw_core cw_miniaudio)

  # Dear ImGui with the GLFW + OpenGL3 backends.
  find_package(OpenGL REQUIRED)
  set(IMGUI_DIR ${cw_imgui_SOURCE_DIR})
  # The layout test (--check-layout) listens to every text and control Dear ImGui draws: one hook line goes into our build copy of
  # imgui_draw.cpp, and Dear ImGui's own test hooks report the controls. Both do nothing in normal use.
  set(CW_IMGUI_DRAW ${CMAKE_CURRENT_BINARY_DIR}/generated/imgui_draw_cw.cpp)
  file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/generated)
  add_custom_command(OUTPUT ${CW_IMGUI_DRAW}
    COMMAND ${CMAKE_COMMAND} -DIN=${IMGUI_DIR}/imgui_draw.cpp -DOUT=${CW_IMGUI_DRAW} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ImGuiTextHook.cmake
    DEPENDS ${IMGUI_DIR}/imgui_draw.cpp ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ImGuiTextHook.cmake
    VERBATIM)
  add_library(cw_imgui STATIC
    ${IMGUI_DIR}/imgui.cpp ${CW_IMGUI_DRAW} ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
  target_include_directories(cw_imgui SYSTEM PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
  target_compile_definitions(cw_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_ENABLE_TEST_ENGINE)
  target_link_libraries(cw_imgui PUBLIC glfw OpenGL::GL)
  if(MSVC)
    target_compile_options(cw_imgui PRIVATE /w)
  else()
    target_compile_options(cw_imgui PRIVATE -w)
  endif()

  # The studio font (Roboto Medium, Apache 2.0, shipped with Dear ImGui) is compiled into the program.
  set(CW_FONT_CPP ${CMAKE_CURRENT_BINARY_DIR}/generated/StudioFont.cpp)
  add_custom_command(OUTPUT ${CW_FONT_CPP}
    COMMAND ${CMAKE_COMMAND} -DIN=${IMGUI_DIR}/misc/fonts/Roboto-Medium.ttf -DOUT=${CW_FONT_CPP} -DSYMBOL=cw_studio_font
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake
    DEPENDS ${IMGUI_DIR}/misc/fonts/Roboto-Medium.ttf ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFile.cmake
    VERBATIM)

  set(CW_STUDIO_RESOURCES "")
  if(WIN32)
    # icon + version information (Explorer, taskbar, installer shortcuts)
    file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/assets/hem_counterwave.ico" CW_ICON_PATH)
    configure_file(apps/studio/StudioApp.rc.in ${CMAKE_CURRENT_BINARY_DIR}/generated/StudioApp.rc @ONLY)
    set(CW_STUDIO_RESOURCES ${CMAKE_CURRENT_BINARY_DIR}/generated/StudioApp.rc)
  endif()
  add_executable(HEM_CounterWave_Studio WIN32
    apps/studio/StudioApp.cpp
    apps/studio/RestorationView.cpp
    apps/studio/SimpleView.cpp
    apps/studio/SpotLine.cpp
    apps/studio/LayoutPages.cpp
    apps/studio/LayoutCheck.cpp
    apps/studio/Fit.cpp
    apps/studio/HemTheme.cpp
    apps/studio/Platform.cpp
    ${CW_FONT_CPP}
    ${CW_STUDIO_RESOURCES})
  target_link_libraries(HEM_CounterWave_Studio PRIVATE cw_studio cw_imgui)
  if(MSVC)
    target_link_options(HEM_CounterWave_Studio PRIVATE /ENTRY:mainCRTStartup)
  endif()
  if(WIN32)
    target_link_libraries(HEM_CounterWave_Studio PRIVATE comdlg32 shell32 ole32 psapi)
  endif()
endif()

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
  tests/integration/test_crackle_pulse.cpp
  tests/integration/test_resonance_tone.cpp
  tests/integration/test_sibilance_line.cpp
  tests/integration/test_haze_floor.cpp
  tests/integration/test_one_sided_clicks.cpp
  tests/integration/test_side_check.cpp
  tests/integration/test_real_song_report.cpp
  tests/unit/test_parallel.cpp
  tests/integration/test_spectral_surgeon.cpp
  tests/integration/test_alias_guard.cpp
  tests/integration/test_level_dropouts.cpp
  tests/integration/test_sparkle.cpp
  tests/integration/test_fixed_leak.cpp
  tests/integration/test_noise_fizz_air.cpp
  tests/integration/test_declip_stereo.cpp
  tests/integration/test_harmonic_lock.cpp
  tests/integration/test_steady_harmonics.cpp
  tests/integration/test_hum_warble.cpp
  tests/integration/test_stems.cpp
  tests/integration/test_ai_rebuild.cpp
  tests/integration/test_competition.cpp
  tests/integration/test_counterwave_core.cpp
  tests/integration/test_dna_tempo.cpp
  tests/integration/test_musical_dna.cpp
  tests/integration/test_continuum.cpp
  tests/integration/test_budget.cpp
  tests/integration/test_validation.cpp
  tests/integration/test_benchmark.cpp
  tests/integration/test_listening.cpp
  tests/integration/test_robustness.cpp
  tests/integration/test_diagnostics.cpp
  tests/integration/test_space_reclaim.cpp
  tests/integration/test_transient_forge.cpp
  tests/integration/test_glue_bus.cpp
  tests/integration/test_comb_guard.cpp
  tests/integration/test_engine_matrix.cpp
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

if(CW_BUILD_STUDIO)
  add_executable(studio_tests
    tests/TestMain.cpp
    tests/studio/test_playback_engine.cpp
    tests/studio/test_studio_session.cpp
    tests/studio/test_media.cpp
    tests/studio/test_restoration_model.cpp
    tests/studio/test_spectrum_image.cpp
    tests/studio/test_box_editor.cpp
    tests/studio/test_listening_lab.cpp
    tests/studio/test_competition_lab.cpp
    tests/studio/test_realtime_alloc.cpp
  )
  target_link_libraries(studio_tests PRIVATE cw_studio)
  target_compile_definitions(studio_tests PRIVATE CW_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
  add_test(NAME studio_model_playback_media COMMAND studio_tests)

  # Mastering-grade QA + DSP verification harness (tests/qa_harness/README.md). The harness core is engine-agnostic;
  # the CounterWave* files hold the adapters and the two CounterWave-specific gates.
  add_executable(counterwave_qa_harness
    tests/qa_harness/AllocCounter.cpp
    tests/qa_harness/SignalMetrics.cpp
    tests/qa_harness/QaReport.cpp
    tests/qa_harness/QaGates.cpp
    tests/qa_harness/CounterWaveAdapters.cpp
    tests/qa_harness/CounterWaveGates.cpp
    tests/qa_harness/DamageCases.cpp
    tests/qa_harness/DamageGate.cpp
    tests/qa_harness/CounterWaveQaMain.cpp
  )
  target_link_libraries(counterwave_qa_harness PRIVATE cw_studio)
  target_compile_options(counterwave_qa_harness PRIVATE ${HEM_WARNINGS} $<IF:$<CXX_COMPILER_ID:MSVC>,/WX,-Werror>)
  target_compile_definitions(counterwave_qa_harness PRIVATE CW_QA_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
  if(CW_ENABLE_SANITIZERS)
    target_compile_definitions(counterwave_qa_harness PRIVATE QA_SANITIZER_BUILD=1)
  endif()
  if(CW_ENABLE_TSAN)
    target_compile_definitions(counterwave_qa_harness PRIVATE QA_TSAN_BUILD=1)
  endif()
  add_test(NAME counterwave_qa_harness
    COMMAND counterwave_qa_harness --report-dir ${CMAKE_CURRENT_BINARY_DIR}/qa_report --dump ${CMAKE_CURRENT_BINARY_DIR}/qa_report/crosscheck)
  set_tests_properties(counterwave_qa_harness PROPERTIES TIMEOUT 7200)
  if(Python3_Interpreter_FOUND)
    add_test(NAME qa_python_float64_cross_check
      COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/reference_python/verify_reference.py
              --qa-dump ${CMAKE_CURRENT_BINARY_DIR}/qa_report/crosscheck)
    set_tests_properties(qa_python_float64_cross_check PROPERTIES DEPENDS counterwave_qa_harness)
  endif()
endif()
