#include "InstallStorage.h"

#include "WavPackFormat.h"
#include "../mp_core/Utf8Path.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <wavpack.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <thread>

namespace mp {
namespace {

constexpr const char* kTempSuffix = ".mp-wavpack";
constexpr int kBlockFrames = 65536;

uint32_t le32(const uint8_t* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

// Where a WAV's parts are: the header up to and with the data chunk's own
// header, the audio, and whatever follows it.
struct WavLayout {
  int channels = 0;
  int bits = 0;
  int bytesPerSample = 0;
  int blockAlign = 0;
  uint32_t rate = 0;
  uint32_t channelMask = 0;
  size_t dataOffset = 0;
  size_t dataBytes = 0;
};

StoreResult parseWav(const uint8_t* p, size_t n, WavLayout& out) {
  if (n < 12 || std::memcmp(p, "RIFF", 4) != 0 || std::memcmp(p + 8, "WAVE", 4) != 0) return StoreResult::NotWav;
  bool haveFmt = false, pcm = false;
  size_t pos = 12;
  while (pos + 8 <= n) {
    const uint8_t* id = p + pos;
    const uint32_t size = le32(p + pos + 4);
    const uint8_t* body = p + pos + 8;
    if (std::memcmp(id, "fmt ", 4) == 0) {
      if (size < 16 || pos + 8 + size > n) return StoreResult::Damaged;
      const uint16_t tag = le16(body);
      out.channels = le16(body + 2);
      out.rate = le32(body + 4);
      out.blockAlign = le16(body + 12);
      out.bits = le16(body + 14);
      pcm = tag == 1;
      if (tag == 0xFFFE && size >= 40) {
        out.channelMask = le32(body + 20);
        pcm = le16(body + 24) == 1;  // the sub-format GUID starts with the format tag
      }
      haveFmt = true;
    } else if (std::memcmp(id, "data", 4) == 0) {
      if (!haveFmt) return StoreResult::Damaged;
      out.dataOffset = pos + 8;
      out.dataBytes = size;
      break;
    }
    pos += 8 + size + (size & 1);
  }
  if (!haveFmt || out.dataOffset == 0) return StoreResult::Damaged;
  if (!pcm || (out.bits != 16 && out.bits != 24)) return StoreResult::NotPcm;
  out.bytesPerSample = out.bits / 8;
  if (out.channels < 1 || out.channels > 8 || out.rate == 0 ||
      out.blockAlign != out.channels * out.bytesPerSample)
    return StoreResult::Damaged;
  if (out.dataOffset + out.dataBytes > n || out.dataBytes % static_cast<size_t>(out.blockAlign) != 0)
    return StoreResult::Damaged;
  if (out.channelMask == 0) out.channelMask = out.channels == 1 ? 4 : out.channels == 2 ? 3 : 0;
  return StoreResult::Converted;
}

int writeBlock(void* id, void* data, int32_t bytes) {
  auto* out = static_cast<juce::OutputStream*>(id);
  return out->write(data, static_cast<size_t>(bytes)) ? 1 : 0;
}

bool isWavPackFile(const juce::File& f) {
  juce::FileInputStream in(f);
  char magic[4] = {};
  return in.openedOk() && in.read(magic, 4) == 4 && std::memcmp(magic, "wvpk", 4) == 0;
}

std::unique_ptr<juce::AudioFormatReader> openWav(const juce::File& f) {
  juce::WavAudioFormat wav;
  auto in = std::make_unique<juce::FileInputStream>(f);
  if (!in->openedOk()) return nullptr;
  return std::unique_ptr<juce::AudioFormatReader>(wav.createReaderFor(in.release(), true));
}

std::unique_ptr<juce::AudioFormatReader> openWavPack(const juce::File& f) {
  WavPackAudioFormat wv;
  auto in = std::make_unique<juce::FileInputStream>(f);
  if (!in->openedOk()) return nullptr;
  return std::unique_ptr<juce::AudioFormatReader>(wv.createReaderFor(in.release(), true));
}

// Loops, cue points and the recorded pitch, as the WavPack reader recovers
// them from the wrapper, set against the WAV reader's account of the original.
bool sameMarkers(const juce::StringPairArray& original, const juce::StringPairArray& decoded) {
  for (const char* count : {"NumSampleLoops", "NumCuePoints"})
    if (original.getValue(count, "0").getIntValue() != decoded.getValue(count, "0").getIntValue()) return false;
  const auto& keys = decoded.getAllKeys();
  for (int i = 0; i < keys.size(); ++i)
    if (original.getValue(keys[i], {}) != decoded.getValue(keys[i], {})) return false;
  return true;
}

}  // namespace

bool isHybrid(InstallStorage storage) {
  return storage == InstallStorage::WavPackLight || storage == InstallStorage::WavPackMax;
}

double bitsPerSampleOf(InstallStorage storage) {
  switch (storage) {
    case InstallStorage::WavPackLight: return kWavPackLightBitsPerSample;
    case InstallStorage::WavPackMax: return kWavPackMaxBitsPerSample;
    default: return 0.0;
  }
}

StoreResult encodeWavPack(const juce::File& wav, const juce::File& out, InstallStorage storage,
                          const std::function<bool()>& keepGoing) {
  juce::MemoryBlock bytes;
  if (!wav.loadFileAsData(bytes)) return StoreResult::NotWav;
  const auto* p = static_cast<const uint8_t*>(bytes.getData());
  const size_t n = bytes.getSize();
  WavLayout w;
  if (const auto r = parseWav(p, n, w); r != StoreResult::Converted) return r;
  const int64_t frames = static_cast<int64_t>(w.dataBytes / static_cast<size_t>(w.blockAlign));

  out.deleteFile();
  juce::FileOutputStream stream(out);
  if (!stream.openedOk()) return StoreResult::WriteFailed;

  WavpackContext* wpc = WavpackOpenFileOutput(writeBlock, &stream, nullptr);
  if (wpc == nullptr) return StoreResult::EncodeFailed;
  WavpackConfig cfg{};
  cfg.bytes_per_sample = w.bytesPerSample;
  cfg.bits_per_sample = w.bits;
  cfg.channel_mask = static_cast<int32_t>(w.channelMask);
  cfg.num_channels = w.channels;
  cfg.sample_rate = static_cast<int32_t>(w.rate);
  if (isHybrid(storage)) {
    cfg.flags |= CONFIG_HYBRID_FLAG;
    cfg.bitrate = static_cast<float>(bitsPerSampleOf(storage));
  }
  bool ok = WavpackSetConfiguration64(wpc, &cfg, frames, nullptr) != 0;
  // The header -- fmt, smpl, cue and the rest before the audio -- goes in as
  // the wrapper, and what follows the audio after it, so the file can be
  // restored byte for byte and the reader finds every chunk.
  ok = ok && WavpackAddWrapper(wpc, const_cast<uint8_t*>(p), static_cast<uint32_t>(w.dataOffset)) != 0;
  ok = ok && WavpackPackInit(wpc) != 0;
  std::vector<int32_t> block;
  const int channels = w.channels;
  for (int64_t done = 0; ok && done < frames;) {
    if (keepGoing && !keepGoing()) {
      WavpackCloseFile(wpc);
      stream.flush();
      return StoreResult::Cancelled;
    }
    const int count = static_cast<int>(std::min<int64_t>(kBlockFrames, frames - done));
    block.resize(static_cast<size_t>(count * channels));
    const uint8_t* src = p + w.dataOffset + static_cast<size_t>(done) * static_cast<size_t>(w.blockAlign);
    if (w.bytesPerSample == 2) {
      for (size_t i = 0; i < block.size(); ++i) block[i] = static_cast<int16_t>(le16(src + 2 * i));
    } else {
      for (size_t i = 0; i < block.size(); ++i) {
        const uint8_t* s = src + 3 * i;
        const int32_t v = s[0] | (s[1] << 8) | (s[2] << 16);
        block[i] = (v ^ 0x800000) - 0x800000;  // sign-extended from 24 bits
      }
    }
    ok = WavpackPackSamples(wpc, block.data(), static_cast<uint32_t>(count)) != 0;
    done += count;
  }
  ok = ok && WavpackFlushSamples(wpc) != 0;
  const size_t tail = w.dataOffset + w.dataBytes;
  if (ok && tail < n) {
    ok = WavpackAddWrapper(wpc, const_cast<uint8_t*>(p + tail), static_cast<uint32_t>(n - tail)) != 0;
    ok = ok && WavpackFlushSamples(wpc) != 0;
  }
  WavpackCloseFile(wpc);
  stream.flush();
  if (!ok) return StoreResult::EncodeFailed;
  return stream.getStatus().wasOk() ? StoreResult::Converted : StoreResult::WriteFailed;
}

StoreResult verifyWavPack(const juce::File& wav, const juce::File& wv, InstallStorage storage, double& snrDb) {
  snrDb = 0.0;
  auto a = openWav(wav);
  auto b = openWavPack(wv);
  if (a == nullptr) return StoreResult::NotWav;
  if (b == nullptr) return StoreResult::Differs;
  if (a->lengthInSamples != b->lengthInSamples || a->numChannels != b->numChannels ||
      a->sampleRate != b->sampleRate || a->bitsPerSample != b->bitsPerSample)
    return StoreResult::LoopsDiffer;
  if (!sameMarkers(a->metadataValues, b->metadataValues)) return StoreResult::LoopsDiffer;

  const int channels = static_cast<int>(a->numChannels);
  std::vector<std::vector<int>> bufA(static_cast<size_t>(channels)), bufB(static_cast<size_t>(channels));
  std::vector<int*> ptrA(static_cast<size_t>(channels)), ptrB(static_cast<size_t>(channels));
  for (int c = 0; c < channels; ++c) {
    bufA[static_cast<size_t>(c)].resize(kBlockFrames);
    bufB[static_cast<size_t>(c)].resize(kBlockFrames);
    ptrA[static_cast<size_t>(c)] = bufA[static_cast<size_t>(c)].data();
    ptrB[static_cast<size_t>(c)] = bufB[static_cast<size_t>(c)].data();
  }
  const bool lossless = !isHybrid(storage);
  double signal = 0.0, noise = 0.0;
  for (juce::int64 pos = 0; pos < a->lengthInSamples; pos += kBlockFrames) {
    const int count = static_cast<int>(std::min<juce::int64>(kBlockFrames, a->lengthInSamples - pos));
    if (!a->read(ptrA.data(), channels, pos, count, false) || !b->read(ptrB.data(), channels, pos, count, false))
      return StoreResult::Differs;
    for (int c = 0; c < channels; ++c) {
      const int* x = ptrA[static_cast<size_t>(c)];
      const int* y = ptrB[static_cast<size_t>(c)];
      if (lossless) {
        if (std::memcmp(x, y, sizeof(int) * static_cast<size_t>(count)) != 0) return StoreResult::Differs;
        continue;
      }
      for (int i = 0; i < count; ++i) {
        const double s = static_cast<double>(x[i]);
        const double e = static_cast<double>(y[i]) - s;
        signal += s * s;
        noise += e * e;
      }
    }
  }
  if (lossless) {
    snrDb = std::numeric_limits<double>::infinity();
    return StoreResult::Converted;
  }
  if (noise == 0.0) {
    snrDb = std::numeric_limits<double>::infinity();
    return StoreResult::Converted;
  }
  snrDb = signal > 0.0 ? 10.0 * std::log10(signal / noise) : -std::numeric_limits<double>::infinity();
  return snrDb >= kWavPackHybridSnrFloorDb ? StoreResult::Converted : StoreResult::BelowFloor;
}

StoreOutcome storeSample(const juce::File& file, InstallStorage storage, const std::function<bool()>& keepGoing) {
  StoreOutcome o;
  o.bytesBefore = o.bytesAfter = file.getSize();
  if (isWavPackFile(file)) {
    o.result = StoreResult::AlreadyWavPack;
    return o;
  }
  const juce::File temp(file.getFullPathName() + kTempSuffix);
  o.result = encodeWavPack(file, temp, storage, keepGoing);
  if (o.result == StoreResult::Converted) o.result = verifyWavPack(file, temp, storage, o.snrDb);
  if (o.result == StoreResult::Converted) {
    // The one step that changes the sample: a rename over it, whole or not at all.
    std::error_code ec;
    std::filesystem::rename(pathOf(temp.getFullPathName().toStdString()), pathOf(file.getFullPathName().toStdString()),
                            ec);
    if (ec) o.result = StoreResult::WriteFailed;
    else o.bytesAfter = file.getSize();
  }
  temp.deleteFile();
  return o;
}

std::vector<juce::File> sampleFilesUnder(const std::vector<juce::File>& roots) {
  std::vector<juce::File> files;
  auto isSample = [](const juce::File& f) {
    const auto ext = f.getFileExtension().toLowerCase();
    return ext == ".wav" || ext == ".wave" || ext == ".wv";
  };
  for (const auto& root : roots) {
    if (root.existsAsFile()) {
      if (isSample(root)) files.push_back(root);
      continue;
    }
    if (!root.isDirectory()) continue;
    for (const auto& entry : juce::RangedDirectoryIterator(root, true, "*", juce::File::findFiles)) {
      const auto f = entry.getFile();
      if (f.getFileName().endsWith(kTempSuffix)) {
        f.deleteFile();  // a run cut short: the original beside it is whole
        continue;
      }
      if (isSample(f)) files.push_back(f);
    }
  }
  std::sort(files.begin(), files.end());
  files.erase(std::unique(files.begin(), files.end()), files.end());
  return files;
}

StorageReport storeSamples(const std::vector<juce::File>& roots, InstallStorage storage,
                           const std::function<bool(double)>& progress, int threads) {
  StorageReport report;
  const auto started = std::chrono::steady_clock::now();
  const auto files = sampleFilesUnder(roots);
  std::vector<int64_t> sizes;
  int64_t total = 0;
  for (const auto& f : files) {
    sizes.push_back(f.getSize());
    total += sizes.back();
  }
  if (storage == InstallStorage::AsShipped || files.empty()) {
    report.bytesBefore = report.bytesAfter = total;
    return report;
  }

  std::atomic<bool> cancel{false};
  std::atomic<size_t> next{0};
  std::atomic<int64_t> doneBytes{0};
  std::vector<StoreOutcome> outcomes(files.size());
  std::vector<bool> reached(files.size(), false);
  std::mutex reachedMutex;
  const auto keepGoing = [&cancel] { return !cancel.load(); };
  auto work = [&] {
    for (;;) {
      const size_t i = next.fetch_add(1);
      if (i >= files.size() || cancel.load()) return;
      outcomes[i] = storeSample(files[i], storage, keepGoing);
      {
        std::lock_guard<std::mutex> lock(reachedMutex);
        reached[i] = true;
      }
      doneBytes += sizes[i];
    }
  };
  int count = threads > 0 ? threads : static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
  count = std::min<int>(count, static_cast<int>(files.size()));
  std::vector<std::thread> pool;
  for (int t = 0; t < count; ++t) pool.emplace_back(work);
  // Progress and cancel on the caller's thread: the workers only see a flag.
  while (true) {
    bool finished;
    {
      std::lock_guard<std::mutex> lock(reachedMutex);
      finished = std::all_of(reached.begin(), reached.end(), [](bool r) { return r; });
    }
    if (finished) break;
    if (progress && !progress(total > 0 ? static_cast<double>(doneBytes.load()) / static_cast<double>(total) : 1.0))
      cancel.store(true);
    if (cancel.load()) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  for (auto& t : pool) t.join();

  report.lowestSnrDb = 0.0;
  bool anySnr = false;
  for (size_t i = 0; i < files.size(); ++i) {
    const auto& o = outcomes[i];
    if (!reached[i]) {
      report.bytesBefore += sizes[i];
      report.bytesAfter += sizes[i];
      continue;
    }
    report.bytesBefore += o.bytesBefore;
    report.bytesAfter += o.bytesAfter;
    switch (o.result) {
      case StoreResult::Converted:
        ++report.converted;
        if (isHybrid(storage) && std::isfinite(o.snrDb)) {
          report.lowestSnrDb = anySnr ? std::min(report.lowestSnrDb, o.snrDb) : o.snrDb;
          anySnr = true;
        }
        break;
      case StoreResult::AlreadyWavPack: ++report.alreadyWavPack; break;
      case StoreResult::Cancelled: break;
      default: report.kept.push_back({files[i].getFullPathName().toStdString(), o.result, o.snrDb}); break;
    }
  }
  report.cancelled = cancel.load();
  report.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  if (progress && !report.cancelled) progress(1.0);
  return report;
}

}  // namespace mp
