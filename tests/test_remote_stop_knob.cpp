// A stop moved from the remote control on an organ that pairs its stops with
// their drawn knobs by name (#1786). Friesach works each stop from an undrawn
// "DelayedStop: N" switch no wiring joins to the knob: the remote moved that
// switch alone, so the knob on the console stayed, and a knob pulled on the
// console never showed on the tablet.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_api/ControlModel.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using mp::api::ControlModel;
using mp::test::Category;

namespace {

std::string organText() {
  const auto drawn = [](int id, const char* name, int image) {
    return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name +
           "</Name><Latching>Y</Latching><Clickable>Y</Clickable><Disp_ImageSetInstanceID>" + std::to_string(image) +
           "</Disp_ImageSetInstanceID></Switch>";
  };
  const auto hidden = [](int id, const char* name) {
    return "<Switch><SwitchID>" + std::to_string(id) + "</SwitchID><Name>" + name +
           "</Name><Latching>Y</Latching><Clickable>N</Clickable></Switch>";
  };
  const auto stop = [](int id, const char* name, int sw) {
    return "<Stop><StopID>" + std::to_string(id) + "</StopID><Name>" + name +
           "</Name><DivisionID>1</DivisionID><ControllingSwitchID>" + std::to_string(sw) +
           "</ControllingSwitchID></Stop>";
  };
  const auto image = [](int id) {
    return "<ImageSetInstance><ImageSetInstanceID>" + std::to_string(id) + "</ImageSetInstanceID><Name>Knob " +
           std::to_string(id) + "</Name><ImageSetID>1</ImageSetID><DisplayPageID>1</DisplayPageID><LeftXPosPixels>" +
           std::to_string(id * 100) + "</LeftXPosPixels><TopYPosPixels>10</TopYPosPixels></ImageSetInstance>";
  };
  const auto rank = [](int stop) {
    return "<StopRank><StopID>" + std::to_string(stop) +
           "</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36"
           "</MIDINoteNumOfFirstMappedDivisionInputNode><NumberOfMappedDivisionInputNodes>1"
           "</NumberOfMappedDivisionInputNodes></StopRank>";
  };
  return "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
         "<ObjectList ObjectType=\"_General\"><_General>"
         "<Identification_UniqueOrganID>1786</Identification_UniqueOrganID>"
         "<Identification_Name>Knobs paired by name</Identification_Name></_General></ObjectList>"
         "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>Great</Name></Division>"
         "</ObjectList><ObjectList ObjectType=\"DisplayPage\"><DisplayPage><PageID>1</PageID><Name>Console</Name>"
         "</DisplayPage></ObjectList><ObjectList ObjectType=\"ImageSet\"><ImageSet><ImageSetID>1</ImageSetID>"
         "<Name>Knob</Name><ClickableAreaLeftRelativeXPosPixels>0</ClickableAreaLeftRelativeXPosPixels>"
         "<ClickableAreaRightRelativeXPosPixels>80</ClickableAreaRightRelativeXPosPixels>"
         "<ClickableAreaTopRelativeYPosPixels>0</ClickableAreaTopRelativeYPosPixels>"
         "<ClickableAreaBottomRelativeYPosPixels>80</ClickableAreaBottomRelativeYPosPixels></ImageSet></ObjectList>"
         "<ObjectList ObjectType=\"ImageSetInstance\">" + image(1) + image(2) +
         "</ObjectList><ObjectList ObjectType=\"Switch\">" + drawn(1101, "01. Principal", 1) +
         drawn(1102, "02. Octave", 2) + hidden(1301, "DelayedStop: 1") + hidden(1302, "DelayedStop: 2") +
         "</ObjectList><ObjectList ObjectType=\"Stop\">" + stop(1, "01. Principal", 1301) +
         stop(2, "02. Octave", 1302) + "</ObjectList><ObjectList ObjectType=\"StopRank\">" + rank(1) + rank(2) +
         "</ObjectList><ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank></ObjectList>"
         "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
         "<NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList></Hauptwerk>";
}

// Every stop of the organ, both ways: the remote's stop moves the knob drawn
// on the console, and the knob moves the remote's stop. What is wrong, or "".
std::string checkStops(mp::MasterpieceProcessor& proc, int& checked) {
  juce::AudioBuffer<float> buf(2, 256);
  juce::MidiBuffer none;
  ControlModel m(proc);
  mp::api::Error e;
  const juce::var list = m.list(mp::api::Type::Switch, e);
  std::string wrong;
  for (const auto& s : proc.stopList()) {
    const mp::Id knob = proc.stopKnobFor(s.stopId), own = proc.organModel().stops.at(s.stopId).controllingSwitchId;
    if (!s.playable || knob == 0) continue;
    ++checked;
    int at = -1;
    for (const auto& item : *list["items"].getArray()) {
      const auto id = static_cast<mp::Id>(static_cast<juce::int64>(item["odfId"]));
      if (id == knob) at = static_cast<int>(item["index"]);
      if (id == own && own != knob) wrong += s.name + " is listed twice; ";
    }
    if (at < 0) {
      wrong += s.name + " has no knob on the remote; ";
      continue;
    }
    if (m.describe(mp::api::Type::Switch, at, e)["role"].toString() != "stop")
      wrong += s.name + " is not a stop on the remote; ";
    const bool was = proc.switchEngaged(knob);
    int v = was ? 0 : 1;
    m.set(mp::api::Type::Switch, at, v);
    proc.processBlock(buf, none);
    if (proc.shownSwitchEngaged(knob) == was) wrong += s.name + " leaves the console's knob; ";
    if (!was && !proc.stopEngaged(s.stopId)) wrong += s.name + " is not drawn; ";
    proc.setSwitchEngaged(knob, was);
    proc.processBlock(buf, none);
    int read = -1;
    if (!m.get(mp::api::Type::Switch, at, read, e) || read != (was ? 1 : 0))
      wrong += s.name + " stays on the remote; ";
  }
  return wrong;
}

}  // namespace

class RemoteStopKnobTest final : public mp::test::Test {
public:
  RemoteStopKnobTest() : Test("functional.api.stop-knob-by-name", Category::Functional) {}
  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-remote-stop-knob");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto file = dir.getChildFile("knobs.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(organText().c_str()));
    {
      mp::MasterpieceProcessor proc;
      const auto settings = proc.settingsFileFor(file);
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      MP_CHECK(proc.playerSwitchFor(1301) == 1301 && proc.stopKnobFor(1) == 1101, "stops paired with knobs by name");
      int checked = 0;
      const auto wrong = checkStops(proc, checked);
      MP_CHECK(checked == 2, "both stops are on the console");
      MP_CHECK(wrong.empty(), wrong);
      settings.deleteFile();
    }
    dir.deleteRecursively();
    // The set itself, where there is one.
    if (const char* odf = std::getenv("MP_REMOTE_STOPS_ODF")) {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 0, true).ok, "the set loads");
      int checked = 0;
      const auto wrong = checkStops(proc, checked);
      std::printf("      %d stops: %s\n", checked, wrong.empty() ? "all follow" : wrong.c_str());
      MP_CHECK(checked > 0 && wrong.empty(), wrong);
    }
  }
};
static RemoteStopKnobTest g_remoteStopKnob;

#endif
