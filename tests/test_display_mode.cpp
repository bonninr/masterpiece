// The display modes of Settings > General: Simple, Standard and Advanced, and
// the button More at the foot of a page, which shows the next one's settings
// on that page alone.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/DisplayLevels.h"
#include "../src/mp_ui/Mobile.h"
#include "../src/mp_ui/OrganSettings.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/Ui.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <memory>
#include <set>

using mp::DisplayMode;
using mp::test::Category;

namespace {

// What a page shows: its controls by their place in the window, which is the
// same in every window of its kind.
using Shown = std::set<std::string>;

void collect(const juce::Component& c, const std::string& at, Shown& shown, mp::ui::MoreButton** more) {
  for (int i = 0; i < c.getNumChildComponents(); ++i) {
    auto* child = c.getChildComponent(i);
    if (!child->isVisible()) continue;
    if (auto* b = dynamic_cast<mp::ui::MoreButton*>(child)) {
      if (more != nullptr) *more = b;
      continue;
    }
    const std::string place = at + "." + std::to_string(i);
    juce::String what;
    if (auto* tick = dynamic_cast<juce::ToggleButton*>(child)) what = tick->getButtonText();
    else if (auto* button = dynamic_cast<juce::TextButton*>(child)) what = button->getTitle() + "button";
    else if (dynamic_cast<juce::ComboBox*>(child) != nullptr) what = "list";
    else if (dynamic_cast<juce::TextEditor*>(child) != nullptr) what = "field";
    else if (dynamic_cast<juce::Slider*>(child) != nullptr) what = "slider";
    if (what.isNotEmpty()) shown.insert(place + " " + what.toStdString());
    else collect(*child, place, shown, more);
  }
}

std::string missing(const Shown& of, const Shown& in) {
  std::string out;
  for (const auto& s : of)
    if (in.count(s) == 0) out += "\n         " + s;
  return out;
}

}  // namespace

class DisplayModesTest final : public mp::test::Test {
public:
  DisplayModesTest() : Test("functional.ui.display-modes", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const juce::File before = mp::dataFolder();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-display-modes");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    {
      mp::MasterpieceProcessor proc;
      proc.remoteStatus = [] { return juce::String("http://127.0.0.1:8080/"); };
      juce::AudioDeviceManager devices;
      checkWindow([&] { return std::make_unique<mp::ui::SettingsWindow>(proc, &devices); }, proc, "Settings",
                  {TRANS("General"), TRANS("Performance"), TRANS("Keyboards"), TRANS("Sample loading")});
      checkWindow([&] { return std::make_unique<mp::ui::OrganSettingsWindow>(proc, std::function<void()>{}, &devices); },
                  proc, "Organ settings", {TRANS("Load"), TRANS("Sample loading")});
      checkSaved();
    }
    mp::setDataFolder(before);
    data.deleteRecursively();
  }

private:
  // Every page in the three modes, and from Simple with More to the last
  // setting and back. `standard` names the pages where Standard has settings
  // of its own.
  template <typename Make>
  void checkWindow(Make&& make, mp::MasterpieceProcessor& proc, const std::string& name, const juce::StringArray& standard) {
    std::map<juce::String, std::array<Shown, 3>> pages;
    const auto look = [](juce::Component& w, mp::ui::MoreButton** more = nullptr) {
      Shown shown;
      collect(w, "", shown, more);
      return shown;
    };
    for (const auto mode : {DisplayMode::Simple, DisplayMode::Standard, DisplayMode::Advanced}) {
      proc.setDisplayMode(mode, false);
      const auto window = make();
      window->setSize(960, 600);
      for (const auto& page : window->pages()) {
        window->showTab(page);
        mp::ui::MoreButton* more = nullptr;
        pages[page][static_cast<size_t>(mode)] = look(*window, &more);
        if (mode == DisplayMode::Advanced) MP_CHECK(more == nullptr, name + ", " + page.toStdString() + ": Advanced has it all");
      }
    }
    size_t simple = 0, middle = 0, all = 0;
    for (const auto& [page, modes] : pages) {
      const std::string where = name + ", " + page.toStdString();
      const auto& [few, some, every] = modes;
      MP_CHECK(missing(few, some).empty(), where + ": Standard shows what Simple does, but for" + missing(few, some));
      MP_CHECK(missing(some, every).empty(), where + ": Advanced shows what Standard does, but for" + missing(some, every));
      simple += few.size();
      middle += some.size();
      all += every.size();
      if (standard.contains(page))
        MP_CHECK(few.size() < some.size() && some.size() < every.size(),
                 where + " grows with each mode: " + std::to_string(few.size()) + ", " + std::to_string(some.size()) +
                     ", " + std::to_string(every.size()));
    }
    std::fprintf(stderr, "         %s: %d controls in Simple, %d in Standard, %d in Advanced\n", name.c_str(),
                 static_cast<int>(simple), static_cast<int>(middle), static_cast<int>(all));

    proc.setDisplayMode(DisplayMode::Simple, false);
    const auto window = make();
    window->setSize(960, 600);
    for (const auto& page : window->pages()) {
      const std::string where = name + ", " + page.toStdString();
      window->showTab(page);
      mp::ui::MoreButton* more = nullptr;
      (void)look(*window, &more);
      const auto& modes = pages[page];
      if (more == nullptr) {
        MP_CHECK(modes[0] == modes[2], where + " has more in Advanced and offers no More");
        continue;
      }
      MP_CHECK(more->getBottom() <= more->getParentHeight() && more->getWidth() >= 100 && more->getHeight() >= 20,
               where + ": More is in sight on the page");
      int presses = 0;
      for (; more->getButtonText() == TRANS("More") && presses < 3; ++presses) {
        more->onClick();
        const auto now = look(*window);
        const bool last = more->getButtonText() == TRANS("Less");
        MP_CHECK(now == modes[2] || (!last && now == modes[1]),
                 where + ": More shows a display mode's settings, but for" +
                     missing(last ? modes[2] : modes[1], now) + missing(now, last ? modes[2] : modes[1]));
        MP_CHECK(more->isVisible() && more->getBottom() <= more->getParentHeight(), where + ": and stays at the foot");
      }
      MP_CHECK(presses > 0 && look(*window) == modes[2], where + ": More leads to every setting");
      MP_CHECK(proc.displayMode() == DisplayMode::Simple, where + ": the display mode stays");
      more->onClick();
      MP_CHECK(look(*window) == modes[0] && more->getButtonText() == TRANS("More"), where + ": Less goes back");
    }
  }

  // The word in the settings file, and what each version makes of it.
  void checkSaved() {
    const auto file = mp::MasterpieceProcessor().globalSettingsFile();
    for (const auto mode : {DisplayMode::Standard, DisplayMode::Simple, DisplayMode::Advanced}) {
      {
        mp::MasterpieceProcessor proc;
        proc.setDisplayMode(mode);
      }
      mp::MasterpieceProcessor proc;
      proc.loadGlobalDefaults();
      MP_CHECK(proc.displayMode() == mode, "the display mode is kept: " + std::to_string(static_cast<int>(mode)));
      MP_CHECK(proc.simpleMode() == (mode == DisplayMode::Simple), "and only Simple is simple");
    }
    const auto text = file.loadFileAsString();
    MP_CHECK(text.contains("displaymode professional"), "Advanced has the word older versions know");
    file.replaceWithText(text.replace("displaymode professional", "displaymode something"), false, false, "\n");
    mp::MasterpieceProcessor proc;
    proc.loadGlobalDefaults();
    MP_CHECK(proc.displayMode() == DisplayMode::Advanced, "a word it does not know shows every setting");
  }
};
static DisplayModesTest g_displayModes;

