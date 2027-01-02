// Manual changes a score writes as staff text, as Dorico does: "Gt." or "Sw."
// above a staff, matched to the organ's keyboards by their names (#1327).
#ifdef MP_TEST_HAS_SCORE

#include "MpTest.h"

#include "../src/mp_score/ScoreMarks.h"

#include <string>
#include <utility>
#include <vector>

using mp::test::Category;

namespace {

class DoricoManualsTest final : public mp::test::Test {
public:
  DoricoManualsTest() : Test("functional.score.dorico-manual-changes", Category::Functional) {}
  void run() override {
    // A French organ: Pédale, Grand-Orgue, Positif, Récit.
    const std::vector<std::pair<int, std::string>> french = {
        {1, "Pédale"}, {2, "Grand-Orgue"}, {3, "Positif"}, {4, "Récit expressif"}};
    // An English one: Pedal, Choir, Great, Swell.
    const std::vector<std::pair<int, std::string>> english = {{1, "Pedal"}, {2, "Choir"}, {3, "Great"}, {4, "Swell"}};
    const auto code = [](const char* w, const std::vector<std::pair<int, std::string>>& k) {
      return mp::manualWordCode(w, k);
    };
    MP_CHECK(code("Gt.", english) == 3 && code("Sw.", english) == 4 && code("Ch.", english) == 2 &&
                 code("Ped.", english) == 1,
             "Gt., Sw., Ch. and Ped. on an English organ, by name");
    MP_CHECK(code("G.O.", french) == 2 && code("Réc.", french) == 4 && code("Pos.", french) == 3 &&
                 code("Gt.", french) == 2 && code("Sw.", french) == 4,
             "G.O., Réc., Pos., and the English words, on a French organ");
    MP_CHECK(code("RÉC.", french) == 4 && code("Réc.", {{1, "PÉDALE"}, {2, "GRAND-ORGUE"}, {3, "RÉCIT"}}) == 3,
             "in capitals, in the score or on the organ");
    MP_CHECK(code("Man. II", english) == 3 && code("Manual 1", english) == 2, "Man. II and Manual 1 by place");
    MP_CHECK(code("II", english) == -1 && code("dolce", english) == -1 && code("Solo", english) == -1,
             "words that name no keyboard of this organ: none");

    // One part on three staves, the Swell asked for above the first.
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><score-partwise version=\"4.0\">"
        "<part-list><score-part id=\"P1\"><part-name>Organ</part-name></score-part></part-list>"
        "<part id=\"P1\"><measure number=\"1\"><attributes><divisions>1</divisions><staves>3</staves></attributes>"
        "<note><pitch><step>C</step><octave>5</octave></pitch><duration>4</duration><staff>1</staff></note>"
        "<backup><duration>4</duration></backup>"
        "<direction placement=\"above\"><direction-type><words>Sw.</words></direction-type><staff>2</staff></direction>"
        "<note><pitch><step>E</step><octave>4</octave></pitch><duration>4</duration><staff>2</staff></note>"
        "<backup><duration>4</duration></backup>"
        "<note><pitch><step>C</step><octave>3</octave></pitch><duration>4</duration><staff>3</staff></note>"
        "</measure></part></score-partwise>";
    mp::ScoreMarks marks;
    MP_CHECK(marks.load(xml), "the score reads");
    MP_CHECK(marks.staffTexts.size() == 1, "one staff text: " + std::to_string(marks.staffTexts.size()));
    if (marks.staffTexts.size() == 1) {
      const auto& t = marks.staffTexts[0];
      MP_CHECK(t.words == "Sw." && t.staff == 2, "Sw. on staff 2, got " + t.words + " on " + std::to_string(t.staff));
      MP_CHECK(marks.notes().size() == 3 && t.note == marks.notes()[1], "before the second staff's note: " + t.note);
    }
    MP_CHECK(marks.engraving().find("Sw.") != std::string::npos, "and still printed on the page");
  }
};

static DoricoManualsTest g_doricoManuals;

}  // namespace

#endif  // MP_TEST_HAS_SCORE
