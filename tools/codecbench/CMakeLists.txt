# The lossy-codec benchmark (#1469). Built only with -DMP_BUILD_CODECBENCH=ON;
# it needs libopus (apt install libopus-dev) next to the WavPack the app
# already uses. See tools/codecbench/README.md.
find_package(PkgConfig REQUIRED)
pkg_check_modules(MP_OPUS REQUIRED IMPORTED_TARGET opus)

# The codecs and the analysis: no JUCE, so the unit test and the speed run
# use them without an organ.
add_library(mp_codecbench_lib STATIC
  Codec.h Codec.cpp
  Analysis.h Analysis.cpp
  RateStage.h RateStage.cpp
  NoiseFloor.h NoiseFloor.cpp
  Shaper.h
  codecs/Simple.cpp
  codecs/SplitRiceCodecs.cpp
  codecs/Adpcm.cpp
  codecs/Packed.cpp
  codecs/Delta.cpp
  Unpack.h
  codecs/Qoa.cpp
  codecs/QoaImpl.c
  codecs/Opus.cpp
  codecs/WavPackCodec.cpp
)
target_compile_features(mp_codecbench_lib PUBLIC cxx_std_20)
target_include_directories(mp_codecbench_lib PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(mp_codecbench_lib PUBLIC mp_sampler ${MP_WAVPACK_TARGET} PkgConfig::MP_OPUS)

add_executable(mp_codecbench Bench.cpp)
target_link_libraries(mp_codecbench PRIVATE mp_codecbench_lib mp_audio)
