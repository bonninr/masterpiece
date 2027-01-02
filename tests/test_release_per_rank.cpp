// A release length per rank (#1784): kept with the voicing, given to every
// rank of a stop or a perspective, and saved with the organ.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/VoicingSelection.h"

using mp::test::Category;

class ReleasePerRankTest final : public mp::test::Test {
public:
  ReleasePerRankTest() : Test("functional.voicing.release-per-rank", Category::Functional) {}
  void run() override {
    mp::PipeVoicing a, b;
    a.releaseMs = 800;
    b.add(a);
    MP_CHECK(b.releaseMs == 800 && !b.isNeutral(), "a length counts as voicing");
    a.releaseMs = 300;
    b.add(a);
    MP_CHECK(b.releaseMs == 300, "the shorter counts");
    b.add(mp::PipeVoicing{});
    MP_CHECK(b.releaseMs == 300, "none changes nothing");

    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/m24.expression.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const auto settings = proc.settingsFileFor(odf);
    settings.deleteFile();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    std::vector<mp::Id> ranks;
    for (const auto& [id, rank] : proc.organModel().ranks) ranks.push_back(id);
    MP_CHECK(!ranks.empty(), "it has a rank");
    mp::PipeVoicing v;
    v.releaseMs = 650;
    v.gainDb = -9.0f;
    mp::setVoicing(proc.voicing().live(), proc.organModel(), {ranks, mp::VoicingScope::Rank, 60}, v, mp::kVoicingRelease);
    for (const mp::Id id : ranks)
      MP_CHECK(proc.voicing().live().rank(id).releaseMs == 650 && proc.voicing().live().rank(id).gainDb == 0.0f,
               "every rank chosen takes the length, and only that");
    MP_CHECK(proc.saveSettings(), "saved");
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok && proc.voicing().live().rank(ranks.front()).releaseMs == 650,
             "and there when the organ opens again");
    v.releaseMs = 0;
    mp::setVoicing(proc.voicing().live(), proc.organModel(), {ranks, mp::VoicingScope::Rank, 60}, v, mp::kVoicingRelease);
    MP_CHECK(proc.voicing().live().empty(), "Max leaves nothing behind");
    settings.deleteFile();
  }
};
static ReleasePerRankTest g_releasePerRank;

#endif
