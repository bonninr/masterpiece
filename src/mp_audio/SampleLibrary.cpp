#include "SampleLibrary.h"
#include "BakeResampler.h"
#include "DataFolder.h"
#include "../mp_core/InParallel.h"
#include "../mp_core/LoadPriority.h"
#include "../mp_core/Utf8Path.h"
#include "PathCase.h"
#include "SampleRound.h"
#include "WavPackFormat.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <limits>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <ostream>
#include <sstream>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>

#if defined(__linux__)
#include <fcntl.h>
#include <unistd.h>
#endif
#if !defined(_WIN32)
#include <sys/resource.h>
#include <sys/stat.h>
#if defined(__APPLE__)
#include <sys/syslimits.h>
#include <pthread/qos.h>
#endif
#endif
#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif
#if defined(__linux__) && !defined(__ANDROID__)
#include <malloc.h>
#endif
#if defined(_WIN32)
// The calls it needs beside those of LoadPriority.h, declared here: windows.h
// beside JUCE's headers brings in more names than this file wants.
extern "C" __declspec(dllimport) unsigned long __stdcall GetProcessHeaps(unsigned long count, void** heaps);
extern "C" __declspec(dllimport) size_t __stdcall HeapCompact(void* heap, unsigned long flags);
#endif

namespace mp {
namespace {

// The thread that saves the sample cache while the organ plays runs only on
// time nothing else wants. It reads and checksums every sample it has:
// gigabytes, for half a minute or more. On a two-core computer it took a core
// from the first notes played, and the audio fell behind until it was done.
// The system's own lowest class for work in the background: idle scheduling
// on Linux, the background class on macOS and iOS, background mode on
// Windows, which lowers its disk use as well.
void runInTheBackground() {
#if defined(__linux__)
  sched_param none{};
  pthread_setschedparam(pthread_self(), SCHED_IDLE, &none);
#elif defined(__APPLE__)
  pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND, 0);
#elif defined(_WIN32)
  constexpr int kThreadModeBackgroundBegin = 0x00010000;
  SetThreadPriority(GetCurrentThread(), kThreadModeBackgroundBegin);
#endif
}

// The extra threads of a load, once the organ plays: after every other thread
// for the processor, and at the disk as any other. The background classes slow
// the disk down too, and a first load is mostly reading (#1861).
void runBehindTheVoices() {
#if defined(__APPLE__)
  pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#elif defined(_WIN32)
  constexpr int kThreadPriorityLowest = -2;
  SetThreadPriority(GetCurrentThread(), kThreadPriorityLowest);
#else
  runInTheBackground();
#endif
}

// A file decoded into the organ's own memory has no further use for its pages
// in the system's file cache. Left there, a load fills that cache with
// gigabytes of samples and the kernel evicts what it holds of everything else
// to make room, the program's own code included: on a machine running from an
// SD card, the window then stopped painting through every cold load while
// that code was read back. Linux and Android only; elsewhere a no-op.
void dropFromFileCache(const std::string& path) {
#if defined(__linux__)
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  ::posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
  ::close(fd);
#else
  (void)path;
#endif
}

bool hasSuffixInsensitive(const std::string& s, const char* suffix) {
  const std::string suf(suffix);
  if (s.size() < suf.size()) return false;
  return std::equal(suf.rbegin(), suf.rend(), s.rbegin(), [](char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) ==
           std::tolower(static_cast<unsigned char>(b));
  });
}

bool isEncrypted(const std::string& file) {
  return hasSuffixInsensitive(file, ".hbw") || hasSuffixInsensitive(file, ".hbx");
}

}  // namespace

namespace {

// What a RIFF/WAVE header says, as far as the data chunk.
struct WavHeader {
  size_t read = 0;  // of the first 12 bytes
  unsigned char head[12] = {};
  bool wave = false, fmt = false, data = false, otherChunk = false;
  uint32_t tag = 0, channels = 0, rate = 0, bits = 0, dataSize = 0;
  int64_t dataAt = 0;
};

WavHeader readWavHeader(std::istream& in) {
  WavHeader h;
  in.read(reinterpret_cast<char*>(h.head), 12);
  h.read = static_cast<size_t>(in.gcount());
  if (h.read < 12 || std::memcmp(h.head, "RIFF", 4) != 0 || std::memcmp(h.head + 8, "WAVE", 4) != 0) return h;
  h.wave = true;
  // The chunks before the data: a few, each small.
  for (int i = 0; i < 16; ++i) {
    unsigned char c[8];
    if (!in.read(reinterpret_cast<char*>(c), 8)) break;
    const uint32_t size = c[4] | (c[5] << 8) | (c[6] << 16) | (static_cast<uint32_t>(c[7]) << 24);
    if (std::memcmp(c, "data", 4) == 0) {
      h.data = true;
      h.dataSize = size;
      h.dataAt = static_cast<int64_t>(in.tellg());
      break;
    }
    int64_t left = static_cast<int64_t>(size) + (size & 1);
    if (std::memcmp(c, "fmt ", 4) == 0 && size >= 2) {
      unsigned char t[16] = {};
      const auto want = static_cast<std::streamsize>(std::min<uint32_t>(size, 16));
      if (!in.read(reinterpret_cast<char*>(t), want)) break;
      h.fmt = true;
      h.tag = t[0] | (t[1] << 8);
      h.channels = t[2] | (t[3] << 8);
      h.rate = t[4] | (t[5] << 8) | (t[6] << 16) | (static_cast<uint32_t>(t[7]) << 24);
      h.bits = t[14] | (t[15] << 8);
      left -= want;
    }
    if (std::memcmp(c, "HWc", 3) == 0) h.otherChunk = true;
    in.seekg(static_cast<std::streamoff>(left), std::ios::cur);
  }
  return h;
}

bool otherCompressed(const WavHeader& h) { return h.tag == 0xFFFF && h.otherChunk; }

std::string whyNot(const WavHeader& h, int64_t fileSize) {
  if (fileSize == 0) return "the file is empty";
  char text[160];
  if (!h.wave) {
    std::string first;
    for (size_t i = 0; i < std::min<size_t>(h.read, 4); ++i) {
      std::snprintf(text, sizeof text, "%s%02X", i > 0 ? " " : "", h.head[i]);
      first += text;
    }
    return "no WAV header, the file begins with " + first;
  }
  if (!h.fmt) return "a WAV file with no format chunk";
  std::snprintf(text, sizeof text, "WAV format 0x%04X, %u channels, %u Hz, %u bits", h.tag, h.channels, h.rate, h.bits);
  std::string why = text;
  if (!h.data) return why + ", no audio data";
  const int64_t there = std::max<int64_t>(0, fileSize - h.dataAt);
  why += ", " + std::to_string(h.dataSize) + " bytes of audio";
  if (there < static_cast<int64_t>(h.dataSize)) why += ", " + std::to_string(there) + " of them in the file";
  return why;
}

std::istringstream headerOf(const void* data, size_t size) {
  // The chunks before the audio fit in far less.
  return std::istringstream(std::string(static_cast<const char*>(data), std::min<size_t>(size, 1 << 16)), std::ios::binary);
}

}  // namespace

bool isOtherCompressedWav(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return in && otherCompressed(readWavHeader(in));
}

bool isOtherCompressedWav(const void* data, size_t size) {
  auto in = headerOf(data, size);
  return otherCompressed(readWavHeader(in));
}

EncryptedShare encryptedShare(const OrganModel& model, const std::unordered_set<Id>* onlyRanks) {
  EncryptedShare out;
  const auto encrypted = [&model](Id sampleId) {
    const auto it = model.samples.find(sampleId);
    return it != model.samples.end() && (it->second.encrypted || isEncrypted(it->second.fileName));
  };
  std::unordered_set<Id> seen;
  std::vector<Id> locked;
  for (const auto& [rankId, rank] : model.ranks) {
    if (onlyRanks != nullptr && onlyRanks->count(rankId) == 0) continue;
    bool any = false;
    const auto count = [&](Id sampleId) {
      if (sampleId == 0) return;
      const bool e = encrypted(sampleId);
      any = any || e;
      if (!seen.insert(sampleId).second) return;
      ++out.wanted;
      if (e) ++out.encrypted;
    };
    for (const auto& pipe : rank.pipes)
      for (const auto& layer : pipe.layers) {
        for (const auto& a : layer.attacks) count(a.sample.sampleId);
        for (const auto& r : layer.releases) count(r.sample.sampleId);
      }
    if (any) locked.push_back(rankId);
  }
  std::sort(locked.begin(), locked.end());
  for (const Id id : locked) {
    const std::string& name = model.ranks.at(id).name;
    out.ranks.push_back(name.empty() ? "rank " + std::to_string(id) : name);
  }
  return out;
}

std::string whyUnreadable(const std::filesystem::path& path) {
  errno = 0;
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    const int error = errno;
    return "the file does not open" + (error != 0 ? ": " + std::generic_category().message(error) : std::string());
  }
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  return whyNot(readWavHeader(in), ec ? -1 : static_cast<int64_t>(size));
}

std::string whyUnreadable(const void* data, size_t size) {
  auto in = headerOf(data, size);
  return whyNot(readWavHeader(in), static_cast<int64_t>(size));
}

namespace {

// Resolve a sample's path under the organ root.
//
// Two things have to be right or nothing loads. Hauptwerk stores content in
// OrganInstallationPackages/<id zero-padded to SIX digits>, and the ODF names
// files relative to that package rather than to itself or to the set root. And
// ODFs are authored on Windows, so they carry backslashes, which are ordinary
// filename characters on Linux rather than separators.
std::filesystem::path resolvePath(const std::string& rootDir,
                                  const std::string& fileName,
                                  Id installationPackageId) {
  std::string rel = fileName;
  std::replace(rel.begin(), rel.end(), '\\', '/');
  while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());

  std::filesystem::path base = mp::pathOf(rootDir);
  if (installationPackageId > 0) {
    std::string digits = std::to_string(installationPackageId);
    if (digits.size() < 6) digits.insert(0, 6 - digits.size(), '0');
    base /= "OrganInstallationPackages";
    base /= digits;
  }
  return base / mp::pathOf(rel);
}

// Windows-authored sets record whatever case the author had; the disk on Linux
// does not care what they meant. Fall back to a case-insensitive walk of the
// parent directory rather than declaring a present file missing.
std::filesystem::path resolveIgnoringCase(const std::filesystem::path& wanted) {
  // Every folder of the path, not only the file name (#90).
  return mp::resolvePathIgnoringCase(wanted);
}

// Stand-ins for the format's own standard components (installation package 1),
// which come with the program that plays the format and with no sample set:
// generic key-action clicks, stop-action thumps and a blower. A set that names
// them -- a composite definition borrows them for its key and stop noises --
// would otherwise make no mechanical sound at all. Each is made once, kept in
// `dir`, and loaded as any sample is. A tremulant waveform in that package is
// not a sound and is not asked for.
//
// Returns the file made, or an empty path when the name is not one of those.
std::filesystem::path standardNoiseFor(const std::string& fileName, const juce::File& dir) {
  std::string n = fileName;
  std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return std::tolower(c); });
  // Spaces, underscores and the like differ from set to set.
  std::string squashed;
  for (unsigned char c : n)
    if (std::isalnum(c)) squashed.push_back(static_cast<char>(c));
  enum class Kind { Blower, Stop, Key, None };
  const Kind kind = squashed.find("blower") != std::string::npos      ? Kind::Blower
                    : squashed.find("stopaction") != std::string::npos ? Kind::Stop
                    : squashed.find("keyaction") != std::string::npos  ? Kind::Key
                                                                       : Kind::None;
  if (kind == Kind::None) return {};
  // Each file its own noise, so the keys do not all click alike.
  uint32_t seed = 2166136261u;
  for (unsigned char c : n) seed = (seed ^ c) * 16777619u;
  const char* stem = kind == Kind::Blower ? "blower" : kind == Kind::Stop ? "stop" : "key";
  const juce::File out = dir.getChildFile(juce::String(stem) + "-" + juce::String::toHexString(static_cast<int>(seed)) + ".wav");

  // One maker at a time: the loading threads may ask for the same file.
  static std::mutex making;
  std::lock_guard<std::mutex> lock(making);
  // In UTF-8 both ways: a data folder under a user name with an accent (#377).
  if (out.existsAsFile()) return mp::pathOf(out.getFullPathName().toStdString());
  if (!dir.createDirectory()) return {};

  constexpr double rate = 48000.0;
  const bool release = n.find("release") != std::string::npos || n.find("off") != std::string::npos ||
                       n.find("disengage") != std::string::npos;
  const int frames = kind == Kind::Blower ? 48000 : kind == Kind::Stop ? 4800 : 1440;
  juce::AudioBuffer<float> b(2, frames);
  juce::Random random(static_cast<juce::int64>(seed));
  // One-pole filters over white noise: the blower a low rumble, the stop a
  // thud with a little wood in it, the key a short tick.
  double lowL = 0.0, lowR = 0.0, low2 = 0.0, prev = 0.0, brownL = 0.0, brownR = 0.0;
  const double cutLow = kind == Kind::Blower ? 0.2 : kind == Kind::Stop ? 0.04 : 0.25;
  for (int i = 0; i < frames; ++i) {
    const double t = i / rate;
    const double wl = random.nextFloat() * 2.0 - 1.0, wr = random.nextFloat() * 2.0 - 1.0;
    lowL += cutLow * (wl - lowL);
    lowR += cutLow * (wr - lowR);
    double l = lowL, r = lowR;
    if (kind == Kind::Blower) {
      // Brown noise, a leaky sum of white, with a slow wobble in its level:
      // three whole cycles in the second, so the loop's ends match.
      brownL = 0.997 * brownL + 0.04 * wl;
      brownR = 0.997 * brownR + 0.04 * wr;
      const double env = 0.85 + 0.15 * std::sin(2.0 * 3.14159265358979 * 3.0 * t);
      // And a little air: the low-passed white, far below the rumble.
      l = (0.5 * brownL + 0.05 * lowL) * env;
      r = (0.5 * brownR + 0.05 * lowR) * env;
    } else if (kind == Kind::Stop) {
      const double env = std::exp(-t / (release ? 0.012 : 0.02));
      low2 += 0.3 * (wl - low2);
      l = (2.5 * lowL + 0.25 * low2) * env;
      r = (2.5 * lowR + 0.25 * low2) * env;
    } else {
      const double env = std::exp(-t / (release ? 0.003 : 0.005));
      const double hp = wl - prev;  // a tick has no body
      prev = wl;
      l = r = 0.35 * hp * env;
    }
    b.setSample(0, i, static_cast<float>(juce::jlimit(-1.0, 1.0, l)));
    b.setSample(1, i, static_cast<float>(juce::jlimit(-1.0, 1.0, r)));
  }
  // The loop's end fades into its start, so the seam is not heard.
  if (kind == Kind::Blower) {
    const int fade = 4800;
    for (int ch = 0; ch < 2; ++ch)
      for (int i = 0; i < fade; ++i) {
        const float a = static_cast<float>(i) / fade;
        const int at = frames - fade + i;
        b.setSample(ch, i, b.getSample(ch, i) * a + b.getSample(ch, at) * (1.0f - a));
      }
    b.setSize(2, frames - fade, true);
  }
  const int written = b.getNumSamples();
  // Written beside its name and moved into place, so a file that exists is whole.
  const juce::File partial = out.withFileExtension("tmp");
  partial.deleteFile();
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(partial.createOutputStream());
    if (os == nullptr) return {};
    juce::StringPairArray meta;
    if (kind == Kind::Blower) {
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "0");
      meta.set("Loop0End", juce::String(written - 1));
      meta.set("Loop0Type", "0");
    }
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.get(), rate, 2, 16, meta, 0));
    if (w == nullptr) return {};
    os.release();
    w->writeFromAudioSampleBuffer(b, 0, written);
  }
  if (!partial.moveFileTo(out)) {
    partial.deleteFile();
    return {};
  }
  return mp::pathOf(out.getFullPathName().toStdString());
}

// Whether every sample is a whole 16-bit count, as a 16-bit file decodes.
bool holdsSixteenBits(const juce::AudioBuffer<float>& b, int channels, int64_t frames) {
  for (int c = 0; c < channels; ++c) {
    const float* d = b.getReadPointer(c);
    for (int64_t i = 0; i < frames; ++i) {
      const float v = d[i] * 32768.0f;
      // Inside the range, a value is whole when cutting its fraction leaves it as it was.
      if (!(v >= -32768.0f && v <= 32767.0f) || v != static_cast<float>(static_cast<int>(v)))
        return false;
    }
  }
  return true;
}

// The tables of the last few ratios this thread resampled by. A set that only
// takes the device's rate has one ratio for every sample, and the table is
// 65,000 weights of sines: worked out once a thread, not once a sample.
std::shared_ptr<const BakeResampler> bakeResamplerFor(double step) {
  struct Entry {
    double step;
    std::shared_ptr<const BakeResampler> resampler;
  };
  constexpr size_t kKept = 3;
  thread_local std::vector<Entry> kept;
  thread_local size_t replace = 0;
  for (const Entry& e : kept)
    if (e.step == step) return e.resampler;
  auto made = std::make_shared<const BakeResampler>(step);
  if (kept.size() < kKept) {
    kept.push_back({step, made});
  } else {
    kept[replace] = {step, made};
    replace = (replace + 1) % kKept;
  }
  return made;
}

// Where a WAV file of whole counts of 16 or 24 bits keeps them, for reading
// them straight from its stream. The format reader takes 5,760 bytes a call and
// moves them count by count. No stream: another kind of file, for the reader.
struct PlainWav {
  juce::InputStream* in = nullptr;
  int64_t start = 0;
  int bits = 0, bytes = 0;  // of a count, of a frame
};
constexpr int kWavBlock = 256 * 1024;

PlainWav plainWav(juce::AudioFormatReader& reader) {
  if (reader.input == nullptr || reader.getFormatName() != "WAV file" || reader.usesFloatingPointData ||
      (reader.bitsPerSample != 16 && reader.bitsPerSample != 24) || reader.numChannels < 1 || reader.numChannels > 2 ||
      reader.lengthInSamples < 2)
    return {};
  // The reader's own first two frames say where they are, whatever chunks the
  // file has ahead of them.
  int l = 0, r = 0;
  int* const one[2] = {&l, &r};
  if (!reader.read(one, 2, 0, 1, false)) return {};
  const int64_t second = reader.input->getPosition();
  if (!reader.read(one, 2, 1, 1, false)) return {};
  PlainWav wav;
  wav.bits = static_cast<int>(reader.bitsPerSample);
  wav.bytes = static_cast<int>(reader.numChannels) * wav.bits / 8;
  wav.start = second - wav.bytes;
  if (wav.start >= 0 && reader.input->getPosition() - second == wav.bytes) wav.in = reader.input;
  return wav;
}

// The next `bytes` of a file; past its end they are nothing, as the format
// reader has it.
void readBytes(juce::InputStream& in, void* to, int bytes) {
  char* p = static_cast<char*>(to);
  while (bytes > 0) {
    const int got = in.read(p, bytes);
    if (got <= 0) break;
    p += got;
    bytes -= got;
  }
  std::memset(p, 0, static_cast<size_t>(bytes));
}

// A file's first frames as floats, a plane a channel.
bool readFloats(juce::AudioFormatReader& reader, const PlainWav& wav, juce::AudioBuffer<float>& out, int64_t frames,
                std::vector<unsigned char>& block) {
  const int channels = out.getNumChannels();
  if (wav.in == nullptr) return reader.read(&out, 0, static_cast<int>(frames), 0, true, channels > 1);
  const int most = kWavBlock / wav.bytes;
  block.resize(static_cast<size_t>(most) * static_cast<size_t>(wav.bytes));
  wav.in->setPosition(wav.start);
  for (int64_t at = 0; at < frames; at += most) {
    const int n = static_cast<int>(std::min<int64_t>(most, frames - at));
    readBytes(*wav.in, block.data(), n * wav.bytes);
    float* const planes[2] = {out.getWritePointer(0) + at, out.getWritePointer(channels - 1) + at};
    floatsOfCounts(block.data(), wav.bits, channels, n, planes);
  }
  return true;
}

// Reads a file whose samples are whole counts of 24 or 16 bits straight into
// the stored counts. A WAV file's bytes are those of the store. From another
// the reader hands back each count shifted to the top of a 32-bit integer, a
// block of frames at a time, so the count is that integer shifted down; no
// float is made on the way.
bool readWholeCounts(juce::AudioFormatReader& reader, const PlainWav& wav, SampleBuffer& out, int64_t frames,
                     int channels, bool to24) {
  constexpr int kBlock = 16384;
  thread_local std::vector<int> block;
  block.resize(static_cast<size_t>(channels) * kBlock);
  const auto count = static_cast<size_t>(frames) * static_cast<size_t>(channels);
  if (to24) out.pcm24.resize(count); else out.pcm16.resize(count);
  if (wav.in != nullptr && wav.bits == (to24 ? 24 : 16) && std::endian::native == std::endian::little) {
    char* const to = to24 ? reinterpret_cast<char*>(out.pcm24.data()) : reinterpret_cast<char*>(out.pcm16.data());
    constexpr int64_t kMost = 1 << 20;
    wav.in->setPosition(wav.start);
    for (int64_t at = 0, all = frames * wav.bytes; at < all; at += kMost)
      readBytes(*wav.in, to + at, static_cast<int>(std::min(kMost, all - at)));
    return true;
  }
  int* lanes[2] = {block.data(), block.data() + kBlock};
  for (int64_t at = 0; at < frames; at += kBlock) {
    const int n = static_cast<int>(std::min<int64_t>(kBlock, frames - at));
    if (!reader.read(lanes, channels, at, n, true)) return false;
    for (int c = 0; c < channels; ++c) {
      const int* s = lanes[c];
      const size_t first = static_cast<size_t>(at) * static_cast<size_t>(channels) + static_cast<size_t>(c);
      if (to24) {
        Pcm24* d = out.pcm24.data() + first;
        for (int i = 0; i < n; ++i, d += channels) {
          const int v = s[i] >> 8;
          d->b[0] = static_cast<unsigned char>(v & 0xFF);
          d->b[1] = static_cast<unsigned char>((v >> 8) & 0xFF);
          d->b[2] = static_cast<unsigned char>((v >> 16) & 0xFF);
        }
      } else {
        int16_t* d = out.pcm16.data() + first;
        for (int i = 0; i < n; ++i, d += channels) *d = static_cast<int16_t>(s[i] >> 16);
      }
    }
  }
  return true;
}

} // namespace

SampleLibrary::SampleLibrary() {
#if defined(__GLIBC__)
  // A block over 128 KB gets pages of its own, which go back to the system
  // the moment it is freed. The C library raises that threshold each time
  // such a block is freed, up to 32 MB: after one organ, the next organ's
  // samples went to the heap, and an unload left them held (167 MB of 167
  // on a 48-thread machine). Set once, the threshold stays.
  static const bool fixed = [] { return mallopt(M_MMAP_THRESHOLD, 128 * 1024) == 1; }();
  (void)fixed;
#endif
  // WAV and AIFF cover ADR-003's v1 scope. WavPack (.wv) joins here at ADR-011
  // by registering its own AudioFormat.
  registerSampleFormats(formats_);
  publish(std::make_shared<Store>()); // start with an empty generation
}

SampleLibrary::~SampleLibrary() {
  finishFill(true);
  finishCacheWrite(true);
}

void SampleLibrary::finishCacheWrite(bool abandon) {
  if (abandon) cacheStop_.store(true);
  if (cacheThread_.joinable()) cacheThread_.join();
  beside_.reset();
  cacheFill_.reset();
  cacheStop_.store(false);
}

void SampleLibrary::publish(std::shared_ptr<Store> next) {
  next->byId.reset(next->size());
  for (const auto& [id, buffer] : *next) next->byId.put(id, buffer.get());
  const Store* raw = next.get();
  {
    std::lock_guard<std::mutex> lock(publishMutex_);
    generations_.push_back(std::move(next));
  }
  // Release: everything written into the new generation happens-before any
  // audio-thread read that observes this pointer.
  live_.store(raw, std::memory_order_release);
}

void SampleLibrary::retireOldGenerations() {
  size_t dropped = 0;
  {
    std::lock_guard<std::mutex> lock(publishMutex_);
    const Store* keep = live_.load(std::memory_order_acquire);
    const size_t before = generations_.size();
    generations_.erase(
        std::remove_if(generations_.begin(), generations_.end(),
                       [keep](const std::shared_ptr<const Store>& g) {
                         return g.get() != keep;
                       }),
        generations_.end());
    dropped = before - generations_.size();
    // The requests of the samples dropped, theirs no longer.
    Fill* const now = fill_.load(std::memory_order_acquire);
    fills_.erase(std::remove_if(fills_.begin(), fills_.end(),
                                [now](const std::shared_ptr<Fill>& f) { return f.get() != now; }),
                 fills_.end());
  }
  // An organ's samples freed on Linux stayed with the program: the C library
  // keeps freed blocks for the next allocation, and blocks the loader threads
  // took are kept apart from each other. The system counted them as used,
  // so the next organ's load found too little memory free and stopped
  // (#636: Ashton opened three times on 64 GB). Handing them back costs
  // milliseconds, at a load or an unload, with no voice sounding.
#if defined(__GLIBC__)
  if (dropped > 0) malloc_trim(0);
#elif defined(_WIN32)
  // Windows keeps freed blocks committed in the heap: after a long session
  // the next load found the memory of the one before still counted (117 MB of
  // 167 in the test suite). Compacting each heap gives its free pages back.
  if (dropped > 0) {
    void* heaps[64];
    const unsigned long n = GetProcessHeaps(64, heaps);
    for (unsigned long i = 0; i < n && i < 64; ++i) HeapCompact(heaps[i], 0);
  }
#else
  (void)dropped;
#endif
}

int64_t SampleLibrary::shortReleaseEnd(const juce::AudioBuffer<float>& audio, int64_t start, int64_t frames,
                                       double rate) {
  const auto window = std::max<int64_t>(1, static_cast<int64_t>(rate * 0.02));
  std::vector<float> levels;
  for (int64_t at = 0; at < frames; at += window) {
    const int n = static_cast<int>(std::min(window, frames - at));
    float loudest = 0.0f;
    for (int c = 0; c < audio.getNumChannels(); ++c)
      loudest = std::max(loudest, audio.getRMSLevel(c, static_cast<int>(start + at), n));
    levels.push_back(loudest);
  }
  float from = 0.0f;
  for (size_t i = 0; i < levels.size() && i < 10; ++i) from = std::max(from, levels[i]);
  size_t last = levels.size();
  while (last > 0 && levels[last - 1] < from * 0.01f) --last;
  // Room for the closing fade after the last window still heard, and never
  // less than a fifth of a second: the splice from the note needs that.
  const int64_t end = static_cast<int64_t>(last) * window + static_cast<int64_t>(rate * 0.1);
  return std::min(frames, std::max(end, static_cast<int64_t>(rate * 0.2)));
}

// The loops the definition states for a sample, in place of its file's own.
static const std::vector<std::pair<int, int>>& loopsStatedFor(const OrganModel& model, Id sampleId) {
  static const std::vector<std::pair<int, int>> none;
  const auto it = model.statedLoops.find(sampleId);
  return it == model.statedLoops.end() ? none : it->second;
}

// Two samples of one file with other loops are read apart: what the keys that
// tell files apart have added to them.
static std::string statedLoopsKey(const OrganModel& model, Id sampleId) {
  std::string key;
  for (const auto& [first, last] : loopsStatedFor(model, sampleId))
    key += "|" + std::to_string(first) + "-" + std::to_string(last);
  return key;
}

// Written where the file's own loops are read from (usableLoops), so that
// everything done with a loop from there on is done with these.
static void stateLoops(const std::vector<std::pair<int, int>>& loops, juce::AudioFormatReader& reader) {
  if (loops.empty()) return;
  reader.metadataValues.set("NumSampleLoops", juce::String(static_cast<int>(loops.size())));
  for (size_t i = 0; i < loops.size(); ++i) {
    const juce::String loop = "Loop" + juce::String(static_cast<int>(i));
    reader.metadataValues.set(loop + "Start", juce::String(loops[i].first));
    reader.metadataValues.set(loop + "End", juce::String(loops[i].second));
  }
}

static std::string statedLoopsStamp(const OrganModel& model) {
  if (model.statedLoops.empty()) return {};
  std::vector<Id> ids;
  for (const auto& [id, loops] : model.statedLoops) ids.push_back(id);
  std::sort(ids.begin(), ids.end());
  uint64_t h = 1469598103934665603ull;
  const auto mix = [&h](int64_t v) { h = (h ^ static_cast<uint64_t>(v)) * 1099511628211ull; };
  for (const Id id : ids) {
    mix(id);
    for (const auto& [first, last] : model.statedLoops.at(id)) {
      mix(first);
      mix(last);
    }
  }
  return std::to_string(ids.size()) + "-" + std::to_string(h);
}

std::unordered_set<Id> SampleLibrary::struckReleasesOf(const OrganModel& model, const std::string& organRootDir) const {
  std::unordered_set<Id> struck, pipes;
  juce::AudioFormatManager formats;
  registerSampleFormats(formats);
  const auto rings = [&](const Rank& rank) {
    if (rank.isNoise || rank.noiseEffect) return false;
    std::vector<const PipeLayer*> layers;
    for (const auto& pipe : rank.pipes)
      for (const auto& layer : pipe.layers)
        if (!layer.attacks.empty() && !layer.releases.empty()) layers.push_back(&layer);
    if (layers.empty()) return false;
    // The middle of the rank: the ends can hold a stand-in.
    const PipeLayer& layer = *layers[layers.size() / 2];
    if (layer.percussive) return true;
    const auto it = model.samples.find(layer.attacks.front().sample.sampleId);
    if (it == model.samples.end()) return false;
    const SampleRef& ref = it->second;
    if (ref.fileName.empty() || ref.encrypted || isEncrypted(ref.fileName)) return false;
    if (!loopsStatedFor(model, it->first).empty()) return false;
    const auto path = resolveIgnoringCase(
        resolvePath(rootFor(organRootDir, ref.installationPackageId), ref.fileName, ref.installationPackageId));
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return false;
    const std::unique_ptr<juce::AudioFormatReader> reader(
        formats.createReaderFor(juce::File(juce::String::fromUTF8(mp::utf8Of(path).c_str()))));
    return reader != nullptr && usableLoops(*reader, grandOrgueLoops_).empty();
  };
  for (const auto& [rankId, rank] : model.ranks) {
    (void)rankId;
    auto& into = rings(rank) ? struck : pipes;
    for (const auto& pipe : rank.pipes)
      for (const auto& layer : pipe.layers)
        for (const auto& r : layer.releases) into.insert(r.sample.sampleId);
  }
  // A file a rank of pipes shares ends as theirs do.
  for (const Id id : pipes) struck.erase(id);
  return struck;
}

// The attacks a preload head leaves whole: a struck stop's, which play to the
// end of their file whatever loop it has, and a noise's.
static std::unordered_set<Id> attacksPlayedOnce(const OrganModel& model) {
  std::unordered_set<Id> once;
  for (const auto& [rankId, rank] : model.ranks) {
    (void)rankId;
    for (const auto& pipe : rank.pipes)
      for (const auto& layer : pipe.layers)
        if (rank.isNoise || rank.noiseEffect || layer.struck())
          for (const auto& a : layer.attacks) once.insert(a.sample.sampleId);
  }
  return once;
}

std::unordered_set<Id> SampleLibrary::shortReleaseSamplesOf(const OrganModel& model) {
  std::unordered_set<Id> cut, whole;
  for (const auto& [rankId, rank] : model.ranks) {
    (void)rankId;
    auto& into = rank.noiseEffect || rank.isNoise ? whole : cut;
    for (const auto& pipe : rank.pipes)
      for (const auto& layer : pipe.layers) {
        // An attack too: its file may carry the release after the loop.
        for (const auto& a : layer.attacks) into.insert(a.sample.sampleId);
        for (const auto& r : layer.releases) into.insert(r.sample.sampleId);
      }
  }
  for (const Id id : whole) cut.erase(id);
  return cut;
}

