// A stop voiced from its right-click menu (#1391): the ranks its switch
// sounds, and the volume, treble and bass written on each of them.
#include "MpTest.h"

#include <cmath>
#include "../src/mp_audio/VoicingSelection.h"

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_ui/StopVoicing.h"
#endif

namespace {

class StopVoicingTest final : public mp::test::Test {
public:
  StopVoicingTest() : Test("unit.voicing.stop-menu", mp::test::Category::Functional) {}
  void run() override {
    mp::OrganModel model;
    for (const mp::Id r : {11, 12, 13}) model.ranks[r].rankId = r;
    auto& trumpet = model.stops[1];
    trumpet.controllingSwitchId = 100;
    trumpet.ranks.push_back({});
    trumpet.ranks.back().rankId = 11;
    trumpet.ranks.push_back({});
    trumpet.ranks.back().rankId = 12;
    auto& twin = model.stops[2];  // a second stop on the same switch
    twin.controllingSwitchId = 100;
    twin.ranks.push_back({});
    twin.ranks.back().rankId = 12;
    twin.ranks.push_back({});
    twin.ranks.back().rankId = 13;
    const auto ranks = mp::ranksOfSwitch(model, 100);
    MP_CHECK(ranks.size() == 3, "every rank of the switch's stops, each once: " + std::to_string(ranks.size()));
    MP_CHECK(mp::ranksOfSwitch(model, 200).empty(), "a switch that sounds nothing has no ranks");
    // A knob whose own switch follows into the stop's (#1442): 300 -> 310 -> 100.
    auto link = [&](mp::Id from, mp::Id to, bool inverted) {
      mp::SwitchLinkage l;
      l.sourceSwitchId = from;
      l.destSwitchId = to;
      l.sourceWhenEngaged = !inverted;
      model.switchLinkages.push_back(l);
    };
    link(300, 310, false);
    link(310, 100, false);
    MP_CHECK(mp::ranksOfSwitch(model, 300).size() == 3, "a knob reaches its stop through the wiring: " +
                                                            std::to_string(mp::ranksOfSwitch(model, 300).size()));
    link(400, 100, true);
    MP_CHECK(mp::ranksOfSwitch(model, 400).empty(), "an inverting link is not followed");
    MP_CHECK(mp::ranksOfSwitch(model, 0).empty(), "no switch, no ranks");
    // A knob that works its stop through a delay (#1503, Friesach): knob 500
    // conditions ramp 900, whose top stage engages the stop's switch 100.
    {
      mp::ContinuousControlLinkage ramp;
      ramp.sourceControlId = 901;
      ramp.destControlId = 900;
      ramp.conditionSwitchId = 500;
      model.controlLinkages.push_back(ramp);
      mp::ContinuousControlStageSwitch top;
      top.controlId = 900;
      top.value = 127;
      top.controlledSwitchId = 100;
      top.engageWhenIncreasing = true;
      model.controlStageSwitches.push_back(top);
      MP_CHECK(mp::ranksOfSwitch(model, 500).size() == 3, "a knob reaches its stop through a delay: " +
                                                              std::to_string(mp::ranksOfSwitch(model, 500).size()));
    }

#ifdef MP_TEST_HAS_AUDIO
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    mp::ui::StopVoicing window(proc, {11, 12}, "Trompette");
    window.setSize(300, 190);
    window.level().setValue(-4.0, juce::sendNotificationSync);
    window.treble().setValue(3.0, juce::sendNotificationSync);
    window.bass().setValue(-2.0, juce::sendNotificationSync);
    for (const mp::Id r : {11, 12}) {
      const auto v = proc.voicing().live().rank(r);
      MP_CHECK(v.gainDb == -4.0f && v.brightnessDb == 3.0f && v.bassDb == -2.0f,
               "rank " + std::to_string(r) + " takes the volume, treble and bass");
    }
    MP_CHECK(proc.voicing().live().rank(13).isNeutral(), "a rank of another stop is left alone");
    mp::ui::StopVoicing again(proc, {11, 12}, "Trompette");
    // A slider snaps to its 0.1 steps counted from its lowest value: -4 reads back
    // within a rounding error of -4.
    MP_CHECK(std::abs(again.level().getValue() + 4.0) < 0.05 && std::abs(again.treble().getValue() - 3.0) < 0.05,
             "the window opens on the stop's values");
#endif
  }
};
static StopVoicingTest g_stopVoicing;

}  // namespace
