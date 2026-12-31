#include "SynthPanels.h"

#include "SynthData.h"

#include "../mp_control/PedalCoupling.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <unordered_map>
#include <unordered_set>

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

std::vector<std::pair<int, double>> parseBreaks(const std::string& text) {
  std::vector<std::pair<int, double>> out;
  for (size_t at = 0; at < text.size();) {
    const auto comma = std::min(text.find(',', at), text.size());
    const auto item = text.substr(at, comma - at);
    if (const auto colon = item.find(':'); colon != std::string::npos)
      if (const double feet = parseFeet(item.substr(colon + 1)); feet > 0.0) out.emplace_back(std::atoi(item.c_str()), feet);
    at = comma + 1;
  }
  std::sort(out.begin(), out.end());
  return out;
}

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

// What a division gives its synthetic pipes: its compass, and the rank their
// wind, swell boxes and tremulant are taken from.
struct Ground {
  bool keyed = false;
  bool noises = false;  // it has stops, and every one is a noise or an effect
  int lowest = 127, highest = 0;
  const mp::Rank* rank = nullptr;

  const mp::Pipe* nearest(int key) const {
    const mp::Pipe* best = nullptr;
    if (rank != nullptr)
      for (const auto& p : rank->pipes)
        if (best == nullptr || std::abs(p.midiNote - key) < std::abs(best->midiNote - key)) best = &p;
    return best;
  }
};

// An organ may name no rank in its stops: a key closes the switch of a note of
// the division, and that switch and the stop's own open the pipe's pallet
// together, over several others. This follows the wires.
class Wiring {
public:
  explicit Wiring(const OrganModel& model) : model_(model) {}

  // The ranks with a pallet that both the keys of a division and one of its
  // stops lead to.
  std::set<Id> ranksOf(Id division) {
    std::vector<Id> notes;
    for (const auto& in : model_.divisionInputs)
      if (in.divisionId == division && in.switchId != 0) notes.push_back(in.switchId);
    if (notes.empty()) return {};
    read();
    const auto keyed = ledTo(std::move(notes), false);
    std::set<Id> out;
    for (const auto& [id, stop] : model_.stops) {
      if (stop.divisionId != division || stop.controllingSwitchId == 0) continue;
      for (const Id at : ledTo({stop.controllingSwitchId}, true))
        if (keyed.count(at) != 0)
          if (const auto r = ranks_.find(at); r != ranks_.end()) out.insert(r->second.begin(), r->second.end());
    }
    return out;
  }

private:
  void read() {
    if (read_) return;
    read_ = true;
    for (const auto& l : model_.switchLinkages)
      for (const Id from : {l.sourceSwitchId, l.conditionSwitchId})
        if (from != 0 && from != l.destSwitchId) next_[from].push_back(l.destSwitchId);
    for (const auto& [id, key] : model_.keyboardKeys) keys_.insert(id);
    for (const auto& in : model_.divisionInputs) keys_.insert(in.switchId);
    for (const auto& [id, rank] : model_.ranks)
      for (const auto& p : rank.pipes)
        if (p.palletSwitchId != 0) ranks_[p.palletSwitchId].insert(id);
  }
  // Every switch down the wires from these. A stop is not followed through a
  // key: what a key moves is the key's.
  std::unordered_set<Id> ledTo(std::vector<Id> from, bool stopAtKeys) const {
    std::unordered_set<Id> seen(from.begin(), from.end());
    while (!from.empty()) {
      const Id at = from.back();
      from.pop_back();
      if (stopAtKeys && keys_.count(at) != 0) continue;
      if (const auto n = next_.find(at); n != next_.end())
        for (const Id to : n->second)
          if (seen.insert(to).second) from.push_back(to);
    }
    return seen;
  }

  const OrganModel& model_;
  bool read_ = false;
  std::unordered_map<Id, std::vector<Id>> next_;
  std::unordered_set<Id> keys_;
  std::unordered_map<Id, std::set<Id>> ranks_;  // by pallet
};