namespace {

// How far the level falls while a loop's end fades into the frames before its
// start, in dB and never above 0: the blend a voice makes there (loopFadeOwn
// in VoiceEngine.cpp) against the quieter of its two sides, over windows of an
// eighth of the fade and at least 5 ms.
double loopDipDb(const juce::AudioBuffer<float>& audio, int channels, double rate, int64_t start,
                 int64_t end, int64_t fade) {
  const int64_t window = std::min(fade, std::max<int64_t>(static_cast<int64_t>(0.005 * rate), fade / 8));
  const int64_t hop = std::max<int64_t>(1, window / 2);
  double worst = 1.0, before[3] = {0.0, 0.0, 0.0};
  for (int64_t at = 0; at + hop <= fade; at += hop) {
    double now[3] = {0.0, 0.0, 0.0};  // the blend, the loop's end, the frames before its start
    for (int c = 0; c < channels; ++c) {
      const float* own = audio.getReadPointer(c) + (end - fade);
      const float* next = audio.getReadPointer(c) + (start - fade);
      for (int64_t i = at; i < at + hop; ++i) {
        const float left = static_cast<float>(fade - i) / static_cast<float>(fade);
        const float share = left * left * (3.0f - 2.0f * left);
        const float blend = own[i] * share + next[i] * (1.0f - share);
        now[0] += static_cast<double>(blend * blend);
        now[1] += static_cast<double>(own[i] * own[i]);
        now[2] += static_cast<double>(next[i] * next[i]);
      }
    }
    const double quieter = std::min(before[1] + now[1], before[2] + now[2]);
    // Silence has no level to lose: under -90 dBFS nothing is judged.
    if (at > 0 && quieter > 1.0e-9 * static_cast<double>(2 * hop * channels))
      worst = std::min(worst, (before[0] + now[0]) / quieter);
    std::copy(now, now + 3, before);
  }
  return 10.0 * std::log10(std::max(worst, 1.0e-6));
}

// How a loop joins its own start: where it starts, how long the fade there is,
// in frames, and how far the level falls in it.
struct LoopJoin {
  int64_t start = 0;
  int64_t fade = 0;
  double dip = 0.0;
};

// The place near a loop's start whose frames are most like the loop's own end,
// for a fade of this length: never further than 16 ms or a twentieth of the
// loop. The middle of the fade, where both sides sound at half, is what has to
// agree. The start stays unless the new one holds the level better by 0.5 dB.
LoopJoin alignedJoin(const juce::AudioBuffer<float>& audio, int channels, double rate,
                     int64_t start, int64_t end, int64_t fade) {
  LoopJoin join{start, fade, loopDipDb(audio, channels, rate, start, end, fade)};
  const int64_t span = std::clamp<int64_t>(fade / 2, 16, 4096);
  const int64_t from = (fade - span) / 2;
  const int64_t reach = std::min({static_cast<int64_t>(0.016 * rate), (end - start) / 20, start - fade - 1});
  if (reach < 1) return join;
  std::vector<double> likeness;
  likeness.reserve(static_cast<size_t>(2 * reach + 1));
  double energy = 0.0;
  for (int c = 0; c < channels; ++c) {
    const float* w = audio.getReadPointer(c) + (start - reach - fade + from);
    for (int64_t i = 0; i < span; ++i) energy += static_cast<double>(w[i]) * w[i];
  }
  for (int64_t shift = -reach; shift <= reach; ++shift) {
    double like = 0.0, gained = 0.0;
    for (int c = 0; c < channels; ++c) {
      const float* own = audio.getReadPointer(c) + (end - fade + from);
      const float* next = audio.getReadPointer(c) + (start + shift - fade + from);
      float sum = 0.0f;
      for (int64_t i = 0; i < span; ++i) sum += own[i] * next[i];
      like += static_cast<double>(sum);
      gained += static_cast<double>(next[span]) * next[span] - static_cast<double>(next[0]) * next[0];
    }
    likeness.push_back(like / std::sqrt(std::max(energy, 1.0e-12)));
    energy += gained;  // of the next place's frames
  }
  // A steady tone is in step once a period: of the places as good as the best,
  // the nearest.
  const double good = 0.999 * *std::max_element(likeness.begin(), likeness.end());
  int64_t found = start;
  for (int64_t away = 0; away <= reach && good > 0.0; ++away) {
    if (likeness[static_cast<size_t>(reach - away)] >= good) found = start - away;
    else if (likeness[static_cast<size_t>(reach + away)] >= good) found = start + away;
    else continue;
    break;
  }
  const int64_t room = std::min(fade, end - found - 1);
  if (found == start || room < 32) return join;
  const double dip = loopDipDb(audio, channels, rate, found, end, room);
  return dip > join.dip + 0.5 ? LoopJoin{found, room, dip} : join;
}

// The loops of a sample just read, `audio` in the file's own frames, set so
// that a held note keeps its level. A loop whose two ends are half a period
// apart cancels itself in the fade the voice makes at its wrap, and the note
// drops out for a moment each time round: by up to 15 dB in published sets.
//  - A loop that loses no more than 1 dB stays where its file has it.
//  - Another gets its start moved into step (alignedJoin), its fade as long as
//    the organ states it.
//  - One that still loses more is left out when the file has a loop that
//    holds: a pipe whose pitch drifts from one end of the fade to the other.
//  - With none that holds, the best one is kept, with the longest shorter fade
//    that holds written into the frames (SampleBuffer::loopFadeBaked).
// `whole` for a 16-bit file: the frames written are whole 16-bit counts.
void alignLoops(juce::AudioBuffer<float>& audio, int channels, SampleBuffer& out, double fadeMs, bool whole) {
  constexpr double kHolds = -1.0;
  if (out.loopStart < 0 || out.loopEnd <= out.loopStart || out.loopEnd > audio.getNumSamples()) return;
  const double rate = out.sampleRate;
  const auto wanted = static_cast<int64_t>(fadeMs * 0.001 * rate);
  std::vector<SampleBuffer::LoopSpan> loops = out.allLoops;
  if (loops.empty()) loops.push_back({out.loopStart, out.loopEnd});
  std::vector<SampleBuffer::LoopSpan> hold;
  int64_t chosen = -1;  // the loop the first pass plays, by its place in `hold`
  bool moved = false;
  for (const SampleBuffer::LoopSpan& loop : loops) {
    LoopJoin join{loop.start, std::min({wanted, loop.start - 1, loop.end - loop.start - 1}), 0.0};
    if (join.fade >= 32 && loopDipDb(audio, channels, rate, loop.start, loop.end, join.fade) < kHolds) {
      join = alignedJoin(audio, channels, rate, loop.start, loop.end, join.fade);
      moved = true;
    }
    if (join.dip < kHolds) continue;
    if (loop.start == out.loopStart && loop.end == out.loopEnd) chosen = static_cast<int64_t>(hold.size());
    hold.push_back({join.start, loop.end});
  }
  if (!moved) return;
  if (!hold.empty()) {
    if (chosen < 0)
      chosen = std::max_element(hold.begin(), hold.end(), [](const auto& a, const auto& b) {
                 return a.end - a.start < b.end - b.start;
               }) - hold.begin();
    out.loopStart = hold[static_cast<size_t>(chosen)].start;
    out.loopEnd = hold[static_cast<size_t>(chosen)].end;
    if (hold.size() < 2) hold.clear();
    out.allLoops = std::move(hold);
    return;
  }
  LoopJoin best;
  int64_t end = -1;
  for (const SampleBuffer::LoopSpan& loop : loops)
    for (int64_t fade = std::min({wanted, loop.start - 1, loop.end - loop.start - 1});
         fade >= std::max<int64_t>(32, static_cast<int64_t>(0.004 * rate)); fade /= 2) {
      const LoopJoin join = alignedJoin(audio, channels, rate, loop.start, loop.end, fade);
      if (end < 0 || join.dip > best.dip) {
        best = join;
        end = loop.end;
      }
      if (join.dip > -0.5) break;
    }
  if (end < 0) return;
  const int64_t length = end - best.start;
  for (int c = 0; c < channels; ++c) {
    float* d = audio.getWritePointer(c);
    for (int64_t i = 0; i < best.fade; ++i) {
      const int64_t p = end - best.fade + i;
      const float left = static_cast<float>(best.fade - i) / static_cast<float>(best.fade);
      const float own = left * left * (3.0f - 2.0f * left);
      const float v = d[p] * own + d[p - length] * (1.0f - own);
      d[p] = whole ? std::round(v * 32768.0f) / 32768.0f : v;
    }
  }
  out.loopStart = best.start;
  out.loopEnd = end;
  out.loopFadeBaked = best.fade;
  out.allLoops.clear();
}

// The same for a sample already held as whole counts (readWholeCounts). Only
// the frames around each loop's two ends are made floats and looked at, and
// only a fade written there goes back.
void alignLoopsInCounts(SampleBuffer& out, double fadeMs) {
  if (out.loopStart < 0 || out.loopEnd <= out.loopStart || out.loopEnd > out.numFrames) return;
  const int channels = out.numChannels;
  const bool to24 = !out.pcm24.empty();
  juce::AudioBuffer<float> audio(channels, static_cast<int>(out.numFrames));  // its pages untouched until filled
  const auto fill = [&](int64_t from, int64_t to) {
    from = std::max<int64_t>(from, 0);
    to = std::min(to, out.numFrames);
    for (int c = 0; c < channels; ++c) {
      float* d = audio.getWritePointer(c);
      for (int64_t f = from; f < to; ++f) {
        const size_t i = static_cast<size_t>(f) * static_cast<size_t>(channels) + static_cast<size_t>(c);
        d[f] = (to24 ? static_cast<float>(out.pcm24[i]) : static_cast<float>(out.pcm16[i])) * out.pcmScale;
      }
    }
  };
  const auto fade = static_cast<int64_t>(fadeMs * 0.001 * out.sampleRate);
  const auto reach = static_cast<int64_t>(0.016 * out.sampleRate) + 1;
  const auto around = [&](int64_t start, int64_t end) {
    fill(start - fade - reach, start + reach);
    fill(end - fade, end);
  };
  if (out.allLoops.empty()) around(out.loopStart, out.loopEnd);
  for (const SampleBuffer::LoopSpan& loop : out.allLoops) around(loop.start, loop.end);
  alignLoops(audio, channels, out, fadeMs, !to24);
  const float full = to24 ? 8388608.0f : 32768.0f;
  for (int c = 0; c < channels && out.loopFadeBaked > 0; ++c) {
    const float* s = audio.getReadPointer(c);
    for (int64_t f = out.loopEnd - out.loopFadeBaked; f < out.loopEnd; ++f) {
      const size_t i = static_cast<size_t>(f) * static_cast<size_t>(channels) + static_cast<size_t>(c);
      const int v = static_cast<int>(std::lround(std::clamp(s[f] * full, -full, full - 1.0f)));
      if (to24)
        out.pcm24[i] = Pcm24{{static_cast<unsigned char>(v & 0xFF), static_cast<unsigned char>((v >> 8) & 0xFF),
                              static_cast<unsigned char>((v >> 16) & 0xFF)}};
      else
        out.pcm16[i] = static_cast<int16_t>(v);
    }
  }
}

}  // namespace

// The samples of a load as its threads finish them, for the cache written
// beside it.
struct SampleLibrary::Beside {
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<std::pair<Id, std::shared_ptr<const SampleBuffer>>> in;
  uint32_t version = 0;
  std::string fingerprint;
  bool ended = false;                  // the load is over
  std::shared_ptr<const Store> whole;  // then the organ, when its cache is to be kept
  bool over = false;                   // the write stopped before the load did
  void add(Id id, std::shared_ptr<const SampleBuffer> buffer) {
    {
      const std::lock_guard<std::mutex> lock(mutex);
      in.emplace_back(id, std::move(buffer));
    }
    changed.notify_one();
  }
};

// What a thread reads samples with, kept from one to the next. On its way from
// its file to where it is held a sample needs five times its own size, and taken
// anew each time every page of that was a fault, cleared by the system and
// given back moments later. What a long sample made larger than most need goes
// back when the next one starts.
struct SampleLibrary::LoadRoom {
  juce::AudioFormatManager formats;  // one a thread: not documented as safe for several
  std::vector<unsigned char> block;  // of the file, as it lies there
  juce::AudioBuffer<float> frames, made;  // the file's, and the same resampled
  CodeRoom code;
  bool codes = false;  // the samples are compressed next: their plain counts only pass through

  explicit LoadRoom(bool compress = false) : codes(compress) { registerSampleFormats(formats); }
  // Before a file of so many channels.
  void next(int channels) {
    constexpr size_t kMost = 8 * 1024 * 1024;
    const auto trim = [](auto& v) {
      if (v.capacity() * sizeof(v[0]) > kMost) std::decay_t<decltype(v)>().swap(v);
    };
    // Two JUCE buffers that changed places keep their channels in a list of 32
    // places, one of them for its end. A file of more channels, as a damaged
    // header claims, gets new ones.
    for (auto* b : {&frames, &made})
      if (channels > 31 ||
          static_cast<size_t>(b->getNumChannels()) * static_cast<size_t>(b->getNumSamples()) * sizeof(float) > kMost)
        b->setSize(0, 0);
    trim(code.values);
    trim(code.coded);
    trim(code.counts);
  }
};

bool SampleLibrary::readInto(juce::AudioFormatReader& reader, LoadRoom& room, SampleBuffer& out,
                             int64_t maxFrames, LoopSelection selection,
                             SampleStorage storage, bool loadMono,
                             double targetRate, bool releaseOnly, int releaseMaxMs,
                             bool grandOrgueLoops, const Bake* bake, bool shortRelease,
                             double loopFadeMs, bool factsOnly, bool struck) {
  int64_t total = static_cast<int64_t>(reader.lengthInSamples);
  // A damaged header can claim more audio than its file holds, gigabytes
  // from a file of kilobytes, and all of it would be allocated before a frame
  // was read. Uncompressed audio holds no more frames than its bytes allow.
  // Only JUCE's own WAV and AIFF readers, by their exact names: WavPack's
  // name begins "Wav" too, and a compressed file holds several times more
  // frames than its bytes; capped, a WavPack sample lost two thirds of its
  // length and the loop and release marker in them.
  const juce::String formatName = reader.getFormatName();
  if (reader.input != nullptr && reader.bitsPerSample > 0 &&
      (formatName == "WAV file" || formatName == "AIFF file")) {
    const int64_t bytesPerFrame =
        static_cast<int64_t>(std::max(1u, reader.numChannels)) * ((reader.bitsPerSample + 7) / 8);
    const int64_t fileBytes = reader.input->getTotalLength();
    if (fileBytes > 0) total = std::min(total, fileBytes / bytesPerFrame);
  }
  // One buffer is counted in ints: past that, the file is not audio we can hold.
  if (total <= 0 || total >= std::numeric_limits<int>::max()) return false;

  // The preload head is a MINIMUM, not a cap, because a head that stops short
  // of the sustain loop makes the note die — which is not "less preloaded", it
  // is broken. Real organ samples run 6-7 s with their loop ending at 3-6 s,
  // so the loop is what decides how much has to be resident. Read the loop
  // points from the metadata first (no audio is decoded to do this) and extend
  // the read to cover the loop we are actually going to use.
  int64_t want = (maxFrames > 0) ? std::min(maxFrames, total) : total;

  int64_t loopStart = -1, loopEnd = -1;
  pickLoop(reader, total, selection, loopStart, loopEnd, grandOrgueLoops);
  // Every loop a held voice may move to has to be resident too (#824).
  int64_t lastLoopEnd = loopEnd;
  if (loopEnd > 0)
    for (const SampleBuffer::LoopSpan& loop : usableLoops(reader, grandOrgueLoops))
      if (loop.end <= total) lastLoopEnd = std::max(lastLoopEnd, loop.end);
  if (loopEnd > 0) {
    // A few frames past the loop end so the crossfade has material to read
    // from; without them the blend at the wrap has nothing to fade out of.
    constexpr int64_t kCrossfadeMargin = 8192;
    want = std::max(want, std::min(total, lastLoopEnd + kCrossfadeMargin));
  } else if (!releaseOnly) {
    // No loop to hold on: all of the file sounds. A bell, a drum, a noise.
    want = total;
  }

  // A file that carries its own release after the loop has to be read whole:
  // the release is played from the marker, and truncating the read at the
  // loop would leave nothing there to play. Read from the FILE's length, not
  // from what has been decided to be resident, because that is the number the
  // marker counts in.
  const int64_t cueInFile = releaseCueInFile(reader, total, loopEnd, grandOrgueLoops, loopStart);
  if (cueInFile > 0) want = total;

  // A shortened release: read to its length after where it starts (the file's
  // head, or its release marker), and faded from its first sample to silence
  // at its end, a straight line in gain, as GrandOrgue's release tail does
  // (#1149). Held at full level and faded over its last quarter, it stopped
  // short. An attack in the same file is untouched: its loop ends before the
  // marker.
  int64_t fadeFrom = -1;
  const double fileRate = reader.sampleRate > 0.0 ? reader.sampleRate : 48000.0;
  if (shortRelease) releaseMaxMs = releaseMaxMs > 0 ? std::min(releaseMaxMs, kShortReleaseMs) : kShortReleaseMs;
  const auto releaseMax = static_cast<int64_t>(releaseMaxMs * fileRate / 1000.0);
  int64_t shortFrom = -1, softFrom = -1;
  if (releaseMax > 0 && (releaseOnly || cueInFile > 0)) {
    const int64_t start = cueInFile > 0 ? cueInFile : 0;
    const int64_t end = std::min(total, start + releaseMax);
    if (struck && !shortRelease) {
      if (end < total && end > start) {
        softFrom = end;
        want = std::min(total, end + static_cast<int64_t>(kStruckFadeMs * fileRate / 1000.0));
      }
    } else if (end < total && end > start) {
      want = end;
      if (!shortRelease) fadeFrom = start;
    }
    if (shortRelease && end > start) shortFrom = start;
  }
  const int fileChannels = std::max(1, static_cast<int>(reader.numChannels));

  // The retune ratio of a sample held whole, from the note the file declares.
  // A ratio of zero or less keeps the sample exactly as recorded.
  SampleBuffer noted;
  noted.fileMidiNote = out.fileMidiNote;
  readFileMidiNote(reader, noted);
  const double asked = bake != nullptr && bake->ratio && !(maxFrames > 0 && want < total)
                           ? bake->ratio(noted.fileMidiNote)
                           : -1.0;
  // The pipe's shelves go into a sample held whole and retuned to its pipe's
  // pitch (#1749): a shelf in the frames moves with the pitch they play at.
  const std::vector<std::array<double, 3>> shelves =
      bake != nullptr && bake->shelves && asked > 0.5 && asked < 2.0 ? bake->shelves(noted.fileMidiNote)
                                                                     : std::vector<std::array<double, 3>>{};
  const bool shelving = !shelves.empty();

  // A WAV or AIFF file of 24 or 16 bits holds whole counts, and the float
  // path would return each one unchanged: the reader's count times 2^-31
  // (exact), times 8388608 or 32768 (exact), rounded to itself. When nothing
  // is done to the audio in between (no release fade, no mono fold, no retune
  // or rate change) and the storage is the count's own width (24 bits, or the
  // 16 bits a 16-bit file is held at in 20-bit storage), the counts are
  // stored as they are read.
  const bool rateMoves = targetRate > 0.0 && std::abs(targetRate - fileRate) > 1.0;
  const bool wholeCounts =
      (formatName == "WAV file" || formatName == "AIFF file") && !reader.usesFloatingPointData &&
      (reader.bitsPerSample == 24 || reader.bitsPerSample == 16) && fileChannels <= 2 &&
      fadeFrom < 0 && shortFrom < 0 && softFrom < 0 && !(loadMono && fileChannels > 1) && asked <= 0.0 && !rateMoves &&
      (storage == SampleStorage::Int24 ||
       (storage == SampleStorage::Int20 && reader.bitsPerSample == 16));

  room.next(fileChannels);
  juce::AudioBuffer<float>& scratch = room.frames;
  const PlainWav wav = factsOnly ? PlainWav{} : plainWav(reader);
  if (!wholeCounts && !factsOnly) {
    scratch.setSize(fileChannels, static_cast<int>(want), false, false, true);
    if (!readFloats(reader, wav, scratch, want, room.block)) return false;
  }
  // A short release plays at its own level to where it has died away, and
  // fades out over the last tenth of a second.
  if (shortFrom >= 0 && !factsOnly) {
    const int64_t end = shortFrom + shortReleaseEnd(scratch, shortFrom, want - shortFrom, fileRate);
    if (end < total) {
      want = end;
      const int64_t n = std::min(want - shortFrom, static_cast<int64_t>(fileRate * 0.1));
      for (int c = 0; c < fileChannels; ++c) {
        float* d = scratch.getWritePointer(c) + (want - n);
        for (int64_t i = 0; i < n; ++i)
          d[i] *= static_cast<float>(1.0 - static_cast<double>(i + 1) / static_cast<double>(n));
      }
    }
  }
  if (softFrom >= 0 && !factsOnly) {
    const double step = juce::MathConstants<double>::pi / static_cast<double>(want - softFrom);
    for (int c = 0; c < fileChannels; ++c) {
      float* d = scratch.getWritePointer(c) + softFrom;
      for (int64_t i = 0; i < want - softFrom; ++i)
        d[i] *= static_cast<float>(0.5 + 0.5 * std::cos(step * static_cast<double>(i + 1)));
    }
  }
  if (fadeFrom >= 0 && !factsOnly) {
    const int64_t n = want - fadeFrom;
    for (int c = 0; c < fileChannels; ++c) {
      float* d = scratch.getWritePointer(c);
      for (int64_t i = 0; i < n; ++i) {
        d[fadeFrom + i] *= static_cast<float>(1.0 - static_cast<double>(i + 1) / static_cast<double>(n));
      }
    }
  }

  // Fold to mono before anything else looks at the buffer, so quantising,
  // interleaving and the byte count all see one channel. The average, not the
  // sum: summing two correlated channels clips.
  if (loadMono && fileChannels > 1 && !factsOnly) {
    for (int c = 1; c < fileChannels; ++c)
      scratch.addFrom(0, 0, scratch, c, 0, static_cast<int>(want));
    scratch.applyGain(0, 0, static_cast<int>(want),
                      1.0f / static_cast<float>(fileChannels));
  }
  const int channels = (loadMono && fileChannels > 1) ? 1 : fileChannels;

  out.numChannels = channels;
  out.sampleRate = reader.sampleRate > 0.0 ? reader.sampleRate : 48000.0;
  out.numFrames = want;

  // The loop is read here, before any conversion, because the smpl chunk
  // counts frames of the FILE. Reading it afterwards would measure the
  // converted buffer against the original's numbers.
  out.loopStart = -1;
  out.loopEnd = -1;
  out.releaseCue = cueInFile;
  readLoopPoints(reader, out, selection, grandOrgueLoops);
  if (loopFadeMs > 0.0 && !wholeCounts && !factsOnly)
    alignLoops(scratch, channels, out, loopFadeMs,
                reader.bitsPerSample > 0 && reader.bitsPerSample <= 16 &&
                    channels == static_cast<int>(reader.numChannels));
  // Read from the same metadata, and deliberately NOT adjusted by the rate
  // conversion below: converting the rate resamples the audio and plays it
  // back at the new rate, so what the recording sounds at does not move.
  readFileMidiNote(reader, out);

  // Convert to the requested rate, if it is not the one the file already has.
  // Lagrange rather than linear: this runs once per sample at load time, so
  // the cost is paid where nobody is listening, and a cheap interpolator here
  // would put its error into every note for the life of the organ.
  //
  // A sample retuned at load takes its pitch in the same pass, and the
  // device's rate when no other was asked for: one resampling, with the long
  // filter, to exactly what a voice will play. Only a sample held whole: a
  // streamed tail is read from the file as it plays, at the file's pitch.
  // The pipe's own shelves, in the frames (#1749): its voicing shelf and
  // the level of its third and upper harmonics, the filters a voice would
  // otherwise run on every block it sounds. Filtered at the rate the frames
  // have when it runs. A boost that would take a frame past full scale leaves
  // the sample to the voices.
  const auto applyShelves = [&] {
    if (want <= 0) return;
    for (const auto& sh : shelves)
      if (!(sh[0] > 0.0 && sh[0] * 1000.0 < 0.45 * out.sampleRate)) return;
    {
      bool boosts = false;
      for (const auto& sh : shelves) boosts = boosts || sh[2] > 0.0;
      juce::AudioBuffer<float> plain;
      if (boosts) plain.makeCopyOf(scratch);
      float peak = 0.0f;
      for (const auto& sh : shelves) {
        float q[5];
        layerShelfFigures(out.sampleRate, sh[0], sh[1], sh[2], q);
        for (int c = 0; c < channels; ++c) {
          float* d = scratch.getWritePointer(c);
          float z1 = 0.0f, z2 = 0.0f;
          for (int64_t i = 0; i < want; ++i) {
            const float in = d[i];
            const float o = q[0] * in + z1;
            z1 = q[1] * in - q[3] * o + z2;
            z2 = q[2] * in - q[4] * o;
            d[i] = o;
          }
        }
      }
      if (boosts)
        for (int c = 0; c < channels; ++c) peak = std::max(peak, scratch.getMagnitude(c, 0, static_cast<int>(want)));
      if (peak < 1.0f) out.shelfBaked = true;
      else scratch = std::move(plain);
    }
  };
  double bakePitch = 1.0;
  double bakeTo = targetRate;
  if (asked > 0.0) {
    bakePitch = asked;
    if (!(bakePitch > 0.5 && bakePitch < 2.0)) bakePitch = 1.0;
    if (bakeTo <= 0.0 && bake->rate > 0.0) {
      if (bake->bothRates != nullptr && !sameAtBothRates(out.sampleRate, bake->rate)) bake->bothRates->store(false);
      bakeTo = retunedRate(out.sampleRate, bake->rate, bake->keepHalfRate);
    }
    const bool bakeRateMoves = bakeTo > 0.0 && std::abs(bakeTo - out.sampleRate) > 1.0;
    if (bakePitch != 1.0 || bakeRateMoves) {
      const double step = bakePitch * (bakeRateMoves ? out.sampleRate / bakeTo : 1.0);
      std::vector<int64_t> keep;
      if (out.loopStart >= 0 && out.loopEnd > out.loopStart) {
        keep.push_back(out.loopStart);
        keep.push_back(out.loopEnd);
      }
      for (const SampleBuffer::LoopSpan& loop : out.allLoops) {
        keep.push_back(loop.start);
        keep.push_back(loop.end);
      }
      if (out.releaseCue > 0) keep.push_back(out.releaseCue);
      int64_t newFrames = 0;
      const auto knots = BakeResampler::knots(want, step, keep, newFrames);
      if (newFrames > 0 && newFrames < std::numeric_limits<int>::max()) {
        if (!factsOnly) {
          const std::shared_ptr<const BakeResampler> resampler = bakeResamplerFor(step);
          room.made.setSize(channels, static_cast<int>(newFrames), false, false, true);
          resampler->process(scratch.getArrayOfReadPointers(), channels, want, knots, room.made.getArrayOfWritePointers());
          std::swap(scratch, room.made);
        }
        // A marker at the file's end or its start stays there.
        const auto at = [&](int64_t pos) {
          if (pos <= 0) return pos;
          if (pos >= want) return newFrames;
          return BakeResampler::moved(knots, pos);
        };
        if (out.loopStart >= 0 && out.loopEnd > out.loopStart) {
          out.loopStart = at(out.loopStart);
          out.loopEnd = at(out.loopEnd);
        }
        for (SampleBuffer::LoopSpan& loop : out.allLoops) loop = {at(loop.start), at(loop.end)};
        if (out.releaseCue > 0) {
          out.releaseCue = at(out.releaseCue);
          if (out.releaseCue >= newFrames) out.releaseCue = -1;
        }
        want = newFrames;
        out.numFrames = newFrames;
        out.bakedRatio = bakePitch;
        if (bakeRateMoves) out.sampleRate = bakeTo;
      }
    }
    if (shelving && !factsOnly) applyShelves();
    // The loop's fade, in the frames: each of the last frames before the
    // loop's end becomes the blend a voice makes there of itself and the
    // frame a loop earlier, on the same curve (VoiceEngine's loopFadeOwn),
    // and the voice wraps with nothing to fade. A file with one loop only:
    // where a voice moves between several, the end of one lies inside
    // another.
    if (bake->loopFadeMs > 0.0 && out.loopFadeBaked == 0 && out.allLoops.empty() && out.loopStart > 0 &&
        out.loopEnd > out.loopStart && out.loopEnd <= want) {
      const int64_t len = out.loopEnd - out.loopStart;
      const int64_t fade = std::max<int64_t>(
          0, std::min({static_cast<int64_t>(bake->loopFadeMs * 0.001 * out.sampleRate), out.loopStart - 1,
                       len - 1}));
      for (int c = 0; c < channels && fade > 0 && !factsOnly; ++c) {
        float* d = scratch.getWritePointer(c);
        for (int64_t i = 0; i < fade; ++i) {
          const int64_t p = out.loopEnd - fade + i;
          const float left = static_cast<float>(static_cast<double>(fade - i) / static_cast<double>(fade));
          const float own = left * left * (3.0f - 2.0f * left);
          d[p] = d[p] * own + d[p - len] * (1.0f - own);
        }
      }
      out.loopFadeBaked = fade;
    }
  }
  if (targetRate > 0.0 && std::abs(targetRate - out.sampleRate) > 1.0) {
    const double ratio = out.sampleRate / targetRate;   // source frames per output frame
    const auto newFrames =
        std::max<int64_t>(1, static_cast<int64_t>(std::floor(want / ratio)));
    if (!factsOnly) {
      room.made.setSize(channels, static_cast<int>(newFrames), false, false, true);
      for (int c = 0; c < channels; ++c) {
        juce::LagrangeInterpolator interp;
        interp.process(ratio, scratch.getReadPointer(c),
                       room.made.getWritePointer(c), static_cast<int>(newFrames));
      }
      std::swap(scratch, room.made);
    }

    // A loop point that lands a frame out clicks on every wrap, so these
    // move with the audio rather than being recomputed from the metadata.
    if (out.loopStart >= 0 && out.loopEnd > out.loopStart) {
      out.loopStart = static_cast<int64_t>(std::llround(out.loopStart / ratio));
      out.loopEnd = static_cast<int64_t>(std::llround(out.loopEnd / ratio));
      if (out.loopEnd > newFrames) out.loopEnd = newFrames;
      if (out.loopStart >= out.loopEnd) { out.loopStart = -1; out.loopEnd = -1; }
    }
    std::vector<SampleBuffer::LoopSpan> moved;
    for (const SampleBuffer::LoopSpan& loop : out.allLoops) {
      const SampleBuffer::LoopSpan m{static_cast<int64_t>(std::llround(loop.start / ratio)),
                                     std::min<int64_t>(newFrames, std::llround(loop.end / ratio))};
      if (m.end > m.start) moved.push_back(m);
    }
    out.allLoops = moved.size() > 1 && out.loopStart >= 0 ? std::move(moved)
                                                          : std::vector<SampleBuffer::LoopSpan>{};
    // The release marker is a position in the same audio, so it moves with it.
    if (out.releaseCue > 0) {
      out.releaseCue = static_cast<int64_t>(std::llround(out.releaseCue / ratio));
      if (out.releaseCue >= newFrames) out.releaseCue = -1;
    }
    want = newFrames;
    out.numFrames = newFrames;
    out.sampleRate = targetRate;
  }

  // Only what is known without the audio: the rest of a load asks no more.
  if (factsOnly) return true;

  // A 16-bit file changed above goes back to whole 16-bit counts: mixed to
  // mono, shortened with a fade, retuned, filtered or converted in rate. It is
  // then held in two bytes a sample as the file is (holdsSixteenBits,
  // narrowSampleBuffer). Between counts it took three, and its low byte, which
  // holds nothing the file had, does not compress. The rounding sits at the
  // file's own 16-bit floor.
  if (!wholeCounts && (storage == SampleStorage::Int24 || storage == SampleStorage::Int20) &&
      !reader.usesFloatingPointData && reader.bitsPerSample > 0 && reader.bitsPerSample <= 16)
    for (int c = 0; c < channels; ++c) {
      float* d = scratch.getWritePointer(c);
      for (int64_t i = 0; i < want; ++i) d[i] = wholeSixteenBits(d[i]);
    }

  const auto count = static_cast<size_t>(want) * static_cast<size_t>(channels);

  // Interleave: the voice engine reads frame-major, which keeps a stereo
  // voice's two channels on the same cache line.
  if (wholeCounts) {
    const bool to24 = storage == SampleStorage::Int24;
    out.pcmScale = to24 ? 1.0f / 8388608.0f : 1.0f / 32768.0f;
    // Counts that are only passed on to the coder take the last sample's
    // place, when they fit in it.
    if (room.codes && to24 && room.code.counts.capacity() >= count) out.pcm24.swap(room.code.counts);
    if (!readWholeCounts(reader, wav, out, want, channels, to24)) return false;
    if (loopFadeMs > 0.0) alignLoopsInCounts(out, loopFadeMs);
  } else if (storage == SampleStorage::Int24) {
    // No peak normalisation here, on purpose. JUCE decodes a 24-bit sample by
    // dividing by 8388608, so multiplying back recovers the original integer
    // exactly; scaling by the file's peak first would round it to something
    // else for no gain. What is stored is what the file holds.
    constexpr float kFull = 8388608.0f;
    out.pcmScale = 1.0f / kFull;
    if (room.codes && channels <= kSplitRiceMaxChannels) {
      // Compressed next: the counts go where the coder takes them.
      room.code.values.resize(count);
      roundFrames(scratch.getArrayOfReadPointers(), channels, want, kFull, -8388608, 8388607, room.code.values.data());
      room.code.ready = true;
    } else {
      out.pcm24.resize(count);
      storeCounts24(scratch.getArrayOfReadPointers(), channels, want, kFull, &out.pcm24.data()->b[0]);
    }
  } else if (storage == SampleStorage::Int20 && holdsSixteenBits(scratch, channels, want)) {
    // A 16-bit file is held at its own sixteen bits, exactly and in two bytes
    // a sample; twenty would take two and a half and add nothing. The same as
    // a 16-bit file read at 24 bits (narrowSampleBuffer).
    constexpr float kFull = 32768.0f;
    out.pcmScale = 1.0f / kFull;
    out.pcm16.resize(count);
    for (int c = 0; c < channels; ++c) {
      const float* s = scratch.getReadPointer(c);
      int16_t* d = out.pcm16.data() + c;
      for (int64_t f = 0; f < want; ++f, d += channels) *d = static_cast<int16_t>(s[f] * kFull);
    }
  } else if (storage == SampleStorage::Int20) {
    // Twenty bits a sample, packed two to five bytes. Quantised against this
    // file's own peak, as 16-bit is: a 24-bit source cannot be held exactly
    // in twenty bits, so the best use of them is to spend them on the file's
    // own range rather than on the top of the scale.
    float peak = 0.0f;
    for (int c = 0; c < channels; ++c)
      peak = std::max(peak, scratch.getMagnitude(c, 0, static_cast<int>(want)));

    // 524287 rather than 524288: the negative rail is one count further out,
    // and using it would make the scale asymmetric.
    constexpr float full = 524287.0f;

    out.pcmScale = peak > 0.0f ? peak / full : 1.0f;
    const float toCounts = peak > 0.0f ? full / peak : 0.0f;
    // The buffer carries its own padding, so the four-byte read of the last
    // sample never runs past the end.
    out.pcm20.assign(pcm20Bytes(count), Pcm20{});
    for (int c = 0; c < channels; ++c) {
      const float* s = scratch.getReadPointer(c);
      for (int64_t f = 0; f < want; ++f) {
        // Round rather than truncate, and clamp: getMagnitude is the peak, so
        // the product cannot exceed full scale except by rounding, but a
        // sample set with a NaN in it must not wrap to the opposite rail.
        pcm20Put(out.pcm20.data(), static_cast<size_t>(f * channels + c),
                 roundToCounts(s[f] * toCounts, -524288, 524287));
      }
    }
  } else if (storage == SampleStorage::Int16) {
    // Scale by this file's own peak before quantising. Organ samples are not
    // normalised — a soft stop's samples can sit 20 dB down, and truncating
    // those straight to int16 would throw away three bits that cost nothing to
    // keep. The scale rides along on the buffer and folds into the voice gain,
    // so nothing downstream pays for it.
    float peak = 0.0f;
    for (int c = 0; c < channels; ++c)
      peak = std::max(peak, scratch.getMagnitude(c, 0, static_cast<int>(want)));

    // 32767 rather than 32768: the negative rail is one count further out,
    // and using it would make the scale asymmetric.
    constexpr float full = 32767.0f;

    out.pcmScale = peak > 0.0f ? peak / full : 1.0f;
    const float toCounts = peak > 0.0f ? full / peak : 0.0f;
    out.pcm16.resize(count);
    for (int c = 0; c < channels; ++c) {
      const float* s = scratch.getReadPointer(c);
      int16_t* d = out.pcm16.data() + c;
      // Round rather than truncate, and clamp: getMagnitude is the peak, so
      // the product cannot exceed full scale except by rounding, but a
      // sample set with a NaN in it must not wrap to the opposite rail.
      for (int64_t f = 0; f < want; ++f, d += channels)
        *d = static_cast<int16_t>(roundToCounts(s[f] * toCounts, -32767, 32767));
    }
  } else {
    out.pcmScale = 1.0f;
    out.frames.resize(count);
    for (int c = 0; c < channels; ++c) {
      const float* s = scratch.getReadPointer(c);
      float* d = out.frames.data() + c;
      for (int64_t f = 0; f < want; ++f, d += channels) *d = s[f];
    }
  }

  // The sustain loop was read above, before any rate conversion, and scaled
  // with the audio if there was one. Without a loop a held note plays its
  // sample once and stops, which is the difference between an instrument and
  // a demo.
  return true;
}

int64_t SampleLibrary::selectLoopEnd(const juce::AudioFormatReader& reader,
                                     int64_t totalFrames,
                                     LoopSelection selection, bool grandOrgueLoops) {
  int64_t start = -1, end = -1;
  pickLoop(reader, totalFrames, selection, start, end, grandOrgueLoops);
  return end;
}

// Choose one loop out of everything the smpl chunk declares, judged against
// `limitFrames` (the full file when sizing the read, the resident length when
// applying the result).
void SampleLibrary::pickLoop(const juce::AudioFormatReader& reader,
                             int64_t limitFrames, LoopSelection selection,
                             int64_t& outStart, int64_t& outEnd, bool grandOrgueLoops) {
  outStart = outEnd = -1;
  for (const SampleBuffer::LoopSpan& loop : usableLoops(reader, grandOrgueLoops)) {
    const int64_t s = loop.start;
    const int64_t e = loop.end;
    if (e > limitFrames) continue;

    if (outStart < 0) {
      outStart = s;
      outEnd = e;
      if (selection == LoopSelection::First) return;
      continue;
    }
    const bool better = (selection == LoopSelection::Conservative)
                            ? (e - s < outEnd - outStart)
                            : (e - s > outEnd - outStart);
    if (better) {
      outStart = s;
      outEnd = e;
    }
  }
}

