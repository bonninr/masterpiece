// Reversible pistons in the player's own combinations (#1329): a piston set
// to a scope of stops, couplers and tremulants draws what of it is off, and
// once all of it is on, pushes in what it drew and nothing else. A scope of
// one is a plain toggle. Kept in the combination set file.
#include "MpTest.h"

#include "../src/mp_control/PlayerCombinations.h"

#include <set>

using mp::test::Category;

namespace {

using PC = mp::PlayerCombinations;

PC::Element stop(mp::Id id) {
  PC::Element e;
  e.id = id;
  e.name = "stop " + std::to_string(id);
  return e;
}

// The organ the test plays: what is drawn, moved by the changes a piston gives.
struct Organ {
  std::set<mp::Id> drawn;
  PC::Reader reader() const {
    return [this](const PC::Element& e) { return drawn.count(e.id) != 0; };
  }
  void apply(const std::vector<PC::Change>& changes) {
    for (const auto& c : changes) {
      if (c.engage) drawn.insert(c.id);
      else drawn.erase(c.id);
    }
  }
};

class ReversiblePistonsTest final : public mp::test::Test {
public:
  ReversiblePistonsTest() : Test("functional.combinations.reversible-pistons", Category::Functional) {}

  void run() override {
    PC pc;
    pc.reset({stop(1), stop(2), stop(3), stop(4)}, {});
    Organ organ;
    std::vector<PC::Change> out;

    MP_CHECK(PC::kMaxReversibles == 100, "a hundred reversibles: a Launchpad's 80 and toe studs");
    MP_CHECK(!pc.reversibleSet(1), "a reversible is not set at first");
    pc.fireReversible(1, organ.reader(), out);
    MP_CHECK(out.empty(), "a reversible nobody set does nothing");

    // Set to stops 2 and 3, as Set and the piston set a general.
    organ.drawn = {2, 3};
    MP_CHECK(pc.captureReversible(1, organ.reader()), "a reversible is set");
    MP_CHECK(pc.reversibleSet(1), "and says so");
    MP_CHECK(!pc.captureReversible(0, organ.reader()) && !pc.captureReversible(PC::kMaxReversibles + 1, organ.reader()),
             "a reversible that does not exist is not set");

    // The player's registration: 1 and 3. The piston draws 2, the one of its
    // scope that is off, and leaves 1 and 3 as they are.
    organ.drawn = {1, 3};
    out.clear();
    pc.fireReversible(1, organ.reader(), out);
    organ.apply(out);
    MP_CHECK((organ.drawn == std::set<mp::Id>{1, 2, 3}), "the piston draws what of its scope is off");
    MP_CHECK(out.size() == 1, "and gives no change for the rest");

    // All of it on: it pushes in 2, which it drew, and keeps 3, which the
    // player drew, and 1, outside its scope.
    out.clear();
    pc.fireReversible(1, organ.reader(), out);
    organ.apply(out);
    MP_CHECK((organ.drawn == std::set<mp::Id>{1, 3}), "back: only what the piston drew goes in");

    // Everything of its scope drawn by the player: nothing of it is the
    // piston's, so nothing goes in.
    organ.drawn = {2, 3};
    out.clear();
    pc.fireReversible(1, organ.reader(), out);
    MP_CHECK(out.empty(), "a scope the player drew is left as it is");

    // A scope of one stop is a toggle.
    organ.drawn = {4};
    MP_CHECK(pc.captureReversible(2, organ.reader()), "a reversible of one stop");
    out.clear();
    pc.fireReversible(2, organ.reader(), out);
    organ.apply(out);
    MP_CHECK(organ.drawn.empty(), "one stop drawn by the player: the piston pushes it in");
    out.clear();
    pc.fireReversible(2, organ.reader(), out);
    organ.apply(out);
    MP_CHECK((organ.drawn == std::set<mp::Id>{4}), "and draws it again");

    // Lit while all of its scope is on, as a toggle shows it is in.
    MP_CHECK(pc.reversibleLit(2, organ.reader()), "lit with its stop drawn");
    organ.drawn = {};
    MP_CHECK(!pc.reversibleLit(2, organ.reader()) && !pc.reversibleLit(3, organ.reader()),
             "dark with it off, and when not set");
    organ.drawn = {4};

    // How many are shown: none at first, kept with the set.
    MP_CHECK(pc.reversibleCount() == 0, "no reversibles shown at first");
    pc.setReversibleCount(20);
    pc.setReversibleCount(PC::kMaxReversibles + 5);
    MP_CHECK(pc.reversibleCount() == PC::kMaxReversibles, "at most a hundred shown");
    pc.setReversibleCount(20);

    // Kept in the set file, without what it drew: a loaded set starts fresh.
    const std::string text = pc.toText();
    MP_CHECK(text.find("reversible 1 ") != std::string::npos, "saved as a line of its own:\n" + text);
    PC back;
    back.reset({stop(1), stop(2), stop(3), stop(4)}, {});
    MP_CHECK(back.fromText(text), "the file reads back");
    MP_CHECK(back.reversibleSet(1) && back.reversibleSet(2) && !back.reversibleSet(3), "the reversibles read back");
    MP_CHECK(back.reversibleCount() == 20, "and how many are shown");
    organ.drawn = {};
    out.clear();
    back.fireReversible(1, organ.reader(), out);
    organ.apply(out);
    MP_CHECK((organ.drawn == std::set<mp::Id>{2, 3}), "with their scope");

    back.clearReversible(1);
    MP_CHECK(!back.reversibleSet(1), "a reversible is cleared");
    back.clearAll();
    MP_CHECK(!back.reversibleSet(2), "clearing the set clears the reversibles");
    MP_CHECK(back.reversibleCount() == 0, "and shows none");
  }
};

ReversiblePistonsTest g_reversiblePistons;

} // namespace
