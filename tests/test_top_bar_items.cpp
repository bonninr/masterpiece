// The top bar arranged by the player (View > Arrange top bar): the controls
// after the menus in any order, taken off, or joined by others. As the
// program comes the bar is laid out as it always was. Every control a bar
// holds has its place inside the window, on one row or two. Dragging moves,
// removes and adds; the bar is kept in the general settings. With MP_SHOTS
// set, pictures of it.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Ui.h"

#include <cstdlib>

using mp::test::Category;

namespace {
using Keys = std::vector<std::string>;

juce::String joined(const Keys& keys) {
  juce::StringArray a;
  for (const auto& k : keys) a.add(k);
  return a.joinIntoString(",");
}
} // namespace

class TopBarItemsTest final : public mp::test::Test {
public:
  TopBarItemsTest() : Test("functional.ui.top-bar-items", Category::Functional) {}

  void text() {
    using namespace mp::ui;
    const auto standard = standardTopBar();
    MP_CHECK(joined(standard) == "volume,set,frame,tuning,save,panic", "the standard bar");
    MP_CHECK(writeTopBar(standard).empty(), "the standard bar writes nothing");
    MP_CHECK(readTopBar("") == standard, "nothing written reads as the standard bar");
    MP_CHECK(writeTopBar({}) == "none" && readTopBar("none").empty(), "a bar with no control is kept");
    const Keys own{"panic", "space", "record", "space", "volume"};
    MP_CHECK(readTopBar(writeTopBar(own)) == own, "a bar of the player's own reads back");
    MP_CHECK(joined(readTopBar("panic,unheard,panic, volume")) == "panic,volume",
             "an unknown control and a second copy are dropped");
    MP_CHECK(readTopBar("unheard") == standard, "a bar of unknown controls alone is the standard one");

    MP_CHECK(joined(placeInTopBar({"a", "b", "c"}, "a", 0, 2)) == "b,a,c", "moved to the right");
    MP_CHECK(joined(placeInTopBar({"a", "b", "c"}, "c", 2, 0)) == "c,a,b", "moved to the left");
    MP_CHECK(joined(placeInTopBar({"a", "b"}, "a", 0, 0)) == "a,b", "put back where it was");
    MP_CHECK(joined(placeInTopBar({"a", "b"}, "c", -1, 9)) == "a,b,c", "added past the end");
    MP_CHECK(joined(placeInTopBar({"a", "b"}, "b", -1, 0)) == "a,b", "one already there is not added twice");
    MP_CHECK(joined(placeInTopBar({"space", "a"}, "space", -1, 2)) == "space,a,space", "a space is");
  }

  void layout() {
    using namespace mp::ui;
    std::array<int, kMenuCount> menus{};
    menus.fill(48);
    // The standard bar asked for by name is the band nobody asked about.
    for (const bool mobile : {false, true})
      for (const int width : {1600, 1280, 1008, 700, 420}) {
        std::vector<TopBarItem> items;
        for (const auto& k : standardTopBar()) items.push_back({k, 0});
        juce::Rectangle<int> a(0, 0, width, 500), b = a;
        const auto one = layoutTopBand(a, menus, mobile), two = layoutTopBand(b, menus, mobile, &items);
        MP_CHECK(a == b && one.bar == two.bar && one.setter == two.setter && one.stepPrev == two.stepPrev &&
                     one.stepFrame == two.stepFrame && one.stepNext == two.stepNext && one.tuning == two.tuning &&
                     one.save == two.save && one.panic == two.panic,
                 "the standard bar is today's at " + std::to_string(width));
        MP_CHECK(one.panic.getRight() == width, "panic closes the row at " + std::to_string(width));
      }
    // Every control at once, and none of the standard ones.
    Keys all = topBarCatalogue();
    all.push_back(kTopBarSpace);
    const std::vector<Keys> bars{all, {"record", "midi"}, {"space", "panic"}, {"panic", "space", "volume"}, {}};
    for (const auto& keys : bars)
      for (const int width : {1920, 1280, 1008, 640}) {
        std::vector<TopBarItem> items;
        for (const auto& k : keys) items.push_back({k, 0});
        juce::Rectangle<int> area(0, 0, width, 500);
        const auto band = layoutTopBand(area, menus, false, &items);
        const auto where = joined(keys).toStdString() + " at " + std::to_string(width);
        MP_CHECK(area.getY() == (band.stacked ? 2 : 1) * kTopBandHeight, where + ": the height of its rows");
        MP_CHECK(band.items.size() == keys.size(), where + ": a place for each");
        for (size_t i = 0; i < band.items.size(); ++i) {
          const auto& r = band.items[i];
          MP_CHECK(r.getWidth() > 0 && r.getX() >= 0 && r.getRight() <= width && r.getBottom() <= area.getY(),
                   where + ": " + keys[i] + " inside the window");
          for (size_t j = i + 1; j < band.items.size(); ++j)
            MP_CHECK(!r.intersects(band.items[j]), where + ": " + keys[i] + " and " + keys[j] + " apart");
          for (const auto& m : band.menus)
            MP_CHECK(!r.intersects(m), where + ": " + keys[i] + " clear of the menus");
        }
      }
    // A space pushes what follows it to the end of the row.
    juce::Rectangle<int> area(0, 0, 1280, 500);
    const std::vector<TopBarItem> pushed{{"record", 0}, {"space", 0}, {"panic", 0}};
    const auto band = layoutTopBand(area, menus, false, &pushed);
    MP_CHECK(band.items[2].getRight() == 1280 && band.items[0].getX() == band.menus.back().getRight(),
             "a space keeps the two at the ends of the row");
  }

