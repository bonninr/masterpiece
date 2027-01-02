#include "HostParameters.h"

#include "MasterpieceProcessor.h"

#include <algorithm>
#include <cmath>

namespace mp {

namespace {

using Kind = HostParameters::Kind;

// Values a slot takes, counting both ends; 0 for a continuous one.
int stepsOf(Kind k) {
  switch (k) {
    case Kind::Switch:
    case Kind::General:
    case Kind::Cancel: return 2;
    case Kind::Swell:
    case Kind::Crescendo:
    case Kind::RankLevel:
    case Kind::PairLevel: return 128;
    case Kind::Transpose: return 25;
    case Kind::RankPan:
    case Kind::RankTuning:
    case Kind::Reverb: return 0;
  }
  return 0;
}

int level(float v) { return juce::jlimit(0, 127, juce::roundToInt(v * 127.0f)); }
// The Mixer raises a level above the slot's top, 127: the host reads 1, and
// its 1 leaves such a level alone. The project keeps the level itself.
bool isLevel(Kind k) { return k == Kind::RankLevel || k == Kind::PairLevel; }
constexpr float kMostLevel = static_cast<float>(LiveLevels::kTop) / 127.0f;
float pan(float v) { return v * 2.0f - 1.0f; }
float cents(float v) { return v * 100.0f - 50.0f; }
int semitones(float v) { return juce::jlimit(-12, 12, juce::roundToInt(v * 24.0f) - 12); }

juce::String text(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }

// A name as a player reads it: sets mark a helper with "__"; doubled spaces go.
juce::String readable(const std::string& raw) {
  auto n = text(raw).trim();
  while (n.startsWith("_")) n = n.substring(1);
  while (n.contains("  ")) n = n.replace("  ", " ");
  return n.trim();
}

template <typename Map>
std::vector<Id> sortedIds(const Map& m) {
  std::vector<Id> ids;
  ids.reserve(m.size());
  for (const auto& [id, v] : m) {
    (void)v;
    ids.push_back(id);
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

}  // namespace

// ---- a slot as the host sees it ---------------------------------------------

HostParameters::Parameter::Parameter(HostParameters& owner, int slot, const juce::String& id, Kind kind,
                                     float defaultValue)
    : juce::AudioProcessorParameterWithID(juce::ParameterID(id, 1), id),
      owner_(owner),
      slot_(slot),
      kind_(kind),
      default_(defaultValue),
      value_(defaultValue) {}

void HostParameters::Parameter::setValue(float v) {
  v = juce::jlimit(0.0f, 1.0f, v);
  if (value_.exchange(v, std::memory_order_relaxed) == v) return;
  owner_.markDirty(slot_);
}

void HostParameters::Parameter::show(float v) {
  value_.store(v, std::memory_order_relaxed);
  sendValueChangedMessageToListeners(v);
}

juce::String HostParameters::Parameter::getName(int maximumLength) const {
  const juce::SpinLock::ScopedLockType lock(nameLock_);
  return maximumLength > 0 ? name_.substring(0, maximumLength) : name_;
}

void HostParameters::Parameter::rename(const juce::String& name) {
  const juce::SpinLock::ScopedLockType lock(nameLock_);
  name_ = name;
}

int HostParameters::Parameter::getNumSteps() const {
  const int s = stepsOf(kind_);
  return s > 0 ? s : juce::AudioProcessor::getDefaultNumParameterSteps();
}

bool HostParameters::Parameter::isDiscrete() const { return stepsOf(kind_) > 0; }

bool HostParameters::Parameter::isBoolean() const { return stepsOf(kind_) == 2; }

juce::String HostParameters::Parameter::getText(float v, int maximumLength) const {
  juce::String t;
  switch (kind_) {
    case Kind::Switch:
    case Kind::General:
    case Kind::Cancel: t = v >= 0.5f ? "On" : "Off"; break;
    case Kind::Swell:
    case Kind::Crescendo:
    case Kind::Reverb: t = juce::String(juce::roundToInt(v * 100.0f)) + " %"; break;
    case Kind::RankLevel:
    case Kind::PairLevel: t = juce::String(level(v)); break;
    case Kind::RankPan: t = juce::String(juce::roundToInt(pan(v) * 100.0f)); break;
    case Kind::RankTuning: t = juce::String(cents(v), 1) + " cents"; break;
    case Kind::Transpose: {
      const int s = semitones(v);
      t = (s > 0 ? "+" : "") + juce::String(s);
      break;
    }
  }
  return maximumLength > 0 ? t.substring(0, maximumLength) : t;
}

float HostParameters::Parameter::getValueForText(const juce::String& t) const {
  const auto x = t.trim().getFloatValue();
  switch (kind_) {
    case Kind::Switch:
    case Kind::General:
    case Kind::Cancel: return t.trim().equalsIgnoreCase("on") || x >= 0.5f ? 1.0f : 0.0f;
    case Kind::Swell:
    case Kind::Crescendo:
    case Kind::Reverb: return juce::jlimit(0.0f, 1.0f, x / 100.0f);
    case Kind::RankLevel:
    case Kind::PairLevel: return juce::jlimit(0.0f, 1.0f, x / 127.0f);
    case Kind::RankPan: return juce::jlimit(0.0f, 1.0f, (x / 100.0f + 1.0f) / 2.0f);
    case Kind::RankTuning: return juce::jlimit(0.0f, 1.0f, (x + 50.0f) / 100.0f);
    case Kind::Transpose: return juce::jlimit(0.0f, 1.0f, (x + 12.0f) / 24.0f);
  }
  return 0.0f;
}

// ---- the pool ---------------------------------------------------------------

HostParameters::HostParameters(MasterpieceProcessor& proc) : proc_(proc) {
  auto group = [](const char* id, const char* name) {
    return std::make_unique<juce::AudioProcessorParameterGroup>(id, name, "|");
  };
  auto add = [this](juce::AudioProcessorParameterGroup& g, const juce::String& id, Kind kind, int number,
                    float def) {
    const int slot = static_cast<int>(slots_.size());
    auto p = std::make_unique<Parameter>(*this, slot, id, kind, def);
    auto s = std::make_unique<Slot>();
    s->param = p.get();
    s->kind = kind;
    s->number = number;
    slots_.push_back(std::move(s));
    byId_[id] = slot;
    g.addChild(std::move(p));
  };
  const auto num = [](int n, int width) { return juce::String(n).paddedLeft('0', width); };

  auto registration = group("registration", "Registration");
  for (int i = 0; i < kRegistration; ++i) add(*registration, "reg" + num(i + 1, 3), Kind::Switch, i, 0.0f);
  auto swells = group("swells", "Swells");
  for (int i = 0; i < kSwells; ++i) add(*swells, "swell" + num(i + 1, 1), Kind::Swell, i, 1.0f);
  add(*swells, "crescendo", Kind::Crescendo, 0, 0.0f);
  auto pistons = group("pistons", "Pistons");
  for (int i = 0; i < kGenerals; ++i) add(*pistons, "general" + num(i + 1, 2), Kind::General, i, 0.0f);
  add(*pistons, "cancel", Kind::Cancel, 0, 0.0f);
  auto ranks = group("ranks", "Ranks");
  for (int i = 0; i < kRanks; ++i) {
    const auto r = "rank" + num(i + 1, 3);
    add(*ranks, r + "level", Kind::RankLevel, i, 1.0f);
    add(*ranks, r + "pan", Kind::RankPan, i, 0.5f);
    add(*ranks, r + "tuning", Kind::RankTuning, i, 0.5f);
  }
  auto outputs = group("outputs", "Outputs");
  for (int i = 0; i < kPairs; ++i) add(*outputs, "pair" + num(i + 1, 2) + "level", Kind::PairLevel, i, 1.0f);
  auto organ = group("organ", "Organ");
  add(*organ, "transpose", Kind::Transpose, 0, 0.5f);
  add(*organ, "reverb", Kind::Reverb, 0, 0.0f);

  for (auto* g : {&registration, &swells, &pistons, &ranks, &outputs, &organ}) proc_.addParameterGroup(std::move(*g));

  // Transpose and the room are the program's: there with no organ too.
  for (auto& s : slots_)
    if (s->kind == Kind::Transpose || s->kind == Kind::Reverb) {
      s->bound = true;
      s->param->rename(s->kind == Kind::Transpose ? "Transpose" : "Reverb level");
    }
  if (juce::MessageManager::getInstanceWithoutCreating() != nullptr) startTimerHz(20);
}

HostParameters::~HostParameters() {
  stopTimer();
  cancelPendingUpdate();
}

int HostParameters::slotOf(const juce::String& id) const {
  const auto it = byId_.find(id);
  return it == byId_.end() ? -1 : it->second;
}

void HostParameters::markDirty(int slot) {
  slots_[static_cast<size_t>(slot)]->dirty.store(true, std::memory_order_release);
  anyDirty_.store(true, std::memory_order_release);
}

void HostParameters::update() {
  if (proc_.organLoading()) return;
  if (boundFor_ != proc_.organLoads() || boundPairs_ != proc_.mixBusCount() ||
      boundGenerals_ != proc_.playerCombinations().generalCount())
    bind();
  applyPending();
  applyDirty();
  readOrgan();
}

// Names each slot after what it reaches on the organ now loaded.
void HostParameters::bind() {
  boundFor_ = proc_.organLoads();
  boundPairs_ = proc_.mixBusCount();
  boundGenerals_ = proc_.playerCombinations().generalCount();
  const OrganModel& m = proc_.organModel();
  const bool organ = proc_.loadedOrganFile() != juce::File();
  const auto controlName = [&m](Id id, const juce::String& otherwise) {
    const auto it = m.continuousControls.find(id);
    return it != m.continuousControls.end() && !it->second.name.empty() ? readable(it->second.name) : otherwise;
  };
  const auto travel = [&m](Slot& s) {
    s.low = 0;
    s.high = 127;
    if (const auto it = m.continuousControls.find(s.id); it != m.continuousControls.end()) {
      s.low = it->second.minValue;
      s.high = std::max(it->second.minValue + 1, it->second.maxValue);
    }
  };

  const auto& elements = proc_.playerCombinations().elements();
  // The boxes' shoes, each once, and the crescendo on its own.
  const Id crescendo = organ ? proc_.playerCrescendoControl() : 0;
  std::vector<std::pair<Id, juce::String>> shoes;
  if (organ)
    for (Id e : sortedIds(m.enclosures)) {
      const auto& box = m.enclosures.at(e);
      if (box.continuousControlId == 0) continue;
      const Id c = proc_.playerControlFor(box.continuousControlId);
      if (c == 0 || c == crescendo ||
          std::any_of(shoes.begin(), shoes.end(), [c](const auto& s) { return s.first == c; }))
        continue;
      shoes.emplace_back(c, controlName(c, readable(box.name)));
    }
  const std::vector<Id> ranks = organ ? sortedIds(m.ranks) : std::vector<Id>{};
  const int generals = organ ? proc_.playerCombinations().generalCount() : 0;
  const int pairs = organ ? std::min(proc_.mixBusCount(), kPairs) : 0;

  for (auto& sp : slots_) {
    Slot& s = *sp;
    const int n = s.number;
    juce::String name;
    s.bound = false;
    s.id = 0;
    s.index = -1;
    s.stop = false;
    s.pressed = s.param->getValue() >= 0.5f;
    switch (s.kind) {
      case Kind::Switch:
        if (n < static_cast<int>(elements.size())) {
          const auto& e = elements[static_cast<size_t>(n)];
          s.bound = true;
          s.id = e.id;
          s.stop = e.kind == PlayerCombinations::ElementKind::Stop;
          name = e.name.empty() ? "Stop " + juce::String(n + 1) : readable(e.name);
        }
        break;
      case Kind::Swell:
        if (n < static_cast<int>(shoes.size())) {
          s.bound = true;
          s.id = shoes[static_cast<size_t>(n)].first;
          travel(s);
          name = shoes[static_cast<size_t>(n)].second;
          if (name.isEmpty()) name = "Swell " + juce::String(n + 1);
        }
        break;
      case Kind::Crescendo:
        if (crescendo != 0) {
          s.bound = true;
          s.id = crescendo;
          travel(s);
          name = "Crescendo";
        }
        break;
      case Kind::General:
        if (n < generals) {
          s.bound = true;
          name = "General " + juce::String(n + 1);
        }
        break;
      case Kind::Cancel:
        if (organ) {
          s.bound = true;
          name = "General cancel";
        }
        break;
      case Kind::RankLevel:
      case Kind::RankPan:
      case Kind::RankTuning:
        if (n < static_cast<int>(ranks.size())) {
          s.id = ranks[static_cast<size_t>(n)];
          s.index = proc_.liveRankIndexOf(s.id);
          s.bound = s.kind != Kind::RankLevel || s.index >= 0;
          const auto rankName = readable(m.ranks.at(s.id).name);
          name = (rankName.isEmpty() ? "Rank " + juce::String(n + 1) : rankName) +
                 (s.kind == Kind::RankLevel ? " level" : s.kind == Kind::RankPan ? " pan" : " tuning");
        }
        break;
      case Kind::PairLevel:
        if (n < pairs) {
          s.bound = true;
          s.index = n;
          const BusId bus = proc_.mixBusAt(n);
          const MixerBus* b = proc_.mixer().bus(bus);
          name = (b != nullptr && !b->name.empty() ? text(b->name) : "Output " + juce::String(bus.value)) + " level";
        }
        break;
      case Kind::Transpose:
      case Kind::Reverb:
        s.bound = true;
        name = s.kind == Kind::Transpose ? "Transpose" : "Reverb level";
        break;
    }
    s.param->rename(s.bound ? name : juce::String("unused"));
  }

  // Restored values for another organ than the one loaded after them are
  // dropped: another organ came in meanwhile. With an organ that could not be
  // read, its disk away, they stay for the project, and stand aside for the
  // organ still on the console.
  {
    const juce::ScopedLock lock(pendingLock_);
    if (pending_ && boundFor_ > pending_->loads && pending_->organ != juce::File() &&
        pending_->organ != proc_.loadedOrganFile()) {
      if (pending_->organ == proc_.awaitedOrgan()) pending_->aside = true;
      else pending_.reset();
    }
  }
  proc_.updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withParameterInfoChanged(true));
}

void HostParameters::applyPending() {
  Pending p;
  {
    const juce::ScopedLock lock(pendingLock_);
    if (!pending_) return;
    if (pending_->organ != juce::File() && pending_->organ != proc_.loadedOrganFile()) return;
    p = std::move(*pending_);
    pending_.reset();
  }
  for (const auto& [slot, v] : p.values) {
    Slot& s = *slots_[static_cast<size_t>(slot)];
    s.param->hold(juce::jmin(1.0f, v));
    if (v > 1.0f && s.bound) setLevel(s, juce::roundToInt(v * 127.0f));
    markDirty(slot);
  }
}

int HostParameters::levelOf(const Slot& s) const {
  return s.kind == Kind::RankLevel ? proc_.liveRankLevel(s.index) : proc_.livePairLevel(s.index);
}

void HostParameters::setLevel(const Slot& s, int value) {
  if (s.kind == Kind::RankLevel) proc_.setLiveRankLevel(s.index, value);
  else proc_.setLivePairLevel(s.index, value);
}

void HostParameters::applyDirty() {
  if (!anyDirty_.exchange(false, std::memory_order_acq_rel)) return;
  bool eq = false, voicing = false;
  for (auto& sp : slots_) {
    Slot& s = *sp;
    if (!s.dirty.exchange(false, std::memory_order_acq_rel)) continue;
    const float v = s.param->getValue();
    const bool on = v >= 0.5f;
    if (!s.bound) {
      s.pressed = on;
      continue;
    }
    switch (s.kind) {
      case Kind::Switch:
        if (s.stop) {
          if (proc_.stopOut(s.id) != on) proc_.setStopEngaged(s.id, on);
        } else if (proc_.switchEngaged(s.id) != on) {
          proc_.setSwitchEngaged(s.id, on);
        }
        break;
      case Kind::Swell:
      case Kind::Crescendo:
        proc_.setControlValue(s.id, s.low + juce::roundToInt(v * static_cast<float>(s.high - s.low)));
        break;
      case Kind::General:
      case Kind::Cancel:
        // A press is a move from off to on.
        if (on && !s.pressed) {
          if (s.kind == Kind::General) proc_.pressGeneral(s.number + 1);
          else proc_.pressGeneralCancel();
        }
        s.pressed = on;
        break;
      case Kind::RankLevel:
      case Kind::PairLevel:
        if (v < 1.0f || levelOf(s) < 127) setLevel(s, level(v));
        break;
      case Kind::RankPan:
      case Kind::RankTuning: {
        PipeVoicing pv = proc_.voicing().live().rank(s.id);
        if (s.kind == Kind::RankPan) {
          pv.balance = pan(v);
          eq = true;
        } else {
          pv.tuningCents = cents(v);
          voicing = true;
        }
        proc_.editVoicing([&](VoicingAB& v) { v.live().setRank(s.id, pv); });
        break;
      }
      case Kind::Transpose: proc_.setTranspose(semitones(v)); break;
      case Kind::Reverb: proc_.convolver().setMix(v); break;
    }
  }
  if (eq) proc_.applyVoicingEq();  // the levels too
  else if (voicing) proc_.voicingChanged();
}

std::optional<float> HostParameters::organValue(const Slot& s) const {
  switch (s.kind) {
    case Kind::Switch: return (s.stop ? proc_.stopOut(s.id) : proc_.switchEngaged(s.id)) ? 1.0f : 0.0f;
    case Kind::Swell:
    case Kind::Crescendo:
      return juce::jlimit(0.0f, 1.0f, static_cast<float>(proc_.continuousControlValue(s.id) - s.low) /
                                          static_cast<float>(s.high - s.low));
    case Kind::General:
    case Kind::Cancel: return std::nullopt;
    case Kind::RankLevel:
    case Kind::PairLevel: return juce::jmin(1.0f, static_cast<float>(levelOf(s)) / 127.0f);
    case Kind::RankPan: return juce::jlimit(0.0f, 1.0f, (proc_.voicing().live().rank(s.id).balance + 1.0f) / 2.0f);
    case Kind::RankTuning:
      return juce::jlimit(0.0f, 1.0f, (proc_.voicing().live().rank(s.id).tuningCents + 50.0f) / 100.0f);
    case Kind::Transpose: return static_cast<float>(proc_.transpose() + 12) / 24.0f;
    case Kind::Reverb: return proc_.convolver().mix();
  }
  return std::nullopt;
}

// The organ moved without the host: a stop drawn on the console, a piston, a
// fader in the window. The slot follows and the host hears of it.
void HostParameters::readOrgan() {
  {
    const juce::ScopedLock lock(pendingLock_);
    if (pending_ && !pending_->aside) return;  // the project's values wait for their organ
  }
  for (auto& sp : slots_) {
    Slot& s = *sp;
    if (!s.bound || s.dirty.load(std::memory_order_acquire)) continue;
    const auto now = organValue(s);
    if (!now) continue;
    const float v = s.param->getValue();
    const int steps = s.kind == Kind::Swell || s.kind == Kind::Crescendo ? s.high - s.low + 1 : stepsOf(s.kind);
    const bool same = steps > 1 ? juce::roundToInt(v * static_cast<float>(steps - 1)) ==
                                      juce::roundToInt(*now * static_cast<float>(steps - 1))
                                : std::abs(v - *now) < 1.0e-4f;
    if (!same) s.param->show(*now);
  }
}

// ---- the host project -------------------------------------------------------

void HostParameters::saveState(juce::XmlElement& state, const juce::File& organ, bool awaited) const {
  auto* x = state.createNewChildElement("HostParameters");
  for (const auto& sp : slots_) {
    const Slot& s = *sp;
    if (awaited || !s.bound || s.kind == Kind::General || s.kind == Kind::Cancel) continue;
    double v = s.param->getValue();
    if (isLevel(s.kind) && v >= 1.0) v = juce::jmax(1.0, levelOf(s) / 127.0);
    x->setAttribute(s.param->paramID, v);
  }
  // Values read back for an organ still to come are the project's still.
  const juce::ScopedLock lock(pendingLock_);
  if (pending_ && (pending_->organ == organ || pending_->organ == juce::File()))
    for (const auto& [slot, v] : pending_->values)
      x->setAttribute(slots_[static_cast<size_t>(slot)]->param->paramID, static_cast<double>(v));
}

void HostParameters::restoreState(const juce::XmlElement& state, const juce::File& organ) {
  const auto* x = state.getChildByName("HostParameters");
  if (x == nullptr) return;
  Pending p;
  p.organ = organ;
  p.loads = proc_.organLoads();
  for (int i = 0; i < x->getNumAttributes(); ++i) {
    const int slot = slotOf(x->getAttributeName(i));
    if (slot < 0) continue;
    const auto kind = slots_[static_cast<size_t>(slot)]->kind;
    if (kind == Kind::General || kind == Kind::Cancel) continue;
    const float v = juce::jlimit(0.0f, isLevel(kind) ? kMostLevel : 1.0f,
                                 static_cast<float>(x->getAttributeValue(i).getDoubleValue()));
    p.values[slot] = v;
    slots_[static_cast<size_t>(slot)]->param->hold(juce::jmin(1.0f, v));  // what the host reads meanwhile
  }
  const juce::ScopedLock lock(pendingLock_);
  pending_ = std::move(p);
}

}  // namespace mp
