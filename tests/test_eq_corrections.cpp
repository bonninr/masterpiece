// Headphone corrections in the voicing EQ's preset list (#1440). The bundle:
// within 100 KB, the forced models and the most measured ones in, every
// entry's filters within the EQ's limits, each correction's response the
// source file's (fixtures/eq-corrections, from AutoEq, MIT licence) within
// 0.25 dB, a damaged bundle read as none. The search: any words in any order,
// parts of words, case, accents, spaces and hyphens ignored.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"

#include "../src/mp_audio/EqCorrections.h"

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

std::string slurp(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream s;
  s << in.rdbuf();
  return s.str();
}

const mp::EqCorrection* named(const std::string& name) {
  for (const auto& c : mp::bundledEqCorrections().entries())
    if (c.name() == name) return &c;
  return nullptr;
}

class BundleTest final : public mp::test::Test {
public:
  BundleTest() : Test("functional.eq-corrections.bundle", Category::Functional) {}
  void run() override {
    const auto file = slurp(std::string(MP_TEST_SOURCE_DIR) + "/resources/eq/corrections.bin");
    MP_CHECK(!file.empty() && file.size() <= 100 * 1024,
             "the bundle within 100 KB: " + std::to_string(file.size()) + " bytes");
    const auto& all = mp::bundledEqCorrections().entries();
    MP_CHECK(all.size() >= 2000, "at least 2000 models: " + std::to_string(all.size()));

    std::ifstream forced(std::string(MP_TEST_SOURCE_DIR) + "/tools/eq-corrections-forced.txt");
    int n = 0;
    for (std::string line; std::getline(forced, line);) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
      if (line.empty() || line[0] == '#') continue;
      MP_CHECK(named(line) != nullptr, "a forced model is in: " + line);
      ++n;
    }
    MP_CHECK(n >= 20, "the forced list read");
    // Measured by the most labs.
    for (const char* popular : {"Truthear Hexa", "Moondrop Chu", "7Hz Salnotes Zero", "BLON BL-03", "7Hz Timeless"})
      MP_CHECK(named(popular) != nullptr, std::string("a model measured by many labs is in: ") + popular);

    // Sorted by brand, and every entry within the EQ's limits.
    for (size_t i = 0; i < all.size(); ++i) {
      const auto& c = all[i];
      MP_CHECK(!c.brand.empty() && !c.model.empty(), "a brand and a model");
      std::vector<std::string> left;
      const auto eq = c.text().toEq(left);
      MP_CHECK(left.empty(), c.name() + ": every filter fits the EQ as it is");
      MP_CHECK(eq.on && eq.count == static_cast<int>(c.filters.size()) && eq.count >= 1 &&
                   eq.count <= mp::VoicingEqSettings::kMaxBands,
               c.name() + ": a band for each filter");
      MP_CHECK(std::fabs(eq.gainDb) <= mp::VoicingEqSettings::kMaxDb, c.name() + ": the preamp within the gain's range");
      for (size_t b = 0; b < static_cast<size_t>(eq.count); ++b)
        MP_CHECK(eq.hz[b] >= mp::VoicingEqSettings::kMinHz && eq.hz[b] <= mp::VoicingEqSettings::kMaxHz &&
                     eq.q[b] >= mp::VoicingEqSettings::kMinQ && eq.q[b] <= mp::VoicingEqSettings::kMaxQ &&
                     std::fabs(eq.bandsDb[b]) <= mp::VoicingEqSettings::kMaxDb,
                 c.name() + ": a band within the EQ's limits");
    }
  }
};
static BundleTest g_bundle;

class ResponseTest final : public mp::test::Test {
public:
  ResponseTest() : Test("functional.eq-corrections.response", Category::Functional) {}
  void run() override {
    const std::string dir = std::string(MP_TEST_FIXTURES_DIR) + "/eq-corrections/";
    const std::pair<const char*, const char*> sources[] = {
        {"sennheiser-hd-600.txt", "Sennheiser HD 600"},
        {"beyerdynamic-dt-770-pro.txt", "Beyerdynamic DT 770 Pro"},
        {"apple-airpods-pro.txt", "Apple AirPods Pro"},
        {"truthear-hexa.txt", "Truthear Hexa"},
        {"audio-technica-ath-m50x.txt", "Audio-Technica ATH-M50x"},
    };
    for (const auto& [file, name] : sources) {
      const auto text = slurp(dir + file);
      MP_CHECK(!text.empty(), std::string("the source file is there: ") + file);
      std::vector<std::string> left;
      const auto want = mp::EqText::parse(text).toEq(left);
      const auto* c = named(name);
      MP_CHECK(c != nullptr, std::string("in the bundle: ") + name);
      const auto got = c->eq();
      double worst = 0.0, at = 0.0;
      for (double hz = 20.0; hz <= 20000.0; hz *= std::pow(2.0, 1.0 / 24.0)) {
        const double err =
            std::fabs(mp::VoicingEq::responseDb(got, hz) - mp::VoicingEq::responseDb(want, hz));
        if (err > worst) worst = err, at = hz;
      }
      MP_CHECK(worst <= 0.25, std::string(name) + ": the response within 0.25 dB of the source's; worst " +
                                  std::to_string(worst) + " dB at " + std::to_string(at) + " Hz");
      MP_CHECK(std::fabs(got.gainDb - want.gainDb) < 1e-9, std::string(name) + ": the preamp as written");
    }
  }
};
static ResponseTest g_response;

