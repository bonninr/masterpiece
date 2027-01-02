// The Rank routing panel of an organ with a level slider for each division's
// mic position, as a picture in MP_SHOTS (a folder) when it and MP_SHOTS_ODF
// (the organ) are set: one column for each position. A second picture shows
// the noises of the organ alone.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Settings.h"

#include <cstdlib>

namespace {

struct RankGridShotProbe final : mp::test::Test {
  RankGridShotProbe() : Test("probe.shots.rank-grid", mp::test::Category::Functional) {}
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
    // Two seconds of each sample, 16 bits: the picture needs the ranks only.
    proc.setSampleStorage(mp::SampleStorage::Int16);
    proc.setCodeSamples(true);
    for (const char* key : {"storage", "compress", "preload"}) proc.overrideSetting(key);
    const auto r = proc.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 96000);
    MP_CHECK(r.ok, "the organ loads: " + r.error);
    if (!r.ok) return;
    auto panel = mp::ui::makeRankRoutingPanel(proc);
    panel->setSize(800, 700);
    picture(*panel, out.getChildFile("rank-routing-grid.png"));
    for (auto* c : panel->getChildren()) {
      auto* box = dynamic_cast<juce::ComboBox*>(c);
      for (int i = 0; box != nullptr && i < box->getNumItems(); ++i) {
        if (box->getItemText(i) != TRANS("Noises")) continue;
        box->setSelectedId(box->getItemId(i), juce::sendNotificationSync);
        picture(*panel, out.getChildFile("rank-routing-noises.png"));
        return;
      }
    }
  }

private:
  static void picture(juce::Component& panel, const juce::File& file) {
    const juce::Image shot = panel.createComponentSnapshot(panel.getLocalBounds(), true, 1.0f);
    juce::Image img(juce::Image::RGB, shot.getWidth(), shot.getHeight(), false);
    {
      juce::Graphics g(img);
      g.fillAll(juce::Colour(0xff15171c));
      g.drawImageAt(shot, 0, 0);
    }
    juce::FileOutputStream s(file);
    s.setPosition(0);
    s.truncate();
    juce::PNGImageFormat().writeImageToStream(img, s);
  }
};
static RankGridShotProbe g_rankGridShot;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
