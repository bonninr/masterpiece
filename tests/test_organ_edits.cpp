// The program's own organ files: their text, their format, and the changes
// they make in an organ.
#include "MpTest.h"

#if defined(MP_TEST_HAS_AUDIO)

#include "EditorTestOrgan.h"

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/OrganEdits.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using mp::test::Category;
using mp::test::ConsoleOrgan;
using mp::test::EditorFolder;
using mp::test::writeConsoleOrgan;

namespace {

using mp::EditKind;
using mp::EditRef;
using mp::OrganEdits;
using mp::OrganModel;
using mp::OrganText;

std::string utf8(const juce::String& s) { return s.toStdString(); }
std::string pathOf(const juce::File& f) { return f.getFullPathName().toStdString(); }

struct Loaded {
  OrganModel model;
  mp::OdfDiagnostics diag;
  bool ok = false;
};
Loaded load(const juce::File& odf, const OrganEdits* edits = nullptr) {
  Loaded l;
  mp::OdfLoader::Options opts;
  opts.organRootDir = mp::deriveOrganRoot(pathOf(odf));
  opts.edits = edits;
  l.ok = mp::OdfLoader().load(pathOf(odf), opts, l.model, l.diag);
  return l;
}

// What an organ is, in lines: its pipes, its wiring and its console. Two
// organs with the same lines are the same organ to everything past the loader.
std::vector<std::string> linesOf(const OrganModel& m) {
  std::vector<std::string> out;
  const auto line = [&out](const auto&... parts) {
    std::ostringstream s;
    ((s << parts << ' '), ...);
    out.push_back(s.str());
  };
  line("organ", m.organName, m.uniqueOrganId, m.basePitchHz, m.consoleWidthPx[0], m.consoleHeightPx[0]);
  for (const auto& [id, r] : m.ranks) {
    line("rank", id, r.name, r.generated, r.pipes.size());
    for (const auto& p : r.pipes) {
      const auto box = m.pipeEnclosure.find(p.pipeId);
      const auto trem = m.tremulantPipes.find(p.pipeId);
      line("pipe", id, p.pipeId, p.midiNote, p.basePitch64ftHarmonicNum, p.baseTuningDeviationCents, p.originalOrganPitchHz, p.palletSwitchId,
           p.windSourceCompartmentId, p.windMassFlowKgPerSec, box != m.pipeEnclosure.end() ? box->second : 0,
           trem != m.tremulantPipes.end() ? trem->second.tremulantId : 0);
      for (const auto& l : p.layers) {
        line("layer", p.pipeId, l.layerId, l.gainDb, l.ampScalingControlId, l.generated);
        for (const auto& a : l.attacks) line("attack", l.layerId, a.sample.sampleId, a.sample.installationPackageId, a.sample.fileName, a.sample.pitchHz);
        for (const auto& e : l.releases) line("release", l.layerId, e.sample.sampleId, e.sample.fileName, e.holdTimeMsHigh);
      }
    }
  }
  for (const auto& [id, s] : m.stops) {
    line("stop", id, s.name, s.divisionId, s.controllingSwitchId);
    for (const auto& e : s.ranks) line("plays", id, e.rankId, e.firstMappedDivisionNote, e.numMappedNotes, e.midiIncrement, e.alternateRankId, e.actionType);
  }
  for (const auto& [id, s] : m.switches) {
    line("switch", id, s.name, s.latching, s.defaultEngaged, s.clickable, s.dispInstanceId, s.dispIndexEngaged, s.dispIndexDisengaged);
    for (const auto& d : s.otherDrawings) line("drawn", id, d.instanceId, d.indexEngaged, d.indexDisengaged);
  }
  for (const auto& l : m.switchLinkages) line("wire", l.sourceSwitchId, l.destSwitchId, l.conditionSwitchId);
  for (const auto& [id, c] : m.combinations)
    for (const auto& e : c.elements) line("piston", id, e.controlledSwitchId, e.storedEngaged);
  for (const auto& [id, p] : m.displayPages) {
    line("page", id, p.name, p.order, p.widthPx, p.heightPx);
    int at = 0;
    for (const auto& i : p.instances)
      line("picture", id, ++at, i.instanceId, i.imageSetId, i.layer, i.leftPx, i.topPx, i.tileRightPx, i.tileBottomPx, i.widthPx, i.heightPx);
    at = 0;
    for (const auto& t : p.texts) line("text", id, ++at, t.textInstanceId, t.text, t.styleId, t.xPx, t.yPx, t.boxWidthPx, t.boxHeightPx, t.attachedInstanceId);
  }
  for (const auto& [id, s] : m.imageSets)
    for (const auto& e : s.elements) line("image", id, s.packageId, e.index, e.bitmapFile);
  for (const auto& [id, c] : m.continuousControls) line("control", id, c.name, c.imageSetInstanceId, c.otherInstanceIds.size());
  for (const auto& [id, k] : m.keyboards) line("keyboard", id, k.name, k.displayPageId, k.dispLeftPx, k.dispTopPx, k.keyImageSetId);
  for (const auto& [id, d] : m.divisions) line("division", id, d.name);
  for (const auto& [id, s] : m.samples) line("sample", id, s.installationPackageId, s.fileName);
  std::sort(out.begin(), out.end());
  return out;
}

// The lines one has and the other has not, with a sign.
std::vector<std::string> between(const OrganModel& before, const OrganModel& after) {
  const auto a = linesOf(before), b = linesOf(after);
  std::vector<std::string> gone, come, out;
  std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(gone));
  std::set_difference(b.begin(), b.end(), a.begin(), a.end(), std::back_inserter(come));
  for (const auto& s : gone) out.push_back("- " + s);
  for (const auto& s : come) out.push_back("+ " + s);
  return out;
}
std::string joined(const std::vector<std::string>& lines, size_t most = 12) {
  std::string out = std::to_string(lines.size()) + " line(s)";
  for (size_t i = 0; i < std::min(most, lines.size()); ++i) out += "\n  " + lines[i];
  return out;
}