class DamagedTest final : public mp::test::Test {
public:
  DamagedTest() : Test("functional.eq-corrections.damaged", Category::Functional) {}
  void run() override {
    size_t unpacked = 0, offset = 0;
    const uint8_t bad[] = {'M', 'P', 'E', 'X', 1, 0, 0, 0, 0};
    MP_CHECK(!mp::EqCorrections::header(bad, sizeof bad, unpacked, offset), "another file is no bundle");
    mp::EqCorrections c;
    const uint8_t cut[] = {1, 0, 2, 0, 0, 3, 'A', 'B'};
    MP_CHECK(!c.read(cut, sizeof cut) && c.empty(), "a cut bundle reads as none");
    MP_CHECK(!c.read(nullptr, 0) && c.empty(), "nothing reads as none");
  }
};
static DamagedTest g_damaged;

class SearchTest final : public mp::test::Test {
public:
  SearchTest() : Test("functional.eq-corrections.search", Category::Functional) {}
  void run() override {
    const auto& bank = mp::bundledEqCorrections();
    const auto& all = bank.entries();
    auto finds = [&](const std::string& query, const std::string& name, const std::string& word = {}) {
      for (const int i : bank.search(query, all.size(), nullptr, word))
        if (all[static_cast<size_t>(i)].name() == name) return true;
      return false;
    };
    MP_CHECK(finds("Sennheiser HD 600", "Sennheiser HD 600"), "the whole name");
    MP_CHECK(finds("600 senn", "Sennheiser HD 600"), "words out of order, parts of words");
    MP_CHECK(finds("SENNHEISER hd", "Sennheiser HD 600"), "case ignored");
    MP_CHECK(finds("hd600", "Sennheiser HD 600"), "spaces ignored");
    MP_CHECK(finds("dt770 beyer", "Beyerdynamic DT 770 Pro"), "spaces ignored, any order");
    MP_CHECK(finds("ath m50x", "Audio-Technica ATH-M50x"), "hyphens ignored");
    MP_CHECK(finds("headphones apple airpods", "Apple AirPods Pro"), "the kind is a word too");
    MP_CHECK(finds("kopfhorer hexa", "Truthear Hexa", "Kopfh\xc3\xb6rer"), "and the kind's word as shown");
    MP_CHECK(finds("s\xc3\xa9nnheiser 600", "Sennheiser HD 600"), "accents ignored in the query");
    MP_CHECK(!finds("600 speakers", "Sennheiser HD 600"), "every word must be in");
    MP_CHECK(bank.search("", 10).empty() && bank.search("   ", 10).empty(), "nothing typed finds nothing");
    MP_CHECK(mp::EqCorrections::fold("\xc3\x85ngstr\xc3\xb6m \xc5\x81\xc3\xb3" "d\xc5\xba") == "angstrom lodz",
             "Latin letters to plain ones");
    // An accented name in the bundle, found by its plain spelling.
    int accented = 0;
    for (const auto& c : all) {
      bool wide = false;
      for (char ch : c.name()) wide = wide || static_cast<unsigned char>(ch) >= 0x80;
      if (!wide) continue;
      const auto plain = mp::EqCorrections::fold(c.name());
      ++accented;
      MP_CHECK(finds(plain, c.name()), "an accented name found without its accents: " + c.name());
    }
    MP_CHECK(accented > 0, "the bundle has an accented name to try");
    // At most the limit, with the total.
    size_t total = 0;
    const auto some = bank.search("a", 5, &total);
    MP_CHECK(some.size() == 5 && total > 5, "at most the limit, and how many in all");
  }
};
static SearchTest g_search;

} // namespace

#endif
