// Ready-made corrections for headphones in the voicing EQ's preset list
// (#1440): AutoEq's parametric correction for each model (MIT licence; see
// resources/eq/AutoEq-LICENCE.txt), bundled in resources/eq/corrections.bin
// by tools/gen-eq-corrections.py, which describes the format.
//
// Each figure is the source's own: hertz whole, gains in tenths of a
// decibel, Q in hundredths. Chosen, a correction is read as an imported
// Equalizer APO file is (EqText.h): its preamp the EQ's gain, each filter a
// band of its own.
//
// The search takes any words in any order, each a part of the kind, the brand
// or the model, case and accents ignored, spaces and hyphens too ("hd600",
// "600 senn", "yamaha headphones").
//
// JUCE-free: the tests read the bundle unpacked. EqCorrectionsBundle.cpp
// unpacks the one in the program.
#pragma once

#include "EqText.h"
#include "VoicingEq.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace mp {

struct EqCorrection {
  enum Kind : uint8_t { Headphones = 0, Speakers = 1 };
  struct Filter {
    uint8_t type = 0;      // 0 peak, 1 low shelf, 2 high shelf
    uint16_t hz = 1000;
    int16_t gainTenths = 0;
    uint16_t qHundredths = 71;
  };
  Kind kind = Headphones;
  std::string brand, model;
  int16_t preampTenths = 0;
  std::vector<Filter> filters;

  std::string name() const { return brand + " " + model; }

  // As an Equalizer APO file reads.
  EqText text() const {
    EqText t;
    t.preampDb = preampTenths / 10.0;
    for (const auto& f : filters) {
      EqTextFilter x;
      x.type = f.type == 1 ? EqTextFilter::LowShelf : f.type == 2 ? EqTextFilter::HighShelf : EqTextFilter::Peak;
      x.typeName = f.type == 1 ? "LSC" : f.type == 2 ? "HSC" : "PK";
      x.hz = f.hz;
      x.db = f.gainTenths / 10.0;
      x.q = f.qHundredths / 100.0;
      x.line = x.typeName;
      t.filters.push_back(x);
    }
    return t;
  }
  // The EQ it sets: on, the preamp its gain, a band for each filter.
  VoicingEqSettings eq() const {
    std::vector<std::string> skipped;
    return text().toEq(skipped);
  }
};

class EqCorrections {
public:
  static constexpr int kVersion = 1;

  // The container: "MPEQ", the version, the size unpacked, then the zlib
  // stream. False when it is not one.
  static bool header(const uint8_t* data, size_t size, size_t& unpackedSize, size_t& offset) {
    if (data == nullptr || size < 9 || std::memcmp(data, "MPEQ", 4) != 0 || data[4] != kVersion) return false;
    unpackedSize = static_cast<size_t>(data[5]) | static_cast<size_t>(data[6]) << 8 |
                   static_cast<size_t>(data[7]) << 16 | static_cast<size_t>(data[8]) << 24;
    offset = 9;
    return true;
  }

  // The entries from the unpacked bytes. False, and nothing, when they do not
  // read to the end.
  bool read(const uint8_t* data, size_t size) {
    entries_.clear();
    Reader r{data, size};
    const int brandCount = r.u16(), count = r.u16();
    std::vector<std::string> brands;
    std::string prev;
    for (int i = 0; i < brandCount && r.ok; ++i) {
      prev = r.shared(prev);
      brands.push_back(prev);
    }
    const auto col = [&r] { return r.column(); };
    const Column kind = col(), brand = col(), share = col(), len = col(), filters = col(), preamp = col(),
                 text = col(), type = col(), hzLo = col(), hzHi = col(), gainLo = col(), gainHi = col(),
                 qLo = col(), qHi = col();
    const auto n = static_cast<size_t>(count);
    if (!r.ok || r.at != size || brands.empty() || kind.size != n || brand.size != n || share.size != n ||
        len.size != n || filters.size != n || preamp.size != n)
      return false;
    size_t nFilters = 0;
    for (size_t i = 0; i < n; ++i) nFilters += filters.data[i];
    for (const Column* c : {&type, &hzLo, &hzHi, &gainLo, &gainHi, &qLo, &qHi})
      if (c->size != nFilters) return false;
    std::vector<EqCorrection> out;
    out.reserve(n);
    size_t b = 0, t = 0, f = 0;
    prev.clear();
    for (size_t i = 0; i < n; ++i) {
      if (brand.data[i] != 0) {
        b += brand.data[i];
        prev.clear();
      }
      const size_t keep = share.data[i], add = len.data[i];
      if (b >= brands.size() || keep > prev.size() || t + add > text.size) return false;
      EqCorrection c;
      c.kind = kind.data[i] == 1 ? EqCorrection::Speakers : EqCorrection::Headphones;
      c.brand = brands[b];
      prev = prev.substr(0, keep) + std::string(reinterpret_cast<const char*>(text.data + t), add);
      t += add;
      c.model = prev;
      c.preampTenths = static_cast<int16_t>(-static_cast<int>(preamp.data[i]));
      int peak = 0;
      for (size_t k = 0; k < filters.data[i]; ++k, ++f) {
        EqCorrection::Filter x;
        x.type = type.data[f];
        int hz = hzLo.data[f] | hzHi.data[f] << 8;
        if (x.type == 0) hz = peak += hz;  // a peak after another: the hertz above it
        if (x.type > 2 || hz <= 0 || hz > 65535) return false;
        x.hz = static_cast<uint16_t>(hz);
        x.gainTenths = static_cast<int16_t>(static_cast<uint16_t>(gainLo.data[f] | gainHi.data[f] << 8));
        x.qHundredths = static_cast<uint16_t>(qLo.data[f] | qHi.data[f] << 8);
        if (x.qHundredths == 0) return false;
        c.filters.push_back(x);
      }
      out.push_back(std::move(c));
    }
    if (t != text.size) return false;
    entries_ = std::move(out);
    return true;
  }

