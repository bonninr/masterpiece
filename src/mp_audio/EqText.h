// A room correction as parametric filters (#1433), in the Equalizer APO text
// format that Room EQ Wizard, AutoEQ and many DSPs read and write:
//
//   Preamp: -6.2 dB
//   Filter 1: ON LSC Fc 105 Hz Gain 5.5 dB Q 0.70
//   Filter 2: ON PK Fc 210 Hz Gain -3.1 dB Q 1.41
//   Filter 3: ON HS 12dB Fc 8000 Hz Gain 2 dB
//   Filter 4: ON PK Fc 1000 Hz Gain 2 dB BW Oct 1.0
//
// Read into an output's EQ: the preamp its gain, a low shelf its first band,
// a high shelf its last, the peaks the eight between, in the file's order.
// What the EQ cannot hold (more filters than its bands, low-pass, high-pass,
// notch, unknown lines) is named in `skipped`; an OFF filter keeps its
// frequency and width at 0 dB, and is named too. Written back out in the same
// format, for a second program or a backup.
//
// Every filter is the RBJ cookbook's, as Equalizer APO's: a shelf's Q is
// turned into the EQ's slope exactly, up to the steepest shelf without a
// bump (Q 0.71), which is what the EQ draws.
//
// JUCE-free: the tests drive it without audio.
#pragma once
#include "VoicingEq.h"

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
  enum Type { Peak, LowShelf, HighShelf, Other };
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
    v = std::strtod(s.c_str(), &end);
    return end != s.c_str() && std::isfinite(v);
  }

  static EqText parse(const std::string& text) {
    EqText out;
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
        else out.skipped.push_back(line);
        continue;
      }
      if (head.rfind("FILTER", 0) != 0) {
        out.skipped.push_back(line);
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
        out.skipped.push_back(line);
        continue;
      }
      f.typeName = upper(tok[k++]);
      const std::string& t = f.typeName;
      if (t == "PK" || t == "PEQ" || t == "MODAL") f.type = EqTextFilter::Peak;
      else if (t == "LS" || t == "LSC" || t == "LSQ") f.type = EqTextFilter::LowShelf;
      else if (t == "HS" || t == "HSC" || t == "HSQ") f.type = EqTextFilter::HighShelf;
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
        out.skipped.push_back(line);
        continue;
      }
      out.filters.push_back(f);
    }
    return out;
  }

  // Into `eq`, which keeps nothing of what it held. Lines not taken are
  // added to `skipped`.
  VoicingEqSettings toEq(std::vector<std::string>& skipped) const {
    VoicingEqSettings eq;
    eq.on = true;
    const double m = VoicingEqSettings::kMaxDb;
    const auto clampDb = [&](double v, const std::string& line) {
      if (v > m || v < -m) skipped.push_back(line + " (gain limited to +-12 dB)");
      return std::clamp(v, -m, m);
    };
    eq.gainDb = clampDb(preampDb, "Preamp");
    const auto place = [&](size_t band, const EqTextFilter& f, double q) {
      eq.hz[band] = std::clamp(f.hz, VoicingEqSettings::kMinHz, VoicingEqSettings::kMaxHz);
      eq.q[band] = std::clamp(q, VoicingEqSettings::kMinQ, VoicingEqSettings::kMaxQ);
      eq.bandsDb[band] = f.on ? clampDb(f.db, f.line) : 0.0;
      if (!f.on) skipped.push_back(f.line + " (off: kept at 0 dB)");
    };
    constexpr size_t kLast = VoicingEqSettings::kBands - 1;
    bool low = false, high = false;
    size_t peak = 1;
    for (const auto& f : filters) {
      if (f.type == EqTextFilter::LowShelf && !low) {
        place(0, f, f.shelfSlope() * VoicingEqSettings::kDefaultQ);
        low = true;
      } else if (f.type == EqTextFilter::HighShelf && !high) {
        place(kLast, f, f.shelfSlope() * VoicingEqSettings::kDefaultQ);
        high = true;
      } else if (f.type == EqTextFilter::Peak && peak < kLast) {
        place(peak++, f, f.peakQ());
      } else {
        skipped.push_back(f.line + " (more filters than the EQ's bands)");
      }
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
    for (int i = 0; i < VoicingEqSettings::kBands; ++i) {
      const auto b = static_cast<size_t>(i);
      const bool shelf = i == 0 || i == VoicingEqSettings::kBands - 1;
      double q = eq.q[b];
      if (shelf) {
        // The slope S back to the cookbook's Q at this gain.
        const double A = std::pow(10.0, eq.bandsDb[b] / 40.0);
        const double s = std::min(1.0, eq.q[b] / VoicingEqSettings::kDefaultQ);
        q = 1.0 / std::sqrt((A + 1.0 / A) * (1.0 / s - 1.0) + 2.0);
      }
      o << "Filter " << i + 1 << ": " << (eq.on ? "ON" : "OFF") << " "
        << (i == 0 ? "LSC" : shelf ? "HSC" : "PK") << " Fc " << eq.hz[b] << " Hz Gain " << eq.bandsDb[b]
        << " dB Q " << std::setprecision(3) << q << std::setprecision(2) << "\n";
    }
    return o.str();
  }
};

} // namespace mp
