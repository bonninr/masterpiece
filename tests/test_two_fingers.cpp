// Two fingers at once on what a player touches: each has a press of its own.
// Two keys of a drawn manual, Set held with one finger while another presses a
// piston, two swell shoes. And what a finger holds is let go when its page
// turns, its window closes or an organ loads.
//
// A machine without a touch screen has two pointers all the same, the mouse
// and a pen, and the system reports them as it reports fingers.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/Console.h"
#include "../src/mp_ui/Panels.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/Ui.h"

#include <array>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::SmallOrgan;
using Source = juce::MouseInputSource::InputSourceType;

// The mouse, 0, and a pen, 1, on a window.
class Pointers {
public:
  explicit Pointers(juce::Component& window) : window_(&window) {
    window.setAlwaysOnTop(true);
    window.setVisible(true);
    window.addToDesktop(0);
    // The first report only makes a pointer known.
    for (const int which : {0, 1})
      for (int i = 0; i < 2; ++i) send(which, {1, 1}, false);
  }
  ~Pointers() {
    // Lifted, whatever the test did: the next test finds them up.
    juce::Component spare;
    if (window_ == nullptr) {
      spare.setBounds(0, 0, 10, 10);
      spare.setVisible(true);
      spare.addToDesktop(0);
      window_ = &spare;
    }
    for (const int which : {0, 1})
      if (down_[static_cast<size_t>(which)]) send(which, {1, 1}, false);
    window_->removeFromDesktop();
  }
  // Whether a pointer at `at` is on `c`: not without a screen, nor behind
  // another window.
  bool reach(const juce::Component& c, juce::Point<int> at) {
    for (const int which : {0, 1}) {
      send(which, at, false);
      bool there = false;
      for (const auto& s : juce::Desktop::getInstance().getMouseSources())
        there = there || (s.getType() == type(which) && s.getComponentUnderMouse() == &c);
      if (!there) return false;
    }
    return true;
  }
  void press(int which, juce::Point<int> at) {
    send(which, at, false);
    send(which, at, true);
  }
  void move(int which, juce::Point<int> at) { send(which, at, true); }
  void lift(int which, juce::Point<int> at) { send(which, at, false); }

private:
  static Source type(int which) { return which == 0 ? Source::mouse : Source::pen; }
  void send(int which, juce::Point<int> at, bool down) {
    down_[static_cast<size_t>(which)] = down;
    if (window_ == nullptr) return;
    if (auto* peer = window_->getPeer())
      peer->handleMouseEvent(type(which), at.toFloat(),
                             down ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys(),
                             1.0f, 0.0f, juce::Time::currentTimeMillis());
  }
  juce::Component::SafePointer<juce::Component> window_;
  std::array<bool, 2> down_{};
};

// Two fingers on a drawn console: the pointers, or straight to the console
// where no pointer reaches a window.
class Fingers {
public:
  explicit Fingers(mp::ui::ConsoleView& console) : console_(console), pointers_(console) {
    real_ = pointers_.reach(console, {5, 5});
    if (!real_) std::puts("        no pointer reaches this window: the console is pressed directly");
  }
  void press(int finger, juce::Point<int> at) {
    if (real_) pointers_.press(finger, at);
    else console_.pressAt(at, true, finger);
  }
  void move(int finger, juce::Point<int> at) {
    if (real_) pointers_.move(finger, at);
    else console_.dragTo(at, finger);
  }
  void lift(int finger, juce::Point<int> at) {
    if (real_) pointers_.lift(finger, at);
    else console_.releaseAt(at, finger);
  }

private:
  mp::ui::ConsoleView& console_;
  Pointers pointers_;
  bool real_ = false;
};

juce::String list(const char* type, const juce::String& rows) {
  return "<ObjectList ObjectType=\"" + juce::String(type) + "\">" + rows + "</ObjectList>";
}

