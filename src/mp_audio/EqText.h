// A room correction as parametric filters (#1433), in the Equalizer APO text
// format that Room EQ Wizard, AutoEQ and many DSPs read and write:
//
//   Preamp: -6.2 dB
//   Filter 1: ON LSC Fc 105 Hz Gain 5.5 dB Q 0.70
//   Filter 2: ON PK Fc 210 Hz Gain -3.1 dB Q 1.41
//   Filter 3: ON HS 12dB Fc 8000 Hz Gain 2 dB
//   Filter 4: ON PK Fc 1000 Hz Gain 2 dB BW Oct 1.0
//
// Read into an output's EQ: the preamp its gain, each filter a band of its
// own type in the file's order, up to the EQ's 32 (#1439). What the EQ cannot
// hold (filters past the 32nd, other filter types, unknown lines) is named in
// `skipped`; an OFF peak or shelf keeps its frequency and width at 0 dB, and
// is named too. Written back out in the same format, for a second program or
// a backup.
//
// Every filter is the RBJ cookbook's, as Equalizer APO's: a shelf's Q is
// turned into the EQ's slope exactly, up to the steepest shelf without a
// bump (Q 0.71), which is what the EQ draws.
//
// JUCE-free: the tests drive it without audio.
#pragma once
#include "VoicingEq.h"
#include "../mp_core/PlainNumber.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace mp {

struct EqTextFilter {
  enum Type { Peak, LowShelf, HighShelf, LowPass, HighPass, Notch, Other };
  Type type = Peak;
  std::string typeName;  // as written: "PK", "LSC", ...
  bool on = true;
  double hz = 1000.0, db = 0.0;
  double q = 0.0;          // 0: not given
  double slopeDb = 0.0;    // a shelf's "6dB"/"12dB", 0 when not given
  double bwOct = 0.0;      // a peak's "BW Oct", 0 when not given
  std::string line;        // the line it came from

  // The cookbook Q of a peak; of a shelf, its slope S (1 the steepest).
  double peakQ() const {
    if (q > 0.0) return q;
    if (bwOct > 0.0) {
      const double p = std::pow(2.0, bwOct);
      return std::sqrt(p) / (p - 1.0);
    }
    return 1.0 / std::sqrt(2.0);
  }
  double shelfSlope() const {
    if (q > 0.0) {
      const double A = std::pow(10.0, db / 40.0);
      const double inv = (1.0 / (q * q) - 2.0) / (A + 1.0 / A) + 1.0;
      return inv > 0.0 ? std::min(1.0, 1.0 / inv) : 1.0;
    }
    if (slopeDb > 0.0) return std::min(1.0, slopeDb / 12.0);
    return 1.0;
  }
};

struct EqText {
  double preampDb = 0.0;
  std::vector<EqTextFilter> filters;
  std::vector<std::string> skipped;  // lines not read, as written

