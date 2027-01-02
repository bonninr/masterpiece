// Full screen on Linux (#1842). The program asks for the desktop's own full
// screen, and while it lasts the dialogs, the alerts and the windows kept on
// top are tied to the console: a desktop shows only those in front of a
// full-screen window. The desktop alone sizes the console and puts it back.
// JUCE does none of it by itself (cmake/JuceLinuxFullScreen.cmake).
#if defined(__linux__) && !defined(__ANDROID__) && defined(MP_TEST_HAS_AUDIO)

#include <functional>
#include <vector>

#include "MpTest.h"

#define JUCE_GUI_BASICS_INCLUDE_XHEADERS 1
#include <juce_gui_basics/juce_gui_basics.h>

namespace juce::detail {
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages);
}

using mp::test::Category;

namespace {
// The part a desktop has in full screen, on a second connection to the
// screen: it offers full screen, hears the request on the root window, and
// gives the window its size and its state.
struct Desk {
  Desk() : display(x->xOpenDisplay(nullptr)) {
    if (display == nullptr) return;
    x->xSelectInput(display, root(), SubstructureNotifyMask);
    x->xSync(display, False);
  }
  ~Desk() {
    if (display == nullptr) return;
    x->xDeleteProperty(display, root(), atom("_NET_SUPPORTED"));
    x->xCloseDisplay(display);
  }

  // A real one is running: this test would play it a second time.
  bool taken() const { return property(root(), atom("_NET_SUPPORTING_WM_CHECK"), XA_WINDOW) != 0; }

  void offerFullScreen(bool on) const {
    set(root(), "_NET_SUPPORTED", {atom(on ? "_NET_WM_STATE_FULLSCREEN" : "_NET_WM_STATE")});
  }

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

  enum class State { Plain, Maximised, FullScreen };
  void mark(const juce::Component& window, State state) const {
    if (state == State::Maximised)
      set(handle(window), "_NET_WM_STATE", {atom("_NET_WM_STATE_MAXIMIZED_HORZ"), atom("_NET_WM_STATE_MAXIMIZED_VERT")});
    else
      set(handle(window), "_NET_WM_STATE",
          {atom(state == State::FullScreen ? "_NET_WM_STATE_FULLSCREEN" : "_NET_WM_STATE_FOCUSED")});
  }
  void place(const juce::Component& window, juce::Rectangle<int> r) const {
    x->xMoveResizeWindow(display, handle(window), r.getX(), r.getY(), (unsigned)r.getWidth(), (unsigned)r.getHeight());
    x->xSync(display, False);
  }
  // Where the X server has the window now.
  juce::Rectangle<int> placeOf(const juce::Component& window) const {
    sync();
    return askPlace(display, handle(window));
  }

  // The window this one is tied to, or 0.
  ::Window tiedTo(const juce::Component& window) const {
    sync();
    return (::Window)property(handle(window), XA_WM_TRANSIENT_FOR, XA_WINDOW);
  }
  bool isDialog(const juce::Component& window) const {
    sync();
    return property(handle(window), atom("_NET_WM_WINDOW_TYPE"), XA_ATOM) == atom("_NET_WM_WINDOW_TYPE_DIALOG");
  }

  // The program's waiting events, for as long as the answer is not there. They
  // are fetched here too: a test before this one may have ended JUCE and begun
  // it again with its windows' events outside the message loop.
  bool comes(const std::function<bool()>& there, int ms = 3000) const {
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32)ms;
    while (!there()) {
      if (juce::Time::getMillisecondCounter() > end) return false;
      if (!juce::detail::dispatchNextMessageOnSystemQueue(true)) juce::Thread::sleep(2);
      sync();
    }
    return true;
  }

  // JUCE knows the names of the states that were there as it began, and a
  // screen without a desktop has none. For as long as this lives it has them.
  struct StateNames {
    explicit StateNames(const Desk& d)
        : list(names().windowState, d.atom("_NET_WM_STATE")),
          wide(names().windowStateMaximisedHorz, d.atom("_NET_WM_STATE_MAXIMIZED_HORZ")),
          high(names().windowStateMaximisedVert, d.atom("_NET_WM_STATE_MAXIMIZED_VERT")) {}
    static juce::XWindowSystemUtilities::Atoms& names() {
      return const_cast<juce::XWindowSystemUtilities::Atoms&>(juce::XWindowSystem::getInstance()->getAtoms());
    }
    const juce::ScopedValueSetter<Atom> list, wide, high;
  };

