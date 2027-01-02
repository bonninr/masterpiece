// Minimise, Quit and Power off on the top bar (#1746), for playing in full
// screen. Quit and Power off act when held as long as their MIDI buttons, and
// Power off only with the permission of Settings, Remote control. With
// MP_SHOTS set to a folder the bar is drawn there.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/HeldButton.h"
#include "../src/mp_ui/Ui.h"

#include <cstdlib>

namespace {

class WindowButtonsTest final : public mp::test::Test {
public:
  WindowButtonsTest() : Test("functional.ui.window-buttons", mp::test::Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-window-buttons");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(folder);
    bar();
    mp::setDataFolder(previous);
    folder.deleteRecursively();
  }

private:
  void bar() {
    mp::MasterpieceProcessor proc;
    proc.setShowPlayerBar(false);
    proc.setTopBar("volume,panic,minimise,quit,poweroff");
    {
      mp::ui::MasterpieceEditor plain(proc);
      plain.setSize(1280, 700);
      MP_CHECK(plain.topBarExtras().find("quit") == nullptr && plain.topBarExtras().find("minimise") == nullptr,
               "a plugin's window, which cannot do any of the three, leaves them out");
    }
    int asked = 0, minimised = 0;
    proc.onPowerRequest = [&asked](bool off) { asked = off ? 2 : 1; };
    mp::ui::MasterpieceEditor editor(proc);
    editor.onMinimise = [&minimised] { ++minimised; };
    juce::String said;
    editor.topBarExtras().onStatus = [&said](const juce::String& line) { said = line; };
    editor.setSize(1280, 700);
    auto* small = dynamic_cast<juce::Button*>(editor.topBarExtras().find("minimise"));
    auto* quit = dynamic_cast<mp::ui::HeldButton*>(editor.topBarExtras().find("quit"));
    auto* off = dynamic_cast<mp::ui::HeldButton*>(editor.topBarExtras().find("poweroff"));
    MP_CHECK(small != nullptr && quit != nullptr && off != nullptr, "the three are on the bar");
    if (small == nullptr || quit == nullptr || off == nullptr) return;
    for (auto* b : std::initializer_list<juce::Component*>{small, quit, off})
      MP_CHECK(editor.getLocalBounds().contains(b->getBounds()) && b->getWidth() >= 50, "inside the window");
    small->onClick();
    MP_CHECK(minimised == 1, "Minimise acts at one press");

    quit->begin();
    quit->heldFor(1500.0);
    if (const char* dir = std::getenv("MP_SHOTS")) {
      const juce::File out = juce::File(juce::String::fromUTF8(dir)).getChildFile("window-buttons.png");
      out.deleteFile();
      juce::FileOutputStream s(out);
      juce::PNGImageFormat().writeImageToStream(editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f), s);
    }
    quit->letGo();
    MP_CHECK(asked == 0 && said.isNotEmpty(), "let go after a second and a half, Quit does nothing and says why");
    quit->begin();
    quit->heldFor(3000.0);
    MP_CHECK(asked == 1, "held three seconds, it quits");

    asked = 0;
    auto remote = proc.remoteSettings();
    remote.allowPowerOff = false;
    proc.setRemoteSettings(remote);
    said.clear();
    off->begin();
    off->heldFor(3000.0);
    MP_CHECK(asked == 0 && said.isNotEmpty(), "without the permission the computer stays on, and the bar says so");
    remote.allowPowerOff = true;
    proc.setRemoteSettings(remote);
    off->begin();
    off->heldFor(3000.0);
    MP_CHECK(asked == 2, "with it, Power off shuts the computer down");
    proc.onPowerRequest = nullptr;
  }
};
static WindowButtonsTest g_windowButtons;

}  // namespace
#endif  // MP_TEST_HAS_AUDIO
