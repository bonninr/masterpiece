// The settings layout of D#1214: what an organ can keep as a copy of its own
// (Sample loading, Combination buttons), the main window's Save (#1777), the
// crescendo as one of the console's pedals, and the pages of both windows.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/OrganSettings.h"
#include "../src/mp_ui/Settings.h"

#include <functional>

using mp::test::Category;

namespace {

juce::File layoutOrgan(const juce::File& dir, const juce::String& name, int id) {
  const auto odf = dir.getChildFile(name.toLowerCase() + ".Organ_Hauptwerk_xml");
  odf.replaceWithText(R"(<?xml version="1.0"?><Hauptwerk FileFormat="Organ">)"
                      R"(<ObjectList ObjectType="_General"><_General>)"
                      "<Identification_Name>" + name + "</Identification_Name>"
                      "<Identification_UniqueOrganID>" + juce::String(id) + "</Identification_UniqueOrganID>"
                      R"(</_General></ObjectList></Hauptwerk>)");
  return odf;
}

// A data folder of the test's own, put back at its end.
struct Sandbox {
  explicit Sandbox(const juce::String& name)
      : dir(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name)), previous(mp::dataFolder()) {
    dir.deleteRecursively();
    dir.getChildFile("data").createDirectory();
    mp::setDataFolder(dir.getChildFile("data"));
  }
  ~Sandbox() {
    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
  juce::File dir, previous;
};

mp::MidiBinding controlOn(int cc, mp::MidiTargetKind kind, mp::Id id) {
  mp::MidiBinding b;
  b.source.kind = mp::MidiSourceKind::ControlChange;
  b.source.channel = 1;
  b.source.number = cc;
  b.targetKind = kind;
  b.targetId = id;
  return b;
}

int sourceOf(const mp::MasterpieceProcessor& p, mp::MidiTargetKind kind, mp::Id id) {
  for (const auto& b : p.midiMap().bindings())
    if (b.targetKind == kind && b.targetId == id) return b.source.number;
  return -1;
}

void bindAlone(mp::MasterpieceProcessor& p, int cc, mp::MidiTargetKind kind, mp::Id id) {
  p.editMidiMap([&](mp::MidiMap& map) {
    map.removeBindings([&](const mp::MidiBinding& b) { return b.targetKind == kind && b.targetId == id; });
    map.bind(controlOn(cc, kind, id));
  });
}

juce::TextButton* buttonNamed(juce::Component& c, const juce::String& text) {
  for (auto* child : c.getChildren()) {
    if (!child->isVisible()) continue;
    if (auto* b = dynamic_cast<juce::TextButton*>(child); b != nullptr && b->getButtonText() == text) return b;
    if (auto* found = buttonNamed(*child, text)) return found;
  }
  return nullptr;
}

}  // namespace

class OwnLoadingCopyTest final : public mp::test::Test {
public:
  OwnLoadingCopyTest() : Test("functional.settings.layout.own-loading", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    Sandbox box("mp-layout-loading");
    const auto first = layoutOrgan(box.dir, "First", 95), second = layoutOrgan(box.dir, "Second", 96);
    using S = mp::SampleStorage;
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      proc.setSimpleMode(false, false);
      // No organ loaded: the settings are every organ's.
      MP_CHECK(!proc.organHasOwnLoading(), "without an organ there is no copy");
      MP_CHECK(!proc.saveLoadingForOrgan(), "nor one to save");
      proc.setSampleStorage(S::Int16);
      MP_CHECK(proc.saveLoadingForAll(), "saved for all organs");

      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads");
      MP_CHECK(proc.sampleStorage() == S::Int16 && !proc.organHasOwnLoading(), "with the shared settings");
      proc.setSampleStorage(S::Int20);
      MP_CHECK(proc.saveLoadingForOrgan() && proc.organHasOwnLoading(), "and takes a copy of its own");

      MP_CHECK(proc.loadOrgan(second, 0, false).ok, "the second organ loads");
      MP_CHECK(proc.sampleStorage() == S::Int16 && !proc.organHasOwnLoading(), "with the shared settings still");
      proc.setLoadMono(true);
      MP_CHECK(proc.saveLoadingForAll(), "changed for all organs");
      MP_CHECK(!proc.organHasOwnLoading(), "the organ loaded follows, without a copy");
      MP_CHECK(proc.organsWithOwnLoading() == 1, "one organ keeps its copy");
    }
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      proc.setSimpleMode(false, false);
      proc.loadGlobalDefaults();
      MP_CHECK(proc.sampleStorage() == S::Int16 && proc.loadMono(), "the shared settings are read at the next start");
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads again");
      MP_CHECK(proc.sampleStorage() == S::Int20 && !proc.loadMono(), "with its own copy, all of it");
      MP_CHECK(proc.organHasOwnLoading(), "and says so");
      // A copy equal to the shared settings is a copy all the same.
      proc.setSampleStorage(S::Int16);
      proc.setLoadMono(true);
      MP_CHECK(proc.saveLoadingForOrgan() && proc.organHasOwnLoading(), "a copy that reads the same is still kept");
      proc.setSampleStorage(S::Int20);
      proc.saveLoadingForOrgan();

