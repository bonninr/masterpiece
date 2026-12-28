// A stop with a reversible piston wired into its own switch beside its knob, as
// Clarendon's Bourdon 32 and Contra Posaune 32 are. The piston springs back and
// turns the stop over. The knob is the one that stays: the stop list draws the
// stop with it, a general and General cancel find it. A stop whose only control
// is such a piston keeps it.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <string>

namespace {

using mp::test::Category;

std::string sw(int id, const char* name, bool latching, int image) {
  return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name + "</Name><Latching>" +
         (latching ? "Y" : "N") + "</Latching><Clickable>" + (image ? "Y" : "N") + "</Clickable>" +
         (image ? "<Disp_ImageSetInstanceID>" + std::to_string(image) + "</Disp_ImageSetInstanceID>" : std::string()) +
         "</Switch>";
}

// Actions 1 and 2 follow the source, 3 and 7 turn the switch over at each press.
std::string link(int from, int to, int engage = 1, int release = 2) {
  return "<SwitchLinkage><SourceSwitchID>" + std::to_string(from) + "</SourceSwitchID><DestSwitchID>" +
         std::to_string(to) + "</DestSwitchID><SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
         "<EngageLinkActionCode>" + std::to_string(engage) + "</EngageLinkActionCode><DisengageLinkActionCode>" +
         std::to_string(release) + "</DisengageLinkActionCode></SwitchLinkage>";
}

std::string stop(int id, const char* name, int node) {
  return "<Stop><StopID>" + std::to_string(id) + "</StopID><Name>" + name + "</Name><DivisionID>1</DivisionID>"
         "<ControllingSwitchID>" + std::to_string(node) + "</ControllingSwitchID></Stop>";
}

std::string organText() {
  return "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
         "<ObjectList ObjectType=\"_General\"><_General>"
         "<Identification_UniqueOrganID>32</Identification_UniqueOrganID>"
         "<Identification_Name>A reversible beside a knob</Identification_Name></_General></ObjectList>"
         "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>Pedal</Name></Division></ObjectList>"
         "<ObjectList ObjectType=\"Switch\">" +
         sw(1, "Reversible: Bourdon 32", false, 1) + sw(2001, "Bourdon 32", true, 0) +
         sw(10069, "Knob: Bourdon 32", true, 2) + sw(10068, "StopNode Bourdon 32", false, 0) +
         sw(2, "Touch: Flute 8", false, 3) + sw(2002, "Flute 8", true, 0) + sw(10071, "StopNode Flute 8", false, 0) +
         "</ObjectList><ObjectList ObjectType=\"SwitchLinkage\">" +
         // The piston's wire first, as the set lists it.
         link(1, 2001, 3, 7) + link(10069, 2001) + link(2001, 10069) + link(2001, 10068) +
         link(2, 2002, 3, 7) + link(2002, 10071) +
         "</ObjectList><ObjectList ObjectType=\"Stop\">" + stop(1, "Bourdon 32", 10068) + stop(2, "Flute 8", 10071) +
         "</ObjectList></Hauptwerk>";
}

class ReversibleKnobTest final : public mp::test::Test {
public:
  ReversibleKnobTest() : Test("functional.control.reversible-beside-knob", Category::Functional) {}
  void run() override {
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-reversible-knob");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("reversible.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(organText().c_str()));
    for (const auto kind : {mp::OrganNetwork::Kind::Legacy, mp::OrganNetwork::Kind::Event}) {
      mp::MasterpieceProcessor proc;
      proc.setNetworkOverride(kind);
      const juce::File settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer none;
      const auto play = [&] { for (int i = 0; i < 4; ++i) proc.processBlock(buf, none); };
      play();

      MP_CHECK(proc.stopKnobFor(1) == 10069, "the knob that stays is the stop's");
      MP_CHECK(proc.stopKnobFor(2) == 2, "a stop with nothing but a piston has the piston");

      proc.setStopEngaged(1, true);
      play();
      MP_CHECK(proc.stopEngaged(1) && proc.switchEngaged(10069), "the stop list draws the stop and its knob");
      proc.setStopEngaged(1, false);
      play();
      MP_CHECK(!proc.stopEngaged(1) && !proc.switchEngaged(10069), "and puts both in");

      proc.setSwitchEngaged(1, true);
      proc.setSwitchEngaged(1, false);
      play();
      MP_CHECK(proc.stopEngaged(1) && proc.switchEngaged(10069), "the piston still draws the stop");
      proc.setCaptureMode(true);
      proc.pressGeneral(1);
      proc.setCaptureMode(false);
      proc.pressGeneralCancel();
      play();
      MP_CHECK(!proc.stopEngaged(1) && !proc.switchEngaged(10069), "General cancel puts it in");
      proc.pressGeneral(1);
      play();
      MP_CHECK(proc.stopEngaged(1) && proc.switchEngaged(10069), "a general draws it again");
      settings.deleteFile();
      proc.combinationFileFor(file).deleteFile();
    }
    dir.deleteRecursively();
  }
};
ReversibleKnobTest g_reversibleKnob;

}  // namespace

#endif
