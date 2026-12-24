// The master volume a step at a time from two buttons (#1810), with its limits
// and without a click; and the glow round the stops that are on, for players
// who find the pictures hard to tell apart.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/GainGlide.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Console.h"

#include <cmath>
#include <cstdlib>

namespace {

using mp::test::Category;

struct Folder {
  explicit Folder(const juce::String& name)
      : dir(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name)), before(mp::dataFolder()) {
    dir.deleteRecursively();
    dir.getChildFile("data").createDirectory();
    mp::setDataFolder(dir.getChildFile("data"));
  }
  ~Folder() {
    mp::setDataFolder(before);
    dir.deleteRecursively();
  }
  juce::File dir, before;
};

class VolumeButtonsTest final : public mp::test::Test {
public:
  VolumeButtonsTest() : Test("functional.midi.volume-buttons", Category::Functional) {}

  static float db(mp::MasterpieceProcessor& p) {
    return juce::Decibels::gainToDecibels(p.apvts().getRawParameterValue("masterGain")->load(), -100.0f);
  }
  static bool near(float a, float b) { return std::abs(a - b) < 0.05f; }

  void run() override {
    juce::MessageManager::getInstance();
    Folder box("mp-volume-buttons");
    using K = mp::MidiTargetKind;
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      proc.editMidiMap([](mp::MidiMap& map) {
        for (const auto& [note, kind] : {std::pair{36, K::VolumeDown}, std::pair{37, K::VolumeUp}}) {
          mp::MidiBinding b;
          b.source.kind = mp::MidiSourceKind::Note;
          b.source.channel = 1;
          b.source.number = note;
          b.targetKind = kind;
          map.bind(b);
        }
      });
      const auto press = [&](int note) {
        juce::AudioBuffer<float> audio(2, 256);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100)), 0);
        midi.addEvent(juce::MidiMessage::noteOff(1, note), 100);
        proc.processBlock(audio, midi);
      };
      const float start = db(proc);
      press(36);
      MP_CHECK(near(db(proc), start - 1.0f), "a press goes down 1 dB, the release does nothing: " + std::to_string(db(proc)));
      press(37);
      MP_CHECK(near(db(proc), start), "and one up comes back: " + std::to_string(db(proc)));

      proc.setVolumeButtons(3.0f, -12.0f, 0.0f);
      for (int i = 0; i < 20; ++i) press(36);
      MP_CHECK(near(db(proc), -12.0f), "steps of 3 dB stop at the lowest: " + std::to_string(db(proc)));
      for (int i = 0; i < 20; ++i) press(37);
      MP_CHECK(near(db(proc), 0.0f), "and at the highest: " + std::to_string(db(proc)));
      auto* p = proc.apvts().getParameter("masterGain");
      p->setValueNotifyingHost(p->convertTo0to1(juce::Decibels::decibelsToGain(9.0f)));
      press(37);
      MP_CHECK(near(db(proc), 9.0f), "a fader left higher is not pulled down by a press up: " + std::to_string(db(proc)));

      mp::MidiMap copy;
      copy.fromText(proc.midiMap().toText());
      MP_CHECK(copy.bindingsFor(K::VolumeUp, 0).size() == 1 && copy.bindingsFor(K::VolumeDown, 0).size() == 1 &&
                   mp::MidiMap::isConsoleTarget(K::VolumeUp),
               "both are kept, for every organ");
    }
    mp::MasterpieceProcessor again;
    again.loadGlobalDefaults();
    MP_CHECK(near(again.volumeStep(), 3.0f) && near(again.volumeLow(), -12.0f) && near(again.volumeHigh(), 0.0f),
             "the step and the limits are kept");

    // A step of 6 dB on a steady tone's crest: no jump between two samples.
    mp::GainGlide glide;
    float last = 1.0f, jump = 0.0f, end = 0.0f;
    for (int block = 0; block < 60; ++block) {
      juce::AudioBuffer<float> b(2, 128);
      for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill(b.getWritePointer(c), 1.0f, 128);
      glide.apply(b, block < 4 ? 1.0f : 0.5f, 48000.0);
      for (int i = 0; i < 128; ++i) {
        jump = std::max(jump, std::abs(b.getSample(1, i) - last));
        last = end = b.getSample(1, i);
      }
    }
    MP_CHECK(jump < 0.002f, "the gain glides: " + std::to_string(jump));
    MP_CHECK(end == 0.5f, "and arrives: " + std::to_string(end));
  }
};
VolumeButtonsTest g_volumeButtons;

class StopGlowTest final : public mp::test::Test {
public:
  StopGlowTest() : Test("functional.ui.stop-glow", Category::Functional) {}

