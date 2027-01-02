# A click where one of the program's windows lies over another, on Linux
# (#1639). JUCE refuses a click on a window wherever another window that its
# own list has further to the front covers the same point. That list always
# has a window opened from the console above it, and a minimised window still
# in its place. A desktop such as Xfce shows the console in front of them, and
# there the stops over the hidden window took no click or touch.
#
# With this change the desktop's own order decides, from the root window's
# _NET_CLIENT_LIST_STACKING, and a minimised window covers nothing. A window
# the desktop does not list, such as a menu, keeps its place in JUCE's list,
# as does every window on a desktop that gives no order.
#
# The change is made once; run again, the script changes nothing.
set(source "${SOURCE_DIR}/modules/juce_gui_basics/native/juce_Windowing_linux.cpp")
file(READ "${source}" contents)

set(marker "coveredOnlyInList")
if(NOT contents MATCHES "${marker}")
  set(test "if (peer->contains (globalToLocal (*peer, localToGlobal (*this, localPos.toFloat())).roundToInt(), true))")
  set(head "    bool contains (Point<int> localPos, bool trueIfInAChildWindow) const override")
  string(FIND "${contents}" "${test}" at_test)
  string(FIND "${contents}" "${head}" at_head)
  if(at_test EQUAL -1 OR at_head EQUAL -1)
    message(FATAL_ERROR "The Linux window order change does not fit ${source}")
  endif()
  string(REPLACE "${test}"
         "if (peer->contains (globalToLocal (*peer, localToGlobal (*this, localPos.toFloat())).roundToInt(), true)
                    && ! coveredOnlyInList (*peer))"
         contents "${contents}")
  string(REPLACE "${head}" [=[
    // Whether `other`, further to the front in the list of desktop components, is minimised or
    // below this window on the screen.
    bool coveredOnlyInList (const LinuxComponentPeer& other) const
    {
        if (other.isMinimised())
            return true;

        auto* symbols = X11Symbols::getInstance();
        auto* display = XWindowSystem::getInstance()->getDisplay();

        XWindowSystemUtilities::ScopedXLock xLock;
        const auto atom = XWindowSystemUtilities::Atoms::getIfExists (display, "_NET_CLIENT_LIST_STACKING");

        if (atom == None)
            return false;

        const auto root = symbols->xRootWindow (display, symbols->xDefaultScreen (display));
        XWindowSystemUtilities::GetXProperty prop (display, root, atom, 0, 4096, false, XA_WINDOW);

        if (! prop.success || prop.actualType != XA_WINDOW || prop.actualFormat != 32 || prop.data == nullptr)
            return false;

        // Bottom to top.
        const auto* windows = reinterpret_cast<const ::Window*> (prop.data);
        long mine = -1, theirs = -1;

        for (long i = 0; i < (long) prop.numItems; ++i)
        {
            if (windows[i] == windowH)        mine = i;
            if (windows[i] == other.windowH)  theirs = i;
        }

        return mine >= 0 && theirs >= 0 && theirs < mine;
    }

    bool contains (Point<int> localPos, bool trueIfInAChildWindow) const override]=]
         contents "${contents}")
  file(WRITE "${source}" "${contents}")
endif()
