#include "Analysis.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

namespace cb {

namespace {

uint32_t rd32(const unsigned char* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}
uint32_t rd16(const unsigned char* p) { return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8; }

void fftImpl(std::vector<std::complex<double>>& a) {
  const size_t n = a.size();
  for (size_t i = 1, j = 0; i < n; ++i) {
    size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  for (size_t len = 2; len <= n; len <<= 1) {
    const double ang = -2.0 * 3.14159265358979323846 / static_cast<double>(len);
    const std::complex<double> wl(std::cos(ang), std::sin(ang));
    for (size_t i = 0; i < n; i += len) {
      std::complex<double> w(1);
      for (size_t k = 0; k < len / 2; ++k) {
        const auto u = a[i + k], v = a[i + k + len / 2] * w;
        a[i + k] = u + v;
        a[i + k + len / 2] = u - v;
        w *= wl;
      }
    }
  }
}

double db(double ratio) {
  if (ratio <= 0) return -std::numeric_limits<double>::infinity();
  return 10.0 * std::log10(ratio);
}
double snrDb(double sig, double noise) {
  if (noise <= 0) return std::numeric_limits<double>::infinity();
  return db(sig / noise);
}

}  // namespace

void fft(std::vector<std::complex<double>>& a) { fftImpl(a); }

bool readWav(const std::string& path, Wav& out) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  std::fseek(f, 0, SEEK_END);
  const long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  std::vector<unsigned char> b(static_cast<size_t>(size));
  const size_t got = std::fread(b.data(), 1, b.size(), f);
  std::fclose(f);
  if (got != b.size() || b.size() < 44 || std::memcmp(b.data(), "RIFF", 4) != 0) return false;
  int fmtTag = 0, bits = 0;
  size_t p = 12;
  while (p + 8 <= b.size()) {
    const uint32_t len = rd32(&b[p + 4]);
    const unsigned char* body = &b[p + 8];
    if (std::memcmp(&b[p], "fmt ", 4) == 0) {
      fmtTag = static_cast<int>(rd16(body));
      out.channels = static_cast<int>(rd16(body + 2));
      out.rate = static_cast<int>(rd32(body + 4));
      bits = static_cast<int>(rd16(body + 14));
      if (fmtTag == 0xFFFE && len >= 26) fmtTag = static_cast<int>(rd16(body + 24));
    } else if (std::memcmp(&b[p], "data", 4) == 0) {
      const size_t avail = std::min<size_t>(len, b.size() - (p + 8));
      const int bytes = bits / 8;
      if (bytes <= 0 || out.channels <= 0) return false;
      const size_t n = avail / static_cast<size_t>(bytes);
      out.frames = static_cast<long long>(n / static_cast<size_t>(out.channels));
      out.data.resize(out.frames * out.channels);
      for (size_t i = 0; i < out.data.size(); ++i) {
        const unsigned char* s = body + i * static_cast<size_t>(bytes);
        float v;
        if (fmtTag == 3 && bits == 32) {
          std::memcpy(&v, s, 4);
        } else if (bits == 16) {
          v = static_cast<float>(static_cast<int16_t>(rd16(s))) / 32768.0f;
        } else if (bits == 24) {
          const int32_t x = static_cast<int32_t>(s[0] | (s[1] << 8) | (static_cast<int8_t>(s[2]) << 16));
          v = static_cast<float>(x) / 8388608.0f;
        } else if (bits == 32) {
          v = static_cast<float>(static_cast<int32_t>(rd32(s))) / 2147483648.0f;
        } else {
          return false;
        }
        out.data[i] = v;
      }
      return true;
    }
    p += 8 + len + (len & 1);
  }
  return false;
}

bool writeWav24(const std::string& path, const std::vector<float>& x, int channels, int rate) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const uint32_t dataBytes = static_cast<uint32_t>(x.size() * 3);
  unsigned char h[44];
  auto w32 = [&](int at, uint32_t v) {
    for (int i = 0; i < 4; ++i) h[at + i] = static_cast<unsigned char>(v >> (8 * i));
  };
  auto w16 = [&](int at, uint32_t v) {
    h[at] = static_cast<unsigned char>(v);
    h[at + 1] = static_cast<unsigned char>(v >> 8);
  };
  std::memcpy(h, "RIFF", 4);
  w32(4, 36 + dataBytes);
  std::memcpy(h + 8, "WAVEfmt ", 8);
  w32(16, 16);
  w16(20, 1);
  w16(22, static_cast<uint32_t>(channels));
  w32(24, static_cast<uint32_t>(rate));
  w32(28, static_cast<uint32_t>(rate * channels * 3));
  w16(32, static_cast<uint32_t>(channels * 3));
  w16(34, 24);
  std::memcpy(h + 36, "data", 4);
  w32(40, dataBytes);
  std::fwrite(h, 1, 44, f);
  std::vector<unsigned char> buf(x.size() * 3);
  for (size_t i = 0; i < x.size(); ++i) {
    const double v = std::clamp(static_cast<double>(x[i]), -1.0, 8388607.0 / 8388608.0) * 8388608.0;
    const int32_t q = static_cast<int32_t>(std::lrint(v));
    buf[i * 3] = static_cast<unsigned char>(q);
    buf[i * 3 + 1] = static_cast<unsigned char>(q >> 8);
    buf[i * 3 + 2] = static_cast<unsigned char>(q >> 16);
  }
  std::fwrite(buf.data(), 1, buf.size(), f);
  std::fclose(f);
  return true;
}