  static int yellow(const juce::Image& img) {
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y)
      for (int x = 0; x < img.getWidth(); ++x) {
        const auto c = img.getPixelAt(x, y);
        n += c.getRed() > 240 && c.getGreen() > 200 && c.getGreen() < 225 && c.getBlue() < 20 ? 1 : 0;
      }
    return n;
  }

  void run() override {
    juce::MessageManager::getInstance();
    // The shape is the picture's own: a triangle glows as a triangle.
    juce::Image tab(juce::Image::ARGB, 60, 40, true);
    {
      juce::Graphics g(tab);
      juce::Path p;
      p.addTriangle(5.0f, 35.0f, 55.0f, 35.0f, 30.0f, 5.0f);
      g.setColour(juce::Colours::white);
      g.fillPath(p);
    }
    const auto glow = mp::ui::ConsoleView::glowFor(tab, {60, 40}, {60, 40}, 6);
    MP_CHECK(glow.getWidth() == 72 && glow.getHeight() == 52, "it reaches out on every side");
    MP_CHECK(glow.getPixelAt(6 + 30, 6 + 38).getAlpha() > 200, "bright under the tab's edge");
    MP_CHECK(glow.getPixelAt(6 + 4, 6 + 4).getAlpha() == 0, "and nothing at the corner the tab leaves empty");
    // A picture with its own background glows round the part to click.
    juce::Image photo(juce::Image::RGB, 80, 80, true);
    const auto square = mp::ui::ConsoleView::glowFor(photo, {80, 80}, {20, 20, 40, 40}, 6);
    MP_CHECK(square.getPixelAt(6 + 40, 6 + 17).getAlpha() > 200, "a photograph glows round its knob");
    MP_CHECK(square.getPixelAt(6 + 40, 6 + 2).getAlpha() == 0, "and not round the wood in the picture");

    Folder box("mp-stop-glow");
    const auto file = box.dir.getChildFile("glow.organ");
    juce::String text =
        "[Organ]\nChurchName=Glow\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\nNumberOfSwitches=3\n"
        "DispScreenSizeHoriz=Small\nDispScreenSizeVert=Small\nDispDrawstopCols=2\nDispDrawstopRows=4\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=61\nFirstAccessibleKeyMIDINoteNumber=36\n"
        "NumberOfAccessibleKeys=61\nDisplayed=Y\nNumberOfStops=0\n";
    for (int i = 1; i <= 3; ++i)
      text << "[Switch00" << i << "]\nName=Stop " << i << "\nDisplayed=Y\nDefaultToEngaged=N\nDispDrawstopCol="
           << (i == 3 ? 2 : 1) << "\nDispDrawstopRow=" << i << "\n";
    file.replaceWithText(text);
    mp::MasterpieceProcessor proc;
    const auto loaded = proc.loadOrgan(file, 0, true);
    MP_CHECK(loaded.ok, "the organ loads: " + loaded.error);
    std::vector<mp::Id> knobs;
    for (const auto& [id, s] : proc.organModel().switches)
      if (juce::String(s.name).startsWith("Stop ")) knobs.push_back(id);
    MP_CHECK(knobs.size() == 3, "three knobs: " + std::to_string(knobs.size()));
    if (knobs.size() != 3) return;
    mp::ui::ConsoleView console(proc);
    const auto shot = [&] {
      const auto art = console.artworkBounds();
      console.setSize(art.getRight(), art.getBottom());
      return console.createComponentSnapshot(art, false);
    };
    MP_CHECK(!proc.stopGlow(), "off by default");
    proc.setSwitchEngaged(knobs[0], true);
    MP_CHECK(yellow(shot()) == 0, "and then nothing glows");
    proc.setStopGlow(true);
    const int one = yellow(shot());
    MP_CHECK(one > 100, "one stop on glows: " + std::to_string(one));
    proc.setSwitchEngaged(knobs[1], true);
    const auto both = shot();
    MP_CHECK(yellow(both) > one * 3 / 2, "two glow more: " + std::to_string(yellow(both)));
    if (const char* dir = std::getenv("MP_SHOTS")) {
      juce::FileOutputStream s(juce::File(juce::String::fromUTF8(dir)).getChildFile("stop-glow.png"));
      juce::PNGImageFormat().writeImageToStream(both, s);
    }
    for (int k = 0; k < 2; ++k) proc.setSwitchEngaged(knobs[static_cast<size_t>(k)], false);
    MP_CHECK(yellow(shot()) == 0, "and none with every stop in");
    mp::MasterpieceProcessor again;
    again.loadGlobalDefaults();
    MP_CHECK(again.stopGlow(), "the choice is kept");
  }
};
StopGlowTest g_stopGlow;

}  // namespace

#endif
