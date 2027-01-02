// What the recorder keeps: the take's time when the sample rate changes, the
// take itself when a file turns out to hold none, and nothing held once it
// stops.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/MidiRecorder.h"

#include <algorithm>

namespace {

using mp::MidiRecorder;
using mp::OrganNetwork;
using mp::test::Category;
using mp::test::control;
using mp::test::Hands;
using mp::test::noteOff;
using mp::test::noteOn;
using mp::test::onBothNetworks;
using mp::test::SmallOrgan;

juce::File fresh(const juce::String& name) {
  const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
  dir.deleteRecursively();
  dir.createDirectory();
  return dir;
}

// Two consoles hold the same key in a take that is stopped.
class TwoConsolesInTakeTest final : public mp::test::Test {
public:
  TwoConsolesInTakeTest() : Test("functional.recorder.keeps.two-consoles", Category::Functional) {}
  void run() override {
    MidiRecorder r;
    r.prepare(48000.0);
    juce::MidiBuffer none;
    std::vector<MidiRecorder::Playback> out;
    const auto block = [&] {
      out.clear();
      r.process(none, 256, out);
    };
    r.startRecording();
    block();
    r.captureLive(noteOn(1, 60), 3);
    r.captureLive(noteOn(1, 60), 4);
    block();
    r.captureLive(noteOff(1, 60), 4);
    for (int i = 0; i < 20; ++i) block();
    // One more note, which the take is stopped before.
    r.captureLive(noteOn(1, 72), 3);
    block();
    r.stopRecording();
    r.startPlayback();
    for (int i = 0; i < 10; ++i) block();
    r.stopPlayback();
    block();
    MP_CHECK(out.size() == 1, "one key is still down: " + std::to_string(out.size()));
    MP_CHECK(out.front().message.isNoteOff() && out.front().deviceId == 3, "and it is the first console's");
  }
};
TwoConsolesInTakeTest g_twoConsolesInTake;

// A take recorded at 48 kHz plays, and is saved, at its own speed after the
// sound card goes to 96 kHz.
class RateChangeKeepsTimeTest final : public mp::test::Test {
public:
  RateChangeKeepsTimeTest() : Test("functional.recorder.keeps.time", Category::Functional) {}
  void run() override {
    MidiRecorder r;
    r.prepare(48000.0);
    std::vector<MidiRecorder::Playback> out;
    juce::MidiBuffer none;
    r.startRecording();
    for (int i = 0; i < 100; ++i) {
      if (i == 50) r.captureLive(noteOn(1, 60), 3);
      if (i == 75) r.captureLive(noteOff(1, 60), 3);
      r.process(none, 480, out);
    }
    r.stopRecording();
    const auto before = r.takeEvents();
    const double end = r.endSeconds();
    r.prepare(96000.0);
    const auto after = r.takeEvents();
    MP_CHECK(before.size() == 2 && after.size() == 2, "the take has its two messages");
    for (size_t i = 0; i < before.size(); ++i)
      MP_CHECK(std::abs(before[i].seconds - after[i].seconds) < 1e-4,
               "message " + std::to_string(i + 1) + " at " + std::to_string(before[i].seconds) + " s stays there: " +
                   std::to_string(after[i].seconds));
    MP_CHECK(std::abs(r.endSeconds() - end) < 1e-4, "and the take ends where it did");

    // Played at the new rate, 960 frames for 10 ms.
    r.startPlayback();
    double heard = -1.0;
    for (int i = 0; i < 200 && heard < 0.0; ++i) {
      out.clear();
      r.process(none, 960, out);
      for (const auto& p : out)
        if (p.message.isNoteOn()) heard = (i * 960 + p.offset) / 96000.0;
    }
    MP_CHECK(std::abs(heard - before.front().seconds) < 1e-3, "its first note plays at its time: " + std::to_string(heard));
  }
};
RateChangeKeepsTimeTest g_rateChangeKeepsTime;

// A take that ends with its sustain pedal down leaves the pedal up.
class TakeLiftsPedalTest final : public mp::test::Test {
public:
  TakeLiftsPedalTest() : Test("functional.recorder.keeps.no-pedal", Category::Functional) {}
  void run() override {
    onBothNetworks([](OrganNetwork::Kind network, const std::string& which) {
      SmallOrgan organ("mp-take-pedal");
      Hands h(organ.odf, network);
      h.proc.setSustainPedal(true);
      const int console = h.proc.registerMidiDevice("Console A");
      h.proc.setKeyboardForChannel(1, 701, console, true);
      h.proc.recorder().startRecording();
      h.run(2);
      h.from(console, {control(1, 64, 127), noteOn(1, 40)});
      h.run(20);
      h.from(console, {noteOff(1, 40)});
      h.run(20);
      h.proc.recorder().stopRecording();
      h.from(console, {control(1, 64, 0)});
      MP_CHECK(h.silent(), "the hands leave nothing" + which);

      h.proc.recorder().startPlayback();
      h.run(30);
      MP_CHECK(h.voices() == 1, "the take plays its key" + which);
      h.proc.recorder().stopPlayback();
      MP_CHECK(h.silent(), "stopped, it lets go of key and pedal" + which);
      h.from(console, {noteOn(1, 41)});
      h.run(4);
      h.from(console, {noteOff(1, 41)});
      MP_CHECK(h.silent(), "and a key played afterwards ends with the hand" + which);
    });
  }
};
TakeLiftsPedalTest g_takeLiftsPedal;

// A file with nothing to play, or none at all, leaves the take that is there.
class EmptyFileKeepsTakeTest final : public mp::test::Test {
public:
  EmptyFileKeepsTakeTest() : Test("functional.recorder.keeps.take", Category::Functional) {}
  void run() override {
    const auto dir = fresh("mp-take-empty");
    const auto empty = dir.getChildFile("empty.mid");
    {
      juce::MidiFile file;
      juce::MidiMessageSequence track;
      track.addEvent(juce::MidiMessage::tempoMetaEvent(500000));
      file.setTicksPerQuarterNote(960);
      file.addTrack(track);
      juce::FileOutputStream out(empty);
      MP_CHECK(out.openedOk() && file.writeTo(out), "a file with no notes is written");
    }
    SmallOrgan organ("mp-take-empty-organ");
    Hands h(organ.odf);
    auto& r = h.proc.recorder();
    r.startRecording();
    h.host({noteOn(1, 40)});
    h.host({noteOff(1, 40)});
    r.stopRecording();
    MP_CHECK(r.eventCount() == 2 && r.hasUnsavedTake(), "a take that no file holds");
    MP_CHECK(!h.proc.loadTake(empty), "the file holds nothing to play");
    MP_CHECK(r.eventCount() == 2 && r.hasUnsavedTake(), "and the take is still there, unsaved");
    MP_CHECK(!h.proc.loadTake(dir.getChildFile("none.mid")), "a file that is not there");
    MP_CHECK(r.eventCount() == 2, "takes nothing away either");

    // Saved over an older file, which goes only as the new one is whole.
    const auto file = dir.getChildFile("take.mid");
    MP_CHECK(h.proc.saveTake(file) && !r.hasUnsavedTake(), "the take is saved");
    MP_CHECK(h.proc.saveTake(file), "and saved again over itself");
    MP_CHECK(dir.getNumberOfChildFiles(juce::File::findFiles) == 2, "with no file left beside it");
    r.startRecording(MidiRecorder::Take::Append);
    h.host({noteOn(1, 41)});
    h.host({noteOff(1, 41)});
    r.stopRecording();
    MP_CHECK(r.hasUnsavedTake(), "recorded on, it is unsaved again");
    MP_CHECK(h.proc.loadTake(file) && r.eventCount() == 2 && !r.hasUnsavedTake(), "the file brings the first back");
    dir.deleteRecursively();
  }
};
EmptyFileKeepsTakeTest g_emptyFileKeepsTake;

// A take whose notes were learned for Quit afterwards does not quit the
// program when it plays.
class TakeDoesNotQuitTest final : public mp::test::Test {
public:
  TakeDoesNotQuitTest() : Test("functional.recorder.keeps.program-open", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-take-quit");
    mp::MasterpieceProcessor proc;
    constexpr int kBlock = 4096;
    proc.prepareToPlay(48000.0, kBlock);
    MP_CHECK(proc.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
    int asked = 0;
    proc.onPowerRequest = [&asked](bool) { ++asked; };
    juce::AudioBuffer<float> buf(2, kBlock);
    const auto block = [&](std::initializer_list<juce::MidiMessage> messages = {}) {
      juce::MidiBuffer m;
      for (const auto& msg : messages) m.addEvent(msg, 0);
      buf.clear();
      proc.processBlock(buf, m);
      proc.serviceMidiRequests();
    };
    proc.recorder().startRecording();
    block({juce::MidiMessage::programChange(16, 5)});
    for (int i = 0; i < 5; ++i) block();
    block({juce::MidiMessage::programChange(16, 5)});
    for (int i = 0; i < 5; ++i) block();
    proc.recorder().stopRecording();
    MP_CHECK(proc.recorder().eventCount() == 2, "the take has the button's two presses");

    mp::MidiBinding quit;
    quit.source = {mp::MidiSourceKind::ProgramChange, 16, 5};
    quit.targetKind = mp::MidiTargetKind::QuitProgram;
    proc.midiMap().bind(quit);
    const int armed = static_cast<int>(mp::MasterpieceProcessor::kPowerArmSeconds * 48000.0 / kBlock) + 2;
    for (int i = 0; i < armed; ++i) block();
    proc.recorder().startPlayback();
    for (int i = 0; i < 20; ++i) block();
    MP_CHECK(asked == 0, "the take played does not quit the program");
    proc.recorder().stopPlayback();
    block({juce::MidiMessage::programChange(16, 5)});
    block({juce::MidiMessage::programChange(16, 5)});
    MP_CHECK(asked == 1, "the button itself does");
    proc.releaseResources();
  }
};
TakeDoesNotQuitTest g_takeDoesNotQuit;

}  // namespace

#endif
