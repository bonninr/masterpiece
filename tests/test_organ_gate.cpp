// A program built on the engine plays its own organs: its gate can keep a
// file from opening, open it without its sound, or let it load whole.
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
    bool graphicsOnly = false;
    juce::String note;
    MP_CHECK(mp::ui::gatedOrgan(sampleSet, graphicsOnly, note) == sampleSet && !graphicsOnly && note.isEmpty(),
             "with no gate every organ opens with its sound");

    mp::ui::setOrganGate([&](const juce::File& chosen, juce::String& n) {
      if (chosen == source) return copy;
      if (chosen.getFileName().startsWith("Keep")) return juce::File();
      n = "synthetic organs only";
      return chosen;
    });
    graphicsOnly = false;
    MP_CHECK(mp::ui::gatedOrgan(source, graphicsOnly, note) == copy && !graphicsOnly,
             "a synthetic organ opens its playable copy, with its sound");
    graphicsOnly = false;
    MP_CHECK(mp::ui::gatedOrgan(sampleSet, graphicsOnly, note) == sampleSet && graphicsOnly &&
                 note == "synthetic organs only",
             "a sample set opens without its sound, and the note says why");
    graphicsOnly = false;
    MP_CHECK(mp::ui::gatedOrgan(juce::File("C:/organs/Keep.organ"), graphicsOnly, note) == juce::File(),
             "a file the gate keeps out opens nothing");
    mp::ui::setOrganGate({});
  }
};
static OrganGateTest g_organGate;

#endif
