// The top bar's live figures (#1746): voices, processor and sample memory
// follow the organ, warn at their limits and open the statistics. With
// MP_SHOTS set to a folder the bar is drawn there.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_ui/BarReadouts.h"
#include "../src/mp_ui/Ui.h"

#include <cstdlib>

namespace {

using mp::ui::BarReadout;

class BarReadoutsTest final : public mp::test::Test {
public:
  BarReadoutsTest() : Test("functional.ui.bar-readouts", mp::test::Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-bar-readouts");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(folder);
    bar();
    mp::setDataFolder(previous);
    folder.deleteRecursively();
  }

private:
  void bar() {
    using Tone = BarReadout::Tone;
    MP_CHECK(BarReadout::voicesTone(100, 1000) == Tone::Calm && BarReadout::voicesTone(950, 1000) == Tone::Near &&
                 BarReadout::voicesTone(1000, 1000) == Tone::Over,
             "the voices warn near the limit and at it");

    mp::MasterpieceProcessor proc;
    proc.setRateAndBufferSizeDetails(48000.0, 256);  // as a device does: blocks are timed against it
    proc.prepareToPlay(48000.0, 256);
    proc.setTopBar("volume,panic,voices,processor,memory");
    {
      mp::ui::MasterpieceEditor editor(proc);
      editor.setSize(1280, 700);
      BarReadout* figures[3] = {};
      int n = 0;
      for (const char* key : {"voices", "processor", "memory"}) {
        auto* r = dynamic_cast<BarReadout*>(editor.topBarExtras().find(key));
        MP_CHECK(r != nullptr && editor.getLocalBounds().contains(r->getBounds()) && r->getWidth() >= 50,
                 std::string(key) + " is on the bar, inside the window");
        if (r == nullptr) return;
        figures[n++] = r;
      }
      MP_CHECK(proc.liveStats(), "the engine times its blocks while the processor figure shows");
      juce::AudioBuffer<float> audio(proc.getTotalNumOutputChannels(), 256);
      juce::MidiBuffer midi;
      for (int b = 0; b < 40; ++b) proc.processBlock(audio, midi);
      for (auto* r : figures) r->look();
      MP_CHECK(figures[0]->text() == "0" && figures[0]->tone() == Tone::Calm, "no voice sounds without an organ");
      MP_CHECK(figures[1]->text().endsWith("%") && figures[1]->text() != "0 %",
               "the processor reads the blocks just played, in percent: " + figures[1]->text().toStdString());
      figures[1]->look();
      MP_CHECK(figures[1]->text() == "0 %", "and nothing when none has played since");
      MP_CHECK(figures[2]->text().endsWith("B"), "the memory reads in MB or GB: " + figures[2]->text().toStdString());

      // The statistics window counts too; closed, it leaves the bar its count.
      proc.setLiveStats(true);
      proc.setLiveStats(false);
      MP_CHECK(proc.liveStats(), "one of two that look goes, the other keeps its figures");

      if (const char* dir = std::getenv("MP_SHOTS")) {
        const juce::File out = juce::File(juce::String::fromUTF8(dir)).getChildFile("bar-readouts.png");
        out.deleteFile();
        juce::FileOutputStream s(out);
        juce::PNGImageFormat().writeImageToStream(editor.createComponentSnapshot({0, 0, editor.getWidth(), 60}, true, 2.0f), s);
      }
      editor.topBarExtras().show({"volume"});
      MP_CHECK(!proc.liveStats(), "off the bar, the timing stops");
    }
    MP_CHECK(!proc.liveStats(), "and it stays off after the window closes");
  }
};
static BarReadoutsTest g_barReadouts;

}  // namespace
#endif  // MP_TEST_HAS_AUDIO
