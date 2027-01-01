// The organ editor without its window: a session on the organ that is open,
// the file it is saved in, and that organ played.
#include "MpTest.h"

#if defined(MP_TEST_HAS_EDITOR) && defined(MP_TEST_HAS_AUDIO)

#include "EditorTestOrgan.h"

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/OrganExtension.h"
#include "../src/mp_editor/Catalogue.h"
#include "../src/mp_editor/EditSession.h"
#include "../src/mp_editor/Layouts.h"
#include "../src/mp_editor/OrganFile.h"
#include "../src/mp_ui/Console.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <vector>

using mp::test::Category;
using mp::test::ConsoleOrgan;
using mp::test::EditorFolder;
using mp::test::Heard;
using mp::test::writeConsoleOrgan;

namespace {

using mp::EditKind;
using mp::EditRef;
using mp::Id;
using mp::OrganEdits;
using mp::editor::Box;
using mp::editor::EditSession;
using mp::editor::NewStop;
using mp::editor::Thing;
using Msg = juce::MidiMessage;

std::string pathOf(const juce::File& f) { return f.getFullPathName().toStdString(); }

Heard play(mp::MasterpieceProcessor& p, int blocks) {
  Heard h;
  for (int b = 0; b < blocks; ++b) {
    juce::AudioBuffer<float> buf(2, 256);
    buf.clear();
    juce::MidiBuffer m;
    p.processBlock(buf, m);
    h.take(buf);
  }
  return h;
}

// One stop alone on one key, from the press on.
Heard hear(mp::MasterpieceProcessor& p, Id stop, Id keyboard, int note) {
  play(p, 800);
  p.setStopEngaged(stop, true);
  play(p, 8);
  p.pressKeyDirect(keyboard, note, true);
  Heard h = play(p, 100);
  p.pressKeyDirect(keyboard, note, false);
  play(p, 200);
  p.setStopEngaged(stop, false);
  return h;
}

// Where the test organ's things are; what the console view says in the
// program.
std::optional<Box> boxIn(const mp::OrganModel& m, Thing t) {
  for (const auto& [page, p] : m.displayPages) {
    if (t.kind == Thing::Kind::Picture)
      for (const auto& i : p.instances)
        if (i.instanceId == t.id) return Box{i.leftPx, i.topPx, i.widthPx > 0 ? i.widthPx : i.imageSetId == 12 ? 800 : 60, i.heightPx > 0 ? i.heightPx : i.imageSetId == 12 ? 600 : 50};
    if (t.kind == Thing::Kind::Text)
      for (const auto& x : p.texts)
        if (x.textInstanceId == t.id) {
          Box b{x.xPx, x.yPx, x.boxWidthPx, x.boxHeightPx};
          if (const auto on = boxIn(m, {Thing::Kind::Picture, x.attachedInstanceId}); on && x.posRelativeToInstance) {
            b.x += on->x;
            b.y += on->y;
          }
          return b;
        }
  }
  return std::nullopt;
}

struct Session {
  std::unique_ptr<EditSession> s;
  explicit Session(mp::MasterpieceProcessor& p) {
    s = mp::editor::openSession(p, [this](Thing t) { return s != nullptr ? boxIn(*s->look(), t) : std::nullopt; });
  }
  EditSession* operator->() { return s.get(); }
  const mp::ImageSetInstance& picture(Id id) { return *s->picture(id); }
  const mp::TextInstance& text(Id id) { return *s->text(id); }
};
Thing knob(Id id) { return {Thing::Kind::Picture, id}; }
Thing words(Id id) { return {Thing::Kind::Text, id}; }

class EditorSessionTest final : public mp::test::Test {
public:
  EditorSessionTest() : Test("functional.editor.session", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-session");
    const auto odf = writeConsoleOrgan(folder.dir);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    Session s(p);
    const auto start = s->look();
    MP_CHECK(!s->changed() && !s->canUndo() && !s->soundsOther(), "a session begins with no change");
    MP_CHECK(s->stopOf(32) == 902 && s->switchOf(35) == 1201 && s->stopOf(35) == 0 && s->controlOf(39) == 5 && s->knobsOf(902) == std::vector<Id>{32},
             "it knows what each knob works");
    MP_CHECK(s->textsOf(32) == std::vector<Id>{52} && s->textsOf(34) == std::vector<Id>{54} && s->textsOf(35).empty() && s->textsOf(21).empty(),
             "and which text goes with it, placed from it or beside it with its name");

    // A drag is one step, and the text comes along.
    MP_CHECK(s->move({{knob(32), 5, 3}}, 0, "drag") && s->move({{knob(32), 5, 7}}, 0, "drag"), "a knob moves");
    s->settle();
    MP_CHECK(s.picture(32).leftPx == 170 && s.picture(32).topPx == 110 && s.text(52).xPx == -15 && s->changed() && !s->soundsOther(),
             "by both moves, and its text is placed from it as before");
    MP_CHECK(s->move({{knob(34), 0, 40}}, 0) && s.text(54).yPx == 195, "a text with a place of its own moves too");
    MP_CHECK(s->undo() && s.picture(34).topPx == 100 && s.text(54).yPx == 155 && s->undoes() == "Move" && s->undo() && s.picture(32).leftPx == 160 && !s->canUndo() &&
                 !s->changed(),
             "each drag is one step back");
    MP_CHECK(s->redo() && s->redo() && !s->redo() && s.text(54).yPx == 195 && s.picture(32).leftPx == 170, "and forward");
    MP_CHECK(s->move({{knob(32), 10, 0}, {words(52), 10, 0}}, 0) && s.picture(32).leftPx == 180 && s.text(52).xPx == -15, "marked with its text, it is not moved twice");
    MP_CHECK(!s->move({{knob(32), 0, 0}}, 0) && !s->move({}, 0) && !s->move({{knob(12345), 1, 1}}, 0), "nothing moved is no step");

    // Another size, another layer.
    MP_CHECK(s->place(knob(33), 300, {}, 90, 75, 0) && s.picture(33).leftPx == 300 && s.picture(33).topPx == 100 && s.picture(33).widthPx == 90 && s.picture(33).heightPx == 75,
             "a knob gets a size");
    MP_CHECK(s->place(words(53), 400, 200, {}, {}, 0) && s.text(53).xPx == 100 && s.text(53).yPx == 100, "a text is placed on the page, and stays bound to its knob");
    MP_CHECK(s->layer({knob(31)}, true) && s.picture(31).layer == 3 && !s->layer({knob(31)}, true) && s->layer({knob(31)}, false) && s.picture(31).layer == 0 &&
                 !s->layer({knob(31)}, false),
             "to the front and back over the wood");

    // Names, with the text on the console.
    MP_CHECK(s->renameStop(902, "Prestant 8", "typing") && s.text(52).text == "Prestant 8" && s->look()->stops.at(902).name == "Prestant 8" && !s->soundsOther(), "a stop's name");
    MP_CHECK(s->renameSwitch(1201, "II/I") && s->look()->switches.at(1201).name == "II/I", "a coupler's");
    MP_CHECK(s->renameControl(5, "Box") && s->look()->continuousControls.at(5).name == "Box" && s->renameDivision(801, "Pedaal") && s->look()->divisions.at(801).name == "Pedaal",
             "a shoe's and a division's");
    s->label(52, "Text", [](OrganEdits::Label& l) { l.size = 20; });
    MP_CHECK(s->look()->textStyles.at(s.text(52).styleId).sizePx == 20 && s->look()->textStyles.at(1).sizePx == 14, "one text in larger letters, the others as they were");

    // A knob copied: a stop of its own, with the text.
    const auto made = s->clone({knob(33)}, 0, 120);
    MP_CHECK(made.size() == 1 && s->soundsOther(), "a knob is copied");
    const Id copy = made[0].id, stop = s->stopOf(copy);
    MP_CHECK(mp::isEditId(copy) && mp::isEditId(stop) && s.picture(copy).leftPx == 300 && s.picture(copy).topPx == 220 && s.picture(copy).widthPx == 90 && s.picture(copy).imageSetId == 11,
             "beside the first, of its size and with its picture");
    const auto written = s->textsOf(copy);
    MP_CHECK(written.size() == 1 && s.text(written[0]).text == "Octave 4" && s.text(written[0]).posRelativeToInstance && s.text(written[0]).xPx == 100 &&
                 s->look()->textStyles.at(s.text(written[0]).styleId).sizePx == 14 && s->look()->textStyles.at(s.text(written[0]).styleId).faceWindows == "Arial",
             "and its text in the same letters");
    const auto& e = s->edits().stops.at(mp::editNumber(EditKind::Stop, stop));
    MP_CHECK(e.name == "Octave 4" && e.division == 802 && e.ranks.size() == 1 && e.ranks[0].rank == EditRef::of(203) && e.ranks[0].firstKey == 36 && e.ranks[0].keys == 61,
             "on the ranks of the first");
    MP_CHECK(s->renameStop(stop, "Quint 3") && s.text(written[0]).text == "Quint 3" && s.text(53).text == "Octave 4", "it takes a name of its own");
    // A second knob for one thing.
    const auto twin = s->clone({knob(32), knob(35), knob(39)}, 10, 10, true);
    MP_CHECK(twin.size() == 3 && s->stopOf(twin[0].id) == 902 && s->switchOf(twin[1].id) == 1201 && s->controlOf(twin[2].id) == 5 && s->knobsOf(902).size() == 2,
             "or it is a second knob of the same stop, coupler and shoe");
    MP_CHECK(s->remove({twin[0]}) && s->look()->stops.count(902) == 1 && s->remove({knob(32)}) && s->look()->stops.count(902) == 0 && s->text(52) == nullptr,
             "a stop goes with its last knob, and so does the text");
    MP_CHECK(s->undo() && s->look()->stops.count(902) == 1 && s->text(52) != nullptr, "and comes back with it");

    // What is taken away leaves nothing in the file.
    const size_t stops = s->edits().stops.size();
    MP_CHECK(s->remove({made[0]}) && s->edits().stops.size() == stops - 1 && s->picture(copy) == nullptr, "a copy is taken away again");

    // Pages.
    const Id echo = s->addPage("Echo", 640, 480);
    MP_CHECK(s->pages() == std::vector<Id>({1, 2, echo}) && s->movePage(echo, -1) && s->pages() == std::vector<Id>({1, echo, 2}) && !s->movePage(1, -1), "a page comes and moves");
    MP_CHECK(s->toPage({knob(33)}, echo) && s->renamePage(echo, "Positif") && s->look()->displayPages.at(echo).instances.size() == 1 && s->look()->displayPages.at(echo).texts.size() == 1,
             "a knob goes there with its text");
    const auto text = s->addText(echo, "Positif", 100, 20);
    MP_CHECK(text.id != 0 && s->text(text.id) != nullptr, "and gets a heading");
    MP_CHECK(s->removePage(2) && s->pages() == std::vector<Id>({1, echo}) && s->removePage(1) && !s->removePage(echo), "a page goes, but never the last");
    MP_CHECK(s->undo(), "back");

    // A stop from nothing but its description.
    NewStop fresh;
    fresh.name = "Gedackt 8";
    fresh.division = 803;
    fresh.ranks.push_back({});
    fresh.ranks[0].made.recipe = {{"StopType", "Gedackt"}, {"Footage", "8"}};
    fresh.ranks.push_back({204, {}, {}, 60, 12, -12});
    const Id gedackt = s->addStop(fresh, 1, EditRef::of(11), 400, 220, 2, 1, 31);
    const auto knobs = s->knobsOf(gedackt);
    MP_CHECK(gedackt != 0 && knobs.size() == 1 && s->textsOf(knobs[0]).size() == 1 && s.text(s->textsOf(knobs[0])[0]).text == "Gedackt 8" && s->edits().ranks.size() == 1,
             "a stop of one rank of each kind, with a knob like another's");

    // All of it undone is the organ as it was.
    while (s->undo()) {}
    MP_CHECK(!s->changed() && s->look()->stops.size() == start->stops.size() && s->look()->displayPages.at(1).instances.size() == start->displayPages.at(1).instances.size() &&
                 s.picture(32).leftPx == 160 && s.text(52).text == "Principal 8",
             "all steps back, the organ is as it was");
  }
};
static EditorSessionTest g_session;

// The ranks under a stop: which keys play them, how loud, how high.
class EditorRanksTest final : public mp::test::Test {
public:
  EditorRanksTest() : Test("functional.editor.ranks", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-ranks");
    const auto odf = writeConsoleOrgan(folder.dir);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    const Heard principal = hear(p, 902, 702, 60), octave = hear(p, 903, 702, 60), subbass = hear(p, 901, 701, 36);
    Session s(p);
    auto all = s->parts(902);
    MP_CHECK(all.size() == 1 && all[0].name == "Principal 8" && all[0].source.name.empty() && all[0].firstKey == 36 && all[0].keys == 61 && all[0].shift == 0, "a stop says its ranks");
    MP_CHECK(s->plays(902) && !s->plays(0) && !s->plays(12345), "and that it has pipes");

    MP_CHECK(s->keys(902, 0, "Keys", [](OrganEdits::StopRank& r) { r.firstKey = 60, r.keys = 37; }, "keys") && s->soundsOther(), "half the keyboard");
    MP_CHECK(s->parts(902)[0].firstKey == 60 && s->parts(902)[0].keys == 37 && s->edits().stops.size() == 1 && s->edits().ranks.empty(), "of the organ's own rank");
    MP_CHECK(s->sound(902, 0, "Level", [](OrganEdits::Rank& r) { r.gain = -6.0206; }, "level") && s->sound(902, 0, "Level", [](OrganEdits::Rank& r) { r.gain = -12.0412; }, "level"),
             "its level");
    MP_CHECK(s->edits().ranks.size() == 1 && s->parts(902)[0].made.gain == -12.0412 && s->parts(902)[0].name == "Principal 8" && s->parts(902)[0].firstKey == 60, "on a rank of its own, once");
    s->undo();
    MP_CHECK(s->edits().ranks.empty() && s->parts(902)[0].firstKey == 60 && s->redo(), "one step for the way of the fader");

    // Two ranks for the Octave, one of them the Principal's an octave down.
    NewStop::Part below;
    below.rank = 202;
    below.shift = 12;
    MP_CHECK(s->addPart(903, below) && s->parts(903).size() == 2 && s->parts(903)[1].name == "Principal 8" && s->parts(903)[1].shift == 12, "a rank more");
    // A copy shares its ranks until one is changed.
    const Id copy = s->stopOf(s->clone({knob(32)}, 0, 200)[0].id);
    MP_CHECK(s->edits().ranks.size() == 1 && s->parts(copy)[0].made.gain == -12.0412, "a copy of the stop plays the same rank");
    s->sound(copy, 0, "Level", [](OrganEdits::Rank& r) { r.gain.reset(); });
    MP_CHECK(s->edits().ranks.size() == 2 && !s->parts(copy)[0].made.gain && s->parts(902)[0].made.gain == -12.0412, "until one of them gets another level");
    MP_CHECK(!s->dropPart(901, 0) && s->dropPart(copy, 0) == false, "the last rank stays");

    mp::editor::christen(*s.s, "Ranks");
    const auto file = mp::editor::freeFileFor(folder.dir.getChildFile("Organs"), "Ranks");
    MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk() && p.loadOrgan(file, 0, false).ok, "saved and opened");
    const Heard soft = hear(p, 902, 702, 60);
    MP_CHECK(std::abs(soft.at(261.6256) / principal.at(261.6256) - 0.25) < 0.005, "12 dB less is a quarter: " + std::to_string(soft.at(261.6256) / principal.at(261.6256)));
    MP_CHECK(hear(p, 902, 702, 59).peak < 1e-5f, "nothing below its lowest key");
    const Heard both = hear(p, 903, 702, 60);
    MP_CHECK(std::abs(both.at(2.0 * 261.6256) - octave.at(2.0 * 261.6256) - principal.at(261.6256)) < 0.03 * octave.at(2.0 * 261.6256), "the Octave with a second rank at its pitch");
    MP_CHECK(hear(p, 901, 701, 36).left == subbass.left, "the others as they were");
    Session again(p);
    MP_CHECK(again->dropPart(903, 1) && again->parts(903).size() == 1 && again->parts(903)[0].name == "Octave 4", "and the rank goes again");
  }
};
static EditorRanksTest g_ranks;