  static std::string trim(std::string s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
  }
  static std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
  }
  static bool number(const std::string& t, double& v) {
    std::string s = t;
    std::replace(s.begin(), s.end(), ',', '.');
    char* end = nullptr;
    v = readNumber(s.c_str(), &end);
    return end != s.c_str() && std::isfinite(v);
  }

  // Equalizer APO files run to a few hundred lines. A bigger text is no
  // filter file, and an endless one took gigabytes.
  static constexpr size_t kMostBytes = 8u << 20, kMostFilters = 1024, kMostSkipped = 256;

  static EqText parse(const std::string& text) {
    EqText out;
    if (text.size() > kMostBytes) return out;
    const auto skip = [&out](const std::string& line) {
      if (out.skipped.size() < kMostSkipped) out.skipped.push_back(line);
    };
    std::istringstream in(text);
    std::string raw;
    while (std::getline(in, raw)) {
      const std::string line = trim(raw);
      if (line.empty() || line[0] == '#') continue;
      const auto colon = line.find(':');
      const std::string head = upper(trim(line.substr(0, colon == std::string::npos ? 0 : colon)));
      const std::string body = colon == std::string::npos ? std::string() : trim(line.substr(colon + 1));
      if (head == "PREAMP") {
        double v = 0.0;
        std::istringstream b(body);
        std::string t;
        if (b >> t && number(t, v)) out.preampDb += v;
        else skip(line);
        continue;
      }
      if (head.rfind("FILTER", 0) != 0) {
        skip(line);
        continue;
      }
      std::istringstream b(body);
      std::vector<std::string> tok;
      for (std::string t; b >> t;) tok.push_back(t);
      EqTextFilter f;
      f.line = line;
      size_t k = 0;
      if (k < tok.size() && (upper(tok[k]) == "ON" || upper(tok[k]) == "OFF")) f.on = upper(tok[k++]) == "ON";
      if (k >= tok.size()) {
        skip(line);
        continue;
      }
      f.typeName = upper(tok[k++]);
      const std::string& t = f.typeName;
      if (t == "PK" || t == "PEQ" || t == "MODAL") f.type = EqTextFilter::Peak;
      else if (t == "LS" || t == "LSC" || t == "LSQ") f.type = EqTextFilter::LowShelf;
      else if (t == "HS" || t == "HSC" || t == "HSQ") f.type = EqTextFilter::HighShelf;
      else if (t == "LP" || t == "LPQ") f.type = EqTextFilter::LowPass;
      else if (t == "HP" || t == "HPQ") f.type = EqTextFilter::HighPass;
      else if (t == "NO") f.type = EqTextFilter::Notch;
      else f.type = EqTextFilter::Other;
      bool hasHz = false;
      for (; k < tok.size(); ++k) {
        const std::string key = upper(tok[k]);
        double v = 0.0;
        if (key == "FC" && k + 1 < tok.size() && number(tok[k + 1], v)) {
          f.hz = v;
          hasHz = true;
          ++k;
        } else if (key == "GAIN" && k + 1 < tok.size() && number(tok[k + 1], v)) {
          f.db = v;
          ++k;
        } else if (key == "Q" && k + 1 < tok.size() && number(tok[k + 1], v)) {
          f.q = v;
          ++k;
        } else if (key == "BW" && k + 2 < tok.size() && upper(tok[k + 1]) == "OCT" && number(tok[k + 2], v)) {
          f.bwOct = v;
          k += 2;
        } else if (key.size() > 2 && key.compare(key.size() - 2, 2, "DB") == 0 && number(key, v) && f.db == 0.0 &&
                   !hasHz) {
          f.slopeDb = v;  // "LS 6dB": the shelf's slope, before its figures
        }
      }
      if (!hasHz || f.type == EqTextFilter::Other) {
        skip(line);
        continue;
      }
      out.filters.push_back(f);
      if (out.filters.size() >= kMostFilters) break;
    }
    return out;
  }

  // An EQ of the file's filters. Lines not taken are added to `skipped`.
  VoicingEqSettings toEq(std::vector<std::string>& skipped) const {
    VoicingEqSettings eq;
    eq.on = true;
    const double m = VoicingEqSettings::kMaxDb;
    const auto clampDb = [&](double v, const std::string& line) {
      if (v > m || v < -m) skipped.push_back(line + " (gain limited to +-" + std::to_string(static_cast<int>(m)) + " dB)");
      return std::clamp(v, -m, m);
    };
    eq.gainDb = clampDb(preampDb, "Preamp");
    int n = 0;
    for (const auto& f : filters) {
      const bool gain = f.type == EqTextFilter::Peak || f.type == EqTextFilter::LowShelf ||
                        f.type == EqTextFilter::HighShelf;
      if (!f.on && !gain) {
        skipped.push_back(f.line + " (off)");
        continue;
      }
      if (n >= VoicingEqSettings::kMaxBands) {
        skipped.push_back(f.line + " (more filters than the EQ's 32 bands)");
        continue;
      }
      const auto b = static_cast<size_t>(n++);
      double q = f.q > 0.0 ? f.q : 1.0 / std::sqrt(2.0);
      switch (f.type) {
        case EqTextFilter::LowShelf: eq.type[b] = EqBandType::LowShelf; break;
        case EqTextFilter::HighShelf: eq.type[b] = EqBandType::HighShelf; break;
        case EqTextFilter::LowPass: eq.type[b] = EqBandType::LowPass; break;
        case EqTextFilter::HighPass: eq.type[b] = EqBandType::HighPass; break;
        case EqTextFilter::Notch:
          eq.type[b] = EqBandType::Notch;
          q = f.q > 0.0 ? f.q : 30.0;
          break;
        default: eq.type[b] = EqBandType::Peak; break;
      }
      if (f.type == EqTextFilter::LowShelf || f.type == EqTextFilter::HighShelf)
        q = f.shelfSlope() * VoicingEqSettings::kDefaultQ;
      else if (f.type == EqTextFilter::Peak)
        q = f.peakQ();
      eq.hz[b] = std::clamp(f.hz, VoicingEqSettings::kMinHz, VoicingEqSettings::kMaxHz);
      eq.q[b] = std::clamp(q, VoicingEqSettings::kMinQ, VoicingEqSettings::kMaxQ);
      eq.bandsDb[b] = gain && f.on ? clampDb(f.db, f.line) : 0.0;
      if (!f.on) skipped.push_back(f.line + " (off: kept at 0 dB)");
    }
    // At least one band; the ones past the list as a band added comes.
    eq.count = std::max(1, n);
    for (size_t b = static_cast<size_t>(n); b < static_cast<size_t>(VoicingEqSettings::kMaxBands); ++b) {
      eq.type[b] = EqBandType::Peak;
      eq.hz[b] = VoicingEqSettings::kNewBandHz;
      eq.q[b] = VoicingEqSettings::kDefaultQ;
      eq.bandsDb[b] = 0.0;
    }
    for (const auto& s : this->skipped) skipped.push_back(s);
    return eq;
  }

  // An EQ in the same format.
  static std::string fromEq(const VoicingEqSettings& eq) {
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "Preamp: " << eq.gainDb << " dB\n";
    for (int i = 0; i < eq.count; ++i) {
      const auto b = static_cast<size_t>(i);
      const EqBandType t = eq.type[b];
      double q = eq.q[b];
      const char* name = "PK";
      switch (t) {
        case EqBandType::LowShelf: name = "LSC"; break;
        case EqBandType::HighShelf: name = "HSC"; break;
        case EqBandType::LowPass: name = "LPQ"; break;
        case EqBandType::HighPass: name = "HPQ"; break;
        case EqBandType::Notch: name = "NO"; break;
        default: break;
      }
      if (t == EqBandType::LowShelf || t == EqBandType::HighShelf) {
        // The slope S back to the cookbook's Q at this gain.
        const double A = std::pow(10.0, eq.bandsDb[b] / 40.0);
        const double s = std::min(1.0, eq.q[b] / VoicingEqSettings::kDefaultQ);
        q = 1.0 / std::sqrt((A + 1.0 / A) * (1.0 / s - 1.0) + 2.0);
      }
      o << "Filter " << i + 1 << ": " << (eq.on ? "ON" : "OFF") << " " << name << " Fc " << eq.hz[b] << " Hz";
      if (eqTypeHasGain(t)) o << " Gain " << eq.bandsDb[b] << " dB";
      o << " Q " << std::setprecision(3) << q << std::setprecision(2) << "\n";
    }
    return o.str();
  }
};

} // namespace mp
