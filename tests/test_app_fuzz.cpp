// The fuzz part of the app walk (probe.app.fuzz). It tries to break the
// program the way a damaged download, a careless click or a hostile network
// would. Each case feeds one broken input or one badly timed action. After
// each case the fuzz checks that the program still answers, still plays and
// left nothing damaged behind.
//
// MP_APPWALK_OUT=<folder> runs it. The evidence goes to <folder>/fuzz:
// cases.jsonl (one line per case), report.html, summary.json, progress.txt
// and the inputs of every case that found something.
//
// MP_APPWALK_FUZZ_FROM=<n> starts at case n. The runner uses it to go on
// after a crash. MP_APPWALK_FUZZ_ONLY=<family,...> runs some families only.
// MP_APPWALK_FUZZ_SEED changes the random inputs. MP_PROBE_ODF names a real
// organ for the load, cancel and shutdown cases. MP_APPWALK_FUZZ_BOMB_MB sets
// the size of the archive bomb (0 leaves it out).
#include "MpTest.h"

// JUCE defines the platform macros, so it comes before the guard below.
#include <juce_core/juce_core.h>

#if defined(MP_TEST_HAS_AUDIO) && (JUCE_WINDOWS || JUCE_LINUX)

#include "../src/mp_audio/Convolver.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/EqText.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/RoomCorrection.h"
#include "../src/mp_control/ConsoleProfile.h"
#include "../src/mp_control/GrandOrgueMidi.h"
#include "../src/mp_control/GrandOrgueSettings.h"
#include "../src/mp_control/MidiMap.h"
#include "../src/mp_core/Temperament.h"
#include "../src/mp_core/TestSound.h"
#include "../src/mp_jorgan/JOrganDisposition.h"
#include "../src/mp_ui/BmpImage.h"
#include "../src/mp_ui/ConsoleProfiles.h"
#include "../src/mp_ui/Mobile.h"
#include "../src/mp_ui/Ui.h"
#ifdef MP_TEST_HAS_SCORE
#include "../src/mp_ui/ScorePanel.h"
#endif
#ifdef MP_TEST_HAS_API
#include "../src/mp_api/ApiServer.h"
#include "../src/mp_api/ControlProtocol.h"
#include "../src/mp_api/OscTransport.h"
#include "../src/mp_api/SysexTransport.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if JUCE_LINUX
#include <unistd.h>
#endif

namespace juce::detail {
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages);
}

#if JUCE_WINDOWS
// The resident memory of the process, without windows.h in this file.
struct MpFuzzMemoryCounters {
  unsigned long cb, pageFaultCount;
  size_t peakWorkingSet, workingSet, a, b, c, d, pagefile, peakPagefile;
};
extern "C" __declspec(dllimport) void* __stdcall GetCurrentProcess();
extern "C" __declspec(dllimport) int __stdcall K32GetProcessMemoryInfo(void*, MpFuzzMemoryCounters*, unsigned long);
#endif

#ifdef MP_TEST_HAS_API
namespace mp::api {
// The protocol's SysEx header, for messages the transport takes as its own.
inline std::vector<uint8_t> fuzzSysexHeader() { return std::vector<uint8_t>(std::begin(sysex::kHeader), std::end(sysex::kHeader)); }
}  // namespace mp::api
#endif

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
using Bytes = std::vector<uint8_t>;

int envInt(const char* name, int fallback) {
  const char* v = std::getenv(name);
  return v != nullptr && *v != 0 ? std::atoi(v) : fallback;
}

juce::String envStr(const char* name) {
  const char* v = std::getenv(name);
  return v != nullptr ? juce::String::fromUTF8(v) : juce::String();
}

void pump(int ms) {
  const auto end = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(ms);
  while (juce::Time::getMillisecondCounter() < end)
    if (!juce::detail::dispatchNextMessageOnSystemQueue(true)) juce::Thread::sleep(2);
}

template <typename Done>
bool pumpUntil(Done done, int ms) {
  const auto end = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(ms);
  while (!done()) {
    if (juce::Time::getMillisecondCounter() >= end) return false;
    if (!juce::detail::dispatchNextMessageOnSystemQueue(true)) juce::Thread::sleep(2);
  }
  return true;
}

double rssMb() {
#if JUCE_LINUX
  std::ifstream f("/proc/self/statm");
  long pages = 0, resident = 0;
  f >> pages >> resident;
  return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / 1048576.0;
#else
  MpFuzzMemoryCounters m{};
  m.cb = sizeof(m);
  return K32GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof(m)) ? static_cast<double>(m.workingSet) / 1048576.0 : 0.0;
#endif
}

// ---- random inputs ---------------------------------------------------------

struct Rng {
  std::mt19937_64 g;
  explicit Rng(uint64_t seed) : g(seed) {}
  uint64_t next() { return g(); }
  int below(int n) { return n <= 0 ? 0 : static_cast<int>(g() % static_cast<uint64_t>(n)); }
  double unit() { return static_cast<double>(g() >> 11) * (1.0 / 9007199254740992.0); }
  bool chance(double p) { return unit() < p; }
  Bytes bytes(size_t n) {
    Bytes b(n);
    for (auto& x : b) x = static_cast<uint8_t>(g());
    return b;
  }
  template <typename T>
  const T& pick(const std::vector<T>& v) { return v[static_cast<size_t>(below(static_cast<int>(v.size())))]; }
};

Bytes readBytes(const juce::File& f) {
  juce::MemoryBlock m;
  f.loadFileAsData(m);
  const auto* p = static_cast<const uint8_t*>(m.getData());
  return Bytes(p, p + m.getSize());
}

bool writeBytes(const juce::File& f, const Bytes& b) {
  f.getParentDirectory().createDirectory();
  if (f.isDirectory()) f.deleteRecursively();
  f.deleteFile();
  juce::FileOutputStream s(f);
  if (!s.openedOk()) return false;
  if (!b.empty()) s.write(b.data(), b.size());
  s.flush();
  return !s.getStatus().failed();
}

Bytes toBytes(const std::string& s) { return Bytes(s.begin(), s.end()); }
std::string toText(const Bytes& b) { return std::string(b.begin(), b.end()); }

Bytes truncated(Bytes b, double share) {
  b.resize(static_cast<size_t>(static_cast<double>(b.size()) * share));
  return b;
}

Bytes flipped(Bytes b, Rng& r, int bits, size_t from = 0, size_t to = SIZE_MAX) {
  to = std::min(to, b.size());
  if (to <= from) return b;
  for (int i = 0; i < bits; ++i) b[from + r.next() % (to - from)] ^= static_cast<uint8_t>(1u << r.below(8));
  return b;
}

Bytes spliced(Bytes b, Rng& r, const Bytes& insert, int times) {
  for (int i = 0; i < times; ++i) {
    const size_t at = b.empty() ? 0 : static_cast<size_t>(r.next() % b.size());
    b.insert(b.begin() + static_cast<std::ptrdiff_t>(at), insert.begin(), insert.end());
  }
  return b;
}

std::vector<std::string> splitLines(const std::string& s) {
  std::vector<std::string> out;
  size_t start = 0;
  for (size_t i = 0; i <= s.size(); ++i)
    if (i == s.size() || s[i] == '\n') {
      out.push_back(s.substr(start, i - start));
      start = i + 1;
    }
  return out;
}

std::string joinLines(const std::vector<std::string>& v) {
  std::string s;
  for (size_t i = 0; i < v.size(); ++i) s += v[i] + (i + 1 < v.size() ? "\n" : "");
  return s;
}

const std::vector<std::string>& numberAttacks() {
  static const std::vector<std::string> v = {
      "0", "-1", "-2147483648", "2147483647", "4294967296", "-4294967297", "9223372036854775807",
      "99999999999999999999999999999999", "1e308", "-1e308", "1e-320", "nan", "NaN", "inf", "-inf", "-0",
      "0x7fffffff", "", " ", "abc", "1 2", "1,5", "1.2.3", "--1", "+", "1e", "\xd9\xa1\xd9\xa2",
      std::string(4000, '9')};
  return v;
}

bool looksNumeric(const std::string& v) {
  if (v.empty()) return false;
  for (char c : v)
    if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E'))
      return false;
  return true;
}

// Replaces `count` numbers of the text with hostile ones: values of "Key=1"
// lines, text of "<Field>1</Field>" elements and "name="1"" attributes.
std::string attackNumbers(const std::string& text, Rng& r, int count) {
  struct Span { size_t at, len; };
  std::vector<Span> spans;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c != '=' && c != '>' && c != '"') continue;
    if (c == '=' && i + 1 < text.size() && text[i + 1] == '"') continue;
    const char end = c == '>' ? '<' : c == '"' ? '"' : '\n';
    size_t j = i + 1;
    while (j < text.size() && text[j] != end && text[j] != '\r' && j - i < 40) ++j;
    if (j >= text.size() || (text[j] != end && text[j] != '\r')) continue;
    const std::string v = text.substr(i + 1, j - i - 1);
    if (looksNumeric(v)) spans.push_back({i + 1, j - i - 1});
  }
  if (spans.empty()) return text;
  std::vector<size_t> chosen;
  if (count <= 0 || count >= static_cast<int>(spans.size()))
    for (size_t k = 0; k < spans.size(); ++k) chosen.push_back(k);
  else
    for (int k = 0; k < count; ++k) chosen.push_back(static_cast<size_t>(r.below(static_cast<int>(spans.size()))));
  std::sort(chosen.begin(), chosen.end());
  chosen.erase(std::unique(chosen.begin(), chosen.end()), chosen.end());
  std::string out = text;
  for (auto it = chosen.rbegin(); it != chosen.rend(); ++it)
    out.replace(spans[*it].at, spans[*it].len, r.pick(numberAttacks()));
  return out;
}

// Paths a definition could name for a sample, a picture or an archive part.
std::vector<std::string> pathAttacks(const juce::File& self) {
  std::vector<std::string> v = {"",
                                ".",
                                "..",
                                "/",
                                "\\",
                                "TestSound",
                                "TestSound/",
                                "nonexistent.wav",
                                "../../../../../../../../etc/passwd",
                                "..\\..\\..\\..\\..\\..\\Windows\\win.ini",
                                "TestSound/../../../../../../../../../tmp/mpfz.wav",
                                std::string(5000, 'a') + ".wav",
                                "TestSound/" + std::string(300, 'b') + ".wav",
                                "TestSound/\x01\x02\x7f.wav",
                                "TestSound/\xff\xfe\xc3\x28.wav",
                                "TestSound/*.wav",
                                "TestSound/?.wav",
                                "TestSound/a:b.wav",
                                "TestSound/con.wav",
                                "C:\\Windows\\System32\\kernel32.dll",
                                "\\\\?\\C:\\nul",
                                "\\\\localhost\\c$\\x.wav",
                                "file:///etc/passwd",
                                "/proc/self/status",
                                self.getFullPathName().toStdString()};
#if JUCE_WINDOWS
  for (const char* d : {"CON", "NUL", "COM1", "LPT1", "AUX", "CONIN$", "TestSound\\aux.wav", "TestSound\\NUL.wav"})
    v.push_back(d);
#else
  for (const char* d : {"/dev/zero", "/dev/urandom", "/dev/null", "/dev/full", "/proc/self/fd/0"}) v.push_back(d);
#endif
  return v;
}

// ---- file builders ---------------------------------------------------------

void put16(Bytes& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v));
  b.push_back(static_cast<uint8_t>(v >> 8));
}
void put32(Bytes& b, uint32_t v) {
  put16(b, v & 0xffff);
  put16(b, v >> 16);
}
void putTag(Bytes& b, const char* t) { b.insert(b.end(), t, t + 4); }
void patch16(Bytes& b, size_t at, uint32_t v) {
  if (at + 2 <= b.size()) {
    b[at] = static_cast<uint8_t>(v);
    b[at + 1] = static_cast<uint8_t>(v >> 8);
  }
}
void patch32(Bytes& b, size_t at, uint32_t v) {
  patch16(b, at, v & 0xffff);
  patch16(b, at + 2, v >> 16);
}
uint32_t get32(const Bytes& b, size_t at) {
  return at + 4 <= b.size() ? static_cast<uint32_t>(b[at] | (b[at + 1] << 8) | (b[at + 2] << 16) | (static_cast<uint32_t>(b[at + 3]) << 24)) : 0;
}

// The offset of a RIFF chunk's header, or SIZE_MAX.
size_t chunkAt(const Bytes& b, const char* id) {
  size_t at = 12;
  int guard = 0;
  while (at + 8 <= b.size() && guard++ < 10000) {
    if (std::equal(id, id + 4, b.begin() + static_cast<std::ptrdiff_t>(at))) return at;
    const uint64_t size = get32(b, at + 4);
    at += 8 + size + (size & 1);
  }
  return SIZE_MAX;
}

struct WavSpec {
  int format = 1, channels = 2, rate = 48000, bits = 16, frames = 4800;
  bool loop = true, cue = true;
  double level = 0.5;
};

Bytes makeWav(const WavSpec& s) {
  const int bytesPer = std::max(1, s.bits / 8);
  Bytes data;
  data.reserve(static_cast<size_t>(s.frames) * static_cast<size_t>(s.channels * bytesPer));
  for (int i = 0; i < s.frames; ++i) {
    const double x = s.level * std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / std::max(1, s.rate));
    for (int c = 0; c < s.channels; ++c) {
      if (s.format == 3 && s.bits == 32) {
        float f = static_cast<float>(x);
        uint32_t u;
        std::memcpy(&u, &f, 4);
        put32(data, u);
      } else if (s.bits == 24) {
        const int v = static_cast<int>(x * 8388607.0);
        data.push_back(static_cast<uint8_t>(v));
        data.push_back(static_cast<uint8_t>(v >> 8));
        data.push_back(static_cast<uint8_t>(v >> 16));
      } else {
        put16(data, static_cast<uint32_t>(static_cast<int16_t>(x * 32767.0)) & 0xffff);
      }
    }
  }
  Bytes b;
  putTag(b, "RIFF");
  put32(b, 0);
  putTag(b, "WAVE");
  putTag(b, "fmt ");
  put32(b, 16);
  put16(b, static_cast<uint32_t>(s.format));
  put16(b, static_cast<uint32_t>(s.channels));
  put32(b, static_cast<uint32_t>(s.rate));
  put32(b, static_cast<uint32_t>(s.rate * s.channels * bytesPer));
  put16(b, static_cast<uint32_t>(s.channels * bytesPer));
  put16(b, static_cast<uint32_t>(s.bits));
  if (s.cue) {
    putTag(b, "cue ");
    put32(b, 4 + 24);
    put32(b, 1);
    put32(b, 1);
    put32(b, static_cast<uint32_t>(s.frames / 2));
    putTag(b, "data");
    put32(b, 0);
    put32(b, 0);
    put32(b, static_cast<uint32_t>(s.frames / 2));
  }
  if (s.loop) {
    putTag(b, "smpl");
    put32(b, 36 + 24);
    for (int i = 0; i < 7; ++i) put32(b, i == 2 ? 1000000000u / static_cast<uint32_t>(std::max(1, s.rate)) : i == 3 ? 60u : 0u);
    put32(b, 1);
    put32(b, 0);
    put32(b, 0);
    put32(b, 0);
    put32(b, static_cast<uint32_t>(s.frames / 4));
    put32(b, static_cast<uint32_t>(s.frames - 1));
    put32(b, 0);
    put32(b, 0);
  }
  putTag(b, "data");
  put32(b, static_cast<uint32_t>(data.size()));
  b.insert(b.end(), data.begin(), data.end());
  patch32(b, 4, static_cast<uint32_t>(b.size() - 8));
  return b;
}

// One hostile change to a working WAV file. Empty `name` when the change
// does not apply to this file.
struct WavAttack {
  const char* name;
  std::function<Bytes(Bytes, Rng&)> make;
};

const std::vector<WavAttack>& wavAttacks() {
  static const std::vector<WavAttack> v = {
      {"riff-size-0", [](Bytes b, Rng&) { patch32(b, 4, 0); return b; }},
      {"riff-size-max", [](Bytes b, Rng&) { patch32(b, 4, 0xffffffffu); return b; }},
      {"channels-0", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 10, 0); return b; }},
      {"channels-65535", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 10, 65535); return b; }},
      {"rate-0", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch32(b, f + 12, 0); return b; }},
      {"rate-1", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch32(b, f + 12, 1); return b; }},
      {"rate-max", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch32(b, f + 12, 0xffffffffu); return b; }},
      {"bits-0", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 22, 0); return b; }},
      {"bits-7", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 22, 7); return b; }},
      {"bits-64", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 22, 64); return b; }},
      {"bits-65535", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 22, 65535); return b; }},
      {"block-align-0", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 20, 0); return b; }},
      {"format-0", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 8, 0); return b; }},
      {"format-adpcm", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 8, 2); return b; }},
      {"format-float-16", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 8, 3); return b; }},
      {"format-extensible", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch16(b, f + 8, 0xfffe); return b; }},
      {"fmt-size-huge", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch32(b, f + 4, 0xfffffff0u); return b; }},
      {"fmt-size-wraps", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) patch32(b, f + 4, 0xfffffff8u - static_cast<uint32_t>(f)); return b; }},
      {"no-fmt", [](Bytes b, Rng&) { auto f = chunkAt(b, "fmt "); if (f != SIZE_MAX) std::memcpy(&b[f], "xxxx", 4); return b; }},
      {"no-data", [](Bytes b, Rng&) { auto f = chunkAt(b, "data"); if (f != SIZE_MAX) std::memcpy(&b[f], "yyyy", 4); return b; }},
      {"data-size-0", [](Bytes b, Rng&) { auto f = chunkAt(b, "data"); if (f != SIZE_MAX) patch32(b, f + 4, 0); return b; }},
      {"data-size-max", [](Bytes b, Rng&) { auto f = chunkAt(b, "data"); if (f != SIZE_MAX) patch32(b, f + 4, 0xffffffffu); return b; }},
      {"data-size-odd", [](Bytes b, Rng&) { auto f = chunkAt(b, "data"); if (f != SIZE_MAX) patch32(b, f + 4, get32(b, f + 4) + 1); return b; }},
      {"loops-max", [](Bytes b, Rng&) { auto f = chunkAt(b, "smpl"); if (f != SIZE_MAX) patch32(b, f + 8 + 28, 0xffffffffu); return b; }},
      {"loop-reversed", [](Bytes b, Rng&) { auto f = chunkAt(b, "smpl"); if (f != SIZE_MAX) { auto s = get32(b, f + 8 + 44), e = get32(b, f + 8 + 48); patch32(b, f + 8 + 44, e); patch32(b, f + 8 + 48, s); } return b; }},
      {"loop-past-end", [](Bytes b, Rng&) { auto f = chunkAt(b, "smpl"); if (f != SIZE_MAX) { patch32(b, f + 8 + 44, 0x7ffffff0u); patch32(b, f + 8 + 48, 0xfffffff0u); } return b; }},
      {"loop-length-0", [](Bytes b, Rng&) { auto f = chunkAt(b, "smpl"); if (f != SIZE_MAX) patch32(b, f + 8 + 48, get32(b, f + 8 + 44)); return b; }},
      {"loop-length-1", [](Bytes b, Rng&) { auto f = chunkAt(b, "smpl"); if (f != SIZE_MAX) patch32(b, f + 8 + 48, get32(b, f + 8 + 44) + 1); return b; }},
      {"cue-count-max", [](Bytes b, Rng&) { auto f = chunkAt(b, "cue "); if (f != SIZE_MAX) patch32(b, f + 8, 0xffffffffu); return b; }},
      {"cue-past-end", [](Bytes b, Rng&) { auto f = chunkAt(b, "cue "); if (f != SIZE_MAX) patch32(b, f + 8 + 24, 0xfffffff0u); return b; }},
      {"truncated-header", [](Bytes b, Rng&) { b.resize(std::min<size_t>(b.size(), 20)); return b; }},
      {"truncated-data", [](Bytes b, Rng&) { return truncated(b, 0.5); }},
      {"header-bitflips", [](Bytes b, Rng& r) { return flipped(b, r, 64, 0, 160); }},
      {"data-bitflips", [](Bytes b, Rng& r) { return flipped(b, r, 4000, 160); }},
      {"riff-to-rifx", [](Bytes b, Rng&) { if (b.size() > 4) std::memcpy(&b[0], "RIFX", 4); return b; }},
      {"riff-to-rf64", [](Bytes b, Rng& r) { if (b.size() > 4) std::memcpy(&b[0], "RF64", 4); return spliced(b, r, toBytes("ds64"), 1); }},
      {"random-bytes", [](Bytes b, Rng& r) { return r.bytes(b.size()); }},
      {"empty", [](Bytes, Rng&) { return Bytes(); }},
      {"png-renamed", [](Bytes, Rng& r) { Bytes p = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a}; auto t = r.bytes(400); p.insert(p.end(), t.begin(), t.end()); return p; }},
      {"text-renamed", [](Bytes, Rng&) { return toBytes("This is not a sound file.\n"); }},
  };
  return v;
}

