// A program built on the engine opens only its own organs: its gate refuses
// any other file, with the reason, and lets its own through.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_ui/Settings.h"

using mp::test::Category;

class OrganGateTest final : public mp::test::Test {
public:
  OrganGateTest() : Test("functional.ui.organ-gate", Category::Functional) {}

  void run() override {
    const juce::File sampleSet("C:/organs/Friesach.organ"), source("C:/data/Symphonic.synth.organ"),
        copy("C:/settings/organs/Symphonic.organ");
    juce::String refusal;
    MP_CHECK(mp::ui::gatedOrgan(sampleSet, refusal) == sampleSet && refusal.isEmpty(),
             "with no gate every organ opens");

    mp::ui::setOrganGate([&](const juce::File& chosen, juce::String& r) {
      if (chosen == source) return copy;
      r = "not a synthetic organ";
      return juce::File();
    });
    MP_CHECK(mp::ui::gatedOrgan(source, refusal) == copy && refusal.isEmpty(),
             "the program's own organ opens its playable copy");
    MP_CHECK(mp::ui::gatedOrgan(sampleSet, refusal) == juce::File() && refusal == "not a synthetic organ",
             "any other organ is refused, with the reason");
    mp::ui::setOrganGate({});
  }
};
static OrganGateTest g_organGate;

#endif