      mp::ui::SampleLoadingPage page(proc);
      page.setSize(900, 600);
      page.frame().follow();
      MP_CHECK(page.frame().scope() == mp::ui::SettingScope::OrganCopy, "the page shows the organ's copy");
      auto* del = buttonNamed(page, "Delete this organ's copy");
      MP_CHECK(del != nullptr && del->isEnabled(), "which can be deleted");
      if (del == nullptr) return;
      del->onClick();
      MP_CHECK(!proc.organHasOwnLoading() && proc.sampleStorage() == S::Int16, "and the organ follows the others");
      MP_CHECK(page.frame().scope() == mp::ui::SettingScope::AllOrgans, "the page says so");
      MP_CHECK(!del->isEnabled(), "with no copy left to delete");
    }
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      proc.loadGlobalDefaults();
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads a third time");
      MP_CHECK(proc.sampleStorage() == S::Int16 && !proc.organHasOwnLoading(), "the copy stays deleted");
    }
  }
};
static OwnLoadingCopyTest g_ownLoadingCopy;

class OwnCombinationButtonsTest final : public mp::test::Test {
public:
  OwnCombinationButtonsTest() : Test("functional.settings.layout.own-buttons", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    Sandbox box("mp-layout-buttons");
    const auto first = layoutOrgan(box.dir, "First", 95), second = layoutOrgan(box.dir, "Second", 96);
    constexpr auto kGeneral = mp::MidiTargetKind::PlayerGeneral;
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads");
      bindAlone(proc, 20, kGeneral, 1);
      MP_CHECK(proc.saveCombinationButtonsForAll(), "general 1 saved for all organs");
      const auto shared = proc.sharedCombinationButtons();
      bindAlone(proc, 21, kGeneral, 1);
      MP_CHECK(proc.saveCombinationButtonsForOrgan(shared), "another button for this organ alone");
      MP_CHECK(proc.organHasOwnCombinationButtons(), "it has a copy of its own");
      MP_CHECK(sourceOf(proc, kGeneral, 1) == 21, "which is in force");

      MP_CHECK(proc.loadOrgan(second, 0, false).ok, "the second organ loads");
      MP_CHECK(!proc.organHasOwnCombinationButtons(), "with no copy");
      MP_CHECK(sourceOf(proc, kGeneral, 1) == 20,
               "general 1 is the shared one: " + std::to_string(sourceOf(proc, kGeneral, 1)));
    }
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      proc.loadGlobalDefaults();
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the first organ loads again");
      MP_CHECK(proc.organHasOwnCombinationButtons() && sourceOf(proc, kGeneral, 1) == 21,
               "its copy is read back: " + std::to_string(sourceOf(proc, kGeneral, 1)));
      MP_CHECK(proc.deleteOwnCombinationButtons(), "the copy deleted");
      MP_CHECK(!proc.organHasOwnCombinationButtons() && sourceOf(proc, kGeneral, 1) == 20,
               "the shared button is back: " + std::to_string(sourceOf(proc, kGeneral, 1)));
      int bound = 0;
      for (const auto& b : proc.midiMap().bindings()) bound += b.targetKind == kGeneral && b.targetId == 1 ? 1 : 0;
      MP_CHECK(bound == 1, "once: " + std::to_string(bound));
    }
  }
};
static OwnCombinationButtonsTest g_ownCombinationButtons;

