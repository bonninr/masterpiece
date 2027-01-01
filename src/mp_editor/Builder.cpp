#include "Builder.h"

#include "OrganFile.h"

#include "../mp_composite/console/Layout.h"
#include "../mp_core/OdfLoader.h"

#include <algorithm>
#include <map>
#include <memory>
#include <set>

namespace mp::editor {

namespace {

juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }
std::string plain(const juce::String& s) { return s.toStdString(); }
std::string pathOf(const juce::File& f) { return plain(f.getFullPathName().replaceCharacter('\\', '/')); }
std::string three(int n) { return plain(juce::String(n).paddedLeft('0', 3)); }

using What = composite::Control::What;

// The knobs of a division that has no ready stops.
constexpr int kPedalKnobs = 6, kManualKnobs = 8;
// Of a whole organ of synthetic stops, so that all of them together stay in
// range, and how much of them is the church.
constexpr double kGainDb = -14.0;
constexpr const char* kReverb = "35";

// The organ as the console's layout sees it: division 1 is the pedal, 2 the
// first manual, as GrandOrgue's manuals 0 and 1 are numbered in the program.
struct Plan {
  composite::Composite organ;
  std::map<int, const ReadyPanel*> panels;     // by the division
  std::map<int, const ReadyStop*> stops;       // by the stop; null for one still to be chosen
  composite::ConsoleLayout console;
};

Plan planOf(const NewOrgan& what, const std::vector<ReadyPanel>& panels) {
  Plan p;
  const int manuals = std::clamp(what.manuals, 1, NewOrgan::kMostManuals);
  auto& c = p.organ = composite::Composite::make(plain(what.name), manuals);
  int next = 2;
  for (const auto& panel : panels) {
    if (what.kind.empty() || panel.organ != what.kind || !panel.division) continue;
    if (panel.pedal) p.panels.emplace(1, &panel);
    else if (next < manuals + 2) p.panels.emplace(next++, &panel);
  }
  if (what.pedalKeys <= 0) std::erase_if(c.divisions, [](const auto& d) { return d.pedal; });
  int stop = 1;
  for (auto& d : c.divisions) {
    const auto it = p.panels.find(d.id);
    const ReadyPanel* panel = it != p.panels.end() ? it->second : nullptr;
    d.name = panel != nullptr ? panel->name : plain(d.pedal ? TRANS("Pedal") : TRANS("Manual %1").replace("%1", composite::roman(d.id - 1)));
    d.firstNote = 36;
    d.keys = d.pedal ? what.pedalKeys : what.keys;
    d.enclosed = !d.pedal && manuals > 1 && d.id == manuals + 1;
    d.tremulant = !d.pedal;
    const int count = panel != nullptr ? static_cast<int>(panel->stops.size()) : d.pedal ? kPedalKnobs : kManualKnobs;
    for (int i = 0; i < count; ++i) {
      composite::Stop s;
      s.id = stop++;
      s.division = d.id;
      p.stops[s.id] = panel != nullptr ? &panel->stops[static_cast<size_t>(i)] : nullptr;
      s.name = panel != nullptr ? panel->stops[static_cast<size_t>(i)].name : plain(TRANS("Stop %1").replace("%1", juce::String(i + 1)));
      s.family = composite::familyOf(s.name);
      s.footage = composite::footageIn(s.name);
      c.stops.push_back(std::move(s));
    }
  }
  // Each manual to those under it, and all to the pedal.
  for (const auto& k : c.couplers()) c.tick(k, k.kind == composite::Coupler::Kind::Plain && k.shift == 0 && (k.from == 1 || k.from < k.to));
  c.generalTremulant = false;
  c.pistons.drawn = true;
  c.pistons.generals = 10;
  c.pistons.divisionals = 0;
  c.pistons.sequencer = c.pistons.reversibles = false;
  c.console.style = c.console.couplers = "ivory";
  c.console.style = c.console.couplers = composite::fittingStyle(c);
  p.console = composite::layOut(c);
  return p;
}

// GrandOrgue's own part of the file: the keyboards, the couplers and the rest
// that the stops then stand on.
OrganText skeleton(const NewOrgan& what, const Plan& plan, const std::vector<std::vector<std::string>>& keyFiles) {
  OrganText t;
  const auto put = [&t](const std::string& section, const std::string& key, const auto& value) {
    if constexpr (std::is_convertible_v<decltype(value), std::string>) t.set(section, key, value);
    else t.set(section, key, std::to_string(value));
  };
  const auto& organ = plan.organ;
  const auto& l = plan.console;
  const bool pedal = what.pedalKeys > 0;
  std::vector<const composite::Control*> couplers, tremulants, pistons;
  for (const auto& c : l.controls) {
    if (c.what == What::Coupler) couplers.push_back(&c);
    if (c.what == What::Tremulant) tremulants.push_back(&c);
    if (c.what == What::Set || c.what == What::Cancel || c.what == What::General) pistons.push_back(&c);
  }
  put("Organ", "ChurchName", plain(what.name));
  put("Organ", "ChurchAddress", "");
  put("Organ", "HasPedals", pedal ? "Y" : "N");
  put("Organ", "NumberOfManuals", organ.manuals());
  std::map<int, int> boxes;  // by the division
  for (const auto& d : organ.divisions)
    if (d.enclosed) boxes.emplace(d.id, static_cast<int>(boxes.size()) + 1);
  put("Organ", "NumberOfEnclosures", static_cast<int>(boxes.size()));
  put("Organ", "NumberOfTremulants", static_cast<int>(tremulants.size()));
  put("Organ", "NumberOfWindchestGroups", static_cast<int>(organ.divisions.size()));
  for (const char* none : {"NumberOfReversiblePistons", "NumberOfGenerals", "NumberOfDivisionalCouplers", "NumberOfPanels"}) put("Organ", none, 0);
  for (const char* no : {"DivisionalsStoreIntermanualCouplers", "DivisionalsStoreIntramanualCouplers", "DivisionalsStoreTremulants", "GeneralsStoreDivisionalCouplers"})
    put("Organ", no, "N");
  put("Organ", "CombinationsStoreNonDisplayedDrawstops", "Y");

  std::map<int, int> shakes;  // the tremulant of each division
  for (size_t i = 0; i < tremulants.size(); ++i) {
    const std::string section = "Tremulant" + three(static_cast<int>(i) + 1);
    shakes[tremulants[i]->division] = static_cast<int>(i) + 1;
    put(section, "Name", tremulants[i]->label);
    put(section, "Period", 160);
    put(section, "StartRate", 8);
    put(section, "StopRate", 8);
    put(section, "AmpModDepth", 18);
    put(section, "DefaultToEngaged", "N");
    put(section, "GCState", 0);
    put(section, "Displayed", "N");
  }
  for (const auto& [division, n] : boxes) {
    const std::string section = "Enclosure" + three(n);
    put(section, "Name", organ.division(division)->name);
    put(section, "AmpMinimumLevel", 20);
    put(section, "MIDIInputNumber", n);
    put(section, "Displayed", "N");
  }
  int chest = 0;
  for (const auto& d : organ.divisions) {
    const std::string section = "WindchestGroup" + three(++chest);
    put(section, "Name", d.name);
    put(section, "NumberOfEnclosures", static_cast<int>(boxes.count(d.id)));
    if (boxes.count(d.id) != 0) put(section, "Enclosure001", boxes.at(d.id));
    put(section, "NumberOfTremulants", static_cast<int>(shakes.count(d.id)));
    if (shakes.count(d.id) != 0) put(section, "Tremulant001", shakes.at(d.id));
  }
  for (const auto& d : organ.divisions) {
    const std::string section = "Manual" + three(d.id - 1);
    put(section, "Name", d.name);
    put(section, "NumberOfLogicalKeys", d.keys);
    put(section, "FirstAccessibleKeyLogicalKeyNumber", 1);
    put(section, "FirstAccessibleKeyMIDINoteNumber", d.firstNote);
    put(section, "NumberOfAccessibleKeys", d.keys);
    put(section, "MIDIInputNumber", d.id);
    put(section, "Displayed", "N");
    put(section, "NumberOfStops", 0);
    int count = 0;
    for (size_t i = 0; i < couplers.size(); ++i)
      if (couplers[i]->division == d.id) put(section, "Coupler" + three(++count), static_cast<int>(i) + 1);
    put(section, "NumberOfCouplers", count);
    put(section, "NumberOfDivisionals", 0);
    put(section, "NumberOfTremulants", static_cast<int>(shakes.count(d.id)));
    if (shakes.count(d.id) != 0) put(section, "Tremulant001", shakes.at(d.id));
  }
  const auto all = organ.couplers();
  for (size_t i = 0; i < couplers.size(); ++i) {
    const std::string section = "Coupler" + three(static_cast<int>(i) + 1);
    const auto it = std::find_if(all.begin(), all.end(), [&](const auto& k) { return k.id() == couplers[i]->ref; });
    if (it == all.end()) continue;
    put(section, "Name", couplers[i]->label);
    put(section, "UnisonOff", "N");
    put(section, "DestinationManual", it->to - 1);
    put(section, "DestinationKeyshift", 0);
    for (const char* no : {"CoupleToSubsequentUnisonIntermanualCouplers", "CoupleToSubsequentUpwardIntermanualCouplers", "CoupleToSubsequentDownwardIntermanualCouplers",
                           "CoupleToSubsequentUpwardIntramanualCouplers", "CoupleToSubsequentDownwardIntramanualCouplers"})
      put(section, no, "N");
    put(section, "DefaultToEngaged", "N");
    put(section, "GCState", 0);
    put(section, "Displayed", "N");
  }

  put("Panel000", "Name", plain(what.name));
  put("Panel000", "HasPedals", pedal ? "Y" : "N");
  put("Panel000", "NumberOfImages", 0);
  put("Panel000", "DispScreenSizeHoriz", l.width);
  put("Panel000", "DispScreenSizeVert", l.height);
  for (const char* wood : {"DispDrawstopBackgroundImageNum", "DispConsoleBackgroundImageNum", "DispKeyHorizBackgroundImageNum", "DispKeyVertBackgroundImageNum",
                           "DispDrawstopInsetBackgroundImageNum"})
    put("Panel000", wood, 31);
  for (const char* font : {"DispControlLabelFont", "DispShortcutKeyLabelFont", "DispGroupLabelFont"}) put("Panel000", font, "Arial");
  put("Panel000", "DispShortcutKeyLabelColour", "Black");
  put("Panel000", "DispDrawstopCols", 2);
  put("Panel000", "DispDrawstopRows", 1);
  for (const char* no : {"DispDrawstopColsOffset", "DispPairDrawstopCols", "DispExtraPedalButtonRow", "DispButtonsAboveManuals", "DispTrimAboveManuals", "DispTrimBelowManuals",
                         "DispTrimAboveExtraRows", "DispExtraDrawstopRowsAboveExtraButtonRows"})
    put("Panel000", no, "N");
  for (const char* none : {"DispExtraDrawstopRows", "DispExtraDrawstopCols", "DispExtraButtonRows"}) put("Panel000", none, 0);
  put("Panel000", "DispButtonCols", 10);
  int elements = 0;
  static const char* const kNotes[12] = {"C", "Cis", "D", "Dis", "E", "F", "Fis", "G", "Gis", "A", "Ais", "B"};
  for (const auto& d : organ.divisions) {
    const std::string section = "Panel000Element" + three(++elements);
    put(section, "Type", "Manual");
    put(section, "Manual", d.id - 1);
    bool first = true;
    for (size_t i = 0; i < l.keys.size(); ++i) {
      const auto& k = l.keys[i];
      if (k.division != d.id || keyFiles[i].size() < 2) continue;
      const std::string note = kNotes[k.note % 12];
      const auto name = [&](const std::string& as) {
        put(section, "ImageOff_" + as, keyFiles[i][0]);
        put(section, "ImageOn_" + as, keyFiles[i][1]);
      };
      if (std::exchange(first, false)) {
        put(section, "PositionX", k.box.x);
        put(section, "PositionY", k.box.y);
        name("First" + note);
      }
      if (k.note == d.firstNote + d.keys - 1) name("Last" + note);
      if (!t.get(section, "ImageOff_" + note)) name(note);
    }
  }
  for (const auto* c : pistons) {
    const std::string section = "Panel000Element" + three(++elements);
    put(section, "Type", c->what == What::Set ? "Set" : c->what == What::Cancel ? "GC" : "General" + plain(juce::String(c->ref).paddedLeft('0', 2)));
    put(section, "PositionX", c->box.x);
    put(section, "PositionY", c->box.y);
    // The picture that follows has its letters in it.
    put(section, "TextBreakWidth", 0);
  }
  put("Panel000", "NumberOfGUIElements", elements);
  return t;
}

// The library's pictures on it, and the stops.
void furnish(EditSession& s, Library& library, const Plan& plan) {
  const auto& base = s.base();
  if (base.displayPages.empty()) return;
  const Id page = std::min_element(base.displayPages.begin(), base.displayPages.end(), [](const auto& a, const auto& b) { return a.first < b.first; })->first;
  const auto& l = plan.console;
  const auto switchNamed = [&](const std::string& name) {
    Id found = 0;
    for (const auto& [id, sw] : base.switches)
      if (sw.name == name && (found == 0 || id < found)) found = id;
    return found;
  };
  const auto piece = [&](const char* style, int x, int y, int w, int h) {
    Art a;
    a.style = style;
    a.width = w;
    a.height = h;
    const Id id = addArt(s, library, page, a, {x, y});
    s.element(id, "Layer", [](OrganEdits::Element& el) { el.layer = 0; });
    return id;
  };
  const auto words = [&](const std::string& text, juce::Rectangle<int> box, int size, int colour, Id beside) {
    const Thing t = s.addText(page, text, box.getX(), box.getY(), beside);
    s.label(t.id, "Text", [&](OrganEdits::Label& label) {
      label.at[0].width = box.getWidth();
      label.at[0].height = box.getHeight();
      label.font = "Georgia";
      label.size = size;
      label.colour = colour;
      label.across = label.down = 3;
    });
  };
  const auto works = [&](Id picture, Id sw, Id control) {
    s.element(picture, "Works", [&](OrganEdits::Element& el) {
      el.layer = 2;
      el.switchId = sw;
      el.controlId = control;
      if (sw == 0) return;
      el.frameOn = 2;
      el.frameOff = 1;
    });
  };
  const auto artOf = [&](const composite::Control& c) {
    Art a;
    a.style = c.style;
    a.width = c.box.w;
    a.height = c.box.h;
    if (const auto* style = Library::style(c.style); style != nullptr && style->coloured) a.colour = juce::String(c.colour).substring(1).getHexValue32();
    return a;
  };

  // GrandOrgue's woods give way to one piece of oak; its keys and its pistons
  // stay where they are.
  std::set<Id> worked;
  for (const auto& [id, sw] : base.switches) worked.insert(sw.dispInstanceId);
  std::vector<Thing> woods;
  for (const auto& in : base.displayPages.at(page).instances)
    if (worked.count(in.instanceId) == 0) woods.push_back({Thing::Kind::Picture, in.instanceId});
  s.remove(woods);
  piece("oak", 0, 0, l.width, l.height);
  for (const auto& b : l.blocks) {
    piece("panel", b.box.x, b.box.y, b.box.w, b.box.h);
    if (b.title.empty()) continue;
    const int height = std::max(20, b.titleHeight + 4), size = height - 8;
    const int width = std::min(b.box.w - 24, 40 + static_cast<int>(str(b.title).length()) * size * 2 / 3);
    const juce::Rectangle<int> plate(b.box.x + (b.box.w - width) / 2, b.box.y + 6, width, height);
    const Id under = piece("plate", plate.getX(), plate.getY(), plate.getWidth(), plate.getHeight());
    words(b.title, plate.withTrimmedRight(3).withTrimmedBottom(4), size, 0x17120e, under);
  }
  if (l.desk.h > 0) {
    const Id under = piece("desk", l.desk.x, l.desk.y, l.desk.w, l.desk.h + 6);
    const int size = std::clamp(l.desk.h / 7, 18, 34);
    words(plan.organ.name, {l.desk.x + 40, l.desk.y + 20, l.desk.w - 80, l.desk.h - 52}, size, 0x201008, under);
  }
  std::map<int, juce::Rectangle<int>> beds;
  for (const auto& k : l.keys) {
    const juce::Rectangle<int> r(k.box.x, k.box.y, k.box.w, k.box.h);
    beds[k.division] = beds.count(k.division) != 0 ? beds[k.division].getUnion(r) : r;
  }
  for (const auto& [division, keys] : beds) {
    const auto all = keys.expanded(15, 7);
    piece(division == 1 ? "boards" : "keybed", all.getX(), all.getY(), all.getWidth(), all.getHeight());
  }

  for (const auto& d : plan.organ.divisions) {
    if (!d.enclosed && !d.tremulant) continue;
    s.change("Division", [&](OrganEdits& e) {
      auto& of = OrganEdits::changeOf(e.divisions, d.id, e.next);
      if (d.enclosed)
        for (const auto& [id, box] : base.enclosures) of.enclosure = std::min(of.enclosure.value_or(id), id);
      for (const auto& [id, t] : base.tremulants)
        if (const auto sw = base.switches.find(t.controllingSwitchId); sw != base.switches.end() && d.tremulant && sw->second.name == plain(juce::String("Tremulant ") + composite::roman(d.id - 1)))
          of.tremulant = id;
    });
  }

  for (const auto& c : l.controls) {
    Art art = artOf(c);
    const juce::Point<int> at(c.box.x, c.box.y);
    if (c.what == What::Stop) {
      const ReadyStop* ready = plan.stops.at(c.ref);
      const auto* d = plan.organ.division(c.division);
      NewStop stop{ready != nullptr ? ready->name : plan.organ.stop(c.ref)->name, c.division, {}};
      for (const auto& recipe : ready != nullptr ? ready->ranks : std::vector<std::map<std::string, std::string>>()) {
        NewStop::Part part;
        part.made.recipe = recipe;
        part.made.gain = kGainDb;
        part.made.recipe.emplace("Reverb", kReverb);
        if (ready->from > d->firstNote && ready->from < d->firstNote + d->keys) {
          part.firstKey = ready->from;
          part.keys = d->firstNote + d->keys - ready->from;
        }
        stop.ranks.push_back(std::move(part));
      }
      addKnob(s, library, stop, page, art, at);
    } else if (c.what == What::Coupler || c.what == What::Tremulant) {
      art.name = c.label;
      if (const Id sw = switchNamed(c.label); sw != 0) works(addArt(s, library, page, art, at), sw, 0);
    } else if (c.what == What::Shoe) {
      const auto it = std::find_if(base.continuousControls.begin(), base.continuousControls.end(), [&](const auto& k) { return k.second.name == c.label; });
      if (it == base.continuousControls.end()) continue;
      const Id shoe = addArt(s, library, page, art, at);
      works(shoe, 0, it->first);
      words(c.label, {c.box.x - 30, c.box.bottom() + 1, c.box.w + 60, 16}, 13, 0xf0e2c4, shoe);
    } else {
      // Its place on GrandOrgue's panel is the one it was given there.
      for (const auto& in : base.displayPages.at(page).instances) {
        if (in.leftPx != c.box.x || in.topPx != c.box.y || worked.count(in.instanceId) == 0) continue;
        art.name = s.nameOf(in.instanceId);
        art.text = c.label;
        const auto size = Library::sizeOf(art);
        const auto image = imageOf(s, library, art);
        s.element(in.instanceId, "Picture", [&](OrganEdits::Element& el) {
          el.image = image;
          el.at[0].width = size.x;
          el.at[0].height = size.y;
          el.frameOn = 2;
          el.frameOff = 1;
        });
        break;
      }
    }
  }
  if (std::any_of(plan.stops.begin(), plan.stops.end(), [](const auto& one) { return one.second != nullptr; }))
    s.change("Church", [](OrganEdits& e) {
      e.reverbSeconds = 3.0;
      e.reverbWidth = 0.5;
    });
}

}  // namespace

