#include "SynthPanels.h"

#include "SynthData.h"

#include "../mp_control/PedalCoupling.h"
#include "../mp_core/DivisionGround.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace mp::synth {
namespace {

// The model's ids are plain numbers, and the organ's own stay below these.
constexpr Id kBase = 0x70000000;
constexpr Id kStops = kBase + 0x00100000;
constexpr Id kSwitches = kBase + 0x00200000;
constexpr Id kRanks = kBase + 0x00300000;
constexpr Id kPages = kBase + 0x00400000;
constexpr Id kImages = kBase + 0x00500000;
constexpr Id kPipes = kBase + 0x01000000;  // 128 a rank
constexpr Id kEnd = kBase + 0x02000000;

juce::String utf8(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }
std::string word(const juce::var& o, const char* key, const char* fallback = "") {
  return o.getProperty(key, fallback).toString().toStdString();
}
double number(const juce::var& o, const char* key, double fallback) {
  const auto v = o.getProperty(key, juce::var());
  return v.isVoid() ? fallback : static_cast<double>(v);
}

double rounded(float v) { return std::round(static_cast<double>(v) * 1000.0) / 1000.0; }

struct VoicingKey {
  const char* name;
  float Voicing::*field;
  float neutral;
};
constexpr VoicingKey kVoicingKeys[] = {
    {"levelDb", &Voicing::levelDb, 0.0f},  {"tiltDb", &Voicing::tiltDb, 0.0f},   {"evenDb", &Voicing::evenDb, 0.0f},
    {"attack", &Voicing::attack, 1.0f},    {"chiffDb", &Voicing::chiffDb, 0.0f}, {"windDb", &Voicing::windDb, 0.0f},
    {"release", &Voicing::release, 1.0f},  {"celesteCents", &Voicing::celesteCents, 0.0f},
};

RankSpec readRank(const juce::var& v) {
  RankSpec r;
  r.type = word(v, "type", "Principal");
  r.feet = word(v, "feet", "8");
  r.breaks = word(v, "breaks");
  for (const auto& k : kVoicingKeys) r.voicing.*(k.field) = static_cast<float>(number(v, k.name, k.neutral));
  if (!(r.voicing.attack > 0.0f)) r.voicing.attack = 1.0f;
  if (!(r.voicing.release > 0.0f)) r.voicing.release = 1.0f;
  r.voicing.harmonics = std::clamp(static_cast<int>(number(v, "harmonics", 0)), 0, kMaxHarmonics);
  return r;
}

StopSpec readStop(const juce::var& v) {
  StopSpec s;
  s.id = static_cast<int>(number(v, "id", 0));
  s.name = word(v, "name");
  s.from = std::clamp(static_cast<int>(number(v, "from", 0)), 0, 127);
  if (const auto* ranks = v.getProperty("ranks", juce::var()).getArray())
    for (const auto& r : *ranks)
      if (static_cast<int>(s.ranks.size()) < PanelSet::kMostRanks) s.ranks.push_back(readRank(r));
  return s;
}

bool isPedal(const OrganModel& model, const mp::Division& d) {
  if (pedal_coupling::namedPedal(d.name)) return true;
  for (const auto& [id, kb] : model.keyboards)
    if (kb.primaryDivisionHint == d.divisionId ||
        std::find(d.keyboardIds.begin(), d.keyboardIds.end(), id) != d.keyboardIds.end())
      if (kb.assignmentCode == 1 || pedal_coupling::namedPedal(kb.name)) return true;
  return false;
}

// ------------------------------------------------------ the console page

// A page of drawstops: knobs on wood, a name under each, reeds with red heads
// as many organs have them. As large as a console, which the program scales to
// the window: a page less than half its size it would leave small.
void addPage(const PanelSpec& panel, OrganModel& model) {
  constexpr int kColumn = 448, kRow = 496, kMargin = 160, kTitle = 288;
  const int n = static_cast<int>(panel.stops.size());
  // Rows of up to eight, as even as they come.
  const int rows = std::max(1, (n + 7) / 8);
  const int columns = std::max(5, (n + rows - 1) / rows);
  const Id wood = kImages + 1, flue = kImages + 2, reed = kImages + 3;
  const Id title = kImages + 4, label = kImages + 5;
  if (model.imageSets.count(wood) == 0) {
    const auto pictures = [&](Id id, const char* name, std::vector<std::string> files) {
      ImageSet s;
      s.imageSetId = id;
      s.name = name;
      s.packageId = 1;  // the format's standard components, drawn by the program
      for (size_t i = 0; i < files.size(); ++i) {
        ImageSetElement e;
        e.index = static_cast<int>(i) + 1;
        e.bitmapFile = files[i];
        s.elements.push_back(e);
      }
      model.imageSets[id] = std::move(s);
    };
    pictures(wood, "Wood seamless 06", {"Wood-Seamless-06.png"});
    pictures(flue, "Synthetic flue", {knobPictureName(false, false), knobPictureName(false, true)});
    pictures(reed, "Synthetic reed", {knobPictureName(true, false), knobPictureName(true, true)});
    const auto style = [&](Id id, int size, bool bold) {
      TextStyle s;
      s.styleId = id;
      s.faceWindows = "Georgia";
      s.faceMac = "Georgia";
      s.faceLinux = "DejaVu Serif";
      s.sizePx = size;
      s.weightCode = bold ? 3 : 2;
      s.vAlignCode = 1;  // from the top of its box
      s.red = 244;
      s.green = 236;
      s.blue = 214;
      model.textStyles[id] = s;
    };
    style(title, 96, true);
    style(label, 56, false);
  }
  DisplayPage page;
  page.pageId = kPages + panel.id;
  page.name = panel.name;
  page.widthPx = 2 * kMargin + columns * kColumn;
  // As wide as a window is, with the stops in the middle.
  page.heightPx = std::max(kTitle + rows * kRow + kMargin, page.widthPx * 9 / 16);
  const int above = kTitle + (page.heightPx - kTitle - kMargin / 2 - rows * kRow) / 2;
  const Id first = kPages + 0x1000 + panel.id * 0x100;  // this page's drawn things
  ImageSetInstance back;
  back.instanceId = first;
  back.imageSetId = wood;
  back.defaultImageIndex = 1;
  back.tileRightPx = page.widthPx;
  back.tileBottomPx = page.heightPx;
  page.instances.push_back(back);
  const auto write = [&](Id id, const std::string& text, Id style, int x, int y, int w, int h) {
    TextInstance t;
    t.textInstanceId = id;
    t.text = text;
    t.styleId = style;
    t.xPx = x;
    t.yPx = y;
    t.boxWidthPx = w;
    t.boxHeightPx = h;
    page.texts.push_back(t);
  };
  write(first, panel.name, title, kMargin, 88, page.widthPx - 2 * kMargin, kTitle - 64);
  for (int i = 0; i < n; ++i) {
    const StopSpec& stop = panel.stops[static_cast<size_t>(i)];
    // The last row stands in the middle.
    const int row = i / columns, inRow = std::min(columns, n - row * columns);
    const int left = (page.widthPx - inRow * kColumn) / 2 + (i % columns) * kColumn;
    const int top = above + row * kRow;
    ImageSetInstance knob;
    knob.instanceId = kSwitches + stop.id;
    knob.imageSetId = !stop.ranks.empty() && StopTypes::get().classOf(stop.ranks.front().type) == "reed" ? reed : flue;
    knob.defaultImageIndex = 1;
    knob.layer = 1;
    knob.leftPx = left + (kColumn - kKnobPx) / 2;
    knob.topPx = top;
    page.instances.push_back(knob);
    write(kSwitches + stop.id, stop.name, label, left + 12, top + kKnobPx + 24, kColumn - 24, 152);
  }
  model.displayPages[page.pageId] = std::move(page);
}

}  // namespace

