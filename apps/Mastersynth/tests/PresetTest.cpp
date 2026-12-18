// Expands every data/*.synth.organ as the app does and checks it: every stop
// type and style known, every rank with pipes, every pipe audible in pitch.
//   ms-presettest <data dir>
#include <cmath>
#include <cstdio>

#include "StopTypes.h"
#include "SynthOrgan.h"

using namespace mastersynth;

int main(int argc, char** argv) {
  const juce::File dir(argc > 1 ? juce::String(argv[1]) : juce::String(MS_SOURCE_DIR "/data"));
  organ::StopTypes types;
  if (!types.load(dir)) {
    std::printf("FAIL no pipe data in %s\n", dir.getFullPathName().toRawUTF8());
    return 1;
  }
  int failures = 0;
  for (const auto& src : dir.findChildFiles(juce::File::findFiles, false, "*.synth.organ")) {
    const auto stem = src.getFileName().upToFirstOccurrenceOf(".synth.organ", false, true).toStdString();
    const auto ex = organ::expand(src.loadFileAsString(), types, stem);
    int pipes = 0, empty = 0, badPitch = 0;
    double lo = 1e9, hi = 0;
    for (const auto& [key, rank] : ex.ranks) {
      if (rank.empty()) ++empty;
      for (const auto& [k, p] : rank) {
        ++pipes;
        lo = std::min(lo, static_cast<double>(p.f0));
        hi = std::max(hi, static_cast<double>(p.f0));
        if (!(p.f0 > 15.0f && p.f0 < 20000.0f)) ++badPitch;
      }
    }
    const bool ok = ex.unknownTypes.empty() && empty == 0 && badPitch == 0 && pipes > 0;
    failures += ok ? 0 : 1;
    std::printf("%s %-22s %3d ranks %5d pipes  %6.1f-%7.1f Hz", ok ? "ok  " : "FAIL", stem.c_str(),
                static_cast<int>(ex.ranks.size()), pipes, lo, hi);
    for (const auto& t : ex.unknownTypes) std::printf("  unknown: %s", t.c_str());
    if (empty) std::printf("  empty ranks: %d", empty);
    if (badPitch) std::printf("  out of range: %d", badPitch);
    std::printf("\n");
  }
  // The editor's rank keys: each one changes the pipe it should.
  {
    const auto one = [&](const std::string& keys) {
      const std::string src = "[Organ]\nName=t\n\n[Rank001]\nName=r\nStopType=Principal\nFootage=8\n"
                              "FirstMidiNoteNumber=36\nNumberOfLogicalPipes=61\n" + keys;
      const auto ex = organ::expand(juce::String(src), types, "t");
      const auto r = ex.ranks.find("t/Rank001.wav");
      return r == ex.ranks.end() || r->second.count(60) == 0 ? ms::PipeParams{} : r->second.at(60);
    };
    const auto base = one("");
    struct Check { const char* name; bool ok; };
    const auto tilt = one("TiltDb=3\n"), even = one("EvenDb=-12\n"), harm = one("Harmonics=4\n"),
               att = one("Attack=2\n"), chiff = one("ChiffDb=6\n"), wind = one("WindDb=6\n"),
               cel = one("CelesteCents=10\n"), rel = one("Release=2\n");
    const auto near = [](double a, double b) { return std::abs(a - b) < 1e-3 * std::max(1.0, std::abs(b)); };
    const Check checks[] = {
        {"TiltDb", tilt.hDb[3] - base.hDb[3] > tilt.hDb[0] - base.hDb[0] + 5.0},
        {"EvenDb", even.hDb[1] - base.hDb[1] < even.hDb[2] - base.hDb[2] - 10.0},
        {"Harmonics", harm.harmonics == std::min(4, base.harmonics)},
        {"Attack", near(att.tau1, 2.0 * base.tau1)},
        {"ChiffDb", chiff.chiffDb > base.chiffDb || near(chiff.chiffDb, base.chiffDb + 6.0)},
        {"WindDb", wind.windDb > base.windDb},
        {"CelesteCents", near(cel.f0 / base.f0, std::pow(2.0, 10.0 / 1200.0))},
        {"Release", rel.releaseSeconds > base.releaseSeconds},
    };
    for (const auto& c : checks) {
      std::printf("%s rank key %s\n", c.ok ? "ok  " : "FAIL", c.name);
      failures += c.ok ? 0 : 1;
    }
  }
  // The organ's ID comes from its file name, so its saved settings survive
  // an edit; another file gets another ID, and a written ID wins.
  {
    const auto idIn = [&](const std::string& src, const std::string& stem) {
      const auto odf = organ::expand(juce::String(src), types, stem).odf;
      const auto at = odf.find("UniqueOrganID=");
      return at == std::string::npos ? std::string() : odf.substr(at + 14, odf.find('\n', at) - at - 14);
    };
    const std::string a = "[Organ]\nName=t\nSynthStyle=german-romantic\n";
    const std::string b = "[Organ]\nName=t2\nSynthStyle=french-symphonic\n";
    const struct { const char* name; bool ok; } checks[] = {
        {"stable ID", !idIn(a, "x").empty() && idIn(a, "x") == idIn(b, "x")},
        {"own ID per file", idIn(a, "x") != idIn(a, "y")},
        {"written ID", idIn(a + "UniqueOrganID=42\n", "x") == "42"},
    };
    for (const auto& c : checks) {
      std::printf("%s %s\n", c.ok ? "ok  " : "FAIL", c.name);
      failures += c.ok ? 0 : 1;
    }
  }
  std::printf(failures ? "%d failed\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