// A set that pairs its knobs with its stops by name, and draws them again on
// another page.
class EditorPairedTest final : public mp::test::Test {
public:
  EditorPairedTest() : Test("functional.editor.paired-knobs", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-paired");
    ConsoleOrgan set;
    set.pairedByName = true;
    const auto odf = writeConsoleOrgan(folder.dir, set);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    const auto draw = [&p](bool on) {
      p.setSwitchEngaged(1104, on);
      play(p, 8);
      return p.stopEngaged(904);
    };
    MP_CHECK(draw(true) && !draw(false), "the knob draws the stop of its name");
    Session s(p);
    MP_CHECK(s->stopOf(34) == 904 && s->stopOf(40) == 904 && s->knobsOf(904).size() == 2, "the editor knows it, and its copy on page 2");
    MP_CHECK(s->stopOf(33) == 903 && s->knobsOf(903).size() == 1, "and the knobs with wires");
    MP_CHECK(s->renameStop(904, "Gedackt 8"), "the stop gets another name");
    mp::editor::christen(*s.s, "Paired");
    const auto file = mp::editor::freeFileFor(folder.dir.getChildFile("Organs"), "Paired");
    MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk() && p.loadOrgan(file, 0, false).ok, "saved and opened");
    MP_CHECK(p.organModel().stops.at(904).name == "Gedackt 8" && draw(true) && !draw(false), "its knob draws it under the new name too");
    Session again(p);
    MP_CHECK(again->stopOf(34) == 904 && again->stopOf(40) == 904, "and the editor knows them still");
    again->remove({knob(34)});
    MP_CHECK(again->look()->stops.count(904) == 1 && again->stopOf(40) == 904, "one knob deleted, the stop stays with the other");
    again->remove({knob(40)});
    MP_CHECK(again->look()->stops.count(904) == 0, "and goes with the last");
  }
};
static EditorPairedTest g_paired;