const mp::ImageSetInstance* pictureOf(const OrganModel& m, mp::Id instance, mp::Id* page = nullptr) {
  for (const auto& [id, p] : m.displayPages)
    for (const auto& i : p.instances)
      if (i.instanceId == instance) {
        if (page != nullptr) *page = id;
        return &i;
      }
  return nullptr;
}
const mp::TextInstance* textOf(const OrganModel& m, mp::Id text) {
  for (const auto& [id, p] : m.displayPages)
    for (const auto& t : p.texts)
      if (t.textInstanceId == text) return &t;
  return nullptr;
}

class OrganTextTest final : public mp::test::Test {
public:
  OrganTextTest() : Test("functional.editor.text", Category::Functional) {}
  void run() override {
    const std::string written =
        "; made by hand\n"
        "\n"
        "[Organ]\n"
        "ChurchName=St. \xc3\x89loi\n"
        "  hasPedals = Y \n"
        "# a remark\n"
        "\n"
        "[Manual001]\n"
        "Name=Great\n"
        "Somebody=else's = key\n"
        "nonsense\n"
        "\n"
        "[organ]\n"
        "ChurchName=The later line\n";
    OrganText t(written);
    MP_CHECK(t.text() == written, "an untouched file keeps every byte");
    MP_CHECK(t.sections() == std::vector<std::string>({"Organ", "Manual001"}), "its sections, each once");
    MP_CHECK(t.get("ORGAN", "churchname") == "The later line", "the later line of two counts, as in GrandOrgue");
    MP_CHECK(t.get("Organ", "HasPedals") == "Y" && t.get("Manual001", "Somebody") == "else's = key", "values as they are written");
    MP_CHECK(!t.get("Organ", "Nothing") && !t.get("Nowhere", "Name") && !t.has("Nowhere"), "and none that is not there");
    t.set("Manual001", "Name", "Hoofdwerk");
    t.set("Manual001", "NumberOfStops", "3");
    t.set("Organ", "HasPedals", "Y");
    t.set("MasterpieceStop001", "Name", "Flute");
    MP_CHECK(t.text() ==
                 "; made by hand\n"
                 "\n"
                 "[Organ]\n"
                 "ChurchName=St. \xc3\x89loi\n"
                 "  hasPedals = Y \n"
                 "# a remark\n"
                 "\n"
                 "[Manual001]\n"
                 "Name=Hoofdwerk\n"
                 "Somebody=else's = key\n"
                 "nonsense\n"
                 "NumberOfStops=3\n"
                 "\n"
                 "[organ]\n"
                 "ChurchName=The later line\n"
                 "\n"
                 "[MasterpieceStop001]\n"
                 "Name=Flute\n",
             "a change is one line, and a new section stands at the end:\n" + t.text());
    t.remove("manual001", "numberofstops");
    t.remove("Manual001", "No such key");
    t.removeSection("masterpiecestop001");
    t.set("Manual001", "Name", "Great");
    MP_CHECK(t.text() == written + "\n", "taken back, the file is what it was, but for one empty line");
    MP_CHECK(OrganText(written.substr(0, written.size() - 1)).text() == written, "a last line without an end gets one");
    MP_CHECK(OrganText("").text().empty() && OrganText("no section\n").sections().empty(), "and an empty file is one");
  }
};
static OrganTextTest g_text;

