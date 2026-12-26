# The loops every sounding voice runs through, on their own so that they stay out
# of the profile (cmake/MpPgo.cmake): with it a voice took 11 % longer with MSVC,
# 5 % longer with GCC on a Raspberry Pi 5.
add_library(mp_voice OBJECT
  VoiceEngine.h VoiceEngine.cpp
  ReleaseAlign.h ReleaseAlign.cpp ReleaseStart.h
  SimdRun.h SimdRun.cpp
  AdaptivePack.h AdaptivePack.cpp
)
# The per-frame reader and the vector runs must compute the same numbers.
# Clang (Apple's, by default on arm64) and GCC may fuse a multiply and an add
# into one instruction with a single rounding; neither may here. MSVC does not
# fuse unless asked.
target_compile_options(mp_voice PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>)
if(MSVC)
  # What is compiled for whole-program optimisation takes part in the profile.
  set_target_properties(mp_voice PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
endif()
target_include_directories(mp_voice PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(mp_voice PRIVATE cxx_std_20)

add_library(mp_sampler STATIC
  StreamingEngine.h StreamingEngine.cpp
  DiskProbe.h DiskProbe.cpp
  SampleCodec.h SampleCodec.cpp
  SampleCodecBuiltins.h SampleCodecBuiltins.cpp
  SplitRice.h SplitRice.cpp
  NoiseFloor.h NoiseFloor.cpp
  DecodedWindow.h DecodedWindow.cpp
  DecodedBlockCache.h DecodedBlockCache.cpp
  $<TARGET_OBJECTS:mp_voice>
)
target_include_directories(mp_sampler PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(mp_sampler PUBLIC cxx_std_20)
# The voice engine runs a worker pool (ADR-012), so it needs pthreads.
find_package(Threads REQUIRED)
target_link_libraries(mp_sampler PUBLIC mp_core Threads::Threads)
if(TARGET juce::juce_audio_formats)
  target_link_libraries(mp_sampler PUBLIC juce::juce_audio_basics juce::juce_audio_formats)
endif()
