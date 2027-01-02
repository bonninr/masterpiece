// A note held on one keyboard while another keyboard plays and lets go of the
// same note, in every way a console can be wired: its own device or channel,
// one device on two channels, two devices on one channel, a manual set for
// any device or for both, and the host's merged input. The pedal reaches the
// manual through its coupler as well. The held note sounds on until its own
// key comes up, and an All Notes Off from the other keyboard leaves it alone.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
using Binding = mp::MidiMap::KeyboardBinding;

void writeTone(const juce::File& file, double hz) {
  juce::StringPairArray meta;
  meta.set("MidiUnityNote", "60");
  meta.set("NumSampleLoops", "1");
  meta.set("Loop0Start", "4800");
  meta.set("Loop0End", "91199");
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
  juce::AudioBuffer<float> tone(1, 96000);
  for (int i = 0; i < 96000; ++i)
    tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * hz * i / 48000.0)));
  w->writeFromAudioSampleBuffer(tone, 0, 96000);
}

// A pedal with a stop and a coupler to the Great, and the Great with a stop.
// Each stop has a pipe on its lowest key, MIDI note 36.
std::string organText() {
  std::string t =
      "[Organ]\r\nChurchName=Held notes\r\nHasPedals=Y\r\nNumberOfManuals=1\r\nNumberOfWindchestGroups=1\r\n"
      "[WindchestGroup001]\r\nName=G\r\n"
      "[Manual000]\r\nName=Pedal\r\nNumberOfLogicalKeys=32\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
      "NumberOfAccessibleKeys=32\r\nNumberOfStops=1\r\nStop001=001\r\nNumberOfCouplers=1\r\nCoupler001=001\r\n"
      "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=61\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
      "NumberOfAccessibleKeys=61\r\nNumberOfStops=1\r\nStop001=002\r\n"
      "[Coupler001]\r\nName=Great to Pedal\r\nUnisonOff=N\r\nDestinationManual=001\r\nDestinationKeyshift=0\r\n"
      "CoupleToSubsequentUnisonIntermanualCouplers=N\r\nCoupleToSubsequentUpwardIntermanualCouplers=N\r\n"
      "CoupleToSubsequentDownwardIntermanualCouplers=N\r\nCoupleToSubsequentUpwardIntramanualCouplers=N\r\n"
      "CoupleToSubsequentDownwardIntramanualCouplers=N\r\n";
  for (int s = 1; s <= 2; ++s) {
    t += "[Stop00" + std::to_string(s) + "]\r\nName=Bourdon " + std::to_string(s) +
         "\r\nNumberOfLogicalPipes=32\r\nNumberOfAccessiblePipes=32\r\nFirstAccessiblePipeLogicalKeyNumber=1\r\n"
         "WindchestGroup=001\r\nAcceptsRetuning=N\r\n";
    for (int p = 1; p <= 32; ++p) {
      char key[16];
      std::snprintf(key, sizeof key, "Pipe%03d", p);
      t += std::string(key) + (p == 1 ? (s == 1 ? "=a.wav\r\n" : "=b.wav\r\n") : "=DUMMY\r\n");
    }
  }
  return t;
}

Binding bind(mp::Id keyboard, int device, int channel) {
  Binding b;
  b.keyboardId = keyboard;
  b.deviceId = device;
  b.channel = channel;
  return b;
}

// Where each keyboard's messages come from: a device (0: the host's buffer)
// and a channel.
struct Setup {
  std::string name;
  std::vector<Binding> bindings;
  int pedalDevice, pedalChannel, manualDevice, manualChannel;
};

std::vector<Setup> setups(mp::Id pedal, mp::Id great) {
  constexpr int kA = 3, kB = 4;  // two MIDI devices; 1 is the split keyboard's own
  return {
      {"own device, own channel", {bind(pedal, kA, 1), bind(great, kB, 2)}, kA, 1, kB, 2},
      {"own device, same channel", {bind(pedal, kA, 1), bind(great, kB, 1)}, kA, 1, kB, 1},
      {"own device, any channel", {bind(pedal, kA, 0), bind(great, kB, 0)}, kA, 1, kB, 1},
      {"one device, two channels", {bind(pedal, kA, 1), bind(great, kA, 2)}, kA, 1, kA, 2},
      {"any device, two channels", {bind(pedal, 0, 1), bind(great, 0, 2)}, kA, 1, kB, 2},
      {"the host, no bindings", {}, 0, 1, 0, 2},
      {"Great on any device, same channel", {bind(pedal, kA, 1), bind(great, 0, 1)}, kA, 1, kB, 1},
      {"Great set for both devices", {bind(pedal, kA, 1), bind(great, kB, 1), bind(great, kA, 1)}, kA, 1, kB, 1},
  };
}

