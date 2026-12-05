// opus: libopus, 20 ms packets, music mode, variable bit rate. The quality
// is the rate in kbit/s for a stereo pair; a mono sample gets half. 48 kHz
// only.
//
// Opus is a predictive transform codec: its decoder state at a packet
// depends on the packets before it. A seek therefore decodes kPreroll
// packets (80 ms, the stated roll-in) ahead of the target and drops them,
// which is what makes a loop jump cost 5 packets (4800 frames) of decoding
// instead of 64.
//
// The encoder delays the signal by its look-ahead; the stream carries that
// as a pre-skip and the decoder drops it.
//
// Stream: Header, u16 pre-skip, u32 packet count, one u32 offset per 32
// packets (from the start of the data), u16 size per packet, the data,
// 8 spare bytes.
#include "../Codec.h"

#include <opus.h>

#include <algorithm>
#include <cmath>

namespace cb {

namespace {

constexpr int kPacket = 960;  // 20 ms at 48 kHz
constexpr int kPreroll = 4;   // packets: 80 ms
constexpr int kGroup = 32;

class OpusDecoderStream final : public Decoder {
public:
  ~OpusDecoderStream() override {
    if (dec_) opus_decoder_destroy(dec_);
  }
  bool init(const uint8_t* b, size_t size) {
    Header h;
    if (!h.read(b, size) || h.rate != 48000 || size < Header::kSize + 6) return false;
    frames_ = h.frames;
    channels_ = h.channels;
    const uint8_t* p = b + Header::kSize;
    skip_ = static_cast<int>(get16(p));
    packets_ = static_cast<int>(get32(p + 2));
    p += 6;
    groups_ = p;
    p += 4 * static_cast<size_t>((packets_ + kGroup - 1) / kGroup);
    sizes_ = p;
    p += 2 * static_cast<size_t>(packets_);
    data_ = p;
    int err = 0;
    dec_ = opus_decoder_create(48000, channels_, &err);
    pcm_.resize(static_cast<size_t>(kPacket) * static_cast<size_t>(channels_));
    return dec_ != nullptr && err == OPUS_OK;
  }
  void seek(int64_t f) override {
    f = std::max<int64_t>(0, f);
    const int64_t t = f + skip_;
    const int p = static_cast<int>(t / kPacket);
    const int first = std::max(0, p - kPreroll);
    opus_decoder_ctl(dec_, OPUS_RESET_STATE);
    for (int i = first; i < p; ++i) decodePacket(i);
    next_ = p;
    avail_ = 0;
    off_ = 0;
    if (p < packets_) {
      decodePacket(p);
      next_ = p + 1;
      off_ = static_cast<int>(t % kPacket);
      avail_ = kPacket;
    }
    pos_ = f;
  }
  int64_t read(int64_t n, int32_t* out) override {
    n = std::min(n, frames_ - pos_);
    int64_t done = 0;
    while (done < n) {
      if (off_ >= avail_) {
        if (next_ >= packets_) break;
        decodePacket(next_++);
        avail_ = kPacket;
        off_ = 0;
      }
      const int take = static_cast<int>(std::min<int64_t>(n - done, avail_ - off_));
      for (int i = 0; i < take * channels_; ++i) {
        const float v = pcm_[static_cast<size_t>(off_ * channels_ + i)] * 8388608.0f;
        out[done * channels_ + i] = clamp24(std::lrintf(v));
      }
      done += take;
      off_ += take;
      pos_ += take;
    }
    return done;
  }

private:
  void decodePacket(int i) {
    const uint8_t* base = groups_;
    uint32_t offset = get32(base + 4 * static_cast<size_t>(i / kGroup));
    for (int k = (i / kGroup) * kGroup; k < i; ++k) offset += get16(sizes_ + 2 * static_cast<size_t>(k));
    const int len = static_cast<int>(get16(sizes_ + 2 * static_cast<size_t>(i)));
    opus_decode_float(dec_, data_ + offset, len, pcm_.data(), kPacket, 0);
  }
  OpusDecoder* dec_ = nullptr;
  const uint8_t *groups_ = nullptr, *sizes_ = nullptr, *data_ = nullptr;
  int skip_ = 0, packets_ = 0, next_ = 0, off_ = 0, avail_ = 0;
  int64_t pos_ = 0;
  std::vector<float> pcm_;
};

class OpusCodec final : public Codec {
public:
  std::string name() const override { return "opus"; }
  Bytes encode(const int32_t* pcm, int64_t frames, int channels, int rate, double quality) const override {
    if (rate != 48000 || channels < 1 || channels > 2 || frames <= 0) return {};
    int err = 0;
    OpusEncoder* enc = opus_encoder_create(48000, channels, OPUS_APPLICATION_AUDIO, &err);
    if (!enc || err != OPUS_OK) return {};
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(static_cast<opus_int32>(quality * 1000.0 * channels / 2.0)));
    opus_encoder_ctl(enc, OPUS_SET_VBR(1));
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(10));
    opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    opus_int32 look = 0;
    opus_encoder_ctl(enc, OPUS_GET_LOOKAHEAD(&look));
    const int64_t total = frames + look;
    const int packets = static_cast<int>((total + kPacket - 1) / kPacket);
    std::vector<float> in(static_cast<size_t>(packets) * kPacket * static_cast<size_t>(channels), 0.0f);
    for (int64_t i = 0; i < frames * channels; ++i)
      in[static_cast<size_t>(i)] = static_cast<float>(pcm[i]) / 8388608.0f;
    std::vector<Bytes> out(static_cast<size_t>(packets));
    std::vector<uint8_t> buf(4000);
    for (int p = 0; p < packets; ++p) {
      const int len = opus_encode_float(enc, in.data() + static_cast<size_t>(p) * kPacket * static_cast<size_t>(channels),
                                        kPacket, buf.data(), static_cast<opus_int32>(buf.size()));
      if (len < 0) {
        opus_encoder_destroy(enc);
        return {};
      }
      out[static_cast<size_t>(p)].assign(buf.begin(), buf.begin() + len);
    }
    opus_encoder_destroy(enc);
    Bytes b;
    Header{static_cast<uint32_t>(frames), static_cast<uint8_t>(channels), static_cast<uint32_t>(rate)}.write(b);
    put16(b, static_cast<uint32_t>(look));
    put32(b, static_cast<uint32_t>(packets));
    uint32_t run = 0;
    for (int p = 0; p < packets; ++p) {
      if (p % kGroup == 0) put32(b, run);
      run += static_cast<uint32_t>(out[static_cast<size_t>(p)].size());
    }
    for (const auto& pk : out) put16(b, static_cast<uint32_t>(pk.size()));
    for (const auto& pk : out) b.insert(b.end(), pk.begin(), pk.end());
    b.insert(b.end(), 8, 0);
    return b;
  }
  std::unique_ptr<Decoder> open(const uint8_t* bytes, size_t size) const override {
    auto d = std::make_unique<OpusDecoderStream>();
    if (!d->init(bytes, size)) return nullptr;
    d->seek(0);
    return d;
  }
};

}  // namespace

std::unique_ptr<Codec> makeOpus() { return std::make_unique<OpusCodec>(); }

}  // namespace cb
