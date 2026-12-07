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
  std::printf(failures ? "%d failed\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
