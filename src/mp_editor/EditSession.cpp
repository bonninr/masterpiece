#include "EditSession.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <map>
#include <set>
#include <tuple>

namespace mp::editor {

namespace {

constexpr size_t kSteps = 500;

using E = OrganEdits;

int plus(int a, int b) { return std::clamp(a + b, -100000, 100000); }

// How far a layer may go (OrganEdits).
constexpr int kTopLayer = 999;

}  // namespace

std::string plainName(const std::string& text) {
  std::string out;
  bool gap = false;
  for (const unsigned char c : text) {
    if (std::isspace(c) != 0) {
      gap = !out.empty();
      continue;
    }
    if (gap) out += ' ';
    gap = false;
    out += static_cast<char>(std::tolower(c));
  }
  return out;
}

EditSession::EditSession(std::shared_ptr<const OrganModel> base, OrganEdits edits, std::string folder, Live live)
    : base_(std::move(base)), now_(std::move(edits)), folder_(std::move(folder)), live_(std::move(live)) {
  saved_ = opened_ = now_;
  refresh();
}

void EditSession::refresh() {
  auto look = std::make_shared<OrganModel>(*base_);
  look->packageFolders[kOwnFolderPackage] = folder_;
  notes_.clear();
  applyLook(now_, *look, notes_);
  look_ = std::move(look);
  ++version_;

  pictureAt_.clear();
  textAt_.clear();
  works_.clear();
  stopOfSwitch_.clear();
  knobSwitch_.clear();
  copies_.clear();
  parts_.clear();
  for (const auto& [page, p] : look_->displayPages) {
    for (size_t i = 0; i < p.instances.size(); ++i) pictureAt_[p.instances[i].instanceId] = {page, i};
    for (size_t i = 0; i < p.texts.size(); ++i) textAt_[p.texts[i].textInstanceId] = {page, i};
  }
  for (const auto& [id, sw] : look_->switches) {
    if (sw.dispInstanceId != 0 || !sw.otherDrawings.empty()) copies_[original(id)].push_back(id);
    if (sw.dispInstanceId != 0) {
      auto& w = works_[sw.dispInstanceId];
      w.switchId = id;
      w.on = sw.dispIndexEngaged;
      w.off = sw.dispIndexDisengaged;
    }
    for (const auto& d : sw.otherDrawings) {
      auto& w = works_[d.instanceId];
      w.switchId = id;
      w.on = d.indexEngaged;
      w.off = d.indexDisengaged;
    }
  }
  for (const auto& [id, c] : look_->continuousControls) {
    if (c.imageSetInstanceId != 0) works_[c.imageSetInstanceId].controlId = id;
    for (const Id other : c.otherInstanceIds) works_[other].controlId = id;
  }
  for (const auto& [id, stop] : look_->stops) {
    if (stop.controllingSwitchId == 0) continue;
    const Id knob = original(!isEditId(stop.controllingSwitchId) && live_.knobOf ? live_.knobOf(id) : stop.controllingSwitchId);
    if (knob == 0) continue;
    knobSwitch_[id] = knob;
    const auto [at, fresh] = stopOfSwitch_.emplace(knob, id);
    if (!fresh) at->second = std::min(at->second, id);
  }
}

bool EditSession::change(const std::string& what, const std::function<void(OrganEdits&)>& f, const std::string& merge) {
  OrganEdits before = now_;
  f(now_);
  if (same(now_, before)) {
    now_ = std::move(before);
    return false;
  }
  const std::string key = together_.empty() ? merge : together_;
  if (key.empty() || key != merge_ || undo_.empty()) {
    undo_.push_back({std::move(before), what});
    if (undo_.size() > kSteps) undo_.erase(undo_.begin());
  }
  merge_ = key;
  redo_.clear();
  refresh();
  if (follow && follow(now_)) refresh();
  return true;
}

void EditSession::together(const std::function<void()>& f, const std::string& merge) {
  if (merge.empty()) settle();
  together_ = merge.empty() ? "together" : merge;
  f();
  together_.clear();
  if (merge.empty()) settle();
}

bool EditSession::step(std::vector<Step>& from, std::vector<Step>& to) {
  if (from.empty()) return false;
  // A number once given stays given.
  const int next = now_.next;
  Step last = std::move(from.back());
  from.pop_back();
  to.push_back({std::move(now_), last.what});
  now_ = std::move(last.edits);
  now_.next = std::max(now_.next, next);
  merge_.clear();
  refresh();
  return true;
}

bool EditSession::undo() { return step(undo_, redo_); }
bool EditSession::redo() { return step(redo_, undo_); }

void EditSession::always(const std::function<void(OrganEdits&)>& f) {
  for (auto* e : {&now_, &saved_, &opened_}) f(*e);
  for (auto* steps : {&undo_, &redo_})
    for (auto& s : *steps) f(s.edits);
  refresh();
}

bool EditSession::soundsOther() const {
  const auto stops = [](const OrganEdits& e) {
    auto all = e.stops;
    for (auto& [n, s] : all)
      if (s.base != 0) s.name.reset();
    // One that is only renamed plays as it did.
    std::erase_if(all, [](const auto& one) {
      E::Stop bare;
      bare.base = one.second.base;
      bare.was = one.second.was;
      return bare.base != 0 && one.second == bare;
    });
    return all;
  };
  const auto divisions = [](const OrganEdits& e) {
    auto all = e.divisions;
    for (auto& [n, d] : all) d.name.reset();
    std::erase_if(all, [](const auto& one) { return !one.second.enclosure && !one.second.tremulant; });
    return all;
  };
  // The levels, the tunings, the releases and the recipes are heard on the
  // organ as it is (MasterpieceProcessor::hearEdits).
  const auto ranks = [](const OrganEdits& e) {
    auto all = e.ranks;
    for (auto& [n, r] : all) {
      r.gain.reset();
      r.tuning.reset();
      r.releaseDecay.reset();
      if (!r.recipe.empty()) r.recipe = {{"StopType", ""}};
    }
    return all;
  };
  return stops(now_) != stops(opened_) || ranks(now_) != ranks(opened_) || now_.sources != opened_.sources || divisions(now_) != divisions(opened_);
}

void EditSession::moveTo(const std::string& folder) {
  folder_ = folder;
  refresh();
}

// ------------------------------------------------------------ what is there

const ImageSetInstance* EditSession::picture(Id instance, Id* page) const {
  const auto it = pictureAt_.find(instance);
  if (it == pictureAt_.end()) return nullptr;
  if (page != nullptr) *page = it->second.first;
  return &look_->displayPages.at(it->second.first).instances[it->second.second];
}

const TextInstance* EditSession::text(Id id, Id* page) const {
  const auto it = textAt_.find(id);
  if (it == textAt_.end()) return nullptr;
  if (page != nullptr) *page = it->second.first;
  return &look_->displayPages.at(it->second.first).texts[it->second.second];
}

Id EditSession::switchOf(Id instance) const {
  const auto it = works_.find(instance);
  return it != works_.end() ? it->second.switchId : 0;
}

Id EditSession::controlOf(Id instance) const {
  const auto it = works_.find(instance);
  return it != works_.end() ? it->second.controlId : 0;
}

Id EditSession::stopOf(Id instance) const {
  const Id sw = switchOf(instance);
  const auto it = stopOfSwitch_.find(original(sw));
  return sw != 0 && it != stopOfSwitch_.end() ? it->second : 0;
}

std::pair<int, int> EditSession::framesOf(Id instance) const {
  const auto it = works_.find(instance);
  return it != works_.end() ? std::pair<int, int>(it->second.on, it->second.off) : std::pair<int, int>(0, 0);
}

std::vector<Id> EditSession::knobsOf(Id stop) const {
  std::vector<Id> out;
  const auto knob = knobSwitch_.find(stop);
  if (knob == knobSwitch_.end()) return out;
  const auto copies = copies_.find(knob->second);
  if (copies == copies_.end()) return out;
  for (const Id id : copies->second) {
    const auto& sw = look_->switches.at(id);
    if (pictureAt_.count(sw.dispInstanceId) != 0) out.push_back(sw.dispInstanceId);
    for (const auto& d : sw.otherDrawings)
      if (pictureAt_.count(d.instanceId) != 0) out.push_back(d.instanceId);
  }
  return out;
}

bool EditSession::plays(Id stop) const {
  if (stop == 0) return false;
  OrganEdits with = now_;
  return !ranksOf(stop, with).empty();
}

bool EditSession::writesName(const TextInstance& t, const std::string& name) const {
  return !name.empty() && plainName(t.text) == plainName(name);
}

std::vector<Id> EditSession::textsOf(Id instance) const {
  std::vector<Id> out;
  Id page = 0;
  if (picture(instance, &page) == nullptr) return out;
  const auto works = works_.find(instance);
  const auto at = works != works_.end() && live_.box ? live_.box({Thing::Kind::Picture, instance}) : std::nullopt;
  std::vector<std::string> names;
  if (at) {
    if (const Id stop = stopOf(instance); stop != 0) names.push_back(look_->stops.at(stop).name);
    if (const auto sw = look_->switches.find(works->second.switchId); sw != look_->switches.end()) names.push_back(sw->second.name);
    if (const auto c = look_->continuousControls.find(works->second.controlId); c != look_->continuousControls.end()) names.push_back(c->second.name);
  }
  for (const auto& t : look_->displayPages.at(page).texts) {
    if (t.attachedInstanceId != 0) {
      if (t.attachedInstanceId == instance) out.push_back(t.textInstanceId);
      if (t.posRelativeToInstance) continue;
      if (t.attachedInstanceId == instance) continue;
    }
    if (!at) continue;
    const auto box = live_.box({Thing::Kind::Text, t.textInstanceId});
    if (!box) continue;
    const int x = box->x + box->width / 2, y = box->y + box->height / 2;
    const Box near{at->x - at->width / 2, at->y - at->height, at->width * 2, at->height * 3};
    const bool named = std::any_of(names.begin(), names.end(), [&](const std::string& n) { return writesName(t, n); });
    if (at->holds(x, y) || (named && near.holds(x, y))) out.push_back(t.textInstanceId);
  }
  return out;
}

std::string EditSession::nameOf(Id instance) const {
  if (const auto stop = look_->stops.find(stopOf(instance)); stop != look_->stops.end()) return stop->second.name;
  if (const auto sw = look_->switches.find(switchOf(instance)); sw != look_->switches.end()) return sw->second.name;
  if (const auto c = look_->continuousControls.find(controlOf(instance)); c != look_->continuousControls.end()) return c->second.name;
  return {};
}

std::vector<EditSession::Picture> EditSession::pictures(Id instance) const {
  enum class Kind { Switch, Control, Plain, Key };
  const auto works = [&](Id id) -> const Works& {
    static const Works none;
    const auto it = works_.find(id);
    return it != works_.end() ? it->second : none;
  };
  const auto kindOf = [&](Id id) {
    const Works& w = works(id);
    if (w.switchId != 0) return look_->keyboardKeys.count(w.switchId) != 0 && stopOf(id) == 0 ? Kind::Key : Kind::Switch;
    return w.controlId != 0 ? Kind::Control : Kind::Plain;
  };
  const Kind kind = instance != 0 ? kindOf(instance) : Kind::Plain;
  std::map<std::tuple<Id, int, int>, Picture> all;
  for (const auto& [id, page] : look_->displayPages)
    for (const auto& in : page.instances) {
      if (kindOf(in.instanceId) != kind || look_->imageSets.count(in.imageSetId) == 0) continue;
      // One the library made bears a name, and is made anew for another.
      if (const auto own = now_.images.find(editNumber(EditKind::Image, in.imageSetId)); own != now_.images.end() && !own->second.library.empty()) continue;
      const Works& w = works(in.instanceId);
      auto& p = all[{in.imageSetId, kind == Kind::Switch ? w.on : 0, kind == Kind::Switch ? w.off : 0}];
      if (p.used++ == 0 || in.instanceId < p.like) p.like = in.instanceId;
    }
  std::vector<Picture> out;
  for (auto& [key, p] : all) {
    std::tie(p.image, p.on, p.off) = key;
    out.push_back(p);
  }
  std::stable_sort(out.begin(), out.end(), [](const Picture& a, const Picture& b) { return a.used > b.used; });
  return out;
}

Live::Keys EditSession::keysOf(Id division) const {
  if (live_.divisions)
    for (const auto& k : live_.divisions())
      if (k.division == division) return k;
  return {division};
}

const std::vector<EditSession::Part>& EditSession::parts(Id stop) const {
  const auto [at, fresh] = parts_.try_emplace(stop);
  auto& out = at->second;
  if (!fresh) return out;
  const auto it = look_->stops.find(stop);
  if (it == look_->stops.end()) return out;
  OrganEdits with = now_;
  const auto keys = keysOf(it->second.divisionId);
  for (const auto& r : ranksOf(stop, with)) {
    Part p;
    p.made = r.rank.added ? with.ranks[r.rank.n] : copyOfRank(r.rank.n);
    if (const auto had = base_->ranks.find(p.made.rank); p.made.recipe.empty() && p.made.source == 0 && had != base_->ranks.end()) p.made.recipe = had->second.recipe;
    p.rank = r.rank;
    p.name = !p.made.name.empty() ? p.made.name : !p.made.recipe.empty() ? recipeName(p.made.recipe) : p.made.rankName;
    if (const auto from = with.sources.find(p.made.source); from != with.sources.end()) p.source = from->second;
    p.firstKey = r.firstKey.value_or(keys.lowest);
    p.keys = r.keys.value_or(keys.count);
    p.shift = r.shift.value_or(0);
    out.push_back(std::move(p));
  }
  return out;
}

bool EditSession::isLoaded(Id stop) const {
  const int n = editNumber(EditKind::Stop, stop);
  // Its ranks, a copy by what it is a copy of; none when `e` says nothing of
  // them.
  const auto ranks = [&](const OrganEdits& e) {
    std::optional<std::vector<Id>> out;
    for (const auto& [k, s] : e.stops) {
      if (n != 0 ? k != n : s.base != stop || s.ranks.empty()) continue;
      out.emplace();
      for (const auto& r : s.ranks) {
        const auto made = r.rank.added ? e.ranks.find(r.rank.n) : e.ranks.end();
        const bool copy = made != e.ranks.end() && made->second.source == 0 && made->second.rank != 0;
        out->push_back(copy ? made->second.rank : r.rank.added ? editId(EditKind::Rank, r.rank.n) : r.rank.n);
      }
    }
    return out;
  };
  auto now = ranks(now_), was = ranks(opened_);
  if (n != 0) return now == was;
  const auto had = base_->stops.find(stop);
  if (now == was || had == base_->stops.end()) return true;
  std::vector<Id> own;
  for (const auto& r : had->second.ranks)
    if (!r.isActionNoise() && r.rankId != 0) own.push_back(r.rankId);
  if (own.empty() && live_.ranksOf)
    for (const auto& r : live_.ranksOf(stop)) own.push_back(r.rankId);
  return now.value_or(own) == was.value_or(own);
}

std::vector<OrganEdits::StopRank> EditSession::ranksOf(Id stop, OrganEdits& into) const {
  std::vector<E::StopRank> out;
  if (const int n = editNumber(EditKind::Stop, stop); n != 0) {
    if (const auto s = now_.stops.find(n); s != now_.stops.end()) out = s->second.ranks;
    return out;
  }
  for (const auto& [n, s] : now_.stops)
    if (s.base == stop && !s.ranks.empty()) return s.ranks;
  const auto had = base_->stops.find(stop);
  if (had == base_->stops.end()) return out;
  const auto entry = [](EditRef rank, const StopRankEntry& r) {
    E::StopRank one;
    one.rank = rank;
    one.firstKey = std::clamp(r.firstMappedDivisionNote, 0, 127);
    one.keys = std::clamp(r.numMappedNotes, 1, 128);
    if (r.midiIncrement != 0) one.shift = std::clamp(r.midiIncrement, -127, 127);
    return one;
  };
  for (const auto& r : had->second.ranks)
    if (!r.isActionNoise() && r.rankId != 0 && out.size() < E::kMostRanks) out.push_back(entry(EditRef::of(r.rankId), r));
  if (!out.empty() || !live_.ranksOf) return out;
  for (const auto& r : live_.ranksOf(stop)) {
    if (out.size() == E::kMostRanks) break;
    const int n = into.take();
    into.ranks[n] = copyOfRank(r.rankId);
    out.push_back(entry(EditRef::own(n), r));
  }
  return out;
}

OrganEdits::Rank EditSession::copyOfRank(Id rank) const {
  E::Rank out;
  out.rank = rank;
  if (const auto had = base_->ranks.find(rank); had != base_->ranks.end()) out.rankName = had->second.name;
  return out;
}

// ------------------------------------------------------- where an edit goes

OrganEdits::Element& EditSession::elementIn(OrganEdits& e, Id instance) const {
  if (const int n = editNumber(EditKind::Element, instance); n != 0) return e.elements[n];
  return E::changeOf(e.elements, instance, e.next);
}

OrganEdits::Label& EditSession::labelIn(OrganEdits& e, Id text) const {
  if (const int n = editNumber(EditKind::Label, text); n != 0) return e.labels[n];
  return E::changeOf(e.labels, text, e.next);
}

OrganEdits::Stop& EditSession::stopIn(OrganEdits& e, Id stop) const {
  if (const int n = editNumber(EditKind::Stop, stop); n != 0) return e.stops[n];
  auto& s = E::changeOf(e.stops, stop, e.next);
  if (s.was.empty())
    if (const auto it = base_->stops.find(stop); it != base_->stops.end()) s.was = it->second.name;
  return s;
}

bool EditSession::element(Id instance, const std::string& what, const std::function<void(OrganEdits::Element&)>& f, const std::string& merge) {
  if (picture(instance) == nullptr) return false;
  return change(what, [&](OrganEdits& e) { f(elementIn(e, instance)); }, merge);
}

bool EditSession::label(Id id, const std::string& what, const std::function<void(OrganEdits::Label&)>& f, const std::string& merge) {
  if (text(id) == nullptr) return false;
  return change(what, [&](OrganEdits& e) { f(labelIn(e, id)); }, merge);
}

bool EditSession::stop(Id stop, const std::string& what, const std::function<void(OrganEdits::Stop&)>& f, const std::string& merge) {
  if (look_->stops.count(stop) == 0) return false;
  return change(what, [&](OrganEdits& e) { f(stopIn(e, stop)); }, merge);
}

// ------------------------------------------------------------------- places

void EditSession::moveIn(OrganEdits& e, const Way& way, int layout) const {
  switch (way.thing.kind) {
    case Thing::Kind::Picture: {
      const auto* in = picture(way.thing.id);
      if (in == nullptr) return;
      const int l = in->hasLayout(layout) ? layout : 0;
      auto& at = elementIn(e, way.thing.id).at[static_cast<size_t>(l)];
      at.x = plus(in->leftFor(l), way.x);
      at.y = plus(in->topFor(l), way.y);
      break;
    }
    case Thing::Kind::Text: {
      const auto* t = text(way.thing.id);
      if (t == nullptr) return;
      const int l = t->hasLayout(layout) ? layout : 0;
      auto& at = labelIn(e, way.thing.id).at[static_cast<size_t>(l)];
      at.x = plus(t->xFor(l), way.x);
      at.y = plus(t->yFor(l), way.y);
      break;
    }
    case Thing::Kind::Keyboard: {
      const auto it = look_->keyboards.find(way.thing.id);
      if (it == look_->keyboards.end()) return;
      const Keyboard& kb = it->second;
      const int l = layout >= 0 && layout <= 3 ? layout : 0;
      if (kb.keyImageSetFor(l) != 0) {
        // Two of them may be drawn in one place: the player's and the organ's.
        for (const auto& [id, other] : look_->keyboards)
          if (other.keyImageSetFor(l) == kb.keyImageSetFor(l) && other.displayPageId == kb.displayPageId && other.dispLeftFor(l) == kb.dispLeftFor(l) &&
              other.dispTopFor(l) == kb.dispTopFor(l)) {
            auto& at = E::changeOf(e.keyboards, id, e.next).at[static_cast<size_t>(l)];
            at.x = plus(kb.dispLeftFor(l), way.x);
            at.y = plus(kb.dispTopFor(l), way.y);
          }
        return;
      }
      for (const auto& [sw, key] : look_->keyboardKeys) {
        const auto s = look_->switches.find(sw);
        if (key.keyboardId == way.thing.id && s != look_->switches.end() && s->second.dispInstanceId != 0)
          moveIn(e, {{Thing::Kind::Picture, s->second.dispInstanceId}, way.x, way.y}, layout);
      }
      break;
    }
  }
}

bool EditSession::move(const std::vector<Way>& ways, int layout, const std::string& merge) {
  std::vector<Way> all;
  std::set<Thing> named;
  for (const auto& w : ways) named.insert(w.thing);
  for (const auto& w : ways) {
    if (w.thing.kind == Thing::Kind::Text) {
      // It goes with its picture.
      const auto* t = text(w.thing.id);
      if (t != nullptr && t->posRelativeToInstance && named.count({Thing::Kind::Picture, t->attachedInstanceId}) != 0) continue;
    }
    if (w.x != 0 || w.y != 0) all.push_back(w);
    if (w.thing.kind != Thing::Kind::Picture) continue;
    for (const Id id : textsOf(w.thing.id)) {
      const auto* t = text(id);
      if (t->posRelativeToInstance && t->attachedInstanceId == w.thing.id) continue;
      if (named.insert({Thing::Kind::Text, id}).second && (w.x != 0 || w.y != 0)) all.push_back({{Thing::Kind::Text, id}, w.x, w.y});
    }
  }
  if (all.empty()) return false;
  return change("Move", [&](OrganEdits& e) {
    for (const auto& w : all) moveIn(e, w, layout);
  }, merge);
}

bool EditSession::place(Thing thing, std::optional<int> x, std::optional<int> y, std::optional<int> width, std::optional<int> height, int layout,
                        const std::string& merge) {
  const auto put = [&](OrganEdits::Spot& at, int left, int top) {
    if (x) at.x = std::clamp(*x - left, -100000, 100000);
    if (y) at.y = std::clamp(*y - top, -100000, 100000);
    if (width) at.width = std::clamp(*width, 1, 100000);
    if (height) at.height = std::clamp(*height, 1, 100000);
  };
  const std::string what = width || height ? "Resize" : "Move";
  if (thing.kind == Thing::Kind::Picture) {
    const auto* in = picture(thing.id);
    if (in == nullptr) return false;
    const auto l = static_cast<size_t>(in->hasLayout(layout) ? layout : 0);
    return change(what, [&](OrganEdits& e) { put(elementIn(e, thing.id).at[l], 0, 0); }, merge);
  }
  if (thing.kind == Thing::Kind::Text) {
    const auto* t = text(thing.id);
    if (t == nullptr) return false;
    const auto l = static_cast<size_t>(t->hasLayout(layout) ? layout : 0);
    const auto* in = t->posRelativeToInstance ? picture(t->attachedInstanceId) : nullptr;
    const int left = in != nullptr ? in->leftFor(layout) : 0, top = in != nullptr ? in->topFor(layout) : 0;
    return change(what, [&](OrganEdits& e) { put(labelIn(e, thing.id).at[l], left, top); }, merge);
  }
  const auto kb = look_->keyboards.find(thing.id);
  if (kb == look_->keyboards.end() || !x || !y) return false;
  const auto box = live_.box ? live_.box(thing) : std::nullopt;
  const int left = box ? box->x : kb->second.dispLeftFor(layout), top = box ? box->y : kb->second.dispTopFor(layout);
  return move({{thing, *x - left, *y - top}}, layout, merge);
}

bool EditSession::layer(const std::vector<Thing>& things, bool front) {
  return change(front ? "To front" : "To back", [&](OrganEdits& e) {
    for (const auto& thing : things) {
      Id page = 0;
      const auto* in = thing.kind == Thing::Kind::Picture ? picture(thing.id, &page) : nullptr;
      if (in == nullptr) continue;
      const auto& all = look_->displayPages.at(page).instances;
      if (front) {
        int top = INT_MIN;
        for (const auto& other : all)
          if (other.instanceId != in->instanceId) top = std::max(top, other.layer);
        if (in->layer <= top) elementIn(e, thing.id).layer = std::min(kTopLayer, top + 1);
        continue;
      }
      // Down to the wood: above the lowest layer, or in it when it is drawn
      // after all that is there.
      int low = INT_MAX;
      for (const auto& other : all)
        if (other.instanceId != in->instanceId) low = std::min(low, other.layer);
      if (low == INT_MAX || in->layer <= low) continue;
      bool last = true;
      for (const auto& other : all)
        if (other.layer == low && &other > in) last = false;
      if (!last && in->layer == low + 1) continue;
      elementIn(e, thing.id).layer = std::max(0, last ? low : low + 1);
    }
  });
}

bool EditSession::toPage(const std::vector<Thing>& things, Id page) {
  if (look_->displayPages.count(page) == 0) return false;
  const EditRef to = refOf(EditKind::Page, page);
  return change("To page", [&](OrganEdits& e) {
    for (const auto& thing : things) {
      if (thing.kind == Thing::Kind::Text && text(thing.id) != nullptr) labelIn(e, thing.id).page = to;
      if (thing.kind == Thing::Kind::Keyboard && look_->keyboards.count(thing.id) != 0) E::changeOf(e.keyboards, thing.id, e.next).page = to;
      if (thing.kind != Thing::Kind::Picture || picture(thing.id) == nullptr) continue;
      elementIn(e, thing.id).page = to;
      for (const Id t : textsOf(thing.id)) labelIn(e, t).page = to;
    }
  });
}

// ------------------------------------------------------- copying and taking away

int EditSession::copyText(OrganEdits& e, const TextInstance& t, EditRef page, EditRef element, int dx, int dy) const {
  E::Label l;
  l.page = page;
  l.text = t.text;
  const auto* in = picture(t.attachedInstanceId);
  for (int i = 0; i < 4; ++i) {
    if (i != 0 && !t.hasLayout(i)) continue;
    auto& at = l.at[static_cast<size_t>(i)];
    int x = t.xFor(i), y = t.yFor(i);
    if (t.posRelativeToInstance && in != nullptr) {
      if (!element) {
        x += in->leftFor(i) + dx;
        y += in->topFor(i) + dy;
      }
    } else {
      x += dx;
      y += dy;
    }
    at.x = x;
    at.y = y;
    if (t.boxWidthFor(i) > 0) at.width = t.boxWidthFor(i);
    if (t.boxHeightFor(i) > 0) at.height = t.boxHeightFor(i);
  }
  if (t.posRelativeToInstance && in != nullptr) l.element = element;
  TextStyle s;
  if (const auto had = look_->textStyles.find(t.styleId); had != look_->textStyles.end()) s = had->second;
  const std::string& face = !s.faceWindows.empty() ? s.faceWindows : !s.faceLinux.empty() ? s.faceLinux : s.faceMac;
  l.font = face.empty() ? "Arial" : face;
  l.size = std::clamp(s.sizePx > 0 ? s.sizePx : 10, 1, 999);
  l.bold = s.weightCode >= 3;
  l.italic = s.italic;
  l.colour = (std::clamp(s.red, 0, 255) << 16) | (std::clamp(s.green, 0, 255) << 8) | std::clamp(s.blue, 0, 255);
  l.across = s.hAlignCode == 1 || s.hAlignCode == 2 ? s.hAlignCode : 3;
  l.down = s.vAlignCode == 1 || s.vAlignCode == 2 ? s.vAlignCode : 3;
  const int n = e.take();
  e.labels[n] = std::move(l);
  return n;
}

OrganEdits::Element EditSession::copyOf(const ImageSetInstance& in, EditRef page, int dx, int dy) const {
  E::Element el;
  el.page = page;
  el.image = refOf(EditKind::Image, in.imageSetId);
  el.layer = std::clamp(in.layer, 0, kTopLayer);
  if (in.tiles()) el.tiled = true;
  for (int i = 0; i < 4; ++i) {
    if (i != 0 && !in.hasLayout(i)) continue;
    auto& at = el.at[static_cast<size_t>(i)];
    at.x = plus(in.leftFor(i), dx);
    at.y = plus(in.topFor(i), dy);
    if (in.tilesFor(i)) {
      at.width = in.tileRightFor(i) - in.leftFor(i);
      at.height = in.tileBottomFor(i) - in.topFor(i);
    } else if (in.widthFor(i) > 0 && in.heightFor(i) > 0) {
      at.width = in.widthFor(i);
      at.height = in.heightFor(i);
    }
    if (i != 0 && in.imageSetFor(i) != in.imageSetId) at.image = refOf(EditKind::Image, in.imageSetFor(i));
  }
  return el;
}

std::vector<Thing> EditSession::clone(const std::vector<Thing>& things, int dx, int dy, bool sameStop) {
  std::vector<Thing> made;
  std::set<Id> written;
  change("Duplicate", [&](OrganEdits& e) {
    for (const auto& thing : things) {
      Id page = 0;
      const auto* in = thing.kind == Thing::Kind::Picture ? picture(thing.id, &page) : nullptr;
      if (in == nullptr) continue;
      const int n = e.take();
      auto el = copyOf(*in, refOf(EditKind::Page, page), dx, dy);
      if (const auto w = works_.find(in->instanceId); w != works_.end()) {
        if (w->second.on > 0) el.frameOn = w->second.on;
        if (w->second.off > 0) el.frameOff = w->second.off;
        el.controlId = w->second.controlId;
        const Id stop = stopOf(in->instanceId);
        if (!sameStop && plays(stop)) {
          E::Stop s;
          const Stop& like = look_->stops.at(stop);
          s.name = like.name;
          s.division = like.divisionId;
          s.ranks = ranksOf(stop, e);
          const int number = e.take();
          e.stops[number] = std::move(s);
          el.stop = EditRef::own(number);
        } else if (const int own = editNumber(EditKind::StopSwitch, w->second.switchId); own != 0) {
          el.stop = EditRef::own(own);
        } else {
          el.switchId = w->second.switchId;
        }
      }
      if (!el.stop && el.switchId == 0 && in->defaultImageIndex > 1) el.frameOff = in->defaultImageIndex;
      e.elements[n] = el;
      made.push_back({Thing::Kind::Picture, editId(EditKind::Element, n)});
      for (const Id t : textsOf(in->instanceId)) {
        written.insert(t);
        copyText(e, *text(t), el.page, EditRef::own(n), dx, dy);
      }
    }
    // The texts by themselves, but for those that came with a picture.
    for (const auto& thing : things) {
      Id page = 0;
      const auto* t = thing.kind == Thing::Kind::Text ? text(thing.id, &page) : nullptr;
      if (t == nullptr || !written.insert(thing.id).second) continue;
      made.push_back({Thing::Kind::Text, editId(EditKind::Label, copyText(e, *t, refOf(EditKind::Page, page), {}, dx, dy))});
    }
  });
  return made;
}

bool EditSession::dress(const std::vector<Id>& instances, const std::function<std::optional<Dress>(OrganEdits&, Id)>& as, int layout, const std::string& merge) {
  return change("Picture", [&](OrganEdits& e) {
    for (const Id id : instances) {
      Id page = 0;
      const auto* in = picture(id, &page);
      const auto d = in != nullptr ? as(e, id) : std::nullopt;
      if (!d) continue;
      const auto at = live_.box ? live_.box({Thing::Kind::Picture, id}) : std::nullopt;
      const int l = in->hasLayout(layout) ? layout : 0;
      const Box now = at ? *at : Box{in->leftFor(l), in->topFor(l), in->widthFor(l), in->heightFor(l)};
      const int x = now.x + now.width / 2 - d->touch.x - d->touch.width / 2, y = now.y + now.height / 2 - d->touch.y - d->touch.height / 2;
      const std::string name = nameOf(id);
      std::vector<Id> written;
      for (const Id t : textsOf(id))
        if (writesName(*text(t), name)) written.push_back(t);
      auto& el = elementIn(e, id);
      el.image = d->image;
      el.frameOn = d->on > 0 ? std::optional<int>(d->on) : std::nullopt;
      el.frameOff = d->off > 0 ? std::optional<int>(d->off) : std::nullopt;
      if (d->tiled) el.tiled = d->tiled;
      auto& spot = el.at[static_cast<size_t>(l)];
      spot.x = x;
      spot.y = y;
      if (d->whole.width > 0 && d->whole.height > 0) {
        spot.width = d->whole.width;
        spot.height = d->whole.height;
      }
      if (d->lettered) {
        for (const Id t : written)
          if (const int n = editNumber(EditKind::Label, t); n != 0) e.labels.erase(n);
          else labelIn(e, t).hidden = true;
      } else if (const auto* like = picture(d->like); like != nullptr && written.empty() && !name.empty()) {
        for (const Id t : textsOf(d->like))
          if (writesName(*text(t), nameOf(d->like))) {
            e.labels[copyText(e, *text(t), refOf(EditKind::Page, page), refOf(EditKind::Element, id), x - like->leftFor(l), y - like->topFor(l))].text = name;
            break;
          }
      }
    }
    sweep(e);
  }, merge);
}

OrganEdits::Stop& EditSession::ranksIn(OrganEdits& e, Id stop) const {
  auto ranks = ranksOf(stop, e);
  auto& s = stopIn(e, stop);
  if (s.ranks.empty()) s.ranks = std::move(ranks);
  return s;
}

bool EditSession::keys(Id stop, size_t part, const std::string& what, const std::function<void(OrganEdits::StopRank&)>& f, const std::string& merge) {
  if (look_->stops.count(stop) == 0) return false;
  return change(what, [&](OrganEdits& e) {
    if (auto& s = ranksIn(e, stop); part < s.ranks.size()) f(s.ranks[part]);
  }, merge);
}

OrganEdits::Rank* EditSession::rankIn(OrganEdits& e, Id stop, size_t part) const {
  if (look_->stops.count(stop) == 0) return nullptr;
  auto& s = ranksIn(e, stop);
  if (part >= s.ranks.size()) return nullptr;
  auto& r = s.ranks[part].rank;
  int users = 0;
  if (r.added)
    for (const auto& [n, other] : e.stops) users += static_cast<int>(std::count_if(other.ranks.begin(), other.ranks.end(), [&](const E::StopRank& o) { return o.rank == r; }));
  if (users != 1) {
    E::Rank rank = r.added ? e.ranks[r.n] : copyOfRank(r.n);
    const int n = e.take();
    e.ranks[n] = std::move(rank);
    r = EditRef::own(n);
  }
  return &e.ranks[r.n];
}

bool EditSession::sound(const Ranks& ranks, const std::string& what, const std::function<void(OrganEdits::Rank&)>& f, const std::string& merge) {
  return change(what, [&](OrganEdits& e) {
    for (const auto& [stop, part] : ranks) {
      auto* rank = rankIn(e, stop, part);
      if (rank == nullptr) continue;
      // One without recordings, with what it is made from to change.
      const auto had = rank->source == 0 ? base_->ranks.find(rank->rank) : base_->ranks.end();
      if (had != base_->ranks.end() && rank->recipe.empty()) rank->recipe = had->second.recipe;
      f(*rank);
      if (had != base_->ranks.end() && rank->recipe == had->second.recipe) rank->recipe.clear();
    }
  }, merge);
}

OrganEdits::StopRank EditSession::made(OrganEdits& e, const NewStop::Part& part) {
  E::StopRank r;
  if (part.rank != 0) {
    r.rank = EditRef::of(part.rank);
  } else {
    const int number = e.take();
    auto& rank = e.ranks[number] = part.made;
    if (!part.source.name.empty()) rank.source = source(e, part.source.name, part.source.organId, part.source.file);
    r.rank = EditRef::own(number);
  }
  r.firstKey = part.firstKey;
  r.keys = part.keys;
  r.shift = part.shift;
  return r;
}

bool EditSession::addPart(Id stop, const NewStop::Part& part) {
  if (look_->stops.count(stop) == 0) return false;
  return change("Add rank", [&](OrganEdits& e) {
    if (auto& s = ranksIn(e, stop); s.ranks.size() < E::kMostRanks) s.ranks.push_back(made(e, part));
  });
}

bool EditSession::setParts(Id stop, const std::vector<NewStop::Part>& parts) {
  if (look_->stops.count(stop) == 0 || parts.empty()) return false;
  return change("Choose stop", [&](OrganEdits& e) {
    std::vector<OrganEdits::StopRank> ranks;
    for (const auto& part : parts)
      if (ranks.size() < E::kMostRanks) ranks.push_back(made(e, part));
    stopIn(e, stop).ranks = std::move(ranks);
    sweep(e);
  });
}

bool EditSession::dropPart(Id stop, size_t part) {
  // Without ranks it would have those of the organ again.
  if (const auto all = parts(stop); part >= all.size() || all.size() < 2) return false;
  return change("Delete rank", [&](OrganEdits& e) {
    auto& s = ranksIn(e, stop);
    s.ranks.erase(s.ranks.begin() + static_cast<std::ptrdiff_t>(part));
    sweep(e);
  });
}

void EditSession::sweep(OrganEdits& e) {
  std::set<int> images;
  for (const auto& [n, el] : e.elements) {
    if (el.image.added) images.insert(el.image.n);
    for (const auto& at : el.at)
      if (at.image.added) images.insert(at.image.n);
  }
  // A picture of the player's own stays in the file, to be used again.
  std::erase_if(e.images, [&](const auto& one) { return !one.second.library.empty() && images.count(one.first) == 0; });
  std::set<int> ranks, sources;
  for (const auto& [n, s] : e.stops)
    for (const auto& r : s.ranks)
      if (r.rank.added) ranks.insert(r.rank.n);
  std::erase_if(e.ranks, [&](const auto& one) { return ranks.count(one.first) == 0; });
  for (const auto& [n, r] : e.ranks) sources.insert(r.source);
  std::erase_if(e.sources, [&](const auto& one) { return sources.count(one.first) == 0; });
}

void EditSession::dropStop(OrganEdits& e, Id stop) const {
  if (const int n = editNumber(EditKind::Stop, stop); n != 0)
    e.stops.erase(n);
  else
    stopIn(e, stop).hidden = true;
  sweep(e);
}

bool EditSession::remove(const std::vector<Thing>& things) {
  std::set<Id> gone;
  for (const auto& thing : things)
    if (thing.kind == Thing::Kind::Picture) gone.insert(thing.id);
  const auto takePicture = [this](OrganEdits& e, Id id) {
    if (const int n = editNumber(EditKind::Element, id); n != 0)
      e.elements.erase(n);
    else
      elementIn(e, id).hidden = true;
  };
  const auto takeText = [this](OrganEdits& e, Id id) {
    if (const int n = editNumber(EditKind::Label, id); n != 0)
      e.labels.erase(n);
    else
      labelIn(e, id).hidden = true;
  };
  return change("Delete", [&](OrganEdits& e) {
    for (const auto& thing : things) {
      if (thing.kind == Thing::Kind::Text) {
        if (text(thing.id) != nullptr) takeText(e, thing.id);
      } else if (thing.kind == Thing::Kind::Keyboard) {
        const auto kb = look_->keyboards.find(thing.id);
        if (kb == look_->keyboards.end()) continue;
        if (kb->second.keyImageSetId != 0) E::changeOf(e.keyboards, thing.id, e.next).hidden = true;
        for (const auto& [sw, key] : look_->keyboardKeys)
          if (const auto s = look_->switches.find(sw); key.keyboardId == thing.id && s != look_->switches.end() && picture(s->second.dispInstanceId) != nullptr)
            takePicture(e, s->second.dispInstanceId);
      } else if (picture(thing.id) != nullptr) {
        for (const Id t : textsOf(thing.id)) takeText(e, t);
        if (const Id stop = stopOf(thing.id); stop != 0) {
          const auto knobs = knobsOf(stop);
          if (std::all_of(knobs.begin(), knobs.end(), [&](Id k) { return gone.count(k) != 0; })) dropStop(e, stop);
        }
        takePicture(e, thing.id);
      }
    }
    sweep(e);
  });
}

// -------------------------------------------------------------------- names

bool EditSession::renameStop(Id stop, const std::string& name, const std::string& merge) {
  const auto it = look_->stops.find(stop);
  if (it == look_->stops.end()) return false;
  return change("Rename", [&](OrganEdits& e) {
    stopIn(e, stop).name = name;
    for (const Id knob : knobsOf(stop))
      for (const Id t : textsOf(knob))
        if (writesName(*text(t), it->second.name)) labelIn(e, t).text = name;
  }, merge);
}

bool EditSession::renameSwitch(Id sw, const std::string& name, const std::string& merge) {
  const auto it = look_->switches.find(sw);
  if (it == look_->switches.end() || isEditId(sw)) return false;
  return change("Rename", [&](OrganEdits& e) {
    E::changeOf(e.switches, sw, e.next).name = name;
    std::vector<Id> knobs{it->second.dispInstanceId};
    for (const auto& d : it->second.otherDrawings) knobs.push_back(d.instanceId);
    for (const Id knob : knobs)
      for (const Id t : textsOf(knob))
        if (writesName(*text(t), it->second.name)) labelIn(e, t).text = name;
  }, merge);
}

bool EditSession::renameControl(Id control, const std::string& name, const std::string& merge) {
  const auto it = look_->continuousControls.find(control);
  if (it == look_->continuousControls.end()) return false;
  return change("Rename", [&](OrganEdits& e) {
    E::changeOf(e.controls, control, e.next).name = name;
    std::vector<Id> knobs{it->second.imageSetInstanceId};
    knobs.insert(knobs.end(), it->second.otherInstanceIds.begin(), it->second.otherInstanceIds.end());
    for (const Id knob : knobs)
      for (const Id t : textsOf(knob))
        if (writesName(*text(t), it->second.name)) labelIn(e, t).text = name;
  }, merge);
}

bool EditSession::renameDivision(Id division, const std::string& name, const std::string& merge) {
  if (look_->divisions.count(division) == 0) return false;
  return change("Rename", [&](OrganEdits& e) {
    renameTexts(e, look_->divisions.at(division).name, name);
    E::changeOf(e.divisions, division, e.next).name = name;
  }, merge);
}

bool EditSession::renameOrgan(const std::string& name, const std::string& merge) {
  return change("Rename", [&](OrganEdits& e) {
    renameTexts(e, look_->organName, name);
    e.name = name;
  }, merge);
}

void EditSession::renameTexts(OrganEdits& e, const std::string& was, const std::string& name) const {
  const auto old = plainName(was);
  if (old.empty()) return;
  for (const auto& [id, page] : look_->displayPages)
    for (const auto& t : page.texts)
      if (plainName(t.text) == old) labelIn(e, t.textInstanceId).text = name;
}

bool EditSession::toDivision(Id stop, Id division) {
  const auto it = look_->stops.find(stop);
  if (it == look_->stops.end() || it->second.divisionId == division || look_->divisions.count(division) == 0) return false;
  return change("Division", [&](OrganEdits& e) {
    // Through pallets it speaks for the keys of its own division alone: the
    // ranks are named for the others.
    auto ranks = ranksOf(stop, e);
    auto& s = stopIn(e, stop);
    s.division = division;
    const auto had = base_->stops.find(stop);
    const bool named = had != base_->stops.end() &&
                       std::any_of(had->second.ranks.begin(), had->second.ranks.end(), [](const StopRankEntry& r) { return !r.isActionNoise(); });
    if (s.base != 0 && s.ranks.empty() && !named) s.ranks = std::move(ranks);
    if (s.base != 0 && had != base_->stops.end() && had->second.divisionId == division) s.division = 0;
  });
}

// -------------------------------------------------------------------- pages

std::vector<Id> EditSession::pages() const {
  std::vector<Id> out;
  for (const auto& [id, page] : look_->displayPages) out.push_back(id);
  const auto place = [&](Id id) {
    const int order = look_->displayPages.at(id).order;
    return std::make_pair(order > 0 ? order : INT_MAX, id);
  };
  std::sort(out.begin(), out.end(), [&](Id a, Id b) { return place(a) < place(b); });
  return out;
}

Id EditSession::addPage(const std::string& name, int width, int height, const std::vector<Id>& backdrops) {
  Id made = 0;
  change("New page", [&](OrganEdits& e) {
    const int n = e.take();
    E::Page p;
    p.name = name;
    if (width > 0 && height > 0) {
      p.width = std::min(width, 100000);
      p.height = std::min(height, 100000);
    }
    e.pages[n] = std::move(p);
    made = editId(EditKind::Page, n);
    for (const Id id : backdrops)
      if (const auto* in = picture(id); in != nullptr) e.elements[e.take()] = copyOf(*in, EditRef::own(n), 0, 0);
  });
  return made;
}

bool EditSession::renamePage(Id page, const std::string& name, const std::string& merge) {
  if (look_->displayPages.count(page) == 0) return false;
  return change("Rename", [&](OrganEdits& e) {
    if (const int n = editNumber(EditKind::Page, page); n != 0)
      e.pages[n].name = name;
    else
      E::changeOf(e.pages, page, e.next).name = name;
  }, merge);
}

bool EditSession::movePage(Id page, int by) {
  auto all = pages();
  const auto it = std::find(all.begin(), all.end(), page);
  if (it == all.end()) return false;
  const auto from = it - all.begin(), to = std::clamp<std::ptrdiff_t>(from + by, 0, static_cast<std::ptrdiff_t>(all.size()) - 1);
  if (from == to) return false;
  all.erase(it);
  all.insert(all.begin() + to, page);
  return change("Page order", [&](OrganEdits& e) {
    for (size_t i = 0; i < all.size(); ++i) {
      const int n = editNumber(EditKind::Page, all[i]);
      (n != 0 ? e.pages[n] : E::changeOf(e.pages, all[i], e.next)).order = static_cast<int>(i) + 1;
    }
  });
}

bool EditSession::removePage(Id page) {
  const auto it = look_->displayPages.find(page);
  if (it == look_->displayPages.end() || look_->displayPages.size() < 2) return false;
  return change("Delete page", [&](OrganEdits& e) {
    // The stops added to it go with it; those of the organ stay, in the list
    // of stops and on the pistons.
    std::set<Id> gone;
    for (const auto& in : it->second.instances) gone.insert(in.instanceId);
    for (const auto& in : it->second.instances) {
      if (const Id stop = stopOf(in.instanceId); editNumber(EditKind::Stop, stop) != 0) {
        const auto knobs = knobsOf(stop);
        if (std::all_of(knobs.begin(), knobs.end(), [&](Id k) { return gone.count(k) != 0; })) dropStop(e, stop);
      }
      if (const int n = editNumber(EditKind::Element, in.instanceId); n != 0) e.elements.erase(n);
    }
    for (const auto& t : it->second.texts)
      if (const int n = editNumber(EditKind::Label, t.textInstanceId); n != 0) e.labels.erase(n);
    if (const int n = editNumber(EditKind::Page, page); n != 0)
      e.pages.erase(n);
    else
      E::changeOf(e.pages, page, e.next).hidden = true;
    sweep(e);
  });
}

// ----------------------------------------------------------- something new

Thing EditSession::addText(Id page, const std::string& words, int x, int y, Id beside) {
  Thing made{Thing::Kind::Text, 0};
  change("New text", [&](OrganEdits& e) {
    const int n = e.take();
    auto& l = e.labels[n];
    l.page = refOf(EditKind::Page, page);
    l.text = words;
    l.at[0].x = x;
    l.at[0].y = y;
    if (const auto* in = picture(beside); in != nullptr) {
      l.element = refOf(EditKind::Element, beside);
      l.at[0].x = x - in->leftPx;
      l.at[0].y = y - in->topPx;
    }
    made.id = editId(EditKind::Label, n);
  });
  return made;
}

EditRef EditSession::imageIn(OrganEdits& e, const OrganEdits::Image& image) {
  for (const auto& [n, had] : e.images)
    if (had == image) return EditRef::own(n);
  const int n = e.take();
  e.images[n] = image;
  return EditRef::own(n);
}

int EditSession::layerOn(Id page, bool knob) const {
  int top = knob ? 2 : 1;
  const auto it = look_->displayPages.find(page);
  if (it == look_->displayPages.end()) return top;
  for (const auto& in : it->second.instances)
    if (knob || (switchOf(in.instanceId) == 0 && controlOf(in.instanceId) == 0)) top = std::max(top, in.layer);
  return std::min(top, kTopLayer);
}

Thing EditSession::addPicture(Id page, EditRef image, int x, int y, int width, int height, bool tiled) {
  Thing made;
  change("New picture", [&](OrganEdits& e) {
    const int n = e.take();
    auto& el = e.elements[n];
    el.page = refOf(EditKind::Page, page);
    el.image = image;
    el.at[0].x = x;
    el.at[0].y = y;
    if (width > 0 && height > 0) {
      el.at[0].width = width;
      el.at[0].height = height;
    }
    if (tiled) el.tiled = true;
    el.layer = layerOn(page, false);
    made.id = editId(EditKind::Element, n);
  });
  return made;
}

Id EditSession::addStop(const NewStop& stop, Id page, EditRef image, int x, int y, int frameOn, int frameOff, Id like) {
  Id made = 0;
  change("New stop", [&](OrganEdits& e) {
    const int n = e.take();
    E::Stop s;
    s.name = stop.name;
    s.division = stop.division;
    for (const auto& part : stop.ranks) {
      if (s.ranks.size() == E::kMostRanks) break;
      s.ranks.push_back(EditSession::made(e, part));
    }
    e.stops[n] = std::move(s);
    made = editId(EditKind::Stop, n);

    const int knob = e.take();
    E::Element el;
    el.page = refOf(EditKind::Page, page);
    el.image = image;
    el.at[0].x = x;
    el.at[0].y = y;
    el.layer = layerOn(page, true);
    el.stop = EditRef::own(n);
    if (frameOn > 0) el.frameOn = frameOn;
    if (frameOff > 0) el.frameOff = frameOff;
    const auto* in = picture(like);
    if (in != nullptr) {
      el.layer = std::clamp(in->layer, 0, kTopLayer);
      if (in->widthPx > 0 && in->heightPx > 0) {
        el.at[0].width = in->widthPx;
        el.at[0].height = in->heightPx;
      }
    }
    e.elements[knob] = el;
    if (in == nullptr) return;
    for (const Id t : textsOf(like)) {
      const int l = copyText(e, *text(t), el.page, EditRef::own(knob), x - in->leftPx, y - in->topPx);
      e.labels[l].text = stop.name;
      break;
    }
  });
  return made;
}

int EditSession::source(OrganEdits& e, const std::string& name, Id organId, const std::string& file) {
  for (auto& [n, s] : e.sources)
    if (s.name == name && s.organId == organId) {
      if (!file.empty()) s.file = file;
      return n;
    }
  const int n = e.take();
  e.sources[n] = {name, file, organId};
  return n;
}

}  // namespace mp::editor
