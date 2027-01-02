// A keyboard added by hand in a manual's window (D#1757) keeps to a channel
// no other manual has. On any channel, a pedal added after the manuals played
// from every manual's keys as well.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_ui/ManualDialog.h"

#include <string>
#include <vector>

namespace {

using mp::test::Category;

juce::TextButton* buttonNamed(juce::Component& c, const juce::String& text) {
  for (auto* child : c.getChildren()) {
    if (auto* b = dynamic_cast<juce::TextButton*>(child); b != nullptr && b->getButtonText() == text) return b;
    if (auto* b = buttonNamed(*child, text)) return b;
  }
  return nullptr;
}

std::string organText() {
  std::string s =
      "[Organ]\r\nChurchName=Two keys\r\nHasPedals=Y\r\nNumberOfManuals=3\r\n"
      "NumberOfWindchestGroups=1\r\n[WindchestGroup001]\r\nName=G\r\n"
      "[Manual000]\r\nName=Pedal\r\nNumberOfLogicalKeys=30\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
      "NumberOfAccessibleKeys=30\r\nNumberOfStops=0\r\n";
  for (int m = 1; m <= 3; ++m) {
    const std::string n = "00" + std::to_string(m);
    s += "[Manual" + n + "]\r\nName=Manual " + std::to_string(m) +
         "\r\nNumberOfLogicalKeys=61\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
         "NumberOfAccessibleKeys=61\r\n" +
         (m == 1 ? std::string("NumberOfStops=1\r\nStop001=001\r\n") : std::string("NumberOfStops=0\r\n"));
  }
  s += "[Stop001]\r\nName=Principal 8\r\nNumberOfLogicalPipes=3\r\nNumberOfAccessiblePipes=3\r\n"
       "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=001\r\nPipe001=P8\\036.wav\r\n"
       "Pipe002=P8\\036.wav\r\nPipe003=P8\\036.wav\r\n";
  return s;
}

class ManualAddedKeyboardTest final : public mp::test::Test {
public:
  ManualAddedKeyboardTest() : Test("functional.ui.manual-added-keyboard", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-manual-added-keyboard");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("added.organ");
    file.replaceWithText(organText());

    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(file, 0, false).ok, "the organ loads");
    mp::Id pedal = 0, great = 0;
    for (const auto& [id, k] : proc.organModel().keyboards) {
      if (k.name == "Pedal") pedal = id;
      if (k.name == "Manual 1") great = id;
    }
    MP_CHECK(pedal != 0 && great != 0, "the pedal and the first manual are there");
    proc.editMidiMap([](mp::MidiMap& m) { m.clearKeyboardBindings(); });

    const auto add = [&](mp::Id keyboard) {
      mp::ui::ManualDialog window(proc, keyboard);
      window.setSize(700, 520);
      auto* b = buttonNamed(window, TRANS("Add"));
      MP_CHECK(b != nullptr && b->onClick != nullptr, "the window has its Add button");
      b->onClick();
    };

    // The first keyboard of all plays from anything.
    add(pedal);
    const auto* row = proc.midiMap().keyboardBindingAt(pedal, 0);
    MP_CHECK(row != nullptr && row->channel == 0, "alone, the added keyboard listens on any channel");

    // The manual on channel 1, then the pedal added.
    proc.editMidiMap([&](mp::MidiMap& m) {
      m.clearKeyboardBindings();
      mp::MidiMap::KeyboardBinding b;
      b.channel = 1;
      b.keyboardId = great;
      m.addKeyboardBinding(b);
    });
    add(pedal);
    row = proc.midiMap().keyboardBindingAt(pedal, 0);
    MP_CHECK(row != nullptr && row->channel >= 1 && row->channel != 1,
             "the added pedal has a channel of its own: " + std::to_string(row == nullptr ? -1 : row->channel));
    std::vector<mp::MidiMap::KeyHit> hits;
    proc.midiMap().matchKeyboards(0, 1, 40, 100, 0.0, hits);
    MP_CHECK(hits.size() == 1 && hits[0].keyboardId == great,
             "a low key of the manual plays the manual alone: " + std::to_string(hits.size()) + " played");

    // The channel wanted when free, the next free one when not, any when all are had.
    mp::MidiMap map;
    MP_CHECK(map.channelForAddedKeyboard(7) == 0, "an empty map: any channel");
    for (int channel = 1; channel <= 16; ++channel) {
      MP_CHECK(map.channelForAddedKeyboard(channel - 1) == (channel == 1 ? 0 : channel), "the next free channel");
      mp::MidiMap::KeyboardBinding b;
      b.channel = channel;
      b.keyboardId = channel;
      map.addKeyboardBinding(b);
      if (channel < 16) MP_CHECK(map.channelForAddedKeyboard(16) == 16, "the channel wanted, while free");
    }
    MP_CHECK(map.channelForAddedKeyboard(7) == 0, "all sixteen had: any channel");
    dir.deleteRecursively();
  }
} manualAddedKeyboardTest;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
