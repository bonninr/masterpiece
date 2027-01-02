// The Voicing tab with a rank's EQ set, and that EQ as Rank EQ... opens it
// (#1771), as pictures in MP_SHOTS (a folder) when it and MP_SHOTS_ODF (the
// organ) are set: the two shelves on the Bass and Brightness faders, a peak
// of its own on the curve.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Settings.h"

#include <algorithm>
#include <cstdlib>

namespace {

void writeShot(juce::Component& c, const juce::File& file) {
  const juce::Image shot = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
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

struct RankEqShotProbe final : mp::test::Test {
  RankEqShotProbe() : Test("probe.shots.rank-eq", mp::test::Category::Functional) {}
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
    const auto r = proc.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 96000);
    MP_CHECK(r.ok, "the organ loads: " + r.error);
    if (!r.ok) return;
    std::vector<mp::Id> ranks;
    for (const auto& [id, rank] : proc.organModel().ranks)
      if (proc.ranksLeftOut().count(id) == 0) ranks.push_back(id);
    std::sort(ranks.begin(), ranks.end());
    MP_CHECK(!ranks.empty(), "a rank to voice");
    if (ranks.empty()) return;
    auto eq = mp::VoicingSet::toneEqAsComes();
    eq.on = true;
    eq.bandsDb[0] = 3.0;
    eq.bandsDb[1] = -2.0;
    eq.addBand();
    eq.hz[2] = 800.0;
    eq.q[2] = 2.0;
    eq.bandsDb[2] = -4.0;
    proc.voicing().live().setRankEq(ranks.front(), eq);
    proc.applyVoicingEq();

    mp::ui::VoicingPanel voicing(proc);
    voicing.setSize(1000, 820);
    writeShot(voicing, out.getChildFile("voicing-rank-eq.png"));
    auto panel = mp::ui::makeRankEqPanel(proc, {ranks.front()});
    writeShot(*panel, out.getChildFile("rank-eq.png"));
  }
};
static RankEqShotProbe g_rankEqShot;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
