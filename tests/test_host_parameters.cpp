// The parameters a plugin host automates (#1465): a fixed pool whose ids hold
// on every organ, named after the organ loaded, applied once the block is
// over, read back from the organ, and kept in the host project.
#include "MpTest.h"
#include "../src/mp_core/TestSound.h"
#include "../src/mp_core/Utf8Path.h"
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/HostParameters.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#endif

#include <cmath>
#include <filesystem>
#include <set>
#include <string>

namespace {

#ifdef MP_TEST_HAS_AUDIO
namespace fs = std::filesystem;
using mp::test::Category;

mp::Id firstRank(const mp::MasterpieceProcessor& p) {
  mp::Id first = 0;
  for (const auto& [id, r] : p.organModel().ranks) {
    (void)r;
    if (first == 0 || id < first) first = id;
  }
  return first;
}

juce::String idAt(juce::AudioProcessor& p, int i) {
  auto* w = dynamic_cast<juce::AudioProcessorParameterWithID*>(p.getParameters()[i]);
  return w != nullptr ? w->paramID : juce::String();
}

class HostParametersTest final : public mp::test::Test {
public:
  HostParametersTest() : Test("functional.plugin.host-parameters", Category::Functional) {}
  void run() override {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "mp_host_parameters";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    mp::TestSoundOptions o;
    o.firstKey = 36;
    o.lastKey = 48;
    o.keyStep = 6;
    o.roomSeconds = 1.0;
    const mp::TestSoundResult made = mp::writeTestSound(mp::utf8Of(dir), o);
    MP_CHECK(made.ok, "the organ is written: " + made.error);
    const juce::File odf(juce::String::fromUTF8(made.organFile.u8string().c_str()));

    juce::MemoryBlock saved;
    juce::StringArray ids;
    {
      mp::MasterpieceProcessor proc;
      auto& hp = proc.hostParameters();
      const auto& all = proc.getParameters();
      MP_CHECK(hp.size() >= 900 && hp.size() <= 1000, "about a thousand slots, got " + std::to_string(hp.size()));
      MP_CHECK(all.size() == hp.size() + 2, "after the two the processor had");
      MP_CHECK(idAt(proc, 0) == "masterGain" && idAt(proc, 1) == "simpleWavOnly", "which keep their places");
      std::set<juce::String> unique;
      for (int i = 0; i < all.size(); ++i) {
        ids.add(idAt(proc, i));
        unique.insert(ids[i]);
      }
      MP_CHECK(static_cast<int>(unique.size()) == all.size(), "every id once");
      MP_CHECK(hp.slotOf("reg001") >= 0 && hp.slotOf("reg256") >= 0 && hp.slotOf("swell1") >= 0 &&
                   hp.slotOf("crescendo") >= 0 && hp.slotOf("general64") >= 0 && hp.slotOf("cancel") >= 0 &&
                   hp.slotOf("rank200tuning") >= 0 && hp.slotOf("pair16level") >= 0 &&
                   hp.slotOf("transpose") >= 0 && hp.slotOf("reverb") >= 0,
               "registration, swells, pistons, ranks, outputs, transpose and reverb");
      auto& reg1 = hp.parameter(hp.slotOf("reg001"));
      auto& reg2 = hp.parameter(hp.slotOf("reg002"));
      auto& rank = hp.parameter(hp.slotOf("rank001level"));
      auto& pan = hp.parameter(hp.slotOf("rank001pan"));
      auto& tuning = hp.parameter(hp.slotOf("rank001tuning"));
      auto& transpose = hp.parameter(hp.slotOf("transpose"));
      auto& reverb = hp.parameter(hp.slotOf("reverb"));
      auto& cancel = hp.parameter(hp.slotOf("cancel"));
      hp.update();
      MP_CHECK(reg1.getName(100) == "unused" && transpose.getName(100) == "Transpose",
               "with no organ the registration is unused, transpose is there");

      proc.prepareToPlay(44100.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      hp.update();
      MP_CHECK(reg1.getName(100) != "unused", "the first slot is named after the stop: " + reg1.getName(100).toStdString());
      MP_CHECK(reg2.getName(100) == "unused", "the second has nothing behind it");
      MP_CHECK(hp.parameter(hp.slotOf("swell1")).getName(100) != "unused", "the swell has its slot");
      MP_CHECK(rank.getName(100).endsWith(" level") && pan.getName(100).endsWith(" pan") &&
                   tuning.getName(100).endsWith(" tuning"),
               "the rank's slots are named after it: " + rank.getName(100).toStdString());
      for (int i = 0; i < all.size(); ++i) MP_CHECK(idAt(proc, i) == ids[i], "no id moves with the organ");

      const auto& stops = proc.organModel().stops;
      MP_CHECK(stops.size() == 1, "one stop");
      const mp::Id stop = stops.begin()->first;
      MP_CHECK(proc.stopEngaged(stop) && reg1.getValue() == 1.0f, "the stop is drawn and its slot reads on");

      juce::AudioBuffer<float> buf(2, 256);
      const auto peak = [&](int blocks) {
        float p = 0.0f;
        for (int b = 0; b < blocks; ++b) {
          buf.clear();
          juce::MidiBuffer midi;
          if (b == 0) midi.addEvent(juce::MidiMessage::noteOn(2, 42, 0.8f), 0);
          if (b == blocks / 2) midi.addEvent(juce::MidiMessage::noteOff(2, 42), 0);
          proc.processBlock(buf, midi);
          p = std::max(p, buf.getMagnitude(0, buf.getNumSamples()));
        }
        // Released and rung out.
        for (int b = 0; b < 200; ++b) {
          buf.clear();
          juce::MidiBuffer none;
          proc.processBlock(buf, none);
        }
        return p;
      };
      MP_CHECK(peak(40) > 0.01f, "the organ sounds");

      // As a host sets it: the value is kept, the organ moves once the block
      // is over and the message thread takes it.
      reg1.setValue(0.0f);
      MP_CHECK(proc.stopEngaged(stop), "nothing moves inside the host's call");
      hp.update();
      MP_CHECK(!proc.stopEngaged(stop), "the stop is retired");
      const float off = peak(40);
      MP_CHECK(off < 2.0e-3f, "and the organ is silent, peak " + std::to_string(off));
      reg1.setValue(1.0f);
      hp.update();
      MP_CHECK(proc.stopEngaged(stop) && peak(40) > 0.01f, "drawn again, it sounds");

      const mp::Id rankId = firstRank(proc);
      const int live = proc.liveRankIndexOf(rankId);
      rank.setValue(0.0f);
      pan.setValue(0.75f);
      tuning.setValue(0.6f);
      transpose.setValue(14.0f / 24.0f);
      reverb.setValue(0.25f);
      hp.update();
      // The fader glides to 0 over a few blocks, so a fast turn does not
      // click; the note starts once it is down.
      for (int b = 0; b < 20; ++b) {
        buf.clear();
        juce::MidiBuffer none;
        proc.processBlock(buf, none);
      }
      MP_CHECK(live >= 0 && proc.liveRankLevel(live) == 0, "the rank's level is down");
      const auto pv = proc.voicing().live().rank(rankId);
      MP_CHECK(std::abs(pv.balance - 0.5f) < 1.0e-4f, "panned half right, got " + std::to_string(pv.balance));
      MP_CHECK(std::abs(pv.tuningCents - 10.0f) < 1.0e-3f, "ten cents sharp, got " + std::to_string(pv.tuningCents));
      MP_CHECK(proc.transpose() == 2, "transposed two semitones up");
      MP_CHECK(std::abs(proc.convolver().mix() - 0.25f) < 1.0e-4f, "the room at a quarter");
      MP_CHECK(peak(40) < 2.0e-3f, "the rank at 0 is silent");
      rank.setValue(1.0f);
      hp.update();
      MP_CHECK(proc.liveRankLevel(live) == 127, "and back up");

      // The organ moved by the window, a piston or MIDI: the slot follows.
      proc.setTranspose(-3);
      proc.setStopEngaged(stop, false);
      hp.update();
      MP_CHECK(transpose.getText(transpose.getValue(), 10) == "-3", "the slot reads -3");
      MP_CHECK(reg1.getValue() == 0.0f, "the slot reads the stop off");
      proc.setStopEngaged(stop, true);
      hp.update();
      MP_CHECK(reg1.getValue() == 1.0f, "and on again");

      // The general cancel, pressed by a move from off to on.
      cancel.setValue(1.0f);
      hp.update();
      MP_CHECK(!proc.stopEngaged(stop), "the cancel retires the stop");
      cancel.setValue(0.0f);
      reg1.setValue(1.0f);
      hp.update();
      MP_CHECK(proc.stopEngaged(stop), "a release presses nothing");

      // A project saved with the stop off, a level and a transpose.
      reg1.setValue(0.0f);
      rank.setValue(64.0f / 127.0f);
      transpose.setValue(17.0f / 24.0f);
      hp.update();
      proc.getStateInformation(saved);
      proc.settingsFileFor(odf).deleteFile();
    }
    {
      // The project opened again: the organ comes back as it was left.
      mp::MasterpieceProcessor proc;
      auto& hp = proc.hostParameters();
      for (int i = 0; i < proc.getParameters().size(); ++i)
        MP_CHECK(idAt(proc, i) == ids[i], "the same ids in a new instance");
      proc.prepareToPlay(44100.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      // Whatever the organ kept from last time, moved away from the project's.
      const mp::Id stop = proc.organModel().stops.begin()->first;
      const mp::Id rankId = firstRank(proc);
      proc.setStopEngaged(stop, true);
      proc.setLiveRankLevel(proc.liveRankIndexOf(rankId), 127);
      proc.setTranspose(0);
      hp.update();
      MP_CHECK(proc.stopEngaged(stop) && hp.parameter(hp.slotOf("reg001")).getValue() == 1.0f, "the stop drawn");
      proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
      MP_CHECK(hp.parameter(hp.slotOf("reg001")).getValue() == 0.0f, "the host reads the project's value at once");
      hp.update();
      MP_CHECK(!proc.stopEngaged(stop), "the stop is off as saved");
      MP_CHECK(proc.liveRankLevel(proc.liveRankIndexOf(rankId)) == 64, "the rank's level as saved");
      MP_CHECK(proc.transpose() == 5, "the transpose as saved");
      proc.settingsFileFor(odf).deleteFile();
    }
    fs::remove_all(dir, ec);
  }
};
HostParametersTest g_hostParameters;

// A level the Mixer raises above as voiced: the host reads the top of its
// parameter, and the project brings the level back. An output or a general
// added with the organ open gets its parameter at once.
class HostLevelsTest final : public mp::test::Test {
public:
  HostLevelsTest() : Test("functional.plugin.host-levels", Category::Functional) {}
  void run() override {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "mp_host_levels";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    mp::TestSoundOptions o;
    o.firstKey = 36;
    o.lastKey = 48;
    o.keyStep = 6;
    o.roomSeconds = 0.5;
    const mp::TestSoundResult made = mp::writeTestSound(mp::utf8Of(dir), o);
    MP_CHECK(made.ok, "the organ is written: " + made.error);
    const juce::File odf(juce::String::fromUTF8(made.organFile.u8string().c_str()));
    juce::MemoryBlock saved;
    {
      mp::MasterpieceProcessor proc;
      auto& hp = proc.hostParameters();
      auto& rank = hp.parameter(hp.slotOf("rank001level"));
      auto& first = hp.parameter(hp.slotOf("pair01level"));
      proc.prepareToPlay(44100.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      hp.update();
      const int live = proc.liveRankIndexOf(firstRank(proc));
      proc.setLiveRankLevel(live, 180);
      proc.setLivePairLevel(0, 160);
      hp.update();
      MP_CHECK(rank.getValue() == 1.0f && first.getValue() == 1.0f,
               "raised levels read 1, got " + std::to_string(rank.getValue()) + " and " + std::to_string(first.getValue()));
      MP_CHECK(proc.liveRankLevel(live) == 180 && proc.livePairLevel(0) == 160, "and stay raised");
      proc.getStateInformation(saved);
      rank.setValue(0.5f);
      hp.update();
      MP_CHECK(proc.liveRankLevel(live) == 64, "the host lowers it, got " + std::to_string(proc.liveRankLevel(live)));
      rank.setValue(1.0f);
      hp.update();
      MP_CHECK(proc.liveRankLevel(live) == 127, "and brings it back as voiced");

      auto& second = hp.parameter(hp.slotOf("pair02level"));
      MP_CHECK(second.getName(100) == "unused", "one output");
      proc.setPairCount(2);
      hp.update();
      MP_CHECK(second.getName(100).endsWith(" level"), "a second one: " + second.getName(100).toStdString());
      second.setValue(0.0f);
      hp.update();
      MP_CHECK(proc.livePairLevel(1) == 0, "the host sets its level");
      proc.setPairCount(1);
      hp.update();
      MP_CHECK(second.getName(100) == "unused", "gone with the output");
      auto& general = hp.parameter(hp.slotOf("general15"));
      MP_CHECK(general.getName(100) == "unused", "ten generals");
      proc.setPlayerPistonCounts(20, 5);
      hp.update();
      MP_CHECK(general.getName(100) == "General 15", "twenty: " + general.getName(100).toStdString());
      proc.settingsFileFor(odf).deleteFile();
    }
    {
      mp::MasterpieceProcessor proc;
      auto& hp = proc.hostParameters();
      proc.prepareToPlay(44100.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      const int live = proc.liveRankIndexOf(firstRank(proc));
      proc.setLiveRankLevel(live, 127);
      proc.setLivePairLevel(0, 127);
      hp.update();
      proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
      hp.update();
      MP_CHECK(proc.liveRankLevel(live) == 180 && proc.livePairLevel(0) == 160,
               "the project brings both back, got " + std::to_string(proc.liveRankLevel(live)) + " and " +
                   std::to_string(proc.livePairLevel(0)));
      MP_CHECK(hp.parameter(hp.slotOf("rank001level")).getValue() == 1.0f, "and the host reads 1");
      proc.settingsFileFor(odf).deleteFile();
    }
    fs::remove_all(dir, ec);
  }
};
HostLevelsTest g_hostLevels;
#endif

}  // namespace