Ground groundOf(const OrganModel& model, Wiring& wiring, Id division) {
  Ground g;
  // The division's ranks, by the box most of them stand in: a division may
  // keep a stop or two outside its box.
  std::map<Id, std::vector<const mp::Rank*>> byBox;
  const auto take = [&](Id rankId) {
    const auto r = model.ranks.find(rankId);
    if (r == model.ranks.end() || r->second.generated || r->second.pipes.empty()) return false;
    if (r->second.isNoise || r->second.noiseEffect || r->second.percussive) {
      g.noises = true;
      return false;
    }
    const auto box = model.pipeEnclosure.find(r->second.pipes.front().pipeId);
    auto& there = byBox[box == model.pipeEnclosure.end() ? 0 : box->second];
    if (std::find(there.begin(), there.end(), &r->second) == there.end()) there.push_back(&r->second);
    return true;
  };
  const auto reach = [&g](int lowest, int highest) {
    g.keyed = true;
    g.lowest = std::min(g.lowest, lowest);
    g.highest = std::max(g.highest, highest);
  };
  for (const auto& [id, stop] : model.stops) {
    if (stop.divisionId != division) continue;
    for (const auto& e : stop.ranks)
      if (e.actionType == StopRankEntry::kKeys && !e.isActionNoise() && e.numMappedNotes > 0 && take(e.rankId))
        reach(e.firstMappedDivisionNote, e.firstMappedDivisionNote + e.numMappedNotes - 1);
  }
  if (byBox.empty())
    for (const Id r : wiring.ranksOf(division))
      if (take(r))
        for (const auto& p : model.ranks.at(r).pipes) reach(p.midiNote, p.midiNote);
  g.noises = g.noises && byBox.empty();
  if (!g.keyed)
    for (const auto& in : model.divisionInputs)
      if (in.divisionId == division) reach(in.midiNote, in.midiNote);
  if (!g.keyed)
    for (const auto& [id, kb] : model.keyboards)
      if (kb.primaryDivisionHint == division && kb.numKeys > 0) reach(kb.firstMidiNote, kb.firstMidiNote + kb.numKeys - 1);
  g.lowest = std::clamp(g.lowest, 0, 127);
  g.highest = std::clamp(g.highest, 0, 127);

  const std::vector<const mp::Rank*>* most = nullptr;
  for (const auto& [box, ranks] : byBox)
    if (most == nullptr || ranks.size() > most->size()) most = &ranks;
  if (most != nullptr) {
    // An 8' rank with the most pipes; the lowest id of equals.
    const auto worth = [](const mp::Rank* r) {
      return std::make_pair(r->pipes.front().basePitch64ftHarmonicNum == 8, r->pipes.size());
    };
    for (const auto* r : *most)
      if (g.rank == nullptr || worth(r) > worth(g.rank) || (worth(r) == worth(g.rank) && r->rankId < g.rank->rankId))
        g.rank = r;
  }
  return g;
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

double RankSpec::feetAt(int key) const {
  double f = parseFeet(feet);
  if (!breaks.empty())
    for (const auto& [from, to] : parseBreaks(breaks))
      if (key >= from) f = to;
  return f > 0.0 ? f : 8.0;
}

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
  Wiring wiring(model);
  std::vector<PanelKeyboard> out, noises;
  for (const auto& [id, d] : model.divisions) {
    const Ground g = groundOf(model, wiring, id);
    if (!g.keyed || g.highest < g.lowest) continue;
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
  Wiring wiring(model);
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
    const Ground ground = groundOf(model, wiring, divisionId);
    if (!ground.keyed || ground.highest < ground.lowest) continue;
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
          if (const mp::Pipe* like = ground.nearest(key)) {
            pipe.windSourceCompartmentId = like->windSourceCompartmentId;
            pipe.windOutputCompartmentId = like->windOutputCompartmentId;
            pipe.windRefPressureInches = like->windRefPressureInches;
            pipe.windFlowRandom = like->windFlowRandom;
            // The longer the pipe, the more air it takes.
            const double size = static_cast<double>(std::max(1, like->basePitch64ftHarmonicNum)) / pipe.basePitch64ftHarmonicNum;
            pipe.windMassFlowKgPerSec = like->windMassFlowKgPerSec * std::clamp(size, 0.125, 4.0);
            if (const auto box = model.pipeEnclosure.find(like->pipeId); box != model.pipeEnclosure.end()) {
              const Id b = box->second;
              model.pipeEnclosure[pipe.pipeId] = b;
            }
            if (const auto boxes = model.pipeExtraEnclosures.find(like->pipeId); boxes != model.pipeExtraEnclosures.end()) {
              const auto b = boxes->second;
              model.pipeExtraEnclosures[pipe.pipeId] = b;
            }
            if (const auto trem = model.tremulantPipes.find(like->pipeId); trem != model.tremulantPipes.end()) {
              const TremulantPipeMod t = trem->second;
              model.tremulantPipes[pipe.pipeId] = t;
              pipe.tremDepthRandom = like->tremDepthRandom;
            }
          }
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
