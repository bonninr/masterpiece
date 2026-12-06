# Every test_*.cpp here is part of the suite: a new test file needs no line
# in this file. A test that needs a module only some builds have guards
# itself with the MP_TEST_HAS_* definition below, and compiles to nothing
# where that module is absent.
file(GLOB MP_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp)
add_executable(mp_tests
  MpTest.h MpTest.cpp
  ${MP_TEST_SOURCES}
)
target_compile_features(mp_tests PRIVATE cxx_std_20)
# Tests keep processors on the stack, several at once, where the program keeps
# its one on the heap. Windows gives the main thread 1 MB, and a profile-guided
# build that inlines a test's scopes into one frame outgrows it; Linux and
# macOS give 8 MB, and so does this.
if(MSVC)
  target_link_options(mp_tests PRIVATE /STACK:8388608)
endif()
# mp_control supplies resolvePipes() and the coupler/combination systems the
# tests exercise; the WSL fast loop compiles it directly, so a missing link
# here only ever shows up in the full CMake build.
target_link_libraries(mp_tests PRIVATE mp_core mp_control mp_archive mp_split mp_jorgan)
target_compile_definitions(mp_tests PRIVATE
  MP_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
  MP_TEST_TRANSLATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../resources/translations"
  MP_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
)
if(TARGET mp_sampler)
  target_link_libraries(mp_tests PRIVATE mp_sampler)
  target_compile_definitions(mp_tests PRIVATE MP_TEST_HAS_SAMPLER=1)
endif()
if(TARGET mp_dsp)
  target_link_libraries(mp_tests PRIVATE mp_dsp)
  target_compile_definitions(mp_tests PRIVATE MP_TEST_HAS_DSP=1)
endif()
# mp_audio carries the JUCE-backed backing store (SampleLibrary). Like mp_dsp
# it only exists in the full build, so its tests are guarded the same way.
if(TARGET mp_audio)
  target_link_libraries(mp_tests PRIVATE mp_audio)
  target_compile_definitions(mp_tests PRIVATE MP_TEST_HAS_AUDIO=1)
  # The score panel's tests read the font folder the configure step prepared.
  if(TARGET mp_score)
    target_compile_definitions(mp_tests PRIVATE
      MP_TEST_HAS_SCORE=1
      MP_TEST_SCORE_DATA_DIR="${MP_SCORE_FONTS_DIR}")
  endif()
  # The control API, end to end over HTTP on the loopback address.
  if(MP_ENABLE_API)
    target_compile_definitions(mp_tests PRIVATE MP_TEST_HAS_API=1)
    target_include_directories(mp_tests PRIVATE ${httplib_SOURCE_DIR})
    if(WIN32)
      target_link_libraries(mp_tests PRIVATE ws2_32)
    endif()
  endif()
endif()

add_test(NAME MpFunctional COMMAND mp_tests --no-perf)
add_test(NAME MpPerf COMMAND mp_tests --perf-only)

# The render-thread benchmarks alone (bench/bench_main.cpp): the voice engine
# and the real-time thread helper, no player and no JUCE, for sweeps on
# machines that only need these (.github/workflows/perf-os.yml).
if(TARGET mp_sampler)
  add_executable(mp_bench_threads
    MpTest.h MpTest.cpp
    bench/bench_main.cpp
    test_parallel_options.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/mp_audio/RealtimeThread.cpp)
  target_compile_features(mp_bench_threads PRIVATE cxx_std_20)
  target_link_libraries(mp_bench_threads PRIVATE mp_sampler)
  if(WIN32)
    target_link_libraries(mp_bench_threads PRIVATE avrt)
  else()
    target_link_libraries(mp_bench_threads PRIVATE ${CMAKE_DL_LIBS})
  endif()
endif()
