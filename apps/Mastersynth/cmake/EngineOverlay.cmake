# Live pipes in Masterpiece's voice engine, from the Mastersynth tree only.
#
# Masterpiece's VoiceEngine.cpp is read from its tree, five calls into
# src/live/LiveVoices are added to a copy in the build folder, and that copy
# is compiled into mp_sampler in place of the original. The Masterpiece tree
# is never written. An anchor Masterpiece no longer has stops the configure
# with its text, so a change upstream is seen at once.
set(_ve "${MS_MASTERPIECE_DIR}/src/mp_sampler/VoiceEngine.cpp")
file(READ "${_ve}" _src)

function(ms_engine_insert anchor text where)
  string(FIND "${_src}" "${anchor}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "Mastersynth: Masterpiece's VoiceEngine.cpp changed; anchor not found:\n${anchor}")
  endif()
  string(FIND "${_src}" "${anchor}" _last REVERSE)
  if(NOT _at EQUAL _last)
    message(FATAL_ERROR "Mastersynth: anchor found twice in VoiceEngine.cpp:\n${anchor}")
  endif()
  if(where STREQUAL "before")
    string(REPLACE "${anchor}" "${text}${anchor}" _src "${_src}")
  else()
    string(REPLACE "${anchor}" "${anchor}${text}" _src "${_src}")
  endif()
  set(_src "${_src}" PARENT_SCOPE)
endfunction()

# 1. The hooks' declarations.
ms_engine_insert("#include \"VoiceEngine.h\"" "\n#include \"LiveVoices.h\"" after)

# 2. Each slot a live voice may take, made with the engine's pool.
ms_engine_insert("  speaking_.assign(voices_.size(), SpeakingPipe{});"
  "\n  mastersynth::live::prepare(this, sampleRate, static_cast<int>(voices_.size()));" after)

# 3. A started voice: live when its pipe is one of the live organ's.
ms_engine_insert("  if (start.layer->independentRelease) holdRelease(v, noteId);"
  "  mastersynth::live::started(this, slot, v, start.pipe->pipeId, start.ratio, noteId);\n" before)

# 4. A live pipe let go speaks its own release.
ms_engine_insert("    if (v.pipeId != 0) pipeClosedAt_[v.pipeId] = framesRendered_;"
  "\n    if (mastersynth::live::released(this, static_cast<int>(&v - voices_.data()))) {\n      v.phase = VoicePhase::Release;\n      v.releasedAtBlock = blockCounter_;\n      return;\n    }" after)

# 5. A live voice renders from its synth, with the block's wind, tremulant,
#    levels and voicing exactly as the engine worked them out for a sample.
ms_engine_insert("  // Folded in once rather than applied per tap."
  "  if (mastersynth::live::isLive(this, static_cast<int>(voiceIndex))) {\n    if (!mastersynth::live::render(this, static_cast<int>(voiceIndex), out, numChannels, numFrames,\n                                   v.gain * wind.ampMul, windRatio, tremMoving, tremPhase, ampDepth, ampStep,\n                                   tremRatio, tremRatioStep))\n      v.phase = VoicePhase::Idle;\n    return;\n  }\n" before)

set(_copy "${CMAKE_BINARY_DIR}/overlay/VoiceEngine.cpp")
file(WRITE "${_copy}.new" "${_src}")
file(COPY_FILE "${_copy}.new" "${_copy}" ONLY_IF_DIFFERENT)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ve}")

# mp_sampler compiles the copy, and the live voices with it.
get_target_property(_sources mp_sampler SOURCES)
list(TRANSFORM _sources REPLACE "^.*VoiceEngine\\.cpp$" "${_copy}")
set_property(TARGET mp_sampler PROPERTY SOURCES ${_sources})
get_target_property(_sampler_dir mp_sampler SOURCE_DIR)
set_source_files_properties("${_copy}" TARGET_DIRECTORY mp_sampler PROPERTIES
  COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-ffp-contract=off>")
target_sources(mp_sampler PRIVATE "${CMAKE_SOURCE_DIR}/src/live/LiveVoices.cpp" "${CMAKE_SOURCE_DIR}/src/live/LiveVoices.h")
target_include_directories(mp_sampler PUBLIC "${CMAKE_SOURCE_DIR}/src/live" "${_sampler_dir}")
target_link_libraries(mp_sampler PUBLIC ms_synth)