// How many loops or cue points of a file there are to look at. The count is a
// number in the file, and a damaged one says up to two billion: there are never
// more than the entries read from it, which are numbered from 0 on.
static int countInFile(const juce::StringPairArray& meta, const char* name) {
  return juce::jlimit(0, juce::jmin(4096, meta.size()), meta.getValue(name, "0").getIntValue());
}

std::vector<SampleBuffer::LoopSpan> SampleLibrary::usableLoops(
    const juce::AudioFormatReader& reader, bool grandOrgueLoops) {
  using Span = SampleBuffer::LoopSpan;
  std::vector<Span> loops;
  const auto& md = reader.metadataValues;
  const int declared = countInFile(md, "NumSampleLoops");
  if (declared <= 0) return loops;

  // Every loop the file declares, before any is chosen. Two kinds are left
  // out, both from sets that play in other programs (#53):
  //  - a loop that ends past the file's LAST cue point. That cue is where the
  //    release begins; a loop reaching into the tail keeps the note sounding
  //    after the key is let go. A cue at or before the loop's start marks no
  //    release inside it: St David's rear samples put their only cue on the
  //    loop start, and dropping the loop for it made every one stop at the
  //    end of its attack, about 3.5 s in (#189).
  //  - when some loops overlap each other, one that overlaps none. A voice
  //    that enters it stays there until the key is released, never reaching
  //    the others. A file whose loops are all apart keeps them all.
  // Judged on the whole file, so the read that sizes the head and the one
  // that applies it choose from the same loops.
  //
  // Two marks that end a loop keep it (#1461, held notes that stopped after
  // about 5 s): a cue on the loop's last frame, written by editors as the
  // loop's end marker, starts no release inside the loop; and an end one
  // past the file's last frame, from tools that count the end exclusive,
  // loops to the file's end.
  //
  // A file with no other loop keeps the one its cue falls inside (#1659,
  // pedal notes that stopped after a few seconds): a held note needs a loop,
  // and the cue marks only where the file's own release begins.
  std::vector<Span> pastCue;
  const int64_t lastCue = lastCueInFile(reader);
  const int64_t fileFrames = reader.lengthInSamples;
  const int cap = juce::jmin(declared, 64);
  for (int i = 0; i < cap; ++i) {
    const juce::String prefix = "Loop" + juce::String(i);
    const int64_t s = md.getValue(prefix + "Start", "-1").getLargeIntValue();
    int64_t lastSample = md.getValue(prefix + "End", "-1").getLargeIntValue();
    if (s < 0 || lastSample <= s) continue;
    if (fileFrames > 0 && lastSample == fileFrames && s < fileFrames - 1) lastSample = fileFrames - 1;
    const int64_t e = lastSample + 1; // dwEnd is inclusive; see below
    // GrandOrgue keeps such a loop and plays it until the key is let go,
    // the cue marking only where the file's own release begins: an organ
    // defined for it is read that way (#1548, a bell that chimed once).
    if (!grandOrgueLoops && lastCue > s && lastSample > lastCue) {
      pastCue.push_back({s, e});
      continue;
    }
    loops.push_back({s, e});
  }
  if (loops.empty()) loops = std::move(pastCue);
  if (loops.size() > 1) {
    std::vector<Span> linked;
    for (size_t i = 0; i < loops.size(); ++i)
      for (size_t j = 0; j < loops.size(); ++j)
        if (i != j && loops[i].start < loops[j].end && loops[j].start < loops[i].end) {
          linked.push_back(loops[i]);
          break;
        }
    if (!linked.empty()) loops = std::move(linked);
  }
  return loops;
}

int64_t SampleLibrary::lastCueInFile(const juce::AudioFormatReader& reader) {
  const auto& meta = reader.metadataValues;
  const int numCues = countInFile(meta, "NumCuePoints");
  int64_t last = -1;
  for (int i = 0; i < numCues; ++i) {
    const juce::String key = "Cue" + juce::String(i) + "Offset";
    if (!meta.containsKey(key)) continue;
    const auto at = static_cast<int64_t>(meta.getValue(key, "0").getLargeIntValue());
    if (at > 0 && at < reader.lengthInSamples && at > last) last = at;
  }
  return last;
}

int64_t SampleLibrary::releaseCueInFile(const juce::AudioFormatReader& reader,
                                       int64_t totalFrames, int64_t loopEnd,
                                       bool grandOrgueLoops, int64_t loopStart) {
  // A set may ship one recording per pipe -- attack, sustain loop and release
  // together -- and mark where the release begins with a cue point. The organ
  // definition then names that same sample as the pipe's release and says, in
  // its load-range fields, that it starts at the marker. Without this the
  // release is the whole file played again from the top: the note sounds on
  // for several more seconds at full strength, and a piece silts up.
  //
  // JUCE exposes the cue chunk as flat metadata: "NumCuePoints", then
  // "Cue<N>Offset" per cue (juce_WavAudioFormat.cpp, CueChunk::copyTo).
  //
  // The release marker is the LAST cue: files with several also mark where
  // each sustain loop starts, and taking the earliest left notes sounding
  // after the key was let go (#33, #60). It is still never inside the sustain
  // loop -- a release that started there would play the loop's tail instead --
  // so with a loop to judge against, only cues past its end count; without
  // one, the last cue in the file serves.
  const auto& meta = reader.metadataValues;
  const int numCues = countInFile(meta, "NumCuePoints");
  if (numCues <= 0) return -1;

  int64_t best = -1;
  for (int i = 0; i < numCues; ++i) {
    const juce::String key = "Cue" + juce::String(i) + "Offset";
    if (!meta.containsKey(key)) continue;
    const auto at = static_cast<int64_t>(meta.getValue(key, "0").getLargeIntValue());
    if (at <= 0 || at >= totalFrames) continue;
    if (loopEnd > 0 && at < loopEnd) continue;
    if (best < 0 || at > best) best = at;
  }
  // An organ defined in GrandOrgue's format keeps a loop with a cue inside
  // it (usableLoops); GrandOrgue starts the file's own release at its last
  // cue. A cue on the loop's start or its last frame marks the loop (#189,
  // #1461), not a release. Any other organ keeps such a loop only when the
  // file has no other (#1659), and its last cue is then the release.
  const int64_t lastCue = lastCueInFile(reader);
  if (best < 0 && loopEnd > 0 && (grandOrgueLoops || (lastCue > loopStart && lastCue < loopEnd - 1)))
    for (int i = 0; i < numCues; ++i) {
      const juce::String key = "Cue" + juce::String(i) + "Offset";
      if (!meta.containsKey(key)) continue;
      const auto at = static_cast<int64_t>(meta.getValue(key, "0").getLargeIntValue());
      if (at > loopStart && at < loopEnd - 1 && at > best) best = at;
    }
  return best;
}

void SampleLibrary::readLoopPoints(const juce::AudioFormatReader& reader,
                                   SampleBuffer& out, LoopSelection selection,
                                   bool grandOrgueLoops) {
  // JUCE exposes the smpl chunk as flat metadata strings: "NumSampleLoops",
  // then "Loop<N>Start" / "Loop<N>End" per loop. (Verified against
  // juce_WavAudioFormat.cpp, SMPLChunk::copyTo — these are plain keys, not
  // named constants.) AIFF uses the same key names.
  //
  // dwEnd is the LAST SAMPLE OF THE LOOP, inclusive (RIFF spec; GrandOrgue
  // converts it the same way, `end_pos = m_EndPosition + 1`), so pickLoop adds
  // one for the half-open end SampleBuffer wants. Treating dwEnd as already
  // exclusive shortens every loop by a sample — inaudible on a long loop, a
  // click and a pitch error on a short one.
  //
  // Judged against what is RESIDENT: the read was already sized to cover the
  // chosen loop, so this normally succeeds, but a caller that forced a short
  // head still gets a correct (loop-free) buffer rather than a loop pointing
  // into audio that is not there.
  int64_t start = -1, end = -1;
  pickLoop(reader, out.numFrames, selection, start, end, grandOrgueLoops);
  if (start < 0) return;
  out.loopStart = start;
  out.loopEnd = end;
  // Every loop that fits what is resident, for a held voice to pick from at
  // each wrap (#824). One loop needs no list.
  out.allLoops.clear();
  for (const SampleBuffer::LoopSpan& loop : usableLoops(reader, grandOrgueLoops))
    if (loop.end <= out.numFrames) out.allLoops.push_back(loop);
  if (out.allLoops.size() < 2) out.allLoops.clear();
}

void SampleLibrary::readFileMidiNote(const juce::AudioFormatReader& reader,
                                     SampleBuffer& out) {
  // Same flat-metadata convention as the loop points: "MidiUnityNote" and
  // "MidiPitchFraction" (juce_WavAudioFormat.cpp, SMPLChunk::copyTo).
  //
  // Read with an EMPTY default and reject it, never with a numeric one. JUCE
  // has a createDefaultSMPLMetadata() carrying "MidiUnityNote" = "60", and a
  // reader that asks for a default of 60 cannot tell a file that declares
  // middle C from one that declares nothing -- which would retune an entire
  // organ to a note none of its pipes claimed.
  const auto& meta = reader.metadataValues;
  const juce::String unity = meta.getValue("MidiUnityNote", "");
  if (unity.isEmpty()) return;
  const int note = unity.getIntValue();
  if (note < 0 || note > 127) return;

  // The fraction is the pipe's own detuning and is worth keeping: across
  // Friesach's Principal 8 it runs 2 to 9 cents and differs pipe by pipe. It
  // is an unsigned 32-bit fraction OF A SEMITONE, so it is read as a 64-bit
  // value -- .getIntValue() would overflow on anything above half a semitone
  // and come back negative.
  const juce::String fracStr = meta.getValue("MidiPitchFraction", "");
  double frac = 0.0;
  if (fracStr.isNotEmpty()) {
    const double raw = static_cast<double>(fracStr.getLargeIntValue());
    if (raw > 0.0) frac = raw / 4294967296.0; // 2^32
  }
  out.fileMidiNote = static_cast<double>(note) + frac;
}

namespace {

// Channels, bits and the size of the audio, from a WAV file's headers alone:
// a few small reads per file, no decoding. False when it is not a plain WAV.
struct WavShape {
  int channels = 0;
  int bits = 0;
  double rate = 0.0;
  int64_t dataBytes = 0;
};

// A WavPack file's own account of its length, channels and rate, from the
// first block header. Recognised by its signature: the GrandOrgue demo names
// WavPack files ".wav", so the extension says nothing, and a guessed ratio
// put the demo at a sixth of what it loads (#219).
bool readWavPackShape(const std::filesystem::path& path, WavShape& out) {
  std::ifstream in(path, std::ios::binary);
  unsigned char h[32];
  if (!in || !in.read(reinterpret_cast<char*>(h), 32) || std::memcmp(h, "wvpk", 4) != 0)
    return false;
  auto u32 = [](const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
           static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
  };
  const uint32_t total = u32(h + 12);
  if (total == 0xFFFFFFFFu) return false;  // length not stated
  const int64_t frames = static_cast<int64_t>(total) | (static_cast<int64_t>(h[11]) << 32);
  const uint32_t flags = u32(h + 24);
  static const double rates[] = {6000,  8000,  9600,  11025, 12000, 16000,  22050, 24000,
                                 32000, 44100, 48000, 64000, 88200, 96000, 192000};
  const uint32_t rateIndex = (flags >> 23) & 0xF;
  out.channels = (flags & 4u) != 0 ? 1 : 2;  // MONO_FLAG
  out.bits = static_cast<int>((flags & 3u) + 1) * 8;
  out.rate = rateIndex < 15 ? rates[rateIndex] : 0.0;
  out.dataBytes = frames * out.channels * (out.bits / 8);
  return frames > 0;
}

bool readWavShape(const std::filesystem::path& path, WavShape& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  char riff[12];
  if (!in.read(riff, 12) || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0)
    return false;
  auto u32 = [](const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
  };
  for (int chunk = 0; chunk < 64; ++chunk) {
    unsigned char head[8];
    if (!in.read(reinterpret_cast<char*>(head), 8)) return false;
    const uint32_t size = u32(head + 4);
    if (std::memcmp(head, "fmt ", 4) == 0) {
      unsigned char fmt[16];
      if (size < 16 || !in.read(reinterpret_cast<char*>(fmt), 16)) return false;
      out.channels = fmt[2] | (fmt[3] << 8);
      out.rate = static_cast<double>(u32(fmt + 4));
      out.bits = fmt[14] | (fmt[15] << 8);
      in.seekg(static_cast<std::streamoff>(size - 16 + (size & 1)), std::ios::cur);
    } else if (std::memcmp(head, "data", 4) == 0) {
      out.dataBytes = size;
      return out.channels > 0 && out.bits > 0;
    } else {
      in.seekg(static_cast<std::streamoff>(size + (size & 1)), std::ios::cur);
    }
  }
  return false;
}

}  // namespace

void SampleLibrary::pruneReleases(OrganModel& model, ReleaseChoice choice) {
  if (choice == ReleaseChoice::All) return;
  for (auto& [rankId, rank] : model.ranks) {
    (void)rankId;
    // A noise effect keeps its releases: they are a key or a drawstop
    // coming back, the half of the action the player hears last (#1161).
    if (rank.noiseEffect) continue;
    for (auto& pipe : rank.pipes)
      for (auto& layer : pipe.layers) {
        auto& rel = layer.releases;
        if (choice == ReleaseChoice::None || rel.empty()) {
          if (!rel.empty()) layer.releasesLeftOut = true;
          rel.clear();
          continue;
        }
        // The longest is the one written for a held note, with the most of the
        // room in it; the shortest, for a short one.
        int64_t keep = rel.front().holdTimeMsHigh;
        for (const auto& r : rel)
          keep = choice == ReleaseChoice::Longest ? std::max(keep, r.holdTimeMsHigh)
                                                  : std::min(keep, r.holdTimeMsHigh);
        rel.erase(std::remove_if(rel.begin(), rel.end(),
                                 [keep](const ReleaseSample& r) { return r.holdTimeMsHigh != keep; }),
                  rel.end());
        for (auto& r : rel) r.holdTimeMsHigh = INT32_MAX;
      }
  }
}

std::vector<SampleLibrary::ShapeJob> SampleLibrary::shapeJobs(
    const OrganModel& model, const std::string& organRootDir, const OrganArchive* archive,
    const SparseSamples* wanted) const {
  // Which samples the pipework plays, and which of them only as releases --
  // the same two lists loadAll() builds, for the same reasons.
  std::unordered_set<Id> attacks, releases;
  if (wanted != nullptr) {
    attacks = wanted->attacks;
    releases = wanted->releases;
  } else {
    for (const auto& [rankId, rank] : model.ranks) {
      (void)rankId;
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers) {
          for (const auto& a : layer.attacks)
            if (a.sample.sampleId != 0) attacks.insert(a.sample.sampleId);
          for (const auto& r : layer.releases)
            if (r.sample.sampleId != 0) releases.insert(r.sample.sampleId);
        }
    }
  }
  // The release choices that keep each release, the way pruneReleases picks
  // them: per layer, the release for its longest or its shortest hold.
  std::unordered_map<Id, uint8_t> keptBy;
  for (const auto& [rankId, rank] : model.ranks) {
    (void)rankId;
    for (const auto& pipe : rank.pipes)
      for (const auto& layer : pipe.layers) {
        if (layer.releases.empty()) continue;
        if (rank.noiseEffect) {
          for (const auto& r : layer.releases)
            if (r.sample.sampleId != 0) keptBy[r.sample.sampleId] |= kKeptAlways;
          continue;
        }
        int64_t longest = layer.releases.front().holdTimeMsHigh, shortest = longest;
        for (const auto& r : layer.releases) {
          longest = std::max<int64_t>(longest, r.holdTimeMsHigh);
          shortest = std::min<int64_t>(shortest, r.holdTimeMsHigh);
        }
        for (const auto& r : layer.releases) {
          if (r.sample.sampleId == 0) continue;
          auto& kept = keptBy[r.sample.sampleId];
          if (r.holdTimeMsHigh == longest) kept |= kKeptByLongest;
          if (r.holdTimeMsHigh == shortest) kept |= kKeptByShortest;
        }
      }
  }
  std::vector<ShapeJob> jobs;
  jobs.reserve(attacks.size() + releases.size());
  auto add = [&](Id id, bool releaseOnly) {
    const auto it = model.samples.find(id);
    if (it == model.samples.end()) return;
    const SampleRef& ref = it->second;
    ShapeJob job;
    job.sampleId = id;
    job.releaseOnly = releaseOnly;
    if (releaseOnly) {
      const auto kept = keptBy.find(id);
      job.keptBy = kept == keptBy.end() ? 0 : kept->second;
    }
    const auto path = resolvePath(rootFor(organRootDir, ref.installationPackageId), ref.fileName, ref.installationPackageId);
    std::string ext = mp::utf8Of(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    job.wavpack = ext == ".wv";
    job.path = mp::utf8Of(path);
    if (archive != nullptr) {
      if (const auto* e = archive->find(archiveKey(ref.fileName, ref.installationPackageId)))
        job.packageBytes = e->size;
    }
    jobs.push_back(std::move(job));
  };
  for (Id id : attacks) add(id, false);
  for (Id id : releases)
    if (attacks.count(id) == 0) add(id, true);
  // The samples that share a file, as loadAll() finds them.
  std::unordered_map<std::string, Id> firstOf;
  for (auto& job : jobs)
    job.readAs = firstOf.emplace((job.releaseOnly ? "r|" : "a|") + job.path + statedLoopsKey(model, job.sampleId), job.sampleId)
                     .first->second;
  return jobs;
}

SampleLibrary::SampleShape SampleLibrary::readShape(const ShapeJob& job) {
  SampleShape shape;
  shape.releaseOnly = job.releaseOnly;
  shape.keptBy = job.keptBy;
  shape.readAs = job.readAs != 0 ? job.readAs : job.sampleId;
  WavShape wav;
  // Found as the loader finds it, ignoring case in every folder (#591).
  const std::filesystem::path path = resolveIgnoringCase(mp::pathOf(job.path));
  std::error_code ec;
  int64_t fileBytes = job.packageBytes;
  shape.fromPackage = true;
  if (std::filesystem::exists(path, ec)) {
    shape.fromPackage = false;
    if (readWavPackShape(path, wav) || (!job.wavpack && readWavShape(path, wav))) {
      shape.channels = wav.channels;
      shape.rate = wav.rate;
      shape.bits = wav.bits;
      shape.frames = wav.dataBytes / std::max(1, wav.channels * wav.bits / 8);
      return shape;
    }
    fileBytes = static_cast<int64_t>(std::filesystem::file_size(path, ec));
  }
  if (fileBytes <= 0) return shape;  // missing: nothing will be loaded for it
  // No header to go on: 24-bit stereo, and a WavPack file about 55% of that.
  const double pcmBytes = job.wavpack ? static_cast<double>(fileBytes) / 0.55
                                      : static_cast<double>(fileBytes);
  shape.channels = 2;
  shape.frames = static_cast<int64_t>(pcmBytes / 6.0);
  return shape;
}

std::unordered_set<Id> SampleLibrary::monoSamplesOf(const OrganModel& model, const std::set<Id>& ranks) {
  std::unordered_set<Id> mono;
  if (ranks.empty()) return mono;
  const auto eachSample = [&model](bool wanted, const std::set<Id>& of, const auto& take) {
    for (const auto& [rankId, rank] : model.ranks) {
      if ((of.count(rankId) != 0) != wanted) continue;
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers) {
          for (const auto& a : layer.attacks) take(a.sample.sampleId);
          for (const auto& rel : layer.releases) take(rel.sample.sampleId);
        }
    }
  };
  // By the file, as loadAll() reads them: one buffer serves every sample
  // that names it.
  const auto fileOf = [&model](Id id) {
    const auto it = model.samples.find(id);
    if (it == model.samples.end() || it->second.fileName.empty()) return "#" + std::to_string(id);
    return std::to_string(it->second.installationPackageId) + "|" + it->second.fileName;
  };
  std::unordered_set<std::string> stereo;
  eachSample(false, ranks, [&](Id id) { stereo.insert(fileOf(id)); });
  eachSample(true, ranks, [&](Id id) {
    if (id != 0 && stereo.count(fileOf(id)) == 0) mono.insert(id);
  });
  return mono;
}

int64_t SampleLibrary::residentBytes(const SampleShape& shape, bool mono) const {
  mono = mono || loadMono_;
  if (shape.frames <= 0 || shape.channels <= 0) return 0;
  // A release the release choice leaves out is never read (#591).
  if (shape.releaseOnly && (shape.keptBy & kKeptAlways) == 0) {
    const ReleaseChoice kept = releasesLoaded();
    if (kept == ReleaseChoice::None) return 0;
    if (kept == ReleaseChoice::Longest && (shape.keptBy & kKeptByLongest) == 0) return 0;
    if (kept == ReleaseChoice::Shortest && (shape.keptBy & kKeptByShortest) == 0) return 0;
  }
  // Twenty bits is two and a half bytes a sample, so the count is not a whole
  // number of bytes.
  double storeBytes = storage_ == SampleStorage::Int16   ? 2.0
                      : storage_ == SampleStorage::Int24 ? 3.0
                      : storage_ == SampleStorage::Int20 ? 2.5
                                                         : 4.0;
  // A 16-bit file read at 24 or 20 bits is held at 16 (narrowSampleBuffer,
  // holdsSixteenBits), in mono and at another rate too.
  if ((storage_ == SampleStorage::Int24 || storage_ == SampleStorage::Int20) &&
      shape.bits > 0 && shape.bits <= 16)
    storeBytes = 2.0;
  // Coded, a sample takes a third to a half of its plain size, light a
  // little more, high and max less: the upper end is the estimate, so a set
  // that fits by it fits. Ultra light keeps whole and half bytes: about
  // two thirds, with its upper end here.
  if (codeSamples_ && (storage_ == SampleStorage::Int16 || storage_ == SampleStorage::Int24 ||
                       (storage_ == SampleStorage::Int20 && storeBytes == 2.0)))
    storeBytes *= codeLevel_ == mp::SplitRiceLevel::UltraLight   ? 0.8
                  : codeLevel_ == mp::SplitRiceLevel::Light      ? 0.6
                                                                 : 0.5;
  int64_t frames = shape.frames;
  const bool shortOnes = shortReleases_ && (shape.keptBy & kKeptAlways) == 0;
  // The rate it is held at. Retuned at load, a file held whole takes the
  // device's, so a 96 kHz organ on a 48 kHz device takes half its frames. A
  // release streamed from its file keeps the file's.
  const bool cut = shape.releaseOnly && (releaseMaxMs_ > 0 || shortOnes);
  const bool streamed = !cut && shape.releaseOnly && streamReleases_ && !shape.fromPackage;
  double rate = shape.rate > 0.0 ? shape.rate : 48000.0;
  if (loadRate_ > 0.0) rate = loadRate_;
  else if (shape.rate > 0.0 && !streamed && bakes() && bakeRate_ > 0.0)
    rate = retunedRate(shape.rate, bakeRate_, bakeHalfRate_);
  if (shape.rate > 0.0) frames = static_cast<int64_t>(static_cast<double>(frames) * rate / shape.rate);
  if (cut) {
    const int most = !shortOnes ? releaseMaxMs_ : releaseMaxMs_ > 0 ? std::min(releaseMaxMs_, kShortReleaseMs) : kShortReleaseMs;
    frames = std::min(frames, static_cast<int64_t>(most * rate / 1000.0));
  } else if (streamed) {
    frames = std::min(frames, streamHeadFor(frames));
  }
  const int channels = mono ? 1 : shape.channels;
  return static_cast<int64_t>(
      std::llround(static_cast<double>(frames) * static_cast<double>(channels) * storeBytes));
}

bool SampleLibrary::rankShipped(const Rank& rank, const OrganModel& model, const std::string& organRootDir) const {
  // Held already: read at this load, or from a sample cache, which opens the
  // organ when its installation files are gone.
  const Store* held = live_.load(std::memory_order_acquire);
  bool named = false;
  for (const auto& pipe : rank.pipes)
    for (const auto& layer : pipe.layers)
      for (const auto& a : layer.attacks) {
        const auto it = model.samples.find(a.sample.sampleId);
        if (it == model.samples.end() || it->second.fileName.empty()) continue;
        const SampleRef& ref = it->second;
        named = true;
        if (held != nullptr && held->count(a.sample.sampleId) != 0) return true;
        // The format's standard components are generated when they are missing.
        if (ref.installationPackageId == 1) return true;
        std::error_code ec;
        if (std::filesystem::exists(resolveIgnoringCase(resolvePath(rootFor(organRootDir, ref.installationPackageId),
                                                                    ref.fileName, ref.installationPackageId)),
                                    ec))
          return true;
        if (archive_ != nullptr &&
            archive_->find(archiveKey(ref.fileName, ref.installationPackageId)) != nullptr)
          return true;
      }
  return !named;
}

std::string SampleLibrary::archiveKey(const std::string& fileName, Id installationPackageId) const {
  // A package lists its files by their plain paths, and a definition may name
  // them "./Principal/036-C.wav": a disk opens both.
  return mp::utf8Of((mp::pathOf(archivePrefix_) / resolvePath("", fileName, installationPackageId)).lexically_normal());
}

bool SampleLibrary::samplePresent(Id sampleId, const OrganModel& model,
                                   const std::string& organRootDir) const {
  const auto it = model.samples.find(sampleId);
  if (it == model.samples.end()) return false;
  const SampleRef& ref = it->second;
  if (ref.fileName.empty()) return false;
  // An encrypted file is never decoded, and a licensed one waits for the
  // player's licence. Neither is there to be read.
  if (ref.encrypted) return false;
  if (ref.licenceRequired && !licenceConfirmed_) return false;
  // Held already: read at this load, or from the sample cache, which opens the
  // organ when its installation files are gone.
  const Store* held = live_.load(std::memory_order_acquire);
  if (held != nullptr && held->count(sampleId) != 0) return true;
  // The format's standard components are generated when they are missing.
  if (ref.installationPackageId == 1) return true;
  std::error_code ec;
  if (std::filesystem::exists(resolveIgnoringCase(resolvePath(rootFor(organRootDir, ref.installationPackageId),
                                                                ref.fileName, ref.installationPackageId)),
                              ec))
    return true;
  if (archive_ != nullptr && archive_->find(archiveKey(ref.fileName, ref.installationPackageId)) != nullptr)
    return true;
  return false;
}

int SampleLibrary::decodingThreads() const { return loadThreads_ > 0 ? loadThreads_ : loadingThreads(); }

// On the threads of a load: a thousand files opened one after another, each
// looked through by a virus scanner, take seconds.
std::vector<Id> SampleLibrary::openEach(const std::vector<Id>& sampleIds, const OrganModel& model,
                                        const std::string& organRootDir, const OrganArchive::Stopped& stopped,
                                        const std::function<void(size_t, juce::AudioFormatReader&)>& each) const {
  std::vector<char> missing(sampleIds.size(), 0);
  inParallel(sampleIds.size(), decodingThreads(), [&](size_t i) {
    if (stopped && stopped()) return;
    const SampleRef& ref = model.samples.at(sampleIds[i]);
    const auto path = resolveIgnoringCase(
        resolvePath(rootFor(organRootDir, ref.installationPackageId), ref.fileName, ref.installationPackageId));
    std::error_code ec;
    missing[i] = std::filesystem::exists(path, ec) ? 0 : 1;
    if (missing[i] != 0) return;
    juce::AudioFormatManager formats;
    registerSampleFormats(formats);
    const std::unique_ptr<juce::AudioFormatReader> reader(
        formats.createReaderFor(juce::File(juce::String::fromUTF8(mp::utf8Of(path).c_str()))));
    if (reader != nullptr) each(i, *reader);
  });
  std::vector<Id> out;
  for (size_t i = 0; i < missing.size(); ++i)
    if (missing[i] != 0) out.push_back(sampleIds[i]);
  return out;
}

std::unordered_map<Id, double> SampleLibrary::readFileMidiNotes(const std::vector<Id>& sampleIds,
                                                               const OrganModel& model,
                                                               const std::string& organRootDir, size_t packed,
                                                               const OrganArchive::Stopped& stopped) const {
  std::unordered_map<Id, double> out;
  const auto take = [&out](Id id, double note) {
    if (note >= 0.0) out.emplace(id, note);
  };
  const auto noteOf = [](const juce::AudioFormatReader& reader) {
    SampleBuffer note;
    readFileMidiNote(reader, note);
    return note.fileMidiNote;
  };
  const auto cached = notesInCache(model, organRootDir);
  std::vector<Id> ask;
  for (const Id id : sampleIds) {
    const auto it = model.samples.find(id);
    if (it == model.samples.end()) continue;
    const SampleRef& ref = it->second;
    if (ref.fileName.empty() || ref.encrypted || isEncrypted(ref.fileName)) continue;
    // With no package a cached sample is its file's, but for the format's
    // standard components: one that is missing is generated.
    const auto known = cached.find(id);
    if (known != cached.end() && archive_ == nullptr && ref.installationPackageId != 1) take(id, known->second);
    else ask.push_back(id);
  }
  std::vector<double> notes(ask.size(), -1.0);
  const auto missing = openEach(ask, model, organRootDir, stopped,
                                [&](size_t i, juce::AudioFormatReader& reader) { notes[i] = noteOf(reader); });
  for (size_t i = 0; i < ask.size(); ++i) take(ask[i], notes[i]);
  if (packed == 0 || archive_ == nullptr) return out;
  std::vector<std::pair<std::string, Id>> inPackage;
  for (const Id id : missing) {
    const SampleRef& ref = model.samples.at(id);
    const auto rel = archiveKey(ref.fileName, ref.installationPackageId);
    if (archive_->find(rel) != nullptr) inPackage.emplace_back(OrganArchive::key(rel), id);
  }
  if (inPackage.empty()) return out;

  // In one order on every system, and spread over the whole organ.
  std::sort(inPackage.begin(), inPackage.end());
  std::unordered_map<std::string, Id> chosen;
  const size_t count = std::min(packed, inPackage.size());
  for (size_t i = 0; i < count; ++i) chosen.insert(inPackage[i * inPackage.size() / count]);
  juce::AudioFormatManager formats;
  registerSampleFormats(formats);
  std::vector<std::unordered_set<std::string>> perArchive(archive_->archives().size());
  for (const auto& [key, id] : chosen)
    if (const auto known = cached.find(id); known != cached.end()) take(id, known->second);
    else if (const auto* e = archive_->find(key)) perArchive[e->archive].insert(key);
  for (size_t a = 0; a < perArchive.size(); ++a) {
    if (perArchive[a].empty()) continue;
    if (stopped && stopped()) break;
    std::string error;
    try {
      archive_->read(a, perArchive[a], [&](const std::string& key, std::vector<char>&& bytes) {
        const auto it = chosen.find(key);
        if (it == chosen.end()) return true;
        const juce::MemoryBlock block(bytes.data(), bytes.size());
        const std::unique_ptr<juce::AudioFormatReader> reader(
            formats.createReaderFor(std::make_unique<juce::MemoryInputStream>(block, false)));
        if (reader != nullptr) take(it->second, noteOf(*reader));
        return true;
      }, error, stopped);
    } catch (const std::bad_alloc&) {
    }
  }
  return out;
}

std::unordered_map<Id, SampleLibrary::WaveformFile> SampleLibrary::readWaveformFiles(
    const std::vector<Id>& sampleIds, const OrganModel& model, const std::string& organRootDir,
    const OrganArchive::Stopped& stopped) const {
  // One file's channels and loop, from a reader. A file with no loop has no
  // cycle to repeat and is left out. The longest loop the file declares, read
  // as it stands: a waveform is no sound, and the cue a sample's release
  // starts at means nothing in it. Lemmer's files mark a cue inside their
  // loop, which usableLoops() rightly drops for a sound.
  const auto take = [](juce::AudioFormatReader& reader, WaveformFile& file) {
    if (reader.lengthInSamples <= 0 || reader.numChannels < 1) return;
    if (reader.lengthInSamples > (int64_t(1) << 24)) return;
    int64_t start = -1, end = -1;
    const auto& md = reader.metadataValues;
    const int declared = juce::jmin(64, md.getValue("NumSampleLoops", "0").getIntValue());
    for (int i = 0; i < declared; ++i) {
      const juce::String prefix = "Loop" + juce::String(i);
      const int64_t s = md.getValue(prefix + "Start", "-1").getLargeIntValue();
      const int64_t e = md.getValue(prefix + "End", "-1").getLargeIntValue() + 1; // dwEnd is inclusive
      if (s < 0 || e <= s || e > reader.lengthInSamples) continue;
      if (start < 0 || e - s > end - start) {
        start = s;
        end = e;
      }
    }
    if (start < 0 || end <= start) return;
    const int frames = static_cast<int>(reader.lengthInSamples);
    const int channels = juce::jmin(2, static_cast<int>(reader.numChannels));
    juce::AudioBuffer<float> buffer(channels, frames);
    if (!reader.read(&buffer, 0, frames, 0, true, channels > 1)) return;
    file.ch0.assign(buffer.getReadPointer(0), buffer.getReadPointer(0) + frames);
    if (channels > 1) file.ch1.assign(buffer.getReadPointer(1), buffer.getReadPointer(1) + frames);
    file.loopStart = start;
    file.loopEnd = end;
  };

  std::vector<Id> ask;
  std::unordered_set<Id> seen;
  for (const Id id : sampleIds) {
    const auto it = model.samples.find(id);
    if (it == model.samples.end() || !seen.insert(id).second) continue;
    const SampleRef& ref = it->second;
    if (ref.fileName.empty() || ref.encrypted || isEncrypted(ref.fileName)) continue;
    if (ref.licenceRequired && !licenceConfirmed_) continue;
    ask.push_back(id);
  }
  std::vector<WaveformFile> files(ask.size());
  const auto missing = openEach(ask, model, organRootDir, stopped,
                                [&](size_t i, juce::AudioFormatReader& reader) { take(reader, files[i]); });
  std::unordered_map<Id, WaveformFile> out;
  for (size_t i = 0; i < ask.size(); ++i)
    if (files[i].loopEnd > 0) out.emplace(ask[i], std::move(files[i]));
  if (archive_ == nullptr) return out;
  std::unordered_map<std::string, std::vector<Id>> fromArchive;
  for (const Id id : missing) {
    const SampleRef& ref = model.samples.at(id);
    const auto rel = archiveKey(ref.fileName, ref.installationPackageId);
    if (archive_->find(rel) != nullptr) fromArchive[OrganArchive::key(rel)].push_back(id);
  }
  if (fromArchive.empty()) return out;

  juce::AudioFormatManager formats;
  registerSampleFormats(formats);
  std::vector<std::unordered_set<std::string>> perArchive(archive_->archives().size());
  for (const auto& [key, ids] : fromArchive)
    if (const auto* e = archive_->find(key)) perArchive[e->archive].insert(key);
  for (size_t a = 0; a < perArchive.size(); ++a) {
    if (perArchive[a].empty()) continue;
    if (stopped && stopped()) break;
    std::string error;
    try {
      archive_->read(a, perArchive[a], [&](const std::string& key, std::vector<char>&& bytes) {
        const auto ids = fromArchive.find(key);
        if (ids == fromArchive.end()) return true;
        const juce::MemoryBlock block(bytes.data(), bytes.size());
        const std::unique_ptr<juce::AudioFormatReader> reader(
            formats.createReaderFor(std::make_unique<juce::MemoryInputStream>(block, false)));
        WaveformFile file;
        if (reader != nullptr) take(*reader, file);
        if (file.loopEnd > 0)
          for (const Id id : ids->second) out.emplace(id, file);
        return true;
      }, error, stopped);
    } catch (const std::bad_alloc&) {
    }
  }
  return out;
}