bool compareWavs(const Wav& ref, const Wav& test, long long tailFrom, Comparison& r) {
  if (ref.channels != test.channels || ref.rate != test.rate || ref.channels < 1) return false;
  const long long n = std::min(ref.frames, test.frames);
  const int ch = ref.channels;
  double sigAll = 0, errAll = 0, sigTail = 0, errTail = 0;
  const long long tail0 = tailFrom < 0 ? n : std::min(tailFrom, n);
  for (long long i = 0; i < n; ++i)
    for (int c = 0; c < ch; ++c) {
      const double a = ref.data[static_cast<size_t>(i * ch + c)];
      const double e = a - test.data[static_cast<size_t>(i * ch + c)];
      sigAll += a * a;
      errAll += e * e;
      if (i >= tail0) {
        sigTail += a * a;
        errTail += e * e;
      }
    }
  r.snrOverall = snrDb(sigAll, errAll);
  r.snrTail = tail0 < n ? snrDb(sigTail, errTail) : std::numeric_limits<double>::quiet_NaN();

  // 50 ms windows above -60 dBFS (rms of the reference, all channels).
  const long long win = ref.rate / 20;
  r.snrWorst = std::numeric_limits<double>::infinity();
  r.windowsCounted = 0;
  for (long long s = 0; s + win <= n; s += win) {
    double sg = 0, er = 0;
    for (long long i = s; i < s + win; ++i)
      for (int c = 0; c < ch; ++c) {
        const double a = ref.data[static_cast<size_t>(i * ch + c)];
        const double e = a - test.data[static_cast<size_t>(i * ch + c)];
        sg += a * a;
        er += e * e;
      }
    const double rms = std::sqrt(sg / static_cast<double>(win * ch));
    if (rms < 0.001) continue;  // below -60 dBFS
    ++r.windowsCounted;
    const double v = snrDb(sg, er);
    if (v < r.snrWorst) {
      r.snrWorst = v;
      r.worstAtSeconds = static_cast<double>(s) / ref.rate;
    }
  }
  if (r.windowsCounted == 0) r.snrWorst = std::numeric_limits<double>::quiet_NaN();

  // Octave bands: the whole signal's power and the whole error's power.
  const int N = 8192;
  std::vector<double> hann(N);
  for (int i = 0; i < N; ++i) hann[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * i / N);
  r.bandCentres = {63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
  std::vector<double> ps(r.bandCentres.size(), 0.0), pe(r.bandCentres.size(), 0.0);
  std::vector<std::complex<double>> A(N), E(N);
  for (int c = 0; c < ch; ++c)
    for (long long s = 0; s + N <= n; s += N / 2) {
      for (int i = 0; i < N; ++i) {
        const double a = ref.data[static_cast<size_t>((s + i) * ch + c)];
        const double e = a - test.data[static_cast<size_t>((s + i) * ch + c)];
        A[static_cast<size_t>(i)] = a * hann[static_cast<size_t>(i)];
        E[static_cast<size_t>(i)] = e * hann[static_cast<size_t>(i)];
      }
      fftImpl(A);
      fftImpl(E);
      for (int k = 1; k < N / 2; ++k) {
        const double hz = static_cast<double>(k) * ref.rate / N;
        for (size_t b = 0; b < r.bandCentres.size(); ++b) {
          const double lo = r.bandCentres[b] / std::sqrt(2.0), hi = r.bandCentres[b] * std::sqrt(2.0);
          if (hz >= lo && hz < hi) {
            ps[b] += std::norm(A[static_cast<size_t>(k)]);
            pe[b] += std::norm(E[static_cast<size_t>(k)]);
            break;
          }
        }
      }
    }
  r.bandSnr.clear();
  for (size_t b = 0; b < ps.size(); ++b) r.bandSnr.push_back(snrDb(ps[b], pe[b]));
  return true;
}

bool readMeta(const std::string& path, std::vector<std::pair<std::string, double>>& out) {
  FILE* f = std::fopen(path.c_str(), "r");
  if (!f) return false;
  char key[128];
  double v;
  while (std::fscanf(f, "%127s %lf", key, &v) == 2) out.emplace_back(key, v);
  std::fclose(f);
  return true;
}

double metaValue(const std::vector<std::pair<std::string, double>>& m, const std::string& key, double fallback) {
  for (const auto& kv : m)
    if (kv.first == key) return kv.second;
  return fallback;
}

}  // namespace cb
