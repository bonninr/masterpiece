# The organ editor: edit mode on the console, and new organs. A part of the
# desktop program; nothing outside this folder needs it.
add_library(mp_editor STATIC
  EditLayer.cpp EditLayer.h
  EditPane.cpp EditPane.h
  EditSession.cpp EditSession.h
  Editor.cpp Editor.h
  Form.cpp Form.h
  InstallEditor.h
  Library.cpp Library.h
  OrganFile.cpp OrganFile.h)
target_compile_features(mp_editor PUBLIC cxx_std_20)
target_link_libraries(mp_editor PUBLIC mp_core mp_audio mp_ui juce::juce_gui_basics PRIVATE mp_composite)