  static juce::Point<int> middle(juce::Rectangle<int> r) { return r.getCentre(); }

  static void picture(juce::Component& c, const char* name) {
    const char* dir = std::getenv("MP_SHOTS");
    if (dir == nullptr) return;
    const juce::File out(juce::String::fromUTF8(dir));
    out.createDirectory();
    juce::FileOutputStream s(out.getChildFile(name));
    s.setPosition(0);
    s.truncate();
    juce::PNGImageFormat().writeImageToStream(c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f), s);
  }

  void run() override {
    juce::MessageManager::getInstance();
    text();
    layout();

    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const juce::File global = proc.globalSettingsFile();
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    proc.setTopBar({});
    proc.setShowPlayerBar(false);  // open, it takes Set and the frame off this bar
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    {
      mp::ui::MasterpieceEditor editor(proc);
      editor.setSize(1280, 700);
      picture(editor, "top-bar-standard.png");
      MP_CHECK(editor.topBarEditor() == nullptr, "not being arranged");
      editor.chooseViewItemForTest(31);
      auto* view = editor.topBarEditor();
      MP_CHECK(view != nullptr, "View > Arrange top bar opens the arranging view");
      if (view == nullptr) return;
      MP_CHECK(view->getY() == 0 && view->getWidth() == editor.getWidth() &&
                   view->getHeight() > mp::ui::kTopBandHeight,
               "over the bar, with the other controls under it");
      MP_CHECK(view->chipBounds("fullscreen").isEmpty(), "no Full screen where the window cannot do it");
      MP_CHECK(view->chipBounds("panic").isEmpty(), "a control in the bar is not among the others");

      const auto dragged = [&](juce::Point<int> from, juce::Point<int> to) {
        view->grab(from);
        view->drag(from + juce::Point<int>(8, 0));
        view->drag(to);
        view->drop(to);
      };
      const auto endOfBar = juce::Point<int>(editor.getWidth() - 2, 10);

      // In from below, to the end of the bar.
      dragged(middle(view->chipBounds("record")), endOfBar);
      MP_CHECK(proc.topBar() == "volume,set,frame,tuning,save,panic,record", "Record dragged in: " + proc.topBar());
      auto* record = editor.topBarExtras().find("record");
      MP_CHECK(record != nullptr && record->getRight() <= editor.getWidth() && record->getWidth() > 0,
               "Record is in the bar");
      // A press alone adds too.
      const auto light = middle(view->chipBounds("midi"));
      view->grab(light);
      view->drop(light);
      MP_CHECK(proc.topBar() == "volume,set,frame,tuning,save,panic,record,midi", "the MIDI light added: " + proc.topBar());
      // Moved along the bar: the light before Record.
      auto* midi = editor.topBarExtras().find("midi");
      MP_CHECK(midi != nullptr, "the light is in the bar");
      if (midi == nullptr || record == nullptr) return;
      dragged(middle(midi->getBounds()), record->getBounds().getTopLeft() + juce::Point<int>(4, 8));
      MP_CHECK(proc.topBar() == "volume,set,frame,tuning,save,panic,midi,record", "moved: " + proc.topBar());
      picture(editor, "top-bar-arranging.png");
      // Off the bar.
      dragged(middle(midi->getBounds()), {400, view->getHeight() - 4});
      MP_CHECK(proc.topBar() == "volume,set,frame,tuning,save,panic,record", "dragged off: " + proc.topBar());
      MP_CHECK(editor.topBarExtras().find("midi") == nullptr, "and gone from the bar");
      // A press on a control of the bar leaves it as it is.
      view->grab(middle(record->getBounds()));
      view->drop(middle(record->getBounds()));
      MP_CHECK(proc.topBar() == "volume,set,frame,tuning,save,panic,record", "a press moves nothing");

      MP_CHECK(global.loadFileAsString().contains("topbar volume,set,frame,tuning,save,panic,record"),
               "the bar is written");
      {
        mp::MasterpieceProcessor again;
        again.loadGlobalDefaults();
        MP_CHECK(again.topBar() == proc.topBar(), "and read back");
      }

      // What the added controls do.
      proc.setTopBar("volume,cancel,showscope,setscope,metronome,midi,record");
      editor.tickForTest();
      const auto press = [&](const char* key) {
        auto* b = dynamic_cast<juce::TextButton*>(editor.topBarExtras().find(key));
        MP_CHECK(b != nullptr && b->onClick != nullptr, std::string(key) + " is a button in the bar");
        if (b != nullptr && b->onClick) b->onClick();
        editor.tickForTest();
      };
      const mp::Id stop = proc.organModel().stops.begin()->first;
      proc.setStopEngaged(stop, true);
      press("cancel");
      MP_CHECK(!proc.stopEngaged(stop), "GC pushes the stop in");
      press("showscope");
      MP_CHECK(proc.showScope(), "Show scope turns on");
      press("showscope");
      MP_CHECK(!proc.showScope(), "and off");
      press("setscope");
      MP_CHECK(proc.scopeArmed(), "Set scope is armed");
      press("setscope");
      MP_CHECK(!proc.scopeArmed(), "and let go");
      const bool ticking = proc.metronome().enabled();
      press("metronome");
      MP_CHECK(proc.metronome().enabled() != ticking, "the metronome starts");
      press("metronome");
      press("record");
      MP_CHECK(proc.recorder().isRecording(), "Record starts a take");
      picture(editor, "top-bar-extras.png");
      press("record");
      MP_CHECK(!proc.recorder().isRecording(), "and stops it");
      MP_CHECK(editor.stepFrameBoundsForTest().isEmpty(), "the frame is off the bar");

      // The light follows a message.
      if (auto* l = dynamic_cast<mp::ui::MidiLight*>(editor.topBarExtras().find("midi"))) {
        l->look();
        for (int i = 0; i < 6; ++i) l->look();
        MP_CHECK(!l->lit(), "dark while nothing arrives");
        proc.prepareToPlay(48000.0, 256);
        juce::AudioBuffer<float> audio(juce::jmax(2, proc.getTotalNumOutputChannels()), 256);
        juce::MidiBuffer in;
        in.addEvent(juce::MidiMessage::controllerEvent(1, 20, 64), 0);
        proc.processBlock(audio, in);
        l->look();
        MP_CHECK(l->lit() && !l->outLit(), "lit by a message in, the other light dark");
        for (int i = 0; i < 6; ++i) l->look();
        proc.setMidiOutputPortsForTest({{"Console", "Console"}});
        proc.sendMidiNow({0xB0, 20, 64}, "Console");
        l->look();
        MP_CHECK(l->outLit() && !l->lit(), "the other light, by a message sent");
      } else {
        MP_CHECK(false, "the MIDI light is in the bar");
      }

      view->standardButton().onClick();
      MP_CHECK(proc.topBar().empty(), "Standard bar puts the standard bar back");
      MP_CHECK(!editor.stepFrameBoundsForTest().isEmpty(), "with the frame");
      MP_CHECK(editor.pressKeyForTest(juce::KeyPress(juce::KeyPress::escapeKey)) && editor.topBarEditor() == nullptr,
               "Escape ends the arranging");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
  }
};
static TopBarItemsTest g_topBarItems;

#endif  // MP_TEST_HAS_AUDIO