// Ranks without recordings, which the program sounds by itself, among the
// recorded ones.
class EditorRecipesTest final : public mp::test::Test {
public:
  EditorRecipesTest() : Test("functional.editor.recipes", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-recipes");
    const auto odf = writeConsoleOrgan(folder.dir);
    const auto organs = folder.dir.getChildFile("Organs");
    mp::MasterpieceProcessor p;
    if (p.extension() == nullptr || p.extension()->fields().empty()) return;  // a build without them
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    constexpr double c = 261.6256;
    const Heard principal = hear(p, 902, 702, 60), subbass = hear(p, 901, 701, 60);
    const auto near = [](double a, double b, double part) { return std::abs(a - b) <= part * std::abs(b); };
    const auto text = [](double a, double b) { return std::to_string(a) + " and " + std::to_string(b); };

    // A stop of its own, and a second rank for a recorded one.
    Session s(p);
    const auto [on, off] = s->framesOf(32);
    NewStop::Part flute, quint;
    flute.made.recipe = {{"StopType", "Gedackt"}, {"Footage", "4"}};
    quint.made.recipe = {{"StopType", "Principal"}, {"Footage", "2-2/3"}};
    const Id made = s->addStop({"Gedackt 4", 802, {flute}}, 1, mp::refOf(EditKind::Image, s.picture(32).imageSetId), 300, 300, on, off, 32);
    MP_CHECK(s->parts(made).size() == 1 && s->parts(made)[0].name == "Gedackt 4'" && s->parts(made)[0].keys == 61, "a stop the program sounds by itself");
    MP_CHECK(s->addPart(902, quint) && s->parts(902).size() == 2 && s->parts(902)[0].made.recipe.empty() && s->parts(902)[1].name == "Principal 2-2/3'" && s->soundsOther(),
             "and a rank of that kind beside a recorded one");
    mp::editor::christen(*s.s, "Both kinds");
    const auto file = mp::editor::freeFileFor(organs, "Both kinds");
    MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk() && p.loadOrgan(file, 0, false).ok && p.stopList().size() == 5, "saved and opened");
    const Heard four = hear(p, made, 702, 60);
    MP_CHECK(four.at(2.0 * c) > 0.0003 && four.at(2.0 * c) > 20.0 * four.at(c), "it sounds, at its footage: " + text(four.at(2.0 * c), four.at(c)));
    const Heard both = hear(p, 902, 702, 60);
    MP_CHECK(near(both.at(c), principal.at(c), 0.02) && both.at(3.0 * c) > 0.0003 && both.at(3.0 * c) > 20.0 * principal.at(3.0 * c),
             "one stop sounds a recorded rank and one without: " + text(both.at(c), both.at(3.0 * c)));
    MP_CHECK(hear(p, 901, 701, 60).left == subbass.left, "the other stops as they did, to the bit");

    // Heard while it is changed, with nothing loaded again.
    Session again(p);
    again->sound(made, 0, "Level", [](OrganEdits::Rank& r) { r.gain = -12.0412; });
    p.hearEdits(again->edits(), made);
    const Heard soft = hear(p, made, 702, 60);
    MP_CHECK(near(soft.at(2.0 * c), 0.25 * four.at(2.0 * c), 0.03) && !again->soundsOther(), "12 dB less is heard at once: " + text(soft.at(2.0 * c), four.at(2.0 * c)));
    again->sound(made, 0, "Footage", [](OrganEdits::Rank& r) { r.recipe["Footage"] = "2"; });
    p.hearEdits(again->edits(), made);
    const Heard two = hear(p, made, 702, 60);
    MP_CHECK(two.at(4.0 * c) > 20.0 * two.at(2.0 * c) && !again->soundsOther(), "so is another footage: " + text(two.at(4.0 * c), two.at(2.0 * c)));
    again->sound(901, 0, "Level", [](OrganEdits::Rank& r) { r.gain = -6.0206; });
    again->sound(901, 0, "Tuning", [](OrganEdits::Rank& r) { r.tuning = 100.0; });
    p.hearEdits(again->edits(), 901);
    const Heard sharp = hear(p, 901, 701, 60);
    MP_CHECK(near(sharp.at(c / 2.0 * std::exp2(1.0 / 12.0)), 0.5 * subbass.at(c / 2.0), 0.03), "and the level and the tuning of a recorded rank, on its own pipes until the organ is saved");
    while (again->undo()) {}
    p.hearEdits(again->edits());
    MP_CHECK(hear(p, 901, 701, 60).left == subbass.left && near(hear(p, made, 702, 60).at(2.0 * c), four.at(2.0 * c), 0.03), "all of it undone sounds as before");

    // Saved, it is heard as it was in hand.
    again->sound(made, 0, "Level", [](OrganEdits::Rank& r) { r.gain = -12.0412; });
    p.hearEdits(again->edits(), made);
    MP_CHECK(mp::editor::writeOrgan(*again.s, file).wasOk(), "saved again");
    p.takeLook(*again->look(), again->edits());
    MP_CHECK(near(hear(p, made, 702, 60).at(2.0 * c), 0.25 * four.at(2.0 * c), 0.03), "the level stays");
    MP_CHECK(p.loadOrgan(file, 0, false).ok && near(hear(p, made, 702, 60).at(2.0 * c), 0.25 * four.at(2.0 * c), 0.03), "and is there when the organ opens");