OrganEdits everything() {
  OrganEdits e;
  e.name = " Two; three \\ four\nlines ";
  e.organId = 1234567;
  e.baseFile = "../Organs/St. \xc3\x89loi.Organ_Hauptwerk_xml";
  e.baseName = "St. \xc3\x89loi";
  e.baseId = 77;
  e.reverbSeconds = 3.25;
  e.reverbWidth = 0.1;
  const OrganEdits::Spots at{{{10, -20, 30, 40, {}}, {std::nullopt, 5, std::nullopt, std::nullopt, {}}, {}, {1, 2, 3, 4, {}}}};
  e.pages[1] = {0, "Echo", 2, 1024, 768, false};
  e.pages[2] = {7, std::nullopt, std::nullopt, std::nullopt, std::nullopt, true};
  e.images[3] = {{"Pictures/a.png", "Pictures/b.png"}, "Pictures/m.png", {{"LibraryStyle", "round"}, {"LibraryText", "Fl\xc3\xb6te 8'"}}, {12, 9, 60, 62, {}}};
  e.elements[4] = {31, {}, EditRef::own(3), at, 5, true, false, {}, 0, 0, 4, 3};
  e.elements[5] = {0, EditRef::own(1), EditRef::of(11), at, 5, {}, {}, EditRef::own(9), 0, 0, {}, {}};
  e.elements[5].at[3].image = EditRef::own(3);
  e.elements[6] = {0, EditRef::of(1), EditRef::of(11), {}, {}, {}, {}, {}, 1201, 5, {}, {}};
  e.labels[7] = {0, EditRef::own(1), "Fl\xc3\xb6te\n8'", at, "Georgia", 15, true, false, 0x00ff7f, 1, 3, EditRef::own(5), false};
  e.labels[8] = {51, {}, "", {}, {}, {}, {}, {}, {}, {}, {}, {}, {}};
  e.keyboards[10] = {701, EditRef::own(1), at, true};
  e.switches[11] = {1201, "II/I"};
  e.controls[12] = {5, "Echo box"};
  e.divisions[13] = {801, "Pedaal", 1, 600};
  e.sources[14] = {"Another organ", "Another.organ", 555};
  e.ranks[15] = {"Mine", 14, 44, "Trumpet 8", -2.5, 12.75, 36.5, {2, 3}, {}};
  e.ranks[16] = {"", 0, 0, "", {}, {}, {}, {}, {{"StopType", "Gedackt"}, {"Footage", "2 2/3"}, {"Breaks", "48:4, 60:5 1/3"}, {"tiltDb", "-1.5"}}};
  e.stops[9] = {0, "", "Mixed", 802, {}, true, {{EditRef::of(201), 36, 61, -12}, {EditRef::own(15), {}, {}, {}}, {EditRef::own(16), 48, {}, 12}}};
  e.stops[17] = {902, "Octave 4", {}, 803, true, false, {}};
  e.next = 40;
  return e;
}

