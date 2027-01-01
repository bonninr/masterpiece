# The synthetic stops: pipes made by the program, which the organ editor adds to
# any organ. Everything of theirs is in this folder. Nothing outside names it
# but src/mp_audio/OrganExtension.cpp, under MP_SYNTH, and the line in the top
# CMakeLists.txt that adds it when it is there: take the folder away and the
# program builds without them.
#
# Compiled into mp_audio, as the program's own code is: they listen to the
# samples of the organ the processor has open.
if(NOT TARGET mp_audio)
  return()
endif()
juce_add_binary_data(mp_synth_data
  HEADER_NAME SynthData.h
  NAMESPACE SynthData
  SOURCES
    data/measured-pipes.json
    data/speech.json
    data/stop-types.json
    data/styles.json
    data/divisions.json)
target_sources(mp_audio PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/PipeVoice.h
  ${CMAKE_CURRENT_SOURCE_DIR}/PipeVoice.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/Harmonics.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/StopTypes.h
  ${CMAKE_CURRENT_SOURCE_DIR}/StopTypes.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/Room.h
  ${CMAKE_CURRENT_SOURCE_DIR}/Room.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/SynthSource.h
  ${CMAKE_CURRENT_SOURCE_DIR}/SynthSource.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/OrganEar.h
  ${CMAKE_CURRENT_SOURCE_DIR}/OrganEar.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/Presets.h
  ${CMAKE_CURRENT_SOURCE_DIR}/Presets.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/Recipes.h
  ${CMAKE_CURRENT_SOURCE_DIR}/Recipes.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/SynthExtension.h
  ${CMAKE_CURRENT_SOURCE_DIR}/SynthExtension.cpp
)
target_link_libraries(mp_audio PRIVATE mp_synth_data)
target_compile_definitions(mp_audio PUBLIC MP_SYNTH=1)