    // An organ with no recording at all, in GrandOrgue's own words.
    const auto own = folder.dir.getChildFile("All synthetic.organ");
    own.replaceWithText("[Organ]\nChurchName=All synthetic\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\nNumberOfWindchestGroups=1\nSynthStyle=dutch\n"
                        "[WindchestGroup001]\nName=Main\n"
                        "[Rank001]\nName=Prestant 8\nStopType=Principal\nFootage=8\nGain=-10\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=61\nWindchestGroup=1\n"
                        "[Manual001]\nName=Great\nNumberOfLogicalKeys=61\nFirstAccessibleKeyLogicalKeyNumber=1\nFirstAccessibleKeyMIDINoteNumber=36\n"
                        "NumberOfAccessibleKeys=61\nNumberOfStops=1\nStop001=1\n"
                        "[Stop001]\nName=Prestant 8\nNumberOfRanks=1\nRank001=1\nFirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=61\n",
                        false, false, "\n");
    const auto loaded = p.loadOrgan(own, 0, false);
    MP_CHECK(loaded.ok, "an organ without one recording opens: " + loaded.error);
    const Heard eight = hear(p, 2001, 2, 60);
    MP_CHECK(eight.at(c) > 0.0003, "and plays: " + std::to_string(eight.at(c)));
    Session synth(p);
    MP_CHECK(synth->parts(2001).size() == 1 && synth->parts(2001)[0].made.recipe.at("StopType") == "Principal" && synth->parts(2001)[0].made.recipe.at("Style") == "dutch",
             "the editor sees what its ranks are made from");
    synth->sound(2001, 0, "Footage", [](OrganEdits::Rank& r) { r.recipe["Footage"] = "4"; });
    p.hearEdits(synth->edits(), 2001);
    const Heard up = hear(p, 2001, 2, 60);
    MP_CHECK(up.at(2.0 * c) > 20.0 * up.at(c), "and changes it, heard at once: " + text(up.at(2.0 * c), up.at(c)));
    mp::editor::christen(*synth.s, "Mine");
    const auto mine = mp::editor::freeFileFor(organs, "Mine");
    MP_CHECK(mp::editor::writeOrgan(*synth.s, mine).wasOk() && p.loadOrgan(mine, 0, false).ok, "it is saved and opens");
    const Heard after = hear(p, 2001, 2, 60);
    // Within a decibel or so: each pipe wavers in a way of its own.
    MP_CHECK(after.at(2.0 * c) > 20.0 * after.at(c) && near(after.at(2.0 * c), up.at(2.0 * c), 0.15), "and sounds as it did in hand: " + text(after.at(2.0 * c), up.at(2.0 * c)));
  }
};
static EditorRecipesTest g_recipes;

class EditorSoundTest final : public mp::test::Test {
public:
  EditorSoundTest() : Test("functional.editor.saved-and-played", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-sound");
    const auto odf = writeConsoleOrgan(folder.dir);
    const std::string before = odf.loadFileAsString().toStdString();
    const auto organs = folder.dir.getChildFile("Organs");
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    const std::string key = p.organKey();
    const Heard principal = hear(p, 902, 702, 60), flute = hear(p, 904, 703, 60), octave = hear(p, 903, 702, 60);
    MP_CHECK(principal.peak > 0.01f && principal.at(261.6256) > 0.01 && octave.at(2.0 * 261.6256) > 0.01, "it plays");
    MP_CHECK(hear(p, 902, 702, 60).left == principal.left, "the same each time");

    Session s(p);
    s->move({{knob(32), 100, 200}}, 0);
    s->renameStop(902, "Prestant 8");
    const Id copy = s->stopOf(s->clone({knob(32)}, 0, 80)[0].id);
    s->renameStop(copy, "Second 8");
    s->stop(copy, "Ranks", [](OrganEdits::Stop& stop) { stop.ranks[0].shift = 12; });
    const Id swell = s->stopOf(s->clone({knob(32)}, 0, 160)[0].id);
    s->toDivision(swell, 803);
    MP_CHECK(mp::editor::fileOf(p) == juce::File(), "a set as it was installed is not written to");
    const auto file = mp::editor::freeFileFor(organs, "Mine: one/two");
    MP_CHECK(file.getFileName() == "Mine onetwo.organ" && file.getParentDirectory().getFileName() == "Mine onetwo" &&
                 file.getParentDirectory().getParentDirectory() == organs.getChildFile("GrandOrgue"),
             "the new organ has a folder beside the installed ones: " + pathOf(file));
    mp::editor::christen(*s.s, "Mine: one/two");
    MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk() && !s->changed(), "it is saved");
    const std::string text = file.loadFileAsString().toStdString();
    MP_CHECK(text.find('\r') == std::string::npos && text.find("[MasterpieceStop") != std::string::npos && text.find("Sample") == std::string::npos,
             "in a text of its changes alone:\n" + text);

    // The organ file, played.
    MP_CHECK(p.loadOrgan(file, 0, false).ok, "the organ file opens");
    MP_CHECK(p.organModel().organName == "Mine: one/two" && p.organKey() != key && p.stopList().size() == 6, "under its own name, with two stops more");
    MP_CHECK(hear(p, 902, 702, 60).left == principal.left && hear(p, 904, 703, 60).left == flute.left && hear(p, 903, 702, 60).left == octave.left,
             "the organ's own stops sound to the bit as they did");
    const Heard up = hear(p, copy, 702, 60);
    MP_CHECK(up.peak > 0.01f && up.at(2.0 * 261.6256) > 20.0 * up.at(261.6256), "the copy an octave up");
    MP_CHECK(hear(p, swell, 703, 60).left == principal.left && hear(p, swell, 702, 60).peak < 1e-5f, "and the other one in the Swell alone");
    MP_CHECK(p.organModel().displayPages.at(1).instances.size() == 12, "their knobs are on the console");

    // On from there, in the same file.
    MP_CHECK(mp::editor::fileOf(p) == file, "the organ file is the one to save in");
    Session again(p);
    MP_CHECK(!again->changed() && again->stopOf(32) == 902 && again.text(52).text == "Prestant 8" && again->base().stops.at(902).name == "Principal 8",
             "a session on it has its changes, and the organ under them");
    again->remove({knob(again->knobsOf(copy)[0])});
    again->move({{knob(32), -100, -200}}, 0);
    MP_CHECK(mp::editor::writeOrgan(*again.s, file).wasOk() && p.loadOrgan(file, 0, false).ok && p.stopList().size() == 5 && p.organModel().displayPages.at(1).instances.size() == 11,
             "changed again, it opens again");
    MP_CHECK(hear(p, swell, 703, 60).left == principal.left, "and plays");
    MP_CHECK(odf.loadFileAsString().toStdString() == before, "the organ under it is as it was");
    MP_CHECK(p.loadOrgan(odf, 0, false).ok && p.stopList().size() == 4 && p.organKey() == key && hear(p, 902, 702, 60).left == principal.left, "and opens as before");
  }
};
static EditorSoundTest g_sound;

// A changed organ plays the samples of the organ it is made from. With the
// same memory settings it reads that organ's cache; with others it has a cache
// of its own, and the other organ's stays as it was.
class EditorCacheTest final : public mp::test::Test {
public:
  EditorCacheTest() : Test("functional.editor.cache", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-cache");
    const auto odf = writeConsoleOrgan(folder.dir);
    const auto file = mp::editor::freeFileFor(folder.dir.getChildFile("Organs"), "Mine");
    Heard first;
    std::string key;
    {
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      open(p, odf);
      MP_CHECK(p.cacheBytesRead() == 0 && p.organCacheFile().existsAsFile(), "the first load writes the organ's cache");
      first = hear(p, 902, 702, 60);
      key = p.organKey();
      Session s(p);
      s->renameStop(902, "Prestant 8");
      mp::editor::christen(*s.s, "Mine");
      MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk(), "a changed organ is saved");
    }
    juce::File base, own;
    {
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      open(p, odf);
      MP_CHECK(p.cacheBytesRead() > 0, "the organ reads its cache");
      base = p.organCacheFile();
      juce::MemoryBlock before, after;
      MP_CHECK(base.loadFileAsData(before), "which is there");
      open(p, file);
      own = p.organCacheFile();
      MP_CHECK(p.organKey() != key && own != base, "the changed organ is another organ");
      MP_CHECK(p.cacheBytesRead() > 0 && !own.existsAsFile(), "and reads the same cache");
      MP_CHECK(hear(p, 902, 702, 60).left == first.left, "with the same sound");

      // Its own memory settings.
      p.settingsFileFor(file).getParentDirectory().createDirectory();
      MP_CHECK(p.settingsFileFor(file).replaceWithText("# Masterpiece per-organ settings\nstorage 16\ncompress 0\nmono 1\n"), "its settings");
      open(p, file);
      MP_CHECK(p.cacheBytesRead() == 0 && own.existsAsFile(), "with other settings it writes a cache of its own");
      MP_CHECK(base.loadFileAsData(after) && before == after, "and the organ's stays as it was, to the byte");
      open(p, file);
      MP_CHECK(p.cacheBytesRead() > 0, "which it reads the next time");
      open(p, odf);
      MP_CHECK(p.cacheBytesRead() > 0 && hear(p, 902, 702, 60).left == first.left, "and the organ still reads its own, with the same sound");
    }
  }