double RankSpec::feetAt(int key) const { return mp::feetAt(feet, breaks, key); }

Id switchIdOf(const StopSpec& stop) { return kSwitches + stop.id; }
Id stopIdOf(const StopSpec& stop) { return kStops + stop.id; }
Id rankIdOf(const StopSpec& stop, int rank) { return kRanks + stop.id * PanelSet::kMostRanks + rank; }
Id pipeIdOf(const StopSpec& stop, int rank, int key) {
  return kPipes + (stop.id * PanelSet::kMostRanks + rank) * SynthSource::kIdsPerRank + key;
}
bool isSynthetic(Id id) { return id >= kBase && id < kEnd; }

// ------------------------------------------------------------- the file

juce::var PanelSet::toVar() const {
  auto* root = new juce::DynamicObject();
  root->setProperty("version", 1);
  root->setProperty("nextPanel", nextPanel);
  root->setProperty("nextStop", nextStop);
  root->setProperty("reverbSeconds", rounded(reverbSeconds));
  root->setProperty("width", rounded(width));
  juce::Array<juce::var> list;
  for (const auto& p : panels) {
    auto* panel = new juce::DynamicObject();
    panel->setProperty("id", p.id);
    panel->setProperty("name", utf8(p.name));
    panel->setProperty("style", utf8(p.style));
    panel->setProperty("division", p.division);
    panel->setProperty("divisionName", utf8(p.divisionName));
    panel->setProperty("levelDb", rounded(p.levelDb));
    panel->setProperty("reverb", rounded(p.reverb));
    panel->setProperty("organDb", rounded(p.organDb));
    juce::Array<juce::var> stops;
    for (const auto& s : p.stops) {
      auto* stop = new juce::DynamicObject();
      stop->setProperty("id", s.id);
      stop->setProperty("name", utf8(s.name));
      if (s.from > 0) stop->setProperty("from", s.from);
      juce::Array<juce::var> ranks;
      for (const auto& r : s.ranks) {
        auto* rank = new juce::DynamicObject();
        rank->setProperty("type", utf8(r.type));
        rank->setProperty("feet", utf8(r.feet));
        if (!r.breaks.empty()) rank->setProperty("breaks", utf8(r.breaks));
        for (const auto& k : kVoicingKeys)
          if (r.voicing.*(k.field) != k.neutral)
            rank->setProperty(k.name, rounded(r.voicing.*(k.field)));
        if (r.voicing.harmonics > 0) rank->setProperty("harmonics", r.voicing.harmonics);
        ranks.add(juce::var(rank));
      }
      stop->setProperty("ranks", ranks);
      stops.add(juce::var(stop));
    }
    panel->setProperty("stops", stops);
    list.add(juce::var(panel));
  }
  root->setProperty("panels", list);
  return juce::var(root);
}

