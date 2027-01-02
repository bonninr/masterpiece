// The window of a manual's MIDI keeps what its rows hold. A device that joins
// while the window is open stays on its row when another value is changed, and
// a change made right after another row is chosen is that row's alone.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/ManualDialog.h"

#include <string>
#include <vector>

namespace {

using mp::test::Category;
using mp::test::SmallOrgan;
using Row = mp::MidiMap::KeyboardBinding;

template <typename T>
void collect(juce::Component& c, std::vector<T*>& out) {
  for (auto* child : c.getChildren()) {
    if (auto* t = dynamic_cast<T*>(child)) out.push_back(t);
    collect(*child, out);
  }
}

class ManualWindowRowsTest final : public mp::test::Test {
public:
  ManualWindowRowsTest() : Test("functional.ui.manual-window-keeps-its-rows", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-manual-window-rows", 1, 7179);
    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
    proc.prepareToPlay(48000.0, 256);
    const auto kbs = proc.playableKeyboards();
    MP_CHECK(!kbs.empty(), "it has a manual");
    if (kbs.empty()) return;
    const mp::Id great = kbs[0];

    const auto row = [great](int device, int channel, int low, int high) {
      Row b;
      b.keyboardId = great;
      b.deviceId = device;
      b.channel = channel;
      b.lowKey = low;
      b.highKey = high;
      return b;
    };
    const auto give = [&](const std::vector<Row>& list) {
      proc.editMidiMap([&](mp::MidiMap& map) {
        map.removeKeyboardBindingsFor(great);
        for (const auto& b : list) map.addKeyboardBinding(b);
      });
    };
    const auto rows = [&] {
      std::vector<Row> out;
      for (const auto& b : proc.midiMap().keyboardBindings())
        if (b.keyboardId == great) out.push_back(b);
      return out;
    };
    const auto said = [](const Row& b) {
      return "device " + std::to_string(b.deviceId) + ", channel " + std::to_string(b.channel) + ", keys " +
             std::to_string(b.lowKey) + " to " + std::to_string(b.highKey);
    };

    give({row(0, 1, 36, 96)});
    mp::ui::ManualDialog window(proc, great);
    window.setSize(600, 600);
    std::vector<juce::ComboBox*> boxes;
    std::vector<juce::ListBox*> lists;
    std::vector<juce::TextButton*> buttons;
    collect(window, boxes);
    collect(window, lists);
    collect(window, buttons);
    juce::ComboBox* channel = nullptr;
    for (auto* b : boxes)
      if (b->getNumItems() == 17) channel = b;
    juce::TextButton* learn = nullptr;
    for (auto* b : buttons)
      if (b->getButtonText() == TRANS("Learn from a key")) learn = b;
    MP_CHECK(channel != nullptr && learn != nullptr && !lists.empty(), "the window has its list, channel and learn button");
    if (channel == nullptr || learn == nullptr || lists.empty()) return;
    // A learn begun and ended, so that the window looks at the rows again.
    const auto look = [learn] {
      learn->onClick();
      learn->onClick();
    };

    // A keyboard plugged in now, and its row.
    const int device = proc.registerMidiDevice("Keyboard of this test");
    give({row(device, 1, 36, 96)});
    look();
    channel->setSelectedId(4, juce::sendNotificationSync);
    auto now = rows();
    MP_CHECK(now.size() == 1, "one row, got " + std::to_string(now.size()));
    if (now.size() != 1) return;
    MP_CHECK(now[0].channel == 3, "the channel chosen is the row's: " + said(now[0]));
    MP_CHECK(now[0].deviceId == device,
             "the keyboard stays on its row, number " + std::to_string(device) + ": " + said(now[0]));

    // Two rows; the second is chosen and changed at once.
    give({row(0, 1, 36, 47), row(0, 2, 48, 60)});
    look();
    lists[0]->updateContent();
    lists[0]->selectRow(0);
    look();
    lists[0]->selectRow(1);
    channel->setSelectedId(6, juce::sendNotificationSync);
    now = rows();
    MP_CHECK(now.size() == 2, "two rows, got " + std::to_string(now.size()));
    if (now.size() != 2) return;
    MP_CHECK(now[0].channel == 1 && now[0].lowKey == 36 && now[0].highKey == 47,
             "the first row is as it was: " + said(now[0]));
    MP_CHECK(now[1].channel == 5 && now[1].lowKey == 48 && now[1].highKey == 60,
             "the second has the new channel and its own keys: " + said(now[1]));
  }
};
static ManualWindowRowsTest g_manualWindowRows;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