class HeldNoteSetupsTest final : public mp::test::Test {
public:
  HeldNoteSetupsTest() : Test("functional.midi.held-note-setups", Category::Functional) {}

  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-held-note-setups");
    dir.deleteRecursively();
    dir.createDirectory();
    writeTone(dir.getChildFile("a.wav"), 100.0);
    writeTone(dir.getChildFile("b.wav"), 150.0);
    const juce::File file = dir.getChildFile("held.organ");
    file.replaceWithText(juce::String(organText()));

    mp::MasterpieceProcessor proc;
    proc.settingsFileFor(file).deleteFile();
    proc.midiMapFileFor(file).deleteFile();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(file, 0, false).ok, "the organ loads");
    proc.clearChannelAssignments();
    for (const auto& [id, stop] : proc.organModel().stops) proc.setStopEngaged(id, true);
    for (const auto& [id, sw] : proc.organModel().switches)
      if (sw.name == "Great to Pedal") proc.setSwitchEngaged(id, true);
    const auto kbs = proc.playableKeyboards();
    MP_CHECK(kbs.size() == 2, "a pedal and a manual");
    if (kbs.size() != 2) return;
    const mp::Id pedal = kbs[0], great = kbs[1];
    constexpr int kNote = 36;

    juce::AudioBuffer<float> buf(2, 256);
    const auto blocks = [&](int n, const juce::MidiMessage* msg = nullptr, int device = 0) {
      for (int b = 0; b < n; ++b) {
        buf.clear();
        juce::MidiBuffer midi;
        if (b == 0 && msg != nullptr) {
          if (device > 0) proc.pushMidi(device, *msg);
          else midi.addEvent(*msg, 0);
        }
        proc.processBlock(buf, midi);
      }
    };
    const auto voices = [&] { return proc.voiceStats().activeVoices; };

    for (const auto& s : setups(pedal, great)) {
      proc.editMidiMap([&](mp::MidiMap& map) {
        map.clearKeyboardBindings();
        for (const auto& b : s.bindings) map.addKeyboardBinding(b);
      });
      // Each keyboard holds in turn while the other plays the same note.
      for (const bool greatHolds : {true, false}) {
        const std::string what = s.name + (greatHolds ? ", Great held" : ", pedal held");
        const int holdDevice = greatHolds ? s.manualDevice : s.pedalDevice;
        const int holdChannel = greatHolds ? s.manualChannel : s.pedalChannel;
        const int playDevice = greatHolds ? s.pedalDevice : s.manualDevice;
        const int playChannel = greatHolds ? s.pedalChannel : s.manualChannel;
        const mp::Id held = greatHolds ? great : pedal;
        const auto holdOn = juce::MidiMessage::noteOn(holdChannel, kNote, 0.8f);
        const auto holdOff = juce::MidiMessage::noteOff(holdChannel, kNote);
        const auto playOn = juce::MidiMessage::noteOn(playChannel, kNote, 0.8f);
        const auto playOff = juce::MidiMessage::noteOff(playChannel, kNote);
        const auto allOff = juce::MidiMessage::allNotesOff(playChannel);

        blocks(40, &holdOn, holdDevice);
        const int alone = voices();
        MP_CHECK(alone > 0 && proc.keyDownOnKeyboard(held, kNote), what + ": the held key sounds");
        blocks(40, &playOn, playDevice);
        blocks(400, &playOff, playDevice);
        MP_CHECK(proc.keyDownOnKeyboard(held, kNote) && voices() == alone,
                 what + ": the other keyboard's release leaves the held note sounding, voices " +
                     std::to_string(alone) + " -> " + std::to_string(voices()));
        blocks(400, &allOff, playDevice);
        MP_CHECK(proc.keyDownOnKeyboard(held, kNote) && voices() == alone,
                 what + ": All Notes Off from the other keyboard leaves the held note sounding");
        blocks(400, &holdOff, holdDevice);
        MP_CHECK(voices() == 0 && !proc.keyDownOnKeyboard(great, kNote) && !proc.keyDownOnKeyboard(pedal, kNote),
                 what + ": the held key's release lets go of everything, voices " + std::to_string(voices()));
      }
    }
    proc.releaseResources();
    proc.settingsFileFor(file).deleteFile();
    proc.midiMapFileFor(file).deleteFile();
  }
};

static HeldNoteSetupsTest g_heldNoteSetups;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
