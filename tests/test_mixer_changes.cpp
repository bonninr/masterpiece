// What a change in the mixer leaves alone: an output taken away takes its solo
// with it and leaves the rest sounding, a speaker group keeps the outputs that
// are away, and a delay or a room elsewhere plays on. And what the sound card
// has to do with it: sends on two channels, both sides on one.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/LiveLevels.h"
#include "../src/mp_ui/Settings.h"

#include <algorithm>

namespace {

using mp::BusGroup;
using mp::BusId;
using mp::LiveLevels;
using mp::OrganNetwork;
using mp::test::Category;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::SmallOrgan;

constexpr OrganNetwork::Kind kNetwork = OrganNetwork::Kind::Event;

// The loudest sample of a channel over the next blocks.
float loudest(Hands& h, int channel, int blocks = 20) {
  float peak = 0.0f;
  for (int i = 0; i < blocks; ++i) {
    h.run(1);
    peak = std::max(peak, h.peak(channel));
  }
  return peak;
}

// A short room in a file: one echo, a tenth of a second behind the sound.
juce::File writeRoom(const juce::String& name) {
  const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
  file.deleteFile();
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
  juce::AudioBuffer<float> room(1, 9600);
  room.clear();
  room.setSample(0, 4800, 0.9f);
  w->writeFromAudioSampleBuffer(room, 0, 9600);
  return file;
}

// Every text a window shows.
void textsOf(juce::Component& c, juce::StringArray& into) {
  for (auto* child : c.getChildren()) {
    if (auto* label = dynamic_cast<juce::Label*>(child)) into.add(label->getText());
    textsOf(*child, into);
  }
}

// An output soloed and then taken away.
class RemovedOutputTest final : public mp::test::Test {
public:
  RemovedOutputTest() : Test("functional.output.changes.removed-solo", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-changes-solo", 2);
    Hands h(organ.odf, kNetwork, 4);
    h.proc.setPairCount(2);
    h.proc.setRankRoutes({{202, BusId{2}}});
    h.host({noteOn(1, 40)});
    h.run(40);
    const float whole = loudest(h, 0);
    MP_CHECK(whole > 0.01f, "the first output sounds");

    h.proc.setLivePairLevel(1, 60);
    h.proc.setLiveSoloed(LiveLevels::Strip::Pair, 1, true);
    h.run(200);
    MP_CHECK(loudest(h, 0) < whole * 0.01f, "the second output's solo silences the first");
    h.proc.setPairCount(1);
    h.run(200);
    MP_CHECK(loudest(h, 0) > whole * 0.9f, "the second taken away, the first sounds again");
    h.proc.setPairCount(2);
    h.run(200);
    MP_CHECK(h.proc.livePairLevel(1) == 60, "back again, the second has its fader where it was");
    MP_CHECK(!h.proc.liveSoloed(LiveLevels::Strip::Pair, 1), "and no solo");
    MP_CHECK(loudest(h, 0) > whole * 0.9f, "and the first sounds on");

    // A button learned for the solo of an output that is not there.
    mp::MidiBinding solo;
    solo.source = {mp::MidiSourceKind::ControlChange, 16, 9};
    solo.targetKind = mp::MidiTargetKind::StripSolo;
    solo.targetId = mp::stripTarget(static_cast<int>(LiveLevels::Strip::Pair), 4);
    h.proc.midiMap().bind(solo);
    h.host({mp::test::control(16, 9, 127)});
    h.run(200);
    MP_CHECK(loudest(h, 0) > whole * 0.9f, "a button for the solo of output 4 leaves two outputs sounding");

    // A mix soloed and removed; the next with its number starts afresh.
    h.proc.setRankMixes({{1, "Front", {202}}});
    h.proc.setLiveMixLevel(0, 30);
    h.proc.setLiveSoloed(LiveLevels::Strip::Mix, 0, true);
    h.run(200);
    MP_CHECK(loudest(h, 0) < whole * 0.01f, "a mix's solo silences the ranks outside it");
    h.proc.setRankMixes({});
    h.run(200);
    MP_CHECK(loudest(h, 0) > whole * 0.9f, "the mix removed, they sound again");
    h.proc.setRankMixes({{1, "Rear", {201}}});
    h.run(200);
    MP_CHECK(h.proc.liveMixLevel(0) == LiveLevels::kFull && loudest(h, 0) > whole * 0.9f,
             "and a new mix in its place starts at full");
  }
};
RemovedOutputTest g_removedOutput;

// What sounds on an output as it is taken away plays on where its rank plays
// from then on, and ends as any note does.
class NotesOnRemovedOutputTest final : public mp::test::Test {
public:
  NotesOnRemovedOutputTest() : Test("functional.output.changes.removed-notes", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-changes-notes", 2, 7107);
    Hands h(organ.odf, kNetwork, 8);
    h.proc.setPairCount(4);
    h.proc.setDefaultDestination(BusId{2});
    h.proc.setRankRoutes({{202, BusId{4}}});
    h.host({noteOn(2, 40)});
    h.run(40);
    const float whole = loudest(h, 6);
    MP_CHECK(whole > 0.01f && loudest(h, 2) < 1e-4f, "the rank plays on the fourth output");

    h.proc.setPairCount(3);
    h.run(40);
    const float moved = loudest(h, 2);
    MP_CHECK(moved > whole * 0.9f && moved < whole * 1.1f, "the output taken away, its note goes on through the default one");
    h.host({noteOff(2, 40)});
    MP_CHECK(h.silent(), "and ends with its key");

    // Let go just before: the tail's end is heard on the default output.
    h.proc.setPairCount(4);
    h.host({noteOn(2, 40)});
    h.run(40);
    h.host({noteOff(2, 40)});
    h.proc.setPairCount(3);
    MP_CHECK(h.silent(), "a tail on it ends as well");
    h.proc.setPairCount(4);
    MP_CHECK(loudest(h, 6, 40) < 1e-4f, "the output back, no old note sounds on it");
    h.host({noteOn(2, 40)});
    h.run(40);
    MP_CHECK(loudest(h, 6) > whole * 0.9f, "and the next key plays on it again");
    h.host({noteOff(2, 40)});
  }
};
NotesOnRemovedOutputTest g_notesOnRemovedOutput;

// Four outputs, a speaker group on the last two, and back to two for a while.
class GroupWaitsForOutputsTest final : public mp::test::Test {
public:
  GroupWaitsForOutputsTest() : Test("functional.output.changes.group-waits", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-changes-group");
    Hands h(organ.odf, kNetwork, 8);
    h.proc.setPairCount(4);
    BusGroup rear;
    rear.groupId = 1;
    rear.members = {BusId{3}, BusId{4}};
    h.proc.setSpeakerGroups({rear});
    h.proc.setRankRoutes({{201, 1}});
    h.host({noteOn(1, 40)});
    h.run(40);
    const auto rears = [&h] { return std::max(loudest(h, 4), loudest(h, 6)); };
    MP_CHECK(rears() > 0.01f && loudest(h, 0) < 1e-4f, "the rank plays on its group");
    h.host({noteOff(1, 40)});
    h.run(400);

    h.proc.setPairCount(2);
    h.host({noteOn(1, 40)});
    h.run(40);
    MP_CHECK(loudest(h, 0) > 0.01f, "with its outputs away the rank plays through the default output");
    h.host({noteOff(1, 40)});
    h.run(400);
    MP_CHECK(h.proc.mixer().groups.size() == 1 && h.proc.mixer().groups.front().members == rear.members,
             "the group keeps its outputs");

    h.proc.setPairCount(4);
    h.host({noteOn(1, 40)});
    h.run(40);
    MP_CHECK(rears() > 0.01f && loudest(h, 0) < 1e-4f, "and plays on them as they come back");
  }
};
GroupWaitsForOutputsTest g_groupWaitsForOutputs;

// A change somewhere in the mixer while an output with a delay and one with a
// room play.
class ChangeElsewhereTest final : public mp::test::Test {
public:
  ChangeElsewhereTest() : Test("functional.output.changes.elsewhere", Category::Functional) {}
  void run() override {
    const auto room = writeRoom("mp-changes-room.wav");
    SmallOrgan organ("mp-changes-delay", 2);
    Hands h(organ.odf, kNetwork, 6);
    h.proc.setPairCount(3);
    h.proc.setRankRoutes({{202, BusId{2}}});
    mp::BusFilters late;
    late.delayMs = 80.0f;
    late.highPassHz = 30.0f;
    h.proc.setBusFilters(1, late);
    h.proc.setBusReverb(2, room.getFullPathName().toStdString(), 1.0f, true);
    h.host({noteOn(1, 40), noteOn(2, 40)});
    h.run(200);
    const float delayed = loudest(h, 0), echoed = loudest(h, 2);
    MP_CHECK(delayed > 0.01f && echoed > 0.01f, "both outputs sound");

    // A level on a third output, as a fader drag sends it: step after step.
    h.proc.setOutputSends(3, {1});
    h.run(200);
    float least = 1.0f, leastEcho = 1.0f;
    for (int i = 0; i < 20; ++i) {
      h.proc.setOutputSendLevel(3, 1, -static_cast<float>(i));
      least = std::min(least, loudest(h, 0, 2));
      leastEcho = std::min(leastEcho, loudest(h, 2, 2));
    }
    MP_CHECK(least > delayed * 0.7f, "the delayed output sounds on through it: " + std::to_string(least) + " of " +
                                         std::to_string(delayed));
    MP_CHECK(leastEcho > echoed * 0.7f, "and so does the one in its room: " + std::to_string(leastEcho) + " of " +
                                            std::to_string(echoed));
    room.deleteFile();
  }
};
ChangeElsewhereTest g_changeElsewhere;

// The general file holds the whole mixer: a change is in it before it is read
// again, and what it does not name is not there.
class MixerFileIsWholeTest final : public mp::test::Test {
public:
  MixerFileIsWholeTest() : Test("functional.output.changes.file", Category::Functional) {}
  void run() override {
    const auto room = writeRoom("mp-changes-file.wav");
    mp::MasterpieceProcessor p;
    p.loadGlobalDefaults();
    p.setPairCount(2);
    MP_CHECK(p.saveSettingsIfDirty() || p.globalSettingsFile().existsAsFile(), "the mixer is written");
    const auto plain = p.globalSettingsFile().loadFileAsString();

    // Changed and not yet written, as an organ loads and the file is read.
    mp::VoicingEqSettings eq;
    eq.on = true;
    eq.bandsDb[3] = 6.0;
    p.setBusEq(2, eq);
    p.loadGlobalDefaults();
    MP_CHECK(p.busEq(2).on && p.busEq(2).bandsDb[3] == 6.0, "an EQ set a moment ago is still there");
    MP_CHECK(p.globalSettingsFile().loadFileAsString().contains("buseq 2 "), "and in the file");

    // A room is the outputs', so it goes into the same file.
    p.setBusReverb(1, room.getFullPathName().toStdString(), 0.3f, true);
    p.saveSettingsIfDirty();
    MP_CHECK(p.globalSettingsFile().loadFileAsString().contains("busir "), "an output's room is written at once");

    // An older file put back.
    mp::BusFilters late;
    late.delayMs = 20.0f;
    p.setBusFilters(1, late);
    p.saveSettingsIfDirty();
    p.globalSettingsFile().replaceWithText(plain);
    p.loadGlobalDefaults();
    MP_CHECK(!p.busEq(2).on && p.mixer().busEq.empty(), "a file that names no EQ takes it away");
    MP_CHECK(!p.busFilters(1).active() && p.mixer().busFilters.empty(), "and the delay");
    MP_CHECK(p.mixer().busReverb.empty(), "and the room");
    MP_CHECK(p.mixer().buses.size() == 2, "with the outputs it does name");
    room.deleteFile();
  }
};
MixerFileIsWholeTest g_mixerFileIsWhole;

// An output with no channel of its own plays into another: on a stereo device
// as on a bigger one, at its send's level, and once however often it is named.
class SendsOnStereoTest final : public mp::test::Test {
public:
  SendsOnStereoTest() : Test("functional.output.changes.sends-on-stereo", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-changes-sends");
    const auto level = [&organ](int channels, float db, bool twice) {
      Hands h(organ.odf, kNetwork, channels);
      h.proc.setPairCount(2);
      h.proc.setPairLayout(2, false, {});
      h.proc.setRankRoutes({{201, BusId{2}}});
      h.proc.setOutputSends(2, twice ? std::vector<int>{1, 1} : std::vector<int>{1});
      h.proc.setOutputSendLevel(2, 1, db);
      h.host({noteOn(1, 40)});
      h.run(60);
      return loudest(h, 0);
    };
    const float full = level(2, 0.0f, false);
    const float half = juce::Decibels::decibelsToGain(-12.0f);
    MP_CHECK(full > 0.01f, "at 0 dB the send is heard");
    const float four = level(4, -12.0f, false) / full, two = level(2, -12.0f, false) / full;
    MP_CHECK(std::abs(four - half) < 0.02f, "at -12 dB on four channels: " + std::to_string(four));
    MP_CHECK(std::abs(two - half) < 0.02f, "and on two: " + std::to_string(two));
    const float named = level(2, 0.0f, true) / full;
    MP_CHECK(std::abs(named - 1.0f) < 0.02f, "named twice, heard once: " + std::to_string(named));
  }
};
SendsOnStereoTest g_sendsOnStereo;

// A device of one channel has both sides of the sound, half of each, as a mono
// output has.
class OneChannelDeviceTest final : public mp::test::Test {
public:
  OneChannelDeviceTest() : Test("functional.output.changes.one-channel", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-changes-mono", 1, 7105, true);
    float right = 0.0f;
    {
      Hands h(organ.odf, kNetwork, 2);
      h.host({noteOn(1, 40)});
      h.run(40);
      right = loudest(h, 1);
      MP_CHECK(right > 0.01f && loudest(h, 0) < right * 0.01f, "the organ sounds on the right alone");
    }
    Hands h(organ.odf, kNetwork, 1);
    h.host({noteOn(1, 40)});
    h.run(40);
    const float one = loudest(h, 0);
    MP_CHECK(std::abs(one / right - 0.5f) < 0.05f, "a one-channel device plays it at half: " + std::to_string(one) +
                                                       " of " + std::to_string(right));
    // With an EQ on the output the sound takes another way, and comes out the
    // same.
    mp::BusFilters deep;
    deep.highPassHz = 20.0f;
    h.proc.setBusFilters(1, deep);
    h.run(40);
    const float filtered = loudest(h, 0);
    MP_CHECK(std::abs(filtered / one - 1.0f) < 0.1f, "through a filter as well: " + std::to_string(filtered));
  }
};
OneChannelDeviceTest g_oneChannelDevice;

// The level meter in the top bar shows what leaves, on whichever outputs: the
// left ones on its left row, the right ones on its right row.
class MeterOfEveryOutputTest final : public mp::test::Test {
public:
  MeterOfEveryOutputTest() : Test("functional.output.changes.meter", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-changes-meter", 1, 7106, true);
    Hands h(organ.odf, kNetwork, 4);
    h.host({noteOn(1, 40)});
    h.run(40);
    const float first = h.proc.outputPeak(1);
    MP_CHECK(first > 0.01f && h.proc.outputPeak(0) < first * 0.01f, "on outputs 1 and 2 its right row moves");
    h.proc.setPairLayout(1, false, {2, 3});
    h.run(200);
    MP_CHECK(loudest(h, 3) > 0.01f && loudest(h, 1) < 1.0e-6f, "the organ sounds on outputs 3 and 4");
    const float there = h.proc.outputPeak(1);
    MP_CHECK(std::abs(there / first - 1.0f) < 0.1f, "and the meter shows it as before: " + std::to_string(there) +
                                                        " against " + std::to_string(first));
    MP_CHECK(h.proc.outputPeak(0) < first * 0.01f, "on the same row");
  }
};
MeterOfEveryOutputTest g_meterOfEveryOutput;

// What the Outputs page says of each output.
class OutputSummariesTest final : public mp::test::Test {
public:
  OutputSummariesTest() : Test("functional.output.changes.summaries", Category::Functional) {}
  void run() override {
    const juce::ScopedJuceInitialiser_GUI gui;
    mp::MasterpieceProcessor p;
    p.setPairCount(4);
    p.setOutputSends(1, {2, 4});
    p.setPairLayout(2, false, {});
    p.setPairCount(2);
    const auto panel = mp::ui::makeSpeakerChannelsPanel(p);
    panel->setSize(900, 500);
    juce::StringArray texts;
    textsOf(*panel, texts);
    const auto shown = texts.joinIntoString(" | ").toStdString();
    bool into2 = false, into4 = false, silent = false;
    for (const auto& t : texts) {
      into2 = into2 || t.contains("into Output 2");
      into4 = into4 || t.contains("Output 4");
      silent = silent || t.contains("no channel");
    }
    MP_CHECK(into2, "the send to an output that is there is named: " + shown);
    MP_CHECK(!into4, "one to an output taken away is not: " + shown);
    MP_CHECK(!silent, "an output with no channel ticked says where it sounds: " + shown);
  }
};
OutputSummariesTest g_outputSummaries;

}  // namespace

#endif
