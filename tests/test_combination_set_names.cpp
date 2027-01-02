// Save as new set: a name that is none, and the name of a set that is there.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::SmallOrgan;

class CombinationSetNamesTest final : public mp::test::Test {
public:
  CombinationSetNamesTest() : Test("functional.combinations.set-names", Category::Functional) {}
  void run() override {
    SmallOrgan organ("mp-set-names", 1, 7210);
    Hands h(organ.odf);
    auto& p = h.proc;
    MP_CHECK(p.saveCombinationSetAs("Advent") && p.combinationSetName() == "Advent", "a new set, in use from then on");
    MP_CHECK(p.saveCombinationSetAs("Lent") && p.combinationSetName() == "Lent", "and another");
    MP_CHECK(!p.saveCombinationSetAs("...") && p.combinationSetName() == "Lent", "dots are no name");
    MP_CHECK(p.combinationSetCalled("Advent") == std::optional<std::string>("Advent"), "Advent is there");
    MP_CHECK(p.combinationSetCalled("Advent.") == std::optional<std::string>("Advent"), "its file's name ends before the dot");
    MP_CHECK(!p.combinationSetCalled("Easter").has_value() && !p.combinationSetCalled("").has_value(),
             "Easter is free, and no name is none");
    const auto other = p.combinationSetCalled("advent");
    MP_CHECK(juce::File::areFileNamesCaseSensitive() ? !other.has_value() : other == std::optional<std::string>("Advent"),
             "advent is the same file where the system says so");
    if (other.has_value()) {
      MP_CHECK(p.saveCombinationSetAs("advent") && p.combinationSetName() == "Advent", "and keeps its spelling");
      MP_CHECK(p.combinationSets().size() == 3, "with no set more");
    }
  }
};
CombinationSetNamesTest g_combinationSetNames;

}  // namespace

#endif