class SaveEverythingTest final : public mp::test::Test {
public:
  SaveEverythingTest() : Test("functional.settings.layout.save-all", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    Sandbox box("mp-layout-save");
    const auto first = layoutOrgan(box.dir, "First", 95);
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.saveEverything(), "the program's settings are saved with no organ loaded");
      MP_CHECK(proc.globalSettingsFile().existsAsFile(), "in their file");
      MP_CHECK(!proc.saveOrganSettings(), "there is no organ to save");
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the organ loads");
      proc.setTranspose(4);
      bindAlone(proc, 33, mp::MidiTargetKind::ReverbWet, 0);
      bindAlone(proc, 34, mp::MidiTargetKind::Panic, 0);
      MP_CHECK(proc.saveEverything(), "everything is saved");
    }
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    proc.loadGlobalDefaults();
    proc.readConsoleMidi();
    MP_CHECK(sourceOf(proc, mp::MidiTargetKind::Panic, 0) == 34, "the console's button is there before any organ");
    MP_CHECK(proc.loadOrgan(first, 0, false).ok, "the organ loads again");
    MP_CHECK(proc.transpose() == 4, "with its transposition");
    MP_CHECK(sourceOf(proc, mp::MidiTargetKind::ReverbWet, 0) == 33, "and its mapping");
  }
};
static SaveEverythingTest g_saveEverything;

class SettingsPagesTest final : public mp::test::Test {
public:
  SettingsPagesTest() : Test("functional.ui.settings-pages", Category::Functional) {}

  static juce::StringArray named(const std::vector<std::pair<juce::String, juce::StringArray>>& sections) {
    juce::StringArray out;
    for (const auto& [section, pages] : sections)
      if (pages.isEmpty()) out.add(section);
      else out.addArray(pages);
    return out;
  }

  void run() override {
    juce::MessageManager::getInstance();
    Sandbox box("mp-layout-pages");
    mp::MasterpieceProcessor proc;
    proc.setSimpleMode(false, false);
    juce::AudioDeviceManager devices;
    for (const bool standalone : {true, false}) {
      const std::string where = standalone ? " (program)" : " (plug-in)";
      {
        mp::ui::SettingsWindow window(proc, standalone ? &devices : nullptr);
        auto menu = named(mp::ui::SettingsWindow::sections(standalone));
        // The remote pages need the server the program starts.
        menu.removeString("Remote control");
        MP_CHECK(window.pages() == menu, "the menu lists the window's pages: " + window.pages().joinIntoString(", ").toStdString() +
                                             " against " + menu.joinIntoString(", ").toStdString() + where);
        window.setSize(960, 600);
        window.showTab("Audio");
        MP_CHECK(window.currentTab() == (standalone ? "Device" : "Outputs"), "a section opens at its first page" + where);
        for (const auto& page : menu) {
          window.showTab(page);
          MP_CHECK(window.currentTab() == page, page.toStdString() + " opens" + where);
          const bool copied = page == "Sample loading" || page == "Combination buttons";
          MP_CHECK((buttonNamed(window, "Save") != nullptr) == !copied, "Save on " + page.toStdString() + where);
          MP_CHECK((buttonNamed(window, "Save for all organs") != nullptr) == copied,
                   "Save for all organs on " + page.toStdString() + where);
          if (auto* own = buttonNamed(window, "Save for this organ"))
            MP_CHECK(!own->isEnabled(), "no organ to save for on " + page.toStdString() + where);
          // Painted once: a page that cannot be drawn shows here.
          window.createComponentSnapshot(window.getLocalBounds());
        }
      }
      mp::ui::OrganSettingsWindow window(proc, {}, standalone ? &devices : nullptr);
      const auto menu = named(mp::ui::OrganSettingsWindow::sections(standalone));
      MP_CHECK(window.pages() == menu, "the Organ menu lists the window's pages: " + window.pages().joinIntoString(", ").toStdString() + where);
      for (const auto& page : menu) {
        window.showTab(page);
        MP_CHECK(window.currentTab() == page, page.toStdString() + " opens" + where);
        // The page Settings has as well keeps its own buttons (#1871).
        const bool shared = page == "Sample loading";
        MP_CHECK((buttonNamed(window, "Save") != nullptr) == !shared, "Save on " + page.toStdString() + where);
        MP_CHECK((buttonNamed(window, "Save for all organs") != nullptr) == shared,
                 "Save for all organs on " + page.toStdString() + where);
        window.createComponentSnapshot(window.getLocalBounds());
      }
    }
  }
};
static SettingsPagesTest g_settingsPages;