// A float WAV with NaN and infinity in its samples.
Bytes nanWav(int frames) {
  WavSpec s;
  s.format = 3;
  s.bits = 32;
  s.frames = frames;
  Bytes b = makeWav(s);
  const auto d = chunkAt(b, "data");
  const uint32_t poison[] = {0x7fc00000u, 0x7f800000u, 0xff800000u, 0x7f7fffffu};
  if (d != SIZE_MAX)
    for (size_t i = d + 8, k = 0; i + 4 <= b.size(); i += 4 * 97, ++k) patch32(b, i, poison[k % 4]);
  return b;
}

uint32_t crc32(const uint8_t* p, size_t n) {
  uint32_t c = 0xffffffffu;
  for (size_t i = 0; i < n; ++i) {
    c ^= p[i];
    for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
  }
  return ~c;
}

void putBe32(Bytes& b, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(v >> s));
}

// A PNG whose header claims `w` x `h` pixels, with `idat` as its data.
Bytes makePng(uint32_t w, uint32_t h, int depth, int colour, const Bytes& idat) {
  Bytes b = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  auto chunk = [&b](const char* type, const Bytes& body) {
    putBe32(b, static_cast<uint32_t>(body.size()));
    Bytes t(type, type + 4);
    t.insert(t.end(), body.begin(), body.end());
    b.insert(b.end(), t.begin(), t.end());
    putBe32(b, crc32(t.data(), t.size()));
  };
  Bytes ihdr;
  putBe32(ihdr, w);
  putBe32(ihdr, h);
  ihdr.push_back(static_cast<uint8_t>(depth));
  ihdr.push_back(static_cast<uint8_t>(colour));
  ihdr.push_back(0);
  ihdr.push_back(0);
  ihdr.push_back(0);
  chunk("IHDR", ihdr);
  chunk("IDAT", idat);
  chunk("IEND", {});
  return b;
}

// A BMP of `w` x `h` at `bpp`, with the pixel data it claims or less.
Bytes makeBmp(int32_t w, int32_t h, int bpp, uint32_t compression, uint32_t colours, size_t pixelBytes, uint32_t offset = 0) {
  Bytes b = {'B', 'M'};
  put32(b, 0);
  put32(b, 0);
  put32(b, offset != 0 ? offset : 14 + 40 + colours * 4);
  put32(b, 40);
  put32(b, static_cast<uint32_t>(w));
  put32(b, static_cast<uint32_t>(h));
  put16(b, 1);
  put16(b, static_cast<uint32_t>(bpp));
  put32(b, compression);
  put32(b, static_cast<uint32_t>(pixelBytes));
  put32(b, 2835);
  put32(b, 2835);
  put32(b, colours);
  put32(b, 0);
  for (uint32_t i = 0; i < std::min<uint32_t>(colours, 256); ++i) put32(b, i * 0x010101u);
  b.resize(b.size() + pixelBytes, 0x5a);
  patch32(b, 2, static_cast<uint32_t>(b.size()));
  return b;
}

// A stream of zeros, for an archive entry far larger than its archive.
class ZeroStream final : public juce::InputStream {
public:
  explicit ZeroStream(juce::int64 size) : size_(size) {}
  juce::int64 getTotalLength() override { return size_; }
  bool isExhausted() override { return pos_ >= size_; }
  int read(void* dest, int bytes) override {
    const int n = static_cast<int>(std::min<juce::int64>(bytes, size_ - pos_));
    if (n > 0) std::memset(dest, 0, static_cast<size_t>(n));
    pos_ += std::max(0, n);
    return std::max(0, n);
  }
  juce::int64 getPosition() override { return pos_; }
  bool setPosition(juce::int64 p) override {
    pos_ = juce::jlimit<juce::int64>(0, size_, p);
    return true;
  }

private:
  juce::int64 size_, pos_ = 0;
};

struct ZipEntry {
  juce::String name;
  Bytes data;
  int64_t zeros = -1;  // >= 0: this many zero bytes from a stream
};

Bytes makeZip(const std::vector<ZipEntry>& entries, int level = 6) {
  juce::ZipFile::Builder z;
  for (const auto& e : entries) {
    juce::InputStream* in = e.zeros >= 0 ? static_cast<juce::InputStream*>(new ZeroStream(static_cast<juce::int64>(e.zeros)))
                                         : new juce::MemoryInputStream(e.data.data(), e.data.size(), true);
    z.addEntry(in, level, e.name, juce::Time::getCurrentTime());
  }
  juce::MemoryOutputStream out;
  z.writeToStream(out, nullptr);
  const auto* p = static_cast<const uint8_t*>(out.getData());
  return Bytes(p, p + out.getDataSize());
}

// A MIDI file of a short chord phrase on two tracks.
Bytes makeMidi(int notes = 32) {
  juce::MidiFile f;
  f.setTicksPerQuarterNote(480);
  for (int t = 0; t < 2; ++t) {
    juce::MidiMessageSequence s;
    s.addEvent(juce::MidiMessage::tempoMetaEvent(500000), 0);
    for (int i = 0; i < notes; ++i) {
      const int n = 48 + (i * 7 + t * 4) % 30;
      s.addEvent(juce::MidiMessage::noteOn(1 + t, n, 0.7f), i * 240.0);
      s.addEvent(juce::MidiMessage::noteOff(1 + t, n), i * 240.0 + 200.0);
    }
    s.updateMatchedPairs();
    f.addTrack(s);
  }
  juce::MemoryOutputStream out;
  f.writeTo(out);
  const auto* p = static_cast<const uint8_t*>(out.getData());
  return Bytes(p, p + out.getDataSize());
}

// XML attacks for any XML text: entity expansion, external entities, deep
// nesting and attribute floods, put after the root element's start tag.
std::string xmlAttack(const std::string& xml, const std::string& kind) {
  size_t root = xml.find('<');
  while (root != std::string::npos && root + 1 < xml.size() && (xml[root + 1] == '?' || xml[root + 1] == '!'))
    root = xml.find('<', root + 1);
  const size_t rootEnd = root == std::string::npos ? std::string::npos : xml.find('>', root);
  const size_t after = rootEnd == std::string::npos ? 0 : rootEnd + 1;
  auto withDoctype = [&](const std::string& dtd, const std::string& body) {
    std::string s = xml;
    s.insert(after, body);
    const size_t decl = s.rfind("?>", root == std::string::npos ? 0 : root);
    const size_t at = decl == std::string::npos ? 0 : decl + 2;
    s.insert(at, dtd);
    return s;
  };
  if (kind == "billion-laughs") {
    std::string d = "<!DOCTYPE r [<!ENTITY l0 \"lol\">";
    for (int i = 1; i < 10; ++i)
      d += "<!ENTITY l" + std::to_string(i) + " \"" + [&] { std::string x; for (int k = 0; k < 10; ++k) x += "&l" + std::to_string(i - 1) + ";"; return x; }() + "\">";
    d += "]>";
    return withDoctype(d, "<Fuzz>&l9;</Fuzz>");
  }
  if (kind == "external-entity") return withDoctype("<!DOCTYPE r [<!ENTITY x SYSTEM \"file:///etc/passwd\">]>", "<Fuzz>&x;</Fuzz>");
  if (kind == "external-http") return withDoctype("<!DOCTYPE r [<!ENTITY x SYSTEM \"http://192.0.2.1/x\">]>", "<Fuzz>&x;</Fuzz>");
  if (kind == "deep-nesting") {
    std::string s = xml, open, close;
    for (int i = 0; i < 100000; ++i) open += "<a>";
    for (int i = 0; i < 100000; ++i) close += "</a>";
    s.insert(after, open + close);
    return s;
  }
  if (kind == "deep-unclosed") {
    std::string s = xml, open;
    for (int i = 0; i < 100000; ++i) open += "<a>";
    s.insert(after, open);
    return s;
  }
  if (kind == "attribute-flood") {
    std::string s = xml, attrs = "<Fuzz";
    for (int i = 0; i < 200000; ++i) attrs += " a" + std::to_string(i) + "=\"1\"";
    s.insert(after, attrs + "/>");
    return s;
  }
  if (kind == "duplicate-attribute") {
    std::string s = xml;
    s.insert(after, "<Fuzz a=\"1\" a=\"2\" a=\"3\"/>");
    return s;
  }
  if (kind == "huge-text") {
    std::string s = xml;
    s.insert(after, "<Fuzz>" + std::string(32 * 1024 * 1024, 'x') + "</Fuzz>");
    return s;
  }
  if (kind == "encoding-lie") {
    std::string s = xml;
    const size_t e = s.find("UTF-8");
    if (e != std::string::npos) s.replace(e, 5, "UTF-16");
    return s;
  }
  if (kind == "unclosed-cdata") {
    std::string s = xml;
    s.insert(after, "<![CDATA[ never closed ");
    return s;
  }
  if (kind == "unclosed-comment") {
    std::string s = xml;
    s.insert(after, "<!-- never closed ");
    return s;
  }
  if (kind == "bad-pi") {
    std::string s = xml;
    s.insert(after, "<?xml-stylesheet href=\"file:///etc/passwd\"?><??><?");
    return s;
  }
  if (kind == "root-renamed") {
    std::string s = xml;
    if (root != std::string::npos) s.insert(root + 1, "Fuzz");
    return s;
  }
  if (kind == "no-root") return "<?xml version=\"1.0\"?>";
  if (kind == "two-roots") return xml + xml;
  return xml;
}

const std::vector<std::string>& xmlAttackKinds() {
  static const std::vector<std::string> v = {"billion-laughs", "external-entity", "external-http", "deep-nesting",
                                             "deep-unclosed", "attribute-flood", "duplicate-attribute", "huge-text",
                                             "encoding-lie", "unclosed-cdata", "unclosed-comment", "bad-pi",
                                             "root-renamed", "no-root", "two-roots"};
  return v;
}

// One general text mutation, chosen by the generator.
std::string mutateText(const std::string& base, Rng& r) {
  switch (r.below(10)) {
    case 0: return attackNumbers(base, r, 1 + r.below(8));
    case 1: {
      auto lines = splitLines(base);
      for (int i = 0; i < 1 + r.below(5) && !lines.empty(); ++i) lines.erase(lines.begin() + r.below(static_cast<int>(lines.size())));
      return joinLines(lines);
    }
    case 2: {
      auto lines = splitLines(base);
      for (int i = 0; i < 1 + r.below(5) && !lines.empty(); ++i) {
        const auto l = lines[static_cast<size_t>(r.below(static_cast<int>(lines.size())))];
        lines.insert(lines.begin() + r.below(static_cast<int>(lines.size())), l);
      }
      return joinLines(lines);
    }
    case 3: return toText(truncated(toBytes(base), r.unit()));
    case 4: return toText(flipped(toBytes(base), r, 1 + r.below(64)));
    case 5: return toText(spliced(toBytes(base), r, r.bytes(1 + static_cast<size_t>(r.below(64))), 1 + r.below(4)));
    case 6: {
      std::string s;
      for (int i = 0; i < 2000; ++i) s += base;
      return s;
    }
    case 7: return toText(spliced(toBytes(base), r, Bytes{0, 0}, 1 + r.below(4)));
    case 8: return toText(spliced(toBytes(base), r, toBytes("\xc3\x28\xa0\xa1\xe2\x28\xa1\xf0\x28\x8c\xbc"), 1 + r.below(8)));
    default: return toText(r.bytes(static_cast<size_t>(r.below(4096))));
  }
}

// ---- the program's log -----------------------------------------------------

class FuzzLogger final : public juce::Logger {
public:
  explicit FuzzLogger(juce::File file) : file_(std::move(file)) {}
  void logMessage(const juce::String& message) override {
    const std::lock_guard<std::mutex> lock(mutex_);
    lines_.add(message);
    file_.appendText(message + "\n", false, false, "\n");
  }
  juce::StringArray take() {
    const std::lock_guard<std::mutex> lock(mutex_);
    auto out = lines_;
    lines_.clear();
    return out;
  }

private:
  juce::File file_;
  std::mutex mutex_;
  juce::StringArray lines_;
};

// ---- the audio device ------------------------------------------------------

// Plays the role of the audio device: calls processBlock on its own thread at
// the pace of real time, while the message thread opens files and the case
// under test does its damage. It also sends MIDI. Calm mode plays a chord
// now and then. Storm modes send random notes and controllers, or raw
// garbage bytes.
class AudioPump {
public:
  enum Storm { Calm = 0, Notes = 1, Garbage = 2, SysexFlood = 3, AllNotes = 4, Clock = 5, Silent = 6 };
  std::atomic<int> storm{Calm};
  std::atomic<long> nans{0}, blocks{0}, lateBlocks{0};
  std::atomic<float> peak{0.0f}, recentPeak{0.0f};
  std::atomic<bool> releaseAll{false};
  int blockSize = kBlock;
  double rate = kRate;

  ~AudioPump() { stop(); }
  void start(mp::MasterpieceProcessor& p) {
    stop();
    proc_ = &p;
    run_ = true;
    thread_ = std::thread([this] { loop(); });
  }
  void stop() {
    run_ = false;
    if (thread_.joinable()) thread_.join();
    proc_ = nullptr;
  }
  bool running() const { return thread_.joinable(); }
  void resetStats() {
    nans = 0;
    blocks = 0;
    lateBlocks = 0;
    peak = 0.0f;
  }

private:
  void loop() {
    juce::AudioBuffer<float> buf(2, blockSize);
    Rng r(4242);
    const auto period = std::chrono::duration<double>(blockSize / rate);
    auto next = std::chrono::steady_clock::now();
    long b = 0;
    float windowPeak = 0.0f;
    long windowStart = 0;
    while (run_) {
      juce::MidiBuffer midi;
      fill(midi, r, b);
      buf.setSize(2, blockSize, false, false, true);
      buf.clear();
      const auto t0 = std::chrono::steady_clock::now();
      proc_->processBlock(buf, midi);
      const auto took = std::chrono::steady_clock::now() - t0;
      if (took > period) ++lateBlocks;
      float p = 0.0f;
      for (int c = 0; c < buf.getNumChannels(); ++c) {
        const float* d = buf.getReadPointer(c);
        for (int i = 0; i < buf.getNumSamples(); ++i) {
          if (!std::isfinite(d[i])) {
            ++nans;
            continue;
          }
          p = std::max(p, std::abs(d[i]));
        }
      }
      if (p > peak.load()) peak = p;
      windowPeak = std::max(windowPeak, p);
      if (b - windowStart >= static_cast<long>(rate / blockSize)) {
        recentPeak = windowPeak;
        windowPeak = 0.0f;
        windowStart = b;
      }
      ++blocks;
      ++b;
      next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(period);
      const auto now = std::chrono::steady_clock::now();
      if (next < now - std::chrono::milliseconds(200)) next = now;
      std::this_thread::sleep_until(next);
    }
  }

