# A window placed while the computer has no screen: the monitor unplugged, or
# a remote or test session without one. JUCE centres a window on the main
# screen, takes for granted that there is one, and the program ended there,
# for instance as an organ finished loading.
#
# With this change such a window is placed as on a screen of 1280 by 720, and
# is put in reach again when it is next opened.
#
# The change is made once; run again, the script changes nothing.
function(without_screen file line replacement)
  set(source "${SOURCE_DIR}/modules/juce_gui_basics/${file}")
  file(READ "${source}" contents)
  string(FIND "${contents}" "${replacement}" done)
  if(NOT done EQUAL -1)
    return()
  endif()
  string(FIND "${contents}" "${line}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "The change for no screen does not fit ${source}")
  endif()
  string(REPLACE "${line}" "${replacement}" contents "${contents}")
  file(WRITE "${source}" "${contents}")
endfunction()

without_screen(detail/juce_ComponentHelpers.h
"        return Desktop::getInstance().getDisplays().getPrimaryDisplay()->userBounds.toNearestInt();"
"        if (const auto* screen = Desktop::getInstance().getDisplays().getPrimaryDisplay())
            return screen->userBounds.toNearestInt();

        return { 0, 0, 1280, 720 };")

without_screen(components/juce_Component.cpp
"    return Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds())->userBounds.toNearestInt();"
"    if (const auto* screen = Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds()))
        return screen->userBounds.toNearestInt();

    return { 0, 0, 1280, 720 };")