// A console pedal's two ends, set in Settings where it stands, for every organ
// (#1872).
class PedalEndsTest final : public mp::test::Test {
public:
  PedalEndsTest() : Test("functional.ui.pedal-ends", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    Sandbox box("mp-pedal-ends");
    mp::MidiSource shoe;
    shoe.kind = mp::MidiSourceKind::ControlChange;
    shoe.channel = 2;
    shoe.number = 11;
    {
      mp::MasterpieceProcessor proc;
      proc.setSimpleMode(false, false);
      proc.prepareToPlay(48000.0, 256);
      const auto move = [&proc](int value) {
        juce::AudioBuffer<float> audio(proc.getTotalNumOutputChannels(), 256);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(2, 11, value), 0);
        audio.clear();
        proc.processBlock(audio, midi);
      };
      MP_CHECK(proc.setConsolePedalEnd(1, true) == -1, "a pedal not learned has no ends");
      proc.setConsolePedal(1, shoe);
      MP_CHECK(proc.setConsolePedalEnd(1, true) == -1, "nor one not heard yet");
      juce::AudioDeviceManager devices;
      mp::ui::SettingsWindow window(proc, &devices);
      window.setSize(960, 600);
      window.showTab("Pedals");
      auto* closed = buttonNamed(window, "Closed");
      auto* open = buttonNamed(window, "Open");
      MP_CHECK(closed != nullptr && open != nullptr && closed->isEnabled(), "the first pedal's row has both buttons");
      move(12);
      closed->onClick();
      move(118);
      open->onClick();
    }
    mp::MasterpieceProcessor again;
    const auto b = again.consolePedal(1);
    MP_CHECK(b.has_value() && b->lowValue == 12 && b->highValue == 118 && !b->invert, "both ends are kept");
    again.setConsolePedal(1, shoe);
    const auto fresh = again.consolePedal(1);
    MP_CHECK(fresh.has_value() && fresh->lowValue == 0 && fresh->highValue == 127, "learned again, its whole travel");
  }
};
static PedalEndsTest g_pedalEnds;

// Three swell boxes, shoes 11, 12 and 13.
juce::File boxedOrgan(const juce::File& dir, const juce::String& name, int id) {
  const auto odf = layoutOrgan(dir, name, id);
  juce::String boxes, shoes;
  for (int n = 1; n <= 3; ++n) {
    boxes << "<Enclosure><EnclosureID>" << n << "</EnclosureID><Name>Box " << n
          << "</Name><ShutterPositionContinuousControlID>" << 10 + n
          << "</ShutterPositionContinuousControlID></Enclosure>";
    shoes << "<ContinuousControl><ControlID>" << 10 + n << "</ControlID><Name>Shoe " << n
          << "</Name><DefaultValue>127</DefaultValue></ContinuousControl>";
  }
  odf.replaceWithText(odf.loadFileAsString().replace(
      "</Hauptwerk>", "<ObjectList ObjectType=\"Enclosure\">" + boxes +
                          "</ObjectList><ObjectList ObjectType=\"ContinuousControl\">" + shoes +
                          "</ObjectList></Hauptwerk>"));
  return odf;
}

