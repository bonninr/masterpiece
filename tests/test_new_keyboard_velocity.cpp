// Ignore velocity for every organ (#1426): a manual mapped from now on takes
// the player's choice; a mapping already saved keeps its own.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_control/MidiMap.h"

using mp::test::Category;

class NewKeyboardVelocityTest final : public mp::test::Test {
public:
  NewKeyboardVelocityTest() : Test("functional.midi.new-keyboard-velocity", Category::Functional) {}

  void run() override {
    MP_CHECK(mp::newKeyboardsIgnoreVelocity(), "on by default");
    MP_CHECK(mp::MidiMap::KeyboardBinding{}.ignoreVelocity, "a new mapping ignores velocity by default");
    mp::setNewKeyboardsIgnoreVelocity(false);
    MP_CHECK(!mp::MidiMap::KeyboardBinding{}.ignoreVelocity, "turned off, a new mapping plays velocity");
    {
      mp::MasterpieceProcessor proc;
      proc.setKeyboardForChannel(1, 7);
      const auto* b = proc.midiMap().keyboardBindingAt(7, 0);
      MP_CHECK(b != nullptr && !b->ignoreVelocity, "a manual put on a channel follows the setting");
    }
    // A saved mapping keeps what it was saved with.
    mp::MidiMap saved;
    mp::MidiMap::KeyboardBinding kept;
    kept.channel = 2;
    kept.keyboardId = 9;
    kept.ignoreVelocity = true;
    saved.addKeyboardBinding(kept);
    mp::MidiMap read;
    read.fromText(saved.toText());
    const auto* r = read.keyboardBindingAt(9, 0);
    MP_CHECK(r != nullptr && r->ignoreVelocity, "a saved mapping keeps its own choice");
    mp::setNewKeyboardsIgnoreVelocity(true);
  }
};
static NewKeyboardVelocityTest g_newKeyboardVelocity;

#endif