class OrganFormatTest final : public mp::test::Test {
public:
  OrganFormatTest() : Test("functional.editor.format", Category::Functional) {}
  void run() override {
    std::vector<std::string> notes;
    const OrganEdits all = everything();
    OrganText file;
    all.write(file);
    const std::string text = file.text();
    MP_CHECK(text.find(';') == std::string::npos, "no value has the sign that ends one in GrandOrgue");
    const OrganEdits back = OrganEdits::read(OrganText(text), notes);
    MP_CHECK(notes.empty(), "every key of it makes sense: " + joined(notes));
    MP_CHECK(back == all, "every field comes back as it was:\n" + text);
    OrganText again(text);
    back.write(again);
    MP_CHECK(again.text() == text, "and written over itself the file is the same");
    MP_CHECK(OrganEdits::inText(text) && OrganEdits::isOne(file) && !OrganEdits::isOne(OrganText("[Organ]\nChurchName=Masterpiece\n")),
             "and it is known for one of the program's own");

    // What another hand or a later version wrote stays.
    OrganText mixed("; mine\n[Organ]\nNumberOfManuals=2\nMasterpieceFormat=9\nMasterpieceLater=1\n\n[Manual001]\nName=I\n\n[MasterpieceStop009]\nName=Old\n"
                    "Later=yes\nRank001=5\nRank002=6\nNumberOfRanks=2\n\n[MasterpieceStop033]\nName=Gone\n\n[MasterpieceThing001]\nKey=1\n");
    const OrganEdits old = OrganEdits::read(mixed, notes);
    MP_CHECK(notes.size() == 1 && old.stops.size() == 2 && old.stops.at(9).ranks.size() == 2, "a later version's file is read: " + joined(notes));
    OrganEdits less = old;
    less.stops.erase(33);
    less.stops[9].ranks.resize(1);
    less.write(mixed);
    const std::string now = mixed.text();
    for (const char* kept : {"; mine\n", "NumberOfManuals=2\n", "MasterpieceLater=1\n", "[Manual001]\nName=I\n", "Later=yes\n", "[MasterpieceThing001]\nKey=1\n"})
      MP_CHECK(now.find(kept) != std::string::npos, std::string("kept: ") + kept + " in\n" + now);
    for (const char* gone : {"MasterpieceStop033", "Rank002"}) MP_CHECK(now.find(gone) == std::string::npos, std::string("taken out: ") + gone);
    MP_CHECK(OrganEdits::read(mixed, notes).next == 34, "the number of a stop that is gone is not given again");

    // Nonsense is said and passed over, and nothing goes past its limits.
    notes.clear();
    const OrganEdits bad = OrganEdits::read(
        OrganText("[Organ]\nMasterpieceOrganID=many\nMasterpieceReverb=1e9\n[MasterpieceElement001]\nPage=+\nPositionX=12px\nPositionY=1e99\nWidth=0\nHidden=perhaps\n"
                  "Stop=-4\n[MasterpieceLabel002]\nDispLabelColour=red\nDispLabelFontSize=nan\n[MasterpieceStop003]\nNumberOfRanks=999999999\nRank001=1\nRank001FirstKey=900\n"
                  "Rank002=x\n[MasterpieceLabel005]\nAcross=aslant\n[MasterpieceStop000]\nName=None\n[MasterpieceStop999999]\nName=Far\n[MasterpieceStop12345678901]\nName=Farther\n[MasterpieceRank004]\n"
                  "Gain=inf\nLayersLeftOut=0,2,a\n"),
        notes);
    MP_CHECK(notes.size() >= 15, "each is said: " + joined(notes, 40));
    MP_CHECK(bad.organId == 0 && bad.reverbSeconds == 12.0 && !bad.elements.at(1).page && !bad.elements.at(1).at[0].x && bad.elements.at(1).at[0].y == 100000 &&
                 bad.elements.at(1).at[0].width == 1 && !bad.elements.at(1).stop && !bad.labels.at(2).colour && bad.stops.size() == 1 &&
                 bad.stops.at(3).ranks.size() == 1 && bad.stops.at(3).ranks[0].firstKey == 127 && !bad.ranks.at(4).gain && bad.ranks.at(4).layersLeftOut.size() == 1,
             "and none of it gets in");
  }
};
static OrganFormatTest g_format;