mp::MidiSource pedalOn(int cc) {
  mp::MidiSource s;
  s.kind = mp::MidiSourceKind::ControlChange;
  s.channel = 1;
  s.number = cc;
  return s;
}

void movePedal(mp::MasterpieceProcessor& p, int cc, int value) {
  juce::AudioBuffer<float> audio(p.getTotalNumOutputChannels(), 256);
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::controllerEvent(1, cc, value), 0);
  audio.clear();
  p.processBlock(audio, midi);
  p.serviceMidiRequests();  // as the window's timer does
  p.saveMidiMapIfDirty();
}

// The boxes one pedal moves, by hand on the console: "1 3".
std::string movedBy(mp::MasterpieceProcessor& p, int cc) {
  for (int n = 1; n <= 3; ++n) p.setContinuousControl(10 + n, 100);
  movePedal(p, cc, 100);
  movePedal(p, cc, 30);
  std::string s;
  for (int n = 1; n <= 3; ++n)
    if (p.continuousControlValue(10 + n) != 100) s += (s.empty() ? "" : " ") + std::to_string(n);
  return s;
}

void expectMoves(mp::MasterpieceProcessor& p, const std::string& one, const std::string& two, const std::string& when) {
  const auto a = movedBy(p, 21), b = movedBy(p, 22);
  MP_CHECK(a == one, when + ": pedal 1 moves box " + one + ", got \"" + a + "\"");
  MP_CHECK(b == two, when + ": pedal 2 moves box " + two + ", got \"" + b + "\"");
}