EditRef imageOf(EditSession& s, Library& library, const Art& art) {
  EditRef image;
  const auto picture = library.image(art);
  s.change("New picture", [&](OrganEdits& e) { image = EditSession::imageIn(e, picture); });
  return image;
}

Id addArt(EditSession& s, Library& library, Id page, const Art& art, juce::Point<int> at) {
  const auto touch = Library::touchOf(library.image(art));
  const auto size = Library::sizeOf(art);
  return s.addPicture(page, imageOf(s, library, art), at.x - touch.getX(), at.y - touch.getY(), size.x, size.y, false).id;
}

Id addKnob(EditSession& s, Library& library, const NewStop& stop, Id page, Art art, juce::Point<int> at) {
  art.name = stop.name;
  const auto touch = Library::touchOf(library.image(art));
  const auto size = Library::sizeOf(art);
  const Id id = s.addStop(stop, page, imageOf(s, library, art), at.x - touch.getX(), at.y - touch.getY(), 2, 1);
  for (const Id knob : s.knobsOf(id))
    s.element(knob, "Size", [&](OrganEdits::Element& el) {
      el.at[0].width = size.x;
      el.at[0].height = size.y;
    });
  return id;
}

std::vector<std::pair<std::string, int>> kindsOf(const std::vector<ReadyPanel>& panels) {
  std::vector<std::pair<std::string, int>> out;
  for (const auto& p : panels) {
    if (!p.division) continue;
    if (out.empty() || out.back().first != p.organ) out.emplace_back(p.organ, 0);
    if (!p.pedal) ++out.back().second;
  }
  return out;
}