SampleLoadReport SampleLibrary::loadAll(const OrganModel& model,
                                        const std::string& organRootDir,
                                        int64_t maxFramesPerSample,
                                        LoopSelection loopSelection,
                                        LoadProgress* progress,
                                        const std::unordered_set<Id>* onlyRanks) {
  auto rankWanted = [onlyRanks](Id rankId) {
    return onlyRanks == nullptr || onlyRanks->count(rankId) != 0;
  };
  SampleLoadReport report;
  // An organ defined in GrandOrgue's format: the import writes where it
  // finds each rank, and nothing else does.
  grandOrgueLoops_ = !model.grandOrgueRanks.empty();
  loopsStamp_ = statedLoopsStamp(model);
  {
    std::set<Id> ranks = monoRanks_;
    ranks.insert(moreMonoRanks_.begin(), moreMonoRanks_.end());
    monoSamples_ = loadMono_ ? std::unordered_set<Id>{} : monoSamplesOf(model, ranks);
  }
  shortSamples_ = shortReleases_ ? shortReleaseSamplesOf(model) : std::unordered_set<Id>{};
  // Short releases have their own end for every stop, 2 s at most.
  struckSamples_ = releaseMaxMs_ > 0 && !shortReleases_ ? struckReleasesOf(model, organRootDir) : std::unordered_set<Id>{};
  const auto once = maxFramesPerSample > 0 ? attacksPlayedOnce(model) : std::unordered_set<Id>{};
  // The previous load's cache, if it is still being written, is stopped and
  // left unwritten: a write while playing runs only in silence and at the
  // lowest priority, so waiting for it held this load for minutes, or for
  // ever on an organ whose noises sound throughout, and Cancel could not
  // end the wait (#1139). That organ's next load writes it again.
  finishFill(true);
  fill_.store(nullptr, std::memory_order_release);
  finishCacheWrite(true);
  cacheRead_ = 0;
  cacheWritten_ = 0;
  cacheTotal_ = 0;
  cacheDone_ = 0;
  cacheFailure_ = CacheFailure::None;

  // A cache of a previous load of this organ, at these settings, is the whole
  // of the work below already done. Reading it is sequential; doing it again
  // is twelve thousand file opens and a decode each.
  size_t licensedLeftOut = 0;
  if (!licenceConfirmed_)
    for (const auto& [id, ref] : model.samples)
      if (ref.licenceRequired) ++licensedLeftOut;
  // The sample files as they stand: a file replaced, cut or touched since a
  // cache was written makes that cache another load's.
  samplesStamp_.clear();
  if (cacheMode_ != CacheMode::Off && !cacheDir_.empty() && !standIns_) {
    const auto stampStart = std::chrono::steady_clock::now();
    samplesStamp_ = sampleFilesStamp(model, organRootDir);
    juce::Logger::writeToLog(
        "cache: " + juce::String(samplesStamp_.substr(0, samplesStamp_.find('-'))) + " sample files checked in " +
        juce::String(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stampStart).count(), 1) +
        " ms");
  }
  const std::string fingerprint =
      cacheFingerprint(onlyRanks, maxFramesPerSample, loopSelection, licensedLeftOut);
  // A cache whose samples are the same with the device at 48 and at 96 kHz
  // says so, and serves at both (#1896).
  const std::string forBoth = bakes() && bakeHalfRate_ && bakeRate_ > 0.0
                                  ? cacheFingerprint(onlyRanks, maxFramesPerSample, loopSelection, licensedLeftOut, true)
                                  : std::string();
  servesBothRates_.store(!forBoth.empty());
  const auto writtenAs = [&]() -> const std::string& { return servesBothRates_.load() ? forBoth : fingerprint; };
  // A struck stop plays on past its file's loop. A cache from before that was
  // known can hold the loop's fade there, written into the frames
  // (SampleBuffer::loopFadeBaked): a bell swells in it and jumps behind it.
  // Those samples, a few of any organ, are read from their files again. Says
  // how many; one that cannot be read stays as the cache has it, and so does
  // all of an organ played straight from its package.
  const auto mendStruck = [&](Store& from) -> size_t {
    if (!loopFadeMs_ || archive_ != nullptr) return 0;
    std::unordered_map<const SampleBuffer*, std::vector<Id>> faded;  // with the samples that share each
    for (const auto& [rankId, rank] : model.ranks) {
      (void)rankId;
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers) {
          if (!layer.struck()) continue;
          for (const auto& a : layer.attacks) {
            const auto it = from.find(a.sample.sampleId);
            if (it != from.end() && it->second->loopFadeBaked > 0 && loopFadeMs_(it->first) <= 0.0)
              faded[it->second.get()].push_back(it->first);
          }
        }
    }
    std::vector<std::pair<std::vector<Id>, std::shared_ptr<SampleBuffer>>> again;
    again.reserve(faded.size());
    for (auto& [buffer, ids] : faded) again.emplace_back(std::move(ids), nullptr);
    inParallel(again.size(), decodingThreads(), [&](size_t i) {
      try {
        const Id id = again[i].first.front();
        const SampleRef& ref = model.samples.at(id);
        const auto path = resolveIgnoringCase(
            resolvePath(rootFor(organRootDir, ref.installationPackageId), ref.fileName, ref.installationPackageId));
        LoadRoom room(codeSamples_);
        const std::unique_ptr<juce::AudioFormatReader> reader(
            room.formats.createReaderFor(juce::File(juce::String::fromUTF8(mp::utf8Of(path).c_str()))));
        auto buffer = std::make_shared<SampleBuffer>();
        Bake bakeOne;
        if (reader == nullptr ||
            !readInto(*reader, room, *buffer, 0, loopSelection, storage_, heldMono(id), loadRate_, false, releaseMaxMs_,
                      grandOrgueLoops_, bakeFor(id, bakeOne), shortSamples_.count(id) != 0, 0.0, false,
                      struckSamples_.count(id) != 0))
          return;
        narrowSampleBuffer(*buffer);
        if (room.codes) codeSampleBuffer(*buffer, codingLevel(), codeLossy_, &room.code);
        again[i].second = std::move(buffer);
      } catch (const std::exception&) {
      }
    });
    size_t mended = 0;
    for (const auto& [ids, buffer] : again) {
      if (buffer == nullptr) continue;
      ++mended;
      for (const Id id : ids) from[id] = buffer;
    }
    if (mended > 0)
      juce::Logger::writeToLog("cache: " + juce::String(static_cast<int>(mended)) +
                               " sample(s) of struck stops read from their files, without their loop's fade");
    return mended;
  };
  if (cacheMode_ != CacheMode::Off && !cacheDir_.empty() && !standIns_) {
    auto cached = std::make_shared<Store>();
    // A cache that throws as it is read -- damaged, or more than memory
    // allows -- is passed over, and the samples are read from their files.
    bool fromCache = false, recoded = false;
    std::string why;
    try {
      const auto earlier = [&] {
        const std::string tag = "|n" + samplesStamp_;
        std::string e = fingerprint;
        if (const auto at = e.find(tag); !samplesStamp_.empty() && at != std::string::npos)
          e.replace(at, tag.size(), "|f" + sampleFilesStamp(model, organRootDir, false));
        return e;
      };
      const bool filesAway = archive_ == nullptr && samplesStamp_.rfind("0-", 0) == 0;
      fromCache = readCache(*cached, fingerprint, progress, &why, earlier, filesAway, &recoded, forBoth);
      if (fromCache && filesAway)
        juce::Logger::writeToLog("cache: the organ's sample files are not there; it plays from its cache");
      // Said in the log: a cache passed over looks, from outside, like a cache
      // that does not work.
      if (!fromCache && !(progress != nullptr && progress->isCancelled()))
      {
        const std::string reason = why.empty() ? cachePath() + " is damaged or cut short" : why;
        juce::Logger::writeToLog("cache: not read: " + juce::String::fromUTF8(reason.c_str()) +
                                 "; the samples are read from their files");
        noteCacheEvent("not read: " + reason);
      }
    } catch (const std::bad_alloc&) {
      cached->clear();
      juce::Logger::writeToLog("cache: the system refused memory reading it back");
    } catch (...) {
      cached->clear();
      juce::Logger::writeToLog("cache: damaged, read from the samples instead");
    }
    if (fromCache && !cached->empty()) {
      if (streamReleases_ && archive_ == nullptr) findTails(*cached, model, organRootDir);
      const size_t mended = mendStruck(*cached);
      // Most of a cache read again is written again, once it is all in.
      const bool rewrite = recoded || (4 * mended > cached->size() && fill_.load(std::memory_order_acquire) == nullptr);
      // A cache is written only for a whole organ: every sample asked for
      // is in it.
      report.loaded = static_cast<int>(cached->size());
      report.wanted = report.loaded;
      std::shared_ptr<const Store> written = cached;
      publish(std::move(cached));
      if (progress != nullptr) {
        progress->total.store(report.loaded, std::memory_order_release);
        progress->done.store(report.loaded, std::memory_order_release);
      }
      // What is written beside the reading has those as the old cache had.
      if (!endBeside(recoded && mended == 0 ? written : nullptr, writtenAs()) && rewrite)
        startCacheWrite(std::move(written), writtenAs());
      return report;
    }
    endBeside(nullptr, {});
    // Over the ceiling on the cache's own size: stopped before reading it.
    if (progress != nullptr && progress->overBudget.load(std::memory_order_acquire))
      return report;
    // Cancelled part way through the cache: nothing more to read.
    if (progress != nullptr && progress->isCancelled()) return report;
    // From here on the files say it, one by one.
    servesBothRates_.store(!forBoth.empty());
  }

  // Only what the pipework can actually play. A Sample row for a rank with no
  // pipes is unreachable, and on a demo set that is most of them.
  std::vector<Id> wanted;
  wanted.reserve(model.samples.size());
  // Which of them are RELEASES, because those are the ones worth streaming: a
  // release runs for seconds, is played once from the start, and never loops.
  // An attack cannot be treated the same way — its sustain loop has to be
  // resident or the note does not sustain, and the loop is most of the file.
  std::unordered_set<Id> releaseIds;
  {
    std::unordered_set<Id> seen;
    for (const auto& [rankId, rank] : model.ranks) {
      if (!rankWanted(rankId)) continue;
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers) {
          for (const auto& a : layer.attacks)
            if (a.sample.sampleId != 0 && seen.insert(a.sample.sampleId).second)
              wanted.push_back(a.sample.sampleId);
          for (const auto& r : layer.releases)
            if (r.sample.sampleId != 0) {
              // A sample used as BOTH is not streamed: the attack use needs it
              // resident, and one buffer serves both.
              releaseIds.insert(r.sample.sampleId);
              if (seen.insert(r.sample.sampleId).second)
                wanted.push_back(r.sample.sampleId);
            }
        }
    }
    for (const auto& [rankId, rank] : model.ranks) {
      if (!rankWanted(rankId)) continue;
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers)
          for (const auto& a : layer.attacks) releaseIds.erase(a.sample.sampleId);
    }
    // A model with no pipework at all (a CODM shell, or a test) still has a
    // Sample table worth honouring; falling back keeps that case working.
    // Not when the caller named ranks: a filter that matches nothing means
    // nothing, not the whole organ.
    if (wanted.empty() && onlyRanks == nullptr)
      for (const auto& [id, ref] : model.samples) {
        (void)ref;
        wanted.push_back(id);
      }
  }

  // A file several samples name is read once, and they share it (#639). A
  // GrandOrgue rank whose keys all play one file -- a drum, a bell -- names
  // it once per pipe, each at that pipe's pitch, and every copy was the same
  // decoded audio: Barton's traps took 61 copies of each of their files. The
  // pitch is in the model, never in the buffer, so one buffer serves them all
  // when they are read the same way.
  const size_t samplesWanted = wanted.size();
  std::unordered_map<Id, std::vector<Id>> sharers;  // the sample read -> the others
  {
    std::unordered_map<std::string, Id> firstOf;
    std::vector<Id> distinct;
    distinct.reserve(wanted.size());
    for (Id id : wanted) {
      const auto it = model.samples.find(id);
      if (it == model.samples.end() || it->second.fileName.empty()) {
        distinct.push_back(id);
        continue;
      }
      const SampleRef& ref = it->second;
      const std::string key = std::to_string(ref.installationPackageId) + "|" +
                              (releaseIds.count(id) != 0 ? "r|" : "a|") + (ref.licenceRequired ? "l|" : "-|") +
                              (ref.encrypted ? "e|" : "-|") + ref.fileName + statedLoopsKey(model, id);
      const auto [first, isNew] = firstOf.emplace(key, id);
      if (isNew)
        distinct.push_back(id);
      else
        sharers[first->second].push_back(id);
    }
    wanted = std::move(distinct);
  }
  // How many samples one read stands for, for the counts in the report.
  auto readsFor = [&sharers](Id id) {
    const auto it = sharers.find(id);
    return 1 + (it == sharers.end() ? 0 : static_cast<int>(it->second.size()));
  };

  auto next = std::make_shared<Store>();
  next->reserve(samplesWanted);

  // Stand-ins (setStandIns): every sample a short silent recording, one
  // buffer shared by all, looped for an attack and not for a release. The
  // voices start, sustain and stop as they would, and nothing is read: a
  // network trace of a large set needs the pipe events, not gigabytes of
  // audio.
  if (standIns_) {
    auto silent = [](bool looped) {
      auto b = std::make_shared<SampleBuffer>();
      b->pcm16.assign(512, 0);
      b->numFrames = 512;
      if (looped) {
        b->loopStart = 64;
        b->loopEnd = 448;
      }
      return b;
    };
    const auto attack = silent(true), release = silent(false);
    for (Id id : wanted) {
      const auto& buffer = releaseIds.count(id) != 0 ? release : attack;
      (*next)[id] = buffer;
      if (const auto it = sharers.find(id); it != sharers.end())
        for (Id other : it->second) (*next)[other] = buffer;
    }
    report.wanted = static_cast<int>(samplesWanted);
    report.loaded = static_cast<int>(samplesWanted);
    publish(std::move(next));
    return report;
  }

  // Decoding is I/O bound, and on a network or 9p-backed path overwhelmingly
  // so, which is why this uses more threads than cores by default.
  const int threads = decodingThreads();

  std::mutex resultMutex;
  std::atomic<size_t> cursor{0};
  // Samples not on disk that the organ's archives hold: key -> sample ids.
  std::unordered_map<std::string, std::vector<Id>> fromArchive;

  // Kept, with the samples that share its file (resultMutex held).
  //
  // Files that come faster than a hard disk gives them leave their disk time
  // to write the cache as well: it is written beside the load from then on,
  // and the player waits for the longer of the two instead of for both. From
  // a hard disk, one after the other is as quick.
  int besideReads = 0;  // of the samples read, how many; -1: asked already
  int64_t besideBytes = 0;
  const auto readFrom = std::chrono::steady_clock::now();
  auto store = [&](Id id, std::shared_ptr<SampleBuffer> buffer) {
    if (beside_ != nullptr) beside_->add(id, buffer);
    if (const auto it = sharers.find(id); it != sharers.end())
      for (Id other : it->second) {
        if (beside_ != nullptr) beside_->add(other, buffer);
        (*next)[other] = buffer;
      }
    besideBytes += buffer->residentBytes();
    (*next)[id] = std::move(buffer);
    report.loaded += readsFor(id);
    if (besideReads < 0 || ++besideReads < cachePace_.besideAfter) return;
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - readFrom).count();
    const int64_t whole = besideBytes / besideReads * static_cast<int64_t>(wanted.size());
    besideReads = -1;
    if (cacheMode_ != CacheMode::Off && !cacheDir_.empty() && report.failed == 0 &&
        static_cast<double>(besideBytes) >= cachePace_.besideRate * seconds)
      startBeside(*next, whole, writtenAs(), progress);
  };

  report.wanted = static_cast<int>(samplesWanted);
  if (progress != nullptr)
    progress->beginPhase(LoadProgress::Phase::LoadingSamples,
                         static_cast<int>(wanted.size()));

  // The file a sample is read from. False, and counted in the report, for one
  // that cannot be read from the disk.
  auto locate = [&](Id id, const SampleRef& ref, std::filesystem::path& path) {
    if (ref.encrypted || isEncrypted(ref.fileName)) {
      // ADR-003: detected and reported, never decoded.
      std::lock_guard<std::mutex> lock(resultMutex);
      report.encrypted += readsFor(id);
      return false;
    }
    if (ref.licenceRequired && !licenceConfirmed_) {
      // ADR-003: plain files, but the publisher asks for its licence first,
      // and only the player can say they hold it.
      std::lock_guard<std::mutex> lock(resultMutex);
      report.licensed += readsFor(id);
      return false;
    }

    path = resolveIgnoringCase(
        resolvePath(rootFor(organRootDir, ref.installationPackageId), ref.fileName, ref.installationPackageId));
    std::error_code ec;
    // The format's own standard components (package 1) come with the program
    // that plays it and with no sample set, so a set that names them finds
    // them missing, whether the package folder is there or not. Its key,
    // stop and blower noises are made here instead.
    if (ref.installationPackageId == 1 && !std::filesystem::exists(path, ec) &&
        (archive_ == nullptr ||
         archive_->find(archiveKey(ref.fileName, 1)) == nullptr)) {
      const juce::File dir = standardNoiseDir_.empty()
                                 ? mp::dataFolder()
                                       .getChildFile("Standard noises")
                                 : juce::File(standardNoiseDir_);
      const auto made = standardNoiseFor(ref.fileName, dir);
      if (!made.empty()) {
        path = made;
        std::lock_guard<std::mutex> lock(resultMutex);
        ++report.standIns;
      }
    }
    if (!std::filesystem::exists(path, ec)) {
      std::lock_guard<std::mutex> lock(resultMutex);
      if (archive_ != nullptr) {
        const auto rel = archiveKey(ref.fileName, ref.installationPackageId);
        if (archive_->find(rel) != nullptr) {
          fromArchive[OrganArchive::key(rel)].push_back(id);
          return false;
        }
      }
      report.missing += readsFor(id);
      ++report.missingFileCount;
      if (report.missingFiles.size() < 50)
        report.missingFiles.push_back(ref.fileName);
      return false;
    }
    return true;
  };

  // Played while it loads: the files' headers first, then the audio of the
  // first tiers, and the organ opens. Not from a package, which is read from
  // its first byte to its last.
  // With that off, the same way in for an organ the memory may not hold, when
  // the most used samples are to be kept: it opens once the memory is full.
  const auto mayNotFit = [&] {
    if (!loadOrder_.keepMostUsed || progress == nullptr) return false;
    // As large as the files are: compressed in memory they take less, and as
    // 32-bit float a third more than 24-bit ones. A file already compressed,
    // such as WavPack, about doubles.
    int64_t bytes = 0;
    for (const Id id : wanted) {
      const auto it = model.samples.find(id);
      if (it == model.samples.end() || it->second.fileName.empty()) continue;
      const SampleRef& ref = it->second;
      const auto path = resolveIgnoringCase(
          resolvePath(rootFor(organRootDir, ref.installationPackageId), ref.fileName, ref.installationPackageId));
      std::error_code none;
      const auto size = std::filesystem::file_size(path, none);
      if (!none) bytes += static_cast<int64_t>(size) * (hasSuffixInsensitive(ref.fileName, ".wav") ? 1 : 2);
    }
    if (storage_ == SampleStorage::Float32) bytes += bytes / 3;
    const int64_t ceiling = progress->budgetBytes.load(std::memory_order_relaxed);
    return (ceiling > 0 && progress->usedBytes.load(std::memory_order_relaxed) + bytes > ceiling) || !progress->fitsFree(bytes);
  };
  if (archive_ == nullptr && (loadOrder_.playWhileLoading || mayNotFit())) {
    const SampleLoadReport before = report;
    if (openFromFiles(*next, wanted, sharers, releaseIds, model, maxFramesPerSample, loopSelection, threads, locate,
                      report, resultMutex, progress)) {
      // Never of a load cut short: the cache is the whole organ's.
      const bool cut = progress != nullptr && (progress->isCancelled() || progress->overBudget.load());
      const bool keep = cacheMode_ != CacheMode::Off && !cacheDir_.empty() && report.failed == 0 && !cut;
      std::shared_ptr<const Store> written = next;
      publish(std::move(next));
      if (keep) startCacheWrite(std::move(written), writtenAs());
      return report;
    }
    if (progress != nullptr && progress->isCancelled()) return report;
    report = before;
    next = std::make_shared<Store>();
    next->reserve(samplesWanted);
    if (progress != nullptr)
      progress->beginPhase(LoadProgress::Phase::LoadingSamples, static_cast<int>(wanted.size()));
  }

  auto worker = [&]() {
    LoadRoom room(codeSamples_);

    for (;;) {
      // Checked per file rather than per batch: a file is the granularity at
      // which this work can actually stop, and on a slow disk one of them can
      // take a noticeable moment.
      if (progress != nullptr) progress->waitWhileHeld();
      if (progress != nullptr && progress->isCancelled()) return;

      const size_t i = cursor.fetch_add(1, std::memory_order_relaxed);
      if (i >= wanted.size()) return;
      if (progress != nullptr)
        progress->done.store(static_cast<int>(i), std::memory_order_relaxed);

      const auto refIt = model.samples.find(wanted[i]);
      if (refIt == model.samples.end()) continue;
      const SampleRef& ref = refIt->second;
      if (ref.fileName.empty()) continue;

      std::filesystem::path path;
      if (!locate(refIt->first, ref, path)) continue;

      std::unique_ptr<juce::AudioFormatReader> reader(
          room.formats.createReaderFor(juce::File(juce::String::fromUTF8(mp::utf8Of(path).c_str()))));
      auto buffer = std::make_shared<SampleBuffer>();

      // A streamed release keeps only its head resident. The head has to cover
      // the gap between the note-off and the streamer's first fill, which is
      // milliseconds — a second of it is a very large margin.
      //
      // A release that is NOT streamed is read whole, whatever the preload
      // head. The head is for attacks, whose read is extended to their loop;
      // a release in a file of its own has no loop and no marker, so the head
      // simply cut it off, and it stopped dead after the preloaded length
      // (#120: Nancy's separate release files, with "Loop + 1 s"). Streaming
      // is the way to hold less of a release.
      const bool releaseOnly = releaseIds.count(refIt->first) != 0;
      const bool shortOne = shortSamples_.count(refIt->first) != 0;
      const bool stream = streamReleases_ && releaseOnly && releaseMaxMs_ == 0 && !shortOne;
      const int64_t head = stream ? streamHeadFor(reader != nullptr ? static_cast<int64_t>(reader->lengthInSamples) : 0)
                           : releaseOnly || once.count(refIt->first) != 0 ? 0
                                                                          : maxFramesPerSample;
      if (reader != nullptr) stateLoops(loopsStatedFor(model, refIt->first), *reader);
      Bake bakeOne;
      const bool ok =
          reader != nullptr &&
          readInto(*reader, room, *buffer, head, loopSelection, storage_, heldMono(refIt->first),
                   loadRate_, releaseOnly, releaseMaxMs_, grandOrgueLoops_,
                   bakeFor(refIt->first, bakeOne), shortOne,
                   loopFadeMs_ ? loopFadeMs_(refIt->first) : 0.0, false, struckSamples_.count(refIt->first) != 0);
      if (ok && stream) {
        // Both sides of this comparison have to be in the same units. The
        // file's length is in ITS frames; the resident head may have been
        // converted to another rate, so the file's length is converted too
        // before asking whether anything is left to stream.
        const double srcRate =
            reader->sampleRate > 0.0 ? reader->sampleRate : buffer->sampleRate;
        const double dstRate = buffer->sampleRate;
        const double toResident = (srcRate > 0.0) ? dstRate / srcRate : 1.0;
        const auto totalResident = static_cast<int64_t>(
            std::llround(static_cast<double>(reader->lengthInSamples) * toResident));
        if (totalResident > buffer->numFrames)
          attachTail(*buffer, mp::utf8Of(path), totalResident, srcRate, dstRate, heldMono(refIt->first));
      }

      // Read whole: its file's cached pages go (see dropFromFileCache). A
      // streamed release keeps them; its tail is read from the file again.
      if (ok && !stream) {
        reader.reset();
        dropFromFileCache(mp::utf8Of(path));
      }

      // A 16-bit file read at 24 bits is held at the 16 it has (#676), then
      // compressed, when asked: both here, on the reading thread.
      if (ok) narrowSampleBuffer(*buffer);
      if (ok && room.codes) codeSampleBuffer(*buffer, codingLevel(), codeLossy_, &room.code);

      // Against the memory ceiling, before it is kept: the sample that would
      // take the load past it is not added, and the load stops here.
      if (ok && progress != nullptr && !progress->charge(buffer->residentBytes()))
        return;

      std::lock_guard<std::mutex> lock(resultMutex);
      if (!ok) {
        if (isOtherCompressedWav(path)) {
          report.otherCompressed += readsFor(refIt->first);
          continue;
        }
        report.failed += readsFor(refIt->first);
        if (report.failedFiles.size() < 50) {
          report.failedFiles.push_back(ref.fileName);
          report.failedWhy[ref.fileName] = whyUnreadable(path);
        }
        continue;
      }
      store(refIt->first, std::move(buffer));
    }
  };

  // A sample that throws -- the system refusing memory, or a file the reader
  // chokes on -- must not end the program: an exception leaving a thread
  // does. Refused memory stops the load as the watchdog would, keeping what
  // was read; anything else costs that one file, and the worker goes on with
  // the next (the cursor has already moved past it).
  auto guarded = [&](const auto& body) {
    for (;;) {
      try {
        body();
        return;
      } catch (const std::bad_alloc&) {
        if (progress != nullptr) progress->memoryRefused();
        juce::Logger::writeToLog("load: the system refused memory for a sample; loading stopped");
        return;
      } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lock(resultMutex);
        ++report.failed;
        juce::Logger::writeToLog(juce::String("load: a sample could not be read: ") + e.what());
      } catch (...) {
        std::lock_guard<std::mutex> lock(resultMutex);
        ++report.failed;
        juce::Logger::writeToLog("load: a sample could not be read");
      }
    }
  };

  if (threads <= 1 || wanted.size() < 32) {
    guarded(worker);
  } else {
    std::vector<std::thread> pool;
    pool.reserve(static_cast<size_t>(threads));
    for (int t = 0; t < threads; ++t)
      pool.emplace_back([&] {
        runBehindTheDesktop();
        guarded(worker);
      });
    for (auto& t : pool) t.join();
  }

  // What the disk did not have, from the archives. Each archive is read once,
  // front to back, by its own thread -- RAR has no other way in -- and the
  // files it yields are decoded from memory by the usual pool. The queue
  // between them is bounded, so a fast archive cannot fill memory with bytes
  // the decoders have not reached.
  if (!fromArchive.empty() && !(progress != nullptr && progress->isCancelled())) {
    // The progress count picks up where the disk left off.
    if (progress != nullptr) {
      size_t fromArchiveCount = 0;
      for (const auto& [key, ids] : fromArchive) fromArchiveCount += ids.size();
      progress->done.store(static_cast<int>(wanted.size() - fromArchiveCount), std::memory_order_relaxed);
    }
    std::vector<std::unordered_set<std::string>> perArchive(archive_->archives().size());
    for (const auto& [key, ids] : fromArchive)
      if (const auto* e = archive_->find(key)) perArchive[e->archive].insert(key);

    struct Item {
      std::string key;
      std::vector<char> bytes;
    };
    std::deque<Item> queue;
    std::mutex queueMutex;
    std::condition_variable queueChanged;
    size_t queuedBytes = 0;
    int producersLeft = 0;
    bool stop = false;
    constexpr size_t kQueueCap = size_t(512) << 20;

    std::vector<std::thread> producers;
    // Unpacking is most of the work, about 125 MB/s a thread, so there are as
    // many readers as processors. They wait at a full queue, and a hard disk
    // gives sixteen of them what it gives four.
    const size_t readers = std::clamp<size_t>(std::thread::hardware_concurrency(), 1, 16);
    const auto shares = archive_->shares(perArchive, readers);
    std::atomic<size_t> nextShare{0};
    std::unordered_set<std::string> reported;  // a damaged volume is one line, whichever readers met it
    const auto readShare = [&](const OrganArchive::Share& share) {
      std::string error;
      // Whatever happens in the archive, the decoders hear that this
      // producer is done, or they would wait for it for ever.
      try {
        archive_->read(share.archive, share.wanted, [&](const std::string& key, std::vector<char>&& bytes) {
          if (progress != nullptr) progress->waitWhileHeld();
          std::unique_lock<std::mutex> lock(queueMutex);
          queueChanged.wait(lock, [&] { return stop || queuedBytes < kQueueCap; });
          if (stop) return false;
          queuedBytes += bytes.size();
          queue.push_back({key, std::move(bytes)});
          queueChanged.notify_all();
          return true;
        }, error, [&] {
          // Cancelled, or the decoders stopped (memory): the walk ends at
          // the next file it passes, wanted or not (#1139).
          if (progress != nullptr && progress->isCancelled()) return true;
          const std::lock_guard<std::mutex> lock(queueMutex);
          return stop;
        });
      } catch (const std::bad_alloc&) {
        if (progress != nullptr) progress->memoryRefused();
        error = "the system refused memory while reading the archive";
      } catch (const std::exception& e) {
        error = std::string("the archive could not be read: ") + e.what();
      } catch (...) {
        error = "the archive could not be read";
      }
      if (error.empty()) return;
      // One line per file that did not read.
      std::lock_guard<std::mutex> lock(resultMutex);
      size_t from = 0;
      while (from < error.size()) {
        const size_t to = std::min(error.find('\n', from), error.size());
        const std::string line = error.substr(from, to - from);
        from = to + 1;
        if (!reported.insert(line).second) continue;
        ++report.failed;
        if (report.failedFiles.size() < 50) report.failedFiles.push_back(line);
      }
    };
    producersLeft = static_cast<int>(std::min(readers, shares.size()));
    for (int t = producersLeft; t > 0; --t)
      producers.emplace_back([&] {
        runBehindTheDesktop();
        for (size_t s; (s = nextShare++) < shares.size();) readShare(shares[s]);
        std::lock_guard<std::mutex> lock(queueMutex);
        --producersLeft;
        queueChanged.notify_all();
      });

    auto decoder = [&]() {
      LoadRoom room(codeSamples_);
      for (;;) {
        Item item;
        {
          std::unique_lock<std::mutex> lock(queueMutex);
          queueChanged.wait(lock, [&] { return stop || !queue.empty() || producersLeft == 0; });
          if (stop || (queue.empty() && producersLeft == 0)) return;
          item = std::move(queue.front());
          queue.pop_front();
          queuedBytes -= item.bytes.size();
          queueChanged.notify_all();
        }
        for (const Id id : fromArchive[item.key]) {
          if (progress != nullptr) progress->waitWhileHeld();
          if (progress != nullptr && progress->isCancelled()) {
            std::lock_guard<std::mutex> lock(queueMutex);
            stop = true;
            queueChanged.notify_all();
            return;
          }
          std::unique_ptr<juce::AudioFormatReader> reader(room.formats.createReaderFor(
              std::make_unique<juce::MemoryInputStream>(item.bytes.data(), item.bytes.size(), false)));
          if (reader != nullptr) stateLoops(loopsStatedFor(model, id), *reader);
          auto buffer = std::make_shared<SampleBuffer>();
          Bake bakeOne;
          const bool releaseOnly = releaseIds.count(id) != 0;
          const bool ok = reader != nullptr &&
                          readInto(*reader, room, *buffer, releaseOnly || once.count(id) != 0 ? 0 : maxFramesPerSample,
                                   loopSelection, storage_, heldMono(id), loadRate_, releaseOnly, releaseMaxMs_,
                                   grandOrgueLoops_, bakeFor(id, bakeOne), shortSamples_.count(id) != 0,
                                   loopFadeMs_ ? loopFadeMs_(id) : 0.0, false, struckSamples_.count(id) != 0);
          if (ok) narrowSampleBuffer(*buffer);
          if (ok && room.codes) codeSampleBuffer(*buffer, codingLevel(), codeLossy_, &room.code);
          if (ok && progress != nullptr && !progress->charge(buffer->residentBytes())) {
            std::lock_guard<std::mutex> lock(queueMutex);
            stop = true;
            queueChanged.notify_all();
            return;
          }
          std::lock_guard<std::mutex> lock(resultMutex);
          if (progress != nullptr) progress->done.fetch_add(1, std::memory_order_relaxed);
          if (!ok) {
            if (isOtherCompressedWav(item.bytes.data(), item.bytes.size())) {
              report.otherCompressed += readsFor(id);
              continue;
            }
            report.failed += readsFor(id);
            if (report.failedFiles.size() < 50) {
              report.failedFiles.push_back(item.key);
              report.failedWhy[item.key] = whyUnreadable(item.bytes.data(), item.bytes.size());
            }
            continue;
          }
          store(id, std::move(buffer));
        }
      }
    };
    // As on the disk path, a sample that throws costs that sample; refused
    // memory stops everything, and the producers are told, or they would wait
    // on a full queue for ever.
    auto guardedDecoder = [&] {
      for (;;) {
        try {
          decoder();
          return;
        } catch (const std::bad_alloc&) {
          if (progress != nullptr) progress->memoryRefused();
          juce::Logger::writeToLog("load: the system refused memory for a sample; loading stopped");
          std::lock_guard<std::mutex> lock(queueMutex);
          stop = true;
          queueChanged.notify_all();
          return;
        } catch (...) {
          std::lock_guard<std::mutex> lock(resultMutex);
          ++report.failed;
          juce::Logger::writeToLog("load: a sample in an archive could not be read");
        }
      }
    };
    std::vector<std::thread> decoders;
    for (int t = 0; t < std::max(1, threads); ++t)
      decoders.emplace_back([&] {
        runBehindTheDesktop();
        guardedDecoder();
      });
    for (auto& t : producers) t.join();
    for (auto& t : decoders) t.join();
  }

  // Keep the result, so the next load of this organ at these settings is a
  // read. Written after publish: the organ is playable either way, and a
  // cache that fails to write is not a failed load.
  // Never a load that stopped short -- at the memory limit, or cancelled: the
  // cache is keyed to the whole organ, and the next load would take the part
  // for the whole.
  const bool stoppedShort = progress != nullptr && progress->isCancelled();
  // Nor when files failed to read: a cache of a partial organ is trusted on
  // every later load, and kept it partial after the cause was fixed.
  bool keep = cacheMode_ != CacheMode::Off && !cacheDir_.empty() && report.loaded > 0 &&
              !stoppedShort && report.failed == 0;
  if (!keep && cacheMode_ != CacheMode::Off && !cacheDir_.empty() && report.loaded > 0)
  {
    const std::string reason = stoppedShort ? std::string("the load stopped short")
                                            : std::to_string(report.failed) +
                                                  " sample(s) could not be read, and a cache holds the whole organ";
    juce::Logger::writeToLog("cache: not written: " + juce::String::fromUTF8(reason.c_str()));
    noteCacheEvent("not written: " + reason);
  }
  // Nor when the files changed while they were read: the cache would hold
  // what was read under the stamp of the files as they were before.
  if (keep && !samplesStamp_.empty() && sampleFilesStamp(model, organRootDir) != samplesStamp_) {
    keep = false;
    juce::Logger::writeToLog("cache: not written: the sample files changed during the load");
    noteCacheEvent("not written: the sample files changed during the load");
  }
  std::shared_ptr<const Store> written = next;
  publish(std::move(next));
  if (!endBeside(keep ? written : nullptr, writtenAs()) && keep) startCacheWrite(std::move(written), writtenAs());
  return report;
}

