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
  # Whether the window is maximised: asked with each step it takes.
  set(state [=[
        fullScreen = XWindowSystem::getInstance()->isFullScreen (windowH);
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
  foreach(part tie move state show kiosk)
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

    // On the way to full screen or back: when the window last took a step, and how it was before.
    bool isGoing = false, wasMaximised = false;
    std::optional<uint32> lastStep;
    Rectangle<int> boundsBeforeFullScreen;

    // A step on that way is no move: the other windows stay. The way ends at the old place, or with a
    // step that comes a second after the last one.
    bool isFullScreenStep()
    {
        if (! isGoing)
            return false;

        const auto now    = Time::getMillisecondCounter();
        const auto isBack = physicalBounds == boundsBeforeFullScreen;
        const auto isStep = isBack || ! lastStep.has_value() || now - *lastStep < 1000;

        lastStep = now;
        isGoing  = isStep && ! isBack;
        return isStep;
    }

    // Openbox takes a maximised window back in steps: it has the size of the screen at first, and is
    // marked as maximised last. Until then it counts as maximised: its own size is another one.
    Rectangle<int> sizeOfFirstStep;

    bool isMaximisedNow()
    {
        const auto isMarked = XWindowSystem::getInstance()->isFullScreen (windowH);

        if (isMarked || physicalBounds.withZeroOrigin() != sizeOfFirstStep)
            sizeOfFirstStep = {};

        return isMarked || ! sizeOfFirstStep.isEmpty();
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

    // Whether the desktop has full screen of its own for this window.
    bool isFullScreenOffered() const
    {
        if (windowH == 0 || parentWindow != 0)
            return false;

        auto* symbols = X11Symbols::getInstance();
        auto* display = XWindowSystem::getInstance()->getDisplay();
        return namesFullScreen (symbols->xRootWindow (display, symbols->xDefaultScreen (display)), "_NET_SUPPORTED");
    }

    // Asks the desktop for its full screen, or gives it back. The desktop sizes the window and puts it
    // back, and the place it goes back to is noted here alone.
    void askForFullScreen (bool on, Rectangle<int>& boundsToReturnTo)
    {
        // The desktop has ended it already: the window stays where it is now.
        const auto isOver = ! on && lastStep.has_value() && ! namesFullScreen (windowH, "_NET_WM_STATE");
        sizeOfFirstStep = {};

        if (on)
        {
            boundsBeforeFullScreen = physicalBounds;
            wasMaximised = fullScreen;
        }
        else
        {
            // Noted with its state, which JUCE calls fullScreen: the place of a maximised window is not
            // the one it has otherwise.
            if (! isOver)
            {
                if (wasMaximised)
                    sizeOfFirstStep = physicalBounds.withZeroOrigin();

                const ScopedValueSetter<bool> scope { inConfigureNotifyHandler, true };
                forceSetBoundsPhysical (boundsBeforeFullScreen, wasMaximised);
            }

            boundsToReturnTo = component.getBounds();
        }

        isGoing = ! isOver;
        lastStep.reset();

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

    // The other windows are tied to this one, or let go: each finds out by itself.
    void updateOtherWindows()
    {
        for (int i = 0; i < getNumPeers(); ++i)
            if (auto* other = dynamic_cast<LinuxComponentPeer*> (getPeer (i)))
                if (other != this)
                    other->updateTransientFor();
    }
]=] contents "${contents}")

  # The steps to full screen and back are no move: the other windows stay.
  string(REPLACE "${move}" "${move}            || isFullScreenStep()
" contents "${contents}")

  string(REPLACE "${state}" "        fullScreen = isMaximisedNow();
" contents "${contents}")

  string(REPLACE "${show}" "${show}        // Full screen may have begun or ended since this window was made.
        if (shouldBeVisible)
            updateTransientFor();

" contents "${contents}")

  string(REPLACE "${kiosk}" [=[
    auto* peer = dynamic_cast<LinuxComponentPeer*> (comp->getPeer());

    // The other windows stay in front all the way: tied before, and let go after.
    if (enableOrDisable && peer != nullptr)
        peer->updateOtherWindows();

    if (peer != nullptr && peer->isFullScreenOffered())
        peer->askForFullScreen (enableOrDisable, kioskComponentOriginalBounds);
    else if (enableOrDisable)
        comp->setBounds (getDisplays().getDisplayForRect (comp->getScreenBounds())->logicalBounds.getSmallestIntegerContainer());

    if (! enableOrDisable && peer != nullptr)
        peer->updateOtherWindows();
]=] contents "${contents}")

  # The experiment: 2 sends no size along with the request, 5 marks the window before it is shown.
  set(first [=[
        setMinimised (false);

        if (fullScreen != shouldBeFullScreen)
        {
            const auto usingNativeTitleBar = ((getStyleFlags() & windowHasTitleBar) != 0);
]=])
  string(FIND "${contents}" "${first}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "first does not fit")
  endif()
  string(REPLACE "${first}" [=[
        const auto ways = SystemStats::getEnvironmentVariable ("MP_START", {});

        if (ways.containsChar ('5') && shouldBeFullScreen)
        {
            auto* symbols = X11Symbols::getInstance();
            auto* display = XWindowSystem::getInstance()->getDisplay();
            XWindowSystemUtilities::ScopedXLock xLock;
            XWindowAttributes attributes;

            if (symbols->xGetWindowAttributes (display, windowH, &attributes) && attributes.map_state == IsUnmapped)
            {
                const ::Atom marks[] { XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_STATE_MAXIMIZED_HORZ"),
                                       XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_STATE_MAXIMIZED_VERT") };
                symbols->xChangeProperty (display, windowH, XWindowSystemUtilities::Atoms::getCreating (display, "_NET_WM_STATE"),
                                          XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char*> (marks), 2);
                Logger::writeToLog ("start: marked before it is shown");
            }
        }

        setMinimised (false);

        if (fullScreen != shouldBeFullScreen)
        {
            const auto usingNativeTitleBar = ((getStyleFlags() & windowHasTitleBar) != 0);
            const ScopedValueSetter<bool> scope { inConfigureNotifyHandler, inConfigureNotifyHandler || (ways.containsChar ('2') && usingNativeTitleBar && shouldBeFullScreen) };
]=] contents "${contents}")
  file(WRITE "${source}" "${contents}")
endif()