class OrganSameTest final : public mp::test::Test {
public:
  OrganSameTest() : Test("functional.editor.no-changes", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-same");
    const auto odf = writeConsoleOrgan(folder.dir);
    const auto plain = load(odf);
    MP_CHECK(plain.ok && plain.model.edited == nullptr && plain.model.packageFolders.empty(), "a set of its own is nobody's changed organ");
    MP_CHECK(plain.model.stops.size() == 4 && plain.model.displayPages.size() == 2 && plain.model.displayPages.at(1).instances.size() == 10 &&
                 plain.model.displayPages.at(1).texts.size() == 4 && plain.model.combinations.size() == 2 && plain.model.continuousControlStages.size() == 1,
             "the test organ has its console");
    const OrganEdits none;
    const auto same = load(odf, &none);
    MP_CHECK(same.ok && same.model.edited != nullptr && same.model.edited->samples.empty() && between(plain.model, same.model).empty(),
             "with no change it is the same organ: " + joined(between(plain.model, same.model)));

    OrganEdits e;
    e.name = "Mine";
    e.organId = 5;
    e.baseFile = pathOf(odf);
    e.baseName = "Edit test";
    e.baseId = 9201;
    OrganText text;
    e.write(text);
    const auto file = folder.dir.getChildFile("Mine").getChildFile("Mine.organ");
    file.getParentDirectory().createDirectory();
    file.replaceWithText(juce::String::fromUTF8(text.text().c_str()), false, false, "\n");
    const auto mine = load(file);
    MP_CHECK(mine.ok, "an organ file opens: " + joined(mine.diag.errors));
    MP_CHECK(mine.model.organName == "Mine" && mine.model.uniqueOrganId == 5 && mine.model.edited->baseFile == pathOf(odf) && mine.model.edited->file == pathOf(file),
             "under its own name and number");
    auto as = mine.model;
    as.organName = plain.model.organName;
    as.uniqueOrganId = plain.model.uniqueOrganId;
    MP_CHECK(between(plain.model, as).empty(), "and is the same organ in everything else: " + joined(between(plain.model, as)));

    // Who it is, without its base.
    mp::OdfLoader::Options opts;
    opts.headerOnly = true;
    Loaded header;
    MP_CHECK(odf.moveFileTo(odf.getSiblingFile("away.xml")), "the base goes");
    MP_CHECK(mp::OdfLoader().load(pathOf(file), opts, header.model, header.diag) && header.model.organName == "Mine" && header.model.uniqueOrganId == 5,
             "the file says who it is");
    const auto lost = load(file);
    MP_CHECK(!lost.ok && lost.diag.errors.size() == 1 && lost.diag.errors[0].find("Edit test") != std::string::npos,
             "without its base it does not open, and the message names it: " + joined(lost.diag.errors));
    Loaded found;
    opts.headerOnly = false;
    opts.findOrgan = [&](const std::string& name, mp::Id id) { return name == "Edit test" && id == 9201 ? pathOf(odf.getSiblingFile("away.Organ_Hauptwerk_xml")) : std::string(); };
    odf.getSiblingFile("away.xml").moveFileTo(odf.getSiblingFile("away.Organ_Hauptwerk_xml"));
    MP_CHECK(mp::OdfLoader().load(pathOf(file), opts, found.model, found.diag) && found.model.stops.size() == 4, "found in another place, it opens");
  }
};
static OrganSameTest g_same;

