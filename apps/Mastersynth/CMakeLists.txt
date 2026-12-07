cmake_minimum_required(VERSION 3.25)
# Static C runtime, as Masterpiece builds: the two must link together.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # ignored outside MSVC
project(mastersynth VERSION 0.1.1 LANGUAGES C CXX)

# The synthetic twin of Masterpiece: the program is built from Masterpiece's own
# sources (read only, never copied) with the live pipe synth as its voice source.
get_filename_component(_mp_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(MS_MASTERPIECE_DIR "${_mp_root}" CACHE PATH "Masterpiece source tree (read only)")
option(MS_BUILD_APP "Build the Mastersynth program (needs the Masterpiece tree)" ON)
# Same JUCE as Masterpiece (9.0.6). A local checkout skips the download.
set(MS_JUCE_SOURCE_DIR "" CACHE PATH "Local JUCE checkout (empty = fetch 9.0.6)")

# The pipe synth: no JUCE, no allocation after prepare().
add_library(ms_synth STATIC src/synth/PipeVoice.cpp src/synth/PipeVoice.h)
target_include_directories(ms_synth PUBLIC src/synth)
target_compile_features(ms_synth PUBLIC cxx_std_20)

add_executable(ms-bench src/synth/Bench.cpp)
target_link_libraries(ms-bench PRIVATE ms_synth)

if(MS_BUILD_APP)
  # Masterpiece's own CMake project, as a subdirectory: its libraries only.
  set(MP_BUILD_STANDALONE OFF CACHE BOOL "" FORCE)
  set(MP_BUILD_PLUGIN OFF CACHE BOOL "" FORCE)
  set(MP_BUILD_VALIDATOR OFF CACHE BOOL "" FORCE)
  set(MP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  # The score panel (Verovio) is the longest compile of the tree; first version without it.
  set(MP_ENABLE_SCORE OFF CACHE BOOL "" FORCE)
  set(MP_ENABLE_DSP ON CACHE BOOL "" FORCE)
  set(MP_ENABLE_STREAMING ON CACHE BOOL "" FORCE)
  set(MP_FETCH_JUCE ON CACHE BOOL "" FORCE)
  if(MS_JUCE_SOURCE_DIR)
    set(MP_JUCE_SOURCE_DIR "${MS_JUCE_SOURCE_DIR}" CACHE PATH "" FORCE)
  endif()
  add_subdirectory(${MS_MASTERPIECE_DIR} ${CMAKE_BINARY_DIR}/masterpiece)
  # Live pipes in the voice engine: a build-folder copy of its source, extended.
  include(cmake/EngineOverlay.cmake)
  include(cmake/MastersynthApp.cmake)
  # Live pipes through the voice engine: tests/LiveEngineTest.cpp.
  add_executable(ms-livetest tests/LiveEngineTest.cpp)
  target_link_libraries(ms-livetest PRIVATE mp_sampler)
  # Every preset organ expands: tests/PresetTest.cpp.
  add_executable(ms-presettest tests/PresetTest.cpp src/organ/StopTypes.cpp src/organ/SynthOrgan.cpp)
  target_include_directories(ms-presettest PRIVATE src/organ)
  target_compile_definitions(ms-presettest PRIVATE MS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(ms-presettest PRIVATE mp_sampler ms_synth)
  # juce_core's web streams need curl on Linux.
  if(UNIX AND NOT APPLE)
    find_package(CURL REQUIRED)
    target_link_libraries(ms-presettest PRIVATE CURL::libcurl)
  endif()
endif()