// The console's pedals and one organ's own (#1887): each case moves the pedals
// and reads the boxes, at once, after a load, and on another organ.
class PedalBoxesTest final : public mp::test::Test {
public:
  PedalBoxesTest() : Test("functional.midi.pedal-boxes", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    Sandbox box("mp-pedal-boxes");
    const auto first = boxedOrgan(box.dir, "First", 95), second = boxedOrgan(box.dir, "Second", 96);
    using K = mp::MidiTargetKind;
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    proc.setConsolePedal(1, pedalOn(21));
    proc.setConsolePedal(2, pedalOn(22));
    const auto open = [&](const juce::File& odf) { MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads"); };
    const auto learn = [&](mp::Id shoe, int cc) {
      proc.beginLearn(K::ContinuousControl, shoe, false);
      movePedal(proc, cc, 64);
    };
    open(first);
    expectMoves(proc, "1", "2", "by order");

    // The report: the first pedal learned for the third box moved both.
    learn(13, 21);
    expectMoves(proc, "3", "2", "learned for box 3");
    open(second);
    expectMoves(proc, "1", "2", "the other organ");
    open(first);
    expectMoves(proc, "3", "2", "learned, after a load");
    // Learned for a second box as well, it moves the two.
    learn(11, 21);
    expectMoves(proc, "1 3", "2", "learned for boxes 1 and 3");
    open(second);
    open(first);
    expectMoves(proc, "1 3", "2", "both, after a load");

    // A pedal chosen for a box, two exchanged, one box without.
    proc.setConsolePedalChoice(13, mp::MasterpieceProcessor::kPedalByOrder);
    proc.setConsolePedalChoice(11, 2);
    proc.setConsolePedalChoice(12, 1);
    expectMoves(proc, "2", "1", "exchanged");
    open(second);
    expectMoves(proc, "1", "2", "the other organ");
    open(first);
    expectMoves(proc, "2", "1", "exchanged, after a load");
    // The console's pedal learned again: the organ keeps its choice.
    proc.setConsolePedal(1, pedalOn(25));
    MP_CHECK(movedBy(proc, 25) == "2" && movedBy(proc, 21).empty(), "a pedal learned again in Settings keeps its box");
    proc.setConsolePedal(1, pedalOn(21));

    // Cleared for one box, it stays cleared, on this organ alone.
    proc.setConsolePedalChoice(11, mp::MasterpieceProcessor::kPedalByOrder);
    proc.setConsolePedalChoice(12, mp::MasterpieceProcessor::kPedalByOrder);
    expectMoves(proc, "1", "2", "by order again");
    proc.setObjectBindings(K::ContinuousControl, 11, {});
    expectMoves(proc, "", "2", "box 1 cleared");
    open(second);
    expectMoves(proc, "1", "2", "the other organ");
    open(first);
    expectMoves(proc, "", "2", "cleared, after a load");
    proc.clearOrganMidi();
    expectMoves(proc, "1", "2", "the organ's own mapping cleared");

    // The console's own pedal with other ends on one organ keeps them.
    auto shorter = controlOn(21, K::ContinuousControl, 11);
    shorter.lowValue = 30;
    shorter.highValue = 90;
    proc.setObjectBindings(K::ContinuousControl, 11, {shorter});
    const auto atThirty = [&] {
      movePedal(proc, 21, 90);
      movePedal(proc, 21, 30);
      return proc.continuousControlValue(11);
    };
    MP_CHECK(atThirty() == 0, "closed at 30: " + std::to_string(atThirty()));
    open(second);
    MP_CHECK(atThirty() == 30, "the other organ has the whole travel: " + std::to_string(atThirty()));
    open(first);
    MP_CHECK(atThirty() == 0, "its own ends, after a load: " + std::to_string(atThirty()));

    const auto text = mp::dataFolder().getChildFile("midi/console.mpmidi").loadFileAsString();
    mp::MidiMap console;
    console.fromText(text.toStdString());
    MP_CHECK(console.bindings().size() == 2, "the pedals of every organ are untouched: " + text.toStdString());
  }
};
static PedalBoxesTest g_pedalBoxes;

class PedalBoxesPageTest final : public mp::test::Test {
public:
  PedalBoxesPageTest() : Test("functional.ui.pedal-boxes", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    Sandbox box("mp-pedal-page");
    mp::MasterpieceProcessor proc;
    proc.setSimpleMode(false, false);
    proc.prepareToPlay(48000.0, 256);
    proc.setConsolePedal(1, pedalOn(21));
    proc.setConsolePedal(2, pedalOn(22));
    MP_CHECK(proc.loadOrgan(boxedOrgan(box.dir, "First", 95), 0, false).ok, "the organ loads");
    mp::ui::MidiListPanel page(proc, mp::ui::MidiListPanel::Of::OrganPedals);
    page.setSize(640, 400);
    MP_CHECK(page.rows().size() == 3, "a row for each box: " + std::to_string(page.rows().size()));
    const auto row = [&](int n) { return page.mapping(page.rows()[static_cast<size_t>(n)]); };
    MP_CHECK(row(0).startsWith("Expression pedal 1") && row(1).startsWith("Expression pedal 2") && row(2).isEmpty(),
             "each row names its pedal: " + (row(0) + " | " + row(1) + " | " + row(2)).toStdString());
    auto* button = buttonNamed(page, "Console pedal");
    MP_CHECK(button != nullptr && button->getRight() <= page.getWidth() && button->getWidth() > 80,
             "the page has the button, inside a narrow window");
    page.choosePedal(2, 1);
    MP_CHECK(row(0).isEmpty() && row(2).startsWith("Expression pedal 1"), "the pedal goes to the box chosen");

    const auto shown = [&] {
      juce::AudioDeviceManager devices;
      mp::ui::SettingsWindow window(proc, &devices);
      window.setSize(960, 600);
      window.showTab("Pedals");
      juce::String all;
      const std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* child : c.getChildren()) {
          if (auto* l = dynamic_cast<juce::Label*>(child); l != nullptr && l->isVisible()) all << l->getText() << "\n";
          walk(*child);
        }
      };
      walk(window);
      return all;
    };
    page.choosePedal(0, 1);
    const auto name = [&](int n) { return page.rows()[static_cast<size_t>(n)].name; };
    MP_CHECK(shown().contains(name(0) + ", " + name(2)), "Settings names both boxes of one pedal: " + shown().toStdString());
    // Two boxes on one pedal, cleared one after the other: neither gets it back.
    const auto clearRow = [&](int n) {
      const auto r = page.rows()[static_cast<size_t>(n)];
      proc.setObjectBindings(r.kind, r.id, {});
    };
    clearRow(0);
    MP_CHECK(row(0).isEmpty() && row(2).startsWith("Expression pedal 1"), "one box cleared, the other keeps the pedal");
    clearRow(2);
    MP_CHECK(row(0).isEmpty() && row(2).isEmpty(), "both boxes cleared: " + (row(0) + " | " + row(2)).toStdString());
    // The first box waits for its pedal by order while the third has it.
    page.choosePedal(0, mp::MasterpieceProcessor::kPedalByOrder);
    page.choosePedal(2, 1);
    MP_CHECK(row(0).isEmpty() && row(2).startsWith("Expression pedal 1"), "the third box has the first pedal");
    page.clearAll();
    MP_CHECK(row(0).isEmpty() && row(1).isEmpty() && row(2).isEmpty(), "Clear all leaves no box with a pedal");
  }
};
static PedalBoxesPageTest g_pedalBoxesPage;

