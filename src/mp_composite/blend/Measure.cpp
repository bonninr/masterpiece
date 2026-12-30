#include "Measure.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

namespace composite {

namespace {

constexpr double kPi = 3.14159265358979323846;

double middle(std::vector<double> v) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const size_t n = v.size();
  return n % 2 != 0 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

// The energy near one frequency: the best of a few beside it, for a pipe a
// little out of tune.
double energyAt(const float* x, size_t n, double rate, double hz) {
  double best = 0.0;
  for (const double cents : {-20.0, -10.0, 0.0, 10.0, 20.0}) {
    const double w = 2.0 * kPi * hz * std::pow(2.0, cents / 1200.0) / rate, k = 2.0 * std::cos(w);
    double a = 0.0, b = 0.0;
    for (size_t i = 0; i < n; ++i) {
      const double shape = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(n));
      const double now = x[i] * shape + k * a - b;
      b = a;
      a = now;
    }
    best = std::max(best, a * a + b * b - k * a * b);
  }
  return best;
}

// The offset, in what `of` tells, that brings `source` to `like`: over the
// kinds of stop both have, else over all their ranks.
template <typename Of>
bool offset(const Composite& c, const Figures& f, int source, int like, const Of& of, double& by) {
  std::map<std::string, std::vector<double>> mine, theirs;
  std::vector<double> allMine, allTheirs;
  for (const Stop& s : c.stops)
    for (const RankUse& u : s.ranks) {
      const auto it = f.find({u.source, u.rank});
      if (it == f.end() || !it->second.tone || u.copied || (u.source != source && u.source != like)) continue;
      (u.source == source ? mine : theirs)[s.family + "/" + s.footage].push_back(of(it->second));
      (u.source == source ? allMine : allTheirs).push_back(of(it->second));
    }
  std::vector<double> apart;
  for (const auto& [kind, v] : mine)
    if (const auto t = theirs.find(kind); t != theirs.end()) apart.push_back(middle(t->second) - middle(v));
  if (apart.empty()) {
    if (allMine.empty() || allTheirs.empty()) return false;
    apart.push_back(middle(allTheirs) - middle(allMine));
  }
  by = middle(apart);
  return true;
}

int ranksOf(const Composite& c, int source) {
  int n = 0;
  for (const Stop& s : c.stops)
    for (const RankUse& u : s.ranks) n += u.source == source ? 1 : 0;
  return n;
}

}  // namespace

bool measureTone(const float* x, size_t n, double rate, double hz, double& levelDb, double& brightDb) {
  if (n < 256 || rate <= 0.0 || hz <= 0.0) return false;
  double sum = 0.0;
  for (size_t i = 0; i < n; ++i) sum += static_cast<double>(x[i]) * x[i];
  const double power = sum / static_cast<double>(n);
  if (power < 1.0e-10) return false;
  levelDb = 10.0 * std::log10(power);
  const size_t most = std::min(n, static_cast<size_t>(rate / 2.0));
  double low = 0.0, high = 0.0;
  for (int h = 1; h <= 16 && h * hz < 0.45 * rate; ++h) (h < 3 ? low : high) += energyAt(x, most, rate, h * hz);
  brightDb = 10.0 * std::log10(std::max(high, 1.0e-6 * low) / std::max(low, 1.0e-20));
  return low > 0.0;
}

double decaySeconds(const float* x, size_t n, double rate) {
  const size_t step = static_cast<size_t>(rate / 100.0);
  if (step == 0 || n < step * 15) return 0.0;
  std::vector<double> e(n / step);
  for (size_t i = 0; i < e.size(); ++i)
    for (size_t k = 0; k < step; ++k) e[i] += static_cast<double>(x[i * step + k]) * x[i * step + k];
  // The noise the recording ends in, out of every step.
  const size_t end = std::max<size_t>(3, e.size() / 20);
  std::vector<double> last(e.end() - static_cast<std::ptrdiff_t>(end), e.end());
  const double noise = middle(last);
  const double first = *std::max_element(e.begin(), e.end());
  if (first <= 0.0) return 0.0;
  // A release still falling where it ends has no noise to take out.
  const bool settled = e.size() > 40 && middle({e.end() - static_cast<std::ptrdiff_t>(2 * end), e.end() - static_cast<std::ptrdiff_t>(end)}) < noise * 1.6;
  std::vector<double> left(e.size());
  double sum = 0.0;
  for (size_t i = e.size(); i-- > 0;) left[i] = sum += std::max(0.0, e[i] - (settled ? noise : 0.0));
  if (left[0] <= 0.0) return 0.0;
  // The straight line through -5 to -25 dB, or what there is of it.
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  int m = 0;
  double lowest = 0.0;
  for (size_t i = 0; i < left.size() && left[i] > 0.0; ++i) {
    const double db = 10.0 * std::log10(left[i] / left[0]);
    if (db < -25.0) break;
    if (db > -5.0) continue;
    const double t = static_cast<double>(i) / 100.0;
    sx += t, sy += db, sxx += t * t, sxy += t * db, lowest = db;
    ++m;
  }
  if (m < 4 || lowest > -12.0) return 0.0;
  const double slope = (m * sxy - sx * sy) / (m * sxx - sx * sx);
  const double seconds = slope < 0.0 ? -60.0 / slope : 0.0;
  return seconds > 0.05 && seconds < 30.0 ? seconds : 0.0;
}

