// wavpack: WavPack in hybrid (lossy) mode, no correction file. The quality
// is the bits per sample the encoder aims at (2.0 to 23.99). Blocks hold 4096
// frames, so a seek decodes at most one block.
//
// Stream: Header, then the WavPack stream itself (a .wv without a file name).
#include "../Codec.h"

#include <wavpack.h>

#include <algorithm>
#include <cmath>

namespace cb {

namespace {

constexpr int kBlockSamples = 4096;

int blockOut(void* id, void* data, int32_t bcount) {
  auto* out = static_cast<Bytes*>(id);
  const auto* p = static_cast<const uint8_t*>(data);
  out->insert(out->end(), p, p + bcount);
  return 1;
}

// A WavPack file read from memory.
struct MemFile {
  const uint8_t* data = nullptr;
  int64_t size = 0, pos = 0;
};
int32_t memRead(void* id, void* dst, int32_t n) {
  auto* m = static_cast<MemFile*>(id);
  const int64_t take = std::min<int64_t>(n, m->size - m->pos);
  if (take > 0) std::memcpy(dst, m->data + m->pos, static_cast<size_t>(take));
  m->pos += std::max<int64_t>(0, take);
  return static_cast<int32_t>(std::max<int64_t>(0, take));
}
int64_t memTell(void* id) { return static_cast<MemFile*>(id)->pos; }
int memSeekAbs(void* id, int64_t pos) {
  auto* m = static_cast<MemFile*>(id);
  if (pos < 0 || pos > m->size) return -1;
  m->pos = pos;
  return 0;
}
int memSeekRel(void* id, int64_t d, int mode) {
  auto* m = static_cast<MemFile*>(id);
  const int64_t base = mode == SEEK_SET ? 0 : mode == SEEK_CUR ? m->pos : m->size;
  return memSeekAbs(id, base + d);
}
int memPushBack(void* id, int c) {
  auto* m = static_cast<MemFile*>(id);
  if (m->pos > 0 && m->data[m->pos - 1] == static_cast<uint8_t>(c)) {
    --m->pos;
    return c;
  }
  return EOF;
}
int64_t memLength(void* id) { return static_cast<MemFile*>(id)->size; }
int memCanSeek(void*) { return 1; }
int32_t memWrite(void*, void*, int32_t) { return 0; }
int memTruncate(void*) { return -1; }
int memClose(void*) { return 0; }

WavpackStreamReader64 gReader = {memRead,    memWrite,   memTell,  memSeekAbs,  memSeekRel,
                                 memPushBack, memLength, memCanSeek, memTruncate, memClose};

class WavPackDecoder final : public Decoder {
public:
  ~WavPackDecoder() override {
    if (ctx_) WavpackCloseFile(ctx_);
  }
  bool init(const uint8_t* b, size_t size) {
    Header h;
    if (!h.read(b, size)) return false;
    frames_ = h.frames;
    channels_ = h.channels;
    file_.data = b + Header::kSize;
    file_.size = static_cast<int64_t>(size - Header::kSize);
    char err[80] = {0};
    ctx_ = WavpackOpenFileInputEx64(&gReader, &file_, nullptr, err, 0, 0);
    return ctx_ != nullptr;
  }
  void seek(int64_t f) override {
    f = std::max<int64_t>(0, f);
    if (f != pos_) WavpackSeekSample64(ctx_, f);
    pos_ = f;
  }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    if (n <= 0) return 0;
    const uint32_t got = WavpackUnpackSamples(ctx_, out, static_cast<uint32_t>(n));
    pos_ += got;
    return got;
  }

private:
  MemFile file_;
  WavpackContext* ctx_ = nullptr;
  int64_t pos_ = 0;
};

class WavPackCodec final : public Codec {
public:
  std::string name() const override { return "wavpack"; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double quality) const override {
    if (channels < 1 || channels > 2 || frames <= 0) return {};
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    Bytes wv;
    char err[80] = {0};
    WavpackContext* ctx = WavpackOpenFileOutput(blockOut, &wv, nullptr);
    if (!ctx) return {};
    WavpackConfig cfg{};
    cfg.bits_per_sample = 24;
    cfg.bytes_per_sample = 3;
    cfg.num_channels = channels;
    cfg.channel_mask = channels == 1 ? 4 : 3;
    cfg.sample_rate = rate;
    cfg.flags = CONFIG_HYBRID_FLAG | CONFIG_HIGH_FLAG;
    cfg.bitrate = static_cast<float>(quality);
    cfg.block_samples = kBlockSamples;
    (void)err;
    if (!WavpackSetConfiguration64(ctx, &cfg, frames, nullptr) || !WavpackPackInit(ctx)) {
      WavpackCloseFile(ctx);
      return {};
    }
    std::vector<int32_t> tmp;
    for (int64_t f = 0; f < frames; f += 65536) {
      const int64_t n = std::min<int64_t>(65536, frames - f);
      tmp.assign(pcm + f * channels, pcm + (f + n) * channels);
      if (!WavpackPackSamples(ctx, tmp.data(), static_cast<uint32_t>(n))) {
        WavpackCloseFile(ctx);
        return {};
      }
    }
    WavpackFlushSamples(ctx);
    WavpackCloseFile(ctx);
    b.insert(b.end(), wv.begin(), wv.end());
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    auto d = std::make_unique<WavPackDecoder>();
    if (!d->init(bytes, size)) return nullptr;
    return d;
  }
};

}  // namespace

std::unique_ptr<Codec> makeWavPack() { return std::make_unique<WavPackCodec>(); }

}  // namespace cb
