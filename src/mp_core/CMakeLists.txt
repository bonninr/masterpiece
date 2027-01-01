add_library(mp_core STATIC
  OrganModel.h
  OdfLoader.h OdfLoader.cpp
  GrandOrgueImport.h GrandOrgueImport.cpp
  CodmCompiler.h CodmCompiler.cpp
  Temperament.h Temperament.cpp
  Perspectives.h Perspectives.cpp
  LoadPlan.h
  ObjectLabels.h ObjectLabels.cpp
  Footage.h Footage.cpp
  DivisionGround.h DivisionGround.cpp
  OrganEdits.h OrganEdits.cpp
  OrganStructure.h OrganStructure.cpp
  OwnScale.h OwnScale.cpp
  PathCase.h PathCase.cpp
  SparseLoading.h SparseLoading.cpp
  TremulantShape.h TremulantShape.cpp
  TestSound.h TestSound.cpp
)
target_include_directories(mp_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(mp_core PUBLIC cxx_std_20)
target_link_libraries(mp_core PUBLIC pugixml::pugixml mp_jorgan)
if(TARGET juce::juce_core)
  target_link_libraries(mp_core PUBLIC juce::juce_core juce::juce_data_structures juce::juce_audio_basics juce::juce_audio_formats)
  # GrandOrgue definitions saved gzip-compressed (#1572).
  target_compile_definitions(mp_core PRIVATE MP_CORE_GZIP=1)
endif()
