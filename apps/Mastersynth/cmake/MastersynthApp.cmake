# The Mastersynth program: Masterpiece's application source, read from the
# Masterpiece tree and changed in the build folder only (name, data folder,
# default organ and the synthetic voices), never in the tree itself.
set(_mp_app "${MS_MASTERPIECE_DIR}/apps/MasterpieceApp")
file(READ "${_mp_app}/Main.cpp" _main)

function(ms_replace anchor text)
  string(FIND "${_main}" "${anchor}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "Mastersynth: Masterpiece's Main.cpp changed; anchor not found:\n${anchor}")
  endif()
  string(REPLACE "${anchor}" "${text}" _main "${_main}")
  set(_main "${_main}" PARENT_SCOPE)
endfunction()

ms_replace("#include \"../../src/" "#include \"${MS_MASTERPIECE_DIR}/src/")
ms_replace("#include \"JackMidi.h\"" "#include \"JackMidi.h\"\n#include \"MastersynthHooks.h\"")
ms_replace("getApplicationName() override { return \"Masterpiece\"; }"
           "getApplicationName() override { return \"Mastersynth\"; }")
ms_replace("    quitWatch_ = std::make_unique<QuitWatch>();"
           "    mastersynth::beginSession();\n    quitWatch_ = std::make_unique<QuitWatch>();")
ms_replace("  void shutdown() override {\n"
           "  void shutdown() override {\n    mastersynth::endSession();\n")
ms_replace("std::cout << \"Masterpiece \" << MP_VERSION" "std::cout << \"Mastersynth \" << MP_VERSION")
ms_replace("\"masterpiece.previous.log\"" "\"mastersynth.previous.log\"")
ms_replace("\"masterpiece.log\"" "\"mastersynth.log\"")
ms_replace("\"Masterpiece \" MP_BUILD_LABEL \" log\"" "\"Mastersynth \" MP_BUILD_LABEL \" log\"")
ms_replace("\"Masterpiece \" MP_BUILD_LABEL \" - \" + name" "\"Mastersynth \" MP_BUILD_LABEL \" - \" + name")
ms_replace("DocumentWindow(\"Masterpiece \" MP_BUILD_LABEL," "DocumentWindow(\"Mastersynth \" MP_BUILD_LABEL,")
ms_replace("    // Nothing named on the command line: pick up where the player left off."
           "    odf = mastersynth::resolveOrgan(odf);\n    // Nothing named on the command line: pick up where the player left off.")
# A last organ that is a sample set opens the default in its place.
ms_replace("    if (odf != juce::File()) win_->editor().loadOrgan(odf, guiOnly);"
           "    {\n      auto previousLoaded = std::move(win_->onLoaded);\n      win_->onLoaded = [this, previousLoaded] {\n        mastersynth::attachSynth(*proc_);\n        if (previousLoaded) previousLoaded();\n      };\n    }\n    mastersynth::attachUi(win_->editor(), *proc_);\n    if (odf != juce::File() && mastersynth::gateOrgan(odf) == juce::File()) odf = mastersynth::defaultOrgan();\n    if (odf != juce::File()) win_->editor().loadOrgan(odf, guiOnly);")
file(WRITE "${CMAKE_BINARY_DIR}/MastersynthMain.cpp" "${_main}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_mp_app}/Main.cpp")

set(MS_VERSION "${PROJECT_VERSION}")
juce_add_gui_app(Mastersynth
  VERSION "${PROJECT_VERSION}"
  PRODUCT_NAME "Mastersynth"
  COMPANY_NAME "Mastersynth"
  BUNDLE_ID "org.mastersynth.player"
  ICON_BIG "${MS_MASTERPIECE_DIR}/packaging/masterpiece.png"
  BLUETOOTH_PERMISSION_ENABLED TRUE
  BLUETOOTH_PERMISSION_TEXT "Mastersynth uses Bluetooth to connect to Bluetooth MIDI keyboards and consoles.")
target_sources(Mastersynth PRIVATE
  "${CMAKE_BINARY_DIR}/MastersynthMain.cpp"
  "${_mp_app}/JackMidi.cpp" "${_mp_app}/ProfileTraining.cpp" "${_mp_app}/UsableDevices.cpp"
  app/MastersynthHooks.cpp app/MastersynthHooks.h
  app/OrganEditor.cpp app/OrganEditor.h
  app/SyntheticRoom.cpp app/SyntheticRoom.h
  src/organ/StopTypes.cpp src/organ/StopTypes.h src/organ/SynthOrgan.cpp src/organ/SynthOrgan.h)
target_include_directories(Mastersynth PRIVATE "${_mp_app}" app src/organ "${MS_MASTERPIECE_DIR}/src")
target_compile_features(Mastersynth PRIVATE cxx_std_20)
target_compile_definitions(Mastersynth PRIVATE MP_VERSION="${PROJECT_VERSION}"
  MP_BUILD_LABEL="synth ${PROJECT_VERSION}"
  MS_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(Mastersynth PRIVATE
  ms_synth mp_audio mp_ui mp_control mp_core mp_sampler mp_dsp
  juce::juce_gui_basics juce::juce_audio_utils juce::juce_audio_devices)
# The organ sources, stop types and fitted pipes, next to the program.
add_custom_command(TARGET Mastersynth POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data" "$<TARGET_FILE_DIR:Mastersynth>/data")