bool PanelSet::fromVar(const juce::var& v) {
  *this = {};
  const auto* list = v.getProperty("panels", juce::var()).getArray();
  if (list == nullptr) return false;
  std::set<int> panelIds, stopIds;
  for (const auto& p : *list) {
    PanelSpec panel;
    panel.id = static_cast<int>(number(p, "id", 0));
    panel.name = word(p, "name");
    panel.style = word(p, "style");
    panel.division = static_cast<Id>(number(p, "division", 0));
    panel.divisionName = word(p, "divisionName");
    panel.levelDb = std::clamp(static_cast<float>(number(p, "levelDb", 0.0)), -60.0f, 24.0f);
    panel.reverb = std::clamp(static_cast<float>(number(p, "reverb", 0.0)), 0.0f, 1.0f);
    panel.organDb = std::clamp(static_cast<float>(number(p, "organDb", 0.0)), -60.0f, 60.0f);
    // A file edited by hand may name an id twice, or none.
    if (panel.id <= 0 || panel.id > 0xfff || !panelIds.insert(panel.id).second) continue;
    if (const auto* stops = p.getProperty("stops", juce::var()).getArray())
      for (const auto& s : *stops) {
        StopSpec stop = readStop(s);
        if (stop.id <= 0 || stop.id > kMostStops || !stopIds.insert(stop.id).second) continue;
        panel.stops.push_back(std::move(stop));
      }
    panels.push_back(std::move(panel));
  }
  reverbSeconds = std::clamp(static_cast<float>(number(v, "reverbSeconds", 3.0)), 0.3f, 12.0f);
  width = std::clamp(static_cast<float>(number(v, "width", 0.5)), 0.0f, 1.0f);
  nextPanel = std::max(static_cast<int>(number(v, "nextPanel", 1)), panelIds.empty() ? 1 : *panelIds.rbegin() + 1);
  nextStop = std::max(static_cast<int>(number(v, "nextStop", 1)), stopIds.empty() ? 1 : *stopIds.rbegin() + 1);
  return true;
}

bool PanelSet::read(const juce::File& file) {
  *this = {};
  return !file.existsAsFile() || fromVar(juce::JSON::parse(file.loadFileAsString()));
}