class MidiListTest final : public mp::test::Test {
public:
  MidiListTest() : Test("functional.ui.midi-list", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    Sandbox box("mp-layout-list");
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(layoutOrgan(box.dir, "First", 95), 0, false).ok, "the organ loads");
    using Of = mp::ui::MidiListPanel::Of;
    mp::ui::MidiListPanel panel(proc, Of::CombinationButtons);
    panel.setSize(900, 500);
    const size_t all = panel.rows().size();
    MP_CHECK(all > 20, "the combination buttons are listed: " + std::to_string(all));
    for (const auto k : {mp::MidiTargetKind::StepperHundred, mp::MidiTargetKind::StepperForward100,
                         mp::MidiTargetKind::StepperBack100})
      MP_CHECK(mp::MidiMap::isCombinationTarget(k), "a hundred-frame button is a combination button");
    for (const auto& r : panel.rows()) MP_CHECK(r.name.isNotEmpty(), "every row has a name");

    const auto send = [&](int note) {
      juce::AudioBuffer<float> audio(2, 256);
      juce::MidiBuffer midi;
      midi.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100)), 0);
      proc.processBlock(audio, midi);
      juce::MidiBuffer off;
      off.addEvent(juce::MidiMessage::noteOff(1, note), 0);
      proc.processBlock(audio, off);
      proc.serviceMidiRequests();  // as the window's timer does
      panel.poll();
    };
    // Two in turn, one skipped, one more.
    panel.learn(0, true);
    MP_CHECK(panel.learningRow() == 0, "the first row waits");
    send(40);
    MP_CHECK(panel.mapping(panel.rows()[0]).isNotEmpty(), "the first is learned");
    MP_CHECK(panel.learningRow() == 1, "and the next waits: " + std::to_string(panel.learningRow()));
    panel.skip();
    MP_CHECK(panel.learningRow() == 2, "one is skipped");
    send(41);
    MP_CHECK(panel.mapping(panel.rows()[1]).isEmpty(), "it stays without a mapping");
    MP_CHECK(panel.mapping(panel.rows()[2]).isNotEmpty(), "the third is learned");
    panel.stopLearning();
    MP_CHECK(panel.learningRow() < 0, "learning ends");
    panel.clear(0);
    MP_CHECK(panel.mapping(panel.rows()[0]).isEmpty() && panel.mapping(panel.rows()[2]).isNotEmpty(),
             "one row is cleared alone");
    panel.setFilter("General 2");
    MP_CHECK(!panel.rows().empty() && panel.rows().size() < all, "the filter narrows the list");
    panel.setFilter({});
    MP_CHECK(panel.rows().size() == all, "and gives it back");
    // Clear all takes this list's rows and nothing else.
    bindAlone(proc, 50, mp::MidiTargetKind::Panic, 0);
    panel.clearAll();
    for (const auto& r : panel.rows()) MP_CHECK(panel.mapping(r).isEmpty(), "every row is cleared");
    MP_CHECK(sourceOf(proc, mp::MidiTargetKind::Panic, 0) == 50, "the program's buttons stay");
  }
};
static MidiListTest g_midiList;

#endif  // MP_TEST_HAS_AUDIO