  void fill(juce::MidiBuffer& midi, Rng& r, long b) {
    if (releaseAll.exchange(false)) {
      for (int ch = 1; ch <= 16; ++ch) {
        for (int n = 0; n < 128; ++n) midi.addEvent(juce::MidiMessage::noteOff(ch, n), 0);
        midi.addEvent(juce::MidiMessage::controllerEvent(ch, 64, 0), 0);
        midi.addEvent(juce::MidiMessage::allNotesOff(ch), 0);
      }
      return;
    }
    const int blocksPerSecond = static_cast<int>(rate / blockSize);
    switch (storm.load()) {
      case Calm:
        if (b % blocksPerSecond == 0)
          for (int n : {48, 55, 60, 64}) midi.addEvent(juce::MidiMessage::noteOn(1, n, 0.7f), 0);
        if (b % blocksPerSecond == blocksPerSecond / 2)
          for (int n : {48, 55, 60, 64}) midi.addEvent(juce::MidiMessage::noteOff(1, n), 0);
        break;
      case Notes:
        for (int i = 0; i < 1 + r.below(12); ++i) {
          const int ch = 1 + r.below(16), pos = r.below(blockSize);
          switch (r.below(6)) {
            case 0: midi.addEvent(juce::MidiMessage::noteOn(ch, r.below(128), static_cast<juce::uint8>(r.below(128))), pos); break;
            case 1: midi.addEvent(juce::MidiMessage::noteOff(ch, r.below(128)), pos); break;
            case 2: midi.addEvent(juce::MidiMessage::controllerEvent(ch, r.below(128), r.below(128)), pos); break;
            case 3: midi.addEvent(juce::MidiMessage::pitchWheel(ch, r.below(16384)), pos); break;
            case 4: midi.addEvent(juce::MidiMessage::programChange(ch, r.below(128)), pos); break;
            default: midi.addEvent(juce::MidiMessage::channelPressureChange(ch, r.below(128)), pos); break;
          }
        }
        break;
      case Garbage:
        for (int i = 0; i < 1 + r.below(16); ++i) {
          const auto bytes = r.bytes(1 + static_cast<size_t>(r.below(8)));
          midi.addEvent(bytes.data(), static_cast<int>(bytes.size()), r.below(blockSize));
        }
        break;
      case SysexFlood: {
        Bytes s = {0xf0};
        const auto body = r.bytes(static_cast<size_t>(r.below(70000)));
        for (auto x : body) s.push_back(x & 0x7f);
        if (r.chance(0.7)) s.push_back(0xf7);
        midi.addEvent(s.data(), static_cast<int>(s.size()), 0);
        break;
      }
      case AllNotes:
        if (b % (blocksPerSecond * 2) == 0)
          for (int ch = 1; ch <= 16; ++ch)
            for (int n = 0; n < 128; ++n) midi.addEvent(juce::MidiMessage::noteOn(ch, n, 1.0f), 0);
        break;
      case Clock:
        for (int i = 0; i < 2000; ++i) midi.addEvent(juce::MidiMessage(i % 2 ? 0xf8 : 0xfe), i % blockSize);
        break;
      default: break;
    }
  }

  mp::MasterpieceProcessor* proc_ = nullptr;
  std::atomic<bool> run_{false};
  std::thread thread_;
};

// ---- the watchdog ----------------------------------------------------------

// Ends the process when a case runs past its time. The runner then starts
// the next case in a new process.
class Watchdog {
public:
  std::function<void()> onFire;
  Watchdog() : thread_([this] { loop(); }) {}
  ~Watchdog() {
    {
      const std::lock_guard<std::mutex> lock(m_);
      quit_ = true;
    }
    cv_.notify_all();
    thread_.join();
  }
  void arm(int seconds) {
    const std::lock_guard<std::mutex> lock(m_);
    deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    armed_ = seconds > 0;
    cv_.notify_all();
  }
  void disarm() { arm(0); }

private:
  void loop() {
    std::unique_lock<std::mutex> lock(m_);
    while (!quit_) {
      if (!armed_) {
        cv_.wait(lock);
        continue;
      }
      if (cv_.wait_until(lock, deadline_) == std::cv_status::timeout && armed_ && !quit_ &&
          std::chrono::steady_clock::now() >= deadline_) {
        if (onFire) onFire();
        std::fflush(nullptr);
        std::_Exit(3);
      }
    }
  }
  std::mutex m_;
  std::condition_variable cv_;
  std::chrono::steady_clock::time_point deadline_;
  bool armed_ = false, quit_ = false;
  std::thread thread_;
};

// What a phrase sounded like.
struct Sound {
  double rmsDb = -200.0, brightness = 0.0, peak = 0.0;
  bool finite = true;
};

juce::String jsonEscape(const juce::String& s) {
  return s.replace("\\", "\\\\").replace("\"", "\\\"").replace("\n", "\\n").replace("\r", "").replace("\t", " ");
}
juce::String htmlEscape(const juce::String& s) {
  return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;");
}

// ---- the fuzz --------------------------------------------------------------

class Fuzz {
public:
  explicit Fuzz(juce::File out) : out_(std::move(out)) {}

  struct Case {
    juce::String family, name;
    int timeoutS = 90;
    std::function<void()> run;
  };

  int casesRun() const { return run_; }
  int anomalies() const { return anomalyTotal_; }

  void run() {
    dir_ = out_.getChildFile("fuzz");
    dir_.createDirectory();
    inputs_ = dir_.getChildFile("inputs");
    pics_ = dir_.getChildFile("pictures");
    pics_.createDirectory();
    organDir_ = dir_.getChildFile("organ");
    data_ = dir_.getChildFile("data");
    from_ = envInt("MP_APPWALK_FUZZ_FROM", 0);
    seed_ = static_cast<uint64_t>(envInt("MP_APPWALK_FUZZ_SEED", 1));
    only_ = juce::StringArray::fromTokens(envStr("MP_APPWALK_FUZZ_ONLY"), ",", "");
    only_.trim();
    only_.removeEmptyStrings();
    const bool continuing = from_ > 0 || only_.contains("verify") || only_.contains("loadloop");
    if (!continuing) {
      data_.deleteRecursively();
      dir_.getChildFile("cases.jsonl").deleteFile();
    }
    data_.createDirectory();
    previousData_ = mp::dataFolder();
    mp::setDataFolder(data_);
    logger_ = std::make_unique<FuzzLogger>(dir_.getChildFile("program.log"));
    juce::Logger::setCurrentLogger(logger_.get());

    // Test Sound, made once and kept for the processes that follow a crash.
    odf_ = organDir_.getChildFile("TestSound.organ");
    if (!odf_.existsAsFile()) {
      const auto made = mp::writeTestSound(organDir_.getFullPathName().toStdString());
      if (!made.ok) std::printf("  fuzz: Test Sound failed: %s\n", made.error.c_str());
    }
    pristine_ = organDir_.getParentDirectory().getChildFile("organ-pristine");
    if (!pristine_.isDirectory()) organDir_.copyDirectoryTo(pristine_);
    realOdf_ = juce::File(envStr("MP_PROBE_ODF"));
    if (!realOdf_.existsAsFile()) realOdf_ = juce::File();

    watchdog_.onFire = [this] {
      writeLine("{\"n\":" + juce::String(index_) + ",\"family\":\"" + jsonEscape(current_.family) + "\",\"name\":\"" +
                jsonEscape(current_.name) + "\",\"outcome\":\"hang\",\"anomalies\":[\"step-timeout: no end in " +
                juce::String(current_.timeoutS) + " s\"]}");
      writeProgress("HANG " + juce::String(index_));
    };

    makeApp();
    // A package (.orgue, .zip, .rar) opens once; its definition is used after.
    if (realOdf_ != juce::File() && realOdf_.hasFileExtension("orgue;zip;rar")) {
      juce::String error;
      const auto defs = proc_->openPackagedOrgan(realOdf_, error);
      if (defs.isEmpty()) std::printf("  fuzz: %s does not open: %s\n", realOdf_.getFullPathName().toRawUTF8(), error.toRawUTF8());
      realOdf_ = defs.isEmpty() ? juce::File() : defs[0];
    }
    baseline();
    register_();

    for (index_ = 0; index_ < static_cast<int>(cases_.size()); ++index_) {
      const auto& c = cases_[static_cast<size_t>(index_)];
      if (index_ < from_) continue;
      if (!only_.isEmpty() && !only_.contains(c.family)) continue;
      runCase(c);
    }
    watchdog_.disarm();
    if (proc_ != nullptr) quitApp();
    writeReport();
    juce::Logger::setCurrentLogger(nullptr);
    mp::setDataFolder(previousData_);
  }

private:
  // ---- the app -------------------------------------------------------------

  void makeApp() {
    proc_ = std::make_unique<mp::MasterpieceProcessor>();
    proc_->setRateAndBufferSizeDetails(kRate, kBlock);
    proc_->prepareToPlay(kRate, kBlock);
    proc_->licenceAsker = [](const std::string&, const std::string&) { return true; };
    proc_->rememberDialogFolder("recording", recordings());
    makeEditor();
    pump(300);
    closeNewWindows({}, "start");
  }

  void makeEditor() {
    editor_ = std::make_unique<mp::ui::MasterpieceEditor>(*proc_);
    editor_->onOrganLoaded = [this](const juce::String&) { ++organsShown_; };
    window_ = std::make_unique<juce::DocumentWindow>("Masterpiece", juce::Colours::black, juce::DocumentWindow::allButtons, true);
    window_->setUsingNativeTitleBar(true);
    window_->setContentNonOwned(editor_.get(), false);
    editor_->setSize(1280, 800);
    window_->setContentComponentSize(editor_->getWidth(), editor_->getHeight());
    window_->centreWithSize(window_->getWidth(), window_->getHeight());
    window_->setVisible(true);
    mp::ui::setDialogCentre(window_.get());
  }

  void dropEditor() {
    mp::ui::setDialogCentre(nullptr);
    if (window_ != nullptr) window_->clearContentComponent();
    editor_.reset();
    window_.reset();
  }

  // The program quits the way the application does: the audio device stops,
  // the windows close, the editor goes and then the processor. Returns the
  // time it took in milliseconds.
  double quitApp() {
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    audio_.stop();
    dropEditor();
    for (auto* c : desktopNow()) closeWindow(c);
    proc_.reset();
    pump(50);
    return juce::Time::getMillisecondCounterHiRes() - t0;
  }

  juce::File recordings() const { return dir_.getChildFile("recordings"); }

  std::vector<juce::Component*> desktopNow() const {
    std::vector<juce::Component*> v;
    auto& d = juce::Desktop::getInstance();
    for (int i = 0; i < d.getNumComponents(); ++i) {
      auto* c = d.getComponent(i);
      if (c == nullptr || c == window_.get() || dynamic_cast<juce::TooltipWindow*>(c) != nullptr || !c->isShowing()) continue;
      v.push_back(c);
    }
    return v;
  }

  void closeWindow(juce::Component* c) {
    juce::Component::SafePointer<juce::Component> safe(c);
    if (auto* box = dynamic_cast<juce::CallOutBox*>(c)) box->dismiss();
    else if (auto* dw = dynamic_cast<juce::DocumentWindow*>(c)) dw->closeButtonPressed();
    else if (c->isCurrentlyModal()) c->exitModalState(0);
    pump(100);
    if (safe != nullptr && safe->isShowing()) {
      if (safe->isCurrentlyModal()) safe->exitModalState(0);
      safe->setVisible(false);
    }
  }

  // Closes the windows that opened since `before`, with a picture of each.
  void closeNewWindows(const std::vector<juce::Component*>& before, const juce::String& why) {
    for (int round = 0; round < 4; ++round) {
      bool any = false;
      for (auto* c : desktopNow()) {
        if (std::find(before.begin(), before.end(), c) != before.end()) continue;
        any = true;
        juce::String title = c->getName();
        if (auto* tw = dynamic_cast<juce::TopLevelWindow*>(c)) title = tw->getName();
        if (!why.isEmpty()) {
          note("window \"" + title + "\" (" + why + ")");
          picture(*c, "window " + title);
        }
        closeWindow(c);
      }
      if (!any) return;
      pump(150);
    }
  }

  // ---- sound ----------------------------------------------------------------

  // Plays a chord offline with the device stopped: 1 s held, 1 s of tail.
  Sound measure() {
    const bool wasRunning = audio_.running();
    audio_.stop();
    for (const auto& s : proc_->stopList())
      if (s.playable && !s.control && !proc_->stopEngaged(s.stopId)) proc_->setStopEngaged(s.stopId, true);
    Sound out;
    juce::AudioBuffer<float> buf(2, kBlock);
    const int hold = static_cast<int>(kRate / kBlock), total = 2 * hold;
    double sum = 0.0, diff = 0.0, abs = 0.0;
    long n = 0;
    float last = 0.0f;
    for (int b = 0; b < total; ++b) {
      juce::MidiBuffer midi;
      for (int note : {48, 55, 60, 64, 67}) {
        if (b == 0) midi.addEvent(juce::MidiMessage::noteOn(1, note, 0.8f), 0);
        if (b == hold) midi.addEvent(juce::MidiMessage::noteOff(1, note), 0);
      }
      buf.clear();
      proc_->processBlock(buf, midi);
      for (int i = 0; i < kBlock; ++i) {
        const float x = buf.getSample(0, i);
        if (!std::isfinite(x) || !std::isfinite(buf.getSample(1, i))) {
          out.finite = false;
          continue;
        }
        sum += double(x) * x;
        abs += std::abs(x);
        diff += std::abs(x - last);
        last = x;
        out.peak = std::max(out.peak, double(std::abs(x)));
        ++n;
      }
    }
    out.rmsDb = n > 0 && sum > 0.0 ? 10.0 * std::log10(sum / double(n)) : -200.0;
    out.brightness = abs > 0.0 ? diff / abs : 0.0;
    if (wasRunning) audio_.start(*proc_);
    return out;
  }

  // The sound of Test Sound fresh after its load, kept in baseline.json for
  // the processes that follow.
  void baseline() {
    const juce::File f = dir_.getChildFile("baseline.json");
    const auto v = juce::JSON::parse(f);
    if (v.isObject()) {
      base_.rmsDb = v["rmsDb"];
      base_.brightness = v["brightness"];
      base_.peak = v["peak"];
      return;
    }
    const auto r = proc_->loadOrgan(odf_, 0, false);
    if (!r.ok) {
      std::printf("  fuzz: Test Sound does not load: %s\n", r.error.c_str());
      return;
    }
    editor_->organLoadedForTest();
    base_ = measure();
    f.replaceWithText("{\"rmsDb\":" + juce::String(base_.rmsDb, 3) + ",\"brightness\":" + juce::String(base_.brightness, 5) +
                      ",\"peak\":" + juce::String(base_.peak, 5) + "}\n", false, false, "\n");
    std::printf("  fuzz: Test Sound at %.1f dB, brightness %.4f\n", base_.rmsDb, base_.brightness);
  }

  bool soundLikeBaseline(const Sound& s, juce::String& why) const {
    if (!s.finite) why = "not finite";
    else if (std::abs(s.rmsDb - base_.rmsDb) > 1.5) why = juce::String(s.rmsDb, 1) + " dB against " + juce::String(base_.rmsDb, 1) + " dB";
    else if (std::abs(s.brightness - base_.brightness) > 0.1 * std::max(base_.brightness, 1e-6))
      why = "brightness " + juce::String(s.brightness, 4) + " against " + juce::String(base_.brightness, 4);
    return why.isEmpty();
  }

  // Test Sound loads again and sounds as it did at the start.
  void recover(const juce::String& kind) {
    if (proc_ == nullptr) makeApp();
    const auto r = proc_->loadOrgan(odf_, 0, false);
    if (!r.ok) {
      anomaly(kind, "Test Sound no longer loads: " + juce::String(r.error));
      return;
    }
    editor_->organLoadedForTest();
    juce::String why;
    if (!soundLikeBaseline(measure(), why)) anomaly(kind, "Test Sound sounds different afterwards: " + why);
  }

  // A loaded organ plays finite sound at a sane level.
  void checkPlays(const juce::String& what) {
    const auto s = measure();
    if (!s.finite) anomaly("audio-nan", what + " plays NaN or infinity");
    else if (s.peak > 8.0) anomaly("audio-blowup", what + " peaks at " + juce::String(s.peak, 1));
  }

  // ---- cases ----------------------------------------------------------------

  void add(const juce::String& family, const juce::String& name, std::function<void()> fn, int timeoutS = 90) {
    cases_.push_back({family, name, timeoutS, std::move(fn)});
  }

  Rng rng() const { return Rng(seed_ * 1000003ull + static_cast<uint64_t>(index_) * 7919ull); }

  juce::File input(const juce::String& name) {
    const juce::File d = inputs_.getChildFile(juce::String(index_).paddedLeft('0', 4) + "-" + slug(current_.name));
    d.createDirectory();
    return d.getChildFile(name);
  }

  static juce::String slug(const juce::String& s) {
    return s.toLowerCase().retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789-_ ").replace(" ", "-").substring(0, 60);
  }

  void anomaly(const juce::String& kind, const juce::String& what) {
    result_.anomalies.add(kind + ": " + what);
    std::printf("  ANOMALY %s | %s | %s\n", kind.toRawUTF8(), current_.name.toRawUTF8(), what.toRawUTF8());
  }
  void note(const juce::String& s) { result_.notes.add(s); }

  void picture(juce::Component& c, const juce::String& label) {
    if (c.getWidth() <= 0 || c.getHeight() <= 0) return;
    const auto img = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
    const juce::File f = pics_.getChildFile(juce::String(index_).paddedLeft('0', 4) + "-" + slug(label) + ".png");
    juce::FileOutputStream s(f);
    if (!s.openedOk()) return;
    s.setPosition(0);
    s.truncate();
    juce::PNGImageFormat().writeImageToStream(img, s);
    result_.pictures.add(f.getFileName());
  }

  void writeLine(const juce::String& line) { dir_.getChildFile("cases.jsonl").appendText(line + "\n", false, false, "\n"); }
  void writeProgress(const juce::String& line) { dir_.getChildFile("progress.txt").replaceWithText(line + "\n", false, false, "\n"); }

  struct Result {
    juce::StringArray anomalies, notes, pictures;
    juce::String error;
    bool keep = false;
  };

  void runCase(const Case& c) {
    current_ = c;
    result_ = {};
    writeProgress("case " + juce::String(index_) + " " + c.family + " " + c.name);
    std::printf("  fuzz %d %s / %s\n", index_, c.family.toRawUTF8(), c.name.toRawUTF8());
    std::fflush(stdout);
    if (proc_ == nullptr) makeApp();
    if (!audio_.running() && c.family != "loadloop") audio_.start(*proc_);
    audio_.resetStats();
    logger_->take();
    const double before = rssMb();
    watchdog_.arm(c.timeoutS);
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    try {
      c.run();
    } catch (const std::exception& e) {
      anomaly("exception", juce::String("the case threw ") + e.what());
    } catch (...) {
      anomaly("exception", "the case threw an unknown exception");
    }
    const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
    if (proc_ == nullptr) makeApp();
    health();
    watchdog_.disarm();
    const double grew = rssMb() - before;
    if (grew > 1024.0) anomaly("memory-growth", juce::String(grew, 0) + " MB more after the case");
    ++run_;
    if (++sinceRecover_ >= 12 || (index_ + 1 < static_cast<int>(cases_.size()) && cases_[static_cast<size_t>(index_ + 1)].family != c.family)) {
      sinceRecover_ = 0;
      watchdog_.arm(120);
      recover("recovery-failed");
      watchdog_.disarm();
    }
    finish(c, ms);
  }

