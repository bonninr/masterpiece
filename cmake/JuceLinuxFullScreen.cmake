# Full screen on Linux, and the windows in front of it (#1842).
#
# JUCE makes the window as large as the screen and leaves the rest to the
# desktop. GNOME, Xfce and LXDE kept the title bar, and the bottom of the
# console was off the screen by its height. With this change the program asks
# for the desktop's own full screen (_NET_WM_STATE_FULLSCREEN): no title bar,
# and no panel in front. The desktop also puts the window back. A size asked
# for meanwhile would reach it before the title bar is there again, and the
# window would come back smaller (GNOME) or elsewhere (Metacity). Only a
# desktop without full screen of its own gets JUCE's sizes.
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
  # The tied windows go along when theirs is moved.
  set(move [=[
        const auto oldBounds = std::exchange (boundsForTransientWindows, physicalBounds);

        if (windowH == 0
]=])
  # A window about to be shown.
  set(show [=[
    void setVisible (bool shouldBeVisible) override
    {
]=])
  # Full screen on and off.
  set(kiosk [=[
    if (enableOrDisable)
        comp->setBounds (getDisplays().getDisplayForRect (comp->getScreenBounds())->logicalBounds.getSmallestIntegerContainer());
]=])
  foreach(part tie move show kiosk)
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

    // When full screen was last asked for or given back.
    std::optional<uint32> fullScreenAsked;

    // The desktop takes a few steps to get there.
    bool isFullScreenSettling() const
    {
        return fullScreenAsked.has_value() && Time::getMillisecondCounter() - *fullScreenAsked < 1000;
    }

    // Whether a window's list of states, or the desktop's list of what it can do, names full screen.
    static bool namesFullScreen (::Window window, const char* list)
    {
        auto* display = XWindowSystem::getInstance()->getDisplay();
        XWindowSystemUtilities::ScopedXLock xLock;
        const auto name   = XWindowSystemUtilities::Atoms::getCreating (display, list);
        const auto wanted = XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_STATE_FULLSCREEN");
        const XWindowSystemUtilities::GetXProperty prop (display, window, name, 0, 4096, false, XA_ATOM);

        if (! prop.success || prop.actualType != XA_ATOM || prop.actualFormat != 32 || prop.data == nullptr)
            return false;

        const auto* atoms = unalignedPointerCast<const ::Atom*> (prop.data);
        return std::find (atoms, atoms + prop.numItems, wanted) != atoms + prop.numItems;
    }

    // Asks the desktop for its own full screen, or gives it back. False when it has none.
    bool askForFullScreen (bool on)
    {
        if (windowH == 0 || parentWindow != 0)
            return false;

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

        auto* symbols = X11Symbols::getInstance();
        auto* display = XWindowSystem::getInstance()->getDisplay();
        const auto root = symbols->xRootWindow (display, symbols->xDefaultScreen (display));
        const auto offered = namesFullScreen (root, "_NET_SUPPORTED");

        if (offered)
        {
            fullScreenAsked = Time::getMillisecondCounter();

            XWindowSystemUtilities::ScopedXLock xLock;
            XEvent message{};
            message.xclient.type         = ClientMessage;
            message.xclient.window       = windowH;
            message.xclient.format       = 32;
            message.xclient.message_type = XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_STATE");
            message.xclient.data.l[0]    = on ? 1 : 0;
            message.xclient.data.l[1]    = (long) XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_STATE_FULLSCREEN");
            message.xclient.data.l[3]    = 1;

            symbols->xSendEvent (display, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &message);
        }

        if (! on)
            tieOthers();

        return offered;
    }
]=] contents "${contents}")

  # The steps to full screen and back are no move: the other windows stay.
  string(REPLACE "${move}" "${move}            || isFullScreenSettling()
" contents "${contents}")

  string(REPLACE "${show}" "${show}        // Full screen may have begun or ended since this window was made.
        if (shouldBeVisible)
            updateTransientFor();

" contents "${contents}")

  string(REPLACE "${kiosk}" [=[
    auto* peer = dynamic_cast<LinuxComponentPeer*> (comp->getPeer());

    // Still in the desktop's full screen, or on the way there.
    const auto isOn = peer != nullptr
                      && (peer->isFullScreenSettling() || LinuxComponentPeer::namesFullScreen (peer->getWindowHandle(), "_NET_WM_STATE"));

    if (peer == nullptr || ! peer->askForFullScreen (enableOrDisable))
    {
        if (enableOrDisable)
            comp->setBounds (getDisplays().getDisplayForRect (comp->getScreenBounds())->logicalBounds.getSmallestIntegerContainer());
    }
    else if (! enableOrDisable)
    {
        // The desktop ended it, and the window stays where it is now.
        if (! isOn)
            kioskComponentOriginalBounds = comp->getBounds();

        // The desktop puts the window back: the place is noted here and not asked for.
        const ScopedValueSetter<bool> scope { peer->inConfigureNotifyHandler, true };
        comp->setBounds (kioskComponentOriginalBounds);
    }
]=] contents "${contents}")

  file(WRITE "${source}" "${contents}")
endif()
