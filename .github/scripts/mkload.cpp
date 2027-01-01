// mkload <folder> <ranks> <seconds>: a synthetic organ to time loads with: 24-bit stereo files at 48 kHz, a loop, a release
// after the cue, every pipe tuned a few cents off its recording, in GrandOrgue's format so both programs read it.
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
namespace fs = std::filesystem;
constexpr int kKeys = 56, kFirst = 36, kRate = 48000;
static void p32(std::string& s, uint32_t v) { for (int i = 0; i < 4; ++i) s += static_cast<char>(v >> (8 * i)); }
static void p16(std::string& s, uint16_t v) { s += static_cast<char>(v); s += static_cast<char>(v >> 8); }
static std::string note(int rank, int key, double seconds) {
  const int n = static_cast<int>(seconds * kRate), loopStart = kRate / 2, loopEnd = static_cast<int>(seconds * 0.6 * kRate), cue = loopEnd;
  const double loop = static_cast<double>(loopEnd - loopStart) / kRate;
  const double f0 = std::round(440.0 * std::pow(2.0, (key - 69) / 12.0) * loop) / loop;  // whole periods in the loop
  uint32_t r = static_cast<uint32_t>(rank * 1000 + key) * 2654435761u + 1;
  const auto rnd = [&] { r ^= r << 13; r ^= r >> 17; r ^= r << 5; return static_cast<float>(static_cast<int32_t>(r)) / 2147483648.0f; };
  std::vector<float> x[2]; x[0].assign(n, 0.0f); x[1].assign(n, 0.0f);
  for (int h = 1; h <= 12 && f0 * h < 20000; ++h) {
    const double w = 6.283185307179586 * f0 * h / kRate, a = 0.12 / std::pow(h, 0.8 + 0.1 * (rank % 7));
    for (int c = 0; c < 2; ++c) {
      double re = std::cos(rnd() * 3.0), im = std::sqrt(1 - re * re); const double cr = std::cos(w), ci = std::sin(w); float* o = x[c].data();
      for (int i = 0; i < n; ++i) { o[i] += static_cast<float>(a * im); const double t = re * cr - im * ci; im = re * ci + im * cr; re = t; }
    }
  }
  std::string c = "fmt ";
  p32(c, 16); p16(c, 1); p16(c, 2); p32(c, kRate); p32(c, kRate * 6); p16(c, 6); p16(c, 24);
  c += "smpl"; p32(c, 60);
  for (uint32_t v : {0u, 0u, 20833u, static_cast<uint32_t>(key), 0u, 0u, 0u, 1u, 0u, 0u, 0u, static_cast<uint32_t>(loopStart), static_cast<uint32_t>(loopEnd - 1), 0u, 0u}) p32(c, v);
  c += "cue "; p32(c, 28); p32(c, 1); p32(c, 1); p32(c, cue); c += "data"; p32(c, 0); p32(c, 0); p32(c, cue);
  c += "data"; p32(c, n * 6);
  const size_t at = c.size(); c.resize(at + static_cast<size_t>(n) * 6);
  unsigned char* d = reinterpret_cast<unsigned char*>(&c[at]);
  float low[2] = {0, 0};
  for (int i = 0; i < n; ++i) {
    const float t = static_cast<float>(i) / kRate;
    const float env = i < 4800 ? i / 4800.0f : i < cue ? 1.0f : std::exp(-2.3f * (t - static_cast<float>(cue) / kRate));
    for (int k = 0; k < 2; ++k) {
      low[k] += 0.12f * (rnd() * 0.004f - low[k]);  // wind and room, about -60 dB and darker
      int v = static_cast<int>((x[k][i] * env + low[k] + rnd() * 0.0002f) * 8388607.0f);
      v = v > 8388607 ? 8388607 : v < -8388608 ? -8388608 : v;
      *d++ = v & 0xFF; *d++ = (v >> 8) & 0xFF; *d++ = (v >> 16) & 0xFF;
    }
  }
  std::string f = "RIFF"; p32(f, static_cast<uint32_t>(4 + c.size())); return f + "WAVE" + c;
}
int main(int argc, char** argv) {
  if (argc < 4) return 2;
  const fs::path dir = argv[1]; const int ranks = std::atoi(argv[2]); const double seconds = std::atof(argv[3]);
  fs::create_directories(dir / "LoadBench");
  std::atomic<int> next{0}, bad{0};
  std::vector<std::thread> pool;
  for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency()); ++t) pool.emplace_back([&] {
    for (int j; (j = next++) < ranks * kKeys;) {
      char name[32]; std::snprintf(name, sizeof name, "r%02d-%03d.wav", j / kKeys + 1, j % kKeys + kFirst);
      const std::string f = note(j / kKeys + 1, j % kKeys + kFirst, seconds);
      std::ofstream o(dir / "LoadBench" / name, std::ios::binary); o.write(f.data(), static_cast<std::streamsize>(f.size())); if (!o) ++bad;
    }
  });
  for (auto& t : pool) t.join();
  std::string o; char b[128];
  const auto l = [&](const std::string& s) { o += s + "\r\n"; };
  const auto lf = [&](const char* f, auto... a) { std::snprintf(b, sizeof b, f, a...); l(b); };
  for (const char* s : {"[Organ]", "ChurchName=Load bench", "ChurchAddress=", "OrganBuilder=Bench", "OrganBuildDate=", "OrganComments=", "RecordingDetails=", "HasPedals=N", "NumberOfManuals=1"}) l(s);
  lf("NumberOfRanks=%d", ranks);
  for (const char* s : {"NumberOfWindchestGroups=1", "NumberOfEnclosures=0", "NumberOfTremulants=0", "NumberOfGenerals=0", "NumberOfDivisionalCouplers=0", "NumberOfReversiblePistons=0", "NumberOfPanels=0", "DivisionalsStoreIntermanualCouplers=Y", "DivisionalsStoreIntramanualCouplers=Y", "DivisionalsStoreTremulants=Y", "GeneralsStoreDivisionalCouplers=Y", "CombinationsStoreNonDisplayedDrawstops=N", "AmplitudeLevel=60", "", "[WindchestGroup001]", "Name=Main", "NumberOfEnclosures=0", "NumberOfTremulants=0", "", "[Manual001]", "Name=Manual"}) l(s);
  lf("NumberOfLogicalKeys=%d", kKeys); l("FirstAccessibleKeyLogicalKeyNumber=1"); lf("FirstAccessibleKeyMIDINoteNumber=%d", kFirst); lf("NumberOfAccessibleKeys=%d", kKeys);
  l("MIDIInputNumber=1"); l("Displayed=Y"); lf("NumberOfStops=%d", ranks); l("NumberOfCouplers=0"); l("NumberOfDivisionals=0"); l("NumberOfTremulants=0");
  for (int s = 1; s <= ranks; ++s) lf("Stop%03d=%d", s, s);
  l("");
  for (int r = 1; r <= ranks; ++r) {
    lf("[Rank%03d]", r); lf("Name=Rank %d", r); lf("FirstMidiNoteNumber=%d", kFirst); lf("NumberOfLogicalPipes=%d", kKeys);
    l("WindchestGroup=1"); l("Percussive=N"); l("HarmonicNumber=8"); l("AmplitudeLevel=100");
    for (int k = 0; k < kKeys; ++k) {
      lf("Pipe%03d=LoadBench\\r%02d-%03d.wav", k + 1, r, k + kFirst);
      lf("Pipe%03dPitchTuning=%.2f", k + 1, ((r * 37 + k * 11) % 81 - 40) / 10.0 + 0.05);  // -3.95 to 4.05 cents
    }
    l("");
  }
  for (int s = 1; s <= ranks; ++s) {
    lf("[Stop%03d]", s); lf("Name=Stop %d", s); l("NumberOfRanks=1"); lf("Rank001=%d", s); l("FirstAccessiblePipeLogicalKeyNumber=1"); l("FirstAccessiblePipeLogicalPipeNumber=1");
    lf("NumberOfAccessiblePipes=%d", kKeys); l("DefaultToEngaged=N"); l("Displayed=Y"); l("DisplayInInvertedState=N"); l("Function=Input"); l("");
  }
  std::ofstream(dir / "LoadBench.organ", std::ios::binary) << o;
  std::printf("%d files, %d bad\n", ranks * kKeys, bad.load());
  return bad.load() != 0;
}
