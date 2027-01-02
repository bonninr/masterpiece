# Full screen on Linux, and the windows in front of it (#1842).
#
# JUCE makes the window as large as the screen and leaves the rest to the
# desktop. GNOME, Xfce and LXDE kept the title bar, and the bottom of the
# console was off the screen by its height. With this change the program asks
# for the desktop's own full screen (_NET_WM_STATE_FULLSCREEN): no title bar,
# and no panel in front.
#
# A desktop keeps a full-screen window in front of every other window, those
# kept on top included, except the windows tied to it (WM_TRANSIENT_FOR). So
# while a window is full screen, the dialogs, the alerts and the windows kept
# on top are tied to it. A tied window also calls itself a dialog
# (_NET_WM_WINDOW_TYPE): MATE and Metacity lift only dialogs in front of a
# full-screen window.
#
# The change is made once; run again, the script changes nothing.
set(source "${SOURCE_DIR}/modules/juce_gui_basics/native/juce_Windowing_linux.cpp")
file(READ "${source}" contents)

if(NOT contents MATCHES "askForFullScreen")
  # Where a window is tied to the one it belongs to.
  set(tie [=[
            return 0;
        });

        XWindowSystem::getInstance()->setTransientFor (windowH, transientParent);
    }
]=])
  # A window about to be shown.
  set(show [=[
    void setVisible (bool shouldBeVisible) override
    {
]=])
  # Full screen on and off.
  set(kiosk [=[
        comp->setBounds (getDisplays().getDisplayForRect (comp->getScreenBounds())->logicalBounds.getSmallestIntegerContainer());
]=])
  foreach(part tie show kiosk)
    string(FIND "${contents}" "${${part}}" at)
    string(FIND "${contents}" "${${part}}" last REVERSE)
    if(at EQUAL -1 OR NOT at EQUAL last)
      message(FATAL_ERROR "The Linux full screen change (${part}) does not fit ${source}")
    endif()
  endforeach()

  string(REPLACE "${tie}" [=[
            // Tied to the full-screen window, if there is one, to stay in front of it.
            if ((getStyleFlags() & windowIsTemporary) == 0
                && (isAlwaysOnTop || dynamic_cast<DialogWindow*> (&component) != nullptr
                                  || dynamic_cast<AlertWindow*> (&component) != nullptr))
                if (auto* fullScreenComponent = Desktop::getInstance().getKioskModeComponent())
                    if (auto* other = dynamic_cast<LinuxComponentPeer*> (fullScreenComponent->getPeer());
                        other != nullptr && other != this && other->parentWindow == 0)
                        return other->windowH;

            return 0;
        });

        XWindowSystem::getInstance()->setTransientFor (windowH, transientParent);

        // A tied window is a dialog to the desktop.
        if ((getStyleFlags() & windowIsTemporary) == 0 && isTied != (transientParent != 0))
        {
            isTied = ! isTied;

            auto* display = XWindowSystem::getInstance()->getDisplay();
            XWindowSystemUtilities::ScopedXLock xLock;
            const auto type = XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_WINDOW_TYPE");
            const auto kind = XWindowSystemUtilities::Atoms::getCreating (display, isTied ? "_NET_WM_WINDOW_TYPE_DIALOG"
                                                                                          : "_NET_WM_WINDOW_TYPE_NORMAL");
            X11Symbols::getInstance()->xChangeProperty (display, windowH, type, XA_ATOM, 32, PropModeReplace,
                                                        reinterpret_cast<const unsigned char*> (&kind), 1);
        }
    }

    bool isTied = false;

    // The desktop's own full screen, on or off.
    void askForFullScreen (bool on)
    {
        if (windowH == 0 || parentWindow != 0)
            return;

        const auto tieOthers = [this]
        {
            for (int i = 0; i < getNumPeers(); ++i)
                if (auto* other = dynamic_cast<LinuxComponentPeer*> (getPeer (i)))
                    if (other != this)
                        other->updateTransientFor();
        };

        // The other windows stay in front all the way: tied before, and let go after.
        if (on)
            tieOthers();

        {
            auto* symbols = X11Symbols::getInstance();
            auto* display = XWindowSystem::getInstance()->getDisplay();
            XWindowSystemUtilities::ScopedXLock xLock;

            XEvent message{};
            message.xclient.type         = ClientMessage;
            message.xclient.window       = windowH;
            message.xclient.format       = 32;
            message.xclient.message_type = XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_STATE");
            message.xclient.data.l[0]    = on ? 1 : 0;
            message.xclient.data.l[1]    = (long) XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_STATE_FULLSCREEN");
            message.xclient.data.l[3]    = 1;

            symbols->xSendEvent (display, symbols->xRootWindow (display, symbols->xDefaultScreen (display)), False,
                                 SubstructureRedirectMask | SubstructureNotifyMask, &message);
        }

        if (! on)
            tieOthers();
    }
]=] contents "${contents}")

  string(REPLACE "${show}" "${show}        // Full screen may have begun or ended since this window was made.
        if (shouldBeVisible)
            updateTransientFor();

" contents "${contents}")

  string(REPLACE "${kiosk}" "${kiosk}
    if (auto* peer = dynamic_cast<LinuxComponentPeer*> (comp->getPeer()))
        peer->askForFullScreen (enableOrDisable);
" contents "${contents}")

  file(WRITE "${source}" "${contents}")
endif()