OrganFigures organFigures(const Composite& c, const Figures& f, int source) {
  OrganFigures o;
  std::vector<double> level, bright, seconds;
  std::set<long long> seen;
  for (const Stop& s : c.stops)
    for (const RankUse& u : s.ranks) {
      if (u.source != source || !seen.insert(u.rank).second) continue;
      const auto it = f.find({source, u.rank});
      if (it == f.end()) continue;
      ++o.ranks;
      if (it->second.tone) level.push_back(it->second.levelDb), bright.push_back(it->second.brightDb);
      if (it->second.seconds > 0.0) seconds.push_back(it->second.seconds);
    }
  o.levelDb = middle(level), o.brightDb = middle(bright), o.seconds = middle(seconds);
  return o;
}

Evened evenReleases(Composite& c, const Figures& f, double seconds) {
  Evened e;
  if (seconds <= 0.0) return e;
  for (Stop& s : c.stops)
    for (RankUse& u : s.ranks) {
      const auto it = f.find({u.source, u.rank});
      if (it == f.end() || it->second.seconds <= 0.0) {
        ++(it != f.end() && it->second.silent ? e.without : e.unknown);
        continue;
      }
      // What the levels above it add already counts.
      double above = c.sound.get(Element::ReleaseDecay) + s.sound.get(Element::ReleaseDecay);
      if (const SourceRef* r = c.source(u.source)) above += r->sound.get(Element::ReleaseDecay);
      if (const Division* d = c.division(s.division)) above += d->sound.get(Element::ReleaseDecay);
      const double more = 60.0 / seconds - 60.0 / it->second.seconds - above;
      if (60.0 / seconds < 60.0 / it->second.seconds) ++e.tooShort;
      const double to = std::clamp(std::round(more * 2.0) / 2.0, 0.0, info(Element::ReleaseDecay).highest);
      if (u.sound.get(Element::ReleaseDecay) == to) continue;
      u.sound.set(Element::ReleaseDecay, to);
      ++e.changed;
    }
  return e;
}

double shortestRelease(const Composite& c, const Figures& f) {
  double least = 0.0;
  for (const SourceRef& s : c.sources)
    if (const double t = organFigures(c, f, s.id).seconds; t > 0.0 && (least == 0.0 || t < least)) least = t;
  return least;
}

bool plainReleases(Composite& c) {
  bool any = false;
  for (Stop& s : c.stops)
    for (RankUse& u : s.ranks)
      if (u.sound.get(Element::ReleaseDecay) != 0.0) u.sound.set(Element::ReleaseDecay, 0.0), any = true;
  return any;
}

bool plainLevels(Composite& c) {
  bool any = false;
  for (SourceRef& s : c.sources)
    if (s.levelDb != 0.0) s.levelDb = 0.0, any = true;
  return any;
}

bool plainBrightness(Composite& c) {
  bool any = false;
  for (SourceRef& s : c.sources)
    if (s.sound.get(Element::Harmonics) != 0.0) s.sound.set(Element::Harmonics, 0.0), any = true;
  return any;
}

Evened evenLevels(Composite& c, const Figures& f, int like) {
  Evened e;
  for (SourceRef& s : c.sources) {
    double by = 0.0;
    if (s.id != like && !offset(c, f, s.id, like, [](const RankFigures& r) { return r.levelDb; }, by)) {
      e.unknown += ranksOf(c, s.id);
      continue;
    }
    // Beside the level the player gave the organ taken as the measure.
    const double to = s.id == like ? s.levelDb : std::clamp(std::round((by + c.source(like)->levelDb) * 10.0) / 10.0, -24.0, 12.0);
    if (std::abs(to - s.levelDb) < 0.05) continue;
    s.levelDb = to;
    e.changed += ranksOf(c, s.id);
  }
  return e;
}

Evened evenBrightness(Composite& c, const Figures& f, int like) {
  Evened e;
  for (SourceRef& s : c.sources) {
    double by = 0.0;
    if (s.id != like && !offset(c, f, s.id, like, [](const RankFigures& r) { return r.brightDb; }, by)) {
      e.unknown += ranksOf(c, s.id);
      continue;
    }
    // Half of a large difference is the instrument itself: 6 dB at most.
    const double base = c.source(like)->sound.get(Element::Harmonics);
    const double to = s.id == like ? base : std::clamp(std::round(std::clamp(by, -6.0, 6.0) * 10.0) / 10.0 + base, -12.0, 12.0);
    if (std::abs(to - s.sound.get(Element::Harmonics)) < 0.05) continue;
    s.sound.set(Element::Harmonics, to);
    e.changed += ranksOf(c, s.id);
  }
  return e;
}

}  // namespace composite