// A console of two pages. On the first two stops, two buttons, two shoes and
// three keys of the manual; on the second a stop.
constexpr int kStopA = 1301, kStopB = 1302, kSet = 1303, kButton = 1304, kElsewhere = 1305;
constexpr int kShoeA = 9, kShoeB = 10;
const juce::Point<int> kAtA{30, 30}, kAtB{80, 30}, kAtSet{130, 30}, kAtButton{180, 30};
const juce::Point<int> kAtShoeA{230, 60}, kAtShoeB{280, 60};
const juce::Point<int> kAt40{16, 180}, kAt42{36, 180}, kAt44{56, 180};

class DrawnConsole {
public:
  explicit DrawnConsole(int uniqueId)
      : organ("mp-two-fingers", 1, uniqueId, false, switches(),
              list("DisplayPage", "<DisplayPage><PageID>1</PageID><Name>Console</Name></DisplayPage>"
                                  "<DisplayPage><PageID>2</PageID><Name>Jamb</Name></DisplayPage>") +
                  list("ImageSet", picture(10, 40, 40) + picture(11, 12, 60) + picture(12, 40, 100)) +
                  list("ImageSetInstance", place(20, 10, 1, 10, 10) + place(21, 10, 1, 60, 10) + place(22, 10, 1, 110, 10) +
                                               place(23, 10, 1, 160, 10) + place(24, 10, 2, 10, 10) +
                                               place(30, 12, 1, 210, 10) + place(31, 12, 1, 260, 10) +
                                               place(40, 11, 1, 10, 150) + place(42, 11, 1, 30, 150) +
                                               place(44, 11, 1, 50, 150)) +
                  list("KeyboardKey", key(40) + key(42) + key(44)) +
                  list("ContinuousControl", shoe(kShoeA, 30) + shoe(kShoeB, 31))) {}

  SmallOrgan organ;

private:
  static juce::String drawn(int id, int instance, bool latching) {
    juce::String s;
    s << "<Switch><SwitchID>" << id << "</SwitchID><Name>W" << id << "</Name><Latching>" << (latching ? "Y" : "N")
      << "</Latching><Disp_ImageSetInstanceID>" << instance
      << "</Disp_ImageSetInstanceID><Disp_ImageSetIndexEngaged>2</Disp_ImageSetIndexEngaged>"
      << "<Disp_ImageSetIndexDisengaged>1</Disp_ImageSetIndexDisengaged></Switch>";
    return s;
  }
  static juce::String switches() {
    return drawn(kStopA, 20, true) + drawn(kStopB, 21, true) + drawn(kSet, 22, false) + drawn(kButton, 23, false) +
           drawn(kElsewhere, 24, true) + drawn(1340, 40, false) + drawn(1342, 42, false) + drawn(1344, 44, false);
  }
  static juce::String key(int note) {
    return "<KeyboardKey><KeyboardID>701</KeyboardID><SwitchID>" + juce::String(1300 + note) +
           "</SwitchID><NormalMIDINoteNumber>" + juce::String(note) + "</NormalMIDINoteNumber></KeyboardKey>";
  }
  static juce::String picture(int id, int w, int h) {
    juce::String s;
    s << "<ImageSet><ImageSetID>" << id << "</ImageSetID><Name>P" << id
      << "</Name><InstallationPackageID>1</InstallationPackageID><ImageWidthPixels>" << w
      << "</ImageWidthPixels><ImageHeightPixels>" << h << "</ImageHeightPixels></ImageSet>";
    return s;
  }
  static juce::String place(int id, int set, int page, int x, int y) {
    juce::String s;
    s << "<ImageSetInstance><ImageSetInstanceID>" << id << "</ImageSetInstanceID><Name>I" << id << "</Name><ImageSetID>"
      << set << "</ImageSetID><DefaultImageIndexWithinSet>1</DefaultImageIndexWithinSet><DisplayPageID>" << page
      << "</DisplayPageID><ScreenLayerNumber>5</ScreenLayerNumber><LeftXPosPixels>" << x << "</LeftXPosPixels><TopYPosPixels>"
      << y << "</TopYPosPixels></ImageSetInstance>";
    return s;
  }
  static juce::String shoe(int id, int instance) {
    juce::String s;
    s << "<ContinuousControl><ControlID>" << id << "</ControlID><Name>Shoe " << id << "</Name><ImageSetInstanceID>"
      << instance << "</ImageSetInstanceID></ContinuousControl>";
    return s;
  }
};