void SampleLibrary::startCacheWrite(std::shared_ptr<const Store> written, const std::string& fingerprint) {
  // After publishing, on a thread of its own: the organ plays while the
  // disk works. The buffers are shared and no longer change, so reading
  // them here while notes play is safe.
  cacheWriting_.store(true);
  cacheFill_.reset();
  for (const auto& fill : fills_)
    if (fill.get() == fill_.load(std::memory_order_acquire)) cacheFill_ = fill;
  cacheThread_ = std::thread([this, written, fingerprint, path = cachePath()] {
    if (cacheWhilePlaying_) runInTheBackground();
    runCacheWrite(*written, fingerprint, path, false);
  });
}

void SampleLibrary::runCacheWrite(const Store& written, const std::string& fingerprint, const std::string& path,
                                  bool saved) {
  const bool beside = saved;
  const auto started = std::chrono::steady_clock::now();
  try {
    if (!saved && !cacheStop_.load()) saved = writeCache(written, fingerprint, path);
  } catch (...) {
    // An exception leaving this thread would end the program; the cache
    // is only a shortcut for the next load.
    std::error_code removeError;
    std::filesystem::remove(mp::pathOf(path + ".part"), removeError);
  }
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  // Said when it ends: whether the next load reads the cache depends on
  // it, and a write cut short by quitting is otherwise invisible.
  std::error_code sizeError;
  const auto bytes = std::filesystem::file_size(mp::pathOf(path), sizeError);
  if (saved) {
    juce::Logger::writeToLog("cache: saved " +
                             juce::String(sizeError ? 0.0 : bytes / 1048576.0, 1) + " MB " +
                             (beside ? juce::String("while the samples were read")
                                     : "in " + juce::String(seconds, 1) + " s"));
    noteCacheEvent("saved " + std::to_string(sizeError ? 0 : bytes / 1048576) + " MB", path);
  } else if (cacheStop_.load()) {
    juce::Logger::writeToLog("cache: write stopped after " + juce::String(seconds, 1) +
                             " s, for another load or at quit; that organ's next load"
                             " reads the samples again");
    noteCacheEvent("write stopped, for another load or at quit", path);
  } else {
    juce::Logger::writeToLog("cache: not saved to " + juce::String(path) +
                             "; the next load reads the samples again");
    noteCacheEvent("not saved", path);
  }
  cacheWriting_.store(false);
}

namespace {

// The streamed tails whose files are open, least recently read first.
//
// A tail opens its file the first time it is played and used to keep it for
// the life of the organ. Every distinct release played held one more file
// handle, and a large set has tens of thousands. macOS gives a program 256 by
// default: a few minutes' playing used them all up, and from then on every
// file the program opened failed -- the next release tails, which went silent,
// and the console's own bitmaps, which vanished from the page (#53). So the
// open ones are counted, and past a limit the one read longest ago is closed;
// it opens again the next time it is needed.
struct OpenTails {
  std::mutex mutex;
  std::list<std::function<bool()>> closers;  // each returns false if busy
  size_t limit = 0;
};

OpenTails& openTails() {
  static OpenTails t;
  return t;
}

} // namespace

size_t SampleLibrary::raiseOpenFileLimit() {
  size_t allowed = 16384;  // Windows has no small per-process cap to raise
#if !defined(_WIN32)
  rlimit lim{};
  if (getrlimit(RLIMIT_NOFILE, &lim) == 0) {
    rlim_t want = lim.rlim_max;
#if defined(__APPLE__)
    // macOS reports an unlimited hard limit and then refuses anything above
    // OPEN_MAX for the soft one.
    if (want == RLIM_INFINITY || want > static_cast<rlim_t>(OPEN_MAX))
      want = static_cast<rlim_t>(OPEN_MAX);
#endif
    if (want > lim.rlim_cur) {
      rlimit raised = lim;
      raised.rlim_cur = want;
      if (setrlimit(RLIMIT_NOFILE, &raised) == 0) lim.rlim_cur = want;
    }
    allowed = lim.rlim_cur == RLIM_INFINITY ? 16384 : static_cast<size_t>(lim.rlim_cur);
  }
#endif
  // Half for the tails, the rest for everything else the program opens:
  // images, archives, settings, the audio device. Never so few that the
  // releases sounding at one moment keep closing each other.
  const size_t tails = std::clamp<size_t>(allowed / 2, 96, 4096);
  std::lock_guard<std::mutex> lock(openTails().mutex);
  openTails().limit = tails;
  return tails;
}

size_t SampleLibrary::openTailFiles() {
  std::lock_guard<std::mutex> lock(openTails().mutex);
  return openTails().closers.size();
}

void SampleLibrary::setOpenTailLimitForTesting(size_t limit) {
  std::lock_guard<std::mutex> lock(openTails().mutex);
  openTails().limit = limit;
}

namespace {
// Where a plain PCM WAV keeps its frames: what the streamer needs to read a
// tail's frames straight into a voice's ring. 16- and 24-bit integer only,
// the formats sample sets ship; anything else is read through JUCE.
struct WavLayout {
  int64_t dataOffset = 0;
  int64_t frames = 0;
  int channels = 0;
  int bits = 0;
};

bool readWavLayout(juce::InputStream& in, WavLayout& out) {
  char id[4];
  if (in.read(id, 4) != 4 || std::memcmp(id, "RIFF", 4) != 0) return false;
  in.readInt();
  if (in.read(id, 4) != 4 || std::memcmp(id, "WAVE", 4) != 0) return false;
  bool haveFormat = false;
  while (!in.isExhausted()) {
    if (in.read(id, 4) != 4) return false;
    const auto size = static_cast<int64_t>(static_cast<uint32_t>(in.readInt()));
    const int64_t body = in.getPosition();
    if (std::memcmp(id, "fmt ", 4) == 0) {
      const int tag = static_cast<uint16_t>(in.readShort());
      out.channels = static_cast<uint16_t>(in.readShort());
      in.readInt();    // rate
      in.readInt();    // bytes per second
      in.readShort();  // block align
      out.bits = static_cast<uint16_t>(in.readShort());
      int sub = tag;
      if (tag == 0xFFFE && size >= 40) {
        in.readShort();  // extension size
        in.readShort();  // valid bits
        in.readInt();    // channel mask
        sub = static_cast<uint16_t>(in.readShort());  // the format GUID's first two bytes
      }
      haveFormat = sub == 1 && (out.bits == 16 || out.bits == 24) && out.channels > 0;
      if (!haveFormat) return false;
    } else if (std::memcmp(id, "data", 4) == 0) {
      if (!haveFormat) return false;
      out.dataOffset = body;
      out.frames = size / (static_cast<int64_t>(out.channels) * (out.bits / 8));
      return out.frames > 0;
    }
    if (!in.setPosition(body + size + (size & 1))) return false;
  }
  return false;
}
}  // namespace

void SampleLibrary::findTails(const Store& cached, const OrganModel& model, const std::string& organRootDir) const {
  std::unordered_set<const SampleBuffer*> seen;
  for (const auto& [id, buffer] : cached) {
    if (!buffer->streams() || !seen.insert(buffer.get()).second) continue;
    const auto it = model.samples.find(id);
    if (it == model.samples.end() || it->second.fileName.empty()) continue;
    const SampleRef& ref = it->second;
    const auto wanted = resolvePath(rootFor(organRootDir, ref.installationPackageId), ref.fileName, ref.installationPackageId);
    if (mp::utf8Of(wanted) == buffer->tailPath) continue;
    // One that is not there keeps the place it has: a portable copy's files
    // may lie on another disk, and a made noise has a folder of its own.
    const auto here = resolveIgnoringCase(wanted);
    std::error_code none;
    if (!std::filesystem::exists(here, none) || mp::utf8Of(here) == buffer->tailPath) continue;
    attachTail(*buffer, mp::utf8Of(here), buffer->tail->totalFrames, buffer->tailSrcRate, buffer->tailDstRate, heldMono(id));
  }
}

void SampleLibrary::attachTail(SampleBuffer& out, const std::string& path,
                               int64_t totalFrames, double srcRate,
                               double dstRate, bool foldToMono) const {
  auto tail = std::make_shared<SampleTail>();
  tail->totalFrames = totalFrames;
  // The head may have been folded to mono (`foldToMono`); the file on disk was not. Without
  // folding the tail the same way, a streamed release would splice from a
  // downmix straight into a bare left channel.
  // Source frames per resident frame. Exactly 1 when no conversion happened,
  // which is the path every set took before the rate became a setting.
  const double rateRatio =
      (srcRate > 0.0 && dstRate > 0.0) ? (srcRate / dstRate) : 1.0;

  // Recorded on the buffer as well as captured below, so the cache can write
  // down what it would take to rebuild this reader.
  out.tailPath = path;
  out.tailSrcRate = srcRate;
  out.tailDstRate = dstRate;

  // The reader is opened on first use, on the streaming thread, and then kept.
  // Opening it here would mean holding a file handle per streamed sample for
  // the life of the organ, and a large set has tens of thousands.
  struct Shared {
    std::mutex mutex;
    std::unique_ptr<juce::AudioFormatManager> formats;
    std::unique_ptr<juce::AudioFormatReader> reader;
    std::string path;
    // A plain PCM WAV is read straight from the file into the ring: one
    // conversion, where JUCE's reader made two and then a planar copy.
    std::unique_ptr<juce::FileInputStream> direct;
    WavLayout layout;
    bool tried = false;
    // Its place in openTails() while the file is open.
    bool listed = false;
    std::list<std::function<bool()>>::iterator place;
    // `listed` and `place` are only touched with the list locked: a tail
    // closed to make room is taken off the list by whoever closed it.
    ~Shared() {
      std::lock_guard<std::mutex> lock(openTails().mutex);
      if (listed) openTails().closers.erase(place);
    }
  };
  auto shared = std::make_shared<Shared>();
  shared->path = path;

  tail->read = [shared, foldToMono, rateRatio](int64_t startFrame, int numFrames,
                                               float* dest, int channels) -> int64_t {
    if (dest == nullptr || numFrames <= 0 || channels <= 0) return 0;
    // One reader, one thread at a time. The streamer is single-threaded today;
    // the lock is what makes that a choice rather than an assumption.
    std::lock_guard<std::mutex> lock(shared->mutex);
    if (shared->reader == nullptr && shared->direct == nullptr) {
      if (shared->tried) return 0; // already failed once; do not retry per block
      // Room first, so this open is not the one that finds none.
      {
        auto& open = openTails();
        std::lock_guard<std::mutex> olock(open.mutex);
        const size_t limit = open.limit > 0 ? open.limit : 256;
        // Oldest first; one that is being read right now is passed over.
        for (auto it = open.closers.begin();
             open.closers.size() >= limit && it != open.closers.end();)
          it = (*it)() ? open.closers.erase(it) : std::next(it);
      }
      shared->tried = true;
      shared->formats = std::make_unique<juce::AudioFormatManager>();
      registerSampleFormats(*shared->formats);
      shared->reader.reset(
          shared->formats->createReaderFor(juce::File(shared->path)));
      if (shared->reader == nullptr) return 0;
      {
        auto stream = std::make_unique<juce::FileInputStream>(juce::File(shared->path));
        WavLayout layout;
        if (stream->openedOk() && readWavLayout(*stream, layout) &&
            layout.channels == static_cast<int>(shared->reader->numChannels)) {
          shared->layout = layout;
          shared->direct = std::move(stream);
          // One file open per tail: the direct stream is all a tail at the
          // organ's own rate reads, so JUCE's reader is let go.
          if (rateRatio == 1.0) {
            shared->reader.reset();
            shared->formats.reset();
          }
        }
      }
      // A plain pointer, not a shared one, so the list never keeps a tail
      // alive: ~Shared takes it off the list first.
      Shared* self = shared.get();
      auto& open = openTails();
      std::lock_guard<std::mutex> olock(open.mutex);
      shared->place = open.closers.insert(open.closers.end(), [self]() -> bool {
        // Called with the list locked. The tail's own lock is taken only if
        // free: the thread holding it may be waiting for the list.
        std::unique_lock<std::mutex> own(self->mutex, std::try_to_lock);
        if (!own.owns_lock()) return false;
        self->reader.reset();
        self->formats.reset();
        self->direct.reset();
        self->tried = false;  // open again when next played
        self->listed = false;
        return true;
      });
      shared->listed = true;
    } else {
      // Read now, so it is the last to be closed.
      auto& open = openTails();
      std::lock_guard<std::mutex> olock(open.mutex);
      if (shared->listed)
        open.closers.splice(open.closers.end(), open.closers, shared->place);
    }

    // ---- converted tail -------------------------------------------------
    // Output frames are counted at the resident rate, so each one is placed
    // back into the file and interpolated there. Catmull-Rom needs one frame
    // before and two after the position, which is why the read is widened.
    if (rateRatio != 1.0) {
      const int fCh = std::max(1, static_cast<int>(shared->reader->numChannels));
      const int useCh = (foldToMono && channels == 1)
                            ? fCh
                            : std::min(channels, fCh);
      const double firstPos = static_cast<double>(startFrame) * rateRatio;
      const double lastPos =
          static_cast<double>(startFrame + numFrames - 1) * rateRatio;
      const int64_t srcFrom = static_cast<int64_t>(std::floor(firstPos)) - 1;
      const int64_t srcTo = static_cast<int64_t>(std::ceil(lastPos)) + 2;
      const auto srcCount = static_cast<int>(srcTo - srcFrom + 1);
      if (srcCount <= 0) return 0;

      // Kept for the thread that streams, from one read to the next: made new
      // for every read it was up to 128 KB, which the system hands out as
      // fresh pages each time.
      static thread_local juce::AudioBuffer<float> src;
      src.setSize(std::max(1, useCh), srcCount, false, false, true);
      src.clear();
      // A block at the very start of the file asks for a frame before it;
      // that gap stays zero rather than reading off the front.
      const int64_t readFrom = std::max<int64_t>(0, srcFrom);
      const int skip = static_cast<int>(readFrom - srcFrom);
      if (skip < srcCount)
        shared->reader->read(&src, skip, srcCount - skip, readFrom, true,
                             useCh > 1);

      if (foldToMono && channels == 1 && useCh > 1) {
        for (int c = 1; c < useCh; ++c)
          src.addFrom(0, 0, src, c, 0, srcCount);
        src.applyGain(0, 0, srcCount, 1.0f / static_cast<float>(useCh));
      }

      const auto at = [srcCount](int c, int64_t i) {
        const auto k = static_cast<int>(std::clamp<int64_t>(i, 0, srcCount - 1));
        return src.getSample(c, k);
      };
      for (int f = 0; f < numFrames; ++f) {
        const double pos =
            static_cast<double>(startFrame + f) * rateRatio - static_cast<double>(srcFrom);
        const auto i1 = static_cast<int64_t>(std::floor(pos));
        const auto t = static_cast<float>(pos - static_cast<double>(i1));
        for (int c = 0; c < channels; ++c) {
          const int sc = std::min(c, useCh - 1);
          const float p0 = at(sc, i1 - 1), p1 = at(sc, i1);
          const float p2 = at(sc, i1 + 1), p3 = at(sc, i1 + 2);
          const float a = 0.5f * (-p0 + 3.0f * p1 - 3.0f * p2 + p3);
          const float b = p0 - 2.5f * p1 + 2.0f * p2 - 0.5f * p3;
          const float cc = 0.5f * (-p0 + p2);
          dest[static_cast<size_t>(f) * static_cast<size_t>(channels) +
               static_cast<size_t>(c)] = ((a * t + b) * t + cc) * t + p1;
        }
      }
      return numFrames;
    }

    if (shared->direct != nullptr) {
      // Straight from the file: frames [startFrame, startFrame + numFrames),
      // each count divided by its full scale. JUCE reaches the same value
      // exactly: it shifts a count up to 32 bits and scales by 2^-31.
      const WavLayout& w = shared->layout;
      const int bytes = w.bits / 8;
      const int64_t bpf = static_cast<int64_t>(w.channels) * bytes;
      const int64_t avail = std::max<int64_t>(0, std::min<int64_t>(numFrames, w.frames - startFrame));
      static thread_local std::vector<uint8_t> raw;
      raw.resize(static_cast<size_t>(avail * bpf));
      int64_t got = 0;
      if (avail > 0 && shared->direct->setPosition(w.dataOffset + startFrame * bpf))
        got = std::max(0, shared->direct->read(raw.data(), static_cast<int>(avail * bpf))) / bpf;
      const float scale = w.bits == 16 ? 1.0f / 32768.0f : 1.0f / 8388608.0f;
      auto sampleAt = [&](int64_t f, int c) -> float {
        const uint8_t* q = raw.data() + f * bpf + c * bytes;
        if (bytes == 2) return static_cast<float>(static_cast<int16_t>(q[0] | (q[1] << 8))) * scale;
        const int32_t v = (static_cast<int32_t>(static_cast<uint32_t>(q[0]) << 8 |
                                                static_cast<uint32_t>(q[1]) << 16 |
                                                static_cast<uint32_t>(q[2]) << 24)) >> 8;
        return static_cast<float>(v) * scale;
      };
      const bool fold = foldToMono && channels == 1 && w.channels > 1;
      const float foldGain = 1.0f / static_cast<float>(w.channels);
      for (int64_t f = 0; f < numFrames; ++f) {
        float* to = dest + static_cast<size_t>(f) * static_cast<size_t>(channels);
        if (f >= got) {
          for (int c = 0; c < channels; ++c) to[c] = 0.0f;
          continue;
        }
        if (fold) {
          // As JUCE's path folds: the channels added in order, then scaled.
          float sum = sampleAt(f, 0);
          for (int c = 1; c < w.channels; ++c) sum += sampleAt(f, c);
          to[0] = sum * foldGain;
        } else {
          for (int c = 0; c < channels; ++c) to[c] = sampleAt(f, std::min(c, w.channels - 1));
        }
      }
      return numFrames;
    }

    const int fileCh = std::max(1, static_cast<int>(shared->reader->numChannels));
    // When folding, every channel of the file is needed to make the average,
    // even though only one comes out.
    const int ch = (foldToMono && channels == 1)
                       ? fileCh
                       : std::min(channels, fileCh);
    // See above: one for the thread, kept between reads.
    static thread_local juce::AudioBuffer<float> scratch;
    scratch.setSize(std::max(1, ch), numFrames, false, false, true);
    if (!shared->reader->read(&scratch, 0, numFrames, startFrame, true, ch > 1))
      return 0;

    if (foldToMono && channels == 1 && ch > 1) {
      for (int c = 1; c < ch; ++c) scratch.addFrom(0, 0, scratch, c, 0, numFrames);
      scratch.applyGain(0, 0, numFrames, 1.0f / static_cast<float>(ch));
    }

    // Interleave into the ring, the same layout the resident head uses: a
    // channel at a time, through plain pointers.
    for (int c = 0; c < channels; ++c) {
      const float* from = scratch.getReadPointer(std::min(c, ch - 1));
      float* to = dest + c;
      for (int f = 0; f < numFrames; ++f) to[static_cast<size_t>(f) * static_cast<size_t>(channels)] = from[f];
    }
    return numFrames;
  };

  out.tail = std::move(tail);
}

// ---------------------------------------------------------------- cache
//
// Format, little-endian throughout:
//
//   "MPSC", version, fingerprint, sample count
//   per sample: id, frames, channels, rate, loop points, release marker,
//               scale, width, payload, and — when it streams — what the tail
//               needs to be re-attached without opening the file now.
//
// Everything is fixed width or length-prefixed, so a truncated file fails at
// the length check rather than halfway through a buffer.
namespace {

constexpr char kCacheMagic[4] = {'M', 'P', 'S', 'C'};
// 2: the per-sample record carries the release marker of a file that holds
//    attack, loop and release together.
// The 20-bit width (code 3) needs no new version: a cache holds it only under a
// fingerprint with that width in it, which no earlier build can ask for, so
// the caches players already have stay valid.
// 6: a cache written while WavPack samples were cut to their file's byte count
//    holds them short; it is rebuilt from the files.
constexpr uint32_t kCacheVersion = 8; // 8 keeps every loop of a sample (#824); 7 writes a buffer shared by several samples once; 5 adds a checksum per sample; 4 fixes release cues; 3 added file pitch
// 9 is 8 with the ratio each sample was retuned by at load (BakeResampler.h).
constexpr uint32_t kCacheVersionBaked = 10;
// 11 is 10 with whether each sample has its pipe's shelves filtered in
// (SampleBuffer::shelfBaked), written only when some sample has.
constexpr uint32_t kCacheVersionShelves = 11;

// A checksum of one sample's audio in the cache, so audio damaged on the
// disk is found as it is read back: a flipped bit there plays as a click or
// a burst of noise, and nothing else would notice. Eight bytes at a time,
// well ahead of any disk. The data in one piece or in several, each but the
// last a multiple of eight bytes.
struct CacheSum {
  uint64_t h;
  explicit CacheSum(uint64_t bytes) : h(0x9E3779B97F4A7C15ull ^ bytes) {}
  void add(const char* data, uint64_t bytes) {
    uint64_t s = h, i = 0;
    for (; i + 8 <= bytes; i += 8) {
      uint64_t w;
      std::memcpy(&w, data + i, 8);
      s = (s ^ w) * 0xFF51AFD7ED558CCDull;
      s ^= s >> 29;
    }
    for (; i < bytes; ++i) s = (s ^ static_cast<unsigned char>(data[i])) * 0x100000001B3ull;
    h = s;
  }
  uint64_t value() const { return h ^ (h >> 32); }
};
uint64_t cacheChecksum(const char* data, uint64_t bytes) {
  CacheSum sum(bytes);
  sum.add(data, bytes);
  return sum.value();
}

template <typename T>
void putPod(std::ostream& os, const T& v) {
  os.write(reinterpret_cast<const char*>(&v), sizeof(T));
}
template <typename T>
bool getPod(std::istream& is, T& v) {
  is.read(reinterpret_cast<char*>(&v), sizeof(T));
  return static_cast<bool>(is);
}
void putStr(std::ostream& os, const std::string& s) {
  putPod<uint32_t>(os, static_cast<uint32_t>(s.size()));
  os.write(s.data(), static_cast<std::streamsize>(s.size()));
}
bool getStr(std::istream& is, std::string& s, uint32_t cap = 64u * 1024u) {
  uint32_t n = 0;
  if (!getPod(is, n) || n > cap) return false;
  s.assign(n, '\0');
  if (n) is.read(s.data(), n);
  return static_cast<bool>(is);
}

// 0 float32, 1 int24, 2 int16, 3 int20, 4 split Rice coded, 5 split Rice
// coded lossy, with its shifts (#1477) — written rather than the enum's
// ordinal, so reordering SampleStorage cannot silently reinterpret an old
// cache.
uint8_t widthCode(const mp::SampleBuffer& b) {
  if (b.coded != nullptr) return b.coded->shifts.empty() ? 4 : 5;
  if (!b.pcm24.empty()) return 1;
  if (!b.pcm16.empty()) return 2;
  if (!b.pcm20.empty()) return 3;
  return 0;
}

// What a cache says of a sample ahead of its frames, its length first. The
// index at the end of the file says the same again (putIndex).
void putFacts(std::ostream& os, const mp::SampleBuffer& buf, uint32_t version) {
  putPod<int64_t>(os, buf.numFrames);
  putPod<int32_t>(os, buf.numChannels);
  putPod<double>(os, buf.sampleRate);
  putPod<int64_t>(os, buf.loopStart);
  putPod<int64_t>(os, buf.loopEnd);
  putPod<uint32_t>(os, static_cast<uint32_t>(buf.allLoops.size()));
  for (const mp::SampleBuffer::LoopSpan& loop : buf.allLoops) {
    putPod<int64_t>(os, loop.start);
    putPod<int64_t>(os, loop.end);
  }
  putPod<int64_t>(os, buf.releaseCue);
  putPod<double>(os, buf.fileMidiNote);
  if (version != kCacheVersion) {
    putPod<double>(os, buf.bakedRatio);
    putPod<int64_t>(os, buf.loopFadeBaked);
    if (version == kCacheVersionShelves) putPod<uint8_t>(os, buf.shelfBaked ? 1 : 0);
  }
  putPod<float>(os, buf.pcmScale);
  putPod<uint8_t>(os, widthCode(buf));
}
// The same back, the length already read. False for what no sample can be.
bool getFacts(std::istream& is, mp::SampleBuffer& buf, uint32_t version, uint8_t& width) {
  int32_t channels = 0;
  if (!getPod(is, channels) ||
      !getPod(is, buf.sampleRate) || !getPod(is, buf.loopStart) ||
      !getPod(is, buf.loopEnd))
    return false;
  uint32_t loopCount = 0;
  if (!getPod(is, loopCount) || loopCount > 64) return false;
  for (uint32_t k = 0; k < loopCount; ++k) {
    mp::SampleBuffer::LoopSpan loop{};
    if (!getPod(is, loop.start) || !getPod(is, loop.end)) return false;
    if (loop.start < 0 || loop.end <= loop.start || loop.end > buf.numFrames) return false;
    buf.allLoops.push_back(loop);
  }
  if (!getPod(is, buf.releaseCue) || !getPod(is, buf.fileMidiNote)) return false;
  if ((version == kCacheVersionBaked || version == kCacheVersionShelves) &&
      (!getPod(is, buf.bakedRatio) || !(buf.bakedRatio > 0.5 && buf.bakedRatio < 2.0) ||
       !getPod(is, buf.loopFadeBaked) || buf.loopFadeBaked < 0 || buf.loopFadeBaked > buf.numFrames))
    return false;
  if (version == kCacheVersionShelves) {
    uint8_t shelf = 0;
    if (!getPod(is, shelf) || shelf > 1) return false;
    buf.shelfBaked = shelf != 0;
  }
  if (!getPod(is, buf.pcmScale) || !getPod(is, width)) return false;
  buf.numChannels = channels;
  return true;
}

// A streamed sample keeps only its head in the cache. What its tail needs to
// be rebuilt is recorded, so the file is not opened until a note asks.
void putTail(std::ostream& os, const mp::SampleBuffer& buf) {
  const bool streams = buf.streams();
  putPod<uint8_t>(os, streams ? 1u : 0u);
  if (!streams) return;
  putPod<int64_t>(os, buf.tail->totalFrames);
  putStr(os, buf.tailPath);
  putPod<double>(os, buf.tailSrcRate);
  putPod<double>(os, buf.tailDstRate);
}
struct TailFacts {
  int64_t totalFrames = 0;
  std::string path;
  double srcRate = 0.0, dstRate = 0.0;
  bool streams = false;
};
bool getTail(std::istream& is, TailFacts& t) {
  uint8_t streams = 0;
  if (!getPod(is, streams)) return false;
  t.streams = streams != 0;
  return !t.streams || (getPod(is, t.totalFrames) && getStr(is, t.path, 4096u) && getPod(is, t.srcRate) &&
                        getPod(is, t.dstRate));
}

// One sample of a cache as it is read back: its description, and where its
// frames were read to.
struct CacheRecord {
  mp::Id id = 0;
  std::shared_ptr<mp::SampleBuffer> buf;  // none for a sample sharing another's
  mp::Id sharedWith = 0;
  std::shared_ptr<mp::SplitRiceStream> coded;
  uint8_t width = 0;
  uint64_t bytes = 0, stored = 0;
  const char* frames = nullptr;
  bool placed = false;  // its frames are where they stay, and `sum` is theirs
  uint64_t sum = 0;
  TailFacts tail;
};
// The memory a sample's frames are kept in; none for a size no sample has.
char* frameRoom(CacheRecord& r) {
  mp::SampleBuffer& buf = *r.buf;
  if (r.coded != nullptr) {
    r.coded->data.resize(static_cast<size_t>(r.bytes));
    return reinterpret_cast<char*>(r.coded->data.data());
  }
  if (r.width == 1) {
    buf.pcm24.resize(static_cast<size_t>(r.bytes / sizeof(mp::Pcm24)));
    return reinterpret_cast<char*>(buf.pcm24.data());
  }
  if (r.width == 2) {
    buf.pcm16.resize(static_cast<size_t>(r.bytes / sizeof(int16_t)));
    return reinterpret_cast<char*>(buf.pcm16.data());
  }
  if (r.width == 3) {
    buf.pcm20.resize(static_cast<size_t>(r.bytes));
    return reinterpret_cast<char*>(buf.pcm20.data());
  }
  buf.frames.resize(static_cast<size_t>(r.bytes / sizeof(float)));
  return reinterpret_cast<char*>(buf.frames.data());
}
// Frames up to this many bytes are read into a buffer the thread uses again
// and again; longer ones straight to where they stay, so the threads'
// buffers stay small beside the organ on a computer short of memory.
constexpr uint64_t kSharedFrames = uint64_t{8} << 20;
// Reads the sample the file stands at. `fileBytes` is the cache's own size, 0
// when unknown: nothing in it is larger. `room` is asked for the memory
// before it is taken. False for a damaged file, or with no room. `alone`: no
// other thread waits for this stream, so the frames go where they stay, each
// piece summed while the processor's cache still has it.
template <typename Room>
bool readRecord(std::istream& is, uint32_t version, uint64_t fileBytes, CacheRecord& r,
                std::unique_ptr<char[]>& shared, const Room& room, bool alone = false) {
  uint32_t id = 0;
  auto buf = std::make_shared<mp::SampleBuffer>();
  if (!getPod(is, id) || !getPod(is, buf->numFrames)) return false;
  r = CacheRecord{};
  r.id = static_cast<mp::Id>(id);
  // A sample sharing a buffer written before it.
  if (buf->numFrames == -1) {
    uint32_t sharedWith = 0;
    if (!getPod(is, sharedWith)) return false;
    r.sharedWith = static_cast<mp::Id>(sharedWith);
    return true;
  }
  if (!getFacts(is, *buf, version, r.width)) return false;
  // A coded sample: its width and its block offsets come before its data.
  if (r.width == 4 || r.width == 5) {
    uint8_t depth = 0;
    uint64_t blocks = 0;
    if (!getPod(is, depth) || !getPod(is, blocks)) return false;
    if (fileBytes > 0 && blocks > fileBytes / sizeof(uint32_t)) return false;
    const uint64_t frames = static_cast<uint64_t>(std::max<int64_t>(0, buf->numFrames));
    if ((depth != 16 && depth != 24) || buf->numChannels < 1 || buf->numChannels > mp::kSplitRiceMaxChannels ||
        blocks != (frames + mp::kSplitRiceBlockFrames - 1) / mp::kSplitRiceBlockFrames)
      return false;
    r.coded = std::make_shared<mp::SplitRiceStream>();
    r.coded->numFrames = frames;
    r.coded->channels = buf->numChannels;
    r.coded->bitDepth = depth;
    r.coded->blockOffsets.resize(static_cast<size_t>(blocks));
    is.read(reinterpret_cast<char*>(r.coded->blockOffsets.data()), static_cast<std::streamsize>(blocks * sizeof(uint32_t)));
    if (!is) return false;
    if (r.width == 5) {
      uint64_t shiftCount = 0;
      if (!getPod(is, shiftCount) || shiftCount != (frames + mp::kSplitRiceShiftFrames - 1) / mp::kSplitRiceShiftFrames)
        return false;
      r.coded->shifts.resize(static_cast<size_t>(shiftCount));
      is.read(reinterpret_cast<char*>(r.coded->shifts.data()), static_cast<std::streamsize>(shiftCount));
      if (!is) return false;
      for (const uint8_t sh : r.coded->shifts)
        if (sh > depth - 2) return false;
    }
  }
  if (!getPod(is, r.bytes)) return false;
  if (r.bytes > (uint64_t)1 << 34) return false;   // 16 GB for one sample: corrupt
  // Nor can one sample hold more than the whole file: a damaged length is
  // refused before it is allocated.
  if (fileBytes > 0 && r.bytes > fileBytes) return false;
  // The twenty-bit buffer carries its own padding, so its size follows from
  // the frame count: a file that says otherwise is damaged.
  if (r.width == 3 && r.bytes != static_cast<uint64_t>(mp::pcm20Bytes(
                                     static_cast<size_t>(std::max<int64_t>(0, buf->numFrames)) *
                                     static_cast<size_t>(std::max(1, buf->numChannels)))))
    return false;
  // Whole values, or the frames would be read past their memory.
  if ((r.width == 1 && r.bytes % sizeof(mp::Pcm24) != 0) || (r.width == 2 && r.bytes % sizeof(int16_t) != 0) ||
      (r.width == 0 && r.bytes % sizeof(float) != 0) || r.width > 5)
    return false;
  // Each block starts inside the data, after the one before.
  if (r.coded != nullptr)
    for (size_t b = 0; b < r.coded->blockOffsets.size(); ++b)
      if (r.coded->blockOffsets[b] >= r.bytes || (b > 0 && r.coded->blockOffsets[b] <= r.coded->blockOffsets[b - 1]))
        return false;
  if (!room(static_cast<int64_t>(r.bytes))) return false;

  r.buf = std::move(buf);
  char* into = nullptr;
  if (alone) {
    constexpr uint64_t kPiece = 256 * 1024;
    into = frameRoom(r);
    CacheSum sum(r.bytes);
    for (uint64_t at = 0; at < r.bytes && is; at += kPiece) {
      const uint64_t n = std::min(kPiece, r.bytes - at);
      if (is.read(into + at, static_cast<std::streamsize>(n))) sum.add(into + at, n);
    }
    r.sum = sum.value();
    r.placed = true;
    r.frames = into;
    return is && getPod(is, r.stored) && getTail(is, r.tail);
  }
  if (r.bytes <= kSharedFrames) {
    if (shared == nullptr) shared.reset(new char[static_cast<size_t>(kSharedFrames)]);
    into = shared.get();
  } else {
    into = frameRoom(r);
  }
  if (r.bytes) is.read(into, static_cast<std::streamsize>(r.bytes));
  r.frames = into;
  return is && getPod(is, r.stored) && getTail(is, r.tail);
}
// The rest of the work on a sample, away from the file: its frames checked
// and put where they stay. Its tail is the caller's to attach.
bool keepRecord(CacheRecord& r) {
  if (r.stored != (r.placed ? r.sum : cacheChecksum(r.frames, r.bytes))) return false;
  if (!r.placed && r.bytes <= kSharedFrames && r.bytes > 0)
    std::memcpy(frameRoom(r), r.frames, static_cast<size_t>(r.bytes));
  if (r.coded != nullptr) {
    mp::splitRiceMark(*r.coded);
    r.buf->coded = std::move(r.coded);
  }
  // A cache written before #676 holds 16-bit files at 24 bits.
  mp::narrowSampleBuffer(*r.buf);
  return true;
}

// The index, after the last sample: where each one is in the file and its
// description again, all in one place, so an organ can be opened and played
// while the frames still come. A reader that knows nothing of it stops at
// the last sample, as before. The block, its checksum, its size, "MPIX".
constexpr char kIndexMagic[4] = {'M', 'P', 'I', 'X'};
constexpr uint32_t kIndexVersion = 1;
struct IndexEntry {
  mp::Id id = 0;
  int64_t at = -1;          // where its record starts, or -1
  mp::Id sharedWith = 0;    // when at is -1: the sample whose frames it plays
  uint64_t bytes = 0;       // its frames, as the file holds them
  const mp::SampleBuffer* buf = nullptr;
};
void putIndex(std::ostream& os, const std::vector<IndexEntry>& entries, uint32_t version) {
  std::ostringstream b(std::ios::binary);
  putPod<uint32_t>(b, kIndexVersion);
  putPod<uint64_t>(b, static_cast<uint64_t>(entries.size()));
  for (const IndexEntry& e : entries) {
    putPod<uint32_t>(b, static_cast<uint32_t>(e.id));
    putPod<int64_t>(b, e.at);
    if (e.at < 0) {
      putPod<uint32_t>(b, static_cast<uint32_t>(e.sharedWith));
      continue;
    }
    putFacts(b, *e.buf, version);
    putPod<uint8_t>(b, static_cast<uint8_t>(e.buf->coded != nullptr ? e.buf->coded->bitDepth : 0));
    putPod<uint64_t>(b, e.bytes);
    putTail(b, *e.buf);
  }
  const std::string block = b.str();
  os.write(block.data(), static_cast<std::streamsize>(block.size()));
  putPod<uint64_t>(os, cacheChecksum(block.data(), block.size()));
  putPod<uint64_t>(os, static_cast<uint64_t>(block.size()));
  os.write(kIndexMagic, 4);
}
// The index block of a cache, or nothing: an older cache has none, and one
// that is there and cannot be right sets `damaged`.
std::string indexBlock(std::istream& is, uint64_t fileBytes, bool& damaged) {
  constexpr uint64_t kEnd = 8 + 8 + 4;
  if (fileBytes <= kEnd) return {};
  uint64_t sum = 0, size = 0;
  char magic[4] = {};
  is.seekg(static_cast<std::streamoff>(fileBytes - kEnd));
  if (!getPod(is, sum) || !getPod(is, size)) return {};
  is.read(magic, 4);
  if (!is || std::memcmp(magic, kIndexMagic, 4) != 0) return {};
  damaged = true;
  if (size > fileBytes - kEnd) return {};
  std::string block(static_cast<size_t>(size), '\0');
  is.seekg(static_cast<std::streamoff>(fileBytes - kEnd - size));
  is.read(block.data(), static_cast<std::streamsize>(size));
  if (!is || cacheChecksum(block.data(), size) != sum) return {};
  damaged = false;
  return block;
}
// One sample as the index tells of it.
struct IndexRecord {
  mp::Id id = 0;
  int64_t at = -1;
  mp::Id sharedWith = 0;
  std::shared_ptr<mp::SampleBuffer> buf;  // none for a sample sharing another's
  uint8_t width = 0;
  uint64_t bytes = 0;
  TailFacts tail;
};
// Each of them in turn, while `each` says to go on. False for what no index
// of this many samples can be.
template <typename Each>
bool readIndex(const std::string& block, uint64_t count, uint32_t version, uint64_t fileBytes, const Each& each) {
  std::istringstream is(block, std::ios::binary);
  uint32_t indexVersion = 0;
  uint64_t entries = 0;
  if (!getPod(is, indexVersion) || indexVersion != kIndexVersion || !getPod(is, entries) || entries != count) return false;
  for (uint64_t i = 0; i < count; ++i) {
    IndexRecord e;
    uint32_t id = 0;
    if (!getPod(is, id) || !getPod(is, e.at)) return false;
    e.id = static_cast<mp::Id>(id);
    if (e.at < 0) {
      uint32_t sharedWith = 0;
      if (!getPod(is, sharedWith)) return false;
      e.sharedWith = static_cast<mp::Id>(sharedWith);
    } else {
      uint8_t depth = 0;
      e.buf = std::make_shared<mp::SampleBuffer>();
      if (!getPod(is, e.buf->numFrames) || !getFacts(is, *e.buf, version, e.width) || !getPod(is, depth) ||
          !getPod(is, e.bytes) || !getTail(is, e.tail))
        return false;
      if (static_cast<uint64_t>(e.at) >= fileBytes || e.bytes > fileBytes || e.buf->numFrames < 0) return false;
    }
    if (!each(e)) return false;
  }
  return true;
}
constexpr const char* kDescriptionDamaged =
    "cache: a sample's description is damaged on the disk; the samples are read instead and the cache written again";
// Whether two readings of a sample's description agree. A record's frames
// have a checksum and its description has none: the index is the second copy.
bool sameFacts(const mp::SampleBuffer& a, const mp::SampleBuffer& b) {
  return a.numFrames == b.numFrames && a.numChannels == b.numChannels && a.sampleRate == b.sampleRate &&
         a.loopStart == b.loopStart && a.loopEnd == b.loopEnd && a.releaseCue == b.releaseCue &&
         a.fileMidiNote == b.fileMidiNote && a.bakedRatio == b.bakedRatio && a.loopFadeBaked == b.loopFadeBaked &&
         a.shelfBaked == b.shelfBaked && a.pcmScale == b.pcmScale &&
         std::equal(a.allLoops.begin(), a.allLoops.end(), b.allLoops.begin(), b.allLoops.end(),
                    [](const auto& x, const auto& y) { return x.start == y.start && x.end == y.end; });
}

} // namespace