private:
  static void open(mp::MasterpieceProcessor& p, const juce::File& organ) {
    MP_CHECK(p.loadOrgan(organ, 0, false).ok, "the organ opens: " + pathOf(organ));
    p.finishLoadingSamples();
    for (int i = 0; i < 2000 && p.cacheWriting(); ++i) {
      play(p, 1);
      juce::Thread::sleep(5);
    }
    MP_CHECK(!p.cacheWriting(), "its cache is written");
  }
};
static EditorCacheTest g_cache;

// Recorded stops, a copy, a stop of another organ and stops without recordings
// in one organ, under everything that renders them in another way: plain and
// compressed samples, each step of Sound realism, the mixer shown and not.
class EditorTogetherTest final : public mp::test::Test {
public:
  EditorTogetherTest() : Test("functional.editor.together", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-together");
    ConsoleOrgan one, two;
    one.church = two.church = 1.5;
    two.name = "Other set", two.id = 9202, two.package = 921, two.harmonics = 3;
    const auto odf = writeConsoleOrgan(folder.dir.getChildFile("One"), one);
    const auto other = writeConsoleOrgan(folder.dir.getChildFile("Two"), two);
    const auto file = mp::editor::freeFileFor(folder.dir.getChildFile("Organs"), "Together");
    mp::MasterpieceProcessor p;
    if (p.extension() == nullptr || p.extension()->fields().empty()) return;  // a build without them
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    Session s(p);
    const auto [on, off] = s->framesOf(32);
    const Id copy = s->stopOf(s->clone({knob(32)}, 0, 80)[0].id);
    const auto shelf = mp::editor::Catalogue::read(other, {}, false);
    const auto theirs = std::find_if(shelf.stops.begin(), shelf.stops.end(), [](const auto& x) { return x.name == "Principal 8"; });
    MP_CHECK(theirs != shelf.stops.end(), "the other organ's stop is listed");
    const Id borrowed = s->addStop({"Borrowed 8", 802, theirs->ranks}, 1, EditRef::of(11), 500, 100, 2, 1, 31);
    NewStop::Part made;
    made.made.recipe = {{"StopType", "Gedackt"}, {"Footage", "4"}};
    const Id great = s->addStop({"Gedackt 4", 802, {made}}, 1, EditRef::of(11), 500, 200, on, off, 32);
    const Id swell = s->addStop({"Gedackt 4 S", 803, {made}}, 1, EditRef::of(11), 500, 300, on, off, 32);
    mp::editor::christen(*s.s, "Together");
    MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk(), "it is saved");

    const std::vector<std::pair<Id, Id>> stops = {{902, 702}, {904, 703}, {copy, 702}, {borrowed, 702}, {great, 702}, {swell, 703}};
    std::map<Id, Heard> first;
    for (const bool packed : {false, true}) {
      p.settingsFileFor(file).getParentDirectory().createDirectory();
      MP_CHECK(p.settingsFileFor(file).replaceWithText(juce::String("# Masterpiece per-organ settings\ncompress ") + (packed ? "8" : "0") + "\n"), "its settings");
      MP_CHECK(p.loadOrgan(file, 0, false).ok && p.stopList().size() == 8, "the organ opens with eight stops");
      p.finishLoadingSamples();
      for (const int realism : {1, 2, 3})
        for (const bool mixer : {false, true}) {
          p.setWindRealism(realism);
          p.setStripMeters(mixer);
          const std::string how = std::string(packed ? "compressed" : "plain") + ", realism " + std::to_string(realism) + (mixer ? ", the mixer shown" : "");
          for (const auto& [stop, board] : stops) {
            const Heard h = whole(p, stop, board);
            const std::string what = how + ", stop " + std::to_string(stop);
            MP_CHECK(h.peak > 0.001f, what + " sounds");
            if (first.count(stop) == 0) {
              first[stop] = h;
              continue;
            }
            const Heard& was = first[stop];
            if (stop == great || stop == swell) {
              // Each pipe wavers in a way of its own: its tone within a decibel or so.
              const double now = h.at(523.2512), before = was.at(523.2512);
              MP_CHECK(std::abs(now - before) < 0.15 * before, what + ": as loud: " + std::to_string(now) + " and " + std::to_string(before));
              continue;
            }
            double apart = 0.0;
            for (size_t i = 0; i < h.left.size(); ++i) apart = std::max(apart, static_cast<double>(std::fabs(h.left[i] - was.left[i])));
            MP_CHECK(apart < 2.0e-6, what + ": the same sound, apart " + std::to_string(apart * 1.0e6) + " millionths");
          }
          together(p, stops, how);
        }
    }
    MP_CHECK(first.at(copy).left == first.at(902).left, "the copy sounds as the stop it is of");
  }

private:
  // A key held and let go, with its release and the church.
  static Heard whole(mp::MasterpieceProcessor& p, Id stop, Id keyboard) {
    play(p, 500);
    p.setStopEngaged(stop, true);
    play(p, 8);
    p.pressKeyDirect(keyboard, 60, true);
    Heard h = play(p, 60);
    p.pressKeyDirect(keyboard, 60, false);
    const Heard tail = play(p, 120);
    h.left.insert(h.left.end(), tail.left.begin(), tail.left.end());
    p.setStopEngaged(stop, false);
    return h;
  }

  // All of them in chords with the tremulant, until only releases are left.
  static void together(mp::MasterpieceProcessor& p, const std::vector<std::pair<Id, Id>>& stops, const std::string& how) {
    for (const auto& [stop, board] : stops) p.setStopEngaged(stop, true);
    p.setSwitchEngaged(1301, true);
    play(p, 8);
    Heard all;
    int most = 0;
    for (int chord = 0; chord < 6; ++chord) {
      for (const Id board : {702, 703})
        for (const int note : {48, 52, 55, 60}) p.pressKeyDirect(board, note + chord, true);
      const Heard held = play(p, 20);
      most = std::max(most, p.soundingVoices());
      for (const Id board : {702, 703})
        for (const int note : {48, 52, 55, 60}) p.pressKeyDirect(board, note + chord, false);
      const Heard gone = play(p, 10);
      all.left.insert(all.left.end(), held.left.begin(), held.left.end());
      all.left.insert(all.left.end(), gone.left.begin(), gone.left.end());
    }
    float peak = 0.0f;
    for (const float x : all.left) {
      MP_CHECK(std::isfinite(x), how + ": every sample is a number");
      peak = std::max(peak, std::fabs(x));
    }
    MP_CHECK(peak > 0.05f && peak < 8.0f && most >= 24, how + ": chords of all the stops: peak " + std::to_string(peak) + ", voices " + std::to_string(most));
    for (const auto& [stop, board] : stops) p.setStopEngaged(stop, false);
    p.setSwitchEngaged(1301, false);
    play(p, 1200);
    const Heard after = play(p, 100);
    MP_CHECK(p.soundingVoices() == 0 && after.peak < 1.0e-5f, how + ": and silence after them: " + std::to_string(p.soundingVoices()) + " voices, " + std::to_string(after.peak));
  }
};
static EditorTogetherTest g_together;