  const std::vector<EqCorrection>& entries() const { return entries_; }
  bool empty() const { return entries_.empty(); }

  // Lower case, accents off: Latin letters to their plain ones.
  static std::string fold(const std::string& s) {
    // U+00C0 to U+00FF, then U+0100 to U+017F.
    static const char* latin1 = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    static const char* extA = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOo"
                              "RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
      const auto c = static_cast<unsigned char>(s[i]);
      if (c < 0x80) {
        out += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
        continue;
      }
      if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        const unsigned cp = (c & 0x1Fu) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
        char plain = 0;
        if (cp >= 0xC0 && cp <= 0xFF) plain = latin1[cp - 0xC0];
        else if (cp >= 0x100 && cp <= 0x17F) plain = extA[cp - 0x100];
        if (plain != 0) {
          out += static_cast<char>(plain >= 'A' && plain <= 'Z' ? plain + 32 : plain);
          ++i;
          continue;
        }
      }
      out += static_cast<char>(c);
    }
    return out;
  }

  // The entries every word of `query` is part of, in the list's order; at
  // most `limit`, and `total` all of them. An empty query finds none. Each
  // kind is found by its English word and by the one given for it here, the
  // word shown.
  std::vector<int> search(const std::string& query, size_t limit, size_t* total = nullptr,
                          const std::string& headphonesWord = {}, const std::string& speakersWord = {}) const {
    std::vector<std::string> words;
    {
      std::string w;
      for (char ch : fold(query) + " ") {
        if (ch == ' ' || ch == '\t' || ch == ',') {
          if (!w.empty()) words.push_back(squeeze(w));
          w.clear();
        } else {
          w += ch;
        }
      }
    }
    std::vector<int> found;
    size_t all = 0;
    if (!words.empty()) {
      const std::string kinds[2] = {"headphones " + fold(headphonesWord), "speakers " + fold(speakersWord)};
      for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& e = entries_[i];
        const std::string hay = kinds[e.kind == EqCorrection::Speakers ? 1 : 0] + " " + fold(e.brand) + " " +
                                fold(e.model);
        const std::string flat = squeeze(hay);
        bool all_in = true;
        for (const auto& w : words)
          if (!w.empty() && flat.find(w) == std::string::npos) {
            all_in = false;
            break;
          }
        if (!all_in) continue;
        if (found.size() < limit) found.push_back(static_cast<int>(i));
        ++all;
      }
    }
    if (total != nullptr) *total = all;
    return found;
  }

  // Without spaces and hyphens: "HD 600" and "hd600" alike.
  static std::string squeeze(const std::string& s) {
    std::string out;
    for (char c : s)
      if (c != ' ' && c != '-' && c != '\t') out += c;
    return out;
  }

private:
  struct Column {
    const uint8_t* data = nullptr;
    size_t size = 0;
  };
  struct Reader {
    const uint8_t* data;
    size_t size;
    size_t at = 0;
    bool ok = true;
    bool need(size_t n) {
      if (!ok || size - at < n) ok = false;
      return ok;
    }
    int u8() { return need(1) ? data[at++] : 0; }
    int u16() {
      const int lo = u8();
      return lo | u8() << 8;
    }
    Column column() {
      Column c;
      if (!need(4)) return c;
      const size_t n = static_cast<size_t>(data[at]) | static_cast<size_t>(data[at + 1]) << 8 |
                       static_cast<size_t>(data[at + 2]) << 16 | static_cast<size_t>(data[at + 3]) << 24;
      at += 4;
      if (!need(n)) return c;
      c.data = data + at;
      c.size = n;
      at += n;
      return c;
    }
    std::string shared(const std::string& prev) {
      const size_t keep = static_cast<size_t>(u8()), add = static_cast<size_t>(u8());
      if (!need(add) || keep > prev.size()) {
        ok = false;
        return {};
      }
      std::string s = prev.substr(0, keep) + std::string(reinterpret_cast<const char*>(data + at), add);
      at += add;
      return s;
    }
  };
  std::vector<EqCorrection> entries_;
};

// The program's bundle, unpacked on first use (EqCorrectionsBundle.cpp);
// empty when the build has none.
const EqCorrections& bundledEqCorrections();

} // namespace mp
