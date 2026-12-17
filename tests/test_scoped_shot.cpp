// The Combinations window with scoped pistons in use (D#1653), as a picture
// in MP_SHOTS (a folder) when it and MP_SHOTS_ODF (the organ) are set.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/CombinationsWindow.h"

#include <cstdlib>

namespace {

struct ScopedShotProbe final : mp::test::Test {
  ScopedShotProbe() : Test("probe.shots.scoped-pistons", mp::test::Category::Functional) {}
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
    proc.setSimpleMode(false, false);
    proc.setSampleStorage(mp::SampleStorage::Int16);
    proc.setCodeSamples(true);
    for (const char* key : {"storage", "compress", "preload"}) proc.overrideSetting(key);
    const auto r = proc.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 96000);
    MP_CHECK(r.ok, "the organ loads: " + r.error);
    if (!r.ok) return;
    proc.setCombinationsView(0);
    proc.setCombinationsFolded(mp::ui::CombinationsPanel::kFoldDivisionals);
    proc.setScopedCount(20);
    proc.setScopedRowName(0, "Reeds");
    proc.setScopedRowName(1, "Mixtures");
    // A scope of the first eight stops, its registration the first four.
    std::vector<mp::Id> stops;
    for (const auto& [id, s] : proc.organModel().stops) stops.push_back(id);
    for (size_t i = 0; i < stops.size() && i < 8; ++i) proc.setStopEngaged(stops[i], true);
    proc.setScopeArmed(true);
    proc.pressScoped(1);
    proc.setScopeArmed(false);  // Set scope stays down until let go (#1729)
    for (size_t i = 4; i < stops.size() && i < 8; ++i) proc.setStopEngaged(stops[i], false);
    proc.setCaptureMode(true);
    proc.pressScoped(1);
    proc.setCaptureMode(false);
    proc.setScopeArmed(true);
    proc.pressScoped(12);
    proc.setScopeArmed(false);
    proc.pressScoped(1);
    mp::ui::CombinationsPanel panel(proc);
    panel.setSize(900, 600);
    panel.setSize(900, panel.preferredHeight(900));
    const juce::Image shot = panel.createComponentSnapshot(panel.getLocalBounds(), true, 1.0f);
    juce::Image img(juce::Image::RGB, shot.getWidth(), shot.getHeight(), false);
    {
      juce::Graphics g(img);
      g.fillAll(juce::Colour(0xff15171c));
      g.drawImageAt(shot, 0, 0);
    }
    juce::FileOutputStream s(out.getChildFile("scoped-pistons.png"));
    s.setPosition(0);
    s.truncate();
    juce::PNGImageFormat().writeImageToStream(img, s);
  }
};
static ScopedShotProbe g_scopedShot;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