class EditorOtherOrgansTest final : public mp::test::Test {
public:
  EditorOtherOrgansTest() : Test("functional.editor.stops-of-other-organs", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-others");
    const auto odf = writeConsoleOrgan(folder.dir.getChildFile("One"));
    ConsoleOrgan two;
    two.name = "Other set";
    two.id = 9202;
    two.package = 921;
    two.harmonics = 3;
    const auto other = writeConsoleOrgan(folder.dir.getChildFile("Two"), two);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(other, 0, false).ok, "the other organ opens");
    const Heard there = hear(p, 902, 702, 60);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    const Heard principal = hear(p, 902, 702, 60), flute = hear(p, 904, 703, 60);
    MP_CHECK(there.left != principal.left && there.at(3.0 * 261.6256) > 0.01, "the two sound unlike");

    Session s(p);
    NewStop stop;
    stop.name = "From there 8";
    stop.division = 802;
    // Its samples, one of this organ and one the program makes: one stop.
    for (const bool boxed : {false, true}) {
      stop.ranks.clear();
      stop.ranks.push_back({});
      stop.division = boxed ? 803 : 802;
      s->change("Stop", [&](OrganEdits& e) { stop.ranks[0].made.source = EditSession::source(e, "Other set", 9202, pathOf(other)); });
      stop.ranks[0].made.rank = 202;
      stop.ranks[0].made.rankName = "Principal 8";
      s->addStop(stop, 1, EditRef::of(11), 500, boxed ? 220 : 100, 2, 1, 31);
    }
    MP_CHECK(s->edits().sources.size() == 1 && s->edits().stops.size() == 2, "two stops of one other organ");
    const Id great = mp::editId(EditKind::Stop, s->edits().stops.begin()->first), swell = mp::editId(EditKind::Stop, s->edits().stops.rbegin()->first);
    const auto file = mp::editor::freeFileFor(folder.dir.getChildFile("Organs"), "Both");
    mp::editor::christen(*s.s, "Both");
    MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk() && p.loadOrgan(file, 0, false).ok && p.stopList().size() == 6, "the organ opens with them");
    MP_CHECK(hear(p, 902, 702, 60).left == principal.left && hear(p, 904, 703, 60).left == flute.left, "its own stops sound as they did");
    MP_CHECK(hear(p, great, 702, 60).left == there.left, "the other organ's as it does at home");
    p.setControlValue(5, 0);
    const Heard shut = hear(p, swell, 703, 60);
    p.setControlValue(5, 127);
    const Heard open = hear(p, swell, 703, 60);
    MP_CHECK(open.peak > 5.0f * shut.peak && shut.peak > 0.0f, "in the Swell it stands in the box: " + std::to_string(open.peak) + " and " + std::to_string(shut.peak));

    // Its sound came and nothing else.
    const auto& m = p.organModel();
    for (const auto& [id, set] : m.imageSets) MP_CHECK(set.packageId == 920 || set.packageId == mp::kOwnFolderPackage, "no picture is the other organ's");
    for (const auto& [id, page] : m.displayPages)
      for (const auto& in : page.instances) MP_CHECK(m.imageSets.at(in.imageSetId).packageId == 920, "and every knob is this organ's");

    // The other organ gone: the stop stays, silent, and says so.
    MP_CHECK(folder.dir.getChildFile("Two").moveFileTo(folder.dir.getChildFile("Away")), "the other organ goes");
    const auto less = p.loadOrgan(file, 0, false);
    MP_CHECK(less.ok && p.stopList().size() == 6 && p.organModel().silentStops.size() == 2 && p.organModel().silentStops.at(great) == "Other set", "the stops are still there");
    bool said = false;
    for (const auto& w : less.diagnostics.warnings) said = said || (w.find("Other set") != std::string::npos && w.find("organ file: ") == 0);
    MP_CHECK(said, "and the log says which organ is missing");
    MP_CHECK(hear(p, great, 702, 60).peak < 1e-5f && hear(p, 902, 702, 60).left == principal.left, "silent, and the others play");
  }
};
static EditorOtherOrgansTest g_others;

// The list of what there is to take from the organs installed here, and a stop
// of one on a longer keyboard than its own.
class EditorInstalledOrgansTest final : public mp::test::Test {
public:
  EditorInstalledOrgansTest() : Test("functional.editor.installed-organs", Category::Functional) {}
  void run() override {
    using mp::editor::Catalogue;
    EditorFolder folder("mp-editor-installed");
    ConsoleOrgan one;
    one.tellsPitches = true;
    const auto odf = writeConsoleOrgan(folder.dir.getChildFile("One"), one);
    const auto other = writeConsoleOrgan(folder.dir.getChildFile("Two"), {"Other set", 9202, 921, 3});
    const auto bare = writeConsoleOrgan(folder.dir.getChildFile("Three"), {"Without samples", 9203, 922, 2});
    MP_CHECK(folder.dir.getChildFile("Three").getChildFile("OrganInstallationPackages").deleteRecursively(), "one has lost its samples");
    const auto broken = folder.dir.getChildFile("Four").getChildFile("OrganDefinitions").getChildFile("Broken.Organ_Hauptwerk_xml");
    MP_CHECK(broken.create().wasOk() && broken.replaceWithText("<Hauptwerk"), "and one is damaged");

    const auto shelf = Catalogue::read(other, {}, false);
    MP_CHECK(shelf.why.empty() && shelf.name == "Other set" && shelf.organId == 9202 && shelf.stops.size() == 4, "the list of an organ's stops: " + shelf.why);
    MP_CHECK(shelf.stops[0].name == "Subbass 16" && shelf.stops[0].division == "Pedal" && shelf.stops[0].footage == "16" && shelf.stops[0].ranks.size() == 1 &&
                 shelf.stops[0].ranks[0].made.rank == 201 && !shelf.stops[0].ranks[0].firstKey && !shelf.stops[0].ranks[0].keys,
             "each with its division, its footage and its rank over the whole keyboard");
    MP_CHECK(Catalogue::read(bare, {}, false).why == "missing" && Catalogue::read(bare, {}, false).stops.empty(), "nothing to take from the one without samples");
    MP_CHECK(!Catalogue::read(broken, {}, false).why.empty(), "nor from the damaged one");

    // All of them, read in the background, and kept.
    const auto lists = folder.dir.getChildFile("lists");
    {
      int came = 0;
      Catalogue all(lists, [&came] { ++came; });
      all.look({other, bare, broken}, {}, false);
      MP_CHECK(all.shelves().size() == 3 && all.shelves()[0].reading && all.shelves()[2].reading, "each has its place at once");
      MP_CHECK(all.waitForTest(60000) && came > 0 && std::none_of(all.shelves().begin(), all.shelves().end(), [](const auto& s) { return s.reading; }), "and its stops when they are read");
      const auto it = std::find_if(all.shelves().begin(), all.shelves().end(), [](const auto& s) { return s.name == "Other set"; });
      MP_CHECK(it != all.shelves().end() && it->stops.size() == 4 && it->stops[1].ranks[0].source.organId == 9202 && it->stops[1].ranks[0].source.name == "Other set", "a stop says which organ it is of");
    }
    Catalogue kept(lists, [] {});
    kept.look({other, bare}, {}, false);
    MP_CHECK(!kept.shelves()[0].reading && !kept.shelves()[1].reading && kept.shelves()[0].stops.size() == 4 && kept.shelves()[1].why == "missing" &&
                 kept.shelves()[0].stops[0].ranks[0].made.rankName == "Subbass 16",
             "the next time they are there without reading");
    mp::editor::Wanted wanted;
    wanted.words = "OTHER subb";
    MP_CHECK(mp::editor::matching(kept.shelves(), wanted) == std::vector<mp::editor::Pick>({{0, 0}}), "found by words of the organ and the stop");
    wanted = {};
    wanted.footage = "4";
    MP_CHECK(mp::editor::matching(kept.shelves(), wanted).size() == 1 && mp::editor::footagesIn(kept.shelves()) == std::vector<std::string>({"16", "8", "4"}), "or by the footage");

    // Its pedal stop on the Great: 32 pipes for 61 keys.
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(other, 0, false).ok, "the other organ opens");
    const Heard high = hear(p, 901, 701, 67);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    Session s(p);
    NewStop stop{"Subbass 16", 802, kept.shelves()[0].stops[0].ranks};
    const Id made = s->addStop(stop, 1, EditRef::of(11), 500, 100, 2, 1, 31);
    MP_CHECK(s->edits().sources.size() == 1 && s->edits().sources.begin()->second.name == "Other set" && s->parts(made)[0].source.organId == 9202, "the file names the organ");
    mp::editor::christen(*s.s, "Longer");
    const auto file = mp::editor::freeFileFor(folder.dir.getChildFile("Organs"), "Longer");
    MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk() && p.loadOrgan(file, 0, false).ok, "saved and opened");
    MP_CHECK(hear(p, made, 702, 67).left == high.left, "its last pipe as at home");
    const double last = 0.5 * 261.6256 * std::exp2(7.0 / 12.0), fifth = 0.5 * 261.6256 * std::exp2(14.0 / 12.0);
    const Heard above = hear(p, made, 702, 74);
    MP_CHECK(above.at(fifth) > 0.5 * high.at(last) && above.at(fifth) > 10.0 * above.at(last), "seven keys further it plays that pipe, seven semitones higher");
    MP_CHECK(hear(p, made, 702, 90).peak < 1e-5f, "more than an octave further nothing");
    auto engine = p.engineSwitch();
    engine.playAtOriginalOrganPitch = true;
    p.setEngineSwitch(engine);
    const Heard asItWas = hear(p, made, 702, 74);
    MP_CHECK(asItWas.at(fifth) > 0.5 * high.at(last) && asItWas.at(fifth) > 10.0 * asItWas.at(last), "the same at the pitches the organ had");
  }
};
static EditorInstalledOrgansTest g_installed;