  static ::Window handle(const juce::Component& window) {
    auto* peer = window.getPeer();
    return peer != nullptr ? (::Window) reinterpret_cast<juce::pointer_sized_uint>(peer->getNativeHandle()) : 0;
  }

  bool open() const { return display != nullptr; }

private:
  Atom atom(const char* name) const { return x->xInternAtom(display, name, False); }
  ::Window root() const { return x->xRootWindow(display, x->xDefaultScreen(display)); }
  juce::Rectangle<int> askPlace(::Display* on, ::Window window) const {
    ::Window rootOf = 0;
    int px = 0, py = 0;
    unsigned w = 0, h = 0, border = 0, depth = 0;
    x->xGetGeometry(on, window, &rootOf, &px, &py, &w, &h, &border, &depth);
    return {px, py, (int)w, (int)h};
  }
  // Everything the program has sent is at the X server, and its answers here.
  // The program's side asks a question: JUCE serves the events that come with
  // an answer, and those that come with XSync only after its next question.
  void sync() const {
    (void)askPlace(juce::XWindowSystem::getInstance()->getDisplay(), root());
    x->xSync(display, False);
  }
  void set(::Window window, const char* list, const std::vector<Atom>& names) const {
    x->xChangeProperty(display, window, atom(list), XA_ATOM, 32, PropModeReplace,
                       reinterpret_cast<const unsigned char*>(names.data()), (int)names.size());
    x->xSync(display, False);
  }
  unsigned long property(::Window window, Atom name, Atom type) const {
    juce::XWindowSystemUtilities::GetXProperty prop(display, window, name, 0, 1, false, type);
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
    Framed(const juce::String& name, juce::Rectangle<int> place) : DocumentWindow(name, juce::Colours::black, allButtons) {
      setUsingNativeTitleBar(true);
      setResizable(true, false);
      setBounds(place);
    }
  };