std::unique_ptr<mp::ui::ConsoleView> showConsole(mp::MasterpieceProcessor& proc) {
  auto console = std::make_unique<mp::ui::ConsoleView>(proc);
  console->setSize(400, 300);
  console->setTouchInput(false);
  return console;
}

class ConsoleFingersTest final : public mp::test::Test {
public:
  ConsoleFingersTest() : Test("functional.ui.two-fingers.console", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    DrawnConsole drawn(7163);
    Hands hands(drawn.organ.odf);
    auto& proc = hands.proc;
    const auto console = showConsole(proc);
    MP_CHECK(console->pageCount() == 2, "the console has two pages");
    Fingers f(*console);
    const auto down = [&](int note) {
      hands.run(2);
      return proc.keyDownOnKeyboard(701, note);
    };
    const auto on = [&](int id) {
      hands.run(1);
      return proc.shownSwitchEngaged(id);
    };

    // Two keys, let go in either order.
    for (const int first : {0, 1}) {
      const std::string which = first == 0 ? "the first finger up first: " : "the second finger up first: ";
      const juce::Point<int> at[2] = {kAt40, kAt44};
      const int note[2] = {40, 44};
      f.press(0, kAt40);
      f.press(1, kAt44);
      MP_CHECK(down(40) && down(44), which + "both keys are down");
      f.lift(first, at[first]);
      MP_CHECK(!down(note[first]), which + "its key is up");
      MP_CHECK(down(note[1 - first]), which + "the other stays down");
      f.lift(1 - first, at[1 - first]);
      MP_CHECK(!down(40) && !down(44), which + "both are up");
    }
    // One of them slides along the manual.
    f.press(0, kAt40);
    f.press(1, kAt44);
    f.move(0, kAt42);
    MP_CHECK(!down(40) && down(42) && down(44), "a finger that slides to the next key leaves the other's alone");
    f.lift(0, kAt42);
    f.lift(1, kAt44);
    MP_CHECK(!down(42) && !down(44), "and both are up again");
    // Both on one key.
    f.press(0, kAt40);
    f.press(1, kAt40);
    f.lift(0, kAt40);
    MP_CHECK(down(40), "a key under two fingers stays down with the second");
    f.lift(1, kAt40);
    MP_CHECK(!down(40), "and comes up with it");
    MP_CHECK(hands.silent(), "nothing sounds on");

    // Set held, and a piston pressed beside it.
    f.press(0, kAtSet);
    f.press(1, kAtButton);
    MP_CHECK(on(kSet) && on(kButton), "both buttons are in");
    f.lift(1, kAtButton);
    MP_CHECK(on(kSet) && !on(kButton), "the second finger lets its own go");
    f.lift(0, kAtSet);
    MP_CHECK(!on(kSet), "and the first finger lets Set go");

    // Two shoes.
    proc.setContinuousControl(kShoeA, 64);
    proc.setContinuousControl(kShoeB, 64);
    f.press(0, kAtShoeA);
    f.press(1, kAtShoeB);
    f.move(0, kAtShoeA - juce::Point<int>(0, 20));
    MP_CHECK(proc.continuousControlValue(kShoeA) == 84, "the first shoe follows its finger: " +
                                                            std::to_string(proc.continuousControlValue(kShoeA)));
    MP_CHECK(proc.continuousControlValue(kShoeB) == 64, "the second stands still: " +
                                                            std::to_string(proc.continuousControlValue(kShoeB)));
    f.move(1, kAtShoeB + juce::Point<int>(0, 30));
    MP_CHECK(proc.continuousControlValue(kShoeA) == 84 && proc.continuousControlValue(kShoeB) == 34,
             "the second shoe follows its own: " + std::to_string(proc.continuousControlValue(kShoeA)) + " and " +
                 std::to_string(proc.continuousControlValue(kShoeB)));
    f.lift(0, kAtShoeA);
    f.move(1, kAtShoeB);
    MP_CHECK(proc.continuousControlValue(kShoeB) == 64, "also once the first is gone");
    f.lift(1, kAtShoeB);

    // Two stops, one retired and one drawn, under fingers that tremble.
    proc.setSwitchEngaged(kStopA, true);
    hands.run(1);
    f.press(0, kAtA);
    hands.run(1);
    f.press(1, kAtB);
    hands.run(1);
    f.move(0, kAtA + juce::Point<int>(1, 1));
    hands.run(1);
    f.move(1, kAtB + juce::Point<int>(1, 1));
    f.lift(0, kAtA);
    f.lift(1, kAtB);
    MP_CHECK(!on(kStopA) && on(kStopB), "one stop goes in and the other comes out");

    // On a touch screen they change as the fingers lift.
    console->setTouchInput(true);
    f.press(0, kAtA);
    f.press(1, kAtB);
    MP_CHECK(!on(kStopA) && on(kStopB), "nothing changes yet");
    f.lift(0, kAtA);
    f.lift(1, kAtB);
    MP_CHECK(on(kStopA) && !on(kStopB), "both change as the fingers lift");
    // A screen that reports one finger as two.
    f.press(0, kAtA);
    f.press(1, kAtA + juce::Point<int>(4, 0));
    f.lift(0, kAtA);
    hands.run(1);
    f.lift(1, kAtA + juce::Point<int>(4, 0));
    MP_CHECK(!on(kStopA), "one finger reported as two changes the stop once");
  }
};
ConsoleFingersTest g_consoleFingers;