class OrganChangesTest final : public mp::test::Test {
public:
  OrganChangesTest() : Test("functional.editor.changes", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-changes");
    const auto odf = writeConsoleOrgan(folder.dir);
    const OrganModel plain = load(odf).model;
    const auto changed = [&](const OrganEdits& e, std::vector<std::string> expected, const std::string& what) {
      const auto l = load(odf, &e);
      const auto lines = between(plain, l.model);
      std::sort(expected.begin(), expected.end());
      auto got = lines;
      std::sort(got.begin(), got.end());
      MP_CHECK(l.ok && got == expected, what + ":\n" + joined(got, 40) + "\nexpected " + joined(expected, 40) + "\nnotes " + joined(l.diag.warnings));
      return l.model;
    };

    // A knob moved, its label goes with it; a label that stands on its own
    // stays. Nothing else in the organ is another.
    OrganEdits e;
    e.elements[1].base = 32;
    e.elements[1].at[0] = {300, 220, {}, {}, {}};
    changed(e, {"- picture 1 3 32 11 2 160 100 -1 -1 0 0 ", "+ picture 1 3 32 11 2 300 220 -1 -1 0 0 "}, "a knob moves");
    e = {};
    e.elements[1].base = 32;
    e.elements[1].at[0] = {{}, {}, 120, 100, {}};
    e.elements[1].layer = 7;
    changed(e, {"- picture 1 3 32 11 2 160 100 -1 -1 0 0 ", "+ picture 1 3 32 11 7 160 100 -1 -1 120 100 "}, "or gets another size");

    // A stop renamed, with the text on the console.
    e = {};
    e.stops[1] = {902, "Principal 8", "Prestant 8", 0, {}, {}, {}};
    e.labels[2].base = 52;
    e.labels[2].text = "Prestant 8";
    changed(e, {"- stop 902 Principal 8 802 1102 ", "+ stop 902 Prestant 8 802 1102 ", "- text 1 2 52 Principal 8 1 -15 55 90 30 32 ", "+ text 1 2 52 Prestant 8 1 -15 55 90 30 32 "},
            "a stop gets another name");

    // A knob cloned: a stop of its own on the same pipes, off on the pistons.
    e = {};
    e.stops[1] = {0, "", "Second 8", 802, {}, {}, {{EditRef::of(202), {}, {}, {}}}};
    e.elements[2] = {0, EditRef::of(1), EditRef::of(11), {{{500, 100, {}, {}, {}}, {}, {}, {}}}, 2, {}, {}, EditRef::own(1), 0, 0, {}, {}};
    e.labels[3] = {0, EditRef::of(1), "Second 8", {{{-15, 55, 90, 30, {}}, {}, {}, {}}}, {}, {}, {}, {}, {}, {}, {}, EditRef::own(2), {}};
    const std::string stop = std::to_string(mp::editId(EditKind::Stop, 1)), sw = std::to_string(mp::editId(EditKind::StopSwitch, 1)),
                      knob = std::to_string(mp::editId(EditKind::Element, 2)), label = std::to_string(mp::editId(EditKind::Label, 3)),
                      style = std::to_string(mp::editId(EditKind::Style, 3));
    const auto cloned = changed(e,
                                {"+ stop " + stop + " Second 8 802 " + sw + " ", "+ plays " + stop + " 202 36 61 0 0 1 ", "+ switch " + sw + " Second 8 1 0 1 " + knob + " 2 1 ",
                                 "+ picture 1 11 " + knob + " 11 2 500 100 -1 -1 0 0 ", "+ text 1 5 " + label + " Second 8 " + style + " -15 55 90 30 " + knob + " ",
                                 "+ piston 2001 " + sw + " 0 ", "+ piston 2002 " + sw + " 0 "},
                                "a knob cloned");
    MP_CHECK(cloned.edited->base.stops.size() == 4 && cloned.edited->base.displayPages.at(1).instances.size() == 10 && cloned.edited->samples.empty(),
             "the organ as it was stays at hand, and its samples are the same");

    // A second knob for the same thing, and one on the other page.
    e = {};
    e.elements[1] = {0, EditRef::of(2), EditRef::of(11), {{{10, 10, {}, {}, {}}, {}, {}, {}}}, 3, {}, {}, {}, 1201, 0, {}, {}};
    e.elements[2] = {0, EditRef::of(2), EditRef::of(13), {{{200, 10, {}, {}, {}}, {}, {}, {}}}, 3, {}, {}, {}, 0, 5, {}, {}};
    const auto twice = load(odf, &e).model;
    MP_CHECK(twice.switches.at(1201).dispInstanceId == 35 && twice.switches.at(1201).otherDrawings.size() == 1 &&
                 twice.switches.at(1201).otherDrawings[0].instanceId == mp::editId(EditKind::Element, 1) && twice.continuousControls.at(5).imageSetInstanceId == 39 &&
                 twice.continuousControls.at(5).otherInstanceIds == std::vector<mp::Id>({mp::editId(EditKind::Element, 2)}),
             "a coupler and a shoe drawn twice");

    // A page added in front, a knob put on it, a page taken away.
    e = {};
    e.pages[1] = {0, "Echo", 1, 500, 400, {}};
    e.pages[2].base = 2;
    e.pages[2].hidden = true;
    e.elements[3].base = 34;
    e.elements[3].page = EditRef::own(1);
    e.images[4].files = {"Pictures/off.png", "Pictures/on.png"};
    e.elements[3].image = EditRef::own(4);
    const auto paged = load(odf, &e).model;
    mp::Id on = 0;
    const auto* moved = pictureOf(paged, 34, &on);
    MP_CHECK(paged.displayPages.size() == 2 && paged.displayPages.count(2) == 0 && moved != nullptr && on == mp::editId(EditKind::Page, 1) &&
                 paged.displayPages.at(on).order == 1 && paged.switches.at(1104).dispInstanceId == 34,
             "a page comes, a page goes, and the knob is on the new one");
    MP_CHECK(paged.imageSets.at(moved->imageSetId).packageId == mp::kOwnFolderPackage && paged.packageFolders.at(mp::kOwnFolderPackage) == pathOf(odf.getParentDirectory()),
             "with a picture from beside the file");

    // A stop taken out: its knob, its label and its pipes go too.
    e = {};
    e.stops[1] = {903, "Octave 4", {}, 0, true, {}, {}};
    e.elements[2].base = 33;
    e.elements[2].hidden = true;
    e.labels[3].base = 53;
    e.labels[3].hidden = true;
    const auto fewer = load(odf, &e).model;
    MP_CHECK(fewer.stops.count(903) == 0 && fewer.ranks.count(203) == 0 && fewer.ranks.size() == 3 && pictureOf(fewer, 33) == nullptr && textOf(fewer, 53) == nullptr,
             "a stop taken out");
    MP_CHECK(!fewer.edited->samples.empty(), "which needs other samples than the organ");

    // A stop moved to another division, one of two ranks, an octave coupler
    // of a rank, a level and a tuning of its own.
    e = {};
    e.stops[1] = {902, "Principal 8", {}, 803, {}, true, {}};
    e.ranks[2] = {"", 0, 203, "Octave 4", -6.0, 20.0, {}, {}};
    e.stops[3] = {0, "", "Two ranks", 802, {}, {}, {{EditRef::of(202), {}, {}, 12}, {EditRef::own(2), 48, 24, {}}}};
    const auto wired = load(odf, &e).model;
    const auto& two = wired.stops.at(mp::editId(EditKind::Stop, 3));
    MP_CHECK(wired.stops.at(902).divisionId == 803 && wired.stops.at(902).ranks.size() == 1 && wired.switches.at(1102).defaultEngaged, "a stop moved to the Swell, drawn at the start");
    MP_CHECK(two.ranks.size() == 2 && two.ranks[0].rankId == 202 && two.ranks[0].midiIncrement == 12 && two.ranks[0].numMappedNotes == 61 &&
                 two.ranks[1].rankId == mp::editId(EditKind::Rank, 2) && two.ranks[1].firstMappedDivisionNote == 48 && two.ranks[1].numMappedNotes == 24,
             "a stop of two ranks");
    const auto& copy = wired.ranks.at(two.ranks[1].rankId);
    MP_CHECK(copy.pipes.size() == 61 && copy.pipes[0].pipeId == mp::editPipeId(2, 0) && copy.pipes[0].layers[0].gainDb == -6.0 && copy.pipes[0].baseTuningDeviationCents == 20.0 &&
                 copy.pipes[0].layers[0].attacks[0].sample.sampleId == 103 && wired.ranks.at(203).pipes[0].layers[0].gainDb == 0.0,
             "its second rank has a level and a tuning of its own on the same samples");

    // What is not there any more is said, and the rest is made.
    e = {};
    e.stops[1] = {4711, "Voix celeste", "X", 0, {}, {}, {}};
    e.stops[2] = {4712, "Flute 8", "Traversflote 8", 0, {}, {}, {}};
    e.elements[3].base = 999;
    e.elements[4] = {0, EditRef::own(77), EditRef::own(78), {}, {}, {}, {}, {}, 0, 0, {}, {}};
    e.stops[5] = {0, "", "Nothing", 12345, {}, {}, {{EditRef::of(1), {}, {}, {}}, {EditRef::own(66), {}, {}, {}}}};
    const auto partly = load(odf, &e);
    MP_CHECK(partly.ok && partly.model.stops.at(904).name == "Traversflote 8", "a stop numbered anew is found by its name");
    size_t said = 0;
    for (const char* word : {"Voix celeste", "999", "78", "12345", "no longer has the rank 1", "no rank 66"})
      for (const auto& w : partly.diag.warnings)
        if (w.find("organ file: ") == 0 && w.find(word) != std::string::npos) {
          ++said;
          break;
        }
    MP_CHECK(said == 6, "and what is gone is said: " + joined(partly.diag.warnings, 40));
  }
};
static OrganChangesTest g_changes;