// The menus by display mode: what is not in a menu itself is under its last
// entry More, with the number its handler knows.
class DisplayModeMenusTest final : public mp::test::Test {
public:
  DisplayModeMenusTest() : Test("functional.ui.display-mode-menus", Category::Functional) {}

  using Entries = std::map<int, juce::String>;

  static Entries entries(const juce::PopupMenu& menu, bool deep) {
    Entries out;
    for (juce::PopupMenu::MenuItemIterator it(menu, deep); it.next();)
      if (it.getItem().itemID != 0) out[it.getItem().itemID] = it.getItem().text;
    return out;
  }
  // The last entry, when it is More.
  static const juce::PopupMenu* more(const juce::PopupMenu& menu) {
    const juce::PopupMenu* last = nullptr;
    for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
      last = it.getItem().text == TRANS("More") ? it.getItem().subMenu.get() : nullptr;
    return last;
  }

  void run() override {
    if (mp::ui::kMobile) return;
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    mp::ui::MasterpieceEditor editor(proc);
    editor.setSize(1200, 700);
    auto* bar = editor.menuBarForTest();
    MP_CHECK(bar != nullptr, "a computer has a menu bar");
    const auto names = bar->getMenuBarNames();
    std::array<int, 3> inMenus{};
    for (int i = 0; i < names.size(); ++i) {
      const auto at = [&](DisplayMode mode) {
        proc.setDisplayMode(mode, false);
        return bar->getMenuForIndex(i, names[i]);
      };
      const auto few = at(DisplayMode::Simple), some = at(DisplayMode::Standard), every = at(DisplayMode::Advanced);
      const auto name = names[i].toStdString();
      MP_CHECK(more(every) == nullptr, name + ": Advanced has every entry in the menu itself");
      MP_CHECK(entries(few, true) == entries(every, true) && entries(some, true) == entries(every, true),
               name + ": every mode has every entry");
      for (const auto* menu : {&few, &some}) {
        const auto* under = more(*menu);
        MP_CHECK(under == nullptr || entries(*under, true).size() >= 3, name + ": More is worth its row");
      }
      const auto simple = entries(few, false), middle = entries(some, false), all = entries(every, false);
      for (const auto& [id, text] : simple) MP_CHECK(middle.count(id) == 1, name + ": Standard keeps " + text.toStdString());
      for (const auto& [id, text] : middle) MP_CHECK(all.count(id) == 1, name + ": Advanced keeps " + text.toStdString());
      inMenus[0] += few.getNumItems();
      inMenus[1] += some.getNumItems();
      inMenus[2] += every.getNumItems();
    }
    std::fprintf(stderr, "         rows in the menus: %d in Simple, %d in Standard, %d in Advanced\n", inMenus[0],
                 inMenus[1], inMenus[2]);
    MP_CHECK(inMenus[0] < inMenus[1] && inMenus[1] < inMenus[2], "each mode adds rows");
  }
};
static DisplayModeMenusTest g_displayModeMenus;

#endif  // MP_TEST_HAS_AUDIO
