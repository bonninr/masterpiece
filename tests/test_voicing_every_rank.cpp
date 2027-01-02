// Voicing a stop takes in the recordings its tremulant swaps in, the test
// note plays the one that sounds now, and the ranks chosen for voicing belong
// to the organ they were chosen on.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/VoicingSelection.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::SmallOrgan;
using K = mp::MidiTargetKind;

// The stop 901 recorded twice: its rank 201, and 202 with the tremulant on
// switch 1190. The stop 902 borrows 201, and 202 is no stop's own.
void addTremulantRank(const juce::File& odf) {
  auto text = odf.loadFileAsString();
  text = text.replace("<StopRank><StopID>902</StopID><RankID>202</RankID>", "<StopRank><StopID>902</StopID><RankID>201</RankID>");
  text = text.replace("<StopRank><StopID>901</StopID><RankID>201</RankID>",
                      "<StopRank><StopID>901</StopID><RankID>201</RankID><AlternateRankID>202</AlternateRankID>"
                      "<SwitchIDToSwitchToAlternateRank>1190</SwitchIDToSwitchToAlternateRank>");
  odf.replaceWithText(text, false, false, "\n");
}

class TremulantRanksTest final : public mp::test::Test {
public:
  TremulantRanksTest() : Test("functional.voicing.tremulant-ranks", Category::Functional) {}
  void run() override {
    const SmallOrgan organ("mp-voice-tremulant", 2, 7160);
    addTremulantRank(organ.odf);
    Hands h(organ.odf);
    auto& p = h.proc;
    p.setStopEngaged(902, false);
    const auto& model = p.organModel();
    MP_CHECK((mp::ranksOfStop(model, 901) == std::vector<mp::Id>{201, 202}), "the stop has both ranks");
    MP_CHECK((mp::ranksOfSwitch(model, 1101) == std::vector<mp::Id>{201, 202}), "a right-click on its knob too");

    // The level of a key held, once its start has passed.
    const auto played = [&](int note) {
      h.host({noteOn(1, note)});
      h.run(40);
      float loudest = 0.0f;
      for (int i = 0; i < 20; ++i) {
        h.run(1);
        loudest = std::max(loudest, h.peak(0));
      }
      h.host({noteOff(1, note)});
      MP_CHECK(h.silent(), "the key lets go");
      return loudest;
    };
    const float plain = played(40);
    p.setSwitchEngaged(1190, true);
    const float tremmed = played(40);
    MP_CHECK(plain > 0.05f && std::abs(tremmed / plain - 1.0f) < 0.02f, "both sound alike as recorded: " +
                                                                            std::to_string(plain) + ", " + std::to_string(tremmed));
    // The stop voiced 12 dB down, as Voicing... gives it to every rank.
    mp::VoicingTarget stop;
    stop.ranks = mp::ranksOfStop(model, 901);
    mp::PipeVoicing soft;
    soft.gainDb = -12.0f;
    mp::setVoicing(p.voicing().live(), model, stop, soft, mp::kVoicingLevel);
    const float softTremmed = played(40) / plain;
    p.setSwitchEngaged(1190, false);
    const float softPlain = played(40) / plain;
    MP_CHECK(std::abs(softTremmed - 0.251f) < 0.02f && std::abs(softPlain - 0.251f) < 0.02f,
             "with the tremulant and without it: " + std::to_string(softTremmed) + ", " + std::to_string(softPlain));

    // The test note of the stop: one pipe, of the recording that plays now.
    mp::VoicingTarget recording;
    recording.ranks = {202};
    mp::PipeVoicing softer;
    softer.gainDb = -24.0f;
    mp::setVoicing(p.voicing().live(), model, recording, softer, mp::kVoicingLevel);
    p.setVoicingTarget(stop);
    p.setTestNote(true);
    const auto tested = [&] {
      h.host({noteOn(1, 40)});
      h.host({noteOff(1, 40)});
      h.run(40);
      const int voices = h.voices();
      float loudest = 0.0f;
      for (int i = 0; i < 20; ++i) {
        h.run(1);
        loudest = std::max(loudest, h.peak(0));
      }
      // The same key stops it.
      h.host({noteOn(1, 40)});
      h.host({noteOff(1, 40)});
      MP_CHECK(h.silent(), "the test note stops");
      MP_CHECK(voices == 1, "it is one pipe: " + std::to_string(voices));
      return loudest / plain;
    };
    const float without = tested();
    MP_CHECK(std::abs(without - 0.251f) < 0.02f, "the stop's own rank: " + std::to_string(without));
    p.setSwitchEngaged(1190, true);
    const float with = tested();
    MP_CHECK(std::abs(with - 0.063f) < 0.01f, "with the tremulant on, its recording: " + std::to_string(with));
    p.setTestNote(false);
  }
};
TremulantRanksTest g_tremulantRanks;

class VoicedNextOrganTest final : public mp::test::Test {
public:
  VoicedNextOrganTest() : Test("functional.voicing.next-organ", Category::Functional) {}
  void run() override {
    const SmallOrgan first("mp-voice-first", 1, 7161), second("mp-voice-second", 1, 7162);
    Hands h(first.odf);
    auto& p = h.proc;
    p.setVoicingTarget(201, 0);
    MP_CHECK(p.applyVoicingStep(K::VoicingLevelUp) && p.voicing().live().rank(201).gainDb == 0.5f,
             "a console button voices the rank that is chosen");
    // As the program does before a load.
    p.saveEverythingPending();
    h.load(second.odf);
    MP_CHECK(!p.applyVoicingStep(K::VoicingLevelUp), "on the next organ none is chosen");
    MP_CHECK(p.voicing().live().rank(201).gainDb == 0.0f,
             "and its rank of that number stays as it is: " + std::to_string(p.voicing().live().rank(201).gainDb));
    p.saveEverythingPending();
    h.load(first.odf);
    MP_CHECK(p.voicing().live().rank(201).gainDb == 0.5f, "the first organ keeps its own voicing");
  }
};
VoicedNextOrganTest g_voicedNextOrgan;

}  // namespace

#endif
