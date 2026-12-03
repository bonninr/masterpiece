// One rank's voicing given to another (#1390): its rank values, and each
// pipe's own to the pipe on the same key; a pipe on a key the source lacks
// goes back to neutral, and the source keeps its own.
#include "MpTest.h"
#include "../src/mp_audio/VoicingSet.h"

namespace {

class CopyRankVoicingTest final : public mp::test::Test {
public:
  CopyRankVoicingTest() : Test("unit.voicing.copy-rank", mp::test::Category::Functional) {}
  void run() override {
    mp::VoicingSet set;
    mp::PipeVoicing rank;
    rank.gainDb = -3.0f;
    rank.brightnessDb = 2.0f;
    set.setRank(1, rank);
    mp::PipeVoicing c4;
    c4.tuningCents = 7.0f;
    set.setPipe(101, c4);  // rank 1, key 60
    mp::PipeVoicing old;
    old.gainDb = 5.0f;
    set.setPipe(203, old);  // rank 2, key 84, which rank 1 lacks
    const std::vector<std::pair<int, mp::Id>> from{{36, 100}, {60, 101}};
    const std::vector<std::pair<int, mp::Id>> to{{60, 201}, {72, 202}, {84, 203}};
    mp::copyRankVoicing(set, 1, from, 2, to);
    MP_CHECK(set.rank(2).gainDb == -3.0f && set.rank(2).brightnessDb == 2.0f, "the rank values copied");
    MP_CHECK(set.pipe(201).tuningCents == 7.0f, "the pipe on the same key takes the source pipe's tuning");
    MP_CHECK(set.pipe(202).isNeutral(), "a key the source pipe has no voicing on stays neutral");
    MP_CHECK(set.pipe(203).isNeutral(), "a pipe on a key the source lacks goes back to neutral");
    MP_CHECK(set.rank(1).gainDb == -3.0f && set.pipe(101).tuningCents == 7.0f, "the source keeps its own");
    mp::copyRankVoicing(set, 1, from, 1, from);
    MP_CHECK(set.pipe(101).tuningCents == 7.0f, "a rank copied to itself is left as it is");
  }
};
static CopyRankVoicingTest g_copyRankVoicing;

}  // namespace