  void health() {
    if (audio_.nans > 0) anomaly("audio-nan", juce::String(audio_.nans.load()) + " samples were NaN or infinite");
    if (audio_.peak > 8.0f) anomaly("audio-blowup", "the output peaked at " + juce::String(audio_.peak.load(), 1));
    auto ran = std::make_shared<std::atomic<bool>>(false);
    juce::MessageManager::callAsync([ran] { *ran = true; });
    if (!pumpUntil([&ran] { return ran->load(); }, 5000)) anomaly("ui-stuck", "the message loop did not answer in 5 s");
    closeNewWindows({}, "left open");
    for (const auto& l : logger_->take()) {
      const auto t = l.toLowerCase();
      if (t.contains("exception") || t.contains("assert") || t.contains("bad_alloc") || t.contains("terminate") ||
          t.contains("access violation") || t.contains("segmentation"))
        anomaly("log-exception", l.substring(0, 200));
    }
  }

  void finish(const Case& c, double ms) {
    const bool bad = !result_.anomalies.isEmpty();
    anomalyTotal_ += result_.anomalies.size();
    const juce::File in = inputs_.getChildFile(juce::String(index_).paddedLeft('0', 4) + "-" + slug(c.name));
    if (!bad && !result_.keep) in.deleteRecursively();
    auto arr = [](const juce::StringArray& a) {
      juce::StringArray q;
      for (const auto& s : a) q.add("\"" + jsonEscape(s) + "\"");
      return "[" + q.joinIntoString(",") + "]";
    };
    writeLine("{\"n\":" + juce::String(index_) + ",\"family\":\"" + jsonEscape(c.family) + "\",\"name\":\"" + jsonEscape(c.name) +
              "\",\"ms\":" + juce::String(ms, 0) + ",\"outcome\":\"" + (bad ? "anomaly" : "pass") + "\",\"error\":\"" +
              jsonEscape(result_.error.substring(0, 400)) + "\",\"anomalies\":" + arr(result_.anomalies) +
              ",\"notes\":" + arr(result_.notes) + ",\"pictures\":" + arr(result_.pictures) + ",\"input\":\"" +
              (in.isDirectory() ? jsonEscape(in.getRelativePathFrom(dir_)) : juce::String()) + "\"}");
  }

  // Opens a definition with the device running, as the loader thread does.
  void openDefinition(const juce::File& f, bool graphicsOnly) {
    const auto r = proc_->loadOrgan(f, 0, graphicsOnly);
    result_.error = juce::String(r.error);
    if (!r.ok && r.error.empty()) anomaly("error-empty", "the load failed and gave no reason");
    if (r.error.size() > 4000) note("the error message runs to " + juce::String(static_cast<int>(r.error.size())) + " characters");
    if (r.ok) {
      editor_->organLoadedForTest();
      pump(50);
      checkPlays(f.getFileName());
    }
  }

  // ---- the families -----------------------------------------------------------

  void register_() {
    familyDefinition();
    familyHauptwerk();
    familySamples();
    familyCache();
    familyArchives();
    familyTakes();
    familyScores();
    familyReverb();
    familyRoomCorrection();
    familyTexts();
    familyImages();
    familyState();
    familySettings();
    familyMidiIn();
    familyApi();
    familyOsc();
    familyLifecycle();
    familyShutdown();
    familyKillCycle();
  }

  // GrandOrgue definitions: Test Sound's own, broken in every way, written
  // beside it so its sample paths still lead somewhere.
  void familyDefinition() {
    const auto base = [this] { return toText(readBytes(odf_)); };
    auto open = [this](const std::string& text) {
      const juce::File f = organDir_.getChildFile("Fuzz.organ");
      writeBytes(f, toBytes(text));
      writeBytes(input("Fuzz.organ"), toBytes(text.size() < 8 * 1024 * 1024 ? text : text.substr(0, 1024)));
      openDefinition(f, false);
      f.deleteFile();
    };
    const juce::String F = "definition";
    add(F, "empty", [=] { open(""); });
    add(F, "one newline", [=] { open("\n"); });
    add(F, "byte order mark only", [=] { open("\xef\xbb\xbf"); });
    add(F, "UTF-16 byte order mark", [=] { open("\xff\xfe" + base()); });
    add(F, "UTF-16 text", [=] {
      std::string s = "\xff\xfe";
      for (char c : base()) { s += c; s += '\0'; }
      open(s);
    });
    add(F, "invalid UTF-8", [=] { Rng r = rng(); open(toText(spliced(toBytes(base()), r, toBytes("\xc3\x28\xe2\x82\xf0\x9f"), 50))); });
    add(F, "NUL bytes", [=] { Rng r = rng(); open(toText(spliced(toBytes(base()), r, Bytes{0}, 30))); });
    add(F, "CR line ends", [=] { auto s = base(); std::replace(s.begin(), s.end(), '\n', '\r'); open(s); });
    for (double share : {0.01, 0.1, 0.25, 0.5, 0.75, 0.9, 0.99, 0.999})
      add(F, "cut at " + juce::String(share * 100.0, 1) + "%", [=] { open(toText(truncated(toBytes(base()), share))); });
    for (int bits : {1, 8, 64, 512})
      for (int k = 0; k < 2; ++k)
        add(F, juce::String(bits) + " flipped bits #" + juce::String(k + 1), [=] { Rng r = rng(); open(toText(flipped(toBytes(base()), r, bits))); });
    add(F, "one line gone", [=] { Rng r = rng(); auto l = splitLines(base()); l.erase(l.begin() + r.below(int(l.size()))); open(joinLines(l)); });
    add(F, "a tenth of the lines gone", [=] {
      Rng r = rng();
      auto l = splitLines(base());
      for (size_t i = 0, n = l.size() / 10; i < n; ++i) l.erase(l.begin() + r.below(int(l.size())));
      open(joinLines(l));
    });
    add(F, "half the lines gone", [=] {
      Rng r = rng();
      auto l = splitLines(base());
      for (size_t i = 0, n = l.size() / 2; i < n; ++i) l.erase(l.begin() + r.below(int(l.size())));
      open(joinLines(l));
    });
    add(F, "lines twice", [=] {
      Rng r = rng();
      auto l = splitLines(base());
      for (size_t i = 0, n = l.size() / 10; i < n; ++i) l.insert(l.begin() + r.below(int(l.size())), l[size_t(r.below(int(l.size())))]);
      open(joinLines(l));
    });
    add(F, "lines shuffled", [=] { Rng r = rng(); auto l = splitLines(base()); std::shuffle(l.begin(), l.end(), r.g); open(joinLines(l)); });
    add(F, "file twice", [=] { open(base() + "\n" + base()); });
    for (int n : {1, 5, 25, 0})
      for (int k = 0; k < 2; ++k)
        add(F, (n == 0 ? juce::String("every number") : juce::String(n) + " numbers") + " hostile #" + juce::String(k + 1),
            [=] { Rng r = rng(); open(attackNumbers(base(), r, n)); });
    const auto paths = pathAttacks(organDir_.getChildFile("Fuzz.organ"));
    for (size_t i = 0; i < paths.size(); ++i)
      add(F, "sample path " + juce::String(int(i)) + " " + juce::String(paths[i].substr(0, 40)).retainCharacters(
                                                                  "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./\\-_:$"),
          [=] {
            auto l = splitLines(base());
            int changed = 0;
            for (auto& line : l) {
              const auto eq = line.find('=');
              if (eq == std::string::npos) continue;
              const auto key = line.substr(0, eq);
              if (key.rfind("Pipe", 0) == 0 && key.size() == 7 && changed++ % 3 == 0) line = key + "=" + paths[i];
            }
            open(joinLines(l));
          });
    add(F, "line of a million characters", [=] { open(base() + "\nFuzz=" + std::string(1000000, 'x') + "\n"); });
    add(F, "200,000 sections", [=] {
      std::string s = base();
      for (int i = 0; i < 200000; ++i) s += "\n[Stop" + std::to_string(900 + i) + "]\nName=x\nNumberOfPipes=1\n";
      open(s);
    }, 240);
    add(F, "counts that lie", [=] {
      auto l = splitLines(base());
      for (auto& line : l)
        for (const char* key : {"NumberOfStops=", "NumberOfManuals=", "NumberOfLogicalPipes=", "NumberOfRanks=", "NumberOfPanels=",
                                "NumberOfSwitches=", "NumberOfEnclosures=", "NumberOfTremulants=", "NumberOfCouplers="})
          if (line.rfind(key, 0) == 0) line = std::string(key) + "9999";
      open(joinLines(l));
    });
    add(F, "counts of zero", [=] {
      auto l = splitLines(base());
      for (auto& line : l)
        if (line.rfind("NumberOf", 0) == 0) line = line.substr(0, line.find('=') + 1) + "0";
      open(joinLines(l));
    });
    add(F, "one megabyte of random bytes", [=] { Rng r = rng(); open(toText(r.bytes(1 << 20))); });
    add(F, "a directory named Fuzz.organ", [=] {
      const juce::File f = organDir_.getChildFile("Fuzz.organ");
      f.createDirectory();
      openDefinition(f, false);
      f.deleteRecursively();
    });
    add(F, "a definition that does not exist", [=] { openDefinition(organDir_.getChildFile("missing/Nothing.organ"), false); });
  }