// Every folder the organ reads samples from, named from the organ's own
// folder so a set moved to another drive keeps its cache, and every file in
// it by name, size and time of change: "<files>-<hash>". A file replaced, cut short,
// swapped or touched changes it. One listing per folder, on the threads of a
// load: the largest sets have over a thousand folders. Windows lists sizes and
// times with the names, elsewhere each file is one stat.
std::string SampleLibrary::sampleFilesStamp(const OrganModel& model, const std::string& organRootDir,
                                            bool namedOnly) const {
  // Only the files the definition names, by folder. Any other file in those
  // folders (a thumbnail database, a note, another program's settings) has
  // nothing to do with the samples, and a change to it once made every
  // cache of the set count as out of date.
  const auto lower = [](std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
  };
  std::vector<std::filesystem::path> folders;
  std::unordered_map<std::string, std::unordered_set<std::string>> named;  // folder -> file names, lower case
  // The names of a folder by its package and its text in the definition: a
  // path is put together once for each, and not once for each sample.
  std::unordered_map<std::string, std::unordered_set<std::string>*> byText;
  for (const auto& [id, ref] : model.samples) {
    (void)id;
    if (ref.fileName.empty()) continue;
    const size_t cut = ref.fileName.find_last_of("/\\") + 1;  // 0 without a folder
    auto*& names = byText[ref.fileName.substr(0, cut) + "|" + std::to_string(ref.installationPackageId)];
    if (names == nullptr) {
      auto folder = resolvePath(rootFor(organRootDir, ref.installationPackageId), ref.fileName, ref.installationPackageId)
                        .parent_path();
      names = &named[mp::utf8Of(folder)];
      if (names->empty()) folders.push_back(std::move(folder));
    }
    names->insert(lower(ref.fileName.substr(cut)));
  }
  std::sort(folders.begin(), folders.end());
  const auto fnv = [](uint64_t x, const void* p, size_t n) {
    const auto* b = static_cast<const unsigned char*>(p);
    for (size_t i = 0; i < n; ++i) {
      x ^= b[i];
      x *= 1099511628211ull;
    }
    return x;
  };
  struct Found {
    uint64_t files = 0, sum = 0;
  };
  std::vector<Found> found(folders.size());
  inParallel(folders.size(), decodingThreads(), [&](size_t i) {
    std::error_code ec;
    const auto& wanted = folders[i];
    const auto folder = std::filesystem::is_directory(wanted, ec) ? wanted : resolveIgnoringCase(wanted);
    const auto& names = named.at(mp::utf8Of(wanted));
    // The files of a folder in any order: their hashes are summed.
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code fe;
      if (namedOnly && names.count(lower(mp::utf8Of(it->path().filename()))) == 0) continue;
      if (!it->is_regular_file(fe)) continue;
      uint64_t size = 0;
      int64_t when = 0;
#if defined(_WIN32)
      size = static_cast<uint64_t>(it->file_size(fe));
      when = static_cast<int64_t>(it->last_write_time(fe).time_since_epoch().count());
#else
      struct stat st {};
      if (::stat(it->path().c_str(), &st) == 0) {
        size = static_cast<uint64_t>(st.st_size);
#if defined(__APPLE__)
        when = static_cast<int64_t>(st.st_mtimespec.tv_sec) * 1000000000 + st.st_mtimespec.tv_nsec;
#else
        when = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
#endif
      }
#endif
      const std::string name = mp::utf8Of(it->path().filename());
      uint64_t e = fnv(1469598103934665603ull, name.data(), name.size());
      e = fnv(e, &size, sizeof size);
      e = fnv(e, &when, sizeof when);
      found[i].sum += e;
      ++found[i].files;
    }
  });
  uint64_t h = 1469598103934665603ull;
  uint64_t files = 0;
  for (size_t i = 0; i < folders.size(); ++i) {
    const auto relative = folders[i].lexically_relative(mp::pathOf(organRootDir));
    const std::string f = mp::utf8Of(relative.empty() ? folders[i].filename() : relative);
    h = fnv(h, f.data(), f.size());
    h = fnv(h, &found[i].sum, sizeof found[i].sum);
    files += found[i].files;
  }
  return std::to_string(files) + "-" + std::to_string(h);
}

bool SampleLibrary::sampleFilesAway(const OrganModel& model, const std::string& organRootDir) const {
  return archive_ == nullptr && sampleFilesStamp(model, organRootDir).rfind("0-", 0) == 0;
}

// The note of each sample in the organ's cache, -1 for a file that states
// none, as the load that wrote it read them. Nothing unless the definition and
// the sample files stand as they did then; the other settings change no file.
// Files that are away (sampleFilesAway) are as the cache has them.
std::unordered_map<Id, double> SampleLibrary::notesInCache(const OrganModel& model, const std::string& organRootDir) const {
  const std::string path = cachePath();
  if (path.empty() || standIns_) return {};
  std::error_code ec;
  const uint64_t bytes = std::filesystem::file_size(mp::pathOf(path), ec);
  std::ifstream is(mp::pathOf(path), std::ios::binary);
  char magic[4] = {};
  uint32_t version = 0;
  std::string written;
  uint64_t count = 0;
  if (ec || !is.read(magic, 4) || std::memcmp(magic, kCacheMagic, 4) != 0 || !getPod(is, version) ||
      (version != kCacheVersion && version != kCacheVersionBaked && version != kCacheVersionShelves) ||
      !getStr(is, written) || !getPod(is, count) || written.rfind("v1|" + cacheOdfStamp_ + "|w", 0) != 0)
    return {};
  const std::string files = sampleFilesStamp(model, organRootDir);
  const bool away = archive_ == nullptr && files.rfind("0-", 0) == 0;
  if (!away && (written + "|").find("|n" + files + "|") == std::string::npos) return {};
  bool damaged = false;
  const std::string block = indexBlock(is, bytes, damaged);
  std::unordered_map<Id, double> notes;
  std::vector<std::pair<Id, Id>> sharing;
  if (block.empty() || !readIndex(block, count, version, bytes, [&](const IndexRecord& e) {
        if (e.buf == nullptr) sharing.emplace_back(e.id, e.sharedWith);
        else notes[e.id] = e.buf->fileMidiNote;
        return true;
      }))
    return {};
  for (const auto& [id, other] : sharing)
    if (const auto it = notes.find(other); it != notes.end()) {
      const double note = it->second;
      notes[id] = note;
    }
  return notes;
}

std::string SampleLibrary::cacheFingerprint(const std::unordered_set<Id>* onlyRanks,
                                            int64_t maxFramesPerSample,
                                            LoopSelection loopSelection,
                                            size_t licensedLeftOut, bool bothRates) const {
  std::string s = "v1|" + cacheOdfStamp_;
  // The resident width, by the enum's ordinal: the widths are distinct
  // ordinals, and a new one goes at the end of the enum, so a cache written
  // at one width is never read back at another.
  s += "|w" + std::to_string(static_cast<int>(storage_));
  s += "|m" + std::to_string(loadMono_ ? 1 : 0);
  // Which samples are held in mono, when only some are. An organ with no mono
  // rank keeps the fingerprint it had.
  if (!monoSamples_.empty()) {
    std::vector<Id> ids(monoSamples_.begin(), monoSamples_.end());
    std::sort(ids.begin(), ids.end());
    uint64_t h = 1469598103934665603ull;
    for (Id id : ids) {
      h ^= static_cast<uint64_t>(id);
      h *= 1099511628211ull;
    }
    s += "|mr" + std::to_string(ids.size()) + "-" + std::to_string(h);
  }
  s += "|r" + std::to_string(static_cast<int64_t>(loadRate_));
  // Retuned samples are what they were retuned for, and nothing else: the
  // tuning, the pitch and the device's rate, as the stamp names them. A
  // library that retunes nothing keeps the fingerprint it had.
  // "e": the same samples at the device rate named and at twice that rate.
  if (bakes() && bothRates) s += "|b" + std::to_string(static_cast<int64_t>(sharedRate(bakeRate_))) + "e:" + bakeStamp_;
  else if (bakes()) s += "|b" + std::to_string(static_cast<int64_t>(bakeRate_)) + (!bakeHalfRate_ ? "" : bakeRate_ > 80000.0 ? "H" : "h") + ":" + bakeStamp_;
  // Filtered samples are filtered for their pipes' shelves (#1749). A
  // library that filters nothing keeps the fingerprint it had.
  if (!shelfStamp_.empty()) s += "|sh" + (bothRates ? sharedShelfStamp_ : shelfStamp_);
  s += "|h" + std::to_string(maxFramesPerSample);
  // "w": an attack that plays past its loop, or has none, is whole. A cache
  // from before holds it cut short.
  if (maxFramesPerSample > 0) s += "w";
  s += "|l" + std::to_string(static_cast<int>(loopSelection));
  // GrandOrgue's loop rules hold other loops (usableLoops).
  // The others hold a file's only loop with a cue inside it since #1659.
  s += !loopsStamp_.empty() ? "|g2-" + loopsStamp_ : std::string(grandOrgueLoops_ ? "|g1" : "|c1");
  s += "|s" + std::to_string(streamReleases_ ? 1 : 0);
  s += "|t" + std::to_string(streamHead_);
  s += "|tp" + std::to_string(streamHeadPercent_);
  s += "|rc" + std::to_string(static_cast<int>(releaseChoice_));
  s += "|rl" + std::to_string(releaseMaxMs_);
  // Only when they are asked for: a cache written before keeps its fingerprint.
  if (shortReleases_) s += "|sr1";
  // Struck stops ring to the length asked for (kStruckFadeMs). A cache with
  // releases shortened before that is passed over once.
  if (releaseMaxMs_ > 0 && !shortReleases_) s += "|st1";
  // How many notes are loaded. A sparse load reads fewer samples than a full
  // one, so the two caches hold different things and must never be mistaken
  // for each other.
  s += "|sp" + std::to_string(sparseEvery_);
  // Without the licensed samples a cache is not the organ with them.
  s += "|c" + std::to_string(licenceConfirmed_ ? 1 : 0);
  // How many samples wait for the licence. A cache written when the licence
  // number was read as yes or no held St. Maximin's attacks without one; this
  // retires it, and only on organs that ask for a licence.
  if (licensedLeftOut > 0) s += "|lo" + std::to_string(licensedLeftOut);
  // Caches written before a read failure stopped being fatal may hold only
  // part of an organ (Buckeburg: 5639 of its samples); this retires them.
  s += "|r2";
  // The sample files as the load found them: a cache of files since changed
  // is passed over and written again.
  // Tagged n: the files the definition names. A cache tagged f, from an
  // earlier release, was stamped over every file in the sample folders, and
  // readCache still takes it while those files stand as they were.
  if (!samplesStamp_.empty()) s += "|n" + samplesStamp_;
  // The packages a composite found with other organs (#289): a cache written
  // before they were found held only the composite's own samples, and came
  // back after they were (Zamardi-Buda: 263 of 5228). Only when there are
  // any, so every other organ keeps the cache it has.
  for (const auto& package : packagesFromElsewhere_) s += "|k" + package;
  // Samples held coded are cached coded. Only when they are, so every cache
  // written with plain storage stays as good as it was, and a program that
  // cannot read a coded one never takes one for its own. Medium keeps the
  // tag it had before there were levels.
  // A lossy level has a number of its own, so a change of it writes the
  // cache again.
  if (codeSamples_) s += "|z" + std::to_string(compressSetting(codeLevel_, codeLossy_));
  // A 16-bit file stays at 16 bits in mono, shortened and at another rate
  // (readInto). A cache written before holds it wider: passed over once. Any
  // other load keeps the fingerprint it had.
  if ((storage_ == SampleStorage::Int24 || storage_ == SampleStorage::Int20) &&
      (loadMono_ || releaseMaxMs_ > 0 || loadRate_ > 0.0 || !monoSamples_.empty() || shortReleases_))
    s += "|x16";
  // A partial load holds a different set of samples from a full one, and the
  // two must never be mistaken for each other: a cache written by
  // --preload-drawn would otherwise come back as a whole organ with most of
  // its ranks silent.
  if (onlyRanks != nullptr) {
    std::vector<Id> ids(onlyRanks->begin(), onlyRanks->end());
    std::sort(ids.begin(), ids.end());
    uint64_t h = 1469598103934665603ull;
    for (Id id : ids) {
      h ^= static_cast<uint64_t>(id);
      h *= 1099511628211ull;
    }
    s += "|p" + std::to_string(ids.size()) + "-" + std::to_string(h);
  } else {
    s += "|pall";
  }
  return s;
}

std::string SampleLibrary::cacheDifference(const std::string& written, const std::string& wanted) {
  const auto split = [](const std::string& s) {
    std::vector<std::string> parts;
    size_t from = 0;
    for (;;) {
      const size_t bar = s.find('|', from);
      parts.push_back(s.substr(from, bar == std::string::npos ? std::string::npos : bar - from));
      if (bar == std::string::npos) return parts;
      from = bar + 1;
    }
  };
  // "v1", the definition's stamp (its contents, then its size), then the
  // settings from the storage width ("w2") on.
  const auto settingsFrom = [](const std::vector<std::string>& parts) {
    for (size_t i = 1; i < parts.size(); ++i)
      if (parts[i].size() > 1 && parts[i][0] == 'w' &&
          parts[i].find_first_not_of("0123456789", 1) == std::string::npos)
        return i;
    return parts.size();
  };
  auto w = split(written), n = split(wanted);
  // The rules the samples' loops were read by, after the loop choice ("l0"):
  // "g1" GrandOrgue's, "g2-" with loops the definition states itself, "c1"
  // the others' since #1659, none before it. No setting of the player's, so a
  // cache from before is named as what it is.
  const auto takeLoopRules = [](std::vector<std::string>& parts) {
    for (size_t i = 1; i < parts.size(); ++i)
      if ((parts[i] == "c1" || parts[i] == "g1" || parts[i].rfind("g2-", 0) == 0) && parts[i - 1].size() == 2 &&
          parts[i - 1][0] == 'l') {
        const std::string rules = parts[i];
        parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(i));
        return rules;
      }
    return std::string();
  };
  const bool loopRulesDiffer = takeLoopRules(w) != takeLoopRules(n);
  const size_t ws = settingsFrom(w), ns = settingsFrom(n);
  const auto at = [](const std::vector<std::string>& v, size_t i) { return i < v.size() ? v[i] : std::string(); };
  std::string out;
  if (std::vector<std::string>(w.begin() + std::min<size_t>(1, ws), w.begin() + ws) !=
      std::vector<std::string>(n.begin() + std::min<size_t>(1, ns), n.begin() + ns))
    out = "was written for another definition, or another version of this one (" + at(w, 1) + "; this load: " +
          at(n, 1) + ")";
  // The settings each side has that the other lacks; the sample files'
  // stamp ("n<files>-<hash>", "f" from an earlier release) is named apart.
  const auto isFiles = [](const std::string& p) {
    return p.size() > 1 && (p[0] == 'n' || p[0] == 'f') && std::isdigit(static_cast<unsigned char>(p[1]));
  };
  // The samples are held tuned: the pitch, the temperament and the device's
  // rate ("b48000h:<tuning>") are no loading settings, and are named apart
  // (#1896). With the tuning at load turned on or off, one side has none.
  const auto tuningAt = [](std::vector<std::string>& parts, size_t from) {
    for (size_t i = from; i < parts.size(); ++i)
      if (parts[i].size() > 1 && parts[i][0] == 'b' && std::isdigit(static_cast<unsigned char>(parts[i][1])) &&
          parts[i].find(':') != std::string::npos)
        return i;
    return parts.size();
  };
  std::string tuning;
  const size_t wt = tuningAt(w, ws), nt = tuningAt(n, ns);
  if (wt < w.size() && nt < n.size()) {
    const auto wc = w[wt].find(':'), nc = n[nt].find(':');
    const bool rate = std::atof(w[wt].c_str() + 1) != std::atof(n[nt].c_str() + 1);
    if (rate || w[wt].substr(wc) != n[nt].substr(nc)) {
      tuning = std::string("was written for ") +
               (rate ? "another sample rate of the audio device" : "another pitch or temperament") + ": " + w[wt] +
               " -> " + n[nt];
      w.erase(w.begin() + static_cast<std::ptrdiff_t>(wt));
      n.erase(n.begin() + static_cast<std::ptrdiff_t>(nt));
    }
  }
  std::string was, now;
  bool filesDiffer = false;
  for (size_t i = ws; i < w.size(); ++i)
    if (std::find(n.begin() + ns, n.end(), w[i]) == n.end()) {
      if (isFiles(w[i])) filesDiffer = true;
      else was += (was.empty() ? "" : " ") + w[i];
    }
  for (size_t i = ns; i < n.size(); ++i)
    if (std::find(w.begin() + ws, w.end(), n[i]) == w.end()) {
      if (isFiles(n[i])) filesDiffer = true;
      else now += (now.empty() ? "" : " ") + n[i];
    }
  if (!tuning.empty()) out += (out.empty() ? "" : "; ") + tuning;
  if (loopRulesDiffer)
    out += (out.empty() ? "" : "; ") +
           std::string("was written by another version of Masterpiece, which reads the samples' loops differently");
  if (filesDiffer) out += (out.empty() ? "" : "; ") + std::string("was written for other sample files");
  if (!was.empty() || !now.empty())
    out += (out.empty() ? "was written with other settings: " : "; and with other settings: ") +
           (was.empty() ? std::string("-") : was) + " -> " + (now.empty() ? std::string("-") : now);
  return out.empty() ? "was written for another load" : out;
}

void SampleLibrary::noteCacheEvent(const std::string& what, const std::string& cacheFile) const {
  const std::lock_guard<std::mutex> lock(historyMutex_);
  if (cacheDir_.empty() || cacheMode_ == CacheMode::Off) return;
  const auto file = mp::pathOf(cacheDir_) / "cache-history.txt";
  // The last lines only: a record of why caches were read, passed over and
  // written, kept across sessions for the diagnostics, which hold the logs
  // of two sessions alone.
  constexpr size_t kKeep = 200;
  std::vector<std::string> lines;
  {
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) lines.push_back(std::move(line));
  }
  const std::string when = juce::Time::getCurrentTime().formatted("%Y-%m-%d %H:%M:%S").toStdString();
  const std::string name = mp::utf8Of(mp::pathOf(cacheFile.empty() ? cachePath() : cacheFile).filename());
  lines.push_back(when + " " + name + " " + what);
  const size_t from = lines.size() > kKeep ? lines.size() - kKeep : 0;
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  for (size_t i = from; i < lines.size(); ++i) out << lines[i] << '\n';
}

std::string SampleLibrary::cachePath() const {
  if (cacheDir_.empty() || cacheMode_ == CacheMode::Off) return {};
  std::filesystem::path dir = mp::pathOf(cacheDir_);
  // One file, replaced as organs change, unless asked for one per organ.
  const std::string name = (cacheMode_ == CacheMode::PerOrgan && !cacheOrganId_.empty())
                               ? ("samples-" + cacheOrganId_ + ".mpcache")
                               : std::string("samples.mpcache");
  return mp::utf8Of(dir / name);
}

int64_t SampleLibrary::earlierPlainCacheBytes() const {
  const std::string path = cachePath();
  if (path.empty()) return 0;
  std::ifstream is(mp::pathOf(path), std::ios::binary);
  char magic[4] = {};
  uint32_t version = 0;
  std::string written;
  if (!is.read(magic, 4) || std::memcmp(magic, kCacheMagic, 4) != 0 || !getPod(is, version) ||
      (version != kCacheVersion && version != kCacheVersionBaked) || !getStr(is, written))
    return 0;
  // "|z" and the level: its samples are compressed already.
  if (written.find("|z") != std::string::npos) return 0;
  if (!is.seekg(-4, std::ios::end) || !is.read(magic, 4) || std::memcmp(magic, kIndexMagic, 4) == 0) return 0;
  return static_cast<int64_t>(is.tellg());
}

// ------------------------------------------- playing while the rest loads
//
// The organ opened by its cache's index: every sample described, its frames
// not read yet. A few threads bring the frames in, the most wanted first,
// one of them at the file at a time; each sample's frames are put in place
// and then said to be there, and from then on it is like any other. A key
// that finds its pipe's sample on the way asks for it, and the next thread
// at the file reads that one first.
constexpr std::chrono::seconds kLongestBeforePlaying{4};

// What the reading of one sample file needs, kept apart from the organ's
// model, which goes on changing while the files come in.
struct SampleLibrary::FileJob {
  std::string path;
  bool releaseOnly = false;
  bool mono = false;       // held in mono (heldMono)
  bool shortOne = false;   // a release cut to the short length
  bool struck = false;     // a struck stop's release (struckReleasesOf)
  bool once = false;       // an attack that plays once (attacksPlayedOnce)
  double alignFadeMs = 0;  // the fade its loops are lined up for (alignLoops)
  double ratio = -1.0;  // the retuning asked for its note, and the rest of its Bake
  double loopFadeMs = 0.0;
  std::vector<std::array<double, 3>> shelves;
  std::vector<std::pair<int, int>> loops;  // the definition's own (loopsStatedFor)
};

struct SampleLibrary::Fill {
  struct Slot {
    Id id = 0;
    int64_t at = 0;
    int64_t bytes = 0;
    std::shared_ptr<SampleBuffer> buf;
    bool taken = false;  // `file` held
  };
  std::vector<Slot> slots;
  std::mutex joining;           // a bounce and the window may both wait for the threads
  std::vector<uint32_t> order;  // the slots as they are read
  size_t next = 0;              // `file` held
  size_t first = 0;             // how many come in before the organ is played

  // The samples keys asked for, in a ring: each waits in it once at most, so
  // it has a place for every one and never fills. 0 is a place not written.
  std::unique_ptr<std::atomic<bool>[]> wanted;
  std::unique_ptr<std::atomic<uint32_t>[]> asked;
  std::atomic<size_t> askedCount{0};
  size_t askedTaken = 0;  // `file` held
  // Any thread, the audio's own: no lock, no memory.
  void ask(uint32_t slot) {
    if (slot >= slots.size() || wanted[slot].exchange(true, std::memory_order_relaxed)) return;
    asked[askedCount.fetch_add(1, std::memory_order_acq_rel) % slots.size()].store(slot + 1, std::memory_order_release);
  }

  // Read from the sample files, not from a cache.
  std::vector<FileJob> jobs;  // by slot; none for a cache
  bool fromFiles() const { return !jobs.empty(); }
  int64_t maxFrames = 0;
  LoopSelection loops = LoopSelection::Longest;
  Reading as;
  double bakeRate = 0.0;
  // The memory the samples may take, as the load counts it (LoadProgress).
  int64_t budget = 0, reserve = 0;
  std::atomic<int64_t> used{0};
  std::function<int64_t()> freeMemory;
  // The memory counted sample by sample: always from the files, and from a
  // cache that is larger than the memory.
  bool counted = false;
  bool keepMost = false;          // LoadOrder::keepMostUsed
  std::atomic<int> working{0};      // the threads still reading ahead of the keys
  // The load's own, while its first samples come in from the files.
  LoadProgress* progress = nullptr;
  bool cut = false;  // cancelled or refused there: what is in is all there is
  std::atomic<bool> full{false};  // and the memory is: only what keys ask for is read
  // What a full memory holds: the least used in front, the last one a key
  // asked for at the back. `file` held.
  std::deque<uint32_t> held_;
  // Read, and too late for the last of the room. `file` held.
  std::vector<uint32_t> late;
  // The most wanted samples are in, and what comes now a key asked for: once
  // this many were taken from the ring. A silence is not waited for, or a
  // player who goes on playing kept finishFill() waiting for ever.
  std::atomic<bool> settled{false};
  size_t settleAt = 0;  // `file` held
  // Held by whoever brings a sample in with the memory full: the thread that
  // serves the keys, or a render that reads for itself.
  std::mutex turn;
  std::unique_ptr<LoadRoom> work;  // such a render's own; `turn` held
  // Kept free for the samples keys ask for.
  int64_t aside() const {
    if (budget <= 0) return int64_t{256} << 20;
    return std::min(budget / 4, std::clamp<int64_t>(budget / 20, int64_t{16} << 20, int64_t{512} << 20));
  }
  // Whether `bytes` more leave `spare` of what the samples may take.
  bool fits(int64_t bytes, int64_t spare) const {
    if (budget > 0 && used.load() + bytes + spare > budget) return false;
    const int64_t free = freeMemory ? freeMemory() : -1;
    return free < 0 || free >= reserve + bytes + spare;
  }

  std::mutex file;
  std::ifstream is;
  std::string path;
  uint32_t version = 0;
  uint64_t fileBytes = 0;
  std::atomic<bool> stop{false};
  std::atomic<bool> held{false};  // the first samples, with the load itself
  std::atomic<size_t> left{0};
  std::atomic<int64_t> bytesLeft{0};
  int64_t bytesTotal = 0;
  std::atomic<size_t> firstLeft{0};
  std::atomic<int> damaged{0};
  std::atomic<bool> memoryOut{false};
  std::vector<std::thread> threads;
  std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();

  // A sample leaves in two steps, each with `file` held: first it is said not
  // to be here, and how large it was; its memory goes once nobody reads it.
  int64_t leave(uint32_t slot) {
    SampleBuffer& buf = *slots[slot].buf;
    const int64_t size = buf.residentBytes();
    buf.arrival.bytes.store(size, std::memory_order_relaxed);
    buf.arrival.coded.store(buf.coded != nullptr, std::memory_order_relaxed);
    buf.arrival.here.store(false);
    return size;
  }
  void letGo(uint32_t slot) {
    SampleBuffer& buf = *slots[slot].buf;
    decltype(buf.pcm16)().swap(buf.pcm16);
    decltype(buf.pcm24)().swap(buf.pcm24);
    decltype(buf.pcm20)().swap(buf.pcm20);
    decltype(buf.frames)().swap(buf.frames);
    buf.coded.reset();
    slots[slot].taken = false;
    left.fetch_add(1);
    bytesLeft.fetch_add(slots[slot].bytes);
  }

  // The slot to read next, or -1 when each has a thread. `file` held.
  int64_t take(bool firstOnly) {
    while (!firstOnly && askedTaken < askedCount.load(std::memory_order_acquire)) {
      const uint32_t s = asked[askedTaken % slots.size()].exchange(0, std::memory_order_acq_rel);
      if (s == 0) break;  // being written this moment
      ++askedTaken;
      // Out of the ring: it may be asked for again. Only here, so a sample
      // is in the ring once at most.
      wanted[s - 1].store(false, std::memory_order_relaxed);
      if (!slots[s - 1].taken) return s - 1;
    }
    if (full.load(std::memory_order_relaxed)) return -1;
    const size_t end = firstOnly ? first : order.size();
    for (; next < end; ++next)
      if (!slots[order[next]].taken) return order[next++];
    return -1;
  }
};

namespace {

// The least a cache leaves free on its disk: a twentieth of it, from 64 to 512
// MB, since Android refuses an app the last few percent of its storage.
uint64_t cacheSpare(const std::filesystem::space_info& space) {
  constexpr uint64_t kMB = uint64_t{1} << 20;
  return std::clamp<uint64_t>(space.capacity / 20, 64 * kMB, 512 * kMB);
}

// The memory the samples take, one that several share counted once.
template <typename Store>
int64_t bytesOf(const Store& store) {
  int64_t total = 0;
  std::unordered_set<const SampleBuffer*> counted;
  for (const auto& [id, buf] : store) {
    (void)id;
    if (buf != nullptr && counted.insert(buf.get()).second) total += buf->residentBytes();
  }
  return total;
}

// A cache as it is written: its head, each sample as it comes, then those
// that share another's frames, and the index of them all.
class CacheFile {
 public:
  CacheFile(const std::string& path, uint32_t version, const std::string& fingerprint)
      : os_(mp::pathOf(path), std::ios::binary | std::ios::trunc), version_(version) {
    os_.write(kCacheMagic, 4);
    putPod(os_, version);
    putStr(os_, fingerprint);
    countAt_ = os_.tellp();
    putPod<uint64_t>(os_, 0);  // how many samples: known at the end
  }
  bool good() const { return static_cast<bool>(os_); }

  // Whether another sample's frames, written already, are this one's too. A
  // buffer several share is written once; the others follow it at the end,
  // each as its id, -1 for its length, and the id it shares with (#639).
  bool shares(Id id, const SampleBuffer* buf) {
    const auto [first, isNew] = writtenAs_.emplace(buf, id);
    if (!isNew) sharing_.emplace_back(id, first->second);
    return !isNew;
  }

  // One sample, and the bytes its frames took. `from` stays as it is until
  // finish(): the index tells of it.
  uint64_t add(Id id, const SampleBuffer& from) {
    const int64_t at = static_cast<int64_t>(os_.tellp());
    putPod<uint32_t>(os_, static_cast<uint32_t>(id));
    putFacts(os_, from, version_);
    const char* data = nullptr;
    uint64_t bytes = 0;
    if (from.coded != nullptr) {
      // The width it was coded at and where each block starts, then the
      // blocks themselves as the data.
      const SplitRiceStream& c = *from.coded;
      putPod<uint8_t>(os_, static_cast<uint8_t>(c.bitDepth));
      putPod<uint64_t>(os_, static_cast<uint64_t>(c.blockOffsets.size()));
      os_.write(reinterpret_cast<const char*>(c.blockOffsets.data()),
                static_cast<std::streamsize>(c.blockOffsets.size() * sizeof(uint32_t)));
      // Lossy: the shift of each run of frames.
      if (!c.shifts.empty()) {
        putPod<uint64_t>(os_, static_cast<uint64_t>(c.shifts.size()));
        os_.write(reinterpret_cast<const char*>(c.shifts.data()), static_cast<std::streamsize>(c.shifts.size()));
      }
      data = reinterpret_cast<const char*>(c.data.data());
      bytes = c.data.size();
    } else if (!from.pcm24.empty()) {
      data = reinterpret_cast<const char*>(from.pcm24.data());
      bytes = from.pcm24.size() * sizeof(Pcm24);
    } else if (!from.pcm16.empty()) {
      data = reinterpret_cast<const char*>(from.pcm16.data());
      bytes = from.pcm16.size() * sizeof(int16_t);
    } else if (!from.pcm20.empty()) {
      data = reinterpret_cast<const char*>(from.pcm20.data());
      bytes = from.pcm20.size() * sizeof(Pcm20);
    } else {
      data = reinterpret_cast<const char*>(from.frames.data());
      bytes = from.frames.size() * sizeof(float);
    }
    putPod<uint64_t>(os_, bytes);
    // Summed and written piece by piece, each still in the processor's cache.
    constexpr uint64_t kPiece = 256 * 1024;
    CacheSum sum(bytes);
    for (uint64_t i = 0; i < bytes; i += kPiece) {
      const uint64_t n = std::min(kPiece, bytes - i);
      sum.add(data + i, n);
      os_.write(data + i, static_cast<std::streamsize>(n));
    }
    putPod<uint64_t>(os_, sum.value());
    putTail(os_, from);
    index_.push_back({id, at, 0, bytes, &from});
    return bytes;
  }

