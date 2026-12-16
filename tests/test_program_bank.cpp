// A program change in a bank (#1395): the bank reads as one number, 0 to
// 16383, from its two Bank Select bytes, and a typed "21 bank 1024" comes
// back as the same program.
#include "MpTest.h"
#include "../src/mp_control/MidiMap.h"

namespace {

class ProgramBankTest final : public mp::test::Test {
public:
  ProgramBankTest() : Test("unit.midi.program-bank", mp::test::Category::Functional) {}
  void run() override {
    const int p = mp::bankedProgram(8, 0, 20);
    MP_CHECK(mp::programBank(p) == 1024, "bank 8:0 is bank 1024");
    MP_CHECK(mp::programText(p) == "21 bank 1024", "shown as one number, got " + mp::programText(p));
    MP_CHECK(mp::programText(20) == "21", "a program with no bank, got " + mp::programText(20));
    MP_CHECK(mp::parseProgramText("21 bank 1024") == p, "typed back");
    MP_CHECK(mp::parseProgramText("21") == 20, "a program alone");
    MP_CHECK(mp::parseProgramText("5 bank 3") == mp::bankedProgram(0, 3, 4), "bank 3 is LSB 3");
    MP_CHECK(mp::parseProgramText("128 bank 16383") == mp::bankedProgram(127, 127, 127), "the highest");
    MP_CHECK(mp::parseProgramText("0") == -1 && mp::parseProgramText("129") == -1 &&
                 mp::parseProgramText("1 bank 16384") == -1 && mp::parseProgramText("x") == -1,
             "out of range or unreadable: -1");
    for (int n = 0; n <= mp::bankedProgram(127, 127, 127); n += 97)
      MP_CHECK(mp::parseProgramText(mp::programText(n)) == n, "round trip " + std::to_string(n));
  }
};
static ProgramBankTest g_programBank;

}  // namespace
