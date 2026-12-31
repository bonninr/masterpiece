# Every test_*.cpp here is part of the suite: a new test file needs no line
# in this file. A test that needs a module only some builds have guards
# itself with the MP_TEST_HAS_* definition below, and compiles to nothing
# where that module is absent.
# So are the ones a module keeps in a tests folder of its own.
file(GLOB MP_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*/tests/test_*.cpp)
add_executable(mp_tests
  MpTest.h MpTest.cpp
  ${MP_TEST_SOURCES}
)
target_compile_features(mp_tests PRIVATE cxx_std_20)
target_include_directories(mp_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# This test holds the reader against its formula to the last bit: no multiply
# and add fused into one here either, as in mp_sampler.
set_source_files_properties(test_eight_taps.cpp PROPERTIES
  COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")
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
if(TARGET mp_composite_window)
  target_sources(mp_tests PRIVATE composite/source_checks.cpp composite/composite_checks.cpp)
  target_link_libraries(mp_tests PRIVATE mp_composite_window)
  target_compile_definitions(mp_tests PRIVATE MP_TEST_HAS_COMPOSITE=1)
endif()
if(TARGET mp_editor)
  target_link_libraries(mp_tests PRIVATE mp_editor)
  target_compile_definitions(mp_tests PRIVATE MP_TEST_HAS_EDITOR=1)
endif()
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
  # Most tests read the processor's header, and reading it takes longer than
  # compiling the test. The compiler reads it once for all of them. JUCE adds
  # its modules' own sources to this target, and each of those has to read its
  # headers itself.
  if(MP_PRECOMPILED_HEADERS)
    set(_mp_cxx_headers "<algorithm>" "<chrono>" "<cmath>" "<map>" "<memory>" "<set>" "<sstream>"
      "<string>" "<thread>" "<vector>" "${CMAKE_CURRENT_SOURCE_DIR}/../src/mp_audio/MasterpieceProcessor.h")
    foreach(_header IN LISTS _mp_cxx_headers)
      string(REPLACE ">" "$<ANGLE-R>" _header "${_header}")
      target_precompile_headers(mp_tests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${_header}>")
    endforeach()
    set(_mp_todo mp_audio)
    set(_mp_seen "")
    while(_mp_todo)
      list(POP_FRONT _mp_todo _lib)
      if(NOT TARGET "${_lib}" OR _lib IN_LIST _mp_seen)
        continue()
      endif()
      list(APPEND _mp_seen "${_lib}")
      get_target_property(_sources ${_lib} INTERFACE_SOURCES)
      if(_sources)
        set_source_files_properties(${_sources} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
      endif()
      get_target_property(_links ${_lib} INTERFACE_LINK_LIBRARIES)
      if(_links)
        list(APPEND _mp_todo ${_links})
      endif()
    endwhile()
    # A time stamp in the header would make every build's a new one, and the
    # compiler cache would find none of the tests again.
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
      target_compile_options(mp_tests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-Xclang -fno-pch-timestamp>")
    endif()
    # Its own options (above) don't fit the shared header.
    set_source_files_properties(test_eight_taps.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  endif()
endif()

add_test(NAME MpFunctional COMMAND mp_tests --no-perf)
add_test(NAME MpPerf COMMAND mp_tests --perf-only)
