// The stops page of Organ settings: what leaves every stop out, and when its
// button asks for a load.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/OrganSettings.h"

#include <set>
#include <string>

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::SmallOrgan;
using mp::ui::StopsLoadPanel;

// Two manuals, the coupler II to I as a stop with no pipes, on switch 1190.
void addCoupler(const juce::File& odf) {
  auto text = odf.loadFileAsString();
  text = text.replace("</ObjectList><ObjectList ObjectType=\"Stop\">",
                      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID>"
                      "<DestIsKeyboardNotDivision>Y</DestIsKeyboardNotDivision><DestKeyboardID>702</DestKeyboardID>"
                      "<ConditionSwitchID>1190</ConditionSwitchID>"
                      "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
                      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
                      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys>"
                      "</KeyAction></ObjectList><ObjectList ObjectType=\"Stop\">");
  text = text.replace("</ObjectList><ObjectList ObjectType=\"StopRank\">",
                      "<Stop><StopID>950</StopID><Name>II to I</Name><DivisionID>801</DivisionID>"
                      "<ControllingSwitchID>1190</ControllingSwitchID></Stop>"
                      "</ObjectList><ObjectList ObjectType=\"StopRank\">");
  odf.replaceWithText(text, false, false, "\n");
}

juce::TextButton* button(juce::Component& in, const juce::String& text) {
  for (auto* child : in.getChildren()) {
    if (auto* b = dynamic_cast<juce::TextButton*>(child); b != nullptr && b->getButtonText() == text) return b;
    if (auto* b = button(*child, text); b != nullptr) return b;
  }
  return nullptr;
}
void press(juce::Component& in, const juce::String& text) {
  auto* b = button(in, text);
  MP_CHECK(b != nullptr && b->isEnabled(), "the button " + text.toStdString() + " is there");
  b->onClick();
}

// The load that the page's button asks for: what was chosen is saved first.
bool reload(mp::MasterpieceProcessor& p, const SmallOrgan& organ) {
  p.saveEverythingPending();
  return p.loadOrgan(organ.odf, 0, false).ok;
}

std::string ids(const std::set<mp::Id>& s) {
  std::string out;
  for (const mp::Id id : s) out += (out.empty() ? "" : " ") + std::to_string(id);
  return out;
}

class CouplersStayTest final : public mp::test::Test {
public:
  CouplersStayTest() : Test("functional.ui.stops-page.couplers", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-stops-couplers", 2, 7158);
    addCoupler(organ.odf);
    Hands h(organ.odf);
    auto& p = h.proc;
    p.setStopEngaged(902, false);
    p.setStopEngaged(950, false);
    {
      StopsLoadPanel page(p, {});
      page.setSize(900, 600);
      press(page, "No stops");
      MP_CHECK(ids(p.excludedStops()) == "901 902", "No stops leaves out the stops with pipes: " + ids(p.excludedStops()));
      press(page, "Only the stops drawn now");
      MP_CHECK(ids(p.excludedStops()) == "902", "drawn now: the one that is not drawn: " + ids(p.excludedStops()));
      press(page, "All stops");
      MP_CHECK(p.excludedStops().empty(), "All stops: " + ids(p.excludedStops()));
    }
    // A choice saved with the coupler among the stops left out.
    p.setExcludedStops({902, 950});
    MP_CHECK(reload(p, organ), "the organ loads with them left out");
    MP_CHECK(!p.stopLoaded(902) && p.unloadedSwitches().count(1102) == 1, "the stop is not loaded");
    MP_CHECK(p.stopLoaded(950) && p.unloadedSwitches().count(1190) == 0, "the coupler works as ever");
    p.setStopEngaged(950, true);
    MP_CHECK(p.switchEngaged(1190), "and can be drawn");
  }
};
CouplersStayTest g_couplersStay;

class LoadedChoiceTest final : public mp::test::Test {
public:
  LoadedChoiceTest() : Test("functional.ui.stops-page.loaded-choice", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan organ("mp-stops-choice", 2, 7159);
    Hands h(organ.odf);
    auto& p = h.proc;
    const auto asks = [&p] { return StopsLoadPanel(p, {}).choicePending(); };
    MP_CHECK(!asks(), "nothing left out, nothing to load");
    // The only rank of a stop, left out by itself.
    p.setExcludedRanks({202});
    MP_CHECK(asks(), "a rank left out waits for a load");
    MP_CHECK(reload(p, organ) && !p.stopLoaded(902), "loaded, its stop has no pipes");
    MP_CHECK(!asks(), "and nothing is left to load");
    p.setExcludedRanks({});
    MP_CHECK(asks(), "the rank chosen again waits for a load");
    MP_CHECK(reload(p, organ) && p.stopLoaded(902) && !asks(), "and is there after it");
    // A rank held in mono is a choice as well.
    p.setMonoRanks({201});
    MP_CHECK(asks(), "a rank in mono waits for a load");
    MP_CHECK(reload(p, organ) && !asks(), "and that is done too");
  }
};
LoadedChoiceTest g_loadedChoice;

}  // namespace

#endif