bool PanelSet::write(const juce::File& file) const {
  if (panels.empty() && nextStop == 1) return !file.existsAsFile() || file.deleteFile();
  if (!file.getParentDirectory().createDirectory()) return false;
  // JUCE's own temporary file and swap: a crash leaves the old one whole.
  return file.replaceWithText(juce::JSON::toString(toVar()) + "\n", false, false, "\n");
}

PanelSpec* PanelSet::find(int panelId) {
  for (auto& p : panels)
    if (p.id == panelId) return &p;
  return nullptr;
}

namespace {
// The next number free, going round once all have been given.
int takeNumber(int& next, int most, const std::set<int>& taken) {
  for (int tries = 0; tries <= most; ++tries) {
    if (next < 1 || next > most) next = 1;
    const int n = next++;
    if (taken.count(n) == 0) return n;
  }
  return 0;
}
}  // namespace

StopSpec& PanelSet::addStop(PanelSpec& panel, const StopSpec& like) {
  std::set<int> taken;
  for (const auto& p : panels)
    for (const auto& s : p.stops) taken.insert(s.id);
  StopSpec s = like;
  s.id = takeNumber(nextStop, kMostStops, taken);
  panel.stops.push_back(std::move(s));
  return panel.stops.back();
}

PanelSpec& PanelSet::add(const PresetPanel* preset, const std::string& style, Id division, const std::string& divisionName) {
  std::set<int> taken;
  for (const auto& p : panels) taken.insert(p.id);
  PanelSpec p;
  p.id = takeNumber(nextPanel, 0xfff, taken);
  p.style = style;
  p.division = division;
  p.divisionName = divisionName;
  if (preset != nullptr) p.name = preset->name;
  panels.push_back(std::move(p));
  if (preset != nullptr)
    for (const auto& s : preset->stops) addStop(panels.back(), s);
  return panels.back();
}

const std::vector<PresetOrgan>& presets() {
  static const auto all = [] {
    std::vector<PresetOrgan> out;
    const auto root = juce::JSON::parse(juce::String::fromUTF8(SynthData::divisions_json, SynthData::divisions_jsonSize));
    if (const auto* organs = root.getProperty("organs", juce::var()).getArray())
      for (const auto& o : *organs) {
        PresetOrgan organ;
        organ.name = word(o, "name");
        organ.style = word(o, "style");
        if (const auto* list = o.getProperty("panels", juce::var()).getArray())
          for (const auto& p : *list) {
            PresetPanel panel;
            panel.name = word(p, "name");
            panel.pedal = static_cast<bool>(p.getProperty("pedal", false));
            if (const auto* stops = p.getProperty("stops", juce::var()).getArray())
              for (const auto& s : *stops) panel.stops.push_back(readStop(s));
            organ.panels.push_back(std::move(panel));
          }
        out.push_back(std::move(organ));
      }
    return out;
  }();
  return all;
}

// ---------------------------------------------------------- the organ's model

std::vector<PanelKeyboard> panelKeyboards(const OrganModel& model) {
  OrganWiring wiring(model);
  std::vector<PanelKeyboard> out, noises;
  for (const auto& [id, d] : model.divisions) {
    const DivisionGround g = wiring.groundOf(id);
    if (!g.plays()) continue;
    (g.noises ? noises : out).push_back({id, d.name, isPedal(model, d), g.lowest, g.highest});
  }
  // The keys of an organ's noises are no place for pipes, where there are
  // others.
  if (out.empty()) out = std::move(noises);
  // The pedal first, then the manuals as the organ numbers them.
  std::sort(out.begin(), out.end(), [](const PanelKeyboard& a, const PanelKeyboard& b) {
    return a.pedal != b.pedal ? a.pedal : a.division < b.division;
  });
  return out;
}

VoicedPipe voicedPipe(const PanelSpec& panel, const RankSpec& rank, int key) {
  VoicedPipe out;
  float typeDb = 0.0f;
  if (!StopTypes::get().pipe(rank.type, rank.feetAt(key), key, panel.style, rank.voicing, out.params, typeDb)) return out;
  const float rms = PipeVoice::sustainRms(out.params, 48000.0);
  if (!(rms > 0.0f)) return out;
  const double db = kPipeDb + panel.organDb + panel.levelDb + rank.voicing.levelDb + typeDb;
  out.gain = static_cast<float>(std::pow(10.0, db / 20.0) / rms);
  out.reverb = panel.reverb;
  return out;
}

