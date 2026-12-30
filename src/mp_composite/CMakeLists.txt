# The composite organ creator: one organ out of stops of several. A window of
# the desktop program; nothing outside this folder needs it.
function(_mp_part name)
  add_library(${name} STATIC ${ARGN})
  target_compile_features(${name} PUBLIC cxx_std_20)
endfunction()

_mp_part(mp_composite_doc doc/HwDocument.cpp doc/HwDocument.h doc/CompactFields.inc
                          source/SourceOrgan.cpp source/SourceOrgan.h)
target_link_libraries(mp_composite_doc PUBLIC mp_core pugixml::pugixml)

file(GLOB _masters CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/art/master/*.png
                                     ${CMAKE_CURRENT_SOURCE_DIR}/art/master/*.jpg
                                     ${CMAKE_CURRENT_SOURCE_DIR}/art/fonts/*.ttf)
foreach(_knob 01 03 06)
  list(APPEND _masters ${CMAKE_SOURCE_DIR}/resources/grandorgue/GOStock-drawstop${_knob}_off.png
                       ${CMAKE_SOURCE_DIR}/resources/grandorgue/GOStock-drawstop${_knob}_on.png)
endforeach()
juce_add_binary_data(mp_composite_art HEADER_NAME MasterArt.h NAMESPACE MasterArt SOURCES ${_masters})

_mp_part(mp_composite
  blend/Composite.cpp blend/Naming.cpp blend/Tuning.cpp blend/Choose.cpp blend/Sound.cpp blend/Measure.cpp
  console/Layout.cpp console/StockArt.cpp console/RenderedArt.cpp
  compile/Compiler.cpp compile/Recorded.cpp compile/Shelf.cpp compile/Bench.cpp)
target_link_libraries(mp_composite PUBLIC mp_composite_doc PRIVATE mp_archive mp_control mp_composite_art juce::juce_graphics)

_mp_part(mp_composite_window
  window/CompositeTool.cpp window/InstallComposite.h window/CompositeWindow.cpp window/Workshop.cpp
  window/Panes.cpp window/SoundPane.cpp window/BlendPane.cpp window/VoicePane.cpp)
target_include_directories(mp_composite_window PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(mp_composite_window PUBLIC mp_composite mp_audio mp_ui juce::juce_gui_basics)