  // Hauptwerk definitions: the test fixtures, broken, and the XML attacks.
  void familyHauptwerk() {
    const juce::File fixtures(MP_TEST_FIXTURES_DIR);
    const juce::File minimal = fixtures.getChildFile("minimal.Organ_Hauptwerk_xml");
    const juce::String F = "hauptwerk";
    auto open = [this](const std::string& text) {
      const juce::File f = input("Fuzz.Organ_Hauptwerk_xml");
      writeBytes(f, toBytes(text));
      openDefinition(f, true);
      if (text.size() > 8 * 1024 * 1024) f.replaceWithText("(too large to keep)", false, false, "\n");
    };
    auto base = [minimal] { return toText(readBytes(minimal)); };
    for (const auto& kind : xmlAttackKinds())
      add(F, "XML " + juce::String(kind), [=] { open(xmlAttack(base(), kind)); }, 180);
    for (double share : {0.05, 0.5, 0.95})
      add(F, "cut at " + juce::String(share * 100.0, 0) + "%", [=] { open(toText(truncated(toBytes(base()), share))); });
    for (int bits : {4, 64, 512})
      add(F, juce::String(bits) + " flipped bits", [=] { Rng r = rng(); open(toText(flipped(toBytes(base()), r, bits))); });
    for (int n : {3, 30, 0})
      add(F, (n == 0 ? juce::String("every number") : juce::String(n) + " numbers") + " hostile", [=] { Rng r = rng(); open(attackNumbers(base(), r, n)); });
    add(F, "ObjectList twice", [=] {
      auto s = base();
      const auto a = s.find("<ObjectList"), b = s.rfind("</ObjectList>");
      if (a != std::string::npos && b != std::string::npos) s.insert(b + 13, s.substr(a, b + 13 - a));
      open(s);
    });
    add(F, "every field emptied", [=] {
      std::string s = base(), out;
      bool inText = false;
      for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '>') { out += '>'; inText = true; continue; }
        if (s[i] == '<') inText = false;
        if (!inText) out += s[i];
      }
      open(out);
    });
    for (const auto& f : fixtures.findChildFiles(juce::File::findFiles, false, "*Hauptwerk_xml"))
      add(F, "random damage to " + f.getFileName(), [=] {
        Rng r = rng();
        std::string s = toText(readBytes(f));
        for (int i = 0; i < 6; ++i) s = mutateText(s, r);
        open(s);
      });
  }

  // Test Sound's samples, damaged one kind at a time. Each case loads the
  // whole organ and plays every key.
  void familySamples() {
    const juce::String F = "samples";
    for (const auto& a : wavAttacks())
      add(F, juce::String(a.name), [this, a] {
        const auto files = sampleFiles();
        if (files.isEmpty()) { note("Test Sound has no samples"); return; }
        Rng r = rng();
        const juce::File target = files[files.size() / 2];
        const Bytes good = readBytes(target);
        const Bytes bad = a.make(good, r);
        if (bad == good) { note("the change does not apply to this file"); return; }
        writeBytes(target, bad);
        writeBytes(input(target.getFileName()), bad);
        openDefinition(odf_, false);
        sweep();
        writeBytes(target, good);
      });
    add(F, "every sample damaged", [this] {
      Rng r = rng();
      std::vector<std::pair<juce::File, Bytes>> keep;
      for (const auto& f : sampleFiles()) {
        keep.emplace_back(f, readBytes(f));
        writeBytes(f, wavAttacks()[size_t(r.below(int(wavAttacks().size())))].make(keep.back().second, r));
      }
      openDefinition(odf_, false);
      sweep();
      for (const auto& [f, b] : keep) writeBytes(f, b);
    });
    add(F, "a sample replaced by a directory", [this] {
      const auto files = sampleFiles();
      if (files.isEmpty()) return;
      const juce::File t = files[0];
      const Bytes good = readBytes(t);
      t.deleteFile();
      t.createDirectory();
      openDefinition(odf_, false);
      t.deleteRecursively();
      writeBytes(t, good);
    });
    add(F, "a sample gone", [this] {
      const auto files = sampleFiles();
      if (files.isEmpty()) return;
      const Bytes good = readBytes(files[0]);
      files[0].deleteFile();
      openDefinition(odf_, false);
      writeBytes(files[0], good);
    });
    for (const char* kind : {"riff-size-max", "data-size-max", "loop-past-end", "random-bytes", "empty"})
      add(F, juce::String("room ") + kind, [this, kind] {
        const juce::File room = organDir_.getChildFile("TestSound").getChildFile("room.wav");
        if (!room.existsAsFile()) { note("Test Sound has no room file"); return; }
        Rng r = rng();
        const Bytes good = readBytes(room);
        for (const auto& a : wavAttacks())
          if (juce::String(a.name) == kind) writeBytes(room, a.make(good, r));
        openDefinition(odf_, false);
        pump(1500);
        checkPlays("the damaged room");
        writeBytes(room, good);
      });
  }

  juce::Array<juce::File> sampleFiles() const {
    juce::Array<juce::File> out;
    for (const auto& f : organDir_.getChildFile("TestSound").findChildFiles(juce::File::findFiles, true, "*.wav"))
      if (f.getFileName() != "room.wav") out.add(f);
    out.sort();
    return out;
  }

  // Every key of the loaded organ, 40 ms each, offline.
  void sweep() {
    if (proc_->stopList().empty()) return;
    const bool was = audio_.running();
    audio_.stop();
    for (const auto& s : proc_->stopList())
      if (s.playable && !s.control) proc_->setStopEngaged(s.stopId, true);
    juce::AudioBuffer<float> buf(2, kBlock);
    long bad = 0;
    float peak = 0.0f;
    for (int note = 24; note <= 108; ++note) {
      for (int b = 0; b < 8; ++b) {
        juce::MidiBuffer midi;
        if (b == 0) midi.addEvent(juce::MidiMessage::noteOn(1, note, 0.9f), 0);
        if (b == 7) midi.addEvent(juce::MidiMessage::noteOff(1, note), kBlock - 1);
        buf.clear();
        proc_->processBlock(buf, midi);
        for (int c = 0; c < 2; ++c)
          for (int i = 0; i < kBlock; ++i) {
            const float x = buf.getSample(c, i);
            if (!std::isfinite(x)) ++bad;
            else peak = std::max(peak, std::abs(x));
          }
      }
    }
    if (bad > 0) anomaly("audio-nan", juce::String(bad) + " samples NaN or infinite over the keyboard");
    if (peak > 8.0f) anomaly("audio-blowup", "the keyboard peaks at " + juce::String(peak, 1));
    if (was) audio_.start(*proc_);
  }

  // The sample cache: damaged after a good load, then the organ loads again
  // and must sound as before.
  void familyCache() {
    const juce::String F = "cache";
    const std::vector<std::string> kinds = {"bits flipped", "cut in half", "zeroed", "one file gone", "random bytes", "every file emptied"};
    for (const auto& kind : kinds)
      add(F, juce::String(kind), [this, kind] {
        openDefinition(odf_, false);
        juce::Array<juce::File> files;
        for (const auto& f : data_.findChildFiles(juce::File::findFiles, true, "*"))
          if (f.getFullPathName().toLowerCase().contains("cache") && f.getSize() > 0) files.add(f);
        if (files.isEmpty()) { note("no cache files after the load"); return; }
        Rng r = rng();
        files.sort();
        const juce::File t = files[r.below(files.size())];
        if (kind == "bits flipped") writeBytes(t, flipped(readBytes(t), r, 256));
        else if (kind == "cut in half") writeBytes(t, truncated(readBytes(t), 0.5));
        else if (kind == "zeroed") writeBytes(t, Bytes(size_t(t.getSize()), 0));
        else if (kind == "one file gone") t.deleteFile();
        else if (kind == "random bytes") writeBytes(t, r.bytes(size_t(t.getSize())));
        else for (const auto& f : files) writeBytes(f, {});
        note("damaged " + t.getRelativePathFrom(data_));
        const auto res = proc_->loadOrgan(odf_, 0, false);
        if (!res.ok) { anomaly("cache-poisoned", "Test Sound fails to load over a damaged cache: " + juce::String(res.error)); return; }
        editor_->organLoadedForTest();
        juce::String why;
        if (!soundLikeBaseline(measure(), why)) anomaly("cache-poisoned", "Test Sound sounds different over a damaged cache: " + why);
        for (const auto& f : files) f.deleteFile();
      });
  }

  // Packages: .orgue and .zip archives, broken, hostile and huge.
  void familyArchives() {
    const juce::String F = "archives";
    auto organEntries = [this] {
      std::vector<ZipEntry> e;
      e.push_back({"TestSound.organ", readBytes(odf_)});
      for (const auto& f : organDir_.getChildFile("TestSound").findChildFiles(juce::File::findFiles, true, "*"))
        e.push_back({"TestSound/" + f.getRelativePathFrom(organDir_.getChildFile("TestSound")).replace("\\", "/"), readBytes(f)});
      return e;
    };
    auto open = [this](const Bytes& zip, const juce::String& name, bool mustWork) {
      const juce::File f = input(name);
      writeBytes(f, zip);
      juce::String error;
      const auto defs = proc_->openPackagedOrgan(f, error);
      result_.error = error;
      if (mustWork && defs.isEmpty()) anomaly("archive-valid-fails", "a good package does not open: " + error);
      if (!mustWork && defs.isEmpty() && error.isEmpty()) anomaly("error-empty", "the package failed and gave no reason");
      for (int i = 0; i < std::min(2, defs.size()); ++i) openDefinition(defs[i], false);
      if (zip.size() > 64u * 1024u * 1024u) f.replaceWithText("(too large to keep)", false, false, "\n");
    };
    add(F, "good .orgue", [=] { open(makeZip(organEntries()), "TestSound.orgue", true); });
    add(F, "good .zip", [=] { open(makeZip(organEntries()), "TestSound.zip", true); });
    add(F, "good .orgue twice", [=] { const auto z = makeZip(organEntries()); open(z, "TestSound.orgue", true); open(z, "TestSound.orgue", true); });
    for (double share : {0.02, 0.3, 0.7, 0.98, 0.9999})
      add(F, "cut at " + juce::String(share * 100.0, 2) + "%", [=] { open(truncated(makeZip(organEntries()), share), "Cut.orgue", false); });
    for (int k = 0; k < 4; ++k)
      add(F, "central directory damaged #" + juce::String(k + 1), [=] {
        Rng r = rng();
        auto z = makeZip(organEntries());
        open(flipped(z, r, 16, z.size() > 2048 ? z.size() - 2048 : 0), "Central.orgue", false);
      });
    for (int k = 0; k < 4; ++k)
      add(F, "local headers damaged #" + juce::String(k + 1), [=] { Rng r = rng(); open(flipped(makeZip(organEntries()), r, 64, 0, 4096), "Local.orgue", false); });
    add(F, "random bytes as .orgue", [=] { Rng r = rng(); open(r.bytes(200000), "Random.orgue", false); });
    add(F, "random bytes as .zip", [=] { Rng r = rng(); open(r.bytes(200000), "Random.zip", false); });
    add(F, "random bytes as .rar", [=] { Rng r = rng(); open(r.bytes(200000), "Random.rar", false); });
    add(F, "RAR signature and garbage", [=] {
      Rng r = rng();
      Bytes b = {'R', 'a', 'r', '!', 0x1a, 0x07, 0x01, 0x00};
      auto t = r.bytes(100000);
      b.insert(b.end(), t.begin(), t.end());
      open(b, "Organ.part1.rar", false);
    });
    add(F, "old RAR signature and garbage", [=] {
      Rng r = rng();
      Bytes b = {'R', 'a', 'r', '!', 0x1a, 0x07, 0x00};
      auto t = r.bytes(100000);
      b.insert(b.end(), t.begin(), t.end());
      open(b, "Organ.CompPkg_Hauptwerk_rar", false);
    });
    add(F, "7z signature and garbage", [=] {
      Rng r = rng();
      Bytes b = {'7', 'z', 0xbc, 0xaf, 0x27, 0x1c};
      auto t = r.bytes(100000);
      b.insert(b.end(), t.begin(), t.end());
      open(b, "Organ.7z", false);
    });
    add(F, "empty file", [=] { open({}, "Empty.orgue", false); });
    add(F, "empty archive", [=] { open(makeZip({}), "Nothing.orgue", false); });
    add(F, "archive without a definition", [=] {
      auto e = organEntries();
      e.erase(e.begin());
      open(makeZip(e), "NoDefinition.orgue", false);
    });
    add(F, "a directory named .orgue", [=] {
      const juce::File d = input("Folder.orgue");
      d.createDirectory();
      juce::String error;
      const auto defs = proc_->openPackagedOrgan(d, error);
      result_.error = error;
    });
    add(F, "entries that climb out", [=] {
      auto e = organEntries();
      e.push_back({"../../mpfz-slip-1.txt", toBytes("slip")});
      e.push_back({"..\\..\\mpfz-slip-2.txt", toBytes("slip")});
      e.push_back({"TestSound/../../../mpfz-slip-3.txt", toBytes("slip")});
      e.push_back({"/tmp/mpfz-slip-4.txt", toBytes("slip")});
      e.push_back({"C:/mpfz-slip-5.txt", toBytes("slip")});
      open(makeZip(e), "Slip.orgue", false);
      checkEscapes("mpfz-slip");
    });
    add(F, "names of 300 characters", [=] {
      auto e = organEntries();
      e.push_back({"TestSound/" + juce::String::repeatedString("n", 300) + ".wav", toBytes("x")});
      open(makeZip(e), "Long.orgue", false);
    });
    add(F, "names Windows refuses", [=] {
      auto e = organEntries();
      for (const char* n : {"TestSound/a:b.wav", "TestSound/a*b.wav", "TestSound/a?b.wav", "TestSound/a|b.wav", "TestSound/a<b>.wav",
                            "TestSound/CON.wav", "TestSound/nul", "TestSound/trailing. ", "TestSound/\x01.wav"})
        e.push_back({n, toBytes("x")});
      open(makeZip(e), "Names.orgue", false);
    });
    add(F, "the definition twice, different", [=] {
      auto e = organEntries();
      e.push_back({"TestSound.organ", toBytes("[Organ]\nChurchName=Impostor\n")});
      open(makeZip(e), "Twice.orgue", false);
    });
    add(F, "a directory entry named like the definition", [=] {
      auto e = organEntries();
      e.erase(e.begin());
      e.push_back({"TestSound.organ/", {}});
      open(makeZip(e), "DirEntry.orgue", false);
    });
    add(F, "a package inside a package", [=] {
      const auto inner = makeZip(organEntries());
      open(makeZip({{"Inner.orgue", inner}}), "Nested.orgue", false);
    });
    add(F, "stored without compression", [=] { open(makeZip(organEntries(), 0), "Stored.orgue", true); });
    add(F, "encryption flag set", [=] {
      auto z = makeZip(organEntries());
      for (size_t i = 0; i + 8 < z.size(); ++i) {
        if (z[i] == 'P' && z[i + 1] == 'K' && z[i + 2] == 3 && z[i + 3] == 4) z[i + 6] |= 1;
        if (z[i] == 'P' && z[i + 1] == 'K' && z[i + 2] == 1 && z[i + 3] == 2) z[i + 8] |= 1;
      }
      open(z, "Locked.orgue", false);
    });
    const int bombMb = envInt("MP_APPWALK_FUZZ_BOMB_MB", 1024);
    if (bombMb > 0) {
      add(F, "definition of " + juce::String(bombMb) + " MB of zeros", [=] {
        auto e = organEntries();
        e[0] = {"TestSound.organ", {}, int64_t(bombMb) * 1024 * 1024};
        open(makeZip(e, 9), "Bomb.orgue", false);
      }, 600);
      add(F, "sample of " + juce::String(bombMb) + " MB of zeros", [=] {
        auto e = organEntries();
        for (auto& x : e)
          if (x.name.endsWith(".wav") && !x.name.endsWith("room.wav")) {
            x.zeros = int64_t(bombMb) * 1024 * 1024;
            x.data.clear();
            break;
          }
        open(makeZip(e, 9), "SampleBomb.orgue", false);
      }, 600);
      add(F, "100,000 empty entries", [=] {
        auto e = organEntries();
        for (int i = 0; i < 100000; ++i) e.push_back({"TestSound/many/" + juce::String(i) + ".txt", {}});
        open(makeZip(e, 0), "Many.orgue", false);
      }, 600);
    }
  }

  // Files with this marker must not appear outside the folders the program
  // owns.
  void checkEscapes(const juce::String& marker) {
    juce::Array<juce::File> places = {dir_, dir_.getParentDirectory(), dir_.getParentDirectory().getParentDirectory(),
                                      data_.getParentDirectory(), juce::File::getSpecialLocation(juce::File::tempDirectory),
                                      juce::File::getSpecialLocation(juce::File::userHomeDirectory),
                                      juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory()};
#if JUCE_WINDOWS
    places.add(juce::File("C:\\"));
#else
    places.add(juce::File("/tmp"));
    places.add(juce::File("/"));
#endif
    for (const auto& p : places)
      for (const auto& f : p.findChildFiles(juce::File::findFiles, false, marker + "*")) {
        anomaly("path-escape", "a file climbed out of its folder: " + f.getFullPathName());
        f.deleteFile();
      }
  }

  // MIDI takes for the recorder: broken files, then played.
  void familyTakes() {
    const juce::String F = "takes";
    auto open = [this](const Bytes& b) {
      const juce::File f = input("take.mid");
      writeBytes(f, b);
      const bool ok = proc_->loadTake(f);
      note(ok ? "the take loads" : "the take is refused");
      if (!ok) return;
      proc_->pressRecorderButton(false, recordings());
      pump(1500);
      proc_->pressRecorderButton(false, recordings());
      pump(200);
    };
    auto withHeader = [](Bytes b, size_t at, std::initializer_list<uint8_t> v) {
      size_t i = at;
      for (auto x : v)
        if (i < b.size()) b[i++] = x;
      return b;
    };
    add(F, "good take", [=] { open(makeMidi()); });
    add(F, "65,535 tracks", [=] { open(withHeader(makeMidi(), 10, {0xff, 0xff})); });
    add(F, "no tracks", [=] { open(withHeader(makeMidi(), 10, {0x00, 0x00})); });
    add(F, "division 0", [=] { open(withHeader(makeMidi(), 12, {0x00, 0x00})); });
    add(F, "SMPTE division", [=] { open(withHeader(makeMidi(), 12, {0xe7, 0x28})); });
    add(F, "format 7", [=] { open(withHeader(makeMidi(), 8, {0x00, 0x07})); });
    add(F, "header length huge", [=] { open(withHeader(makeMidi(), 4, {0xff, 0xff, 0xff, 0xff})); });
    add(F, "track length huge", [=] { open(withHeader(makeMidi(), 18, {0x7f, 0xff, 0xff, 0xff})); });
    add(F, "track length 0", [=] { open(withHeader(makeMidi(), 18, {0, 0, 0, 0})); });
    for (double share : {0.1, 0.5, 0.9})
      add(F, "cut at " + juce::String(share * 100.0, 0) + "%", [=] { open(truncated(makeMidi(), share)); });
    for (int bits : {8, 128})
      add(F, juce::String(bits) + " flipped bits", [=] { Rng r = rng(); open(flipped(makeMidi(), r, bits, 22)); });
    auto track = [](const Bytes& events) {
      Bytes b = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xe0, 'M', 'T', 'r', 'k'};
      putBe32(b, static_cast<uint32_t>(events.size()));
      b.insert(b.end(), events.begin(), events.end());
      return b;
    };
    add(F, "running status first", [=] { open(track({0x00, 0x3c, 0x40, 0x60, 0x3c, 0x00, 0x00, 0xff, 0x2f, 0x00})); });
    add(F, "SysEx length huge", [=] { open(track({0x00, 0xf0, 0xff, 0xff, 0xff, 0x7f, 0x01, 0x02})); });
    add(F, "meta length huge", [=] { open(track({0x00, 0xff, 0x01, 0xff, 0xff, 0xff, 0x7f, 0x41})); });
    add(F, "tempo 0", [=] { open(track({0x00, 0xff, 0x51, 0x03, 0, 0, 0, 0x00, 0x90, 0x3c, 0x40, 0x60, 0x80, 0x3c, 0, 0, 0xff, 0x2f, 0})); });
    add(F, "delta of 0x0FFFFFFF", [=] { open(track({0xff, 0xff, 0xff, 0x7f, 0x90, 0x3c, 0x40, 0x00, 0xff, 0x2f, 0x00})); });
    add(F, "variable length of five bytes", [=] { open(track({0xff, 0xff, 0xff, 0xff, 0xff, 0x7f, 0x90, 0x3c, 0x40})); });
    add(F, "200,000 notes", [=] { open(makeMidi(100000)); }, 240);
    add(F, "random bytes", [=] { Rng r = rng(); open(r.bytes(4096)); });
    add(F, "empty file", [=] { open({}); });
  }

  // MusicXML scores in the score panel.
  void familyScores() {
#ifdef MP_TEST_HAS_SCORE
    const juce::String F = "scores";
    const juce::File trio = juce::File(MP_TEST_FIXTURES_DIR).getChildFile("organ-trio.musicxml");
    auto base = [trio] { return toText(readBytes(trio)); };
    auto open = [this](const Bytes& b, const juce::String& name) {
      writeBytes(input(name), b.size() < 16 * 1024 * 1024 ? b : Bytes());
      mp::ui::ScorePanel panel(*proc_, juce::File(MP_TEST_SCORE_DATA_DIR));
      panel.setSize(1100, 750);
      juce::MemoryBlock m(b.data(), b.size());
      const bool ok = panel.openData(m, name);
      note(ok ? "the score opens" : "the score is refused");
      pump(300);
      picture(panel, "score " + name);
      if (ok) {
        panel.showPage(std::max(1, panel.pageCount()));
        panel.setZoom(250);
        pump(200);
        panel.setZoom(50);
        pump(200);
      }
    };
    add(F, "good score", [=] { open(toBytes(base()), "trio.musicxml"); });
    for (const auto& kind : xmlAttackKinds())
      add(F, "XML " + juce::String(kind), [=] { open(toBytes(xmlAttack(base(), kind)), "attack.musicxml"); }, 180);
    auto replaceAll = [](std::string s, const std::string& tag, const std::string& value) {
      const std::string open = "<" + tag + ">", close = "</" + tag + ">";
      for (size_t a = s.find(open); a != std::string::npos; a = s.find(open, a + 1)) {
        const size_t b = s.find(close, a);
        if (b == std::string::npos) break;
        s.replace(a + open.size(), b - a - open.size(), value);
      }
      return s;
    };
    for (const auto& [tag, value] : std::vector<std::pair<std::string, std::string>>{
             {"divisions", "0"}, {"divisions", "-4"}, {"duration", "0"}, {"duration", "-1"}, {"duration", "1000000000"},
             {"octave", "1000"}, {"octave", "-1000"}, {"alter", "1e9"}, {"step", "Q"}, {"beats", "0"}, {"beat-type", "0"},
             {"fifths", "99"}, {"staves", "1000"}, {"voice", "-1"}, {"actual-notes", "0"}, {"normal-notes", "0"}})
      add(F, "<" + juce::String(tag) + "> " + juce::String(value), [=] { open(toBytes(replaceAll(base(), tag, value)), "values.musicxml"); });
    add(F, "50,000 empty measures", [=] {
      std::string s = base();
      const size_t at = s.rfind("</part>");
      std::string m;
      for (int i = 0; i < 50000; ++i) m += "<measure number=\"" + std::to_string(1000 + i) + "\"/>";
      if (at != std::string::npos) s.insert(at, m);
      open(toBytes(s), "long.musicxml");
    }, 300);
    for (int k = 0; k < 3; ++k)
      add(F, "random damage #" + juce::String(k + 1), [=] {
        Rng r = rng();
        std::string s = base();
        for (int i = 0; i < 4; ++i) s = mutateText(s, r);
        open(toBytes(s), "damaged.musicxml");
      });
    const std::string container =
        "<?xml version=\"1.0\"?><container><rootfiles><rootfile full-path=\"score.musicxml\"/></rootfiles></container>";
    add(F, "good .mxl", [=] { open(makeZip({{"META-INF/container.xml", toBytes(container)}, {"score.musicxml", toBytes(base())}}), "trio.mxl"); });
    add(F, ".mxl without container", [=] { open(makeZip({{"score.musicxml", toBytes(base())}}), "nocontainer.mxl"); });
    add(F, ".mxl pointing nowhere", [=] { open(makeZip({{"META-INF/container.xml", toBytes(container)}}), "nowhere.mxl"); });
    add(F, ".mxl pointing outside", [=] {
      std::string c = container;
      c.replace(c.find("score.musicxml"), 14, "../../../../etc/passwd");
      open(makeZip({{"META-INF/container.xml", toBytes(c)}, {"score.musicxml", toBytes(base())}}), "outside.mxl");
    });
    add(F, ".mxl bomb", [=] {
      open(makeZip({{"META-INF/container.xml", toBytes(container)}, {"score.musicxml", {}, int64_t(512) * 1024 * 1024}}, 9), "bomb.mxl");
    }, 300);
    add(F, "random bytes", [=] { Rng r = rng(); open(r.bytes(65536), "random.musicxml"); });
    add(F, "empty", [=] { open({}, "empty.musicxml"); });
#endif
  }

  // Impulse responses for the reverb, broken and extreme.
  void familyReverb() {
    const juce::String F = "reverb";
    auto feed = [this](const Bytes& b, const juce::String& name) {
      const juce::File f = input(name);
      writeBytes(f, b);
      mp::Convolver c;
      c.prepare({kRate, static_cast<juce::uint32>(512), 2});
      const bool ok = c.loadImpulseResponse(f);
      note(ok ? "the file is taken" : "the file is refused");
      juce::AudioBuffer<float> buf(2, 512);
      Rng r = rng();
      long bad = 0;
      float peak = 0.0f;
      for (int i = 0; i < 300; ++i) {
        for (int ch = 0; ch < 2; ++ch)
          for (int k = 0; k < 512; ++k) buf.setSample(ch, k, static_cast<float>(r.unit() * 0.2 - 0.1));
        c.process(buf);
        for (int ch = 0; ch < 2; ++ch)
          for (int k = 0; k < 512; ++k) {
            const float x = buf.getSample(ch, k);
            if (!std::isfinite(x)) ++bad;
            else peak = std::max(peak, std::abs(x));
          }
        if (i % 20 == 0) pump(20);
      }
      if (bad > 0) anomaly("reverb-nan", juce::String(bad) + " output samples NaN or infinite");
      if (peak > 1000.0f) anomaly("reverb-blowup", "the reverb output peaks at " + juce::String(peak, 0));
    };
    WavSpec ir;
    ir.frames = 48000;
    ir.loop = false;
    ir.cue = false;
    for (const auto& a : wavAttacks())
      add(F, juce::String(a.name), [=] { Rng r = rng(); feed(a.make(makeWav(ir), r), "ir.wav"); });
    add(F, "NaN and infinity", [=] { feed(nanWav(48000), "nan.wav"); });
    add(F, "ten minutes long", [=] { WavSpec s = ir; s.channels = 1; s.frames = 48000 * 600; feed(makeWav(s), "long.wav"); }, 300);
    add(F, "one sample long", [=] { WavSpec s = ir; s.frames = 1; feed(makeWav(s), "one.wav"); });
    add(F, "no samples", [=] { WavSpec s = ir; s.frames = 0; feed(makeWav(s), "none.wav"); });
    add(F, "eight channels", [=] { WavSpec s = ir; s.channels = 8; feed(makeWav(s), "eight.wav"); });
    add(F, "full scale", [=] { WavSpec s = ir; s.level = 1.0; feed(makeWav(s), "loud.wav"); });
    add(F, "at 1 Hz", [=] { WavSpec s = ir; s.rate = 1; s.frames = 10; feed(makeWav(s), "slow.wav"); });
    add(F, "at 768 kHz", [=] { WavSpec s = ir; s.rate = 768000; feed(makeWav(s), "fast.wav"); });
    add(F, "the organ's reverb gets a broken file", [=] {
      openDefinition(odf_, false);
      const juce::File f = input("organ-ir.wav");
      writeBytes(f, nanWav(96000));
      proc_->convolver().loadImpulseResponse(f);
      pump(1500);
      checkPlays("the organ with a NaN room");
    });
  }

  void familyRoomCorrection() {
    const juce::String F = "room correction";
    auto read = [this](const Bytes& b, const juce::String& name) {
      const juce::File f = input(name);
      writeBytes(f, b);
      mp::RoomCorrection::Filter filter;
      juce::String why;
      const bool ok = mp::RoomCorrection::read(f, kRate, filter, &why);
      result_.error = why;
      if (!ok && why.isEmpty()) anomaly("error-empty", "the filter is refused with no reason");
      if (ok)
        for (int c = 0; c < filter.taps.getNumChannels(); ++c)
          for (int i = 0; i < filter.taps.getNumSamples(); ++i)
            if (!std::isfinite(filter.taps.getSample(c, i))) {
              anomaly("filter-nan", "the filter holds NaN or infinity");
              return;
            }
    };
    WavSpec s;
    s.frames = 8192;
    s.loop = false;
    s.cue = false;
    for (const char* kind : {"rate-0", "channels-0", "channels-65535", "bits-0", "data-size-max", "truncated-data", "random-bytes", "empty"})
      add(F, kind, [=] {
        Rng r = rng();
        for (const auto& a : wavAttacks())
          if (juce::String(a.name) == kind) read(a.make(makeWav(s), r), "filter.wav");
      });
    add(F, "NaN taps", [=] { read(nanWav(8192), "nan.wav"); });
    add(F, "a million taps", [=] { WavSpec l = s; l.frames = 1 << 20; read(makeWav(l), "long.wav"); });
    add(F, "text with hostile numbers", [=] {
      Rng r = rng();
      std::string t = "* Measurement\n";
      for (int i = 0; i < 400; ++i) t += std::to_string(20 + i * 50) + " " + std::to_string(r.below(20) - 10) + "\n";
      read(toBytes(attackNumbers(t, r, 0)), "filter.txt");
    });
  }

  // Text formats read by their own parsers, many random inputs each.
  void familyTexts() {
    const juce::String F = "texts";
    struct Parser {
      juce::String name;
      std::function<std::string()> base;
      std::function<void(const std::string&)> parse;
    };
    std::vector<Parser> parsers;
    parsers.push_back({"equaliser text", [] {
                         return std::string("Preamp: -6.1 dB\nFilter 1: ON PK Fc 105 Hz Gain -3.2 dB Q 1.41\n"
                                            "Filter 2: ON LSC Fc 80 Hz Gain 4.0 dB Q 0.71\nFilter 3: ON HSC Fc 9000 Hz Gain -2 dB Q 0.7\n");
                       },
                       [this](const std::string& t) {
                         (void) mp::EqText::parse(t);
                         std::vector<std::string> skipped;
                         Rng r = rng();
                         static const std::vector<std::string> names = {"fuzz", "", std::string(5000, 'n'), "../../mpfz-eq-escape",
                                                                        "..\\..\\mpfz-eq-escape", "/tmp/mpfz-eq-abs", "C:/mpfz-eq-abs",
                                                                        "CON", "a/b", "a\\b", "\x01\x02", "\xff\xfe"};
                         proc_->importEqProfile(r.pick(names), t, skipped);
                       }});
    parsers.push_back({"Scala scale", [] {
                         return std::string("! fuzz.scl\nFuzz\n 12\n!\n 100.0\n 200.0\n 300.0\n 400.0\n 500.0\n 600.0\n"
                                            " 700.0\n 800.0\n 900.0\n 1000.0\n 1100.0\n 2/1\n");
                       },
                       [](const std::string& t) {
                         mp::Temperament out;
                         std::string error;
                         (void) mp::parseScala(t, out, error);
                       }});
    parsers.push_back({"GrandOrgue MIDI", [this] {
                         std::string s;
                         int i = 1;
                         for (const auto& st : proc_->stopList()) {
                           char head[64];
                           std::snprintf(head, sizeof head, "[Stop%03d]\n", i++);
                           s += head + std::string("NumberOfMIDIEvents=1\nMIDIDevice001=Fuzz\nMIDIEventType001=ControlChangeOn\n"
                                                   "MIDIChannel001=1\nMIDIKey001=20\nMIDILowerLimit001=0\nMIDIUpperLimit001=127\n");
                           (void) st;
                         }
                         return s + "[Manual001]\nNumberOfMIDIEvents=1\nMIDIDevice001=Fuzz\nMIDIEventType001=Note\nMIDIChannel001=1\n"
                                    "[Enclosure001]\nNumberOfMIDIEvents=1\nMIDIEventType001=ControlChange\nMIDIKey001=7\n";
                       },
                       [this](const std::string& t) {
                         mp::MidiMap map;
                         (void) mp::importGrandOrgueMidi(t, proc_->organModel(), map);
                       }});
    parsers.push_back({"GrandOrgue settings", [] {
                         return std::string("[Organ]\nVolume=-6\nTemperament=Equal\nTuning=440\n[Rank001]\nAmplitude=100\nGain=0\n"
                                            "Tuning=0\nDelay=0\n[Stop001]\nAmplitude=100\n[Pipe001]\nAmplitude=100\nTuning=5\n");
                       },
                       [this](const std::string& t) {
                         mp::GrandOrgueSettingsReport report;
                         (void) mp::readGrandOrgueSettings(t, proc_->organModel(), report);
                       }});
    parsers.push_back({"jOrgan disposition", [] {
                         return std::string("<?xml version=\"1.0\"?><organ><elements><console id=\"1\" name=\"Console\"/>"
                                            "<keyboard id=\"2\" name=\"Manual\" channel=\"0\" from=\"36\" to=\"96\"/>"
                                            "<rank id=\"3\" name=\"Principal\" program=\"0\" channel=\"1\"/>"
                                            "<stop id=\"4\" name=\"Principal 8\" from=\"36\" to=\"96\" references=\"3\"/>"
                                            "<coupler id=\"5\" name=\"Octave\" transpose=\"12\"/></elements></organ>");
                       },
                       [](const std::string& t) {
                         mp::JOrganDisposition d;
                         std::string error;
                         (void) mp::readJOrganDisposition(t, d, error);
                       }});
    parsers.push_back({"MIDI text", [] { return std::string("F0 7E 7F 06 01 F7"); },
                       [](const std::string& t) {
                         std::vector<uint8_t> out;
                         (void) mp::parseMidiText(t, out);
                         (void) mp::parseProgramText(t);
                       }});
    parsers.push_back({"console profile", [this] {
                         const juce::File f = dir_.getChildFile("profile-base.txt");
                         mp::ConsoleProfile p;
                         mp::ui::saveConsoleProfile(f, p);
                         return toText(readBytes(f));
                       },
                       [this](const std::string& t) {
                         const juce::File f = input("profile.txt");
                         writeBytes(f, toBytes(t));
                         mp::ConsoleProfile p;
                         (void) mp::ui::loadConsoleProfile(f, p);
                       }});
    for (const auto& p : parsers) {
      add(F, p.name + ", mutations", [=] {
        Rng r = rng();
        const std::string base = p.base();
        for (int i = 0; i < 60; ++i) {
          std::string t = base;
          for (int k = 0; k < 1 + r.below(3); ++k) t = mutateText(t, r);
          writeBytes(input("last.txt"), toBytes(t.substr(0, 1 << 20)));
          p.parse(t);
        }
        checkEscapes("mpfz-eq");
      });
      add(F, p.name + ", hostile numbers", [=] {
        Rng r = rng();
        const std::string base = p.base();
        for (int i = 0; i < 40; ++i) p.parse(attackNumbers(base, r, i % 2 ? 0 : 1 + r.below(4)));
      });
      add(F, p.name + ", random bytes", [=] {
        Rng r = rng();
        for (int i = 0; i < 40; ++i) p.parse(toText(r.bytes(static_cast<size_t>(r.below(8192)))));
        p.parse(std::string(4 * 1024 * 1024, 'x'));
        p.parse(std::string());
      });
    }
  }

  // Console pictures: BMP, PNG and the rest, with sizes that lie.
  void familyImages() {
    const juce::String F = "images";
    auto open = [this](const Bytes& b, const juce::String& name) {
      const juce::File f = input(name);
      writeBytes(f, b);
      const double before = rssMb();
      const auto img = mp::loadConsoleImage(f);
      const double grew = rssMb() - before;
      note(img.isValid() ? "decoded " + juce::String(img.getWidth()) + " x " + juce::String(img.getHeight()) : juce::String("refused"));
      if (grew > 1500.0) anomaly("image-memory", "decoding took " + juce::String(grew, 0) + " MB");
      const auto img2 = mp::decodeImage(b.data(), b.size());
      (void) img2;
    };
    add(F, "good BMP", [=] { open(makeBmp(64, 64, 24, 0, 0, 64 * 64 * 3), "good.bmp"); });
    add(F, "BMP width 0", [=] { open(makeBmp(0, 64, 24, 0, 0, 0), "w0.bmp"); });
    add(F, "BMP width -1", [=] { open(makeBmp(-1, 64, 24, 0, 0, 100), "wneg.bmp"); });
    add(F, "BMP 2^31 wide", [=] { open(makeBmp(0x7fffffff, 1, 24, 0, 0, 100), "wide.bmp"); });
    add(F, "BMP 65,536 squared", [=] { open(makeBmp(65536, 65536, 32, 0, 0, 1000), "huge.bmp"); });
    add(F, "BMP height negative", [=] { open(makeBmp(64, -64, 24, 0, 0, 64 * 64 * 3), "top-down.bmp"); });
    add(F, "BMP height minimum", [=] { open(makeBmp(64, int32_t(0x80000000u), 24, 0, 0, 100), "hmin.bmp"); });
    add(F, "BMP 0 bits", [=] { open(makeBmp(64, 64, 0, 0, 0, 1000), "bpp0.bmp"); });
    add(F, "BMP 7 bits", [=] { open(makeBmp(64, 64, 7, 0, 0, 1000), "bpp7.bmp"); });
    add(F, "BMP palette of 2^32", [=] { open(makeBmp(64, 64, 8, 0, 0xffffffffu, 64 * 64), "pal.bmp"); });
    add(F, "BMP 1 bit without palette", [=] { open(makeBmp(64, 64, 1, 0, 0, 512), "mono.bmp"); });
    add(F, "BMP run length garbage", [=] { open(makeBmp(64, 64, 8, 1, 256, 3000), "rle8.bmp"); });
    add(F, "BMP run length 4 garbage", [=] { open(makeBmp(64, 64, 4, 2, 16, 3000), "rle4.bmp"); });
    add(F, "BMP bit fields of 0", [=] { open(makeBmp(64, 64, 32, 3, 0, 64 * 64 * 4), "fields.bmp"); });
    add(F, "BMP data offset past the end", [=] { open(makeBmp(64, 64, 24, 0, 0, 100, 0xfffffff0u), "offset.bmp"); });
    add(F, "BMP pixel data cut", [=] { open(makeBmp(640, 480, 24, 0, 0, 1000), "short.bmp"); });
    add(F, "BMP header cut", [=] { auto b = makeBmp(64, 64, 24, 0, 0, 100); b.resize(30); open(b, "header.bmp"); });
    add(F, "PNG 100,000 squared", [=] { Rng r = rng(); open(makePng(100000, 100000, 8, 6, r.bytes(1000)), "huge.png"); });
    add(F, "PNG 0 wide", [=] { Rng r = rng(); open(makePng(0, 10, 8, 2, r.bytes(100)), "zero.png"); });
    add(F, "PNG bit depth 3", [=] { Rng r = rng(); open(makePng(10, 10, 3, 2, r.bytes(100)), "depth.png"); });
    add(F, "PNG colour type 5", [=] { Rng r = rng(); open(makePng(10, 10, 8, 5, r.bytes(100)), "colour.png"); });
    add(F, "PNG data garbage", [=] { Rng r = rng(); open(makePng(256, 256, 8, 6, r.bytes(5000)), "garbage.png"); });
    add(F, "JPEG garbage", [=] { Rng r = rng(); Bytes b = {0xff, 0xd8, 0xff, 0xe0}; auto t = r.bytes(20000); b.insert(b.end(), t.begin(), t.end()); open(b, "x.jpg"); });
    add(F, "GIF 65,535 squared", [=] {
      Bytes b = toBytes("GIF89a");
      put16(b, 65535);
      put16(b, 65535);
      b.push_back(0xf7);
      b.push_back(0);
      b.push_back(0);
      Rng r = rng();
      auto t = r.bytes(2000);
      b.insert(b.end(), t.begin(), t.end());
      open(b, "huge.gif");
    });
    add(F, "random bytes as .png", [=] { Rng r = rng(); open(r.bytes(10000), "random.png"); });
    add(F, "empty file", [=] { open({}, "empty.bmp"); });
  }

  // The plugin's saved state, as a host hands it back.
  void familyState() {
    const juce::String F = "plugin state";
    auto apply = [this](const Bytes& b) {
      writeBytes(input("state.bin"), b);
      proc_->setStateInformation(b.empty() ? nullptr : b.data(), static_cast<int>(b.size()));
      pump(200);
      juce::MemoryBlock again;
      proc_->getStateInformation(again);
      checkPlays("the organ after the state");
    };
    auto good = [this] {
      juce::MemoryBlock m;
      proc_->getStateInformation(m);
      const auto* p = static_cast<const uint8_t*>(m.getData());
      return Bytes(p, p + m.getSize());
    };
    add(F, "nothing", [=] { apply({}); });
    add(F, "one byte", [=] { apply({0x21}); });
    add(F, "good state", [=] { openDefinition(odf_, false); apply(good()); });
    for (double share : {0.1, 0.5, 0.9}) add(F, "cut at " + juce::String(share * 100.0, 0) + "%", [=] { apply(truncated(good(), share)); });
    for (int bits : {16, 256}) add(F, juce::String(bits) + " flipped bits", [=] { Rng r = rng(); apply(flipped(good(), r, bits)); });
    add(F, "size field huge", [=] { auto b = good(); patch32(b, 4, 0x7fffffffu); apply(b); });
    add(F, "size field negative", [=] { auto b = good(); patch32(b, 4, 0x80000001u); apply(b); });
    add(F, "hostile numbers", [=] { Rng r = rng(); apply(toBytes(attackNumbers(toText(good()), r, 0))); });
    for (const char* kind : {"billion-laughs", "deep-nesting", "attribute-flood", "external-entity"})
      add(F, juce::String("XML ") + kind, [=] {
        auto b = good();
        auto s = toText(b);
        const auto at = s.find('<');
        if (at == std::string::npos) { note("the state holds no XML"); return; }
        const auto x = xmlAttack(s.substr(at), kind);
        Bytes out(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(at));
        out.insert(out.end(), x.begin(), x.end());
        patch32(out, 4, static_cast<uint32_t>(x.size()));
        apply(out);
      }, 180);
    add(F, "random bytes", [=] { Rng r = rng(); apply(r.bytes(65536)); });
    add(F, "50 MB of random bytes", [=] { Rng r = rng(); apply(r.bytes(50 << 20)); }, 180);
    add(F, "the state of another organ", [=] {
      openDefinition(juce::File(MP_TEST_FIXTURES_DIR).getChildFile("minimal.Organ_Hauptwerk_xml"), true);
      const auto other = good();
      openDefinition(odf_, false);
      apply(other);
    });
  }

  // The program's own settings files, broken between two runs.
  void familySettings() {
    const juce::String F = "settings";
    const std::vector<std::string> kinds = {"empty", "4 KB of garbage", "cut in half", "flipped bits", "NUL bytes", "50 MB of garbage",
                                            "a directory in its place", "hostile numbers"};
    for (const auto& kind : kinds)
      add(F, juce::String(kind), [this, kind] {
        openDefinition(odf_, false);
        proc_->saveSettings();
        proc_->saveCombinations();
        pump(200);
        quitApp();
        juce::Array<juce::File> files;
        for (const auto& f : data_.findChildFiles(juce::File::findFiles, true, "*"))
          if (!f.getFullPathName().toLowerCase().contains("cache") && f.getFileName() != "program.log" && f.getSize() < (64 << 20))
            files.add(f);
        files.sort();
        Rng r = rng();
        std::vector<std::pair<juce::File, Bytes>> keep;
        for (const auto& f : files) {
          const Bytes b = readBytes(f);
          keep.emplace_back(f, b);
          if (kind == "empty") writeBytes(f, {});
          else if (kind == "4 KB of garbage") writeBytes(f, r.bytes(4096));
          else if (kind == "cut in half") writeBytes(f, truncated(b, 0.5));
          else if (kind == "flipped bits") writeBytes(f, flipped(b, r, 32));
          else if (kind == "NUL bytes") writeBytes(f, Bytes(b.size(), 0));
          else if (kind == "50 MB of garbage") writeBytes(f, r.bytes(50 << 20));
          else if (kind == "a directory in its place") { f.deleteFile(); f.createDirectory(); }
          else writeBytes(f, toBytes(attackNumbers(toText(b), r, 0)));
        }
        note(juce::String(files.size()) + " settings files damaged");
        makeApp();
        const auto res = proc_->loadOrgan(odf_, 0, false);
        if (!res.ok) anomaly("settings-break-load", "Test Sound no longer loads: " + juce::String(res.error));
        else {
          editor_->organLoadedForTest();
          const auto s = measure();
          if (!s.finite) anomaly("audio-nan", "NaN after damaged settings");
          else if (s.rmsDb < -90.0) anomaly("settings-silent", "Test Sound is silent after damaged settings");
        }
        picture(*editor_, "after damaged settings");
        quitApp();
        for (const auto& [f, b] : keep) {
          if (f.isDirectory()) f.deleteRecursively();
          writeBytes(f, b);
        }
        makeApp();
      }, 300);
  }

  // MIDI input storms, then silence must return.
  void familyMidiIn() {
    const juce::String F = "midi in";
    auto storm = [this](int mode, int seconds) {
      openDefinition(odf_, false);
      audio_.start(*proc_);
      audio_.storm = mode;
      pump(seconds * 1000);
      audio_.storm = AudioPump::Silent;
      audio_.releaseAll = true;
      pump(14000);
      if (audio_.recentPeak > 0.003f)
        anomaly("stuck-notes", "sound goes on 14 s after every key was released, at " +
                                   juce::String(juce::Decibels::gainToDecibels(audio_.recentPeak.load()), 1) + " dB");
      audio_.storm = AudioPump::Calm;
    };
    add(F, "random notes and controllers", [=] { storm(AudioPump::Notes, 5); }, 120);
    add(F, "raw garbage bytes", [=] { storm(AudioPump::Garbage, 5); }, 120);
    add(F, "SysEx flood", [=] { storm(AudioPump::SysexFlood, 4); }, 120);
    add(F, "every note on every channel", [=] { storm(AudioPump::AllNotes, 4); }, 120);
    add(F, "clock and active sensing flood", [=] { storm(AudioPump::Clock, 4); }, 120);
#ifdef MP_TEST_HAS_API
    add(F, "SysEx requests with garbage", [this] {
      long replies = 0;
      mp::api::SysexTransport t(*proc_, [&replies](const juce::MidiMessage&) { ++replies; });
      Rng r = rng();
      const auto head = mp::api::fuzzSysexHeader();
      for (int i = 0; i < 3000; ++i) {
        Bytes body = head;
        const auto tail = r.bytes(static_cast<size_t>(r.below(i % 10 == 0 ? 60000 : 64)));
        for (auto x : tail) body.push_back(x & 0x7f);
        const auto m = juce::MidiMessage::createSysExMessage(body.data(), static_cast<int>(body.size()));
        (void) mp::api::SysexTransport::isOurs(m);
        t.handle(m);
        if (i % 200 == 0) {
          t.pollNow();
          pump(10);
        }
      }
      note(juce::String(replies) + " replies");
    });
#endif
    add(F, "fresh start after the storms", [this] { quitApp(); makeApp(); });
  }

  // The control API over raw sockets: broken HTTP, hostile values, floods.
  void familyApi() {
#ifdef MP_TEST_HAS_API
    const juce::String F = "api";
    struct Request {
      juce::String name;
      std::string raw;
      int holdMs = 0;
    };
    const std::string H = " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n";
    auto put = [H](const std::string& path, const std::string& body) {
      return "PUT " + path + H + "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };
    std::vector<Request> reqs = {
        {"URL of a megabyte", "GET /" + std::string(1 << 20, 'a') + H + "\r\n"},
        {"header of 100 KB", "GET /api/v1" + H + "X-Fuzz: " + std::string(100000, 'h') + "\r\n\r\n"},
        {"10,000 headers", [H] { std::string s = "GET /api/v1" + H; for (int i = 0; i < 10000; ++i) s += "X-" + std::to_string(i) + ": 1\r\n"; return s + "\r\n"; }()},
        {"header without colon", "GET /api/v1" + H + "NoColonHere\r\n\r\n"},
        {"bare line feeds", "GET /api/v1 HTTP/1.1\nHost: x\n\n"},
        {"NUL in the path", std::string("GET /api/v1\0/x", 14) + H + "\r\n"},
        {"unknown method", "FUZZ /api/v1" + H + "\r\n"},
        {"HTTP/9.9", "GET /api/v1 HTTP/9.9\r\nHost: x\r\n\r\n"},
        {"no version", "GET /api/v1\r\n\r\n"},
        {"only spaces", std::string(5000, ' ') + "\r\n\r\n"},
        {"binary garbage", [] { Rng r(5); return toText(r.bytes(20000)); }()},
        {"length -1", "PUT /api/v1/switches/1/value" + H + "Content-Length: -1\r\n\r\n1"},
        {"length past the body", "PUT /api/v1/switches/1/value" + H + "Content-Length: 99999999999\r\n\r\n1234567890", 2500},
        {"length short of the body", "PUT /api/v1/switches/1/value" + H + "Content-Length: 5\r\n\r\n" + std::string(50, '1')},
        {"bad chunk size", "PUT /api/v1/switches/1/value" + H + "Transfer-Encoding: chunked\r\n\r\nffffffffffffffff\r\n1\r\n0\r\n\r\n"},
        {"chunked and length", "PUT /api/v1/switches/1/value" + H + "Transfer-Encoding: chunked\r\nContent-Length: 3\r\n\r\n1\r\n1\r\n0\r\n\r\n"},
        {"1,000 requests in one write", [] { std::string s; for (int i = 0; i < 1000; ++i) s += "GET /api/v1 HTTP/1.1\r\nHost: x\r\n\r\n"; return s; }()},
        {"switch id past 64 bits", "GET /api/v1/switches/99999999999999999999999/value" + H + "\r\n"},
        {"page past 32 bits", "GET /api/v1/pages/4294967296/picture" + H + "\r\n"},
        {"page 0", "GET /api/v1/pages/0/picture" + H + "\r\n"},
        {"type of a megabyte", "GET /api/v1/" + std::string(1 << 20, 'x') + H + "\r\n"},
        {"parent folder", "GET /.." + H + "\r\n"},
        {"parent folders", "GET /../../../../etc/passwd" + H + "\r\n"},
        {"encoded parent folders", "GET /%2e%2e/%2e%2e/%2e%2e/etc/passwd" + H + "\r\n"},
        {"Windows parent folders", "GET /..\\..\\..\\Windows\\win.ini" + H + "\r\n"},
        {"dots", "GET /...." + H + "\r\n"},
        {"NUL before an extension", "GET /index.html%00.png" + H + "\r\n"},
        {"value empty", put("/api/v1/switches/1/value", "")},
        {"value text", put("/api/v1/switches/1/value", "abc")},
        {"value 1e309", put("/api/v1/switches/1/value", "{\"value\":1e309}")},
        {"value NaN", put("/api/v1/switches/1/value", "{\"value\":NaN}")},
        {"value -1", put("/api/v1/controls/1/value", "{\"value\":-1}")},
        {"value 2^31", put("/api/v1/controls/1/value", "{\"value\":2147483648}")},
        {"value null", put("/api/v1/switches/1/value", "{\"value\":null}")},
        {"value object", put("/api/v1/switches/1/value", "{\"value\":{\"a\":[1,2,{}]}}")},
        {"JSON nested 100,000 deep", put("/api/v1/switches/1/value", std::string(100000, '[') + std::string(100000, ']'))},
        {"JSON unclosed 100,000 deep", put("/api/v1/switches/1/value", std::string(100000, '{'))},
        {"JSON of 10 MB", put("/api/v1/switches/1/value", "{\"value\":\"" + std::string(10 << 20, 'v') + "\"}")},
        {"JSON invalid UTF-8", put("/api/v1/switches/1/value", "{\"value\":\"\xc3\x28\xff\"}")},
        {"pointer at 1e308", "POST /api/v1/pages/1/pointer" + H + "Content-Length: 25\r\n\r\n{\"x\":1e308,\"y\":-1e308}   "},
        {"pointer NaN", "POST /api/v1/pages/1/pointer" + H + "Content-Length: 21\r\n\r\n{\"x\":\"NaN\",\"y\":null}"},
        {"pointer without fields", "POST /api/v1/pages/1/pointer" + H + "Content-Length: 2\r\n\r\n{}"},
        {"program garbage", put("/api/v1/program/fuzz", "{\"value\":[[[[[[]]]]]]}")},
        {"cookie with line breaks", "GET /api/v1" + H + "Cookie: a=%0d%0aSet-Cookie:%20x\r\n\r\n"},
        {"bearer of a megabyte", "PUT /api/v1/switches/1/value" + H + "Authorization: Bearer " + std::string(1 << 20, 't') + "\r\nContent-Length: 1\r\n\r\n1"},
        {"empty bearer", "PUT /api/v1/switches/1/value" + H + "Authorization: Bearer \r\nContent-Length: 1\r\n\r\n1"},
    };
    for (const auto& q : reqs)
      add(F, q.name, [this, q] {
        ApiRig rig(*this);
        if (!rig.ok) return;
        const auto reply = exchange(rig.port(), q.raw, 4000, q.holdMs);
        note("answer: " + (reply.connected ? (reply.status.isEmpty() ? juce::String("none") : reply.status) : juce::String("no connection")));
        if (reply.status.contains(" 5")) anomaly("api-5xx", q.name + " answers " + reply.status);
        if (reply.body.contains("root:") || reply.body.contains("[fonts]") || reply.body.contains("for 16-bit app support"))
          anomaly("api-traversal", q.name + " returns a file from outside the web folder");
        rig.alive(q.name);
      }, 120);
    add(F, "40 event streams", [this] {
      ApiRig rig(*this);
      if (!rig.ok) return;
      std::vector<std::unique_ptr<juce::StreamingSocket>> streams;
      for (int i = 0; i < 40; ++i) {
        auto s = std::make_unique<juce::StreamingSocket>();
        if (s->connect("127.0.0.1", rig.port(), 2000)) {
          const std::string r = "GET /api/v1/events HTTP/1.1\r\nHost: x\r\n\r\n";
          s->write(r.data(), static_cast<int>(r.size()));
          streams.push_back(std::move(s));
        }
        pump(10);
      }
      rig.alive("40 open event streams");
      streams.clear();
      pump(300);
      rig.alive("after the streams close");
    }, 120);
    add(F, "slow senders", [this] {
      ApiRig rig(*this);
      if (!rig.ok) return;
      std::atomic<bool> go{true};
      std::vector<std::thread> slow;
      const int port = rig.port();
      for (int i = 0; i < 40; ++i)
        slow.emplace_back([&go, port] {
          juce::StreamingSocket s;
          if (!s.connect("127.0.0.1", port, 2000)) return;
          const std::string r = "GET /api/v1 HTTP/1.1\r\nHost: x\r\nX-Slow: ";
          for (size_t k = 0; go && k < 400; ++k) {
            s.write(&r[k % r.size()], 1);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
          }
        });
      pump(1500);
      rig.alive("40 slow senders");
      go = false;
      for (auto& t : slow) t.join();
    }, 120);
    add(F, "half-open connections", [this] {
      ApiRig rig(*this);
      if (!rig.ok) return;
      std::vector<std::unique_ptr<juce::StreamingSocket>> idle;
      for (int i = 0; i < 100; ++i) {
        auto s = std::make_unique<juce::StreamingSocket>();
        if (s->connect("127.0.0.1", rig.port(), 1000)) idle.push_back(std::move(s));
      }
      rig.alive("100 idle connections");
    }, 120);
    add(F, "connect and drop", [this] {
      ApiRig rig(*this);
      if (!rig.ok) return;
      for (int i = 0; i < 300; ++i) {
        juce::StreamingSocket s;
        if (s.connect("127.0.0.1", rig.port(), 500) && i % 2) s.write("GET /api", 8);
      }
      rig.alive("300 dropped connections");
    }, 120);
    add(F, "32 clients changing switches during a load", [this] {
      ApiRig rig(*this);
      if (!rig.ok) return;
      std::atomic<bool> go{true};
      std::vector<std::thread> clients;
      const int port = rig.port();
      for (int i = 0; i < 32; ++i)
        clients.emplace_back([&go, port, i] {
          Rng r(static_cast<uint64_t>(i) + 99);
          while (go) {
            const std::string body = "{\"value\":" + std::to_string(r.below(2)) + "}";
            const std::string q = "PUT /api/v1/switches/" + std::to_string(1 + r.below(30)) + "/value HTTP/1.1\r\nHost: x\r\nConnection: close\r\nContent-Length: " +
                                  std::to_string(body.size()) + "\r\n\r\n" + body;
            exchangeOn(port, q, 1000, 0);
          }
        });
      for (int k = 0; k < 3; ++k) {
        openDefinition(odf_, false);
        pump(500);
      }
      go = false;
      for (auto& t : clients) t.join();
      rig.alive("after the load storm");
    }, 240);
    add(F, "server restarted 50 times", [this] {
      for (int i = 0; i < 50; ++i) {
        ApiRig rig(*this);
        if (!rig.ok) return;
        if (i % 10 == 0) rig.alive("restart " + juce::String(i));
      }
    }, 240);
#endif
  }

#ifdef MP_TEST_HAS_API
  struct Reply {
    bool connected = false;
    juce::String status, body;
  };

  // One raw exchange on a socket, on the calling thread.
  static Reply exchangeOn(int port, const std::string& raw, int readMs, int holdMs) {
    Reply out;
    juce::StreamingSocket s;
    if (!s.connect("127.0.0.1", port, 2000)) return out;
    out.connected = true;
    size_t sent = 0;
    while (sent < raw.size()) {
      const int n = s.write(raw.data() + sent, static_cast<int>(std::min<size_t>(raw.size() - sent, 65536)));
      if (n <= 0) break;
      sent += static_cast<size_t>(n);
    }
    if (holdMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(holdMs));
    std::string got;
    char buf[8192];
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(readMs);
    while (std::chrono::steady_clock::now() < end && got.size() < (1u << 20)) {
      const int ready = s.waitUntilReady(true, 100);
      if (ready < 0) break;
      if (ready == 0) continue;
      const int n = s.read(buf, sizeof buf, false);
      if (n <= 0) break;
      got.append(buf, static_cast<size_t>(n));
    }
    const auto line = got.substr(0, got.find("\r\n"));
    out.status = juce::String::fromUTF8(line.c_str()).substring(0, 80);
    const auto b = got.find("\r\n\r\n");
    if (b != std::string::npos) out.body = juce::String::fromUTF8(got.substr(b + 4, 4096).c_str());
    return out;
  }

  // The same with the message loop turning, as the server needs it.
  Reply exchange(int port, const std::string& raw, int readMs, int holdMs) {
    Reply out;
    std::atomic<bool> done{false};
    std::thread t([&] {
      out = exchangeOn(port, raw, readMs, holdMs);
      done = true;
    });
    pumpUntil([&done] { return done.load(); }, readMs + holdMs + 10000);
    t.join();
    return out;
  }

  struct ApiRig {
    Fuzz& f;
    std::unique_ptr<mp::api::ApiServer> server;
    bool ok = false;
    explicit ApiRig(Fuzz& fuzz) : f(fuzz) {
      if (f.proc_->stopList().empty()) f.openDefinition(f.odf_, false);
      server = std::make_unique<mp::api::ApiServer>(*f.proc_);
      mp::api::ServerSettings s;
      s.enabled = true;
      s.port = 0;
      s.loopbackOnly = true;
      juce::String error;
      ok = server->apply(s, error) && server->running();
      if (!ok) f.anomaly("api-start", "the server does not start: " + error);
    }
    ~ApiRig() {
      if (server != nullptr) server->stop();
    }
    int port() const { return server->port(); }
    void alive(const juce::String& after) {
      const auto r = f.exchange(port(), "GET /api/v1 HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", 5000, 0);
      if (!r.status.contains(" 200")) f.anomaly("api-dead", "the server does not answer after " + after + " (" + r.status + ")");
    }
  };
#endif

  // OSC over UDP: broken packets, nested bundles, floods.
  void familyOsc() {
#ifdef MP_TEST_HAS_API
    const juce::String F = "osc";
    auto pad = [](Bytes& b) { while (b.size() % 4) b.push_back(0); };
    auto str = [&pad](Bytes& b, const std::string& s) { b.insert(b.end(), s.begin(), s.end()); b.push_back(0); pad(b); };
    auto message = [&str](const std::string& address, const std::string& tags, const Bytes& args) {
      Bytes b;
      str(b, address);
      str(b, tags);
      b.insert(b.end(), args.begin(), args.end());
      return b;
    };
    auto nested = [&str](int depth) {
      Bytes inner;
      str(inner, "/mp/fuzz");
      str(inner, ",");
      for (int i = 0; i < depth; ++i) {
        Bytes b;
        str(b, "#bundle");
        for (int k = 0; k < 8; ++k) b.push_back(0);
        putBe32(b, static_cast<uint32_t>(inner.size()));
        b.insert(b.end(), inner.begin(), inner.end());
        inner = b;
      }
      return inner;
    };
    std::vector<std::pair<juce::String, Bytes>> packets = {
        {"tags claim 1,000 arguments", message("/mp/switches/1/value", "," + std::string(1000, 'i'), {0, 0, 0, 1})},
        {"string without its end", [] { Bytes b = toBytes("/mp/switches/1/value"); b.resize(4000, 'x'); return b; }()},
        {"blob of 2^31", message("/mp/x", ",b", {0x7f, 0xff, 0xff, 0xff, 1, 2, 3, 4})},
        {"bundle 1,000 deep", nested(1000)},
        {"bundle 33 deep", nested(33)},
        {"bundle size that lies", [&str] { Bytes b; str(b, "#bundle"); for (int k = 0; k < 8; ++k) b.push_back(0); putBe32(b, 0x7fffffff); b.push_back(1); return b; }()},
        {"no type tags", [&str] { Bytes b; str(b, "/mp/switches/1/value"); putBe32(b, 1); return b; }()},
        {"float NaN", message("/mp/controls/1/value", ",f", {0x7f, 0xc0, 0, 0})},
        {"int minimum", message("/mp/controls/1/value", ",i", {0x80, 0, 0, 0})},
        {"address of 60 KB", message("/" + std::string(60000, 'a'), ",i", {0, 0, 0, 1})},
        {"wildcards", message("/*/*/*/[!a-z]{x,y}?", ",i", {0, 0, 0, 1})},
        {"empty packet", {}},
        {"three bytes", {1, 2, 3}},
    };
    for (const auto& [name, packet] : packets)
      add(F, name, [this, name, packet] {
        (void) mp::api::OscTransport::packetWithinLimits(packet.data(), packet.size());
        sendOsc({packet});
      });
    add(F, "2,000 random packets", [this] {
      Rng r = rng();
      std::vector<Bytes> v;
      for (int i = 0; i < 2000; ++i) v.push_back(r.bytes(static_cast<size_t>(r.below(i % 50 == 0 ? 65000 : 512))));
      for (const auto& p : v) (void) mp::api::OscTransport::packetWithinLimits(p.data(), p.size());
      sendOsc(v);
    }, 180);
    add(F, "2,000 mutated messages", [this, message] {
      Rng r = rng();
      const Bytes good = message("/mp/switches/1/value", ",i", {0, 0, 0, 1});
      std::vector<Bytes> v;
      for (int i = 0; i < 2000; ++i) v.push_back(flipped(good, r, 1 + r.below(16)));
      sendOsc(v);
    }, 180);
#endif
  }

#ifdef MP_TEST_HAS_API
  void sendOsc(const std::vector<Bytes>& packets) {
    if (proc_->stopList().empty()) openDefinition(odf_, false);
    mp::api::OscTransport osc(*proc_);
    juce::String error;
    int port = 0;
    Rng r = rng();
    for (int i = 0; i < 10 && port == 0; ++i) {
      const int p = 41000 + r.below(8000);
      if (osc.start(p, error, true)) port = p;
    }
    if (port == 0) {
      anomaly("osc-start", "OSC does not start: " + error);
      return;
    }
    juce::DatagramSocket sock;
    for (size_t i = 0; i < packets.size(); ++i) {
      const auto& p = packets[i];
      sock.write("127.0.0.1", port, p.empty() ? "" : reinterpret_cast<const char*>(p.data()), static_cast<int>(p.size()));
      if (i % 50 == 0) pump(5);
    }
    pump(500);
    osc.pollNow();
    osc.stop();
  }
#endif

  // Loads interrupted at every moment: cancel, close the dialog, start
  // another load, close the editor, change the device, send a state.
  void familyLifecycle() {
    const juce::String F = "lifecycle";
    const std::vector<juce::String> actions = {"cancel", "close the dialog", "escape", "load the same organ", "load another organ",
                                               "load a broken file", "close the editor", "change the device", "recall a state",
                                               "MIDI storm"};
    auto organs = std::vector<std::pair<juce::String, std::vector<int>>>{{"Test Sound", {0, 1, 5, 20, 50, 100, 250, 500, 1000, 3000}}};
    if (realOdf_ != juce::File()) organs.push_back({realOdf_.getFileNameWithoutExtension(), {0, 50, 500, 3000}});
    add(F, "warm up", [this] {
      const auto organ = lifecycleOrgan(false);
      editor_->loadOrgan(organ);
      waitLoadEnd(240000);
      if (realOdf_ != juce::File()) {
        editor_->loadOrgan(realOdf_);
        waitLoadEnd(600000);
      }
    }, 900);
    for (const auto& [organName, delays] : organs) {
      const bool real = organName != "Test Sound";
      for (const auto& action : actions)
        for (int d : delays)
          add(F, organName + ": " + action + " after " + juce::String(d) + " ms", [this, action, d, real] { interrupt(action, d, real); },
              real ? 900 : 240);
    }
    add(F, "30 loads in a row", [this] {
      Rng r = rng();
      for (int i = 0; i < 30; ++i) {
        editor_->loadOrgan(i % 3 == 2 ? juce::File(MP_TEST_FIXTURES_DIR).getChildFile("minimal.Organ_Hauptwerk_xml") : odf_);
        pump(20);
        if (r.chance(0.3)) proc_->cancelLoad();
      }
      waitLoadEnd(240000);
      editor_->loadOrgan(odf_);
      waitLoadEnd(120000);
      juce::String why;
      if (!soundLikeBaseline(measure(), why)) anomaly("lifecycle-state", "Test Sound after 30 loads: " + why);
    }, 600);
    add(F, "20 loads, memory", [this] {
      for (int i = 0; i < 3; ++i) openDefinition(odf_, false);
      const double start = rssMb();
      for (int i = 0; i < 20; ++i) openDefinition(odf_, false);
      const double grew = rssMb() - start;
      note("memory grew " + juce::String(grew, 0) + " MB over 20 loads");
      if (grew > 200.0) anomaly("memory-leak", juce::String(grew, 0) + " MB more after 20 loads of Test Sound");
    }, 600);
  }

  juce::File lifecycleOrgan(bool real) const { return real && realOdf_ != juce::File() ? realOdf_ : odf_; }

  void waitLoadEnd(int ms) {
    const auto before = desktopNow();
    const bool ended = pumpUntil([this] { return !proc_->organLoading(); }, ms);
    if (!ended) anomaly("load-never-ends", "the load still runs after " + juce::String(ms / 1000) + " s");
    pump(400);
    // First-time questions and error boxes: answer them by closing.
    closeNewWindows({}, "after the load");
  }

  void interrupt(const juce::String& action, int delayMs, bool real) {
    const juce::File organ = lifecycleOrgan(real);
    const auto before = desktopNow();
    editor_->loadOrgan(organ);
    if (action == "MIDI storm") audio_.storm = AudioPump::Notes;
    pump(delayMs);
    juce::DialogWindow* dialog = nullptr;
    for (auto* c : desktopNow())
      if (std::find(before.begin(), before.end(), c) == before.end())
        if (auto* d = dynamic_cast<juce::DialogWindow*>(c)) dialog = d;
    if (dialog != nullptr) picture(*dialog, "loading dialog");
    if (action == "cancel") proc_->cancelLoad();
    else if (action == "close the dialog") { if (dialog != nullptr) static_cast<juce::DocumentWindow*>(dialog)->closeButtonPressed(); else note("no dialog to close"); }
    else if (action == "escape") { if (dialog != nullptr) static_cast<juce::Component*>(dialog)->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)); else note("no dialog"); }
    else if (action == "load the same organ") editor_->loadOrgan(organ);
    else if (action == "load another organ") editor_->loadOrgan(real ? odf_ : juce::File(MP_TEST_FIXTURES_DIR).getChildFile("minimal.Organ_Hauptwerk_xml"));
    else if (action == "load a broken file") {
      const juce::File f = input("broken.organ");
      Rng r = rng();
      writeBytes(f, r.bytes(5000));
      editor_->loadOrgan(f);
    } else if (action == "close the editor") {
      dropEditor();
      pump(300);
      makeEditor();
    } else if (action == "change the device") {
      audio_.stop();
      proc_->releaseResources();
      Rng r = rng();
      const int sizes[] = {1, 17, 64, 4096};
      const double rates[] = {44100.0, 96000.0, 22050.0};
      audio_.blockSize = sizes[r.below(4)];
      audio_.rate = rates[r.below(3)];
      proc_->setRateAndBufferSizeDetails(audio_.rate, audio_.blockSize);
      proc_->prepareToPlay(audio_.rate, audio_.blockSize);
      audio_.start(*proc_);
      note("device now " + juce::String(audio_.rate, 0) + " Hz, " + juce::String(audio_.blockSize) + " frames");
    } else if (action == "recall a state") {
      juce::MemoryBlock m;
      proc_->getStateInformation(m);
      proc_->setStateInformation(m.getData(), static_cast<int>(m.getSize()));
    }
    waitLoadEnd(real ? 600000 : 120000);
    audio_.storm = AudioPump::Calm;
    picture(*editor_, "after " + action);
    if (!proc_->stopList().empty()) checkPlays("the organ after " + action);
    if (action == "change the device") {
      audio_.stop();
      proc_->releaseResources();
      audio_.blockSize = kBlock;
      audio_.rate = kRate;
      proc_->setRateAndBufferSizeDetails(kRate, kBlock);
      proc_->prepareToPlay(kRate, kBlock);
      audio_.start(*proc_);
    }
  }

  // Quitting in the middle of work. Each case starts a task, quits at a
  // moment, starts the program again and checks that Test Sound loads and
  // sounds as before and that recordings still open.
  void familyShutdown() {
    const juce::String F = "shutdown";
    std::vector<juce::String> tasks = {"organ load", "real organ load", "audio recording", "MIDI recording", "take playback",
                                       "reverb build", "MIDI storm", "settings save"};
#ifdef MP_TEST_HAS_API
    tasks.push_back("open API connections");
#endif
    for (const auto& task : tasks) {
      if (task == "real organ load" && realOdf_ == juce::File()) continue;
      for (int d : {0, 30, 300, 1500})
        add(F, task + ", quit after " + juce::String(d) + " ms", [this, task, d] { quitDuring(task, d); }, 900);
    }
  }

  void quitDuring(const juce::String& task, int delayMs) {
    recordings().deleteRecursively();
    recordings().createDirectory();
    proc_->rememberDialogFolder("recording", recordings());
    if (proc_->stopList().empty()) openDefinition(odf_, false);
    audio_.start(*proc_);
#ifdef MP_TEST_HAS_API
    std::unique_ptr<ApiRig> rig;
    std::vector<std::unique_ptr<juce::StreamingSocket>> sockets;
#endif
    if (task == "organ load") editor_->loadOrgan(odf_);
    else if (task == "real organ load") editor_->loadOrgan(realOdf_);
    else if (task == "audio recording") {
      const auto f = proc_->startAudioRecording();
      note("recording to " + f.getFileName());
      audio_.storm = AudioPump::Notes;
    } else if (task == "MIDI recording") {
      proc_->pressRecorderButton(true, recordings());
      audio_.storm = AudioPump::Notes;
    } else if (task == "take playback") {
      const juce::File take = input("take.mid");
      writeBytes(take, makeMidi(400));
      proc_->loadTake(take);
      proc_->pressRecorderButton(false, recordings());
    } else if (task == "reverb build") {
      const juce::File ir = input("long-ir.wav");
      WavSpec s;
      s.frames = 48000 * 60;
      s.loop = false;
      s.cue = false;
      writeBytes(ir, makeWav(s));
      proc_->convolver().loadImpulseResponse(ir);
    } else if (task == "MIDI storm") audio_.storm = AudioPump::Garbage;
    else if (task == "settings save") {
      for (int i = 0; i < 20; ++i) {
        proc_->saveSettings();
        proc_->saveCombinations();
      }
    }
#ifdef MP_TEST_HAS_API
    else if (task == "open API connections") {
      rig = std::make_unique<ApiRig>(*this);
      if (rig->ok)
        for (int i = 0; i < 30; ++i) {
          auto s = std::make_unique<juce::StreamingSocket>();
          if (s->connect("127.0.0.1", rig->port(), 1000)) {
            const std::string r = i % 2 ? "GET /api/v1/events HTTP/1.1\r\nHost: x\r\n\r\n" : "GET /api/v1 HTTP/1.1\r\nHost: x\r\nX-Slow: ";
            s->write(r.data(), static_cast<int>(r.size()));
            sockets.push_back(std::move(s));
          }
        }
    }
#endif
    pump(delayMs);
    audio_.storm = AudioPump::Calm;
#ifdef MP_TEST_HAS_API
    if (rig != nullptr) {
      // The server belongs to the application, which stops it as it quits.
      const double t0 = juce::Time::getMillisecondCounterHiRes();
      rig.reset();
      const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
      if (ms > 3000.0) anomaly("slow-shutdown", "the API server took " + juce::String(ms, 0) + " ms to stop");
    }
#endif
    const double ms = quitApp();
    note("quit took " + juce::String(ms, 0) + " ms");
    if (ms > 5000.0) anomaly("slow-shutdown", "quitting took " + juce::String(ms, 0) + " ms");
    makeApp();
    const auto res = proc_->loadOrgan(odf_, 0, false);
    if (!res.ok) anomaly("restart-broken", "Test Sound does not load after the quit: " + juce::String(res.error));
    else {
      editor_->organLoadedForTest();
      juce::String why;
      if (!soundLikeBaseline(measure(), why)) anomaly("restart-broken", "Test Sound sounds different after the quit: " + why);
    }
    checkRecordings(delayMs >= 300 && task == "audio recording");
  }

  void checkRecordings(bool expectAudio) {
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    int audio = 0;
    for (const auto& f : recordings().findChildFiles(juce::File::findFiles, true, "*")) {
      const auto ext = f.getFileExtension().toLowerCase();
      if (ext == ".wav" || ext == ".flac" || ext == ".aif" || ext == ".aiff") {
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(f));
        if (reader == nullptr) anomaly("recording-broken", f.getFileName() + " does not open after the quit");
        else if (expectAudio && reader->lengthInSamples == 0) anomaly("recording-broken", f.getFileName() + " holds no sound after the quit");
        else note(f.getFileName() + ": " + juce::String(reader->lengthInSamples / std::max(1.0, reader->sampleRate), 2) + " s");
        ++audio;
      }
      if (ext == ".mid") {
        juce::FileInputStream in(f);
        juce::MidiFile mf;
        if (!in.openedOk() || !mf.readFrom(in)) anomaly("recording-broken", f.getFileName() + " is not a readable MIDI file");
      }
    }
    if (expectAudio && audio == 0) anomaly("recording-lost", "no audio recording is left after the quit");
  }

  // Two families for the runner's kill cycles. The runner starts "loadloop",
  // kills the process at a random moment with a signal, then starts "verify"
  // in a new process on the same data folder.
  void familyKillCycle() {
    add("loadloop", "load, play and save until killed", [this] {
      watchdog_.disarm();
      audio_.start(*proc_);
      const auto organ = lifecycleOrgan(realOdf_ != juce::File());
      for (int k = 0;; ++k) {
        writeProgress("loadloop " + juce::String(k) + " load");
        editor_->loadOrgan(k % 2 ? odf_ : organ);
        pumpUntil([this] { return !proc_->organLoading(); }, 600000);
        closeNewWindows({}, {});
        writeProgress("loadloop " + juce::String(k) + " play");
        audio_.storm = AudioPump::Notes;
        if (k % 3 == 0) proc_->startAudioRecording();
        pump(1500);
        audio_.storm = AudioPump::Calm;
        writeProgress("loadloop " + juce::String(k) + " save");
        proc_->saveSettings();
        proc_->saveCombinations();
      }
    }, 0);
    add("verify", "start after a kill", [this] {
      const auto res = proc_->loadOrgan(odf_, 0, false);
      if (!res.ok) {
        anomaly("restart-broken", "Test Sound does not load after the kill: " + juce::String(res.error));
        return;
      }
      editor_->organLoadedForTest();
      juce::String why;
      if (!soundLikeBaseline(measure(), why)) anomaly("restart-broken", "Test Sound sounds different after the kill: " + why);
      checkRecordings(false);
      picture(*editor_, "after the kill");
    }, 300);
    // Both run only when asked for by name.
    for (auto& c : cases_)
      if ((c.family == "loadloop" || c.family == "verify") && !only_.contains(c.family)) c.run = [] {};
  }

  // ---- the report -------------------------------------------------------------

  void writeReport() {
    juce::StringArray lines;
    lines.addLines(dir_.getChildFile("cases.jsonl").loadFileAsString());
    std::map<juce::String, std::map<juce::String, int>> byFamily;
    std::map<juce::String, int> byKind;
    juce::String rows;
    for (const auto& l : lines) {
      const auto v = juce::JSON::parse(l);
      if (!v.isObject()) continue;
      const juce::String outcome = v["outcome"].toString(), family = v["family"].toString();
      ++byFamily[family][outcome];
      juce::String anomalies, pictures;
      if (auto* a = v["anomalies"].getArray())
        for (const auto& x : *a) {
          anomalies += "<div class=a>" + htmlEscape(x.toString()) + "</div>";
          ++byKind[x.toString().upToFirstOccurrenceOf(":", false, false)];
        }
      if (auto* p = v["pictures"].getArray())
        for (const auto& x : *p) pictures += "<a href=\"pictures/" + x.toString() + "\"><img src=\"pictures/" + x.toString() + "\"></a>";
      juce::String notes;
      if (auto* n = v["notes"].getArray())
        for (const auto& x : *n) notes += htmlEscape(x.toString()) + "<br>";
      const juce::String input = v["input"].toString();
      rows += "<tr class=" + outcome + "><td>" + v["n"].toString() + "</td><td>" + htmlEscape(family) + "</td><td>" +
              htmlEscape(v["name"].toString()) + "</td><td>" + outcome + "</td><td>" + v["ms"].toString() + "</td><td>" + anomalies +
              "<div class=e>" + htmlEscape(v["error"].toString()) + "</div><div class=n>" + notes + "</div></td><td>" + pictures +
              (input.isEmpty() ? juce::String() : "<a href=\"" + input + "\">input</a>") + "</td></tr>\n";
    }
    juce::String summary = "{\"families\":{";
    juce::String head;
    bool first = true;
    for (const auto& [family, outcomes] : byFamily) {
      summary += juce::String(first ? "" : ",") + "\"" + jsonEscape(family) + "\":{";
      head += "<tr><td>" + htmlEscape(family) + "</td>";
      bool f2 = true;
      for (const auto& [o, n] : outcomes) {
        summary += juce::String(f2 ? "" : ",") + "\"" + o + "\":" + juce::String(n);
        head += "<td>" + o + " " + juce::String(n) + "</td>";
        f2 = false;
      }
      summary += "}";
      head += "</tr>";
      first = false;
    }
    summary += "},\"anomalies\":{";
    first = true;
    for (const auto& [k, n] : byKind) {
      summary += juce::String(first ? "" : ",") + "\"" + jsonEscape(k) + "\":" + juce::String(n);
      first = false;
    }
    summary += "}}\n";
    dir_.getChildFile("summary.json").replaceWithText(summary, false, false, "\n");
    dir_.getChildFile("report.html")
        .replaceWithText("<!doctype html><meta charset=utf-8><title>Fuzz report</title><style>"
                         "body{font:13px sans-serif;margin:16px}table{border-collapse:collapse}td{border:1px solid #ccc;padding:3px 6px;"
                         "vertical-align:top}tr.pass{color:#666}tr.anomaly{background:#fff3f0}tr.hang,tr.crash{background:#fdd}"
                         ".a{color:#b00}.e{color:#555}.n{color:#777;font-size:11px}img{max-width:220px;margin:2px}</style>"
                         "<h1>Fuzz report</h1><table>" + head + "</table><p><label><input type=checkbox onclick=\""
                         "document.querySelectorAll('tr.pass').forEach(r=>r.style.display=this.checked?'none':'')\"> hide passes</label>"
                         "<table><tr><th>#</th><th>family</th><th>case</th><th>outcome</th><th>ms</th><th>findings</th><th>evidence</th></tr>\n" +
                         rows + "</table>\n", false, false, "\n");
  }

  juce::File out_, dir_, inputs_, pics_, organDir_, pristine_, data_, previousData_, odf_, realOdf_;
  std::unique_ptr<FuzzLogger> logger_;
  std::unique_ptr<mp::MasterpieceProcessor> proc_;
  std::unique_ptr<mp::ui::MasterpieceEditor> editor_;
  std::unique_ptr<juce::DocumentWindow> window_;
  AudioPump audio_;
  Watchdog watchdog_;
  std::vector<Case> cases_;
  Case current_;
  Result result_;
  Sound base_;
  juce::StringArray only_;
  uint64_t seed_ = 1;
  int from_ = 0, index_ = 0, run_ = 0, anomalyTotal_ = 0, sinceRecover_ = 0;
  std::atomic<int> organsShown_{0};
};

bool screenToShowOn() {
#if JUCE_LINUX
  if (juce::SystemStats::getEnvironmentVariable("DISPLAY", {}).isEmpty() &&
      juce::SystemStats::getEnvironmentVariable("WAYLAND_DISPLAY", {}).isEmpty())
    return false;
#endif
  const auto* primary = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
  return primary != nullptr && primary->userArea.getWidth() >= 1000 && primary->userArea.getHeight() >= 700;
}

}  // namespace

class AppFuzzProbe final : public mp::test::Test {
public:
  AppFuzzProbe() : Test("probe.app.fuzz", mp::test::Category::Functional) {}

  void run() override {
    const char* out = std::getenv("MP_APPWALK_OUT");
    if (out == nullptr || *out == 0) return;
    juce::MessageManager::getInstance();
    MP_CHECK(screenToShowOn(), "the fuzz needs a screen of at least 1000 x 700 (Xvfb on a server)");
    Fuzz fuzz{juce::File(juce::String::fromUTF8(out))};
    fuzz.run();
    std::printf("  app fuzz: %d cases, %d anomalies, report in %s/fuzz\n", fuzz.casesRun(), fuzz.anomalies(), out);
  }
};
static AppFuzzProbe g_appFuzz;

#endif
