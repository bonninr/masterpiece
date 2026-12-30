#include "Recorded.h"

#include "EventNetwork.h"
#include "OdfLoader.h"
#include "OrganModel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <mutex>
#include <set>
#include <unordered_set>
#include <vector>

namespace composite {

namespace {

bool saysTremulant(std::string name) {
  for (char& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  return name.find("trem") != std::string::npos;
}

LayerSliders read(const SourceOrgan& organ) {
  LayerSliders out;
  const Table* t = organ.doc.table("Pipe_SoundEngine01_Layer");
  if (t == nullptr) return out;
  const Column pipe = column(t->type, "PipeID"), slider = column(t->type, "AmpLvl_ScalingContinuousControlID");
  std::unordered_map<long long, long long> first;
  std::set<mp::Id> asked, every;
  for (const Row& r : t->rows) {
    const long long own = slider.integer(r);
    if (own != 0) every.insert(own);
    const auto [at, fresh] = first.emplace(pipe.integer(r), own);
    if (!fresh && own != 0 && at->second != 0 && at->second != own) asked.insert(own), asked.insert(at->second);
  }
  if (every.empty()) return out;

  mp::OrganModel m;
  mp::OdfDiagnostics d;
  mp::OdfLoader loader;
  if (!loader.loadFromXmlString(organ.doc.toText(), organ.name, mp::OdfLoader::Options{}, m, d)) return out;

  const auto start = [&m](mp::EventNetwork& net) {
    net.setTimed(true);
    net.setDrivesStages(true);
    net.resetSwitches(m);
    net.resetControls(m, nullptr);
    net.startUp();
    net.advance(30.0);
  };
  {
    mp::EventNetwork net;
    start(net);
    for (const mp::Id id : every) out.start[static_cast<long long>(id)] = net.value(id);
  }
  if (asked.empty()) return out;

  // The player's own faders above them stand open: a position the set starts
  // with shut has its two layers all the same.
  std::unordered_map<mp::Id, std::vector<mp::Id>> above;
  for (const auto& l : m.controlLinkages) above[l.destControlId].push_back(l.sourceControlId);
  for (const auto& l : m.controlDoubleLinkages) above[l.destControlId].insert(above[l.destControlId].end(), {l.firstControlId, l.secondControlId});
  std::unordered_set<mp::Id> seen(asked.begin(), asked.end());
  std::vector<mp::Id> walk(asked.begin(), asked.end());
  while (!walk.empty()) {
    const mp::Id id = walk.back();
    walk.pop_back();
    const auto up = above.find(id);
    if (up == above.end()) {
      const auto c = m.continuousControls.find(id);
      if (c != m.continuousControls.end() && c->second.imageSetInstanceId != 0) c->second.defaultValue = c->second.maxValue;
      continue;
    }
    for (const mp::Id from : up->second)
      if (seen.insert(from).second) walk.push_back(from);
  }

  std::set<mp::Id> tremulants;
  for (const auto& [id, x] : m.tremulants)
    if (x.controllingSwitchId != 0) tremulants.insert(x.controllingSwitchId);
  for (const auto& [id, s] : m.stops)
    if (s.controllingSwitchId != 0 && saysTremulant(s.name)) tremulants.insert(s.controllingSwitchId);

  mp::EventNetwork net;
  start(net);
  for (const mp::Id id : asked) out.of[static_cast<long long>(id)] = {net.value(id), net.value(id)};
  for (const mp::Id tremulant : tremulants) {
    const bool was = net.engaged(tremulant);
    net.set(tremulant, !was);
    net.advance(10.0);
    for (const mp::Id id : asked) {
      auto& at = out.of[static_cast<long long>(id)];
      if (const int v = net.value(id); at.moving == at.rest && std::abs(v - at.rest) > 32) at.moving = v;
    }
    net.set(tremulant, was);
    net.advance(10.0);
  }
  return out;
}

}  // namespace

double LayerSliders::startDb(long long slider) const {
  const auto at = start.find(slider);
  if (at == start.end() || at->second <= 0 || at->second >= 127) return 0.0;
  return 20.0 * std::log10(at->second / 127.0);
}

std::shared_ptr<const LayerSliders> layerSliders(const SourceOrgan& organ) {
  static std::mutex guard;
  const std::lock_guard<std::mutex> hold(guard);
  if (organ.layerSliders == nullptr) organ.layerSliders = std::make_shared<const LayerSliders>(read(organ));
  return organ.layerSliders;
}

}  // namespace composite