std::vector<VoicedRank> voicedRanks(const PanelSet& set, const std::map<int, Placed>& placed) {
  std::vector<VoicedRank> out;
  for (const auto& panel : set.panels) {
    const auto at = placed.find(panel.id);
    if (at == placed.end()) continue;
    for (const auto& stop : panel.stops)
      for (size_t r = 0; r < stop.ranks.size(); ++r) {
        const int from = std::max(at->second.lowest, stop.from);
        if (from > at->second.highest) continue;
        VoicedRank v;
        v.firstPipe = pipeIdOf(stop, static_cast<int>(r), from);
        for (int key = from; key <= at->second.highest; ++key)
          v.pipes.push_back(voicedPipe(panel, stop.ranks[r], key));
        out.push_back(std::move(v));
      }
  }
  return out;
}

std::map<int, Placed> addPanels(const PanelSet& set, OrganModel& model) {
  OrganWiring wiring(model);
  std::map<int, Placed> out;
  for (const auto& panel : set.panels) {
    auto division = model.divisions.find(panel.division);
    if (division == model.divisions.end() || (!panel.divisionName.empty() && division->second.name != panel.divisionName)) {
      // Another edition of the organ may number its divisions anew.
      for (auto it = model.divisions.begin(); it != model.divisions.end(); ++it)
        if (!panel.divisionName.empty() && it->second.name == panel.divisionName) division = it;
    }
    if (division == model.divisions.end()) continue;
    const Id divisionId = division->first;
    const DivisionGround ground = wiring.groundOf(divisionId);
    if (!ground.plays()) continue;
    out[panel.id] = {divisionId, ground.lowest, ground.highest};

    for (const auto& spec : panel.stops) {
      const int from = std::max(ground.lowest, spec.from);
      Switch sw;
      sw.switchId = switchIdOf(spec);
      sw.name = spec.name;
      sw.programProvided = true;
      sw.dispInstanceId = sw.switchId;
      sw.dispIndexDisengaged = 1;
      sw.dispIndexEngaged = 2;
      model.switches[sw.switchId] = sw;

      Stop stop;
      stop.stopId = stopIdOf(spec);
      stop.name = spec.name;
      stop.divisionId = divisionId;
      stop.controllingSwitchId = sw.switchId;
      for (size_t r = 0; r < spec.ranks.size() && from <= ground.highest; ++r) {
        const RankSpec& rs = spec.ranks[r];
        mp::Rank rank;
        rank.rankId = rankIdOf(spec, static_cast<int>(r));
        rank.name = panel.name + ": " + spec.name + (spec.ranks.size() > 1 ? ", " + rs.feet + "'" : std::string());
        rank.generated = true;
        for (int key = from; key <= ground.highest; ++key) {
          const double feet = rs.feetAt(key);
          mp::Pipe pipe;
          pipe.pipeId = pipeIdOf(spec, static_cast<int>(r), key);
          pipe.midiNote = key;
          pipe.basePitch64ftHarmonicNum = harmonicOf(feet);
          PipeLayer layer;
          layer.layerId = pipe.pipeId;
          layer.generated = true;
          layer.attacks.emplace_back();
          layer.attacks.back().id = pipe.pipeId;
          // The pitch its figures are written at, for the tuning to start from.
          layer.attacks.back().sample.resolvedPitchHz = 440.0 * std::exp2((key - 69) / 12.0) * 8.0 / feet;
          pipe.layers.push_back(std::move(layer));
          if (const mp::Pipe* like = ground.nearest(key)) standBeside(*like, pipe, model);
          rank.pipes.push_back(std::move(pipe));
        }
        if (ground.rank != nullptr)
          if (const auto chest = model.rankWindchests.find(ground.rank->rankId); chest != model.rankWindchests.end()) {
            const std::string name = chest->second;
            model.rankWindchests[rank.rankId] = name;
          }
        StopRankEntry e;
        e.rankId = rank.rankId;
        e.firstMappedDivisionNote = from;
        e.numMappedNotes = ground.highest - from + 1;
        stop.ranks.push_back(e);
        model.ranks[rank.rankId] = std::move(rank);
      }
      model.stops[stop.stopId] = std::move(stop);
    }
    addPage(panel, model);
  }
  return out;
}

}  // namespace mp::synth