juce::Result makeOrgan(const NewOrgan& what, const std::vector<ReadyPanel>& panels, Library& library, const juce::File& to) {
  const juce::File folder = to.getParentDirectory();
  if (const auto made = folder.createDirectory(); made.failed()) return made;
  const Plan plan = planOf(what, panels);
  std::vector<std::vector<std::string>> keys;
  if (const auto done = library.write(plan.console.keys, folder, keys); done.failed()) return done;
  // The file as GrandOrgue would write it, read as any other.
  const auto text = "\xef\xbb\xbf" + skeleton(what, plan, keys).text();
  if (!to.replaceWithData(text.data(), text.size())) return juce::Result::fail(to.getFullPathName());
  OdfLoader::Options opts;
  opts.organRootDir = deriveOrganRoot(pathOf(to));
  OrganModel model;
  OdfDiagnostics diag;
  if (!OdfLoader().load(pathOf(to), opts, model, diag)) return juce::Result::fail(diag.errors.empty() ? to.getFullPathName() : str(diag.errors.front()));

  OrganEdits none;
  none.name = plain(what.name);
  Live live;
  live.divisions = [&plan] {
    std::vector<Live::Keys> out;
    for (const auto& d : plan.organ.divisions) out.push_back({d.id, d.firstNote, d.keys, d.pedal});
    return out;
  };
  EditSession s(std::make_shared<OrganModel>(outlineOf(model)), std::move(none), pathOf(folder), std::move(live));
  furnish(s, library, plan);
  christen(s, what.name);
  std::vector<Art> art;
  for (const auto& [n, image] : s.edits().images)
    if (const auto a = Art::of(image.library)) art.push_back(*a);
  if (const auto done = library.write(art, folder); done.failed()) return done;
  return writeOrgan(s, to);
}

}  // namespace mp::editor