// What a finger holds on a drawn console, and the console goes.
class ConsoleGoesTest final : public mp::test::Test {
public:
  ConsoleGoesTest() : Test("functional.ui.two-fingers.console-goes", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    DrawnConsole drawn(7164);
    Hands hands(drawn.organ.odf);
    auto& proc = hands.proc;
    const auto held = [&] {
      hands.run(2);
      return std::string(proc.keyDownOnKeyboard(701, 40) ? " key" : "") + (proc.shownSwitchEngaged(kSet) ? " button" : "");
    };
    {
      const auto console = showConsole(proc);
      Fingers f(*console);
      f.press(0, kAt40);
      f.press(1, kAtSet);
      MP_CHECK(held() == " key button", "a key and a button are held:" + held());
      console->setPage(1);
      MP_CHECK(held() == " button", "the page turned: the key goes with it, the button waits for its finger:" + held());
      f.lift(0, kAt40);
      f.lift(1, kAtSet);
      MP_CHECK(held().empty(), "both fingers up, nothing is held:" + held());
    }
    {
      // A page window closed.
      auto console = showConsole(proc);
      auto f = std::make_unique<Fingers>(*console);
      f->press(0, kAt40);
      f->press(1, kAtSet);
      MP_CHECK(held() == " key button", "held again:" + held());
      console.reset();
      MP_CHECK(held().empty(), "the console closed under the fingers lets go:" + held());
    }
    {
      // An organ about to load: the one before stays when it cannot be opened.
      const auto console = showConsole(proc);
      Fingers f(*console);
      f.press(0, kAt40);
      f.press(1, kAtSet);
      MP_CHECK(held() == " key button", "and again:" + held());
      console->freeze();
      MP_CHECK(held().empty(), "the console put away for a load lets go:" + held());
      f.lift(0, kAt40);
      f.lift(1, kAtSet);
      MP_CHECK(held().empty(), "and the fingers lift from nothing:" + held());
    }
    MP_CHECK(hands.silent(), "nothing sounds on");
  }
};
ConsoleGoesTest g_consoleGoes;

