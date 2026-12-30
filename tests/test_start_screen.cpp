// The start screen after a load that ended without sound (#1844). With
// MP_SHOTS set to a folder it is drawn there as start-screen.png.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_ui/StartScreen.h"
#include "../src/mp_ui/Ui.h"

#include <cstdlib>
#include <string>
#include <utility>

namespace {

juce::Button* buttonNamed(juce::Component& in, const juce::String& text) {
  for (auto* child : in.getChildren())
    if (auto* b = dynamic_cast<juce::Button*>(child); b != nullptr && b->isVisible() && b->getButtonText() == text) return b;
  return nullptr;
}

class StartScreenTest final : public mp::test::Test {
public:
  StartScreenTest() : Test("functional.ui.start-screen", mp::test::Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-start-screen");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(folder.getChildFile("data"));
    check(folder);
    mp::setDataFolder(previous);
    folder.deleteRecursively();
  }

private:
  static void check(const juce::File& folder) {
    mp::MasterpieceProcessor proc;
    const juce::File organ(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const auto older = folder.getChildFile("older.organ"), newer = folder.getChildFile("newer.organ"),
               gone = folder.getChildFile("gone.organ");
    older.create();
    newer.create();
    proc.favourites() = {};
    long long when = 1;
    for (const auto& [f, name] : {std::pair{older, "Older"}, {newer, "Newer"}, {gone, "Gone"}, {organ, "The minimal organ"}}) {
      mp::Favourite fav;
      fav.name = name;
      fav.target = f.getFullPathName().toStdString();
      fav.lastUsed = when++;
      proc.favourites().organs.set(static_cast<int>(when), fav);
    }

    mp::ui::StartScreen screen(proc);
    juce::File loaded, settings;
    int opened = 0;
    screen.onLoad = [&](const juce::File& f) { loaded = f; };
    screen.onSettings = [&](const juce::File& f) { settings = f; };
    screen.onOpen = [&] { ++opened; };
    MP_CHECK(!screen.isVisible(), "nothing shows before a load ends");
    screen.setSize(900, 640);
    screen.show(organ, mp::ui::StartScreen::Reason::Cancelled);
    MP_CHECK(screen.isVisible(), "it shows after a cancelled load");
    const auto recent = screen.recentOrgans();
    MP_CHECK(recent.size() >= 2 && recent[0] == newer && recent[1] == older,
             "the last played comes first, without the organ itself and the one whose file is gone");

    const auto press = [&](const char* text) {
      auto* b = buttonNamed(screen, TRANS(text));
      MP_CHECK(b != nullptr, std::string("there is a button ") + text);
      MP_CHECK(screen.getLocalBounds().contains(b->getBounds()) && b->getHeight() >= 32,
               std::string("inside the screen and large enough to touch: ") + text);
      b->onClick();
    };
    press("Load again");
    MP_CHECK(loaded == organ, "Load again loads the same organ");
    press("Newer");
    MP_CHECK(loaded == newer, "a recent organ loads at one touch");
    press("Organ settings");
    MP_CHECK(settings == organ, "the settings are those of the organ that was cancelled");
    press("Open another organ");
    MP_CHECK(opened == 1, "and another one opens as from the Open button");

    if (const char* dir = std::getenv("MP_SHOTS")) {
      const juce::File out = juce::File(juce::String::fromUTF8(dir)).getChildFile("start-screen.png");
      out.deleteFile();
      juce::FileOutputStream s(out);
      juce::PNGImageFormat().writeImageToStream(screen.createComponentSnapshot(screen.getLocalBounds(), true, 1.0f), s);
    }
    // A phone on its side has no room for the list: the buttons stay.
    screen.setSize(640, 330);
    MP_CHECK(buttonNamed(screen, TRANS("Load again")) != nullptr && buttonNamed(screen, "Newer") == nullptr,
             "with little height the recent organs give way");
    MP_CHECK(screen.getLocalBounds().contains(buttonNamed(screen, TRANS("Open another organ"))->getBounds()),
             "and every button stays inside");
    press("Show console");
    MP_CHECK(!screen.isVisible(), "Show console uncovers the console");
    screen.show(organ, mp::ui::StartScreen::Reason::Memory);
    MP_CHECK(screen.getTitle().startsWith(TRANS("Not enough memory")), "a full memory says so");

    // In the program: a console drawn without sound for its own sake, as
    // before an organ's first load, keeps it away.
    mp::ui::MasterpieceEditor editor(proc);
    MP_CHECK(!editor.startScreen().isVisible(), "the program starts without it");
  }
};
static StartScreenTest g_startScreen;

}  // namespace
#endif