// Stops of one organ among those of another, each recorded at a pitch and in
// a temperament of its own.
class EditorTuningTest final : public mp::test::Test {
public:
  EditorTuningTest() : Test("functional.editor.tuning", Category::Functional) {}

  // How far a note is from `hz`, in cents, by how its phase runs on from one
  // stretch of it to another.
  static double centsFrom(double hz, const Heard& h) {
    constexpr double turn = 2.0 * 3.141592653589793;
    constexpr size_t length = 12288, step = 4096, first = 3000;
    const auto phase = [&](size_t from) {
      double re = 0.0, im = 0.0;
      for (size_t i = 0; i < length; ++i) {
        const double window = 0.5 - 0.5 * std::cos(turn * static_cast<double>(i) / static_cast<double>(length)), a = turn * hz * static_cast<double>(from + i) / 48000.0;
        re += h.left[from + i] * window * std::cos(a);
        im -= h.left[from + i] * window * std::sin(a);
      }
      return std::atan2(im, re);
    };
    const double off = std::remainder(phase(first + step) - phase(first), turn) / turn * 48000.0 / static_cast<double>(step);
    return 1200.0 * std::log2((hz + off) / hz);
  }

  void run() override {
    using mp::editor::Catalogue;
    EditorFolder folder("mp-editor-tuning");
    const auto even = writeConsoleOrgan(folder.dir.getChildFile("One"));
    const std::array<double, 12> meantone{10, -14, 3, 21, -7, 14, -10, 7, -17, 0, 17, -3};
    const auto old = mp::test::writeRecordedOrgan(folder.dir.getChildFile("Two"), 415.0, meantone);
    const auto hzOf = [](double a, int key) { return a * std::exp2((key - 69) / 12.0); };
    const int keys[] = {57, 60, 63, 64, 68};
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);

    // The old organ's stops in the other one.
    {
      const auto there = Catalogue::read(old, {}, false);
      MP_CHECK(there.why.empty() && there.stops.size() == 3, "the stops of the recorded organ: " + there.why);
      MP_CHECK(p.loadOrgan(even, 0, false).ok, "the organ opens");
      Session s(p);
      Id made[2] = {0, 0};
      for (int i = 0; i < 2; ++i) made[i] = s->addStop({there.stops[static_cast<size_t>(i)].name, 802, there.stops[static_cast<size_t>(i)].ranks}, 1, EditRef::of(11), 500, 100 + 100 * i, 2, 1, 31);
      mp::editor::christen(*s.s, "Even");
      const auto file = mp::editor::freeFileFor(folder.dir.getChildFile("Organs"), "Even");
      MP_CHECK(mp::editor::writeOrgan(*s.s, file).wasOk() && p.loadOrgan(file, 0, false).ok, "it opens with them");
      for (const int key : keys) {
        const Heard heard[2] = {hear(p, made[0], 702, key), hear(p, made[1], 702, key)};
        MP_CHECK(heard[0].peak > 0.01f && heard[1].peak > 0.01f, "they sound: " + std::to_string(heard[0].peak) + " and " + std::to_string(heard[1].peak));
        const double principal = centsFrom(hzOf(440.0, key), heard[0]), celeste = centsFrom(hzOf(440.0, key), heard[1]);
        MP_CHECK(std::abs(principal) < 0.5, "in tune with its own stops at key " + std::to_string(key) + ": " + std::to_string(principal) + " cents");
        MP_CHECK(std::abs(celeste - 20.0) < 0.5, "and the celeste beats with them: " + std::to_string(celeste) + " cents");
      }
    }

    // A stop of the other organ, and one the program makes, in the old one.
    const auto there = Catalogue::read(even, {}, false);
    MP_CHECK(there.stops.size() == 4, "the stops of the other organ");
    MP_CHECK(p.loadOrgan(old, 0, false).ok, "the recorded organ opens");
    Session s(p);
    const auto& m = p.organModel();
    Id principal = 0;
    for (const auto& [id, stop] : m.stops)
      if (stop.name == "Principal 8") principal = id;
    const Id great = m.stops.at(principal).divisionId, keyboard = m.keyboards.begin()->first;
    for (const int key : keys) {
      const double off = centsFrom(hzOf(415.0, key), hear(p, principal, keyboard, key));
      MP_CHECK(std::abs(off - meantone[static_cast<size_t>(key % 12)]) < 0.5, "it plays as recorded: " + std::to_string(off));
    }
    const Id page = s->addPage("More", 800, 600);
    std::vector<Id> made{s->addStop({"Flute 8", great, there.stops[3].ranks}, page, EditRef(), 0, 0, 0, 0)};
    if (p.extension() != nullptr) {
      NewStop own{"Bourdon 8", great, {}};
      own.ranks.push_back({});
      own.ranks[0].made.recipe = {{"StopType", "Bourdon"}, {"Footage", "8"}};
      made.push_back(s->addStop(own, page, EditRef(), 0, 0, 0, 0));
    }
    mp::editor::christen(*s.s, "Meantone");
    const auto file = mp::editor::freeFileFor(folder.dir.getChildFile("Organs"), "Meantone");
    const auto opened = mp::editor::writeOrgan(*s.s, file).wasOk() ? p.loadOrgan(file, 0, false) : mp::MasterpieceProcessor::LoadResult();
    MP_CHECK(opened.ok, "it opens with them: " + opened.error);
    for (size_t i = 0; i < made.size(); ++i)
      for (const int key : keys) {
        const double off = centsFrom(hzOf(415.0, key), hear(p, made[i], keyboard, key));
        MP_CHECK(std::abs(off - meantone[static_cast<size_t>(key % 12)]) < (i == 0 ? 0.6 : 4.0), "stop " + std::to_string(i) + " is in its temperament at key " + std::to_string(key) + ": " + std::to_string(off));
      }
  }
};
static EditorTuningTest g_tuning;