// Where the cell of the element with this name is drawn, in the panel's view.
struct Cells {
  mp::ui::PanelView& view;
  const mp::MasterpieceProcessor& proc;
  juce::Component* of(const std::string& name) const {
    int i = 0;
    for (const auto& s : mp::ui::panelSections(proc))
      for (const auto& e : s.elements) {
        if (e.name == name) return view.cellForTest(i);
        ++i;
      }
    return nullptr;
  }
  juce::Point<int> at(const std::string& name) const {
    auto* c = of(name);
    MP_CHECK(c != nullptr, "the panel shows " + name);
    return view.getLocalPoint(c, c->getLocalBounds().getCentre());
  }
};

// The panel's stops, and a piston whose button stays in until it is let go.
class PanelFingersTest final : public mp::test::Test {
public:
  PanelFingersTest() : Test("functional.ui.two-fingers.panel", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    constexpr int kPiston = 1310;
    SmallOrgan organ("mp-two-fingers-panel", 3, 7165, false,
                     "<Switch><SwitchID>1310</SwitchID><Name>General 1</Name><Latching>Y</Latching></Switch>",
                     list("Combination", "<Combination><CombinationID>1</CombinationID><Name>General 1</Name>"
                                         "<CombinationTypeCode>2</CombinationTypeCode><ActivatingSwitchID>1310"
                                         "</ActivatingSwitchID><AllowsCapture>Y</AllowsCapture></Combination>"));
    Hands hands(organ.odf);
    auto& proc = hands.proc;
    mp::ui::PanelView view(proc, 0, {});
    view.setSize(1000, 500);
    const Cells cells{view, proc};
    Pointers pointers(view);
    const auto in = [&] {
      hands.run(1);
      return proc.shownSwitchEngaged(kPiston);
    };
    if (!pointers.reach(*cells.of("S901"), cells.at("S901"))) {
      std::puts("        no pointer reaches this window: the panel is left out");
      return;
    }

    // One finger retires stops across the panel while another draws one.
    const auto drawn = [&] {
      hands.run(1);
      std::string out;
      for (const int s : {901, 902, 903})
        if (proc.stopEngaged(s)) out += " " + std::to_string(s);
      return out;
    };
    proc.setStopEngaged(903, false);
    MP_CHECK(drawn() == " 901 902", "two of the three stops are drawn:" + drawn());
    pointers.press(0, cells.at("S901"));
    hands.run(1);
    pointers.press(1, cells.at("S903"));
    hands.run(1);
    pointers.move(0, cells.at("S902"));
    pointers.lift(0, cells.at("S902"));
    pointers.lift(1, cells.at("S903"));
    MP_CHECK(drawn() == " 903", "the first finger retires what it passes, the second draws its own:" + drawn());

    // The panel laid out anew under a finger, and put away for a load.
    pointers.press(0, cells.at("General 1"));
    MP_CHECK(in(), "the piston is held in");
    view.rebuild();
    MP_CHECK(!in(), "laid out anew, the panel lets it go");
    pointers.lift(0, {1, 1});
    pointers.press(0, cells.at("General 1"));
    MP_CHECK(in(), "pressed again, it is in");
    view.letGo();
    MP_CHECK(!in(), "before a load the panel lets it go");
    pointers.lift(0, cells.at("General 1"));
    MP_CHECK(!in(), "and the finger lifts from nothing");
  }
};
PanelFingersTest g_panelFingers;