  // The rest of a cache that is `whole`, and the file closed either way: its
  // size, or nothing when it did not come to be. The last bytes leave the
  // stream's buffer here: a disk that fills on them fails the write as surely
  // as one that fills halfway.
  std::optional<int64_t> finish(bool whole) {
    int64_t size = 0;
    if (whole && os_) {
      for (const auto& [id, sharedWith] : sharing_) {
        putPod<uint32_t>(os_, static_cast<uint32_t>(id));
        putPod<int64_t>(os_, -1);
        putPod<uint32_t>(os_, static_cast<uint32_t>(sharedWith));
        index_.push_back({id, -1, sharedWith, 0, nullptr});
      }
      putIndex(os_, index_, version_);
      size = static_cast<int64_t>(os_.tellp());
      os_.seekp(countAt_);
      putPod<uint64_t>(os_, static_cast<uint64_t>(index_.size()));
      os_.flush();
    }
    whole = whole && static_cast<bool>(os_);
    os_.close();
    if (!whole || os_.fail()) return std::nullopt;
    return size;
  }

 private:
  std::ofstream os_;
  uint32_t version_;
  std::streampos countAt_;
  std::unordered_map<const SampleBuffer*, Id> writtenAs_;
  std::vector<std::pair<Id, Id>> sharing_;
  std::vector<IndexEntry> index_;
};

}  // namespace

