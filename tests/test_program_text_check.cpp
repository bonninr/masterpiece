// A program typed into a MIDI event's number box (#1428): "21" or "21 bank
// 1024" is taken, and text that names no program changes nothing. It used to
// become program 1 without a word.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_control/MidiMap.h"
#include "../src/mp_ui/MidiEventDialog.h"

using mp::test::Category;

class ProgramTextCheckTest final : public mp::test::Test {
public:
  ProgramTextCheckTest() : Test("functional.midi.program-text-checked", Category::Functional) {}

  void run() override {
    using mp::MidiSourceKind;
    using mp::ui::MidiEventDialog;
    const int previous = mp::bankedProgram(8, 0, 20);  // "21 bank 1024"
    bool valid = false;
    MP_CHECK(MidiEventDialog::numberFrom(MidiSourceKind::ProgramChange, 0, "5 bank 3", previous, &valid) ==
                     mp::bankedProgram(0, 3, 4) && valid,
             "a program and bank typed are taken");
    MP_CHECK(MidiEventDialog::numberFrom(MidiSourceKind::ProgramChange, 0, "7", previous, &valid) == 6 && valid,
             "a program alone is taken");
    for (const char* bad : {"abc", "0", "129", "5 bank 16384", "5 bank", "5x", "", "bank 3"}) {
      valid = true;
      const int n = MidiEventDialog::numberFrom(MidiSourceKind::ProgramChange, 0, bad, previous, &valid);
      MP_CHECK(n == previous && !valid, std::string("\"") + bad + "\" changes nothing, got " + std::to_string(n));
    }
    // A program chosen from the list: its item.
    MP_CHECK(MidiEventDialog::numberFrom(MidiSourceKind::ProgramChange, 10, "10", previous, &valid) == 9 && valid,
             "a program from the list");
    MP_CHECK(MidiEventDialog::numberFrom(MidiSourceKind::Note, 61, "C#4", previous, &valid) == 60 && valid,
             "a note from the list");
  }
};
static ProgramTextCheckTest g_programTextCheck;

#endif