class EditorConsoleTest final : public mp::test::Test {
public:
  EditorConsoleTest() : Test("functional.editor.console", Category::Functional) {}
  void run() override {
    using Drawn = mp::ui::ConsoleView::Drawn;
    EditorFolder folder("mp-editor-console");
    const auto odf = writeConsoleOrgan(folder.dir);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, true).ok, "the organ opens");
    mp::ui::ConsoleView console(p);
    Session s(p);
    const auto find = [&](Drawn::Kind kind, Id id) -> std::optional<Drawn> {
      for (const auto& d : console.drawn())
        if (d.kind == kind && d.id == id) return d;
      return std::nullopt;
    };
    const auto pixels = [&] {
      const auto img = console.createComponentSnapshot(console.getLocalBounds(), false);
      std::vector<juce::uint32> all;
      for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x) all.push_back(img.getPixelAt(x, y).getARGB());
      return all;
    };
    const auto colourAt = [&](int x, int y) { return console.createComponentSnapshot(console.getLocalBounds(), false).getPixelAt(x, y); };
    const auto plain = pixels();
    MP_CHECK(console.pageCount() == 2 && console.artworkBounds() == juce::Rectangle<int>(0, 0, 800, 600) && console.drawn().size() == 14, "the console draws its page");
    MP_CHECK(find(Drawn::Kind::Picture, 21)->background && !find(Drawn::Kind::Picture, 32)->background && find(Drawn::Kind::Picture, 32)->switchId == 1102 &&
                 find(Drawn::Kind::Picture, 39)->controlId == 5 && find(Drawn::Kind::Text, 52)->bounds == juce::Rectangle<int>(145, 155, 90, 30),
             "and says what is on it");
    console.showLook(s->look());
    MP_CHECK(pixels() == plain, "the session's look without a change is the console to the pixel");

    // Moved, larger, copied: seen at once.
    s->move({{knob(32), 0, 100}}, 0);
    s->place(knob(33), {}, {}, 120, 100, 0);
    const Id copy = s->clone({knob(31)}, 0, 300)[0].id;
    console.showLook(s->look());
    const auto ivory = juce::Colours::ivory;
    MP_CHECK(find(Drawn::Kind::Picture, 32)->bounds == juce::Rectangle<int>(160, 200, 60, 50) && find(Drawn::Kind::Text, 52)->bounds.getY() == 255, "a knob stands elsewhere");
    MP_CHECK(find(Drawn::Kind::Picture, 33)->bounds == juce::Rectangle<int>(270, 100, 120, 100) && colourAt(385, 195) == ivory, "another is larger, drawn to its size");
    MP_CHECK(find(Drawn::Kind::Picture, copy).has_value() && colourAt(75, 410) == ivory && find(Drawn::Kind::Picture, copy)->switchId != 0, "and the copy is there before the organ has the stop");
    s->move({{knob(31), -80, -130}}, 0);
    console.showLook(s->look());
    MP_CHECK(find(Drawn::Kind::Picture, 31)->bounds == juce::Rectangle<int>(-30, -30, 60, 50) && colourAt(10, 10) == ivory, "one that reaches beyond the corner of the page is drawn whole");
    s->undo();
    // While it is dragged, only the things in hand move.
    const auto held = *find(Drawn::Kind::Picture, 34);
    console.shift({held}, {30, 0});
    console.shift({held}, {40, 10});
    MP_CHECK(find(Drawn::Kind::Picture, 34)->bounds == held.bounds.translated(40, 10), "in a drag it goes with the mouse");
    console.showLook(s->look());
    MP_CHECK(find(Drawn::Kind::Picture, 34)->bounds == held.bounds, "and is back in its place without it");
    // A second drawing of a stop shows its state.
    const Id twin = s->clone({knob(34)}, 0, 300, true)[0].id;
    console.showLook(s->look());
    p.setStopEngaged(904, true);
    play(p, 2);
    MP_CHECK(find(Drawn::Kind::Picture, twin)->switchId == 1104 && colourAt(400, 410) == juce::Colours::orange && colourAt(400, 120) == juce::Colours::orange, "two knobs of one stop come out together");
    p.setStopEngaged(904, false);
    play(p, 2);
    const Id echo = s->addPage("Echo", 0, 0);
    s->movePage(echo, -1);
    console.showLook(s->look());
    MP_CHECK(console.pageCount() == 3 && console.pageName(1) == "Echo" && console.pageName(2) == "Jamb", "a page stands where it was put");
    console.showLook(nullptr);
    MP_CHECK(console.pageCount() == 2 && pixels() == plain, "and the organ that plays has its own console");
  }
};
static EditorConsoleTest g_console;

// Where new knobs go.
class EditorPlacesTest final : public mp::test::Test {
public:
  EditorPlacesTest() : Test("functional.editor.places", Category::Functional) {}
  void run() override {
    using Rect = juce::Rectangle<int>;
    using mp::editor::freePlaces;
    mp::editor::Ground on;
    on.page = {0, 0, 1000, 600};
    on.pictures = {{50, 50, 400, 300}};
    // Two rows of three on a panel, 100 by 90 apart, one of them missing.
    std::vector<Rect> near;
    for (const int i : {0, 1, 2, 3, 5}) near.push_back({80 + 100 * (i % 3), 80 + 90 * (i / 3), 60, 60});
    on.taken = on.knobs = near;
    const auto all = freePlaces(6, {60, 60}, near, on);
    MP_CHECK(all.size() == 6 && all[0] == Rect(180, 170, 60, 60) && all[1] == Rect(380, 80, 60, 60) && all[2] == Rect(380, 170, 60, 60) && all[3] == Rect(80, 260, 60, 60),
             "the hole first, then the ends of the rows, then a new row: " + all[0].toString().toStdString() + "; " + all[1].toString().toStdString() + "; " + all[2].toString().toStdString() +
                 "; " + all[3].toString().toStdString());
    for (size_t i = 0; i < all.size(); ++i) {
      MP_CHECK(on.pictures[0].contains(all[i]), "all on the panel");
      for (size_t k = 0; k < i; ++k) MP_CHECK(!all[i].intersects(all[k]), "none over another");
    }
    // The panel is full after two more rows: the others stand beside it.
    const auto many = freePlaces(12, {60, 60}, near, on);
    int outside = 0;
    for (size_t i = 0; i < many.size(); ++i) {
      outside += on.pictures[0].contains(many[i]) ? 0 : 1;
      MP_CHECK(on.page.contains(many[i]), "still on the page");
      for (const auto& t : on.taken) MP_CHECK(!t.intersects(many[i]), "in free places");
      for (size_t k = 0; k < i; ++k) MP_CHECK(!many[i].intersects(many[k]), "of their own");
    }
    MP_CHECK(outside == 12 - 7, "and seven fit on the panel: " + std::to_string(12 - outside));

    // An empty panel: under its title, a row in the middle.
    on.taken = {{200, 55, 100, 24}};
    on.knobs.clear();
    const auto first = mp::editor::underTitle(on.taken[0], {60, 60}, on);
    MP_CHECK(first && first->getY() == 89 && first->getX() > 50 && !mp::editor::underTitle({700, 500, 100, 24}, {60, 60}, on), "the first place under a title");
    const auto row = freePlaces(6, {60, 60}, {*first}, on);
    MP_CHECK(row[0] == *first && row[4].getY() == row[0].getY() && row[5].getY() > row[0].getY() && row[5].getX() == row[0].getX(), "read as a page is");
    MP_CHECK(std::abs((row[0].getX() - 50) - (450 - row[4].getRight())) <= 60, "in its middle");

    // Nothing near, and no room at all.
    MP_CHECK(on.page.contains(freePlaces(1, {60, 60}, {}, on)[0]), "in the middle of the page");
    on.taken = {on.page};
    const auto over = freePlaces(3, {60, 60}, {{100, 100, 60, 60}}, on);
    MP_CHECK(over.size() == 3 && over[0] != over[1] && over[1] != over[2] && on.page.contains(over[2]), "over what is there, one beside the other");
  }
};
static EditorPlacesTest g_places;

}  // namespace

#endif  // MP_TEST_HAS_EDITOR && MP_TEST_HAS_AUDIO