bool SampleLibrary::writeCache(const Store& store, const std::string& fingerprint,
                               const std::string& path) const {
  if (path.empty()) return false;

  std::error_code ec;
  const auto dir = mp::pathOf(path).parent_path();
  std::filesystem::create_directories(dir, ec);
  constexpr uint64_t kMB = uint64_t{1} << 20;

  // How much there is to write, so the status line can say how far along
  // it is and how long is left: on a large organ this takes minutes.
  const int64_t total = bytesOf(store);
  cacheTotal_ = total;

  // Room for it, before a byte is written: a cache the disk cannot hold ran
  // for most of a minute on a phone and then failed. The file at `path` goes
  // in any case, replaced by this one -- it holds another organ, or these
  // samples at other settings, or this load would have read it -- so its
  // room counts, and it is removed first when the disk needs it.
  {
    std::error_code spaceError;
    const auto space = std::filesystem::space(dir, spaceError);
    if (!spaceError && space.capacity > 0) {
      const uint64_t spare = cacheSpare(space);
      // Each sample's description, its checksum and a streamed tail's path.
      const uint64_t needed = static_cast<uint64_t>(total) + store.size() * 512 + spare;
      // And a part file a crash left, which the write starts by emptying.
      std::error_code sizeError, partError;
      const uint64_t old = std::filesystem::file_size(mp::pathOf(path), sizeError);
      const uint64_t part = std::filesystem::file_size(mp::pathOf(path + ".part"), partError);
      const uint64_t replaced = (sizeError ? 0 : old) + (partError ? 0 : part);
      if (space.available < needed) {
        if (space.available + replaced < needed) {
          juce::Logger::writeToLog("cache: not written: it needs " + juce::String(needed / kMB) +
                                   " MB with " + juce::String(spare / kMB) + " MB left over, and " +
                                   juce::String((space.available + replaced) / kMB) +
                                   " MB is free");
          cacheFailure_ = CacheFailure::DiskFull;
          return false;
        }
        std::filesystem::remove(mp::pathOf(path), ec);
        juce::Logger::writeToLog("cache: the cache it replaces removed first, " +
                                 juce::String(replaced / kMB) + " MB, to make room");
      }
    }
  }

  // Written beside and moved into place, so an interrupted write leaves the
  // old cache rather than a half one that passes its own length checks.
  const std::string tmp = path + ".part";
  bool cut = false;  // the load ended without a sample
  // A write that fails, on a full disk most often, takes its part file with
  // it: left behind, it kept the disk full and the settings unsaved (#519).
  // The disk is full when the system says so, or when it has under 64 MB:
  // the space is read while the part file still holds it, since once it is
  // removed the disk that just filled up shows the room the cache took.
  // `why` is the error the call gave, or none: a stream says only that it
  // failed, and leaves the system's errno.
  const auto failed = [&](std::error_code why) {
    if (!why && errno != 0) why = std::error_code(errno, std::generic_category());
    std::error_code spaceError;
    const auto space = std::filesystem::space(dir, spaceError);
    std::error_code removeError;
    std::filesystem::remove(mp::pathOf(tmp), removeError);
    if (cacheStop_.load() || cut) return false;
    bool full = why == std::errc::no_space_on_device;
#ifdef EDQUOT
    full = full || why == std::error_condition(EDQUOT, std::generic_category());
#endif
    full = full || (!spaceError && space.available < 64 * kMB);
    cacheFailure_ = full ? CacheFailure::DiskFull : CacheFailure::Failed;
    juce::Logger::writeToLog("cache: the write stopped at " +
                             juce::String(cacheDone_.load() / static_cast<int64_t>(kMB)) + " of " +
                             juce::String(total / static_cast<int64_t>(kMB)) + " MB: " +
                             (why ? juce::String(why.message()) : juce::String("no reason given")) +
                             (spaceError ? juce::String()
                                         : ", " + juce::String(space.available / kMB) + " MB free"));
    return false;
  };
  {
    errno = 0;
    // A library that retunes nothing writes the layout it always wrote, so
    // the caches there are stay good; one that does adds each sample's ratio.
    // So does one with a loop's fade in some sample's frames (alignLoops).
    // While samples are still on their way in, whether one will hold shelves or
    // a fade is not known yet: the layout with room for them serves either way.
    const bool coming = cacheFill_ != nullptr && cacheFill_->left.load() > 0;
    bool shelves = coming && bakeShelves_ != nullptr;
    bool faded = coming && loopFadeMs_ != nullptr;
    for (const auto& [id, buf] : store) {
      if (buf == nullptr || !buf->here()) continue;
      shelves = shelves || buf->shelfBaked;
      faded = faded || buf->loopFadeBaked > 0;
    }
    const uint32_t version = shelves ? kCacheVersionShelves : bakes() || faded ? kCacheVersionBaked : kCacheVersion;
    CacheFile file(tmp, version, fingerprint);
    if (!file.good()) return failed({});

    int64_t done = 0;
    std::vector<std::shared_ptr<SampleBuffer>> read;  // here, for the cache alone
    LoadRoom room;
    // In the order a load wants them, so a disk reads straight on.
    std::vector<const Store::value_type*> inOrder;
    inOrder.reserve(store.size());
    {
      std::unordered_set<Id> placed;
      for (const auto& tier : loadOrder_.tiers)
        for (const Id id : tier)
          if (const auto it = store.find(id); it != store.end() && placed.insert(id).second) inOrder.push_back(&*it);
      for (const auto& held : store)
        if (placed.count(held.first) == 0) inOrder.push_back(&held);
    }
    for (const auto* held : inOrder) {
      const Id id = held->first;
      const auto& buf = held->second;
      if (buf == nullptr) continue;
      if (file.shares(id, buf.get())) continue;
      // While the organ plays, the write waits for silence: it is not let near
      // the sound at all.
      while (cacheWhilePlaying_ && playing() && !cacheStop_.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      // One still on its way in is written as it arrives. The load that ends
      // without it leaves no cache.
      // With the memory full, one that stays on the disk is read here, for the
      // cache alone, and let go once it is written.
      std::shared_ptr<SampleBuffer> aside;
      while (!buf->here() && aside == nullptr && !cacheStop_.load() && !cut) {
        const Fill* const fill = cacheFill_.get();
        cut = fill == nullptr || fill->stop.load() || fill->damaged.load() > 0;
        if (!cut && fill->full.load() && fill->fromFiles())
          cut = !readJob(*fill, buf->coming, room, aside);
        else
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      if (cacheStop_.load() || cut) break;
      const SampleBuffer* const from = aside != nullptr ? aside.get() : buf.get();
      done += static_cast<int64_t>(file.add(id, *from));
      cacheDone_ = done;

      if (aside != nullptr) {
        // The index asks at the end what it was, not for its sound.
        if (aside->coded != nullptr) {
          auto small = std::make_shared<SplitRiceStream>();
          small->bitDepth = aside->coded->bitDepth;
          if (!aside->coded->shifts.empty()) small->shifts.assign(1, aside->coded->shifts.front());
          aside->coded = std::move(small);
        }
        const auto shorten = [](auto& v) {
          if (v.empty()) return;
          std::remove_reference_t<decltype(v)> one(v.begin(), v.begin() + 1);
          v.swap(one);
        };
        shorten(aside->pcm16);
        shorten(aside->pcm24);
        shorten(aside->pcm20);
        shorten(aside->frames);
        read.push_back(aside);
      }
      if (!file.good()) break;
    }
    const auto size = file.finish(!cacheStop_.load() && !cut);
    if (!size.has_value()) return failed({});
    cacheWritten_ = *size;
  }

  std::filesystem::rename(mp::pathOf(tmp), mp::pathOf(path), ec);
  if (ec) return failed(ec);
  return true;
}

// `in`: the samples there are, of `bytes` in all by the end. Not for a small
// organ, written in a second. Nor without room to spare in memory, where what
// is written waits for the disk, or on the disk; there the write after the
// load says why.
void SampleLibrary::startBeside(const Store& in, int64_t bytes, const std::string& fingerprint, LoadProgress* progress) {
  if (bytes < cachePace_.besideFrom || (progress != nullptr && !progress->fitsFree(bytes + bytes / 4 - bytesOf(in)))) return;
  const std::string path = cachePath();
  std::error_code ec;
  const auto dir = mp::pathOf(path).parent_path();
  std::filesystem::create_directories(dir, ec);
  const auto space = std::filesystem::space(dir, ec);
  if (path.empty() || ec || space.available < static_cast<uint64_t>(bytes + bytes / 8) + cacheSpare(space)) return;
  auto beside = std::make_shared<Beside>();
  for (const auto& [id, buffer] : in) beside->in.emplace_back(id, buffer);
  // Whether a sample will hold shelves or a loop's fade is not known yet: the
  // layout with room for them serves either way.
  beside->version = bakeShelves_ != nullptr                  ? kCacheVersionShelves
                    : bakes() || loopFadeMs_ != nullptr ? kCacheVersionBaked
                                                             : kCacheVersion;
  beside->fingerprint = fingerprint;
  cacheTotal_ = bytes;
  cacheDone_ = 0;
  cacheThread_ = std::thread([this, beside, path] {
    runBehindTheDesktop();
    bool saved = false;
    try {
      saved = writeBeside(*beside, path);
    } catch (...) {
      // As in runCacheWrite.
    }
    if (!saved) {
      std::error_code removeError;
      std::filesystem::remove(mp::pathOf(path + ".part"), removeError);
    }
    std::shared_ptr<const Store> whole;
    {
      const std::lock_guard<std::mutex> lock(beside->mutex);
      beside->over = true;
      beside->in.clear();
      whole = std::move(beside->whole);
    }
    // Not to be kept, or over before the load was: then the load sees to it.
    if (whole != nullptr) runCacheWrite(*whole, beside->fingerprint, path, saved);
  });
  beside_ = std::move(beside);
}

bool SampleLibrary::writeBeside(Beside& from, const std::string& path) const {
  constexpr uint64_t kAskEvery = uint64_t{256} << 20;
  const std::string tmp = path + ".part";
  const auto dir = mp::pathOf(path).parent_path();
  std::vector<std::shared_ptr<const SampleBuffer>> written;  // the index tells of them at the end
  CacheFile file(tmp, from.version, from.fingerprint);
  bool whole = false, behind = false;
  for (uint64_t unasked = 0; file.good() && !cacheStop_.load();) {
    std::pair<Id, std::shared_ptr<const SampleBuffer>> next;
    bool played = false;
    {
      std::unique_lock<std::mutex> lock(from.mutex);
      from.changed.wait_for(lock, std::chrono::milliseconds(100), [&] { return !from.in.empty() || from.ended; });
      played = from.ended && cacheWhilePlaying_;
      if (from.in.empty()) {
        if (!from.ended) continue;
        whole = from.whole != nullptr;
        break;
      }
      next = std::move(from.in.front());
      from.in.pop_front();
    }
    // What the load left to write while the organ plays waits for silence, as
    // any cache write does then (writeCache).
    if (played && !behind) runInTheBackground();
    behind = played;
    while (played && playing() && !cacheStop_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (file.shares(next.first, next.second.get())) continue;
    const uint64_t bytes = file.add(next.first, *next.second);
    cacheDone_ += static_cast<int64_t>(bytes);
    written.push_back(std::move(next.second));
    // The disk may fill meanwhile, with other files or a guess too low.
    if ((unasked += bytes) < kAskEvery) continue;
    unasked = 0;
    std::error_code ec;
    const auto space = std::filesystem::space(dir, ec);
    if (!ec && space.available < cacheSpare(space)) break;
  }
  const auto size = file.finish(whole);
  if (!size.has_value()) return false;
  std::error_code ec;
  std::filesystem::rename(mp::pathOf(tmp), mp::pathOf(path), ec);
  if (ec) return false;
  cacheWritten_ = *size;
  return true;
}

// The load is over. With `whole` the cache beside it is finished on its own,
// and true; otherwise it is stopped and thrown away: not to be kept, over
// already, or of files that turned out to serve one device rate only. False
// too when there is none.
bool SampleLibrary::endBeside(std::shared_ptr<const Store> whole, const std::string& fingerprint) {
  const auto beside = std::exchange(beside_, nullptr);
  if (beside == nullptr) return false;
  bool goesOn = false;
  {
    const std::lock_guard<std::mutex> lock(beside->mutex);
    goesOn = whole != nullptr && !beside->over && fingerprint == beside->fingerprint;
    beside->ended = true;
    if (goesOn) {
      cacheTotal_ = bytesOf(*whole);
      beside->whole = std::move(whole);
      cacheWriting_.store(true);
    }
  }
  beside->changed.notify_one();
  if (!goesOn) finishCacheWrite(true);
  return goesOn;
}

bool SampleLibrary::readCache(Store& out, const std::string& fingerprint,
                              LoadProgress* progress, std::string* why,
                              const std::function<std::string()>& earlier, bool filesAway, bool* recoded,
                              const std::string& bothRates) {
  const auto passedOver = [why](std::string reason) {
    if (why != nullptr) *why = std::move(reason);
    return false;
  };
  const std::string path = cachePath();
  if (path.empty()) return passedOver("the cache is off");
  std::ifstream is(mp::pathOf(path), std::ios::binary);
  if (!is) return passedOver("there is no cache at " + path);

  char magic[4] = {};
  is.read(magic, 4);
  if (!is || std::memcmp(magic, kCacheMagic, 4) != 0)
    return passedOver(path + " is not a sample cache");
  uint32_t version = 0;
  if (!getPod(is, version) || (version != kCacheVersion && version != kCacheVersionBaked &&
                                     version != kCacheVersionShelves))
    return passedOver(path + " was written by another version of Masterpiece");
  std::string got;
  if (!getStr(is, got)) return passedOver(path + " is damaged");
  // A cache from an earlier release serves on while every file in its sample
  // folders stands as it was; the next cache written for the organ carries
  // the new stamp.
  // With none of those files there, none of them can have changed: the cache
  // of this definition at these settings is what plays. So an organ kept as a
  // portable copy plays with its drive unplugged.
  const auto butFiles = [](std::string s) {
    for (const char* tag : {"|n", "|f"})
      for (auto at = s.find(tag); at != std::string::npos; at = s.find(tag, at + 1)) {
        const auto end = std::min(s.find('|', at + 1), s.size());
        const bool stamp = end > at + 2 && s.find_first_not_of("0123456789-", at + 2) >= end;
        if (stamp) return s.erase(at, end - at);
      }
    return s;
  };
  // The compression's own mark, "|z8", and the rest of the fingerprint.
  const auto compression = [](const std::string& s) {
    const auto at = s.find("|z");
    return at == std::string::npos ? std::string() : s.substr(at, std::min(s.find('|', at + 1), s.size()) - at);
  };
  const bool serves = !bothRates.empty() && got.find("|b" + std::to_string(static_cast<int64_t>(sharedRate(bakeRate_))) + "e:") != std::string::npos;
  servesBothRates_.store(serves);
  const auto same = [&](const auto& but) {
    const std::string a = but(got), b = but(serves ? bothRates : fingerprint);
    return a == b || (filesAway && butFiles(a) == butFiles(b)) ||
           (earlier && got.find("|f") != std::string::npos && a == but(earlier()));
  };
  // The same samples in another compression, or in none: read from here and
  // compressed anew, to the bit what their files would give. The cache is
  // often on a faster disk than they are (#1861). Not from a lossy one.
  // 32-bit floats are never compressed: their cache serves as it is.
  bool recode = false;
  if (!same([](const std::string& s) { return s; })) {
    const std::string was = compression(got);
    const bool otherwise = same([&](std::string s) {
      const auto mark = compression(s);
      if (!mark.empty()) s.erase(s.find(mark), mark.size());
      return s;
    });
    const bool floats = storage_ == SampleStorage::Float32;
    recode = otherwise && !floats && recoded != nullptr && codeSamples_ && codeLossy_ == LossyLevel::None &&
             was != "|z6" && was != "|z7";
    if (!recode && !(otherwise && floats))
      return passedOver(path + " " + cacheDifference(got, serves ? bothRates : fingerprint));
    if (recode)
      juce::Logger::writeToLog("cache: the same samples in another compression; compressed anew from the cache");
  }

  // This cache is this load's, and it is the organ's resident audio written
  // out, so its size is what reading it back would cost. Past the memory
  // ceiling, stop before reading any of it.
  //
  // What the system has free is asked sample by sample as the cache comes
  // in, as for samples read from their files. Asked for the whole cache at
  // once, it stopped a 24 GB Mac with 10 GB free before the first sample
  // (#1529): macOS counts the memory it can compress or page out as used.
  // A cache larger than the memory free now is passed over, and the samples
  // are read from their files, so the load keeps what fits.
  std::error_code sizeError;
  const auto cacheBytes = std::filesystem::file_size(mp::pathOf(path), sizeError);
  // With the most used samples kept, it is opened all the same, and read
  // until the memory is full.
  const int64_t ceiling = progress != nullptr ? progress->budgetBytes.load(std::memory_order_relaxed) : 0;
  const bool larger = !sizeError && progress != nullptr && loadOrder_.keepMostUsed &&
                      ((ceiling > 0 && progress->usedBytes.load(std::memory_order_relaxed) + static_cast<int64_t>(cacheBytes) > ceiling) ||
                       !progress->fitsFree(static_cast<int64_t>(cacheBytes)));
  // Compressed anew it takes other memory than its own size, counted sample by
  // sample below. One that would not fit as it is is left to the files.
  if (recode && progress != nullptr &&
      (sizeError || (ceiling > 0 && progress->usedBytes.load(std::memory_order_relaxed) + static_cast<int64_t>(cacheBytes) > ceiling) ||
       !progress->fitsFree(static_cast<int64_t>(cacheBytes))))
    return passedOver(path + " is larger than the memory");
  if (!sizeError && progress != nullptr && !larger && !recode) {
    if (!progress->chargeCeiling(static_cast<int64_t>(cacheBytes)))
      return passedOver(path + " holds " + std::to_string(cacheBytes / 1048576) +
                        " MB, more than the memory ceiling allows");
    if (!progress->fitsFree(static_cast<int64_t>(cacheBytes))) {
      progress->refund(static_cast<int64_t>(cacheBytes));
      return passedOver(path + " holds " + std::to_string(cacheBytes / 1048576) +
                        " MB, more than the memory free now: the samples are read from their files");
    }
  }

  uint64_t count = 0;
  if (!getPod(is, count) || count > 4000000ull) return false;

  bool indexed = false;
  std::string block;
  std::vector<IndexRecord> told;  // what the index says of each sample, in the file's order
  if (!sizeError) {
    const auto first = is.tellg();
    bool damaged = false;
    block = indexBlock(is, static_cast<uint64_t>(cacheBytes), damaged);
    if (damaged) return passedOver(path + " is damaged");
    indexed = !block.empty();
    if (indexed && !recode && (loadOrder_.playWhileLoading || larger) &&
        openFill(out, block, count, version, path, static_cast<uint64_t>(cacheBytes), progress, larger)) {
      cacheRead_ = static_cast<int64_t>(cacheBytes);
      return true;
    }
    if (progress != nullptr && progress->isCancelled()) return false;
    if (larger)
      return passedOver(path + " holds " + std::to_string(cacheBytes / 1048576) + " MB, more than the memory, and cannot be read in part");
    out.clear();
    is.clear();
    is.seekg(first);
    if (indexed) {
      told.reserve(static_cast<size_t>(count));
      if (!readIndex(block, count, version, static_cast<uint64_t>(cacheBytes), [&told](IndexRecord& e) {
            told.push_back(std::move(e));
            return true;
          })) {
        juce::Logger::writeToLog(kDescriptionDamaged);
        return false;
      }
    }
  }

  // From here the cache is read back, sample by sample, and the loading
  // window counts them.
  if (progress != nullptr)
    progress->beginPhase(LoadProgress::Phase::ReadingCache, static_cast<int>(count));
  // One thread at a time reads the file, always straight on, as a hard disk
  // wants it: eight at once took a quarter longer there. What a sample costs
  // beside the disk is most of the time a load takes -- its memory made, its
  // frames copied and checked -- and runs on every thread at once.
  //
  // A disk that gives the first of the cache faster than a hard disk can has
  // more to give than one reader takes. From there on each thread reads a
  // stretch of its own, where the index says it starts, straight to the
  // memory it stays in. One stretch as slow as a shared hard disk, the first
  // part having come from the system's memory, and it is one at a time again.
  constexpr uint64_t kStretch = uint64_t{16} << 20;
  constexpr double kSlowReader = 40e6;  // bytes a second
  const uint64_t fileBytes = sizeError ? 0 : static_cast<uint64_t>(cacheBytes);
  // The system's figure, asked as the cache comes in: the rest of the
  // computer may take memory meanwhile.
  const auto room = [progress](int64_t bytes) { return progress == nullptr || progress->watch(bytes); };
  std::mutex file;
  // Compressed anew, a 16-bit recording held at 24 bits changes its scale:
  // the one the index says, for the check at the end. `file` held.
  std::unordered_map<Id, float> scaleRead;
  const auto keep = [&](CacheRecord& r) {
    if (!keepRecord(r)) {
      juce::Logger::writeToLog("cache: sample " + juce::String(static_cast<int>(r.id)) +
                               " is damaged on the disk; the samples are read instead "
                               "and the cache written again");
      return false;
    }
    if (recode && (!r.buf->pcm16.empty() || !r.buf->pcm24.empty() || r.buf->coded != nullptr)) {
      const float scale = r.buf->pcmScale;
      if (r.buf->coded != nullptr && !uncodeSampleBuffer(*r.buf)) return false;
      codeSampleBuffer(*r.buf, codingLevel(), LossyLevel::None);
      if (progress != nullptr && !progress->charge(r.buf->residentBytes())) return false;
      if (r.buf->pcmScale != scale) {
        const std::lock_guard<std::mutex> lock(file);
        scaleRead[r.id] = scale;
      }
    }
    // Rebuilt rather than stored: the tail is a reader and a lambda, and
    // the only durable parts of it are the path and the two rates.
    if (r.tail.streams) attachTail(*r.buf, r.tail.path, r.tail.totalFrames, r.tail.srcRate, r.tail.dstRate, heldMono(r.id));
    return true;
  };

  uint64_t next = 0;    // the sample to read next; `file` held
  uint64_t stands = 0;  // the one `is` stands at; `file` held
  uint64_t inTurn = 0;  // read one at a time, and in how long; `file` held
  double inSeconds = 0.0;
  bool tried = false;  // `file` held
  std::atomic<bool> together{false};
  std::atomic<bool> stop{false};
  std::exception_ptr threw;  // `file` held
  Store loaded;              // `file` held
  loaded.reserve(static_cast<size_t>(count));
  std::vector<std::pair<Id, Id>> sharing;  // `file` held
  std::vector<IndexEntry> index;  // `file` held; of a file that has none yet
  if (!indexed) index.reserve(static_cast<size_t>(count));
  const int cores = static_cast<int>(std::thread::hardware_concurrency());
  // Reading alone, more than eight wait for the disk; compressing uses all.
  const int most = recode ? 32 : 8;
  const int threads = count < 32 ? 1 : loadThreads_ > 0 ? std::min(loadThreads_, most) : std::clamp(cores, 1, most);
  const auto secondsSince = [](std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
  };
  const auto work = [&] {
    std::unique_ptr<char[]> shared;
    std::ifstream own;  // this thread's own way through the file
    std::vector<std::pair<Id, std::shared_ptr<SampleBuffer>>> kept;
    CacheRecord r;
    try {
      for (;;) {
        uint64_t from = 0, to = 0;  // the stretch it reads by itself
        {
          const std::lock_guard<std::mutex> lock(file);
          if (r.buf != nullptr) kept.emplace_back(r.id, std::move(r.buf));
          for (auto& [id, buf] : kept) {
            if (beside_ != nullptr) beside_->add(id, buf);
            loaded.emplace(id, std::move(buf));
          }
          kept.clear();
          if (stop.load(std::memory_order_relaxed) || next >= count) return;
          const bool stretch = together.load(std::memory_order_relaxed) && told[next].at >= 0;
          if (progress != nullptr && (stretch || (next & 63) == 0)) {
            progress->done.store(static_cast<int>(next), std::memory_order_relaxed);
            progress->waitWhileHeld();
            if (progress->isCancelled()) {
              stop.store(true, std::memory_order_relaxed);
              return;
            }
          }
          if (stretch) {
            from = next;
            for (uint64_t bytes = 0; next < count && told[next].at >= 0 && bytes < kStretch; ++next)
              bytes += told[next].bytes;
            to = next;
          } else if (indexed && told[next].at < 0) {
            sharing.emplace_back(told[next].id, told[next].sharedWith);
            ++next;
            continue;
          } else {
            if (indexed && stands != next) is.seekg(told[next].at);
            stands = ++next;
            const int64_t at = indexed ? 0 : static_cast<int64_t>(is.tellg());
            const auto started = std::chrono::steady_clock::now();
            if (!readRecord(is, version, fileBytes, r, shared, room)) {
              stop.store(true, std::memory_order_relaxed);
              return;
            }
            inSeconds += secondsSince(started);
            inTurn += r.bytes;
            if (!indexed) index.push_back({r.id, r.buf == nullptr ? -1 : at, r.sharedWith, r.bytes, nullptr});
            if (r.buf == nullptr) {
              sharing.emplace_back(r.id, r.sharedWith);
              continue;
            }
            if (indexed && threads > 1 && !tried && inTurn >= static_cast<uint64_t>(cachePace_.readTrial)) {
              tried = true;
              together.store(static_cast<double>(inTurn) > cachePace_.fastDisk * inSeconds, std::memory_order_relaxed);
              // Compressed anew it is written anew, beside the reading. At
              // most as large as it was.
              if (recode && together.load(std::memory_order_relaxed))
                startBeside(loaded, static_cast<int64_t>(cacheBytes), serves ? bothRates : fingerprint, progress);
            }
          }
        }
        if (to > from) {
          if (!own.is_open()) own.open(mp::pathOf(path), std::ios::binary);
          own.seekg(told[from].at);
          double reading = 0.0;
          uint64_t bytes = 0;
          for (uint64_t i = from; i < to && !stop.load(std::memory_order_relaxed); ++i) {
            const auto started = std::chrono::steady_clock::now();
            const bool read = readRecord(own, version, fileBytes, r, shared, room, true) && r.buf != nullptr;
            reading += secondsSince(started);
            bytes += r.bytes;
            if (!read || !keep(r)) {
              stop.store(true, std::memory_order_relaxed);
              return;
            }
            kept.emplace_back(r.id, std::move(r.buf));
          }
          if (static_cast<double>(bytes) < kSlowReader * reading) together.store(false, std::memory_order_relaxed);
          continue;
        }
        if (!keep(r)) {
          stop.store(true, std::memory_order_relaxed);
          return;
        }
      }
    } catch (...) {
      const std::lock_guard<std::mutex> lock(file);
      if (threw == nullptr) threw = std::current_exception();
      stop.store(true, std::memory_order_relaxed);
    }
  };
  if (threads <= 1) {
    work();
  } else {
    std::vector<std::thread> pool;
    pool.reserve(static_cast<size_t>(threads - 1));
    for (int t = 1; t < threads; ++t)
      pool.emplace_back([&] {
        runBehindTheDesktop();
        work();
      });
    work();
    for (auto& t : pool) t.join();
  }
  if (threw != nullptr) std::rethrow_exception(threw);
  if (stop.load()) return false;
  for (const auto& [id, sharedWith] : sharing) {
    const auto it = loaded.find(sharedWith);
    if (it == loaded.end()) return false;
    auto buffer = it->second;
    if (beside_ != nullptr) beside_->add(id, buffer);
    loaded.emplace(id, std::move(buffer));
  }
  if (indexed && !std::all_of(told.begin(), told.end(), [&loaded, &scaleRead](const IndexRecord& e) {
        const auto it = loaded.find(e.id);
        if (it == loaded.end()) return false;
        if (const auto was = scaleRead.find(e.id); was != scaleRead.end() && e.buf != nullptr) {
          if (e.buf->pcmScale != was->second) return false;
          e.buf->pcmScale = it->second->pcmScale;
        }
        if (e.buf != nullptr) return sameFacts(*e.buf, *it->second);
        const auto other = loaded.find(e.sharedWith);
        return other != loaded.end() && other->second == it->second;
      })) {
    juce::Logger::writeToLog(kDescriptionDamaged);
    return false;
  }
  if (!recode) cacheRead_ = indexed ? static_cast<int64_t>(cacheBytes) : static_cast<int64_t>(is.tellg());
  out = std::move(loaded);
  is.close();
  if (recode) {
    *recoded = true;
    dropFromFileCache(path);
    return true;
  }
  // Written by a version that made no index: it gets one now, and the next
  // load can be played from its first seconds.
  if (!indexed) {
    for (IndexEntry& e : index)
      if (e.at >= 0) e.buf = out.at(e.id).get();
    std::ofstream os(mp::pathOf(path), std::ios::binary | std::ios::app);
    if (os) putIndex(os, index, version);
  }
  dropFromFileCache(path);
  return true;
}

bool SampleLibrary::openFill(Store& out, const std::string& index, uint64_t count, uint32_t version,
                             const std::string& path, uint64_t fileBytes, LoadProgress* progress, bool counted) {
  const auto fill = std::make_shared<Fill>();
  fill->path = path;
  fill->version = version;
  fill->counted = counted;
  if (counted) {
    fill->budget = progress->budgetBytes.load(std::memory_order_relaxed);
    fill->used.store(progress->usedBytes.load(std::memory_order_relaxed));
    fill->reserve = progress->reserveBytes;
    fill->freeMemory = progress->freeMemory;
  }
  fill->fileBytes = fileBytes;
  fill->slots.reserve(static_cast<size_t>(count));
  std::vector<std::pair<Id, Id>> sharing;
  out.reserve(static_cast<size_t>(count));
  if (!readIndex(index, count, version, fileBytes, [&](IndexRecord& e) {
        if (e.buf == nullptr) {
          sharing.emplace_back(e.id, e.sharedWith);
          return true;
        }
        SampleBuffer& buf = *e.buf;
        if (e.tail.streams) attachTail(buf, e.tail.path, e.tail.totalFrames, e.tail.srcRate, e.tail.dstRate, heldMono(e.id));
        buf.coming = static_cast<uint32_t>(fill->slots.size());
        const auto bytes = static_cast<int64_t>(e.bytes);
        buf.arrival.bytes.store(bytes, std::memory_order_relaxed);
        buf.arrival.coded.store(e.width == 4 || e.width == 5, std::memory_order_relaxed);
        buf.arrival.here.store(false, std::memory_order_relaxed);
        fill->bytesTotal += bytes;
        fill->slots.push_back({e.id, e.at, bytes, e.buf});
        out.emplace(e.id, std::move(e.buf));
        return true;
      }))
    return false;
  for (const auto& [id, sharedWith] : sharing) {
    const auto it = out.find(sharedWith);
    if (it == out.end()) return false;
    auto buf = it->second;
    out.emplace(id, std::move(buf));
  }

  fill->is.open(mp::pathOf(path), std::ios::binary);
  if (!fill->is) return false;
  return startFill(fill, out, progress, LoadProgress::Phase::ReadingCache);
}

bool SampleLibrary::openFromFiles(Store& out, const std::vector<Id>& wanted,
                                  const std::unordered_map<Id, std::vector<Id>>& sharers,
                                  const std::unordered_set<Id>& releaseIds, const OrganModel& model,
                                  int64_t maxFrames, LoopSelection loops, int threads,
                                  const std::function<bool(Id, const SampleRef&, std::filesystem::path&)>& locate,
                                  SampleLoadReport& report, std::mutex& reportMutex, LoadProgress* progress) {
  const auto fill = std::make_shared<Fill>();
  fill->maxFrames = maxFrames;
  fill->loops = loops;
  fill->as = reading();
  if (progress != nullptr) {
    fill->budget = progress->budgetBytes.load(std::memory_order_relaxed);
    fill->used.store(progress->usedBytes.load(std::memory_order_relaxed));
    fill->reserve = progress->reserveBytes;
    fill->freeMemory = progress->freeMemory;
    progress->beginPhase(LoadProgress::Phase::FindingSamples, static_cast<int>(wanted.size()));
  }
  // Every file's header: how long it is, its loops, its release marker and
  // its note, which the rest of the load and the voices ask for first.
  struct Found {
    std::shared_ptr<SampleBuffer> buf;
    FileJob job;
    int64_t bytes = 0;
  };
  std::vector<Found> found(wanted.size());
  const auto once = maxFrames > 0 ? attacksPlayedOnce(model) : std::unordered_set<Id>{};
  std::atomic<size_t> cursor{0};
  const auto readHeaders = [&] {
    LoadRoom room;
    for (;;) {
      if (progress != nullptr) {
        progress->waitWhileHeld();
        if (progress->isCancelled()) return;
      }
      const size_t i = cursor.fetch_add(1, std::memory_order_relaxed);
      if (i >= wanted.size()) return;
      if (progress != nullptr) progress->done.store(static_cast<int>(i), std::memory_order_relaxed);
      const Id id = wanted[i];
      const auto it = model.samples.find(id);
      if (it == model.samples.end() || it->second.fileName.empty()) continue;
      std::filesystem::path path;
      if (!locate(id, it->second, path)) continue;
      Found f;
      bool ok = false;
      try {
        f.job.path = mp::utf8Of(path);
        f.job.releaseOnly = releaseIds.count(id) != 0;
        f.job.mono = heldMono(id);
        f.job.shortOne = shortSamples_.count(id) != 0;
        f.job.struck = struckSamples_.count(id) != 0;
        f.job.once = once.count(id) != 0;
        f.job.loops = loopsStatedFor(model, id);
        f.job.alignFadeMs = loopFadeMs_ ? loopFadeMs_(id) : 0.0;
        // The retuning is asked now, once: its answer changes as the player
        // changes the tuning.
        Bake one;
        if (const Bake* const bake = bakeFor(id, one); bake != nullptr) {
          Bake kept = *bake;
          f.job.loopFadeMs = bake->loopFadeMs;
          if (bake->ratio) kept.ratio = [&](double note) { return f.job.ratio = bake->ratio(note); };
          if (bake->shelves) kept.shelves = [&](double note) { return f.job.shelves = bake->shelves(note); };
          ok = readFile(f.job, fill->as, kept, maxFrames, loops, room, f.buf, true, &f.bytes);
        } else {
          ok = readFile(f.job, fill->as, {}, maxFrames, loops, room, f.buf, true, &f.bytes);
        }
      } catch (const std::bad_alloc&) {
        // As in a whole load: it stops there, or counts a sample not read.
        if (progress != nullptr) {
          progress->memoryRefused();
          return;
        }
        const std::lock_guard<std::mutex> lock(reportMutex);
        ++report.failed;
        continue;
      } catch (...) {
        ok = false;
      }
      if (ok) {
        found[i] = std::move(f);
        continue;
      }
      const auto others = sharers.find(id);
      const int reads = 1 + (others == sharers.end() ? 0 : static_cast<int>(others->second.size()));
      const std::lock_guard<std::mutex> lock(reportMutex);
      if (isOtherCompressedWav(path)) {
        report.otherCompressed += reads;
        continue;
      }
      report.failed += reads;
      if (report.failedFiles.size() < 50) {
        report.failedFiles.push_back(it->second.fileName);
        report.failedWhy[it->second.fileName] = whyUnreadable(path);
      }
    }
  };
  const auto began = std::chrono::steady_clock::now();
  if (threads <= 1 || wanted.size() < 32) {
    readHeaders();
  } else {
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
      pool.emplace_back([&] {
        runBehindTheDesktop();
        readHeaders();
      });
    for (auto& t : pool) t.join();
  }
  if (progress != nullptr && progress->isCancelled()) return false;

  if (bakeRatio_) fill->bakeRate = bakeRate_;
  for (size_t i = 0; i < wanted.size(); ++i) {
    Found& f = found[i];
    if (f.buf == nullptr) continue;
    f.buf->coming = static_cast<uint32_t>(fill->slots.size());
    f.buf->arrival.bytes.store(f.bytes, std::memory_order_relaxed);
    f.buf->arrival.coded.store(codeSamples_ && storage_ != SampleStorage::Float32 &&
                                   f.buf->numChannels <= kSplitRiceMaxChannels,
                               std::memory_order_relaxed);
    f.buf->emptyRelease = f.buf->releaseHoldsNothing() ? 1 : 0;
    f.buf->arrival.here.store(false, std::memory_order_relaxed);
    fill->bytesTotal += f.bytes;
    // `at` keeps the files in the order the organ names them.
    fill->slots.push_back({wanted[i], static_cast<int64_t>(i), f.bytes, f.buf});
    fill->jobs.push_back(std::move(f.job));
    if (const auto it = sharers.find(wanted[i]); it != sharers.end())
      for (const Id other : it->second) out[other] = f.buf;
    out[wanted[i]] = std::move(f.buf);
  }
  if (fill->slots.empty()) return false;
  // Stop loading, and it does not fit: the whole load reads it, up to the
  // limit, and says what did not fit.
  if (!loadOrder_.keepMostUsed && progress != nullptr &&
      ((fill->budget > 0 && fill->used.load() + fill->bytesTotal > fill->budget) || !progress->fitsFree(fill->bytesTotal)))
    return false;
  juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(fill->slots.size())) + " sample files described in " +
                           juce::String(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(), 2) +
                           " s");
  fill->began = std::chrono::steady_clock::now();
  if (!startFill(fill, out, progress, LoadProgress::Phase::LoadingSamples)) return false;
  if (fill->cut) {
    for (auto it = out.begin(); it != out.end();)
      if (it->second->here()) ++it;
      else it = out.erase(it);
  }
  report.loaded = static_cast<int>(out.size());
  return true;
}

bool SampleLibrary::readFile(const FileJob& job, const Reading& as, const Bake& bake, int64_t maxFrames, LoopSelection loops,
                             LoadRoom& room, std::shared_ptr<SampleBuffer>& out, bool factsOnly, int64_t* bytes) const {
  std::unique_ptr<juce::AudioFormatReader> reader(room.formats.createReaderFor(juce::File(juce::String::fromUTF8(job.path.c_str()))));
  if (reader == nullptr) return false;
  stateLoops(job.loops, *reader);
  auto buffer = std::make_shared<SampleBuffer>();
  room.codes = as.codeSamples && !factsOnly;
  const bool stream = as.streamReleases && job.releaseOnly && as.releaseMaxMs == 0 && !job.shortOne;
  const int64_t head =
      stream ? std::max(as.streamHead, static_cast<int64_t>(reader->lengthInSamples) * as.streamHeadPercent / 100)
      : job.releaseOnly || job.once ? 0
                                    : maxFrames;
  const bool retunes = bake.ratio != nullptr || bake.shelves != nullptr;
  if (!readInto(*reader, room, *buffer, head, loops, as.storage, job.mono, as.loadRate, job.releaseOnly, as.releaseMaxMs,
                as.grandOrgueLoops, retunes ? &bake : nullptr, job.shortOne, job.alignFadeMs, factsOnly,
                job.struck))
    return false;
  if (bytes != nullptr) {
    SampleShape shape;
    shape.frames = static_cast<int64_t>(reader->lengthInSamples);
    shape.channels = static_cast<int>(reader->numChannels);
    shape.rate = reader->sampleRate;
    shape.bits = static_cast<int>(reader->bitsPerSample);
    shape.releaseOnly = job.releaseOnly;
    shape.keptBy = job.shortOne ? kKeptByBoth : kKeptAlways;
    *bytes = residentBytes(shape, job.mono);
  }
  if (stream) {
    const double srcRate = reader->sampleRate > 0.0 ? reader->sampleRate : buffer->sampleRate;
    const double dstRate = buffer->sampleRate;
    const auto total = static_cast<int64_t>(
        std::llround(static_cast<double>(reader->lengthInSamples) * (srcRate > 0.0 ? dstRate / srcRate : 1.0)));
    if (total > buffer->numFrames) attachTail(*buffer, job.path, total, srcRate, dstRate, job.mono);
  }
  if (!factsOnly) {
    reader.reset();
    if (!stream) dropFromFileCache(job.path);
    narrowSampleBuffer(*buffer);
    if (room.codes) codeSampleBuffer(*buffer, as.codingLevel, as.codeLossy, &room.code);
  }
  out = std::move(buffer);
  return true;
}

bool SampleLibrary::startFill(const std::shared_ptr<Fill>& fill, const Store& out, LoadProgress* progress,
                              LoadProgress::Phase phase) {
  // The order: by tier, and within one as the file has them.
  const size_t slots = fill->slots.size();
  constexpr uint32_t kUnnamed = std::numeric_limits<uint32_t>::max();
  std::vector<uint32_t> tierOf(slots, kUnnamed);
  for (size_t t = 0; t < loadOrder_.tiers.size(); ++t)
    for (const Id id : loadOrder_.tiers[t])
      if (const auto it = out.find(id); it != out.end())
        tierOf[it->second->coming] = std::min(tierOf[it->second->coming], static_cast<uint32_t>(t));
  fill->order.resize(slots);
  for (size_t i = 0; i < slots; ++i) fill->order[i] = static_cast<uint32_t>(i);
  std::sort(fill->order.begin(), fill->order.end(), [&](uint32_t a, uint32_t b) {
    return tierOf[a] != tierOf[b] ? tierOf[a] < tierOf[b] : fill->slots[a].at < fill->slots[b].at;
  });
  const auto firstTiers = static_cast<uint32_t>(std::min<size_t>(loadOrder_.beforePlaying, kUnnamed));
  while (fill->first < slots && tierOf[fill->order[fill->first]] < firstTiers) ++fill->first;
  // Not played while it loads: all of them first, or as many as fit.
  const bool whole = !loadOrder_.playWhileLoading;
  if (whole) fill->first = slots;

  fill->wanted = std::make_unique<std::atomic<bool>[]>(slots);
  fill->asked = std::make_unique<std::atomic<uint32_t>[]>(slots);
  for (size_t i = 0; i < slots; ++i) {
    fill->wanted[i].store(false, std::memory_order_relaxed);
    fill->asked[i].store(0, std::memory_order_relaxed);
  }
  fill->left.store(slots);
  fill->bytesLeft.store(fill->bytesTotal);
  fill->firstLeft.store(fill->first);
  fill->keepMost = loadOrder_.keepMostUsed;
  fill->counted = fill->counted || fill->fromFiles();

  if (progress != nullptr) progress->beginPhase(phase, static_cast<int>(fill->first));
  // From the files, a load cancelled or refused memory keeps what it read.
  fill->progress = fill->fromFiles() ? progress : nullptr;
  bool refused = false;
  const int cores = static_cast<int>(std::thread::hardware_concurrency());
  {
    std::vector<std::thread> pool;
    std::exception_ptr threw;
    std::mutex threwMutex;
    const auto work = [&] {
      try {
        runFill(*fill, true);
      } catch (const std::bad_alloc&) {
        const std::lock_guard<std::mutex> lock(threwMutex);
        if (fill->fromFiles()) refused = true;
        else if (threw == nullptr) threw = std::current_exception();
        fill->stop.store(true);
      } catch (...) {
        const std::lock_guard<std::mutex> lock(threwMutex);
        if (threw == nullptr) threw = std::current_exception();
        fill->stop.store(true);
      }
    };
    const int most = whole && fill->fromFiles() ? 32 : 8;
    const int threads = loadThreads_ > 0 ? std::min(loadThreads_, most) : std::clamp(cores, 1, most);
    for (int t = 0; t < threads; ++t)
      pool.emplace_back([&] {
        runBehindTheDesktop();
        work();
      });
    // The window counts them, and Cancel is heard, from here.
    while (fill->firstLeft.load() > 0 && !fill->stop.load() && !fill->full.load()) {
      if (progress != nullptr) {
        progress->done.store(static_cast<int>(fill->first - fill->firstLeft.load()), std::memory_order_relaxed);
        fill->held.store(progress->held.load());
        if (progress->isCancelled()) fill->stop.store(true);
      }
      // However much the first tiers hold, the organ opens after a few
      // seconds: what is left of them follows, still ahead of the rest.
      if (!whole && std::chrono::steady_clock::now() - fill->began > kLongestBeforePlaying) {
        const std::lock_guard<std::mutex> lock(fill->file);
        if (fill->next < fill->first) {
          fill->firstLeft.fetch_sub(fill->first - fill->next);
          fill->first = fill->next;
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    for (auto& t : pool) t.join();
    if (threw != nullptr) std::rethrow_exception(threw);
  }
  fill->progress = nullptr;
  if (refused && progress != nullptr) progress->memoryRefused();
  if (fill->fromFiles() && (refused || (progress != nullptr && progress->isCancelled()))) {
    fill->cut = true;
    return true;
  }
  if (fill->stop.load() || (!fill->fromFiles() && fill->damaged.load() > 0)) return false;

  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - fill->began).count();
  juce::Logger::writeToLog(juce::String(fill->fromFiles() ? "load: " : "cache: ") + juce::String(static_cast<int>(fill->first)) + " of " +
                           juce::String(static_cast<int>(slots)) + " samples in after " + juce::String(seconds, 2) +
                           " s; the rest follow while the organ plays");
  fillFailed_.store(fill->damaged.load() > 0);
  fills_.push_back(fill);
  fill_.store(fill.get(), std::memory_order_release);
  // One thread fewer than there are processors, whether keys are down or not
  // (#1861): the voices go ahead of them all (LoadPriority.h). From the cache
  // more than eight wait for the disk. All but two take idle time only.
  const int few = cores > 2 ? 2 : 1;
  const int most = std::max(few, fill->fromFiles() ? cores - 1 : std::min(cores - 1, 8));
  const auto start = [this, f = fill.get()](auto job) {
    f->threads.emplace_back([this, f, job] {
      try {
        job(*f);
      } catch (...) {
        // Memory refused, most of all. What is in stays, and is played.
        f->memoryOut.store(true);
        f->stop.store(true);
      }
      if (f->memoryOut.load() || f->damaged.load() > 0) fillFailed_.store(true);
    });
  };
  if (fill->left.load() > 0) {
    for (int t = 0; t < most; ++t)
      start([this, spare = t >= few](Fill& f) {
        if (spare) runBehindTheVoices();
        else runBehindTheDesktop();
        runFill(f, false);
      });
    if (fill->keepMost) start([this](Fill& f) { serveKeys(f); });
  }
  return true;
}

namespace {
// The cache's index says exactly what its records hold. A file's header does
// not: where a short release has died away, and where a loop joins best, are
// heard in the audio, so what the full read found takes its place.
bool sameShape(const SampleBuffer& a, const SampleBuffer& b, bool fromFiles) {
  if (fromFiles) return a.numFrames > 0 && a.numChannels == b.numChannels;
  return sameFacts(a, b);
}
void putInPlace(SampleBuffer& into, SampleBuffer& from) {
  // Only what differs is written, all of it before `here` is set.
  const auto put = [](auto& to, const auto& value) {
    if (to != value) to = value;
  };
  put(into.numFrames, from.numFrames);
  put(into.loopStart, from.loopStart);
  put(into.loopEnd, from.loopEnd);
  put(into.releaseCue, from.releaseCue);
  put(into.loopFadeBaked, from.loopFadeBaked);
  if (!std::equal(into.allLoops.begin(), into.allLoops.end(), from.allLoops.begin(), from.allLoops.end(),
                  [](const auto& a, const auto& b) { return a.start == b.start && a.end == b.end; }))
    into.allLoops = from.allLoops;
  into.pcmScale = from.pcmScale;
  into.shelfBaked = from.shelfBaked;
  into.pcm16 = std::move(from.pcm16);
  into.pcm24 = std::move(from.pcm24);
  into.pcm20 = std::move(from.pcm20);
  into.frames = std::move(from.frames);
  into.coded = std::move(from.coded);
  into.arrival.here.store(true, std::memory_order_release);
}
}  // namespace

bool SampleLibrary::readJob(const Fill& fill, size_t slot, LoadRoom& room,
                            std::shared_ptr<SampleBuffer>& out) const {
  const FileJob& job = fill.jobs[slot];
  Bake bake;
  bake.rate = fill.bakeRate;
  bake.keepHalfRate = fill.as.bakeHalfRate;
  bake.loopFadeMs = job.loopFadeMs;
  if (fill.as.retunes) bake.ratio = [&job](double) { return job.ratio; };
  if (fill.as.shelves) bake.shelves = [&job](double) { return job.shelves; };
  return readFile(job, fill.as, bake, fill.maxFrames, fill.loops, room, out, false, nullptr);
}

// The least used samples let go, until `bytes` more fit. Only in silence:
// each is first said not to be here, two blocks of audio pass, and if no
// voice sounds by then none reads it and its memory goes. A voice that
// started meanwhile keeps them all.
bool SampleLibrary::makeRoom(Fill& fill, int64_t bytes) {
  if (cacheWriting_.load() || (cacheBusy_ && cacheBusy_())) return false;
  std::vector<uint32_t> going;
  int64_t freed = 0;
  {
    const std::lock_guard<std::mutex> lock(fill.file);
    while (!fill.held_.empty() && freed < bytes) {
      const uint32_t slot = fill.held_.front();
      fill.held_.pop_front();
      freed += fill.leave(slot);
      going.push_back(slot);
    }
  }
  if (going.empty()) return false;
  const uint64_t from = blockCount_ ? blockCount_() : 0;
  bool quiet = false;
  for (int waited = 0; waited < 200 && !fill.stop.load() && !rendering_.load(); ++waited) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (cacheBusy_ && cacheBusy_()) break;
    if (blockCount_ ? blockCount_() >= from + 3 : waited >= 5) {
      quiet = !(cacheBusy_ && cacheBusy_());
      break;
    }
  }
  // A cache write that began meanwhile may be reading one of them.
  quiet = quiet && !cacheWriting_.load();
  if (quiet && beforeFree_) beforeFree_();
  const std::lock_guard<std::mutex> lock(fill.file);
  if (!quiet) {
    for (auto it = going.rbegin(); it != going.rend(); ++it) {
      fill.slots[*it].buf->arrival.here.store(true, std::memory_order_release);
      fill.held_.push_front(*it);
    }
    return false;
  }
  for (const uint32_t slot : going) fill.letGo(slot);
  fill.used.fetch_sub(freed);
  return true;
}

// The same for a render that waits here meanwhile, sounding or not: its
// voices stand still, and say which samples they read.
bool SampleLibrary::letGoUnread(Fill& fill, int64_t bytes, const Readers& reading) {
  // The cache being written reads them too.
  while (cacheWriting_.load() && !fill.stop.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  std::unordered_set<const SampleBuffer*> read;
  reading(read);
  std::vector<uint32_t> going;
  int64_t freed = 0;
  {
    const std::lock_guard<std::mutex> lock(fill.file);
    std::deque<uint32_t> kept;
    while (!fill.held_.empty() && freed < bytes) {
      const uint32_t slot = fill.held_.front();
      fill.held_.pop_front();
      if (read.count(fill.slots[slot].buf.get()) != 0) {
        kept.push_back(slot);
        continue;
      }
      freed += fill.leave(slot);
      going.push_back(slot);
    }
    fill.held_.insert(fill.held_.begin(), kept.begin(), kept.end());
  }
  if (going.empty()) return false;
  // As above: the window adds up the samples' sizes now and then.
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  if (beforeFree_) beforeFree_();
  const std::lock_guard<std::mutex> lock(fill.file);
  for (const uint32_t slot : going) fill.letGo(slot);
  fill.used.fetch_sub(freed);
  return true;
}

SampleLibrary::Came SampleLibrary::bringIn(Fill& fill, size_t slot, LoadRoom& work,
                                           const std::function<bool(int64_t)>& room) {
  Fill::Slot& s = fill.slots[slot];
  const auto within = [&](int64_t bytes) { return fill.budget <= 0 || fill.used.load() + bytes <= fill.budget; };
  const auto noRoom = [&] {
    const std::lock_guard<std::mutex> lock(fill.file);
    s.taken = false;
    return Came::NoRoom;
  };
  // Its size here is an estimate. With nothing left to let go it is read
  // all the same, and weighed below for what it really takes.
  const auto nothingHeld = [&] {
    const std::lock_guard<std::mutex> lock(fill.file);
    return fill.held_.empty();
  };
  if (!fill.fits(s.bytes, 0) && (!room(s.bytes + fill.aside() / 2) || !within(s.bytes)) && !nothingHeld())
    return noRoom();
  bool read = false;
  CacheRecord r;
  if (fill.fromFiles()) {
    // A file that throws costs its own sample; refused memory, the thread.
    try {
      read = readJob(fill, slot, work, r.buf);
    } catch (const std::bad_alloc&) {
      throw;
    } catch (...) {
    }
  } else {
    std::unique_ptr<char[]> shared;
    {
      const std::lock_guard<std::mutex> lock(fill.file);
      fill.is.clear();
      fill.is.seekg(static_cast<std::streamoff>(s.at));
      read = readRecord(fill.is, fill.version, fill.fileBytes, r, shared, [](int64_t) { return true; }) &&
             r.id == s.id && r.buf != nullptr;
    }
    read = read && keepRecord(r) && r.buf->pcmScale == s.buf->pcmScale;
  }
  if (!read || !sameShape(*r.buf, *s.buf, fill.fromFiles())) {
    // Left taken: a damaged sample is not read over and over.
    if (fill.damaged.fetch_add(1) == 0) fillFailed_.store(true);
    return Came::Damaged;
  }
  // Its size was an estimate until now: room for what it really takes.
  const int64_t takes = r.buf->residentBytes();
  if (!within(takes) && (!room(fill.used.load() + takes - fill.budget) || !within(takes))) return noRoom();
  const std::lock_guard<std::mutex> lock(fill.file);
  fill.used.fetch_add(takes);
  putInPlace(*s.buf, *r.buf);
  fill.held_.push_back(static_cast<uint32_t>(slot));
  fill.left.fetch_sub(1);
  fill.bytesLeft.fetch_sub(s.bytes);
  return Came::Yes;
}

bool SampleLibrary::bring(Id sampleId, const Readers& reading) {
  Fill* const fill = fill_.load(std::memory_order_acquire);
  const SampleBuffer* const buf = describe(sampleId);
  if (fill == nullptr || buf == nullptr || !fill->full.load() || fill->stop.load()) return false;
  const std::lock_guard<std::mutex> turn(fill->turn);
  if (buf->here()) return true;
  const auto slot = static_cast<size_t>(buf->coming);
  if (slot >= fill->slots.size() || fill->slots[slot].buf.get() != buf) return false;
  const auto taken = [&](bool now) {
    const std::lock_guard<std::mutex> lock(fill->file);
    return std::exchange(fill->slots[slot].taken, now);
  };
  if (taken(true)) return false;  // damaged
  try {
    if (fill->work == nullptr) fill->work = std::make_unique<LoadRoom>();
    return bringIn(*fill, slot, *fill->work, [&](int64_t bytes) { return letGoUnread(*fill, bytes, reading); }) == Came::Yes;
  } catch (...) {
    taken(false);  // memory refused
    return false;
  }
}

void SampleLibrary::keepMostUsed(Fill& fill, LoadRoom& work) {
  while (!fill.stop.load()) {
    // A render that reads for itself: nothing to do beside it. The first
    // samples come in all the same, finishFill() waits for them.
    if (rendering_.load() && fill.settled.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
      continue;
    }
    const std::lock_guard<std::mutex> turn(fill.turn);
    int64_t slot = -1;
    if (!fillHeld_.load()) {
      const std::lock_guard<std::mutex> lock(fill.file);
      // Those before it are in by now, or had no room.
      if (fill.askedTaken >= fill.settleAt) fill.settled.store(true);
      slot = fill.take(false);
      if (slot >= 0) fill.slots[static_cast<size_t>(slot)].taken = true;
    }
    if (slot < 0) {
      fill.settled.store(true);
      // Nothing asked for: the room kept for such samples made good again.
      // The budget only: what the system says is free need not rise as
      // memory is given back, and everything would go.
      if (fill.budget > 0 && fill.used.load() + fill.aside() / 2 > fill.budget) makeRoom(fill, fill.aside() / 2);
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
      continue;
    }
    // Without room it is asked for again as long as its key is down.
    if (bringIn(fill, static_cast<size_t>(slot), work, [&](int64_t bytes) { return makeRoom(fill, bytes); }) == Came::NoRoom)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

void SampleLibrary::runFill(Fill& fill, bool firstOnly) {
  LoadRoom work;
  std::unique_ptr<char[]> shared;
  CacheRecord r;
  const auto room = [](int64_t) { return true; };  // the whole cache was asked for before it was opened
  // Counted while it reads ahead of the keys, for serveKeys() to wait for.
  struct Working {
    std::atomic<int>* count;
    void done() {
      if (count != nullptr) count->fetch_sub(1);
      count = nullptr;
    }
    ~Working() { done(); }
  } working{firstOnly ? nullptr : &fill.working};
  if (!firstOnly) fill.working.fetch_add(1);
  for (;;) {
    while ((firstOnly ? fill.held.load() : fillHeld_.load()) && !fill.stop.load() && !fill.full.load())
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (firstOnly && fill.progress != nullptr && fill.progress->isCancelled()) fill.stop.store(true);
    if (fill.stop.load()) return;
    int64_t slot = -1;
    bool read = false;
    {
      const std::lock_guard<std::mutex> lock(fill.file);
      if (!firstOnly && fill.full.load()) break;
      slot = fill.take(firstOnly);
      if (slot < 0) return;
      Fill::Slot& s = fill.slots[static_cast<size_t>(slot)];
      s.taken = true;
      if (!fill.fromFiles()) {
        fill.is.clear();
        if (static_cast<int64_t>(fill.is.tellg()) != s.at) fill.is.seekg(static_cast<std::streamoff>(s.at));
        read = readRecord(fill.is, fill.version, fill.fileBytes, r, shared, room) && r.id == s.id && r.buf != nullptr;
      }
    }
    Fill::Slot& s = fill.slots[static_cast<size_t>(slot)];
    SampleBuffer& into = *s.buf;
    if (fill.fromFiles()) {
      r = CacheRecord{};
      // A file that throws costs its own sample; refused memory, the load.
      try {
        read = readJob(fill, static_cast<size_t>(slot), work, r.buf);
      } catch (const std::bad_alloc&) {
        throw;
      } catch (...) {
        read = false;
      }
    } else {
      read = read && keepRecord(r) && r.buf->pcmScale == into.pcmScale;
    }
    if (read && fill.counted) {
      const int64_t bytes = r.buf->residentBytes();
      bool fitted;
      {
        // Asked and charged together, or threads pass the budget between them.
        const std::lock_guard<std::mutex> lock(fill.file);
        fitted = fill.fits(bytes, fill.keepMost ? fill.aside() : 0);
        if (fitted) fill.used.fetch_add(bytes);
      }
      if (!fitted) {
        const bool first = !(fill.keepMost ? fill.full : fill.memoryOut).exchange(true);
        if (first)
          juce::Logger::writeToLog("load: the memory is full; " + juce::String(static_cast<int>(fill.left.load())) +
                                   (fill.keepMost ? " samples stay on the disk until a key asks for one" : " samples stay out"));
        if (!fill.keepMost) {
          fill.stop.store(true);
          return;
        }
        // Back in its place, for a key to ask for.
        const std::lock_guard<std::mutex> lock(fill.file);
        s.taken = false;
        fill.late.push_back(static_cast<uint32_t>(slot));
        break;
      }
    }
    if (read && sameShape(*r.buf, into, fill.fromFiles())) {
      putInPlace(into, *r.buf);
    } else {
      fill.damaged.fetch_add(1);
      juce::Logger::writeToLog(fill.fromFiles()
                                   ? "load: could not be read: " + juce::String::fromUTF8(fill.jobs[static_cast<size_t>(slot)].path.c_str())
                                   : "cache: sample " + juce::String(static_cast<int>(s.id)) + " is damaged on the disk");
      if (firstOnly && !fill.fromFiles()) {
        fill.stop.store(true);
        return;
      }
    }
    if (firstOnly) fill.firstLeft.fetch_sub(1);
    fill.bytesLeft.fetch_sub(s.bytes);
    if (fill.left.fetch_sub(1) != 1) continue;
    // The last one: the file is done with. A damaged one goes, and the next
    // load reads the samples and writes it again.
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - fill.began).count();
    if (fill.fromFiles()) {
      juce::Logger::writeToLog("load: all " + juce::String(static_cast<int>(fill.slots.size())) + " samples in after " +
                               juce::String(seconds, 1) + " s");
      return;
    }
    {
      const std::lock_guard<std::mutex> lock(fill.file);
      fill.is.close();
    }
    dropFromFileCache(fill.path);
    if (const int damaged = fill.damaged.load(); damaged > 0) {
      std::error_code ec;
      std::filesystem::remove(mp::pathOf(fill.path), ec);
      noteCacheEvent("removed: " + std::to_string(damaged) + " samples damaged on the disk", fill.path);
      juce::Logger::writeToLog("cache: removed, with " + juce::String(damaged) +
                               " damaged samples; the next load reads the samples again");
    } else {
      juce::Logger::writeToLog("cache: all " + juce::String(static_cast<int>(fill.slots.size())) + " samples in after " +
                               juce::String(seconds, 1) + " s, " + juce::String(fill.bytesTotal / 1048576) + " MB");
    }
    return;
  }
  // The memory is full, and serveKeys() goes on.
}

// With the memory full, what keys ask for comes in here. The player waits for
// it: this thread never stands behind the others, as those of the load do.
void SampleLibrary::serveKeys(Fill& fill) {
  while (!fill.full.load() || fill.working.load() > 0) {
    if (fill.stop.load() || fill.left.load() == 0) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  keysServedBehind_.store(stepsBehind());
  LoadRoom work;
  {
    // The samples in memory, the least used in front.
    const std::lock_guard<std::mutex> lock(fill.file);
    fill.held_.clear();
    for (auto it = fill.order.rbegin(); it != fill.order.rend(); ++it)
      if (fill.slots[*it].buf->here()) fill.held_.push_back(*it);
    // A thread that came late with a wanted sample found the room taken by
    // less wanted ones: those go, and it comes in.
    size_t lessWanted = 0;
    for (auto it = fill.order.begin(); it != fill.order.end() && lessWanted < fill.held_.size(); ++it) {
      if (std::find(fill.late.begin(), fill.late.end(), *it) == fill.late.end()) continue;
      if (std::find(it, fill.order.end(), fill.held_[lessWanted]) == fill.order.end()) break;
      fill.ask(*it);
      ++lessWanted;
    }
    fill.late.clear();
    fill.settleAt = fill.askedCount.load();
  }
  keepMostUsed(fill, work);
}

SampleLibrary::Filling SampleLibrary::filling() const {
  Filling now;
  const Fill* const fill = fill_.load(std::memory_order_acquire);
  if (fill == nullptr || fill->stop.load() || fill->full.load()) return now;
  now.samples = static_cast<int>(fill->left.load());
  now.samplesTotal = static_cast<int>(fill->slots.size());
  now.bytes = fill->bytesLeft.load();
  now.bytesTotal = fill->bytesTotal;
  return now;
}

SampleLibrary::Filling SampleLibrary::leftOnDisk() const {
  Filling now;
  const Fill* const fill = fill_.load(std::memory_order_acquire);
  if (fill == nullptr || fill->stop.load() || !fill->full.load()) return now;
  now.samples = static_cast<int>(fill->left.load());
  now.samplesTotal = static_cast<int>(fill->slots.size());
  now.bytes = fill->bytesLeft.load();
  now.bytesTotal = fill->bytesTotal;
  return now;
}

bool SampleLibrary::fillOutOfMemory() const {
  const Fill* const fill = fill_.load(std::memory_order_acquire);
  return fill != nullptr && fill->memoryOut.load();
}

bool SampleLibrary::mayStillCome() const {
  const Fill* const fill = fill_.load(std::memory_order_acquire);
  return fill != nullptr && !fill->stop.load() && (fill->full.load() || fill->left.load() > 0);
}

void SampleLibrary::finishFill(bool abandon) {
  Fill* const fill = fill_.load(std::memory_order_acquire);
  if (fill == nullptr) return;
  if (abandon) fill->stop.store(true);
  // With the memory full, what is in is all that comes without a key. The
  // thread that serves the keys then goes on, every sample in or not, and is
  // never waited for. `left` is read before `full`: none left and not full
  // yet, it never will be.
  while (!abandon && fill->keepMost && !fill->stop.load()) {
    if (fill->settled.load()) return;
    if (fill->left.load() == 0 && !fill->full.load()) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  const std::lock_guard<std::mutex> lock(fill->joining);
  for (auto& t : fill->threads)
    if (t.joinable()) t.join();
}

size_t SampleLibrary::codedCount() const {
  const Store* store = live_.load(std::memory_order_acquire);
  if (store == nullptr) return 0;
  size_t n = 0;
  for (const auto& [id, buf] : *store) {
    (void)id;
    if (buf->here() ? buf->coded != nullptr : buf->arrival.coded.load(std::memory_order_relaxed)) ++n;
  }
  return n;
}

size_t SampleLibrary::bakedCount() const {
  const Store* store = live_.load(std::memory_order_acquire);
  if (store == nullptr) return 0;
  size_t n = 0;
  for (const auto& [id, buf] : *store) {
    (void)id;
    if (buf->bakedRatio != 1.0) ++n;
  }
  return n;
}

size_t SampleLibrary::shelvedCount() const {
  const Store* store = live_.load(std::memory_order_acquire);
  if (store == nullptr) return 0;
  size_t n = 0;
  for (const auto& [id, buf] : *store) {
    (void)id;
    if (buf->here() && buf->shelfBaked) ++n;
  }
  return n;
}

size_t SampleLibrary::streamedCount() const {
  const Store* store = live_.load(std::memory_order_acquire);
  if (store == nullptr) return 0;
  size_t n = 0;
  for (const auto& [id, buf] : *store) {
    (void)id;
    if (buf->streams()) ++n;
  }
  return n;
}

std::vector<TailToTime> SampleLibrary::streamedTails() const {
  std::vector<TailToTime> out;
  const Store* store = live_.load(std::memory_order_acquire);
  if (store == nullptr) return out;
  std::unordered_set<const SampleBuffer*> seen;
  for (const auto& [id, buf] : *store) {
    (void)id;
    if (!buf->streams() || !seen.insert(buf.get()).second) continue;
    out.push_back({buf->tail.get(), buf->numFrames, std::max(1, buf->numChannels)});
  }
  return out;
}

int64_t SampleLibrary::streamedBytesSaved() const {
  const Store* store = live_.load(std::memory_order_acquire);
  if (store == nullptr) return 0;
  int64_t saved = 0;
  std::unordered_set<const SampleBuffer*> seen;
  for (const auto& [id, buf] : *store) {
    (void)id;
    if (!buf->streams() || !seen.insert(buf.get()).second) continue;
    const int64_t skipped = buf->totalFrames() - buf->numFrames;
    // Not compact() ? 2 : 4 -- compact() is true of 16-bit AND 24-bit, so
    // that understated every 24-bit figure by a third. Twenty bits is two
    // and a half bytes a sample.
    const double perFrame =
        static_cast<double>(buf->numChannels) * buf->bytesPerSampleExact();
    saved += static_cast<int64_t>(std::llround(static_cast<double>(skipped) * perFrame));
  }
  return saved;
}

SampleProvider SampleLibrary::provider() const {
  // One acquire load and a place in a table — no lock, no refcount, no allocation.
  // Capturing `this` is safe because the library outlives the engine it feeds.
  return [this](Id sampleId) -> const SampleBuffer* {
    const Store* store = live_.load(std::memory_order_acquire);
    const SampleBuffer* const buf = store != nullptr ? store->byId.find(sampleId) : nullptr;
    if (buf == nullptr || buf->here()) return buf;
    // Still on its way in: asked for, ahead of the others.
    if (Fill* const fill = fill_.load(std::memory_order_acquire); fill != nullptr) fill->ask(buf->coming);
    return nullptr;
  };
}

const SampleBuffer* SampleLibrary::describe(Id sampleId) const {
  const Store* store = live_.load(std::memory_order_acquire);
  if (store == nullptr) return nullptr;
  const auto it = store->find(sampleId);
  return it == store->end() ? nullptr : it->second.get();
}

size_t SampleLibrary::residentCount() const {
  const Store* store = live_.load(std::memory_order_acquire);
  return store == nullptr ? 0 : store->size();
}

bool SampleLibrary::uniformRate(double& hz) const {
  const Store* store = live_.load(std::memory_order_acquire);
  if (store == nullptr || store->empty()) return false;
  double rate = 0.0;
  size_t held = 0, atRate = 0;
  for (const auto& [id, buf] : *store) {
    (void)id;
    if (buf == nullptr) continue;
    ++held;
    if (buf->sampleRate > rate + 0.5) {
      rate = buf->sampleRate;
      atRate = 0;
    }
    if (std::abs(buf->sampleRate - rate) <= 0.5) ++atRate;
  }
  hz = rate;
  return rate > 0.0 && (held - atRate) * 10 <= held;
}

int64_t SampleLibrary::residentBytes() const {
  // Held while it is walked: windows that show the figure ask for it during a
  // load too, which frees the samples of the organ before.
  std::shared_ptr<const Store> store;
  {
    const std::lock_guard<std::mutex> lock(publishMutex_);
    const Store* const live = live_.load(std::memory_order_acquire);
    for (const auto& g : generations_)
      if (g.get() == live) store = g;
  }
  if (store == nullptr) return 0;
  // A buffer several samples share counts once.
  int64_t bytes = 0;
  std::unordered_set<const SampleBuffer*> seen;
  for (const auto& [id, buf] : *store) {
    (void)id;
    if (seen.insert(buf.get()).second) bytes += buf->residentBytes();
  }
  return bytes;
}

int64_t SampleLibrary::mostInMemory() const {
  const int64_t all = residentBytes();
  const Fill* const fill = fill_.load(std::memory_order_acquire);
  return fill != nullptr && fill->keepMost && fill->budget > 0 ? std::min(all, fill->budget) : all;
}

void SampleLibrary::clear() {
  // A cache still waiting for samples cannot be finished, and it reads the
  // files with settings the next load is about to change.
  const Fill* const fill = fill_.load(std::memory_order_acquire);
  const bool part = fill != nullptr && fill->left.load() > 0;
  finishFill(true);
  if (part) finishCacheWrite(true);
  fill_.store(nullptr, std::memory_order_release);
  publish(std::make_shared<Store>());
  retireOldGenerations();
}

} // namespace mp
