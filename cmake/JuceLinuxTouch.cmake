# The first tap after a window comes to the front, on a Linux touch screen
# (#1639). The desktop sends each touch twice: as a touch, and as a movement of
# the mouse marked as made from it. JUCE handles both. When a window has just
# come to the front, JUCE asks the desktop which mouse buttons are down at the
# next movement, and a finger already on the screen counts as the left button.
# The tap then pressed a stop twice, by mouse and by touch, and left it as it was.
#
# With this change a movement made from a touch is left out; the touch itself
# follows and does the work. A real mouse is not marked and keeps its movements.
#
# The change is made once; run again, the script changes nothing.
set(source "${SOURCE_DIR}/modules/juce_gui_basics/native/juce_XWindowSystem_linux.cpp")
file(READ "${source}" contents)

if(NOT contents MATCHES "XIPointerEmulated")
  set(head "    const Point eventPos { deviceEvent.event_x, deviceEvent.event_y };")
  string(FIND "${contents}" "${head}" at_head)
  if(at_head EQUAL -1)
    message(FATAL_ERROR "The Linux touch change does not fit ${source}")
  endif()
  string(REPLACE "${head}" "    // A movement made from a touch, which arrives as a touch of its own.
    if (eventType == XI_Motion && (deviceEvent.flags & XIPointerEmulated) != 0)
        return;

${head}" contents "${contents}")
  file(WRITE "${source}" "${contents}")
endif()
