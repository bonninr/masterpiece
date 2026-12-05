// qoa: the Quite OK Audio format (MIT, third_party/qoa.h), 16-bit, about 3.2
// bits a sample at the reference's fixed rate.
//
// The input is 24 bits; QOA takes 16, so each value is rounded to 16 bits
// first and scaled back by 256 on decoding. That rounding sits at -98 dBFS,
// under QOA's own noise, but it is part of what is measured.
//
// The reference codes frames of 5120 samples, so a seek decodes up to 5120
// frames. A frame is self-contained (it starts with the predictor's state)
// and may hold fewer slices, so this codec cuts frames of 52 slices (1040
// frames): every standard decoder still reads them, the cost is 24 bytes a
// frame for one channel and 40 for two, and a loop jump decodes at most 1040
// frames. A frame of that length has a fixed size, so it is found by
// arithmetic.
//
// Stream: Header, the frames, 8 spare bytes.

extern "C" {
#include "../third_party/qoa.h"
}

#include "../Codec.h"

#include <algorithm>

namespace cb {

namespace {

constexpr int kFrameSlices = 52;
constexpr int kFrameLen = kFrameSlices * QOA_SLICE_LEN;  // 1040

class QoaDecoder final : public Decoder {
public:
  QoaDecoder(const uint8_t* bytes, size_t size, const Header& h)
      : data_(bytes + Header::kSize), size_(size - Header::kSize - 8) {
    frames_ = h.frames;
    channels_ = h.channels;
    desc_.channels = h.channels;
    desc_.samplerate = h.rate;
    desc_.samples = h.frames;
    frameBytes_ = QOA_FRAME_SIZE(static_cast<size_t>(channels_), kFrameSlices);
    cache_.resize(static_cast<size_t>(kFrameLen) * static_cast<size_t>(channels_));
  }
  void seek(int64_t f) override { pos_ = std::max<int64_t>(0, f); }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    int64_t done = 0;
    while (done < n) {
      const int64_t fr = pos_ / kFrameLen;
      if (fr != cached_) {
        const size_t off = static_cast<size_t>(fr) * frameBytes_;
        unsigned int len = 0;
        qoa_decode_frame(data_ + off, static_cast<unsigned int>(size_ - off), &desc_, cache_.data(), &len);
        if (len == 0) return done;
        cached_ = fr;
        cachedLen_ = static_cast<int>(len);
      }
      const int off = static_cast<int>(pos_ % kFrameLen);
      const int take = std::min<int>(static_cast<int>(n - done), cachedLen_ - off);
      if (take <= 0) return done;
      for (int i = 0; i < take * channels_; ++i)
        out[done * channels_ + i] = static_cast<int32_t>(cache_[static_cast<size_t>(off * channels_ + i)]) * 256;
      done += take;
      pos_ += take;
    }
    return n;
  }

private:
  const uint8_t* data_;
  size_t size_, frameBytes_ = 0;
  qoa_desc desc_{};
  std::vector<short> cache_;
  int64_t pos_ = 0, cached_ = -1;
  int cachedLen_ = 0;
};

class QoaCodec final : public Codec {
public:
  std::string name() const override { return "qoa"; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double) const override {
    if (channels < 1 || channels > QOA_MAX_CHANNELS || frames <= 0) return {};
    std::vector<short> s16(static_cast<size_t>(frames) * static_cast<size_t>(channels));
    for (size_t i = 0; i < s16.size(); ++i)
      s16[i] = static_cast<short>(std::clamp((pcm[i] + 128) >> 8, -32768, 32767));
    qoa_desc d{};
    d.channels = static_cast<unsigned>(channels);
    d.samplerate = static_cast<unsigned>(rate);
    d.samples = static_cast<unsigned>(frames);
    for (int c = 0; c < channels; ++c) {
      d.lms[c].weights[0] = 0;
      d.lms[c].weights[1] = 0;
      d.lms[c].weights[2] = -(1 << 13);
      d.lms[c].weights[3] = (1 << 14);
      for (int i = 0; i < QOA_LMS_LEN; ++i) d.lms[c].history[i] = 0;
    }
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    const size_t maxFrame = QOA_FRAME_SIZE(static_cast<size_t>(channels), kFrameSlices);
    for (int64_t f = 0; f < frames; f += kFrameLen) {
      const unsigned len = static_cast<unsigned>(std::min<int64_t>(kFrameLen, frames - f));
      const size_t at = b.size();
      b.resize(at + maxFrame);
      const unsigned size = qoa_encode_frame(s16.data() + f * channels, &d, len, b.data() + at);
      b.resize(at + size);
    }
    b.insert(b.end(), 8, 0);
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    Header h;
    if (!h.read(bytes, size) || size < Header::kSize + 8) return nullptr;
    return std::make_unique<QoaDecoder>(bytes, size, h);
  }
};

}  // namespace

std::unique_ptr<Codec> makeQoa() { return std::make_unique<QoaCodec>(); }

}  // namespace cb
