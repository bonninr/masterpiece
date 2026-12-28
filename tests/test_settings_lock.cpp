// The settings lock (#1843): with it closed nothing it covers changes, by the
// screen, by MIDI learn or by the organ's Set; playing goes on. With MP_SHOTS
// set to a folder the bar and the page are drawn there.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/LockUi.h"
#include "../src/mp_ui/TopBarItems.h"
#include "../src/mp_ui/Ui.h"

#include <cstdlib>
#include <utility>

namespace {

void picture(juce::Component& c, const char* name) {
  const char* dir = std::getenv("MP_SHOTS");
  if (dir == nullptr) return;
  const juce::File out = juce::File(juce::String::fromUTF8(dir)).getChildFile(name);
  out.deleteFile();
  juce::FileOutputStream s(out);
  juce::PNGImageFormat().writeImageToStream(c.createComponentSnapshot(c.getLocalBounds(), true, 2.0f), s);
}

class SettingsLockTest final : public mp::test::Test {
public:
  SettingsLockTest() : Test("functional.ui.settings-lock", mp::test::Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-settings-lock");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(folder);
    file(folder.getChildFile("settings-lock.txt"));
    program(folder.getChildFile("settings-lock.txt"));
    mp::setDataFolder(previous);
    folder.deleteRecursively();
  }

private:
  void file(const juce::File& at) {
    {
      mp::SettingsLock lock(at);
      MP_CHECK(!lock.on() && !lock.closed(), "there is no lock to begin with");
      MP_CHECK(!lock.set("12") && !lock.on(), "a code of two characters is too short");
      MP_CHECK(lock.set("organ 1") && lock.on() && !lock.closed(), "a code puts it on, still open");
      lock.coverCombinations(true);
      lock.close();
      MP_CHECK(lock.closed() && lock.combinationsClosed(), "closed, it covers both");
      MP_CHECK(!lock.remove() && !lock.set("other") && !lock.coverCombinations(false), "closed, it does not change");
      MP_CHECK(!at.loadFileAsString().contains("organ 1"), "the file does not hold the code as typed");
    }
    mp::SettingsLock again(at);
    MP_CHECK(again.closed() && again.coversCombinations(), "the next start finds it closed");
    MP_CHECK(!again.open("organ 2") && again.closed(), "a wrong code leaves it closed");
    MP_CHECK(again.open("organ 1") && !again.closed(), "the right one opens it");
    MP_CHECK(again.remove() && !at.exists(), "taken off, its file goes");
    again.set("organ 1");
    at.deleteFile();
    MP_CHECK(!mp::SettingsLock(at).on(), "without its file there is no lock: the way back for a forgotten code");
  }

  void program(const juce::File& at) {
    mp::MasterpieceProcessor proc;
    const juce::File organ(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(organ, 0, false).ok, "the organ loads");
    auto& lock = proc.settingsLock();
    MP_CHECK(!mp::ui::settingsHeld(proc) && !mp::ui::combinationsHeld(proc), "with no lock the way is free");

    mp::ui::LockPanel page(proc);
    page.setSize(700, mp::ui::LockPanel::contentHeight());
    MP_CHECK(!page.combinationsToggle().isEnabled(), "the second switch waits for the first");
    lock.set("1234");
    lock.coverCombinations(true);
    page.refresh();
    MP_CHECK(page.lockToggle().getToggleState() && page.combinationsToggle().getToggleState(), "the page shows both");
    picture(page, "lock-page.png");

    // Open: a learn arms and Set goes on.
    proc.beginLearn(mp::MidiTargetKind::Panic, 0, false);
    MP_CHECK(std::as_const(proc).midiMap().learning(), "open, a learn arms");
    proc.cancelLearn();
    proc.setCaptureMode(true);
    MP_CHECK(proc.captureMode(), "and Set goes on");
    proc.setCaptureMode(false);

    lock.close();
    proc.beginLearn(mp::MidiTargetKind::Panic, 0, false);
    proc.beginLearnAs(mp::MidiTargetKind::Panic, 0, mp::MidiTrigger::Momentary);
    MP_CHECK(!std::as_const(proc).midiMap().learning(), "closed, no learn arms");
    proc.setCaptureMode(true);
    MP_CHECK(!proc.captureMode(), "and Set stays off");
    proc.setScopeArmed(true);
    MP_CHECK(!proc.scopeArmed(), "and so does Set scope");
    MP_CHECK(!proc.storeIntoTarget(), "and the bar's Set stores nothing");
    lock.open("1234");
    lock.coverCombinations(false);
    lock.close();
    proc.setCaptureMode(true);
    MP_CHECK(proc.captureMode(), "with the settings alone locked, pistons store");
    proc.setCaptureMode(false);

    // The bar: the padlock is there while there is a lock, also on a bar
    // arranged without it.
    MP_CHECK(at.existsAsFile(), "the lock has its file");
    proc.setTopBar("volume,panic");
    mp::ui::MasterpieceEditor editor(proc);
    editor.setSize(1200, 700);
    editor.organLoadedForTest();
    mp::ui::PadlockButton* padlock = nullptr;
    for (auto* c : editor.getChildren())
      if (auto* b = dynamic_cast<mp::ui::PadlockButton*>(c); b != nullptr && b->isVisible()) padlock = b;
    MP_CHECK(padlock != nullptr && padlock->getWidth() > 20, "the bar has the padlock");
    if (padlock != nullptr) {
      picture(*padlock, "padlock-closed.png");
      picture(editor, "lock-window.png");
      lock.open("1234");
      padlock->look();
      picture(*padlock, "padlock-open.png");
      padlock->onClick();
      MP_CHECK(lock.closed(), "a press on the open padlock closes it");
    }
    lock.open("1234");
    lock.remove();
  }
};
static SettingsLockTest g_settingsLock;

}  // namespace
#endif  // MP_TEST_HAS_AUDIO