// The stop list beside the console.
class StopListFingersTest final : public mp::test::Test {
public:
  StopListFingersTest() : Test("functional.ui.two-fingers.stop-list", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    SmallOrgan organ("mp-two-fingers-list", 5, 7166);
    Hands hands(organ.odf);
    auto& proc = hands.proc;
    const auto drawn = [&] {
      hands.run(1);
      std::string out;
      for (int s = 901; s <= 905; ++s)
        if (proc.stopEngaged(s)) out += " " + std::to_string(s);
      return out;
    };
    mp::ui::StopJamb jamb(proc);
    jamb.setSize(400, 600);
    MP_CHECK(jamb.stopCount() == 5, "the list holds the five stops");
    Pointers pointers(jamb);
    const auto at = [&](int i) { return jamb.stopButtonAt(i)->getBounds().getCentre(); };
    if (!pointers.reach(*jamb.stopButtonAt(0), at(0))) {
      std::puts("        no pointer reaches this window: the list is left out");
      return;
    }
    for (const int s : {904, 905}) proc.setStopEngaged(s, false);
    hands.run(1);
    jamb.refresh();
    MP_CHECK(drawn() == " 901 902 903", "three of the five stops are drawn:" + drawn());
    // The first finger retires the stops it passes, from the top; the second
    // draws two at the foot.
    pointers.press(0, at(0));
    pointers.move(0, at(1));
    pointers.press(1, at(3));
    pointers.move(1, at(4));
    pointers.move(0, at(2));
    pointers.lift(1, at(4));
    pointers.lift(0, at(2));
    MP_CHECK(drawn() == " 904 905", "each finger sets the stops it passes its own way:" + drawn());
  }
};
StopListFingersTest g_stopListFingers;

// The voicing page's row of pipes: a second finger, or a palm, drew a line
// from one to the other, over the value of every pipe between them.
class VoicingDeskFingersTest final : public mp::test::Test {
public:
  VoicingDeskFingersTest() : Test("functional.ui.two-fingers.voicing-desk", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    SmallOrgan organ("mp-two-fingers-desk", 1, 7167);
    Hands hands(organ.odf);
    mp::ui::VoicingPanel panel(hands.proc);
    panel.setSize(1100, 760);
    const auto pipes = [](const juce::Component& c) {
      std::vector<juce::Slider*> out;
      for (auto* child : c.getChildren())
        if (auto* s = dynamic_cast<juce::Slider*>(child)) out.push_back(s);
      return out;
    };
    const std::function<juce::Component*(juce::Component&)> find = [&](juce::Component& c) -> juce::Component* {
      if (pipes(c).size() == 24) return &c;
      for (auto* child : c.getChildren())
        if (auto* found = find(*child)) return found;
      return nullptr;
    };
    juce::Component* desk = find(panel);
    MP_CHECK(desk != nullptr, "the page shows the rank's 24 pipes");
    const auto faders = pipes(*desk);
    const auto at = [&](int pipe, double share) {
      const auto b = faders[static_cast<size_t>(pipe)]->getBounds();
      return panel.getLocalPoint(desk, juce::Point<int>(b.getCentreX(), b.getY() + juce::roundToInt(share * b.getHeight())));
    };
    Pointers pointers(panel);
    if (!pointers.reach(*desk, at(1, 0.2)) || !pointers.reach(*desk, at(20, 0.8))) {
      std::puts("        no pointer reaches this window: the row of pipes is left out");
      return;
    }
    pointers.press(0, at(1, 0.2));
    pointers.press(1, at(20, 0.8));
    pointers.move(0, at(1, 0.25));
    pointers.lift(1, at(20, 0.8));
    pointers.lift(0, at(1, 0.25));
    MP_CHECK(faders[1]->getValue() > 0.0, "the pipe under the first finger is set: " + std::to_string(faders[1]->getValue()));
    int moved = 0;
    for (size_t i = 2; i < 20; ++i)
      if (faders[i]->getValue() != 0.0) ++moved;
    MP_CHECK(moved == 0, "the pipes between the fingers keep their value, " + std::to_string(moved) + " of 18 changed");
  }
};
VoicingDeskFingersTest g_voicingDeskFingers;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
