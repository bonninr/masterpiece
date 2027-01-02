// Full screen on Linux (#1842). The program asks for the desktop's own full
// screen, and while it lasts the dialogs, the alerts and the windows kept on
// top are tied to the console: a desktop shows only those in front of a
// full-screen window. JUCE does neither by itself
// (cmake/JuceLinuxFullScreen.cmake).
#if defined(__linux__) && !defined(__ANDROID__) && defined(MP_TEST_HAS_AUDIO)

#include "MpTest.h"

#define JUCE_GUI_BASICS_INCLUDE_XHEADERS 1
#include <juce_gui_basics/juce_gui_basics.h>

using mp::test::Category;

namespace {
// A second connection to the screen. It hears what the program asks of the
// root window, as the desktop does.
struct Ear {
  Ear() : display(x->xOpenDisplay(nullptr)) {
    if (display == nullptr) return;
    x->xSelectInput(display, x->xRootWindow(display, x->xDefaultScreen(display)), SubstructureNotifyMask);
    x->xSync(display, False);
  }
  ~Ear() {
    if (display != nullptr) x->xCloseDisplay(display);
  }

  Atom atom(const char* name) const { return x->xInternAtom(display, name, False); }

  // The last request about full screen for this window since the one before:
  // 1 on, 0 off, -1 none.
  int fullScreenAsked(const juce::Component& window) const {
    sync();
    int asked = -1;
    while (x->xPending(display) > 0) {
      XEvent event;
      x->xNextEvent(display, &event);
      if (event.type == ClientMessage && event.xclient.window == handle(window) &&
          event.xclient.message_type == atom("_NET_WM_STATE") &&
          (Atom)event.xclient.data.l[1] == atom("_NET_WM_STATE_FULLSCREEN"))
        asked = (int)event.xclient.data.l[0];
    }
    return asked;
  }

  // The window this one is tied to, or 0.
  ::Window tiedTo(const juce::Component& window) const { return (::Window)property(window, XA_WM_TRANSIENT_FOR, XA_WINDOW); }
  bool isDialog(const juce::Component& window) const {
    return property(window, atom("_NET_WM_WINDOW_TYPE"), XA_ATOM) == atom("_NET_WM_WINDOW_TYPE_DIALOG");
  }

  static ::Window handle(const juce::Component& window) {
    auto* peer = window.getPeer();
    return peer != nullptr ? (::Window) reinterpret_cast<juce::pointer_sized_uint>(peer->getNativeHandle()) : 0;
  }

private:
  // Everything the program has sent is at the X server, and its answers here.
  void sync() const {
    x->xSync(juce::XWindowSystem::getInstance()->getDisplay(), False);
    x->xSync(display, False);
  }
  unsigned long property(const juce::Component& window, Atom name, Atom type) const {
    sync();
    juce::XWindowSystemUtilities::GetXProperty prop(display, handle(window), name, 0, 1, false, type);
    return prop.success && prop.numItems > 0 && prop.data != nullptr ? *reinterpret_cast<const unsigned long*>(prop.data) : 0;
  }

  juce::X11Symbols* x = juce::X11Symbols::getInstance();
  ::Display* display;
};
}  // namespace

class LinuxFullScreenTest final : public mp::test::Test {
public:
  LinuxFullScreenTest() : Test("functional.ui.linux-full-screen", Category::Functional) {}

  struct Framed : juce::DocumentWindow {
    explicit Framed(const juce::String& name) : DocumentWindow(name, juce::Colours::black, allButtons) {
      setUsingNativeTitleBar(true);
      setResizable(true, false);
      setBounds(120, 90, 500, 320);
    }
  };

  void run() override {
    juce::MessageManager::getInstance();
    if (juce::SystemStats::getEnvironmentVariable("DISPLAY", {}).isEmpty() ||
        juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() == nullptr)
      return;
    const Ear ear;
    auto& desktop = juce::Desktop::getInstance();

    Framed console("Console"), page("Right jamb"), floating("Combinations"), settings("Settings");
    juce::DialogWindow dialog("Loading", juce::Colours::black, true, true);
    dialog.setUsingNativeTitleBar(true);
    floating.setAlwaysOnTop(true);
    settings.setAssociatedComponent(&console);
    for (juce::Component* w : {(juce::Component*)&console, (juce::Component*)&page, (juce::Component*)&floating,
                               (juce::Component*)&settings, (juce::Component*)&dialog})
      w->setVisible(true);
    const auto before = console.getBounds();

    const auto tied = [&](const juce::Component& w) {
      return ear.tiedTo(w) == Ear::handle(console) && ear.isDialog(w);
    };
    const auto free = [&](const juce::Component& w) { return ear.tiedTo(w) == 0 && !ear.isDialog(w); };
    MP_CHECK(tied(settings), "a window tied to the console is a dialog to the desktop");
    MP_CHECK(free(console) && free(page) && free(floating) && free(dialog), "the others are windows of their own");
    (void)ear.fullScreenAsked(console);

    desktop.setKioskModeComponent(&console, false);
    MP_CHECK(ear.fullScreenAsked(console) == 1, "the desktop is asked for its own full screen");
    MP_CHECK(tied(floating) && tied(dialog) && tied(settings), "what belongs in front of the console is tied to it");
    MP_CHECK(free(page) && free(console), "a page in a window of its own is not");
    {
      juce::AlertWindow alert("The organ is locked", "Its samples play in Hauptwerk alone.", juce::MessageBoxIconType::InfoIcon);
      alert.setVisible(true);
      MP_CHECK(tied(alert), "an alert opened meanwhile");
      Framed recorder("Recorder");
      recorder.setAlwaysOnTop(true);
      recorder.setVisible(true);
      MP_CHECK(tied(recorder), "and a window on top opened meanwhile");
    }

    desktop.setKioskModeComponent(nullptr, false);
    MP_CHECK(ear.fullScreenAsked(console) == 0, "full screen is given back");
    MP_CHECK(free(floating) && free(dialog), "the windows are let go");
    MP_CHECK(tied(settings), "the one tied for good stays so");
    MP_CHECK(console.getBounds() == before, "and the console is back where it was");
  }
};
static LinuxFullScreenTest g_linuxFullScreen;

#endif
