// A manual learned from its window takes two presses from a console: the
// lowest key, then the highest (#1773). Each press arrives tagged with its
// console, as it does from a keyboard plugged into the program.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_ui/ManualDialog.h"

#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>

namespace {

using mp::test::Category;

// The window as a picture in MP_SHOTS, when it is set.
void shot(juce::Component& c, const char* name) {
  const char* dir = std::getenv("MP_SHOTS");
  if (dir == nullptr) return;
  const juce::File out(juce::String::fromUTF8(dir));
  out.createDirectory();
  const juce::Image snap = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
  juce::Image img(juce::Image::RGB, snap.getWidth(), snap.getHeight(), false);
  {
    juce::Graphics g(img);
    g.fillAll(juce::Colour(0xff15171c));
    g.drawImageAt(snap, 0, 0);
  }
  juce::FileOutputStream s(out.getChildFile(name));
  s.setPosition(0);
  s.truncate();
  juce::PNGImageFormat().writeImageToStream(img, s);
}

juce::TextButton* learnButton(juce::Component& c) {
  for (auto* child : c.getChildren()) {
    if (auto* b = dynamic_cast<juce::TextButton*>(child);
        b != nullptr && b->getButtonText() == TRANS("Learn from a key"))
      return b;
    if (auto* b = learnButton(*child)) return b;
  }
  return nullptr;
}

std::string organText() {
  std::string s =
      "[Organ]\r\nChurchName=Two keys\r\nHasPedals=Y\r\nNumberOfManuals=3\r\n"
      "NumberOfWindchestGroups=1\r\n[WindchestGroup001]\r\nName=G\r\n"
      "[Manual000]\r\nName=Pedal\r\nNumberOfLogicalKeys=30\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
      "NumberOfAccessibleKeys=30\r\nNumberOfStops=0\r\n";
  for (int m = 1; m <= 3; ++m) {
    const std::string n = "00" + std::to_string(m);
    s += "[Manual" + n + "]\r\nName=Manual " + std::to_string(m) +
         "\r\nNumberOfLogicalKeys=61\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
         "NumberOfAccessibleKeys=61\r\n" +
         (m == 1 ? std::string("NumberOfStops=1\r\nStop001=001\r\n") : std::string("NumberOfStops=0\r\n"));
  }
  s += "[Stop001]\r\nName=Principal 8\r\nNumberOfLogicalPipes=3\r\nNumberOfAccessiblePipes=3\r\n"
       "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=001\r\nPipe001=P8\\036.wav\r\n"
       "Pipe002=P8\\036.wav\r\nPipe003=P8\\036.wav\r\n";
  return s;
}

class ManualLearnTwoKeysTest final : public mp::test::Test {
public:
  ManualLearnTwoKeysTest() : Test("functional.ui.manual-learn-two-keys", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-manual-learn-two-keys");
    dir.deleteRecursively();
    dir.createDirectory();
    {
      const juce::File wav = dir.getChildFile("P8").getChildFile("036.wav");
      wav.getParentDirectory().createDirectory();
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(wav.createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
      juce::AudioBuffer<float> tone(1, 4800);
      for (int i = 0; i < 4800; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 65.41 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    juce::File file = dir.getChildFile("two-keys.organ");
    file.replaceWithText(juce::String::fromUTF8(organText().c_str()));
    const juce::String other = juce::SystemStats::getEnvironmentVariable("MP_LEARN_ODF", {});
    if (other.isNotEmpty()) file = juce::File(other);

    // One case on a fresh program each: the noise filter off or on, each key
    // arriving once or twice (a second port that carries the same keyboard),
    // and maybe a key of another console between the two.
    std::string report;
    const auto runCase = [&](bool filter, bool twice, bool otherConsole) {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(file, 0, false).ok, "the organ loads");
      // As a host does: the block size runs the clock the noise filter reads.
      proc.setRateAndBufferSizeDetails(48000.0, 256);
      proc.prepareToPlay(48000.0, 256);
      proc.setLearnNoiseFilter(filter);
      const int keystation = proc.registerMidiDevice("Keystation 61", "usb-keystation");
      const int pedalboard = proc.registerMidiDevice("Pedalboard", "usb-pedal");
      const int mirror = proc.registerMidiDevice("Merged port", "virtual-merge");
      // The noise filter learns a key held a quarter second.
      const int holdBlocks = static_cast<int>((filter ? 400.0 : 160.0) / (256.0 / 48.0)) + 1;
      juce::AudioBuffer<float> buf(2, 256);
      const auto block = [&] {
        buf.clear();
        juce::MidiBuffer none;
        proc.processBlock(buf, none);
      };
      const auto press = [&](int device, int channel, int note, bool both) {
        proc.pushMidi(device, juce::MidiMessage::noteOn(channel, note, 0.8f));
        if (both) proc.pushMidi(mirror, juce::MidiMessage::noteOn(channel, note, 0.8f));
        for (int i = 0; i < holdBlocks; ++i) block();
        proc.pushMidi(device, juce::MidiMessage::noteOff(channel, note));
        if (both) proc.pushMidi(mirror, juce::MidiMessage::noteOff(channel, note));
        for (int i = 0; i < 100; ++i) block();
        proc.serviceMidiRequests();
      };
      const auto kbs = proc.playableKeyboards();
      for (const mp::Id kb : kbs) {
        const bool pedal = kb == kbs.front();
        const int device = pedal ? pedalboard : keystation;
        const int channel = pedal ? 1 : 16;
        const int high = pedal ? 65 : 96;
        auto window = std::make_unique<mp::ui::ManualDialog>(proc, kb);
        window->setSize(700, 700);
        juce::TextButton* learn = learnButton(*window);
        MP_CHECK(learn != nullptr, "the Keys tab has its learn button");
        if (learn == nullptr) return;
        learn->onClick();
        press(device, channel, 36, twice);
        if (otherConsole) press(pedal ? keystation : pedalboard, pedal ? 16 : 1, 40, false);
        const bool waits = proc.keyboardLearning() == kb && proc.keyboardLearnHasLowKey();
        // The pictures: a key that came twice, the window still waiting for
        // the highest key; then the row learned. A second window shows the
        // state as it opens, and stays open until the learn is over.
        const bool pictures = !filter && twice && !otherConsole && kbs.size() > 1 && kb == kbs[1];
        std::unique_ptr<mp::ui::ManualDialog> waiting;
        if (pictures) {
          waiting = std::make_unique<mp::ui::ManualDialog>(proc, kb);
          waiting->setSize(700, 520);
          shot(*waiting, "learn-waits.png");
        }
        press(device, channel, high, twice);
        if (pictures) {
          waiting.reset();
          mp::ui::ManualDialog done(proc, kb);
          done.setSize(700, 520);
          shot(done, "learn-done.png");
        }
        const auto* row = proc.midiMap().keyboardBindingAt(kb, 0);
        const bool ok = waits && proc.keyboardLearning() == 0 && row != nullptr && row->lowKey == 36 &&
                        row->highKey == high && row->deviceId == device && row->channel == channel;
        if (!ok)
          report += "\n        keyboard " + std::to_string(kb) + (filter ? ", noise filter" : "") +
                    (twice ? ", each key twice" : "") + (otherConsole ? ", another console between" : "") +
                    ": after one key " + (waits ? "waits" : "does not wait") + ", row " +
                    (row == nullptr ? std::string("none")
                                    : std::to_string(row->lowKey) + ".." + std::to_string(row->highKey));
        proc.cancelKeyboardLearn();
      }
      proc.releaseResources();
    };
    for (const bool filter : {false, true})
      for (const bool twice : {false, true})
        for (const bool otherConsole : {false, true}) runCase(filter, twice, otherConsole);
    MP_CHECK(report.empty(), "each keyboard learns its lowest and highest key:" + report);

    // The same key pressed twice takes the whole keyboard (D#1757): that
    // key's device and channel, over the manual's compass.
    for (const bool filter : {false, true}) {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(file, 0, false).ok, "the organ loads");
      proc.setRateAndBufferSizeDetails(48000.0, 256);
      proc.prepareToPlay(48000.0, 256);
      proc.setLearnNoiseFilter(filter);
      const int keystation = proc.registerMidiDevice("Keystation 61", "usb-keystation");
      const int mirror = proc.registerMidiDevice("Merged port", "virtual-merge");
      juce::AudioBuffer<float> buf(2, 256);
      const auto blocks = [&](double ms) {
        for (int i = 0; i < static_cast<int>(ms / (256.0 / 48.0)) + 1; ++i) {
          buf.clear();
          juce::MidiBuffer none;
          proc.processBlock(buf, none);
        }
        proc.serviceMidiRequests();
      };
      // One press of middle C on channel 7, arriving by both ports at once.
      const auto pressC = [&] {
        proc.pushMidi(keystation, juce::MidiMessage::noteOn(7, 60, 0.8f));
        proc.pushMidi(mirror, juce::MidiMessage::noteOn(7, 60, 0.8f));
        blocks(filter ? 400.0 : 160.0);
        proc.pushMidi(keystation, juce::MidiMessage::noteOff(7, 60));
        proc.pushMidi(mirror, juce::MidiMessage::noteOff(7, 60));
        blocks(200.0);
      };
      const auto kbs = proc.playableKeyboards();
      if (kbs.size() < 2) {
        MP_CHECK(false, "the organ has a manual");
        return;
      }
      const mp::Id kb = kbs[1];
      const auto& model = proc.organModel().keyboards.at(kb);
      const std::string with = filter ? ", noise filter" : "";
      proc.beginKeyboardLearn(kb, -1);
      pressC();
      MP_CHECK(proc.keyboardLearning() == kb && proc.keyboardLearnHasLowKey(),
               "after one press, arriving by two ports, the learn waits" + with);
      pressC();
      const auto* row = proc.midiMap().keyboardBindingAt(kb, 0);
      MP_CHECK(proc.keyboardLearning() == 0 && row != nullptr, "the same key again ends the learn with a row" + with);
      if (row != nullptr)
        MP_CHECK(row->channel == 7 && row->lowKey == model.firstMidiNote &&
                     row->highKey == model.firstMidiNote + model.numKeys - 1 && row->transpose == 0,
                 "the row: the key's channel, the manual's whole compass, no transposition: " +
                     std::to_string(row->lowKey) + ".." + std::to_string(row->highKey) + " ch " +
                     std::to_string(row->channel) + " transpose " + std::to_string(row->transpose) + with);
      proc.releaseResources();
    }
    dir.deleteRecursively();
  }
};
static ManualLearnTwoKeysTest g_manualLearnTwoKeys;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
