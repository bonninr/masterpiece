// The console of an organ, as a picture in MP_SHOTS (a folder) when it and
// MP_SHOTS_ODF (the organ) are set: its first page, at the artwork's size.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Console.h"

#include <cstdlib>

namespace {

struct ConsoleShotProbe final : mp::test::Test {
  ConsoleShotProbe() : Test("probe.shots.console", mp::test::Category::Functional) {}
  void run() override {
    const char* dir = std::getenv("MP_SHOTS");
    const char* odf = std::getenv("MP_SHOTS_ODF");
    if (dir == nullptr || odf == nullptr) return;
    const juce::File out(juce::String::fromUTF8(dir));
    out.createDirectory();
    mp::setDataFolder(out.getChildFile("data"));
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    proc.setSampleStorage(mp::SampleStorage::Int16);
    proc.setCodeSamples(true);
    for (const char* key : {"storage", "compress", "preload"}) proc.overrideSetting(key);
    const auto r = proc.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 24000);
    MP_CHECK(r.ok, "the organ loads: " + r.error);
    if (!r.ok) return;
    // A few stops drawn, as in playing.
    int seen = 0;
    for (const auto& s : proc.stopList())
      if (s.playable && !s.control && (seen++ % 2) == 0 && seen < 12) proc.setStopEngaged(s.stopId, true);
    juce::AudioBuffer<float> buf(2, 256);
    for (int i = 0; i < 4; ++i) {
      juce::MidiBuffer none;
      proc.processBlock(buf, none);
    }
    proc.setStopGlow(std::getenv("MP_SHOTS_GLOW") != nullptr);
    mp::ui::ConsoleView console(proc);
    const auto size = console.artworkBounds();
    console.setSize(juce::jmax(400, size.getRight()), juce::jmax(300, size.getBottom()));
    const juce::Image shot = console.createComponentSnapshot(console.getLocalBounds(), true, 1.0f);
    juce::Image img(juce::Image::RGB, shot.getWidth(), shot.getHeight(), false);
    {
      juce::Graphics g(img);
      g.fillAll(juce::Colour(0xff15171c));
      g.drawImageAt(shot, 0, 0);
    }
    juce::FileOutputStream s(out.getChildFile("console.png"));
    s.setPosition(0);
    s.truncate();
    juce::PNGImageFormat().writeImageToStream(img, s);
  }
};
static ConsoleShotProbe g_consoleShot;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