  void run() override {
    juce::MessageManager::getInstance();
    if (juce::SystemStats::getEnvironmentVariable("DISPLAY", {}).isEmpty()) return;
    const auto* primary = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    const Desk desk;
    if (primary == nullptr || !desk.open() || desk.taken()) return;
    const auto screen = primary->logicalBounds.getSmallestIntegerContainer();
    auto& desktop = juce::Desktop::getInstance();

    const juce::Rectangle<int> before(120, 90, 500, 320), settingsAt(200, 140, 300, 200);
    Framed console("Console", before), page("Right jamb", before), floating("Combinations", before),
        settings("Settings", settingsAt);
    juce::DialogWindow dialog("Loading", juce::Colours::black, true, true);
    dialog.setUsingNativeTitleBar(true);
    floating.setAlwaysOnTop(true);
    settings.setAssociatedComponent(&console);
    for (juce::Component* w : {(juce::Component*)&console, (juce::Component*)&page, (juce::Component*)&floating,
                               (juce::Component*)&settings, (juce::Component*)&dialog})
      w->setVisible(true);

    const auto tied = [&](const juce::Component& w) {
      return desk.tiedTo(w) == Desk::handle(console) && desk.isDialog(w);
    };
    const auto free = [&](const juce::Component& w) { return desk.tiedTo(w) == 0 && !desk.isDialog(w); };
    MP_CHECK(tied(settings), "a window tied to the console is a dialog to the desktop");
    MP_CHECK(free(console) && free(page) && free(floating) && free(dialog), "the others are windows of their own");

    // A desktop without full screen: the window gets the size of the screen.
    desk.offerFullScreen(false);
    (void)desk.fullScreenAsked(console);
    desktop.setKioskModeComponent(&console, false);
    MP_CHECK(desk.fullScreenAsked(console) == -1, "a desktop without full screen is not asked for it");
    MP_CHECK(desk.placeOf(console) == screen, "the window has the size of the screen");
    desktop.setKioskModeComponent(nullptr, false);
    MP_CHECK(desk.placeOf(console) == before && console.getBounds() == before, "and its own size back");

    // One with full screen of its own.
    desk.offerFullScreen(true);
    desktop.setKioskModeComponent(&console, false);
    MP_CHECK(desk.fullScreenAsked(console) == 1, "the desktop is asked for its full screen");
    MP_CHECK(desk.placeOf(console) == before, "and sizes the window by itself");
    MP_CHECK(tied(floating) && tied(dialog) && tied(settings), "what belongs in front of the console is tied to it");
    MP_CHECK(free(page) && free(console), "a page in a window of its own is not");
    desk.mark(console, Desk::State::FullScreen);
    desk.place(console, screen);
    MP_CHECK(desk.comes([&] { return console.getBounds() == screen; }), "the console fills the screen");
    {
      juce::AlertWindow alert("The organ is locked", "Its samples play in Hauptwerk alone.", juce::MessageBoxIconType::InfoIcon);
      alert.setVisible(true);
      MP_CHECK(tied(alert), "an alert opened meanwhile");
      Framed recorder("Recorder", before);
      recorder.setAlwaysOnTop(true);
      recorder.setVisible(true);
      MP_CHECK(tied(recorder), "and a window on top opened meanwhile");
    }

    desktop.setKioskModeComponent(nullptr, false);
    MP_CHECK(desk.fullScreenAsked(console) == 0, "full screen is given back");
    MP_CHECK(desk.placeOf(console) == screen, "and the desktop puts the window back by itself");
    MP_CHECK(free(floating) && free(dialog), "the windows are let go");
    MP_CHECK(tied(settings), "the one tied for good stays so");
    // The desktop does it in two steps, the second one a move alone, and may take its time.
    desk.mark(console, Desk::State::Plain);
    desk.place(console, before.withPosition(0, 0));
    MP_CHECK(desk.comes([&] { return console.getBounds() == before.withPosition(0, 0); }), "the size first");
    juce::Thread::sleep(1050);
    desk.place(console, before);
    MP_CHECK(desk.comes([&] { return console.getBounds() == before; }), "then the place");
    MP_CHECK(desk.placeOf(settings) == settingsAt, "the window beside it has not moved");
    const auto own = before.translated(30, 20);
    desk.place(console, own);
    MP_CHECK(desk.comes([&] { return console.getBounds() == own; }), "a move after that");
    MP_CHECK(desk.placeOf(settings) == settingsAt.translated(30, 20), "takes the window along");

    // Maximised before full screen: for the next start the program saves that
    // and the place the window has otherwise, right after full screen too.
    {
      const Desk::StateNames names(desk);
      const auto saved = [&] { return console.getWindowStateAsString(); };
      const auto large = screen.withTrimmedTop(20);
      desk.mark(console, Desk::State::Maximised);
      desk.place(console, large);
      MP_CHECK(desk.comes([&] { return console.getBounds() == large; }), "the window is maximised");
      MP_CHECK(saved().startsWith("fs " + own.toString()), "and saved so, with its own place");
      desktop.setKioskModeComponent(&console, false);
      desk.mark(console, Desk::State::FullScreen);
      desk.place(console, screen);
      MP_CHECK(desk.comes([&] { return console.getBounds() == screen; }), "full screen from there");
      desktop.setKioskModeComponent(nullptr, false);
      MP_CHECK(console.getBounds() == large, "the maximised window is back");
      MP_CHECK(saved().startsWith("fs " + own.toString()), "and saved as before");
      // Openbox gives it the size of the screen first, and marks it as maximised last.
      const auto step = screen.translated(0, 19);
      desk.mark(console, Desk::State::Plain);
      desk.place(console, step);
      MP_CHECK(desk.comes([&] { return console.getBounds() == step; }), "a step on the way back");
      MP_CHECK(saved().startsWith("fs " + own.toString()), "is no place of its own");
      desk.mark(console, Desk::State::Maximised);
      desk.place(console, large);
      MP_CHECK(desk.comes([&] { return console.getBounds() == large; }), "the desktop has put it back");
      MP_CHECK(saved().startsWith("fs " + own.toString()), "and it is saved as before full screen");
      desk.mark(console, Desk::State::Plain);
      desk.place(console, own);
      MP_CHECK(desk.comes([&] { return console.getBounds() == own; }), "no longer maximised");
      MP_CHECK(saved().startsWith(own.toString()), "it is saved at its own place alone");
    }

    // The desktop ends full screen by itself: the window stays where it put it.
    desktop.setKioskModeComponent(&console, false);
    desk.mark(console, Desk::State::FullScreen);
    desk.place(console, screen);
    MP_CHECK(desk.comes([&] { return console.getBounds() == screen; }), "full screen again");
    const juce::Rectangle<int> half(0, 0, 640, 480);
    desk.mark(console, Desk::State::Plain);
    desk.place(console, half);
    MP_CHECK(desk.comes([&] { return console.getBounds() == half; }), "the desktop takes it out");
    desktop.setKioskModeComponent(nullptr, false);
    MP_CHECK(desk.placeOf(console) == half && console.getBounds() == half, "the window stays there");
  }
};
static LinuxFullScreenTest g_linuxFullScreen;

#endif