// Files that somebody or something spoiled: read, made and opened without a
// crash, whatever is in them.
class OrganDamageTest final : public mp::test::Test {
public:
  OrganDamageTest() : Test("functional.editor.damaged-file", Category::Functional) {}
  void run() override {
    EditorFolder folder("mp-editor-damage");
    const auto odf = writeConsoleOrgan(folder.dir);
    const auto file = folder.dir.getChildFile("Damaged.organ");
    OrganEdits e = everything();
    e.baseFile = pathOf(odf);
    e.sources[14].file = pathOf(odf);
    OrganText text;
    e.write(text);
    const std::string whole = text.text();
    std::mt19937 rng(20261231);
    const auto dice = [&rng](size_t n) { return std::uniform_int_distribution<size_t>(0, n - 1)(rng); };
    int opened = 0;
    for (int round = 0; round < 300; ++round) {
      std::string s = whole;
      for (size_t hits = 1 + dice(12); hits > 0 && !s.empty(); --hits) {
        const size_t at = dice(s.size());
        switch (dice(5)) {
          case 0: s[at] = static_cast<char>(dice(256)); break;
          case 1: s.erase(at, 1 + dice(40)); break;
          case 2: s.insert(at, s.substr(dice(s.size()), dice(60))); break;
          case 3: s.replace(at, 1, std::to_string(static_cast<int>(dice(2000000000)) - 1000000000)); break;
          default: s.resize(at); break;
        }
      }
      file.replaceWithData(s.data(), s.size());
      const auto l = load(file);
      if (!l.ok) {
        MP_CHECK(!l.diag.errors.empty(), "an organ that does not open says why");
        continue;
      }
      ++opened;
      for (const auto& [id, stop] : l.model.stops)
        for (const auto& r : stop.ranks) MP_CHECK(l.model.ranks.count(r.rankId) != 0, "every stop's ranks are there");
      for (const auto& [id, rank] : l.model.ranks) MP_CHECK(rank.rankId == id && rank.pipes.size() <= 128, "every rank is whole");
      for (const auto& [id, page] : l.model.displayPages)
        for (const auto& in : page.instances) MP_CHECK(l.model.imageSets.count(in.imageSetId) != 0, "every picture is there");
    }
    MP_CHECK(opened > 100, "most of them open: " + std::to_string(opened) + " of 300");
  }
};
static OrganDamageTest g_damage;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
