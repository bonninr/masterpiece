// The swell boxes open with their organ, and stay where the player or the
// host's automation left them when the plug-in's window opens. A level the
// organ remembers keeps its place.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/Ui.h"

#include <memory>
#include <string>

namespace {

using mp::test::Category;
using mp::test::SmallOrgan;

constexpr int kSwell = 9, kLevel = 10;

juce::String list(const char* type, const juce::String& rows) {
  return "<ObjectList ObjectType=\"" + juce::String(type) + "\">" + rows + "</ObjectList>";
}

juce::String shoes() {
  return list("ContinuousControl",
              "<ContinuousControl><ControlID>9</ControlID><Name>Swell shoe</Name></ContinuousControl>"
              "<ContinuousControl><ControlID>10</ControlID><Name>Blower level</Name><ImageSetInstanceID>77"
              "</ImageSetInstanceID><RememberStateFromLastLoad>Y</RememberStateFromLastLoad>"
              "<DefaultValue>50</DefaultValue></ContinuousControl>") +
         list("Enclosure",
              "<Enclosure><EnclosureID>1</EnclosureID><Name>Swell</Name><ShutterPositionContinuousControlID>9"
              "</ShutterPositionContinuousControlID></Enclosure>"
              "<Enclosure><EnclosureID>2</EnclosureID><Name>Blower</Name><ShutterPositionContinuousControlID>10"
              "</ShutterPositionContinuousControlID></Enclosure>");
}

// The load opens them, where this tree has a word for it.
template <typename Processor>
void openBoxes(Processor& proc) {
  if constexpr (requires { proc.openSwellBoxes(); }) proc.openSwellBoxes();
}

class WindowLeavesTheSwellTest final : public mp::test::Test {
public:
  WindowLeavesTheSwellTest() : Test("functional.plugin.window-leaves-the-swell", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-window-swell", 1, 7180, false, {}, shoes());
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads with the window closed");
    proc.setContinuousControl(kSwell, 40);
    for (const char* time : {"once", "again"}) {
      std::unique_ptr<juce::AudioProcessorEditor> window(proc.createEditor());
      MP_CHECK(window != nullptr, "the window opens");
      const int at = proc.continuousControlValue(kSwell);
      MP_CHECK(at == 40, std::string("the window opened ") + time + ": the box stays at 40, got " + std::to_string(at));
    }
  }
};
static WindowLeavesTheSwellTest g_windowLeavesTheSwell;

class SwellOpensWithTheOrganTest final : public mp::test::Test {
public:
  SwellOpensWithTheOrganTest() : Test("functional.plugin.swell-opens-with-the-organ", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-swell-opens", 1, 7181, false, {}, shoes());
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
    const int level = proc.continuousControlValue(kLevel);
    openBoxes(proc);
    MP_CHECK(proc.continuousControlValue(kSwell) == 127,
             "the box is open, at " + std::to_string(proc.continuousControlValue(kSwell)));
    MP_CHECK(proc.continuousControlValue(kLevel) == level,
             "a level the organ remembers stays at " + std::to_string(level) + ", got " +
                 std::to_string(proc.continuousControlValue(kLevel)));
  }
};
static SwellOpensWithTheOrganTest g_swellOpensWithTheOrgan;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
