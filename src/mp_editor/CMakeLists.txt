# The organ editor: edit mode on the console, and new organs. A part of the
# desktop program; nothing outside this folder needs it.
file(GLOB _masters CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/console/art/master/*.png
                                     ${CMAKE_CURRENT_SOURCE_DIR}/console/art/master/*.jpg
                                     ${CMAKE_CURRENT_SOURCE_DIR}/console/art/fonts/*.ttf)
foreach(_knob 01 06)
  list(APPEND _masters ${CMAKE_SOURCE_DIR}/resources/grandorgue/GOStock-drawstop${_knob}_off.png
                       ${CMAKE_SOURCE_DIR}/resources/grandorgue/GOStock-drawstop${_knob}_on.png)
endforeach()
juce_add_binary_data(mp_editor_art HEADER_NAME MasterArt.h NAMESPACE MasterArt SOURCES ${_masters})

add_library(mp_editor STATIC
  Builder.cpp Builder.h
  Catalogue.cpp Catalogue.h
  Chooser.cpp Chooser.h
  EditLayer.cpp EditLayer.h
  EditPane.cpp EditPane.h
  EditSession.cpp EditSession.h
  Editor.cpp Editor.h
  Form.cpp Form.h
  Harmonics.h
  InstallEditor.h
  Layouts.cpp Layouts.h
  Library.cpp Library.h
  Offers.cpp Offers.h
  OrganFile.cpp OrganFile.h
  console/Layout.cpp console/Layout.h
  console/Naming.cpp console/Naming.h
  console/RenderedArt.cpp console/RenderedArt.h)
target_compile_features(mp_editor PUBLIC cxx_std_20)
target_link_libraries(mp_editor PUBLIC mp_core mp_audio mp_ui juce::juce_gui_basics PRIVATE mp_editor_art)
