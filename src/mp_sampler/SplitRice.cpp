// Masterpiece -- split Rice coding. See SplitRice.h.
#include "SplitRice.h"

#include "AdaptivePack.h"

#include <algorithm>
#include <type_traits>
#include <atomic>
#include <bit>
#include <cmath>
#include <complex>
#include <cstring>

#if defined(_M_X64) || defined(__x86_64__)
#define MP_SR_X86 1
#include <immintrin.h>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define MP_SSE41
#define MP_SR_AVX2
#else
#define MP_SSE41 __attribute__((target("sse4.1")))
#define MP_SR_AVX2 __attribute__((target("avx2")))
#endif
#elif defined(__aarch64__)
#define MP_SR_NEON 1
#include <arm_neon.h>
#endif

namespace mp {
namespace {

constexpr int kBlock = static_cast<int>(kSplitRiceBlockFrames);
constexpr int kGroup = 256;                    // values that share a k
constexpr int kGroupsPerBlock = kBlock / kGroup;
constexpr size_t kTail = 16;                   // zero bytes after the last block
constexpr int kMaxK = 31;
constexpr int kVectorK = 25;                   // the widest k the vector unpack takes
constexpr int kMaxOrder = 8;                   // what the decoder takes
constexpr int kEncodeOrder = 3;                // what the encoder tries
constexpr int kLightOrder = 2;                 // what it tries for a packed block: order 3
                                               // costs a sixth more decode for 1.5 % of size
constexpr int kRun = 64;                       // values that share a width, packed
constexpr int kRunsPerGroup = kGroup / kRun;
constexpr int kRunsPerBlock = kBlock / kRun;
constexpr int kPackedMode = 4;                 // the mode bit of a packed block
constexpr int kAlignedMode = 8;                // and of a packed block at aligned widths (#1343)
constexpr int kUltraOrder = 1;                 // ultra light's predictors: one running sum to undo
// The widths an aligned run may take, by its 3-bit code.
constexpr int kAlignedWidths[] = {0, 8, 12, 16, 20, 24, 32};
constexpr int kAlignedCodes = 7;
// How a block is held: split Rice, packed (light), or packed at aligned
// widths (ultra light).
enum Packing { kRice = 0, kPacked = 1, kUltra = 2 };
constexpr int kMinLag = 8;                     // the shortest cycle: eight values at a time
constexpr int kLagCost = 16;                   // a cycle's lag in the channel's header, bits
constexpr int kLpcBit = 0x80;                  // the predictor byte of a linear predictor
constexpr int kLpcMaxOrder = 32;               // its most taps
constexpr int kLpcMaxShift = 15;               // the most fraction bits of its coefficients
constexpr int kLpcOrders[] = {8, 16, 32};      // what the encoder tries
// The decoder's working memory for a channel with a linear predictor: the
// taps each of eight values takes from the values before the eight, then
// the samples before the block and the block's values, 16 bits each.
constexpr int kLpcMats = 8 * kLpcMaxOrder;
constexpr size_t kLpcStride = kLpcMats + kLpcMaxOrder + kBlock + 16;
// The frames before a block the encoder keeps for its predictors.
constexpr int kBack = kLpcMaxOrder;
// One channel's positions of the unary stream's ones: the -1 before the
// first, one per value, and room for the eight a byte may add past the end.
constexpr size_t kMarkStride = 1 + kBlock + 128;

uint32_t ld32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}
uint64_t ld64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, 8);
  return v;
}
void st32(SampleBytes& o, uint32_t v) {
  for (int i = 0; i < 4; ++i) o.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
uint32_t zigzag(int32_t v) {
  return (static_cast<uint32_t>(v) << 1) ^ static_cast<uint32_t>(v >> 31);
}
int bitLength(uint32_t v) { return v ? 32 - std::countl_zero(v) : 0; }

// The carries of the cascaded sums that undo an order-`order` difference,
// from the samples before the block, newest first.
void initCarry(int order, const int32_t* hist, int32_t* carry) {
  int32_t tmp[kMaxOrder + 1];
  for (int i = 0; i < order; ++i) tmp[i] = hist[i];
  for (int m = 0; m < order; ++m) {
    carry[m] = tmp[0];
    for (int i = 0; i + 1 < order - m; ++i)
      tmp[i] = static_cast<int32_t>(static_cast<uint32_t>(tmp[i]) - static_cast<uint32_t>(tmp[i + 1]));
  }
}

// ------------------------------------------------------------------ encoder

// Bits least significant first, four bytes at a time into room it makes
// ahead in `out`; flush trims `out` to what was written. Nothing else may
// touch `out` between the writer's start and its flush.
struct BitWriter {
  SampleBytes& out;
  size_t pos;
  uint64_t acc = 0;
  int n = 0;
  explicit BitWriter(SampleBytes& o) : out(o), pos(o.size()) {}
  void room() {
    // A little at a time: what is made room for is zeroed, and flush trims
    // it again.
    if (pos + 8 > out.size()) out.resize(pos + 256);
  }
  void put(uint32_t v, int bits) {  // bits <= 32
    acc |= static_cast<uint64_t>(v) << n;
    n += bits;
    if (n >= 32) {
      room();
      const uint32_t word = static_cast<uint32_t>(acc);
      std::memcpy(out.data() + pos, &word, 4);
      pos += 4;
      acc >>= 32;
      n -= 32;
    }
  }
  void flush() {
    room();
    while (n > 0) {
      out[pos++] = static_cast<uint8_t>(acc);
      acc >>= 8;
      n -= 8;
    }
    out.resize(pos);
    acc = 0;
    n = 0;
  }
};

// One signal of a block at one predictor order.
struct Candidate {
  uint64_t bits = ~0ull;
  int order = 0;
  std::vector<uint32_t> u;  // the residuals, zigzagged, padded to whole groups
  uint8_t k[kGroupsPerBlock] = {};
  uint8_t w[kRunsPerBlock] = {};  // packed: each run's width
  int groups = 0;
  int32_t hist[kMaxOrder] = {};
  int lag = 0, half = 0, gain = 0;  // the cycle stage; gain 0 for none
  int lpc = 0, shift = 0;           // Max: the linear predictor's taps; 0 for none
  int16_t q[kLpcMaxOrder] = {};     // its coefficients, q[k - 1] for the value k back
  int16_t back[kLpcMaxOrder] = {};  // the samples before the block, newest first
};

// The best k for one group, and its cost in bits.
int pickK(const uint32_t* u, uint64_t& bits) {
  uint64_t sum = 0;
  for (int i = 0; i < kGroup; ++i) sum += u[i];
  const uint64_t mean = sum / kGroup;
  const int guess = mean ? bitLength(static_cast<uint32_t>(std::min<uint64_t>(mean, 0xFFFFFFFFu))) - 1 : 0;
  // The quotients' sums at the five k around the guess, in one pass.
  const int k0 = std::max(0, guess - 2);
  const int k1 = std::min(kMaxK, guess + 2);
  uint64_t qs[5] = {};
  for (int i = 0; i < kGroup; ++i) {
    const uint32_t v = u[i] >> k0;
    qs[0] += v;
    qs[1] += v >> 1;
    qs[2] += v >> 2;
    qs[3] += v >> 3;
    qs[4] += v >> 4;
  }
  int best = 0;
  uint64_t bestBits = ~0ull;
  for (int k = k0; k <= k1; ++k) {
    const uint64_t q = qs[k - k0];
    const uint64_t b = static_cast<uint64_t>(kGroup) * static_cast<uint64_t>(k + 1) + q;
    if (b < bestBits) {
      bestBits = b;
      best = k;
    }
  }
  bits = bestBits;
  return best;
}

// The residuals the order-`order` fixed predictor leaves for the block's n
// frames, into e. `t` is frame 0 of the block; t[-1] to t[-kMaxOrder] are
// the frames before.
// Out of place, one order at a time, forward: loops the compiler vectorizes.
void differences(const int32_t* t, int n, int order, int32_t* e) {
  uint32_t a[kBlock + kMaxOrder], b[kBlock + kMaxOrder];
  const int size = order + n;
  for (int i = 0; i < size; ++i) a[i] = static_cast<uint32_t>(t[i - order]);
  uint32_t* from = a;
  uint32_t* to = b;
  for (int m = 0; m < order; ++m) {
    // Values m + 1 on hold the next order; those before are not read again.
    for (int i = m + 1; i < size; ++i) to[i] = from[i] - from[i - 1];
    std::swap(from, to);
  }
  for (int i = 0; i < n; ++i) e[i] = static_cast<int32_t>(from[order + i]);
}

// What the cycle stage takes from residual i: (e[i - lag] * g >> 2), or
// with `half` the point between two residuals, ((e[i - lag] + e[i - lag -
// 1]) * g >> 3), from value lag + half on; in arithmetic that wraps.
inline uint32_t cycleShare(const int32_t* e, int i, int lag, int half, int g) {
  uint32_t back = static_cast<uint32_t>(e[i - lag]);
  if (half) back += static_cast<uint32_t>(e[i - lag - 1]);
  return static_cast<uint32_t>(static_cast<int32_t>(back * static_cast<uint32_t>(g)) >> (2 + half));
}

// The residual less its share a period back: r[i] = e[i] - share.
void cycleResiduals(const int32_t* e, int n, int lag, int half, int g, int32_t* r) {
  for (int i = 0; i < n; ++i) {
    uint32_t v = static_cast<uint32_t>(e[i]);
    if (i >= lag + half) v -= cycleShare(e, i, lag, half, g);
    r[i] = static_cast<int32_t>(v);
  }
}

// About what n residuals cost split Rice: each group at the k its mean
// gives. Close enough to rank candidates before one is coded in full.
uint64_t estimateBits(const int32_t* r, int n) {
  uint64_t total = 0;
  for (int g0 = 0; g0 < n; g0 += kGroup) {
    const int count = std::min(kGroup, n - g0);
    uint64_t sum = 0;
    for (int i = 0; i < count; ++i) sum += zigzag(r[g0 + i]);
    const uint64_t mean = sum / static_cast<uint64_t>(count);
    const int k = mean ? bitLength(static_cast<uint32_t>(std::min<uint64_t>(mean, 0xFFFFFFFFu))) - 1 : 0;
    total += static_cast<uint64_t>(count) * static_cast<uint64_t>(k + 1) + (sum >> k);
  }
  return total;
}

void costResiduals(const int32_t* e, int n, int padded, int packing, Candidate& c);
void costZigzagged(int padded, int packing, Candidate& c);

// `t` is frame 0 of the block; t[-1] to t[-kMaxOrder] are the frames before.
// Packed, a run costs its width in every value; otherwise a group costs its
// Rice code.
void analyse(const int32_t* t, int n, int padded, int order, int packing, Candidate& c) {
  c.order = order;
  c.lag = 0;
  c.half = 0;
  c.gain = 0;
  c.lpc = 0;
  for (int i = 0; i < kMaxOrder; ++i) c.hist[i] = i < order ? t[-1 - i] : 0;
  if (order <= 3) {
    // The differences of up to third order in one pass from the samples,
    // zigzagged as they go: t[i] - t[i-1], t[i] - 2 t[i-1] + t[i-2], ...
    // in arithmetic that wraps, as differences() works.
    c.u.resize(static_cast<size_t>(padded));
    uint32_t* u = c.u.data();
    const auto at = [t](int i) { return static_cast<uint32_t>(t[i]); };
    switch (order) {
      case 0:
        for (int i = 0; i < n; ++i) u[i] = zigzag(static_cast<int32_t>(at(i)));
        break;
      case 1:
        for (int i = 0; i < n; ++i) u[i] = zigzag(static_cast<int32_t>(at(i) - at(i - 1)));
        break;
      case 2:
        for (int i = 0; i < n; ++i) u[i] = zigzag(static_cast<int32_t>(at(i) - 2u * at(i - 1) + at(i - 2)));
        break;
      default:
        for (int i = 0; i < n; ++i)
          u[i] = zigzag(static_cast<int32_t>(at(i) - 3u * at(i - 1) + 3u * at(i - 2) - at(i - 3)));
        break;
    }
    std::fill(u + n, u + padded, 0u);
    costZigzagged(padded, packing, c);
    return;
  }
  thread_local std::vector<int32_t> e;
  e.resize(static_cast<size_t>(kBlock));
  differences(t, n, order, e.data());
  costResiduals(e.data(), n, padded, packing, c);
}

// The same with the cycle stage after the predictor.
void analyseCycle(const int32_t* t, int n, int padded, int order, int lag, int half, int g,
                  Candidate& c) {
  std::vector<int32_t> e(static_cast<size_t>(n)), r(static_cast<size_t>(n));
  differences(t, n, order, e.data());
  cycleResiduals(e.data(), n, lag, half, g, r.data());
  c.order = order;
  c.lag = lag;
  c.half = half;
  c.gain = g;
  c.lpc = 0;
  for (int i = 0; i < kMaxOrder; ++i) c.hist[i] = i < order ? t[-1 - i] : 0;
  costResiduals(r.data(), n, padded, false, c);
  if (c.bits != ~0ull) c.bits += kLagCost;
}

// The cheapest cycle for one signal of a block, coded into c: lags a frame
// either side of the pipe's period in half frames, gains a half, three
// quarters and one, predictor orders 0 to 3, ranked by estimate. False when the period gives
// the block no lag to try.
bool bestCycle(const int32_t* t, int n, int padded, int period, std::vector<int32_t>& e,
               std::vector<int32_t>& r, Candidate& c) {
  e.resize(static_cast<size_t>(n));
  r.resize(static_cast<size_t>(n));
  uint64_t least = ~0ull;
  int bestOrder = 0, bestLag = 0, bestHalf = 0, bestGain = 0;
  for (int order = 0; order <= kEncodeOrder; ++order) {
    differences(t, n, order, e.data());
    for (int twice = 2 * period - 2; twice <= 2 * period + 2; ++twice) {
      const int lag = twice >> 1, half = twice & 1;
      if (lag < kMinLag || lag + half >= n - kGroup / 4) continue;
      for (int g = 2; g <= 4; ++g) {
        cycleResiduals(e.data(), n, lag, half, g, r.data());
        const uint64_t bits = estimateBits(r.data(), n) + static_cast<uint64_t>(order) * 32;
        if (bits < least) {
          least = bits;
          bestOrder = order;
          bestLag = lag;
          bestHalf = half;
          bestGain = g;
        }
      }
    }
  }
  if (bestLag == 0) return false;
  analyseCycle(t, n, padded, bestOrder, bestLag, bestHalf, bestGain, c);
  return true;
}

// Max: the covariance of the block's values and their delays, R[j][k] the
// sum over the block of t[i - j] * t[i - k], j and k 0 to kLpcMaxOrder, in
// a square of kLpcMaxOrder + 1. The first row is summed; every other entry
// is its neighbour up and left, with the frame that enters added and the
// frame that leaves taken away. Exact for 16-bit values.
void lpcCovariance(const int32_t* t, int n, double* R) {
  constexpr int D = kLpcMaxOrder + 1;
  for (int k = 0; k < D; ++k) {
    int64_t s = 0;
    for (int i = 0; i < n; ++i) s += static_cast<int64_t>(t[i]) * t[i - k];
    R[k] = R[k * D] = static_cast<double>(s);
  }
  for (int j = 1; j < D; ++j)
    for (int k = j; k < D; ++k) {
      const int64_t enters = static_cast<int64_t>(t[-j]) * t[-k];
      const int64_t leaves = static_cast<int64_t>(t[n - j]) * t[n - k];
      R[j * D + k] = R[k * D + j] = R[(j - 1) * D + k - 1] + static_cast<double>(enters - leaves);
    }
}

// The `order` coefficients that predict t[i] best from the values before it,
// a[k - 1] weighing t[i - k], least squares by Cholesky on the covariance.
// False when the fit fails.
bool lpcFit(const double* R, int order, double* a) {
  constexpr int D = kLpcMaxOrder + 1;
  double L[kLpcMaxOrder][kLpcMaxOrder];
  double trace = 0.0;
  for (int j = 1; j <= order; ++j) trace += R[j * D + j];
  const double ridge = 1e-9 * trace / order + 1e-3;  // keeps a pure tone solvable
  for (int j = 0; j < order; ++j)
    for (int k = 0; k <= j; ++k) {
      double s = R[(j + 1) * D + k + 1] + (j == k ? ridge : 0.0);
      for (int m = 0; m < k; ++m) s -= L[j][m] * L[k][m];
      if (j == k) {
        if (!(s > 0.0)) return false;
        L[j][j] = std::sqrt(s);
      } else {
        L[j][k] = s / L[k][k];
      }
    }
  double y[kLpcMaxOrder];
  for (int j = 0; j < order; ++j) {
    double s = R[(j + 1) * D];
    for (int m = 0; m < j; ++m) s -= L[j][m] * y[m];
    y[j] = s / L[j][j];
  }
  for (int j = order - 1; j >= 0; --j) {
    double s = y[j];
    for (int m = j + 1; m < order; ++m) s -= L[m][j] * a[m];
    a[j] = s / L[j][j];
  }
  return true;
}

// What the linear predictor leaves: r[i] = t[i] - (the sum of q[k - 1] *
// t[i - k], k 1 to order, in arithmetic that wraps) >> shift. The decoder
// reads the values back as 16 bits, so the predictor does too.
void lpcResiduals(const int32_t* t, int n, int order, const int16_t* q, int shift, int32_t* r) {
  for (int i = 0; i < n; ++i) {
    uint32_t acc = 0;
    for (int k = 1; k <= order; ++k)
      acc += static_cast<uint32_t>(q[k - 1] * static_cast<int16_t>(t[i - k]));
    r[i] = static_cast<int32_t>(static_cast<uint32_t>(t[i]) -
                                static_cast<uint32_t>(static_cast<int32_t>(acc) >> shift));
  }
}

// The cheapest linear predictor for one signal of a block, 8, 16 or 32 taps,
// coded into `best`; `work` is room for the others. False when the signal
// does not fit 16 bits, block and history, or no fit holds.
bool bestLpc(const int32_t* t, int n, int padded, std::vector<int32_t>& r, Candidate& best,
             Candidate& work) {
  for (int i = -kLpcMaxOrder; i < n; ++i)
    if (t[i] < INT16_MIN || t[i] > INT16_MAX) return false;
  constexpr int D = kLpcMaxOrder + 1;
  double R[D * D];
  lpcCovariance(t, n, R);
  r.resize(static_cast<size_t>(n));
  best.bits = ~0ull;
  bool found = false;
  for (const int order : kLpcOrders) {
    if (n <= 8 * order) continue;  // a short block pays more for the taps than they save
    double a[kLpcMaxOrder];
    if (!lpcFit(R, order, a)) continue;
    double most = 0.0;
    bool finite = true;
    for (int k = 0; k < order; ++k) {
      most = std::max(most, std::fabs(a[k]));
      finite = finite && std::isfinite(a[k]);
    }
    if (!finite) continue;
    int shift = kLpcMaxShift;
    while (shift > 0 && most * static_cast<double>(1 << shift) > 32767.0) --shift;
    if (most * static_cast<double>(1 << shift) > 32767.0) continue;
    work.order = 0;
    work.lag = work.half = work.gain = 0;
    work.lpc = order;
    work.shift = shift;
    for (int k = 0; k < kLpcMaxOrder; ++k) {
      work.q[k] = k < order ? static_cast<int16_t>(std::lround(a[k] * static_cast<double>(1 << shift))) : 0;
      work.back[k] = k < order ? static_cast<int16_t>(t[-1 - k]) : 0;
    }
    lpcResiduals(t, n, order, work.q, shift, r.data());
    costResiduals(r.data(), n, padded, false, work);
    work.bits += 8 + static_cast<uint64_t>(order) * 32;  // the shift, the coefficients, the history
    if (work.bits < best.bits) {
      std::swap(best, work);
      found = true;
    }
  }
  return found;
}

// In place, a power of two long.
void fft(std::vector<std::complex<double>>& a, bool inverse) {
  const size_t n = a.size();
  for (size_t i = 1, j = 0; i < n; ++i) {
    size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  constexpr double kTwoPi = 6.283185307179586;
  for (size_t len = 2; len <= n; len <<= 1) {
    const double angle = (inverse ? kTwoPi : -kTwoPi) / static_cast<double>(len);
    const std::complex<double> step(std::cos(angle), std::sin(angle));
    for (size_t i = 0; i < n; i += len) {
      std::complex<double> w(1.0, 0.0);
      for (size_t k = 0; k < len / 2; ++k) {
        const std::complex<double> u = a[i + k], v = a[i + k + len / 2] * w;
        a[i + k] = u + v;
        a[i + k + len / 2] = u - v;
        w *= step;
      }
    }
  }
}

// The pipe's period in frames: the strongest peak of the autocorrelation of
// up to 8192 frames of the first channel from the sample's middle, past its
// first fall below zero, when it holds at least 0.3 of the energy. 0 when
// the sample has none.
int samplePeriod(const int32_t* samples, uint64_t frames, int channels) {
  constexpr size_t kWindow = 8192;
  const size_t len = static_cast<size_t>(std::min<uint64_t>(frames, kWindow));
  if (len < 4 * kMinLag) return 0;
  const size_t first = static_cast<size_t>((frames - len) / 2);
  double mean = 0.0;
  for (size_t i = 0; i < len; ++i) mean += samples[(first + i) * static_cast<size_t>(channels)];
  mean /= static_cast<double>(len);
  std::vector<std::complex<double>> a(std::bit_ceil(2 * len));
  for (size_t i = 0; i < len; ++i) a[i] = samples[(first + i) * static_cast<size_t>(channels)] - mean;
  fft(a, false);
  for (auto& v : a) v = std::norm(v);
  fft(a, true);
  const size_t top = std::min(len / 2, static_cast<size_t>(kBlock));
  const double energy = a[0].real();
  if (energy <= 0.0) return 0;
  size_t lo = 1;
  while (lo < top && a[lo].real() >= 0.0) ++lo;
  if (lo >= top) return 0;
  size_t peak = lo;
  for (size_t i = lo; i < top; ++i)
    if (a[i].real() > a[peak].real()) peak = i;
  if (a[peak].real() < 0.3 * energy || peak + 1 >= top) return 0;
  const double y0 = a[peak - 1].real(), y1 = a[peak].real(), y2 = a[peak + 1].real();
  const double den = y0 - 2.0 * y1 + y2;
  const double at = static_cast<double>(peak) + (den != 0.0 ? 0.5 * (y0 - y2) / den : 0.0);
  return static_cast<int>(std::lround(at));
}

// Residuals into the candidate's body and its cost, with its header: the
// order's samples before the block and the k or widths.
void costResiduals(const int32_t* e, int n, int padded, int packing, Candidate& c) {
  c.u.assign(static_cast<size_t>(padded), 0);
  for (int i = 0; i < n; ++i) c.u[static_cast<size_t>(i)] = zigzag(e[i]);
  costZigzagged(padded, packing, c);
}

// The cost of the candidate's zigzagged residuals, c.u, padded.
void costZigzagged(int padded, int packing, Candidate& c) {
  const int order = c.order;
  c.groups = padded / kGroup;
  if (packing != kRice) {
    const int runs = padded / kRun;
    const bool aligned = packing == kUltra;
    uint64_t total = static_cast<uint64_t>(order) * 32 + static_cast<uint64_t>(runs) * (aligned ? 3 : 5);
    for (int j = 0; j < runs; ++j) {
      uint32_t all = 0;  // or'ed: the same bit length as the largest
      const uint32_t* run = c.u.data() + static_cast<size_t>(j) * kRun;
      for (int i = 0; i < kRun; ++i) all |= run[i];
      int w = bitLength(all);
      // Aligned: the next width of the set.
      if (aligned)
        for (int code = 0; code < kAlignedCodes; ++code) {
          const int a = kAlignedWidths[code];
          if (a >= w) {
            w = a;
            break;
          }
        }
      c.w[j] = static_cast<uint8_t>(w);
      total += static_cast<uint64_t>(kRun) * static_cast<uint64_t>(w);
      if (!aligned && w > kMaxK) total = ~0ull;  // wider than a run's width can say
      if (total == ~0ull) break;
    }
    c.bits = total;
    return;
  }
  uint64_t total = static_cast<uint64_t>(order) * 32 + static_cast<uint64_t>(c.groups) * 5;
  for (int g = 0; g < c.groups; ++g) {
    uint64_t b = 0;
    c.k[g] = static_cast<uint8_t>(pickK(&c.u[static_cast<size_t>(g) * kGroup], b));
    total += b;
  }
  c.bits = total;
}

void writeBody(const Candidate& c, SampleBytes& out) {
  {
    BitWriter w(out);
    for (int g = 0; g < c.groups; ++g) w.put(c.k[g], 5);
    w.flush();
  }
  {
    BitWriter w(out);
    for (int g = 0; g < c.groups; ++g) {
      const int k = c.k[g];
      if (k == 0) continue;
      const uint32_t mask = k >= 32 ? ~0u : (1u << k) - 1;
      for (int i = 0; i < kGroup; ++i) w.put(c.u[static_cast<size_t>(g) * kGroup + static_cast<size_t>(i)] & mask, k);
    }
    w.flush();
  }
  const size_t start = out.size();
  {
    BitWriter w(out);
    for (int g = 0; g < c.groups; ++g) {
      const int k = c.k[g];
      for (int i = 0; i < kGroup; ++i) {
        uint32_t q = c.u[static_cast<size_t>(g) * kGroup + static_cast<size_t>(i)] >> k;
        while (q >= 32) {
          w.put(0, 32);
          q -= 32;
        }
        w.put(1u << q, static_cast<int>(q) + 1);
      }
    }
    w.flush();
  }
  while ((out.size() - start) % 8) out.push_back(0);
}

// A run of 64 values at width w is 8 * w bytes, so the runs stay whole bytes.
void writePackedBody(const Candidate& c, SampleBytes& out) {
  const int runs = c.groups * kRunsPerGroup;
  {
    BitWriter w(out);
    for (int j = 0; j < runs; ++j) w.put(c.w[j], 5);
    w.flush();
  }
  BitWriter w(out);
  for (int j = 0; j < runs; ++j) {
    const int width = c.w[j];
    if (width == 0) continue;
    for (int i = 0; i < kRun; ++i) w.put(c.u[static_cast<size_t>(j) * kRun + static_cast<size_t>(i)], width);
  }
  w.flush();
}

// Aligned: the code of each run's width, 3 bits each, then the values. A
// width of whole or half bytes keeps every run, and every pair of values in
// it, on a byte.
// Aligned runs: the code of each run's width, 3 bits each, then the values,
// 64 a run, as bytes as a bit writer would lay them: whole bytes, or pairs
// in 3 or 5.
void writeAlignedRuns(const uint32_t* values, const uint8_t* widths, int runs, SampleBytes& out) {
  {
    BitWriter w(out);
    for (int j = 0; j < runs; ++j) {
      int code = 0;
      while (code < kAlignedCodes && kAlignedWidths[code] != widths[j]) ++code;
      w.put(static_cast<uint32_t>(code), 3);
    }
    w.flush();
  }
  size_t bytes = 0;
  for (int j = 0; j < runs; ++j) bytes += static_cast<size_t>(widths[j]) * (kRun / 8);
  const size_t at = out.size();
  out.resize(at + bytes + 4);  // a 24-bit value is stored as four bytes, the last written over
  uint8_t* o = out.data() + at;
  for (int j = 0; j < runs; ++j) {
    const uint32_t* u = values + static_cast<size_t>(j) * kRun;
    switch (widths[j]) {
      case 0:
        break;
      case 8:
        for (int i = 0; i < kRun; ++i) *o++ = static_cast<uint8_t>(u[i]);
        break;
      case 12:
        for (int i = 0; i < kRun; i += 2, o += 3) {
          o[0] = static_cast<uint8_t>(u[i]);
          o[1] = static_cast<uint8_t>(((u[i] >> 8) & 15) | (u[i + 1] << 4));
          o[2] = static_cast<uint8_t>(u[i + 1] >> 4);
        }
        break;
      case 16:
        for (int i = 0; i < kRun; ++i) {
          const uint16_t v = static_cast<uint16_t>(u[i]);
          std::memcpy(o + 2 * i, &v, 2);
        }
        o += 2 * kRun;
        break;
      case 20:
        for (int i = 0; i < kRun; i += 2, o += 5) {
          o[0] = static_cast<uint8_t>(u[i]);
          o[1] = static_cast<uint8_t>(u[i] >> 8);
          o[2] = static_cast<uint8_t>(((u[i] >> 16) & 15) | (u[i + 1] << 4));
          o[3] = static_cast<uint8_t>(u[i + 1] >> 4);
          o[4] = static_cast<uint8_t>(u[i + 1] >> 12);
        }
        break;
      case 24:
        for (int i = 0; i < kRun; ++i) std::memcpy(o + 3 * i, &u[i], 4);  // u[i] < 2^24
        o += 3 * kRun;
        break;
      default:  // 32
        std::memcpy(o, u, 4 * kRun);
        o += 4 * kRun;
        break;
    }
  }
  out.resize(at + bytes);
}

void writeAlignedBody(const Candidate& c, SampleBytes& out) {
  writeAlignedRuns(c.u.data(), c.w, c.groups * kRunsPerGroup, out);
}

// Ultra light, stereo: a group of 256 frames as eight lanes, four chunks of
// 64 frames of each of the pair's signals, side by side. Lane c is chunk c
// of the first signal, lane 4 + c chunk c of the second; step i holds each
// lane's frame i. Every lane starts from its frame before, stored whole, and
// takes first differences: the decoder adds a step's eight values to the
// eight before, with nothing to carry from group to group, and finds each
// frame's two values in lanes c and 4 + c.
//
//     the mode byte: the stereo mode, kPackedMode, kAlignedMode, kLanesMode
//     each group's eight lane starts, 32 bits each
//     the aligned runs: eight steps of eight lanes a run, eight runs a group
constexpr int kLanesMode = 16;
// Adaptive (AdaptivePack.h): a mode byte of its own, where each group starts
// (u16, from the block's start), then the groups.
constexpr int kAdaptiveMode = 32;
constexpr int kLaneChunk = kGroup / 4;              // frames a lane takes of a group
constexpr int kLaneRunsPerGroup = kLaneChunk / 8;   // runs of eight steps

// A signal's value at frame f of the block, held at the last frame past it.
inline uint32_t laneValue(const int32_t* t, int n, int f) {
  return static_cast<uint32_t>(t[std::min(f, n - 1)]);
}

void encodeLanesBlock(const int32_t* const* sig, int n, SampleBytes& out) {
  static constexpr int kPairs[4][2] = {{0, 1}, {0, 2}, {2, 1}, {3, 2}};
  const int groups = (n + kGroup - 1) / kGroup;
  const int runs = groups * kLaneRunsPerGroup;
  thread_local std::vector<uint32_t> u;
  thread_local std::vector<uint8_t> widths;
  thread_local std::vector<uint32_t> diff[4];
  const int padded = groups * kGroup;
  u.resize(static_cast<size_t>(runs) * kRun);
  widths.resize(static_cast<size_t>(runs));
  // Each signal's first differences, zigzagged, once: 0 past the last frame.
  for (int s = 0; s < 4; ++s) {
    diff[s].assign(static_cast<size_t>(padded), 0u);
    const int32_t* x = sig[s];
    uint32_t* d = diff[s].data();
    for (int f = 0; f < n; ++f)
      d[f] = zigzag(static_cast<int32_t>(static_cast<uint32_t>(x[f]) - static_cast<uint32_t>(x[f - 1])));
  }
  // The values of a pair in stored order, and each run's width.
  const auto lay = [&](int m, bool write) {
    const uint32_t* a = diff[kPairs[m][0]].data();
    const uint32_t* b = diff[kPairs[m][1]].data();
    uint64_t bits = 0;
    for (int g = 0; g < groups; ++g)
      for (int r = 0; r < kLaneRunsPerGroup; ++r) {
        const size_t run = static_cast<size_t>(g) * kLaneRunsPerGroup + static_cast<size_t>(r);
        uint32_t* o = u.data() + run * kRun;
        const int f0 = g * kGroup + r * 8;
        uint32_t all = 0;
        for (int s = 0; s < 8; ++s)
          for (int lane = 0; lane < 8; ++lane) {
            const uint32_t z = (lane < 4 ? a : b)[f0 + (lane & 3) * kLaneChunk + s];
            if (write) o[s * 8 + lane] = z;
            all |= z;
          }
        int w = bitLength(all);
        for (int code = 0; code < kAlignedCodes; ++code)
          if (kAlignedWidths[code] >= w) {
            w = kAlignedWidths[code];
            break;
          }
        widths[run] = static_cast<uint8_t>(w);
        bits += static_cast<uint64_t>(w) * kRun;
      }
    return bits;
  };
  int best = 0;
  uint64_t least = ~0ull;
  for (int m = 0; m < 4; ++m) {
    const uint64_t bits = lay(m, false);
    if (bits < least) {
      least = bits;
      best = m;
    }
  }
  lay(best, true);
  out.push_back(static_cast<uint8_t>(best | kPackedMode | kAlignedMode | kLanesMode));
  const int32_t* a = sig[kPairs[best][0]];
  const int32_t* b = sig[kPairs[best][1]];
  for (int g = 0; g < groups; ++g)
    for (int lane = 0; lane < 8; ++lane) {
      const int f = g * kGroup + (lane & 3) * kLaneChunk;
      st32(out, laneValue(lane < 4 ? a : b, n, f - 1));
    }
  writeAlignedRuns(u.data(), widths.data(), runs, out);
}


// ------------------------------------------------------------------ kernels

// The tables the vector unpack and the byte-at-a-time mark parse read.
struct Tables {
  alignas(16) uint8_t shuffle[kVectorK + 1][8][16];
  alignas(16) uint32_t multiply[kVectorK + 1][8][4];
  uint16_t start[kVectorK + 1][8];
  alignas(16) uint8_t markPos[256][8];
  uint8_t markCount[256];
  // The AVX2 unpack of a packed run: eight values of w bits are w bytes, so
  // every eight start on a byte. The low half's four values start at its
  // first byte, the high half's at byte packedHigh; each lane takes the four
  // bytes its value starts in and shifts right by packedShift.
  alignas(32) uint8_t packedShuffle[kVectorK + 1][32];
  alignas(32) uint32_t packedShift[kVectorK + 1][8];
  uint8_t packedHigh[kVectorK + 1];
  Tables() {
    std::memset(this, 0, sizeof *this);
    for (int w = 0; w <= kVectorK; ++w) {
      packedHigh[w] = static_cast<uint8_t>((4 * w) >> 3);
      for (int l = 0; l < 8; ++l) {
        const int bit = l * w;
        const int base = l < 4 ? 0 : 8 * packedHigh[w];
        const int off = (bit - base) >> 3;
        for (int b = 0; b < 4; ++b) packedShuffle[w][4 * l + b] = static_cast<uint8_t>(off + b);
        packedShift[w][l] = static_cast<uint32_t>((bit - base) & 7);
      }
    }
    for (int b = 0; b < 256; ++b) {
      int c = 0;
      for (int i = 0; i < 8; ++i)
        if ((b >> i) & 1) markPos[b][c++] = static_cast<uint8_t>(i);
      markCount[b] = static_cast<uint8_t>(c);
    }
    // Eight vectors of four values each take 4 * k bytes. Vector j's values
    // start at bit 4 * j * k; each lane loads the four bytes its value starts
    // in and shifts it into place with a multiply and a right shift.
    for (int k = 0; k <= kVectorK; ++k)
      for (int j = 0; j < 8; ++j) {
        const int byteStart = (4 * j * k) >> 3;
        start[k][j] = static_cast<uint16_t>(byteStart);
        for (int l = 0; l < 4; ++l) {
          const int bit = (4 * j + l) * k;
          const int off = (bit >> 3) - byteStart;
          for (int b = 0; b < 4; ++b) shuffle[k][j][4 * l + b] = static_cast<uint8_t>(off + b);
          multiply[k][j][l] = 1u << (7 - (bit & 7));
        }
      }
  }
};
const Tables& tables() {
  static const Tables t;
  return t;
}

// One group of a channel with a linear predictor, for the kernels: x[i] =
// r[i] + (the sum of q[k - 1] * h[i - k], k 1 to taps, in arithmetic that
// wraps) >> shift. `h` holds the channel's values at 16 bits, the group's
// first at h[0] and the 32 before it below; the group's values go there
// too. q is 0 past the predictor's order. `mats` is for the vector kernels.
struct LpcRun {
  const int32_t* r;
  int32_t* x;
  int16_t* h;
  const int16_t* q;
  const int16_t* mats;
  int taps, shift;
};

// The plain kernels: every machine, and the reference the vector ones match.
struct Plain {
  // The positions of the ones of the unary stream (`words` 8-byte words):
  // marks[1 + i] is where value i's code ends; marks[0] is -1.
  static void marks(const uint8_t* unary, size_t words, int n, int32_t* marks) {
    uint32_t* p = reinterpret_cast<uint32_t*>(marks) + 1;
    marks[0] = -1;
    size_t count = 0;
    for (size_t wi = 0; wi < words && count < static_cast<size_t>(n); ++wi) {
      uint64_t w = ld64(unary + 8 * wi);
      while (w) {
        p[count++] = static_cast<uint32_t>(wi) * 64 + static_cast<uint32_t>(std::countr_zero(w));
        w &= w - 1;
      }
    }
    // A stream with too few ones is damaged; what it decodes to fails the
    // width check.
    for (size_t i = count; i < static_cast<size_t>(n); ++i) p[i] = count ? p[count - 1] : 0;
  }

  // One group's values, the low bits from `low` and q from the marks.
  static void group(const uint8_t* low, unsigned k, const int32_t* marks, int32_t* r) {
    const uint32_t mask = k >= 32 ? ~0u : (1u << k) - 1;
    for (int i = 0; i < kGroup; ++i) {
      const uint64_t bit = static_cast<uint64_t>(i) * k;
      uint32_t v = k ? static_cast<uint32_t>(ld64(low + (bit >> 3)) >> (bit & 7)) & mask : 0;
      v |= static_cast<uint32_t>(marks[i] - marks[i - 1] - 1) << k;
      r[i] = static_cast<int32_t>((v >> 1) ^ (0u - (v & 1u)));
    }
  }

  // One packed run: kRun values of w bits each.
  static void packed(const uint8_t* low, unsigned w, int32_t* r) {
    const uint32_t mask = w >= 32 ? ~0u : (1u << w) - 1;
    for (int i = 0; i < kRun; ++i) {
      const uint64_t bit = static_cast<uint64_t>(i) * w;
      const uint32_t v = w ? static_cast<uint32_t>(ld64(low + (bit >> 3)) >> (bit & 7)) & mask : 0;
      r[i] = static_cast<int32_t>((v >> 1) ^ (0u - (v & 1u)));
    }
  }

  template <int P>
  static void prefix(const int32_t* r, int32_t* x, int32_t* carry) {
    for (int i = 0; i < kGroup; ++i) {
      uint32_t v = static_cast<uint32_t>(r[i]);
      for (int m = P - 1; m >= 0; --m) {
        v += static_cast<uint32_t>(carry[m]);
        carry[m] = static_cast<int32_t>(v);
      }
      x[i] = static_cast<int32_t>(v);
    }
  }

  // Undoes the cycle stage over `count` residuals from value `from` of the
  // block: e[i] = r[i] + its share a period back (cycleShare), in 32-bit
  // arithmetic that wraps. `e` holds the block's values before `from`.
  static void cycle(const int32_t* r, int32_t* e, int from, int count, int lag, int half, int g) {
    for (int i = 0; i < count; ++i) {
      const int at = from + i;
      uint32_t v = static_cast<uint32_t>(r[i]);
      if (at >= lag + half) v += cycleShare(e, at, lag, half, g);
      e[at] = static_cast<int32_t>(v);
    }
  }

  // Undoes the linear predictor over a group.
  static void lpc(const LpcRun& c) {
    for (int i = 0; i < kGroup; ++i) {
      uint32_t acc = 0;
      for (int k = 1; k <= c.taps; ++k) acc += static_cast<uint32_t>(c.q[k - 1] * c.h[i - k]);
      const int32_t v = static_cast<int32_t>(static_cast<uint32_t>(c.r[i]) +
                                             static_cast<uint32_t>(static_cast<int32_t>(acc) >> c.shift));
      c.x[i] = v;
      c.h[i] = static_cast<int16_t>(v);
    }
  }
  // Both channels of a stereo group.
  static void lpc2(const LpcRun& a, const LpcRun& b) {
    lpc(a);
    lpc(b);
  }

  // The smallest and largest of `count` values, folded into lo and hi.
  static void range(const int32_t* v, size_t count, int32_t& lo, int32_t& hi) {
    // In locals: the values could alias lo and hi, which keeps them in memory.
    int32_t l = lo, h = hi;
    for (size_t i = 0; i < count; ++i) {
      l = std::min(l, v[i]);
      h = std::max(h, v[i]);
    }
    lo = l;
    hi = h;
  }

  static void stereo(int mode, const int32_t* a, const int32_t* b, int32_t* out) {
    for (int i = 0; i < kGroup; ++i) {
      int32_t A = a[i], B = b[i];
      if (mode == 1) {
        B = static_cast<int32_t>(static_cast<uint32_t>(A) - static_cast<uint32_t>(B));
      } else if (mode == 2) {
        A = static_cast<int32_t>(static_cast<uint32_t>(A) + static_cast<uint32_t>(B));
      } else if (mode == 3) {
        const uint32_t sum = (static_cast<uint32_t>(A) << 1) | static_cast<uint32_t>(B & 1);
        A = static_cast<int32_t>(sum + static_cast<uint32_t>(B)) >> 1;
        B = static_cast<int32_t>(sum - static_cast<uint32_t>(B)) >> 1;
      }
      out[2 * i] = A;
      out[2 * i + 1] = B;
    }
  }
};

#if defined(MP_SR_X86) || defined(MP_SR_NEON)
// The eight values, each from what the values before the eight give and
// the ones before it among the eight, written out so they stay in
// registers. The tap on the value just before comes last: the rest is
// summed while that value is still on its way.
inline void lpcEight(const LpcRun& c, int b, const int32_t* pre, int32_t (&out)[8]) {
  const int16_t* q = c.q;
  const int32_t* r = c.r + b;
  const int shift = c.shift;
  auto put = [&](uint32_t sum, int j) {
    return static_cast<int32_t>(static_cast<uint32_t>(r[j]) + static_cast<uint32_t>(static_cast<int32_t>(sum) >> shift));
  };
  auto tap = [&](int k, int32_t v) { return static_cast<uint32_t>(q[k - 1] * static_cast<int16_t>(v)); };
  auto p = [&](int j) { return static_cast<uint32_t>(pre[j]); };
  const int32_t v0 = put(p(0), 0);
  const int32_t v1 = put(p(1) + tap(1, v0), 1);
  const int32_t v2 = put(p(2) + tap(2, v0) + tap(1, v1), 2);
  const int32_t v3 = put(p(3) + tap(3, v0) + tap(2, v1) + tap(1, v2), 3);
  const int32_t v4 = put(p(4) + tap(4, v0) + tap(3, v1) + tap(2, v2) + tap(1, v3), 4);
  const int32_t v5 = put(p(5) + tap(5, v0) + tap(4, v1) + tap(3, v2) + tap(2, v3) + tap(1, v4), 5);
  const int32_t v6 = put(p(6) + tap(6, v0) + tap(5, v1) + tap(4, v2) + tap(3, v3) + tap(2, v4) + tap(1, v5), 6);
  const int32_t v7 =
      put(p(7) + tap(7, v0) + tap(6, v1) + tap(5, v2) + tap(4, v3) + tap(3, v4) + tap(2, v5) + tap(1, v6), 7);
  out[0] = v0;
  out[1] = v1;
  out[2] = v2;
  out[3] = v3;
  out[4] = v4;
  out[5] = v5;
  out[6] = v6;
  out[7] = v7;
}
#endif

#if defined(MP_SR_NEON)
// The kernels of 64-bit ARM: the same numbers, four values at a time.
inline int32x4_t unzigzag(uint32x4_t z) {
  return vreinterpretq_s32_u32(
      veorq_u32(vshrq_n_u32(z, 1), vreinterpretq_u32_s32(vnegq_s32(vreinterpretq_s32_u32(vandq_u32(z, vdupq_n_u32(1)))))));
}

struct Vector {
  static void marks(const uint8_t* unary, size_t words, int n, int32_t* marks) {
    const Tables& T = tables();
    uint32_t* p = reinterpret_cast<uint32_t*>(marks) + 1;
    marks[0] = -1;
    size_t count = 0;
    // A byte at a time: the table gives the positions of its ones, eight
    // stored whatever the count, and the count moves the output on.
    for (size_t wi = 0; wi < words && count < static_cast<size_t>(n); ++wi) {
      const uint8_t* bytes = unary + 8 * wi;
      for (int j = 0; j < 8; ++j) {
        const unsigned by = bytes[j];
        const uint16x8_t v = vmovl_u8(vld1_u8(T.markPos[by]));
        const uint32x4_t base = vdupq_n_u32(static_cast<uint32_t>(wi * 64 + static_cast<unsigned>(j) * 8));
        vst1q_u32(p + count, vaddw_u16(base, vget_low_u16(v)));
        vst1q_u32(p + count + 4, vaddw_high_u16(base, v));
        count += T.markCount[by];
      }
    }
    for (size_t i = count; i < static_cast<size_t>(n); ++i) p[i] = count ? p[count - 1] : 0;
  }

  // Four values of k bits from the bytes at `s`, each moved into place with a
  // multiply and a shift, as the tables lay them out.
  static uint32x4_t four(const Tables& T, const uint8_t* s, unsigned k, int j, uint32x4_t mask) {
    const uint32x4_t v = vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(s + T.start[k][j]), vld1q_u8(T.shuffle[k][j])));
    return vandq_u32(vshrq_n_u32(vmulq_u32(v, vld1q_u32(T.multiply[k][j])), 7), mask);
  }

  static void group(const uint8_t* low, unsigned k, const int32_t* marks, int32_t* r) {
    if (k > static_cast<unsigned>(kVectorK)) {
      Plain::group(low, k, marks, r);
      return;
    }
    const Tables& T = tables();
    const int32x4_t one = vdupq_n_s32(1), shift = vdupq_n_s32(static_cast<int>(k));
    const uint32x4_t mask = vdupq_n_u32((1u << k) - 1);
    for (int b = 0; b < kGroup / 4; b += 8) {
      const uint8_t* blk = low + static_cast<size_t>(b >> 1) * k;  // 32 values: 4 * k bytes
      for (int jj = 0; jj < 8; ++jj) {
        const int j = b + jj;
        const int32x4_t q = vsubq_s32(vsubq_s32(vld1q_s32(marks + 4 * j), vld1q_s32(marks + 4 * j - 1)), one);
        const uint32x4_t v = vorrq_u32(vreinterpretq_u32_s32(vshlq_s32(q, shift)), four(T, blk, k, jj, mask));
        vst1q_s32(r + 4 * j, unzigzag(v));
      }
    }
  }

  static void packed(const uint8_t* low, unsigned w, int32_t* r) {
    if (w > static_cast<unsigned>(kVectorK)) {
      Plain::packed(low, w, r);
      return;
    }
    if (w == 0) {
      std::memset(r, 0, sizeof(int32_t) * kRun);
      return;
    }
    const Tables& T = tables();
    const uint32x4_t mask = vdupq_n_u32((1u << w) - 1);
    for (int b = 0; b < kRun / 4; b += 8) {
      const uint8_t* blk = low + static_cast<size_t>(b >> 1) * w;  // 32 values: 4 * w bytes
      for (int jj = 0; jj < 8; ++jj) vst1q_s32(r + 4 * (b + jj), unzigzag(four(T, blk, w, jj, mask)));
    }
  }

  template <int P>
  static void prefix(const int32_t* r, int32_t* x, int32_t* carry) {
    if constexpr (P == 0) {
      std::memcpy(x, r, sizeof(int32_t) * kGroup);
    } else {
      const int32x4_t zero = vdupq_n_s32(0);
      int32x4_t c[P];
      for (int m = 0; m < P; ++m) c[m] = vdupq_n_s32(carry[m]);
      for (int i = 0; i < kGroup; i += 4) {
        int32x4_t v = vld1q_s32(r + i);
        for (int m = P - 1; m >= 0; --m) {
          v = vaddq_s32(v, vextq_s32(zero, v, 3));
          v = vaddq_s32(v, vextq_s32(zero, v, 2));
          v = vaddq_s32(v, c[m]);
          c[m] = vdupq_laneq_s32(v, 3);
        }
        vst1q_s32(x + i, v);
      }
      for (int m = 0; m < P; ++m) carry[m] = vgetq_lane_s32(c[m], 0);
    }
  }

  // Four at a time: a lag of 8 or more means the four values one lag back
  // are all done.
  static void cycle(const int32_t* r, int32_t* e, int from, int count, int lag, int half, int g) {
    int i = std::clamp(lag + half - from, 0, count);
    std::memcpy(e + from, r, sizeof(int32_t) * static_cast<size_t>(i));
    const int32x4_t shift = vdupq_n_s32(-(2 + half));
    for (; i + 4 <= count; i += 4) {
      const int at = from + i;
      int32x4_t back = vld1q_s32(e + at - lag);
      if (half) back = vaddq_s32(back, vld1q_s32(e + at - lag - 1));
      vst1q_s32(e + at, vaddq_s32(vld1q_s32(r + i), vshlq_s32(vmulq_n_s32(back, g), shift)));
    }
    Plain::cycle(r + i, e, from + i, count - i, lag, half, g);
  }

  // What value J of a run of eight takes from the values before the run: the
  // dot product with row J of `mats`, a1 the eight values just before the run
  // and a2 the eight before those, from registers; older ones from memory.
  template <int J>
  static int32x4_t lpcRow(const LpcRun& c, int b, int16x8_t a1, int16x8_t a2) {
    const int16_t* m = c.mats + J * kLpcMaxOrder;
    const int last = c.taps - 8;
    const auto add = [](int32x4_t sum, int16x8_t v, int16x8_t taps) {
      return vmlal_high_s16(vmlal_s16(sum, vget_low_s16(v), vget_low_s16(taps)), v, taps);
    };
    int32x4_t a = add(vdupq_n_s32(0), vextq_s16(a1, vdupq_n_s16(0), J), vld1q_s16(m + last));
    if (last > 0) {
      a = add(a, vextq_s16(a2, a1, J), vld1q_s16(m + last - 8));
      const int16_t* w = c.h + b + J - c.taps;
      for (int t = 0; t < last - 8; t += 8) a = add(a, vld1q_s16(w + t), vld1q_s16(m + t));
    }
    return a;
  }

  static void lpcBefore(const LpcRun& c, int b, int16x8_t a1, int16x8_t a2, int32_t* pre) {
    vst1q_s32(pre, vpaddq_s32(vpaddq_s32(lpcRow<0>(c, b, a1, a2), lpcRow<1>(c, b, a1, a2)),
                              vpaddq_s32(lpcRow<2>(c, b, a1, a2), lpcRow<3>(c, b, a1, a2))));
    vst1q_s32(pre + 4, vpaddq_s32(vpaddq_s32(lpcRow<4>(c, b, a1, a2), lpcRow<5>(c, b, a1, a2)),
                                  vpaddq_s32(lpcRow<6>(c, b, a1, a2), lpcRow<7>(c, b, a1, a2))));
  }

  // The run's values out, and at 16 bits for the runs after it. Built in a
  // register: a vector read of values just written singly waits for them.
  static int16x8_t lpcStore(const LpcRun& c, int b, const int32_t (&v)[8]) {
    int16x8_t h = vdupq_n_s16(static_cast<int16_t>(v[0]));
    h = vsetq_lane_s16(static_cast<int16_t>(v[1]), h, 1);
    h = vsetq_lane_s16(static_cast<int16_t>(v[2]), h, 2);
    h = vsetq_lane_s16(static_cast<int16_t>(v[3]), h, 3);
    h = vsetq_lane_s16(static_cast<int16_t>(v[4]), h, 4);
    h = vsetq_lane_s16(static_cast<int16_t>(v[5]), h, 5);
    h = vsetq_lane_s16(static_cast<int16_t>(v[6]), h, 6);
    h = vsetq_lane_s16(static_cast<int16_t>(v[7]), h, 7);
    for (int j = 0; j < 8; ++j) c.x[b + j] = v[j];
    vst1q_s16(c.h + b, h);
    return h;
  }

  static void lpc(const LpcRun& c) {
    int32_t pre[8], v[8];
    int16x8_t a1 = vld1q_s16(c.h - 8), a2 = vld1q_s16(c.h - 16);
    for (int b = 0; b < kGroup; b += 8) {
      lpcBefore(c, b, a1, a2, pre);
      lpcEight(c, b, pre, v);
      a2 = a1;
      a1 = lpcStore(c, b, v);
    }
  }

  // Both channels in one pass: each value waits for the one before it, so
  // the two chains run side by side.
  static void lpc2(const LpcRun& a, const LpcRun& c) {
    int32_t preA[8], preC[8], va[8], vc[8];
    int16x8_t a1 = vld1q_s16(a.h - 8), a2 = vld1q_s16(a.h - 16);
    int16x8_t c1 = vld1q_s16(c.h - 8), c2 = vld1q_s16(c.h - 16);
    for (int b = 0; b < kGroup; b += 8) {
      lpcBefore(a, b, a1, a2, preA);
      lpcBefore(c, b, c1, c2, preC);
      lpcEight(a, b, preA, va);
      lpcEight(c, b, preC, vc);
      a2 = a1;
      a1 = lpcStore(a, b, va);
      c2 = c1;
      c1 = lpcStore(c, b, vc);
    }
  }

  static void range(const int32_t* v, size_t count, int32_t& lo, int32_t& hi) {
    int32x4_t l = vdupq_n_s32(lo), h = vdupq_n_s32(hi);
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
      const int32x4_t x = vld1q_s32(v + i);
      l = vminq_s32(l, x);
      h = vmaxq_s32(h, x);
    }
    lo = vminvq_s32(l);
    hi = vmaxvq_s32(h);
    Plain::range(v + i, count - i, lo, hi);
  }

  // The two signals of a pair from the two that were stored.
  static void joinPairs(int mode, int32x4_t& A, int32x4_t& B) {
    if (mode == 1) {
      B = vsubq_s32(A, B);
    } else if (mode == 2) {
      A = vaddq_s32(A, B);
    } else if (mode == 3) {
      const int32x4_t sum = vorrq_s32(vshlq_n_s32(A, 1), vandq_s32(B, vdupq_n_s32(1)));
      A = vshrq_n_s32(vaddq_s32(sum, B), 1);
      B = vshrq_n_s32(vsubq_s32(sum, B), 1);
    }
  }

  static void stereo(int mode, const int32_t* a, const int32_t* b, int32_t* out) {
    for (int i = 0; i < kGroup; i += 4) {
      int32x4x2_t v = {{vld1q_s32(a + i), vld1q_s32(b + i)}};
      joinPairs(mode, v.val[0], v.val[1]);
      vst2q_s32(out + 2 * i, v);
    }
  }
};
#endif  // MP_SR_NEON

#if defined(MP_SR_X86)
// The SSE4.1 kernels: the same numbers, four values at a time.
struct Vector {
  MP_SSE41 static void marks(const uint8_t* unary, size_t words, int n, int32_t* marks) {
    const Tables& T = tables();
    uint32_t* p = reinterpret_cast<uint32_t*>(marks) + 1;
    marks[0] = -1;
    size_t count = 0;
    // A byte at a time: the table gives the positions of its ones, eight
    // stored whatever the count, and the count moves the output on.
    for (size_t wi = 0; wi < words && count < static_cast<size_t>(n); ++wi) {
      const uint8_t* bytes = unary + 8 * wi;
      for (int j = 0; j < 8; ++j) {
        const unsigned by = bytes[j];
        const __m128i v8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(T.markPos[by]));
        const __m128i base = _mm_set1_epi32(static_cast<int>(wi * 64 + static_cast<unsigned>(j) * 8));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(p + count), _mm_add_epi32(_mm_cvtepu8_epi32(v8), base));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(p + count + 4),
                         _mm_add_epi32(_mm_cvtepu8_epi32(_mm_srli_si128(v8, 4)), base));
        count += T.markCount[by];
      }
    }
    for (size_t i = count; i < static_cast<size_t>(n); ++i) p[i] = count ? p[count - 1] : 0;
  }

  MP_SSE41 static void group(const uint8_t* low, unsigned k, const int32_t* marks, int32_t* r) {
    if (k > static_cast<unsigned>(kVectorK)) {
      Plain::group(low, k, marks, r);
      return;
    }
    const Tables& T = tables();
    const __m128i one = _mm_set1_epi32(1);
    const __m128i zero = _mm_setzero_si128();
    const __m128i mask = _mm_set1_epi32(static_cast<int>((1u << k) - 1));
    const __m128i shift = _mm_cvtsi32_si128(static_cast<int>(k));
    for (int b = 0; b < kGroup / 4; b += 8) {
      const uint8_t* blk = low + static_cast<size_t>(b >> 1) * k;  // 32 values: 4 * k bytes
      for (int jj = 0; jj < 8; ++jj) {
        const uint8_t* s = blk + T.start[k][jj];
        __m128i v = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s)),
                                     _mm_load_si128(reinterpret_cast<const __m128i*>(T.shuffle[k][jj])));
        v = _mm_mullo_epi32(v, _mm_load_si128(reinterpret_cast<const __m128i*>(T.multiply[k][jj])));
        v = _mm_and_si128(_mm_srli_epi32(v, 7), mask);
        const int j = b + jj;
        const __m128i q = _mm_sub_epi32(
            _mm_sub_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(marks + 4 * j)),
                          _mm_loadu_si128(reinterpret_cast<const __m128i*>(marks + 4 * j - 1))),
            one);
        v = _mm_or_si128(_mm_sll_epi32(q, shift), v);
        const __m128i d = _mm_xor_si128(_mm_srli_epi32(v, 1), _mm_sub_epi32(zero, _mm_and_si128(v, one)));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(r + 4 * j), d);
      }
    }
  }

  MP_SSE41 static void packed(const uint8_t* low, unsigned w, int32_t* r) {
    if (w > static_cast<unsigned>(kVectorK)) {
      Plain::packed(low, w, r);
      return;
    }
    if (w == 0) {
      std::memset(r, 0, sizeof(int32_t) * kRun);
      return;
    }
    const Tables& T = tables();
    const __m128i one = _mm_set1_epi32(1);
    const __m128i zero = _mm_setzero_si128();
    const __m128i mask = _mm_set1_epi32(static_cast<int>((1u << w) - 1));
    for (int b = 0; b < kRun / 4; b += 8) {
      const uint8_t* blk = low + static_cast<size_t>(b >> 1) * w;  // 32 values: 4 * w bytes
      for (int jj = 0; jj < 8; ++jj) {
        const uint8_t* s = blk + T.start[w][jj];
        __m128i v = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s)),
                                     _mm_load_si128(reinterpret_cast<const __m128i*>(T.shuffle[w][jj])));
        v = _mm_mullo_epi32(v, _mm_load_si128(reinterpret_cast<const __m128i*>(T.multiply[w][jj])));
        v = _mm_and_si128(_mm_srli_epi32(v, 7), mask);
        const __m128i d = _mm_xor_si128(_mm_srli_epi32(v, 1), _mm_sub_epi32(zero, _mm_and_si128(v, one)));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(r + 4 * (b + jj)), d);
      }
    }
  }

  template <int P>
  MP_SSE41 static void prefix(const int32_t* r, int32_t* x, int32_t* carry) {
    if constexpr (P == 0) {
      std::memcpy(x, r, sizeof(int32_t) * kGroup);
    } else {
      __m128i c[P];
      for (int m = 0; m < P; ++m) c[m] = _mm_set1_epi32(carry[m]);
      for (int i = 0; i < kGroup; i += 4) {
        __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(r + i));
        for (int m = P - 1; m >= 0; --m) {
          v = _mm_add_epi32(v, _mm_slli_si128(v, 4));
          v = _mm_add_epi32(v, _mm_slli_si128(v, 8));
          v = _mm_add_epi32(v, c[m]);
          c[m] = _mm_shuffle_epi32(v, 0xFF);
        }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(x + i), v);
      }
      for (int m = 0; m < P; ++m) carry[m] = _mm_cvtsi128_si32(c[m]);
    }
  }

  // Four at a time: a lag of 8 or more means the four values one lag back
  // are all done.
  MP_SSE41 static void cycle(const int32_t* r, int32_t* e, int from, int count, int lag, int half,
                             int g) {
    int i = std::clamp(lag + half - from, 0, count);
    std::memcpy(e + from, r, sizeof(int32_t) * static_cast<size_t>(i));
    const __m128i gain = _mm_set1_epi32(g);
    const __m128i shift = _mm_cvtsi32_si128(2 + half);
    for (; i + 4 <= count; i += 4) {
      const int at = from + i;
      __m128i back = _mm_loadu_si128(reinterpret_cast<const __m128i*>(e + at - lag));
      if (half) back = _mm_add_epi32(back, _mm_loadu_si128(reinterpret_cast<const __m128i*>(e + at - lag - 1)));
      const __m128i v = _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(r + i)),
                                      _mm_sra_epi32(_mm_mullo_epi32(back, gain), shift));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(e + at), v);
    }
    Plain::cycle(r + i, e, from + i, count - i, lag, half, g);
  }

  // Eight values at a time. What each of the eight takes from the values
  // before the eight is a dot product of 16-bit values, row j of `mats`
  // holding the taps value j takes from them; the sums wrap like the plain
  // kernel's, in whatever order they add. Then the eight one after another,
  // each with the taps it takes from the ones before it among the eight.
  // Row j's dot product. The two newest runs of eight come from registers:
  // a1 the eight values just before the run, a2 the eight before those, at
  // 16 bits; the values in the run itself read as 0. Older ones come from
  // memory, stored long enough ago to be there.
  template <int J>
  MP_SSE41 static __m128i lpcRow(const LpcRun& c, int b, __m128i a1, __m128i a2) {
    const int16_t* m = c.mats + J * kLpcMaxOrder;
    const int last = c.taps - 8;
    __m128i a = _mm_madd_epi16(_mm_alignr_epi8(_mm_setzero_si128(), a1, 2 * J),
                               _mm_loadu_si128(reinterpret_cast<const __m128i*>(m + last)));
    if (last > 0) {
      a = _mm_add_epi32(a, _mm_madd_epi16(_mm_alignr_epi8(a1, a2, 2 * J),
                                          _mm_loadu_si128(reinterpret_cast<const __m128i*>(m + last - 8))));
      const int16_t* w = c.h + b + J - c.taps;
      for (int t = 0; t < last - 8; t += 8)
        a = _mm_add_epi32(a, _mm_madd_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(w + t)),
                                            _mm_loadu_si128(reinterpret_cast<const __m128i*>(m + t))));
    }
    return a;
  }

  MP_SSE41 static void lpcBefore(const LpcRun& c, int b, __m128i a1, __m128i a2, int32_t* pre) {
    const __m128i r0 = lpcRow<0>(c, b, a1, a2), r1 = lpcRow<1>(c, b, a1, a2);
    const __m128i r2 = lpcRow<2>(c, b, a1, a2), r3 = lpcRow<3>(c, b, a1, a2);
    const __m128i r4 = lpcRow<4>(c, b, a1, a2), r5 = lpcRow<5>(c, b, a1, a2);
    const __m128i r6 = lpcRow<6>(c, b, a1, a2), r7 = lpcRow<7>(c, b, a1, a2);
    _mm_store_si128(reinterpret_cast<__m128i*>(pre), _mm_hadd_epi32(_mm_hadd_epi32(r0, r1), _mm_hadd_epi32(r2, r3)));
    _mm_store_si128(reinterpret_cast<__m128i*>(pre + 4), _mm_hadd_epi32(_mm_hadd_epi32(r4, r5), _mm_hadd_epi32(r6, r7)));
  }

  // The run's values out, and at 16 bits for the runs after it.
  MP_SSE41 static __m128i lpcStore(const LpcRun& c, int b, const int32_t (&v)[8]) {
    for (int j = 0; j < 8; ++j) c.x[b + j] = v[j];
    const __m128i h = _mm_setr_epi16(static_cast<int16_t>(v[0]), static_cast<int16_t>(v[1]),
                                     static_cast<int16_t>(v[2]), static_cast<int16_t>(v[3]),
                                     static_cast<int16_t>(v[4]), static_cast<int16_t>(v[5]),
                                     static_cast<int16_t>(v[6]), static_cast<int16_t>(v[7]));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(c.h + b), h);
    return h;
  }

  MP_SSE41 static __m128i lpcLoad(const int16_t* h) {
    return _mm_loadu_si128(reinterpret_cast<const __m128i*>(h));
  }

  MP_SSE41 static void lpc(const LpcRun& c) {
    alignas(16) int32_t pre[8];
    int32_t v[8];
    __m128i a1 = lpcLoad(c.h - 8), a2 = lpcLoad(c.h - 16);
    for (int b = 0; b < kGroup; b += 8) {
      lpcBefore(c, b, a1, a2, pre);
      lpcEight(c, b, pre, v);
      a2 = a1;
      a1 = lpcStore(c, b, v);
    }
  }

  // Both channels in one pass: each value waits for the one before it, so
  // the two chains run side by side.
  MP_SSE41 static void lpc2(const LpcRun& a, const LpcRun& c) {
    alignas(16) int32_t preA[8], preC[8];
    int32_t va[8], vc[8];
    __m128i a1 = lpcLoad(a.h - 8), a2 = lpcLoad(a.h - 16);
    __m128i c1 = lpcLoad(c.h - 8), c2 = lpcLoad(c.h - 16);
    for (int b = 0; b < kGroup; b += 8) {
      lpcBefore(a, b, a1, a2, preA);
      lpcBefore(c, b, c1, c2, preC);
      lpcEight(a, b, preA, va);
      lpcEight(c, b, preC, vc);
      a2 = a1;
      a1 = lpcStore(a, b, va);
      c2 = c1;
      c1 = lpcStore(c, b, vc);
    }
  }

  MP_SSE41 static void range(const int32_t* v, size_t count, int32_t& lo, int32_t& hi) {
    __m128i l = _mm_set1_epi32(lo), h = _mm_set1_epi32(hi);
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
      const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + i));
      l = _mm_min_epi32(l, x);
      h = _mm_max_epi32(h, x);
    }
    l = _mm_min_epi32(l, _mm_shuffle_epi32(l, 0x4E));
    l = _mm_min_epi32(l, _mm_shuffle_epi32(l, 0xB1));
    h = _mm_max_epi32(h, _mm_shuffle_epi32(h, 0x4E));
    h = _mm_max_epi32(h, _mm_shuffle_epi32(h, 0xB1));
    lo = _mm_cvtsi128_si32(l);
    hi = _mm_cvtsi128_si32(h);
    Plain::range(v + i, count - i, lo, hi);
  }

  MP_SSE41 static void stereo(int mode, const int32_t* a, const int32_t* b, int32_t* out) {
    const __m128i one = _mm_set1_epi32(1);
    for (int i = 0; i < kGroup; i += 4) {
      __m128i A = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i));
      __m128i B = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i));
      if (mode == 1) {
        B = _mm_sub_epi32(A, B);
      } else if (mode == 2) {
        A = _mm_add_epi32(A, B);
      } else if (mode == 3) {
        const __m128i sum = _mm_or_si128(_mm_slli_epi32(A, 1), _mm_and_si128(B, one));
        A = _mm_srai_epi32(_mm_add_epi32(sum, B), 1);
        B = _mm_srai_epi32(_mm_sub_epi32(sum, B), 1);
      }
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 2 * i), _mm_unpacklo_epi32(A, B));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 2 * i + 4), _mm_unpackhi_epi32(A, B));
    }
  }
};

// The AVX2 kernels: the vector ones, with the packed unpack, the cascaded
// sums and the width check eight values at a time.
struct Avx2 : Vector {
  MP_SR_AVX2 static void packed(const uint8_t* low, unsigned w, int32_t* r) {
    if (w > static_cast<unsigned>(kVectorK)) {
      Plain::packed(low, w, r);
      return;
    }
    if (w == 0) {
      std::memset(r, 0, sizeof(int32_t) * kRun);
      return;
    }
    const Tables& T = tables();
    const __m256i shuffle = _mm256_load_si256(reinterpret_cast<const __m256i*>(T.packedShuffle[w]));
    const __m256i shift = _mm256_load_si256(reinterpret_cast<const __m256i*>(T.packedShift[w]));
    const __m256i mask = _mm256_set1_epi32(static_cast<int>((1u << w) - 1));
    const __m256i one = _mm256_set1_epi32(1);
    const __m256i zero = _mm256_setzero_si256();
    const size_t high = T.packedHigh[w];
    for (int j = 0; j < kRun / 8; ++j) {
      const uint8_t* s = low + static_cast<size_t>(j) * w;
      __m256i v = _mm256_inserti128_si256(
          _mm256_castsi128_si256(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s))),
          _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + high)), 1);
      v = _mm256_shuffle_epi8(v, shuffle);
      v = _mm256_and_si256(_mm256_srlv_epi32(v, shift), mask);
      v = _mm256_xor_si256(_mm256_srli_epi32(v, 1), _mm256_sub_epi32(zero, _mm256_and_si256(v, one)));
      _mm256_storeu_si256(reinterpret_cast<__m256i*>(r + 8 * j), v);
    }
  }

  template <int P>
  MP_SR_AVX2 static void prefix(const int32_t* r, int32_t* x, int32_t* carry) {
    if constexpr (P == 0) {
      std::memcpy(x, r, sizeof(int32_t) * kGroup);
    } else {
      const __m256i last = _mm256_set1_epi32(7);
      __m256i c[P];
      for (int m = 0; m < P; ++m) c[m] = _mm256_set1_epi32(carry[m]);
      for (int i = 0; i < kGroup; i += 8) {
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + i));
        for (int m = P - 1; m >= 0; --m) {
          v = _mm256_add_epi32(v, _mm256_slli_si256(v, 4));
          v = _mm256_add_epi32(v, _mm256_slli_si256(v, 8));
          // The low half's sum into every lane of the high half.
          const __m256i low = _mm256_shuffle_epi32(v, 0xFF);
          v = _mm256_add_epi32(v, _mm256_permute2x128_si256(low, low, 0x08));
          v = _mm256_add_epi32(v, c[m]);
          c[m] = _mm256_permutevar8x32_epi32(v, last);
        }
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(x + i), v);
      }
      for (int m = 0; m < P; ++m) carry[m] = _mm256_cvtsi256_si32(c[m]);
    }
  }

  // A packed group's four runs unpacked and summed P times in registers:
  // what packed() and prefix<P>() do, without the residuals between them.
  template <int P>
  MP_SR_AVX2 static void packedGroup(const uint8_t* low, const uint8_t* widths, int32_t* x, int32_t* carry) {
    const Tables& T = tables();
    const __m256i last = _mm256_set1_epi32(7);
    const __m256i one = _mm256_set1_epi32(1);
    const __m256i zero = _mm256_setzero_si256();
    __m256i c[P > 0 ? P : 1];
    for (int m = 0; m < P; ++m) c[m] = _mm256_set1_epi32(carry[m]);
    alignas(32) int32_t wide[kRun];
    for (int j = 0; j < kRunsPerGroup; ++j) {
      const unsigned w = widths[j];
      const bool vector = w != 0 && w <= static_cast<unsigned>(kVectorK);
      if (!vector) Plain::packed(low, w, wide);
      __m256i shuffle = zero, shift = zero, mask = zero;
      size_t high = 0;
      if (vector) {
        shuffle = _mm256_load_si256(reinterpret_cast<const __m256i*>(T.packedShuffle[w]));
        shift = _mm256_load_si256(reinterpret_cast<const __m256i*>(T.packedShift[w]));
        mask = _mm256_set1_epi32(static_cast<int>((1u << w) - 1));
        high = T.packedHigh[w];
      }
      for (int q = 0; q < kRun / 8; ++q) {
        __m256i v;
        if (vector) {
          const uint8_t* s = low + static_cast<size_t>(q) * w;
          v = _mm256_inserti128_si256(
              _mm256_castsi128_si256(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s))),
              _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + high)), 1);
          v = _mm256_shuffle_epi8(v, shuffle);
          v = _mm256_and_si256(_mm256_srlv_epi32(v, shift), mask);
          v = _mm256_xor_si256(_mm256_srli_epi32(v, 1), _mm256_sub_epi32(zero, _mm256_and_si256(v, one)));
        } else {
          v = _mm256_load_si256(reinterpret_cast<const __m256i*>(wide + 8 * q));
        }
        for (int m = P - 1; m >= 0; --m) {
          v = _mm256_add_epi32(v, _mm256_slli_si256(v, 4));
          v = _mm256_add_epi32(v, _mm256_slli_si256(v, 8));
          const __m256i lowSum = _mm256_shuffle_epi32(v, 0xFF);
          v = _mm256_add_epi32(v, _mm256_permute2x128_si256(lowSum, lowSum, 0x08));
          v = _mm256_add_epi32(v, c[m]);
          c[m] = _mm256_permutevar8x32_epi32(v, last);
        }
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(x + j * kRun + 8 * q), v);
      }
      low += static_cast<size_t>(w) * (kRun / 8);
    }
    for (int m = 0; m < P; ++m) carry[m] = _mm256_cvtsi256_si32(c[m]);
  }

  // A whole group's two channels joined, eight frames at a time, and their
  // least and greatest values: the range check in the same pass.
  MP_SR_AVX2 static void stereoRange(int mode, const int32_t* a, const int32_t* b, int32_t* out, int32_t& lo,
                                     int32_t& hi) {
    const __m256i one = _mm256_set1_epi32(1);
    __m256i l = _mm256_set1_epi32(lo), h = _mm256_set1_epi32(hi);
    for (int i = 0; i < kGroup; i += 8) {
      __m256i A = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(a + i));
      __m256i B = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b + i));
      if (mode == 1) {
        B = _mm256_sub_epi32(A, B);
      } else if (mode == 2) {
        A = _mm256_add_epi32(A, B);
      } else if (mode == 3) {
        const __m256i sum = _mm256_or_si256(_mm256_slli_epi32(A, 1), _mm256_and_si256(B, one));
        A = _mm256_srai_epi32(_mm256_add_epi32(sum, B), 1);
        B = _mm256_srai_epi32(_mm256_sub_epi32(sum, B), 1);
      }
      l = _mm256_min_epi32(l, _mm256_min_epi32(A, B));
      h = _mm256_max_epi32(h, _mm256_max_epi32(A, B));
      const __m256i lo4 = _mm256_unpacklo_epi32(A, B);  // frames 0 1 | 4 5
      const __m256i hi4 = _mm256_unpackhi_epi32(A, B);  // frames 2 3 | 6 7
      _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + 2 * i), _mm256_permute2x128_si256(lo4, hi4, 0x20));
      _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + 2 * i + 8), _mm256_permute2x128_si256(lo4, hi4, 0x31));
    }
    __m128i l4 = _mm_min_epi32(_mm256_castsi256_si128(l), _mm256_extracti128_si256(l, 1));
    __m128i h4 = _mm_max_epi32(_mm256_castsi256_si128(h), _mm256_extracti128_si256(h, 1));
    l4 = _mm_min_epi32(l4, _mm_shuffle_epi32(l4, 0x4E));
    l4 = _mm_min_epi32(l4, _mm_shuffle_epi32(l4, 0xB1));
    h4 = _mm_max_epi32(h4, _mm_shuffle_epi32(h4, 0x4E));
    h4 = _mm_max_epi32(h4, _mm_shuffle_epi32(h4, 0xB1));
    lo = _mm_cvtsi128_si32(l4);
    hi = _mm_cvtsi128_si32(h4);
  }

  MP_SR_AVX2 static void cycle(const int32_t* r, int32_t* e, int from, int count, int lag, int half,
                               int g) {
    int i = std::clamp(lag + half - from, 0, count);
    std::memcpy(e + from, r, sizeof(int32_t) * static_cast<size_t>(i));
    const __m256i gain = _mm256_set1_epi32(g);
    const __m128i shift = _mm_cvtsi32_si128(2 + half);
    for (; i + 8 <= count; i += 8) {
      const int at = from + i;
      __m256i back = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(e + at - lag));
      if (half)
        back = _mm256_add_epi32(back, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(e + at - lag - 1)));
      const __m256i v = _mm256_add_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + i)),
                                         _mm256_sra_epi32(_mm256_mullo_epi32(back, gain), shift));
      _mm256_storeu_si256(reinterpret_cast<__m256i*>(e + at), v);
    }
    Plain::cycle(r + i, e, from + i, count - i, lag, half, g);
  }

  MP_SR_AVX2 static void range(const int32_t* v, size_t count, int32_t& lo, int32_t& hi) {
    __m256i l = _mm256_set1_epi32(lo), h = _mm256_set1_epi32(hi);
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
      const __m256i x = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(v + i));
      l = _mm256_min_epi32(l, x);
      h = _mm256_max_epi32(h, x);
    }
    __m128i l4 = _mm_min_epi32(_mm256_castsi256_si128(l), _mm256_extracti128_si256(l, 1));
    __m128i h4 = _mm_max_epi32(_mm256_castsi256_si128(h), _mm256_extracti128_si256(h, 1));
    l4 = _mm_min_epi32(l4, _mm_shuffle_epi32(l4, 0x4E));
    l4 = _mm_min_epi32(l4, _mm_shuffle_epi32(l4, 0xB1));
    h4 = _mm_max_epi32(h4, _mm_shuffle_epi32(h4, 0x4E));
    h4 = _mm_max_epi32(h4, _mm_shuffle_epi32(h4, 0xB1));
    lo = _mm_cvtsi128_si32(l4);
    hi = _mm_cvtsi128_si32(h4);
    Plain::range(v + i, count - i, lo, hi);
  }
};

bool avx2Present() {
#if defined(__APPLE__)
  int v = 0;
  size_t size = sizeof v;
  return sysctlbyname("hw.optional.avx2_0", &v, &size, nullptr, 0) == 0 && v != 0;
#elif defined(_MSC_VER) && !defined(__clang__)
  int r[4];
  __cpuid(r, 1);
  const bool osYmm = (r[2] & (1 << 27)) != 0 && (_xgetbv(0) & 6) == 6;
  __cpuidex(r, 7, 0);
  return osYmm && (r[1] & (1 << 5)) != 0;
#else
  __builtin_cpu_init();
  return __builtin_cpu_supports("avx2");
#endif
}

bool sse41Present() {
#if defined(__APPLE__)
  int v = 0;
  size_t size = sizeof v;
  return sysctlbyname("hw.optional.sse4_1", &v, &size, nullptr, 0) == 0 && v != 0;
#elif defined(_MSC_VER) && !defined(__clang__)
  int r[4];
  __cpuid(r, 1);
  return (r[2] & (1 << 19)) != 0;
#else
  __builtin_cpu_init();
  return __builtin_cpu_supports("sse4.1");
#endif
}
#endif  // MP_SR_X86

// The kernels with a fused unpack and sum of a packed group.
#if defined(MP_SR_X86)
template <class K>
constexpr bool kFusedPacked = std::is_same_v<K, Avx2>;
#else
template <class K>
constexpr bool kFusedPacked = false;
#endif

bool machineHasVector() {
#if defined(MP_SR_X86)
  static const bool present = sse41Present();
  return present;
#elif defined(MP_SR_NEON)
  return true;
#else
  return false;
#endif
}

bool machineHasAvx2() {
#if defined(MP_SR_X86)
  static const bool present = sse41Present() && avx2Present();
  return present;
#else
  return false;
#endif
}

std::atomic<bool>& vectorWanted() {
  static std::atomic<bool> wanted{true};
  return wanted;
}

std::atomic<bool>& avx2Wanted() {
  static std::atomic<bool> wanted{true};
  return wanted;
}

template <class K>
void prefixOrder(int order, const int32_t* r, int32_t* x, int32_t* carry) {
  switch (order) {
  case 0: K::template prefix<0>(r, x, carry); break;
  case 1: K::template prefix<1>(r, x, carry); break;
  case 2: K::template prefix<2>(r, x, carry); break;
  case 3: K::template prefix<3>(r, x, carry); break;
  case 4: K::template prefix<4>(r, x, carry); break;
  case 5: K::template prefix<5>(r, x, carry); break;
  case 6: K::template prefix<6>(r, x, carry); break;
  case 7: K::template prefix<7>(r, x, carry); break;
  default: K::template prefix<8>(r, x, carry); break;
  }
}

// ------------------------------------------------------------ lanes decoder

// A stereo pair's two values from the pair's signals, as the stereo modes
// say: left and right, left and side, side and right, mid and side.
inline void joinPair(int mode, int32_t a, int32_t b, int32_t& l, int32_t& r) {
  const auto A = static_cast<uint32_t>(a), B = static_cast<uint32_t>(b);
  switch (mode) {
    case 1: l = a; r = static_cast<int32_t>(A - B); break;
    case 2: l = static_cast<int32_t>(A + B); r = b; break;
    case 3: {
      const uint32_t sum = (A << 1) | (B & 1u);
      l = static_cast<int32_t>(sum + B) >> 1;
      r = static_cast<int32_t>(sum - B) >> 1;
      break;
    }
    default: l = a; r = b; break;
  }
}

struct LanesBlock {
  int mode = 0;
  int groups = 0;
  const uint8_t* starts = nullptr;  // each group's eight lane starts
  const uint8_t* values = nullptr;  // the runs, one after another
  uint8_t w[kSplitRiceBlockFrames / kGroup * kLaneRunsPerGroup] = {};
};

CodecError parseLanes(const uint8_t* p, const uint8_t* e, int n, int modeByte, int channels, LanesBlock& b) {
  if (channels != 2 || (modeByte & (kPackedMode | kAlignedMode)) != (kPackedMode | kAlignedMode))
    return CodecError::CodecFailed;
  b.mode = modeByte & 3;
  b.groups = (n + kGroup - 1) / kGroup;
  const int runs = b.groups * kLaneRunsPerGroup;
  const size_t startBytes = static_cast<size_t>(b.groups) * 32;
  const size_t codeBytes = (static_cast<size_t>(runs) * 3 + 7) / 8;
  if (static_cast<size_t>(e - p) < startBytes + codeBytes) return CodecError::Truncated;
  b.starts = p;
  p += startBytes;
  size_t body = 0;
  for (int j = 0; j < runs; ++j) {
    const unsigned bit = static_cast<unsigned>(j) * 3;
    const int code = static_cast<int>((ld32(p + (bit >> 3)) >> (bit & 7)) & 7);
    if (code >= kAlignedCodes) return CodecError::CodecFailed;
    b.w[j] = static_cast<uint8_t>(kAlignedWidths[code]);
    body += static_cast<size_t>(b.w[j]) * (kRun / 8);
  }
  p += codeBytes;
  if (static_cast<size_t>(e - p) < body) return CodecError::Truncated;
  b.values = p;
  return CodecError::None;
}

// Into `out` as 32-bit counts, or into `narrow` as floats.
CodecError decodeLanesPlain(const LanesBlock& b, int n, int bitDepth, int32_t* out, unsigned char* narrow) {
  int32_t lo = 0, hi = 0;
  const uint8_t* low = b.values;
  for (int g = 0; g < b.groups; ++g) {
    int32_t v[8];
    for (int lane = 0; lane < 8; ++lane) v[lane] = static_cast<int32_t>(ld32(b.starts + 32 * g + 4 * lane));
    for (int r = 0; r < kLaneRunsPerGroup; ++r) {
      const unsigned w = b.w[g * kLaneRunsPerGroup + r];
      const uint32_t mask = w >= 32 ? ~0u : (1u << w) - 1;
      for (int s = 0; s < 8; ++s) {
        // Whole bytes read as they lie; half bytes through a 64-bit window.
        const uint8_t* q = low + static_cast<size_t>(s) * w;
        for (int lane = 0; lane < 8; ++lane) {
          uint32_t z;
          switch (w) {
            case 0: z = 0; break;
            case 8: z = q[lane]; break;
            case 16: z = static_cast<uint32_t>(q[2 * lane] | (q[2 * lane + 1] << 8)); break;
            case 24: z = static_cast<uint32_t>(q[3 * lane] | (q[3 * lane + 1] << 8) | (q[3 * lane + 2] << 16)); break;
            case 32: z = ld32(q + 4 * lane); break;
            default: {
              const unsigned bit = static_cast<unsigned>(lane) * w;
              z = static_cast<uint32_t>(ld64(q + (bit >> 3)) >> (bit & 7)) & mask;
            }
          }
          v[lane] = static_cast<int32_t>(static_cast<uint32_t>(v[lane]) + ((z >> 1) ^ (0u - (z & 1u))));
        }
        for (int c = 0; c < 4; ++c) {
          const int f = g * kGroup + c * kLaneChunk + r * 8 + s;
          if (f >= n) continue;
          int32_t l, rr;
          joinPair(b.mode, v[c], v[4 + c], l, rr);
          lo = std::min({lo, l, rr});
          hi = std::max({hi, l, rr});
          if (narrow != nullptr) {
            const float pair[2] = {static_cast<float>(l), static_cast<float>(rr)};
            std::memcpy(narrow + static_cast<size_t>(f) * 8, pair, 8);
          } else {
            out[2 * f] = l;
            out[2 * f + 1] = rr;
          }
        }
      }
      low += static_cast<size_t>(w) * (kRun / 8);
    }
  }
  if (lo < static_cast<int32_t>(codecSampleMin(bitDepth)) || hi > static_cast<int32_t>(codecSampleMax(bitDepth)))
    return CodecError::CodecFailed;
  return CodecError::None;
}

#if defined(MP_SR_X86)
// The same, eight lanes at a time: an add a step, a permute to put each
// frame's two values side by side, four stores of a frame each.
MP_SR_AVX2 CodecError decodeLanesAvx2(const LanesBlock& b, int n, int bitDepth, int32_t* out,
                                      unsigned char* narrow) {
  const Tables& T = tables();
  const __m256i zero = _mm256_setzero_si256();
  const __m256i one = _mm256_set1_epi32(1);
  const __m256i pairs = _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7);
  __m256i l = zero, h = zero;
  const uint8_t* low = b.values;
  const bool floats = narrow != nullptr;
  for (int g = 0; g < b.groups; ++g) {
    __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b.starts + 32 * g));
    const bool whole = (g + 1) * kGroup <= n;
    for (int r = 0; r < kLaneRunsPerGroup; ++r) {
      const unsigned w = b.w[g * kLaneRunsPerGroup + r];
      const bool table = w != 0 && w <= static_cast<unsigned>(kVectorK);
      __m256i shuffle = zero, shift = zero, mask = zero;
      size_t high = 0;
      if (table) {
        shuffle = _mm256_load_si256(reinterpret_cast<const __m256i*>(T.packedShuffle[w]));
        shift = _mm256_load_si256(reinterpret_cast<const __m256i*>(T.packedShift[w]));
        mask = _mm256_set1_epi32(static_cast<int>((1u << w) - 1));
        high = T.packedHigh[w];
      }
      for (int s = 0; s < 8; ++s) {
        __m256i d = zero;
        if (table) {
          const uint8_t* q = low + static_cast<size_t>(s) * w;
          d = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128(reinterpret_cast<const __m128i*>(q))),
                                      _mm_loadu_si128(reinterpret_cast<const __m128i*>(q + high)), 1);
          d = _mm256_and_si256(_mm256_srlv_epi32(_mm256_shuffle_epi8(d, shuffle), shift), mask);
        } else if (w != 0) {
          d = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(low + 32 * s));
        }
        d = _mm256_xor_si256(_mm256_srli_epi32(d, 1), _mm256_sub_epi32(zero, _mm256_and_si256(d, one)));
        v = _mm256_add_epi32(v, d);
        // The pair's signals in every lane: a in lanes 0 to 3 and b in 4 to
        // 7 swapped over, then each lane's channel picked.
        __m256i x = v;
        if (b.mode != 0) {
          const __m256i sw = _mm256_permute2x128_si256(v, v, 1);
          if (b.mode == 1) {
            x = _mm256_blend_epi32(v, _mm256_sub_epi32(sw, v), 0xF0);
          } else if (b.mode == 2) {
            x = _mm256_blend_epi32(_mm256_add_epi32(v, sw), v, 0xF0);
          } else {
            const __m256i a = _mm256_blend_epi32(v, sw, 0xF0);
            const __m256i bb = _mm256_blend_epi32(sw, v, 0xF0);
            const __m256i sum = _mm256_or_si256(_mm256_slli_epi32(a, 1), _mm256_and_si256(bb, one));
            x = _mm256_blend_epi32(_mm256_srai_epi32(_mm256_add_epi32(sum, bb), 1),
                                   _mm256_srai_epi32(_mm256_sub_epi32(sum, bb), 1), 0xF0);
          }
        }
        const int step = r * 8 + s;
        if (!whole) {
          // The last group of a short block: only the frames it has.
          alignas(32) int32_t lanes[8];
          _mm256_store_si256(reinterpret_cast<__m256i*>(lanes), x);
          for (int c = 0; c < 4; ++c) {
            const int f = g * kGroup + c * kLaneChunk + step;
            if (f >= n) continue;
            const int32_t lv = lanes[c], rv = lanes[4 + c];
            l = _mm256_min_epi32(l, _mm256_set1_epi32(std::min(lv, rv)));
            h = _mm256_max_epi32(h, _mm256_set1_epi32(std::max(lv, rv)));
            if (floats) {
              const float pair[2] = {static_cast<float>(lv), static_cast<float>(rv)};
              std::memcpy(narrow + static_cast<size_t>(f) * 8, pair, 8);
            } else {
              out[2 * f] = lv;
              out[2 * f + 1] = rv;
            }
          }
          continue;
        }
        l = _mm256_min_epi32(l, x);
        h = _mm256_max_epi32(h, x);
        const __m256i p = _mm256_permutevar8x32_epi32(x, pairs);  // frames of chunks 0 1 | 2 3
        const size_t f0 = static_cast<size_t>(g) * kGroup + static_cast<size_t>(step);
        double* d0;
        if (floats) {
          d0 = reinterpret_cast<double*>(narrow);
          const __m256d pd = _mm256_castps_pd(_mm256_cvtepi32_ps(p));
          const __m128d lo2 = _mm256_castpd256_pd128(pd), hi2 = _mm256_extractf128_pd(pd, 1);
          _mm_storel_pd(d0 + f0, lo2);
          _mm_storeh_pd(d0 + f0 + kLaneChunk, lo2);
          _mm_storel_pd(d0 + f0 + 2 * kLaneChunk, hi2);
          _mm_storeh_pd(d0 + f0 + 3 * kLaneChunk, hi2);
        } else {
          d0 = reinterpret_cast<double*>(out);
          const __m256d pd = _mm256_castsi256_pd(p);
          const __m128d lo2 = _mm256_castpd256_pd128(pd), hi2 = _mm256_extractf128_pd(pd, 1);
          _mm_storel_pd(d0 + f0, lo2);
          _mm_storeh_pd(d0 + f0 + kLaneChunk, lo2);
          _mm_storel_pd(d0 + f0 + 2 * kLaneChunk, hi2);
          _mm_storeh_pd(d0 + f0 + 3 * kLaneChunk, hi2);
        }
      }
      low += static_cast<size_t>(w) * (kRun / 8);
    }
  }
  __m128i l4 = _mm_min_epi32(_mm256_castsi256_si128(l), _mm256_extracti128_si256(l, 1));
  __m128i h4 = _mm_max_epi32(_mm256_castsi256_si128(h), _mm256_extracti128_si256(h, 1));
  l4 = _mm_min_epi32(l4, _mm_shuffle_epi32(l4, 0x4E));
  l4 = _mm_min_epi32(l4, _mm_shuffle_epi32(l4, 0xB1));
  h4 = _mm_max_epi32(h4, _mm_shuffle_epi32(h4, 0x4E));
  h4 = _mm_max_epi32(h4, _mm_shuffle_epi32(h4, 0xB1));
  if (_mm_cvtsi128_si32(l4) < static_cast<int32_t>(codecSampleMin(bitDepth)) ||
      _mm_cvtsi128_si32(h4) > static_cast<int32_t>(codecSampleMax(bitDepth)))
    return CodecError::CodecFailed;
  return CodecError::None;
}

// The same on SSE4.1, for the processors with no AVX2: the eight lanes as two
// halves of four. A lane's shift right by 0 to 7 bits, which AVX2 does lane by
// lane, is a multiply by 2^(7 - shift) and a shift by 7 here: the product
// drops the lane's top 7 - shift bits, above every value of up to 25 bits.
// The same values, sums and stores as the plain loop, to the bit.
MP_SSE41 CodecError decodeLanesSse41(const LanesBlock& b, int n, int bitDepth, int32_t* out,
                                     unsigned char* narrow) {
  const Tables& T = tables();
  const __m128i zero = _mm_setzero_si128();
  const __m128i one = _mm_set1_epi32(1);
  __m128i lmin = zero, hmax = zero;
  const uint8_t* low = b.values;
  const bool floats = narrow != nullptr;
  for (int g = 0; g < b.groups; ++g) {
    __m128i va = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b.starts + 32 * g));
    __m128i vb = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b.starts + 32 * g + 16));
    const bool whole = (g + 1) * kGroup <= n;
    for (int r = 0; r < kLaneRunsPerGroup; ++r) {
      const unsigned w = b.w[g * kLaneRunsPerGroup + r];
      const bool table = w != 0 && w <= static_cast<unsigned>(kVectorK);
      __m128i shufA = zero, shufB = zero, mulA = zero, mulB = zero, mask = zero;
      size_t high = 0;
      if (table) {
        shufA = _mm_load_si128(reinterpret_cast<const __m128i*>(T.packedShuffle[w]));
        shufB = _mm_load_si128(reinterpret_cast<const __m128i*>(T.packedShuffle[w] + 16));
        const __m128i seven = _mm_set1_epi32(7);
        const __m128i sA = _mm_load_si128(reinterpret_cast<const __m128i*>(T.packedShift[w]));
        const __m128i sB = _mm_load_si128(reinterpret_cast<const __m128i*>(T.packedShift[w] + 4));
        // 2^(7 - shift) a lane: 1 shifted left through a float's exponent.
        mulA = _mm_cvttps_epi32(_mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(_mm_sub_epi32(seven, sA), _mm_set1_epi32(127)), 23)));
        mulB = _mm_cvttps_epi32(_mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(_mm_sub_epi32(seven, sB), _mm_set1_epi32(127)), 23)));
        mask = _mm_set1_epi32(static_cast<int>((1u << w) - 1));
        high = T.packedHigh[w];
      }
      for (int s = 0; s < 8; ++s) {
        __m128i da = zero, db = zero;
        if (table) {
          const uint8_t* q = low + static_cast<size_t>(s) * w;
          da = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(q)), shufA);
          db = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(q + high)), shufB);
          da = _mm_and_si128(_mm_srli_epi32(_mm_mullo_epi32(da, mulA), 7), mask);
          db = _mm_and_si128(_mm_srli_epi32(_mm_mullo_epi32(db, mulB), 7), mask);
        } else if (w != 0) {
          da = _mm_loadu_si128(reinterpret_cast<const __m128i*>(low + 32 * s));
          db = _mm_loadu_si128(reinterpret_cast<const __m128i*>(low + 32 * s + 16));
        }
        da = _mm_xor_si128(_mm_srli_epi32(da, 1), _mm_sub_epi32(zero, _mm_and_si128(da, one)));
        db = _mm_xor_si128(_mm_srli_epi32(db, 1), _mm_sub_epi32(zero, _mm_and_si128(db, one)));
        va = _mm_add_epi32(va, da);
        vb = _mm_add_epi32(vb, db);
        // The pair's two signals, lanes 0 to 3 and 4 to 7, as joinPair makes them.
        __m128i xl = va, xr = vb;
        if (b.mode == 1) {
          xr = _mm_sub_epi32(va, vb);
        } else if (b.mode == 2) {
          xl = _mm_add_epi32(va, vb);
        } else if (b.mode == 3) {
          const __m128i sum = _mm_or_si128(_mm_slli_epi32(va, 1), _mm_and_si128(vb, one));
          xl = _mm_srai_epi32(_mm_add_epi32(sum, vb), 1);
          xr = _mm_srai_epi32(_mm_sub_epi32(sum, vb), 1);
        }
        const int step = r * 8 + s;
        if (!whole) {
          // The last group of a short block: only the frames it has.
          alignas(16) int32_t ls[4], rs[4];
          _mm_store_si128(reinterpret_cast<__m128i*>(ls), xl);
          _mm_store_si128(reinterpret_cast<__m128i*>(rs), xr);
          for (int c = 0; c < 4; ++c) {
            const int f = g * kGroup + c * kLaneChunk + step;
            if (f >= n) continue;
            const int32_t lv = ls[c], rv = rs[c];
            lmin = _mm_min_epi32(lmin, _mm_set1_epi32(std::min(lv, rv)));
            hmax = _mm_max_epi32(hmax, _mm_set1_epi32(std::max(lv, rv)));
            if (floats) {
              const float pair[2] = {static_cast<float>(lv), static_cast<float>(rv)};
              std::memcpy(narrow + static_cast<size_t>(f) * 8, pair, 8);
            } else {
              out[2 * f] = lv;
              out[2 * f + 1] = rv;
            }
          }
          continue;
        }
        lmin = _mm_min_epi32(lmin, _mm_min_epi32(xl, xr));
        hmax = _mm_max_epi32(hmax, _mm_max_epi32(xl, xr));
        // Frames of chunks 0 1 and 2 3: each a left and a right, side by side.
        const __m128i p01 = _mm_unpacklo_epi32(xl, xr), p23 = _mm_unpackhi_epi32(xl, xr);
        const size_t f0 = static_cast<size_t>(g) * kGroup + static_cast<size_t>(step);
        if (floats) {
          double* d0 = reinterpret_cast<double*>(narrow);
          const __m128d a = _mm_castps_pd(_mm_cvtepi32_ps(p01)), c2 = _mm_castps_pd(_mm_cvtepi32_ps(p23));
          _mm_storel_pd(d0 + f0, a);
          _mm_storeh_pd(d0 + f0 + kLaneChunk, a);
          _mm_storel_pd(d0 + f0 + 2 * kLaneChunk, c2);
          _mm_storeh_pd(d0 + f0 + 3 * kLaneChunk, c2);
        } else {
          double* d0 = reinterpret_cast<double*>(out);
          const __m128d a = _mm_castsi128_pd(p01), c2 = _mm_castsi128_pd(p23);
          _mm_storel_pd(d0 + f0, a);
          _mm_storeh_pd(d0 + f0 + kLaneChunk, a);
          _mm_storel_pd(d0 + f0 + 2 * kLaneChunk, c2);
          _mm_storeh_pd(d0 + f0 + 3 * kLaneChunk, c2);
        }
      }
      low += static_cast<size_t>(w) * (kRun / 8);
    }
  }
  lmin = _mm_min_epi32(lmin, _mm_shuffle_epi32(lmin, 0x4E));
  lmin = _mm_min_epi32(lmin, _mm_shuffle_epi32(lmin, 0xB1));
  hmax = _mm_max_epi32(hmax, _mm_shuffle_epi32(hmax, 0x4E));
  hmax = _mm_max_epi32(hmax, _mm_shuffle_epi32(hmax, 0xB1));
  if (_mm_cvtsi128_si32(lmin) < static_cast<int32_t>(codecSampleMin(bitDepth)) ||
      _mm_cvtsi128_si32(hmax) > static_cast<int32_t>(codecSampleMax(bitDepth)))
    return CodecError::CodecFailed;
  return CodecError::None;
}
#endif

#if defined(MP_SR_NEON)
// The same on 64-bit ARM, the eight lanes as two halves of four: the same
// values, sums and stores as the plain loop, to the bit.
CodecError decodeLanesNeon(const LanesBlock& b, int n, int bitDepth, int32_t* out, unsigned char* narrow) {
  const Tables& T = tables();
  const int32x4_t zero = vdupq_n_s32(0);
  int32x4_t lmin = zero, hmax = zero;
  const uint8_t* low = b.values;
  const bool floats = narrow != nullptr;
  for (int g = 0; g < b.groups; ++g) {
    int32x4_t va = vreinterpretq_s32_u8(vld1q_u8(b.starts + 32 * g));
    int32x4_t vb = vreinterpretq_s32_u8(vld1q_u8(b.starts + 32 * g + 16));
    const bool whole = (g + 1) * kGroup <= n;
    for (int r = 0; r < kLaneRunsPerGroup; ++r) {
      const unsigned w = b.w[g * kLaneRunsPerGroup + r];
      const bool table = w != 0 && w <= static_cast<unsigned>(kVectorK);
      uint8x16_t pickA = vdupq_n_u8(0), pickB = pickA;
      int32x4_t shiftA = zero, shiftB = zero;
      uint32x4_t mask = vdupq_n_u32(0);
      size_t high = 0;
      if (table) {
        pickA = vld1q_u8(T.packedShuffle[w]);
        pickB = vld1q_u8(T.packedShuffle[w] + 16);
        shiftA = vnegq_s32(vreinterpretq_s32_u32(vld1q_u32(T.packedShift[w])));
        shiftB = vnegq_s32(vreinterpretq_s32_u32(vld1q_u32(T.packedShift[w] + 4)));
        mask = vdupq_n_u32((1u << w) - 1);
        high = T.packedHigh[w];
      }
      for (int s = 0; s < 8; ++s) {
        if (table) {
          const uint8_t* q = low + static_cast<size_t>(s) * w;
          const uint32x4_t da = vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(q), pickA));
          const uint32x4_t db = vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(q + high), pickB));
          va = vaddq_s32(va, unzigzag(vandq_u32(vshlq_u32(da, shiftA), mask)));
          vb = vaddq_s32(vb, unzigzag(vandq_u32(vshlq_u32(db, shiftB), mask)));
        } else if (w != 0) {
          va = vaddq_s32(va, unzigzag(vreinterpretq_u32_u8(vld1q_u8(low + 32 * s))));
          vb = vaddq_s32(vb, unzigzag(vreinterpretq_u32_u8(vld1q_u8(low + 32 * s + 16))));
        }
        int32x4_t xl = va, xr = vb;
        Vector::joinPairs(b.mode, xl, xr);
        const int step = r * 8 + s;
        if (!whole) {
          // The last group of a short block: only the frames it has.
          int32_t ls[4], rs[4];
          vst1q_s32(ls, xl);
          vst1q_s32(rs, xr);
          for (int c = 0; c < 4; ++c) {
            const int f = g * kGroup + c * kLaneChunk + step;
            if (f >= n) continue;
            lmin = vminq_s32(lmin, vdupq_n_s32(std::min(ls[c], rs[c])));
            hmax = vmaxq_s32(hmax, vdupq_n_s32(std::max(ls[c], rs[c])));
            if (floats) {
              const float pair[2] = {static_cast<float>(ls[c]), static_cast<float>(rs[c])};
              std::memcpy(narrow + static_cast<size_t>(f) * 8, pair, 8);
            } else {
              out[2 * f] = ls[c];
              out[2 * f + 1] = rs[c];
            }
          }
          continue;
        }
        lmin = vminq_s32(lmin, vminq_s32(xl, xr));
        hmax = vmaxq_s32(hmax, vmaxq_s32(xl, xr));
        // Frames of chunks 0 1 and 2 3: each a left and a right, side by side.
        int32x4_t p01 = vzip1q_s32(xl, xr), p23 = vzip2q_s32(xl, xr);
        if (floats) {
          p01 = vreinterpretq_s32_f32(vcvtq_f32_s32(p01));
          p23 = vreinterpretq_s32_f32(vcvtq_f32_s32(p23));
        }
        uint8_t* const d = (floats ? narrow : reinterpret_cast<unsigned char*>(out)) +
                           (static_cast<size_t>(g) * kGroup + static_cast<size_t>(step)) * 8;
        const uint8x16_t b01 = vreinterpretq_u8_s32(p01), b23 = vreinterpretq_u8_s32(p23);
        vst1_u8(d, vget_low_u8(b01));
        vst1_u8(d + kLaneChunk * 8, vget_high_u8(b01));
        vst1_u8(d + 2 * kLaneChunk * 8, vget_low_u8(b23));
        vst1_u8(d + 3 * kLaneChunk * 8, vget_high_u8(b23));
      }
      low += static_cast<size_t>(w) * (kRun / 8);
    }
  }
  if (vminvq_s32(lmin) < static_cast<int32_t>(codecSampleMin(bitDepth)) ||
      vmaxvq_s32(hmax) > static_cast<int32_t>(codecSampleMax(bitDepth)))
    return CodecError::CodecFailed;
  return CodecError::None;
}
#endif

// ----------------------------------------------------------------- decoder

struct Channel {
  int order = 0;
  uint8_t k[kGroupsPerBlock] = {};
  uint8_t w[kRunsPerBlock] = {};  // packed: each run's width
  const uint8_t* low = nullptr;
  int32_t carry[kMaxOrder] = {};
  int32_t* marks = nullptr;
  int group = 0;
  int lag = 0, half = 0, gain = 0;  // the cycle stage; gain 0 when the channel has none
  int32_t* cycle = nullptr;  // with one: the block's residuals so far
  int lpc = 0, taps = 0, shift = 0;  // the linear predictor's order, rounded up to 8, shift
  int16_t q[kLpcMaxOrder] = {};      // its coefficients, 0 past its order
  int16_t* mats = nullptr;           // with one: the vector kernels' rows
  int16_t* values = nullptr;         // and the block's values at 16 bits, from frame 0
};

// One block: the bytes [begin, end) of `data`, which runs on for at least
// kTail bytes after `end`. `n` frames come back in `out`, interleaved.
// `narrow`, when given, takes the block in a voice's storage instead of
// `out`: each group goes there from the first-level cache, stereo, range
// check and store in one pass, and the block never lies whole as 32 bits.
template <class K>
CodecError decodeBlockWith(const uint8_t* data, size_t begin, size_t end, int n, int channels,
                           int bitDepth, int32_t* out, SplitRiceScratch& scratch,
                           unsigned char* narrow = nullptr, ValueForm form = ValueForm::F32) {
  const uint8_t* p = data + begin;
  const uint8_t* const e = data + end;
  if (p >= e) return CodecError::Truncated;
  const int modeByte = *p++;
  if ((modeByte & kLanesMode) != 0) {
    LanesBlock lanes;
    const CodecError why = parseLanes(p, e, n, modeByte, channels, lanes);
    if (why != CodecError::None) return why;
    // 16-bit counts wanted: decoded as 32 bits first, then stored.
    int32_t* counts = narrow != nullptr && form != ValueForm::F32 ? scratch.cycle.data() : out;
    unsigned char* floats = narrow != nullptr && form == ValueForm::F32 ? narrow : nullptr;
    CodecError lanesWhy;
#if defined(MP_SR_X86)
    if constexpr (kFusedPacked<K>)
      lanesWhy = decodeLanesAvx2(lanes, n, bitDepth, counts, floats);
    else if constexpr (std::is_same_v<K, Vector>)
      lanesWhy = decodeLanesSse41(lanes, n, bitDepth, counts, floats);
    else
#elif defined(MP_SR_NEON)
    if constexpr (std::is_same_v<K, Vector>)
      lanesWhy = decodeLanesNeon(lanes, n, bitDepth, counts, floats);
    else
#endif
      lanesWhy = decodeLanesPlain(lanes, n, bitDepth, counts, floats);
    if (lanesWhy == CodecError::None && narrow != nullptr && form != ValueForm::F32)
      storeSplitRiceValues(counts, static_cast<size_t>(n) * static_cast<size_t>(channels), form, narrow);
    return lanesWhy;
  }
  const bool packed = (modeByte & kPackedMode) != 0;
  const bool aligned = (modeByte & kAlignedMode) != 0;
  const int mode = modeByte & 3;
  if (modeByte > (kAlignedMode | kPackedMode | 3) || (aligned && !packed) || (channels == 1 && mode != 0))
    return CodecError::CodecFailed;

  Channel ch[kSplitRiceMaxChannels];
  int32_t hist[kSplitRiceMaxChannels][kMaxOrder] = {};
  for (int c = 0; c < channels; ++c) {
    if (p >= e) return CodecError::Truncated;
    const int predictor = *p++;
    if ((predictor & kLpcBit) != 0) {
      Channel& h = ch[c];
      h.lpc = predictor & 63;
      if ((predictor & 0x40) != 0 || h.lpc == 0 || h.lpc > kLpcMaxOrder || packed)
        return CodecError::CodecFailed;
      if (e - p < 1 + 4 * h.lpc) return CodecError::Truncated;
      h.shift = *p++;
      if (h.shift > kLpcMaxShift) return CodecError::CodecFailed;
      h.taps = (h.lpc + 7) & ~7;
      int16_t* base = scratch.lpc.data() + static_cast<size_t>(c) * kLpcStride;
      h.mats = base;
      h.values = base + kLpcMats + kLpcMaxOrder;
      for (int k = 0; k < kLpcMaxOrder; ++k) {
        h.q[k] = k < h.lpc ? static_cast<int16_t>(p[2 * k] | (p[2 * k + 1] << 8)) : 0;
        const uint8_t* b = p + 2 * (h.lpc + k);
        h.values[-1 - k] = k < h.lpc ? static_cast<int16_t>(b[0] | (b[1] << 8)) : 0;
      }
      p += 4 * h.lpc;
      // Row j: the taps value j of eight takes from the values before the
      // eight, oldest first, and 0 past them.
      for (int j = 0; j < 8; ++j)
        for (int m = 0; m < kLpcMaxOrder; ++m) {
          const int k = h.taps - m;
          h.mats[j * kLpcMaxOrder + m] = m < h.taps && k > j ? h.q[k - 1] : 0;
        }
      continue;
    }
    ch[c].order = predictor & 15;
    const int gain = (predictor >> 4) & 3;
    const int half = (predictor >> 6) & 1;
    if ((predictor & 0x80) != 0 || ch[c].order > kMaxOrder || (gain != 0 && packed) ||
        (half != 0 && gain == 0))
      return CodecError::CodecFailed;
    if (gain != 0) {
      if (e - p < 2) return CodecError::Truncated;
      ch[c].lag = p[0] | (p[1] << 8);
      ch[c].gain = gain + 1;
      ch[c].half = half;
      p += 2;
      if (ch[c].lag < kMinLag || ch[c].lag >= kBlock) return CodecError::CodecFailed;
      ch[c].cycle = scratch.cycle.data() + static_cast<size_t>(c) * kBlock;
    }
    if (e - p < 4 * ch[c].order) return CodecError::Truncated;
    for (int i = 0; i < ch[c].order; ++i) hist[c][i] = static_cast<int32_t>(ld32(p + 4 * i));
    p += 4 * ch[c].order;
  }
  size_t length[kSplitRiceMaxChannels] = {};
  size_t used = 0;
  for (int c = 0; c + 1 < channels; ++c) {
    if (e - p < 4) return CodecError::Truncated;
    length[c] = ld32(p);
    p += 4;
    used += length[c];
  }
  if (static_cast<size_t>(e - p) < used) return CodecError::Truncated;
  length[channels - 1] = static_cast<size_t>(e - p) - used;

  const int padded = (n + kGroup - 1) / kGroup * kGroup;
  const int groups = padded / kGroup;
  const size_t kBytes = (static_cast<size_t>(groups) * 5 + 7) / 8;
  const int runs = groups * kRunsPerGroup;
  const size_t wBytes = (static_cast<size_t>(runs) * 5 + 7) / 8;
  for (int c = 0; c < channels; ++c) {
    Channel& h = ch[c];
    const size_t len = length[c];
    if (packed) {
      const size_t codeBytes = aligned ? (static_cast<size_t>(runs) * 3 + 7) / 8 : wBytes;
      if (len < codeBytes) return CodecError::Truncated;
      size_t body = 0;
      for (int j = 0; j < runs; ++j) {
        if (aligned) {
          const unsigned bit = static_cast<unsigned>(j) * 3;
          const int code = static_cast<int>((ld32(p + (bit >> 3)) >> (bit & 7)) & 7);
          if (code >= kAlignedCodes) return CodecError::CodecFailed;
          h.w[j] = static_cast<uint8_t>(kAlignedWidths[code]);
        } else {
          const unsigned bit = static_cast<unsigned>(j) * 5;
          h.w[j] = static_cast<uint8_t>((ld32(p + (bit >> 3)) >> (bit & 7)) & 31);
        }
        body += static_cast<size_t>(h.w[j]) * (kRun / 8);
      }
      if (len - codeBytes < body) return CodecError::Truncated;
      h.low = p + codeBytes;
      initCarry(h.order, hist[c], h.carry);
      p += len;
      continue;
    }
    if (len < kBytes) return CodecError::Truncated;
    size_t lowBytes = 0;
    for (int g = 0; g < groups; ++g) {
      const unsigned bit = static_cast<unsigned>(g) * 5;
      h.k[g] = static_cast<uint8_t>((ld32(p + (bit >> 3)) >> (bit & 7)) & 31);
      lowBytes += static_cast<size_t>(h.k[g]) * (kGroup / 8);
    }
    if (len - kBytes < lowBytes) return CodecError::Truncated;
    h.low = p + kBytes;
    h.marks = scratch.marks.data() + static_cast<size_t>(c) * kMarkStride;
    K::marks(h.low + lowBytes, (len - kBytes - lowBytes) / 8, padded, h.marks);
    initCarry(h.order, hist[c], h.carry);
    p += len;
  }

  int32_t* r0 = scratch.work.data();
  int32_t* r1 = r0 + kGroup;
  int32_t* x0 = r1 + kGroup;
  int32_t* x1 = x0 + kGroup;
  int32_t* group = x1 + kGroup;  // narrow: one group's values, both channels
  const size_t storeBytes = valueBytes(form);
  int32_t lo = 0, hi = 0;
  // A group's residuals, with the cycle stage undone.
  auto residuals = [&](Channel& h, int32_t* r) -> const int32_t* {
    if (packed) {
      for (int j = 0; j < kRunsPerGroup; ++j) {
        const unsigned w = h.w[h.group * kRunsPerGroup + j];
        // Aligned runs lie as packed ones do, 32 bits wide included.
        K::packed(h.low, w, r + j * kRun);
        h.low += static_cast<size_t>(w) * (kRun / 8);
      }
    } else {
      const unsigned k = h.k[h.group];
      K::group(h.low, k, h.marks + 1 + static_cast<size_t>(h.group) * kGroup, r);
      h.low += static_cast<size_t>(k) * (kGroup / 8);
    }
    if (h.gain == 0) return r;
    const int from = h.group * kGroup;
    K::cycle(r, h.cycle, from, kGroup, h.lag, h.half, h.gain);
    return h.cycle + from;
  };
  auto run = [](Channel& h, const int32_t* e, int32_t* dst) {
    return LpcRun{e, dst, h.values + h.group * kGroup, h.q, h.mats, h.taps, h.shift};
  };
  // The group's values from its residuals.
  auto values = [&](Channel& h, const int32_t* e, int32_t* dst) {
    if (h.lpc != 0)
      K::lpc(run(h, e, dst));
    else
      prefixOrder<K>(h.order, e, dst, h.carry);
  };
  // A packed group with a predictor of order 0 to 2 and nothing else: with
  // the AVX2 kernels, unpacked and summed in one pass.
  auto fused = [&](Channel& h, int32_t* dst) {
    if constexpr (kFusedPacked<K>) {
      if (!packed || h.gain != 0 || h.lpc != 0 || h.order > 2) return false;
      const uint8_t* widths = h.w + h.group * kRunsPerGroup;
      if (h.order == 0)
        K::template packedGroup<0>(h.low, widths, dst, h.carry);
      else if (h.order == 1)
        K::template packedGroup<1>(h.low, widths, dst, h.carry);
      else
        K::template packedGroup<2>(h.low, widths, dst, h.carry);
      for (int j = 0; j < kRunsPerGroup; ++j) h.low += static_cast<size_t>(widths[j]) * (kRun / 8);
      return true;
    } else {
      (void)h;
      (void)dst;
      return false;
    }
  };
  // Each group's values joined and range checked while they are in the
  // first-level cache; past the block's last frame, a group's padding is
  // not checked.
  auto join = [&](int32_t* dst, int valid) {
    if constexpr (kFusedPacked<K>) {
      if (valid == kGroup) {
        K::stereoRange(mode, x0, x1, dst, lo, hi);
        return;
      }
    }
    K::stereo(mode, x0, x1, dst);
    K::range(dst, static_cast<size_t>(valid) * 2, lo, hi);
  };
  for (int g = 0; g < groups; ++g) {
    int32_t* const dst = narrow != nullptr ? group : out + static_cast<size_t>(g) * kGroup * static_cast<size_t>(channels);
    const int valid = std::min(kGroup, n - g * kGroup);
    if (channels == 1) {
      if (!fused(ch[0], dst)) values(ch[0], residuals(ch[0], r0), dst);
      K::range(dst, static_cast<size_t>(valid), lo, hi);
    } else if (fused(ch[0], x0)) {
      if (!fused(ch[1], x1)) values(ch[1], residuals(ch[1], r1), x1);
      join(dst, valid);
    } else {
      const int32_t* e0 = residuals(ch[0], r0);
      const int32_t* e1 = residuals(ch[1], r1);
      if (ch[0].lpc != 0 && ch[1].lpc != 0) {
        K::lpc2(run(ch[0], e0, x0), run(ch[1], e1, x1));
      } else {
        values(ch[0], e0, x0);
        values(ch[1], e1, x1);
      }
      join(dst, valid);
    }
    if (narrow != nullptr)
      storeSplitRiceValues(dst, static_cast<size_t>(valid) * static_cast<size_t>(channels), form,
                           narrow + static_cast<size_t>(g) * kGroup * static_cast<size_t>(channels) * storeBytes);
    ++ch[0].group;
    ++ch[1].group;
  }

  // Every sample within the width, or the block is not one this codec wrote.
  const int32_t low = static_cast<int32_t>(codecSampleMin(bitDepth));
  const int32_t high = static_cast<int32_t>(codecSampleMax(bitDepth));
  if (lo < low || hi > high) return CodecError::CodecFailed;
  return CodecError::None;
}

// Groups `first` to `first + count` of an adaptive block.
}  // namespace
AdaptiveCode splitRiceAdaptiveCode() {
  AdaptiveCode code = AdaptiveCode::Plain;
#if defined(MP_SR_X86) || defined(MP_SR_NEON)
  if (machineHasVector() && vectorWanted().load(std::memory_order_relaxed)) code = AdaptiveCode::Vector;
#endif
#if defined(MP_SR_X86)
  if (code == AdaptiveCode::Vector && machineHasAvx2() && avx2Wanted().load(std::memory_order_relaxed))
    code = AdaptiveCode::Avx2;
#endif
  return code;
}
namespace {
CodecError decodeAdaptiveGroups(const uint8_t* data, size_t begin, size_t end, int n, int channels, int bitDepth,
                                int first, int count, int32_t* out, unsigned char* narrow, ValueForm form) {
  const int groups = (n + kGroup - 1) / kGroup;
  const size_t head = 1 + 2 * static_cast<size_t>(groups);
  if (first < 0 || count < 1 || first + count > groups || end - begin < head) return CodecError::BadHeader;
  const AdaptiveCode code = splitRiceAdaptiveCode();
  const int32_t low = static_cast<int32_t>(codecSampleMin(bitDepth)), high = static_cast<int32_t>(codecSampleMax(bitDepth));
  int32_t v[2 * kGroup];
  const size_t groupValues = static_cast<size_t>(kGroup * channels);
  for (int g = first; g < first + count; ++g) {
    const uint8_t* const h = data + begin + 1 + 2 * g;
    const size_t at = static_cast<size_t>(h[0]) | static_cast<size_t>(h[1]) << 8;
    if (at < head || at > end - begin) return CodecError::BadHeader;
    const size_t values = static_cast<size_t>(std::min(kGroup, n - g * kGroup) * channels);
    const size_t to = static_cast<size_t>(g - first) * groupValues;
    // A whole group for a voice goes straight into its storage, which holds
    // no count but one of its width.
    const bool straight = narrow != nullptr && out == nullptr && form != ValueForm::F32 && values == groupValues;
    unsigned char* const into = straight ? narrow + to * valueBytes(form) : reinterpret_cast<unsigned char*>(v);
    if (adaptiveUnpack(data + begin + at, end - begin - at, channels, straight ? static_cast<int>(valueBytes(form)) : 4,
                       into, code) == 0)
      return CodecError::BadHeader;
    if (straight) continue;
    int32_t lowest = 0, highest = 0;
    for (size_t i = 0; i < values; ++i) {
      lowest = std::min(lowest, v[i]);
      highest = std::max(highest, v[i]);
    }
    if (lowest < low || highest > high) return CodecError::BadWidth;
    if (out != nullptr) std::memcpy(out + to, v, values * sizeof(int32_t));
    if (narrow != nullptr) storeSplitRiceValues(v, values, form, narrow + to * valueBytes(form));
  }
  return CodecError::None;
}

CodecError decodeBlockRaw(const uint8_t* data, size_t dataBytes, const uint32_t* offsets,
                          size_t blocks, uint64_t frames, int channels, int bitDepth, size_t index,
                          int32_t* out, SplitRiceScratch& scratch, unsigned char* narrow = nullptr,
                          ValueForm form = ValueForm::F32) {
  if (channels < 1 || channels > kSplitRiceMaxChannels) return CodecError::BadHeader;
  if (bitDepth < kSplitRiceMinBitDepth || bitDepth > kSplitRiceMaxBitDepth) return CodecError::BadWidth;
  if (index >= blocks) return CodecError::BadRange;
  if (dataBytes < kTail) return CodecError::Truncated;
  const size_t limit = dataBytes - kTail;
  const size_t begin = offsets[index];
  const size_t end = index + 1 < blocks ? offsets[index + 1] : limit;
  if (begin > end || end > limit) return CodecError::BadHeader;
  const uint64_t first = static_cast<uint64_t>(index) * kBlock;
  if (first >= frames) return CodecError::BadRange;
  const int n = static_cast<int>(std::min<uint64_t>(kBlock, frames - first));
  if (begin < end && data[begin] == kAdaptiveMode)
    return decodeAdaptiveGroups(data, begin, end, n, channels, bitDepth, 0, (n + kGroup - 1) / kGroup, out, narrow, form);
  if (machineHasVector() && vectorWanted().load(std::memory_order_relaxed)) {
#if defined(MP_SR_X86)
    if (machineHasAvx2() && avx2Wanted().load(std::memory_order_relaxed))
      return decodeBlockWith<Avx2>(data, begin, end, n, channels, bitDepth, out, scratch, narrow, form);
#endif
#if defined(MP_SR_X86) || defined(MP_SR_NEON)
    return decodeBlockWith<Vector>(data, begin, end, n, channels, bitDepth, out, scratch, narrow, form);
#endif
  }
  return decodeBlockWith<Plain>(data, begin, end, n, channels, bitDepth, out, scratch, narrow, form);
}

CodecError decodeFramesRaw(const uint8_t* data, size_t dataBytes, const uint32_t* offsets,
                           size_t blocks, uint64_t frames, int channels, int bitDepth,
                           uint64_t firstFrame, uint64_t count, int32_t* out) {
  if (count == 0 || firstFrame >= frames || count > frames - firstFrame) return CodecError::BadRange;
  if (channels < 1 || channels > kSplitRiceMaxChannels) return CodecError::BadHeader;
  SplitRiceScratch scratch;
  std::vector<int32_t> block(static_cast<size_t>(kBlock) * static_cast<size_t>(channels));
  const size_t ch = static_cast<size_t>(channels);
  uint64_t done = 0;
  while (done < count) {
    const uint64_t frame = firstFrame + done;
    const size_t index = static_cast<size_t>(frame / kBlock);
    const CodecError why = decodeBlockRaw(data, dataBytes, offsets, blocks, frames, channels,
                                          bitDepth, index, block.data(), scratch);
    if (why != CodecError::None) return why;
    const uint64_t at = frame - static_cast<uint64_t>(index) * kBlock;
    const uint64_t blockEnd = std::min<uint64_t>(kBlock, frames - static_cast<uint64_t>(index) * kBlock);
    const uint64_t take = std::min<uint64_t>(blockEnd - at, count - done);
    std::memcpy(out + done * ch, block.data() + at * ch, static_cast<size_t>(take * ch) * sizeof(int32_t));
    done += take;
  }
  return CodecError::None;
}

// ------------------------------------------------------------- the codec

const CodecInfo& splitRiceInfo() {
  static const CodecInfo info = [] {
    CodecInfo i;
    i.id = codecId("SRIC");
    i.name = "split Rice";
    i.access = CodecAccess::RandomAccess;
    i.minBitDepth = kSplitRiceMinBitDepth;
    i.maxBitDepth = kSplitRiceMaxBitDepth;
    i.blockFrames = kSplitRiceBlockFrames;
    i.lossless = true;
    return i;
  }();
  return info;
}

class SplitRiceCodec : public SampleCodec {
public:
  const CodecInfo& info() const override { return splitRiceInfo(); }

  bool encode(const int32_t* samples, uint64_t frames, int channels, int bitDepth,
              uint32_t blockFrames, std::vector<uint8_t>& payload, CodecError* error) override {
    if (blockFrames != 0 && blockFrames != kSplitRiceBlockFrames) {
      if (error) *error = CodecError::NotSupported;
      return false;
    }
    SplitRiceStream stream;
    if (!encodeSplitRice(samples, frames, channels, bitDepth, stream, error)) return false;
    SampleBytes head;
    head.reserve(4 + stream.blockOffsets.size() * 4);
    st32(head, static_cast<uint32_t>(stream.blockOffsets.size()));
    for (uint32_t o : stream.blockOffsets) st32(head, o);
    payload.clear();
    payload.reserve(head.size() + stream.data.size());
    payload.insert(payload.end(), head.begin(), head.end());
    payload.insert(payload.end(), stream.data.begin(), stream.data.end());
    return true;
  }

  bool decodeRange(const uint8_t* payload, size_t payloadBytes, const CodedHeader& header,
                   uint64_t firstFrame, uint64_t count, int32_t* out, CodecError* error) override {
    auto fail = [&](CodecError why) {
      if (error) *error = why;
      return false;
    };
    if (payload == nullptr || out == nullptr || payloadBytes < 4) return fail(CodecError::BadHeader);
    if (header.blockFrames != kSplitRiceBlockFrames) return fail(CodecError::BadHeader);
    const uint64_t blocks = ld32(payload);
    if (blocks != (header.frames + kBlock - 1) / kBlock) return fail(CodecError::BadHeader);
    if ((payloadBytes - 4) / 4 < blocks) return fail(CodecError::Truncated);
    std::vector<uint32_t> offsets(static_cast<size_t>(blocks));
    for (size_t i = 0; i < offsets.size(); ++i) offsets[i] = ld32(payload + 4 + 4 * i);
    const size_t head = 4 + 4 * static_cast<size_t>(blocks);
    const CodecError why =
        decodeFramesRaw(payload + head, payloadBytes - head, offsets.data(), offsets.size(),
                        header.frames, header.channels, header.bitDepth, firstFrame, count, out);
    if (why != CodecError::None) return fail(why);
    if (error) *error = CodecError::None;
    return true;
  }
};

} // namespace

uint32_t SplitRiceStream::framesInBlock(size_t index) const {
  const uint64_t first = static_cast<uint64_t>(index) * kBlock;
  if (index >= blockOffsets.size() || first >= numFrames) return 0;
  return static_cast<uint32_t>(std::min<uint64_t>(kBlock, numFrames - first));
}

SplitRiceScratch::SplitRiceScratch()
    : marks(kMarkStride * kSplitRiceMaxChannels, 0),
      work(static_cast<size_t>(kGroup) * (4 + kSplitRiceMaxChannels), 0),
      cycle(static_cast<size_t>(kBlock) * kSplitRiceMaxChannels, 0),
      lpc(kLpcStride * kSplitRiceMaxChannels, 0),
      lossy(static_cast<size_t>(kBlock) * kSplitRiceMaxChannels, 0) {}

uint64_t newSplitRiceSerial() {
  static std::atomic<uint64_t> last{0};
  return last.fetch_add(1, std::memory_order_relaxed) + 1;
}

namespace {
constexpr const char* kLevelNames[] = {"ultra-light", "light", "medium", "high", "max", "adaptive"};
}  // namespace

const char* splitRiceLevelName(SplitRiceLevel level) {
  const auto i = static_cast<size_t>(level);
  return i < std::size(kLevelNames) ? kLevelNames[i] : "medium";
}

bool splitRiceLevelFromName(const char* name, SplitRiceLevel& level) {
  if (name == nullptr) return false;
  for (size_t i = 0; i < std::size(kLevelNames); ++i)
    if (std::strcmp(name, kLevelNames[i]) == 0) {
      level = static_cast<SplitRiceLevel>(i);
      return true;
    }
  return false;
}

namespace {
void encodeAdaptive(const int32_t* samples, uint64_t frames, int channels, int bitDepth, SplitRiceStream& out,
                    SampleBytes* room) {
  out = SplitRiceStream{};
  out.numFrames = frames;
  out.channels = channels;
  out.bitDepth = bitDepth;
  SampleBytes& data = room != nullptr ? *room : out.data;
  data.clear();
  data.reserve(static_cast<size_t>(frames) * static_cast<size_t>(channels) * 3 / 2 + 512 + kTail);
  const size_t ch = static_cast<size_t>(channels);
  int32_t v[2 * (kAdaptiveOrder + kGroup)];
  for (uint64_t f0 = 0; f0 < frames; f0 += kBlock) {
    const size_t begin = data.size();
    out.blockOffsets.push_back(static_cast<uint32_t>(begin));
    const int groups = static_cast<int>((std::min<uint64_t>(kBlock, frames - f0) + kGroup - 1) / kGroup);
    data.push_back(static_cast<uint8_t>(kAdaptiveMode));
    data.resize(begin + 1 + 2 * static_cast<size_t>(groups));
    for (int g = 0; g < groups; ++g) {
      const size_t at = data.size() - begin;
      data[begin + 1 + 2 * static_cast<size_t>(g)] = static_cast<uint8_t>(at);
      data[begin + 2 + 2 * static_cast<size_t>(g)] = static_cast<uint8_t>(at >> 8);
      const uint64_t from = f0 + static_cast<uint64_t>(g) * kGroup;
      if (from >= kAdaptiveOrder && from + kGroup <= frames) {
        adaptivePack(samples + from * ch, channels, data);
        continue;
      }
      // The group's frames and the few before; zeros outside the sample.
      std::fill(std::begin(v), std::end(v), 0);
      const uint64_t before = std::min<uint64_t>(from, kAdaptiveOrder);
      const uint64_t to = std::min<uint64_t>(frames, from + kGroup);
      std::copy(samples + (from - before) * ch, samples + to * ch, v + (kAdaptiveOrder - before) * ch);
      // Past the sample's end its last value goes on, which costs nothing.
      for (uint64_t f = to; f < from + kGroup; ++f)
        for (size_t c = 0; c < ch; ++c) v[(kAdaptiveOrder + f - from) * ch + c] = samples[(to - 1) * ch + c];
      adaptivePack(v + kAdaptiveOrder * channels, channels, data);
    }
  }
  data.resize(data.size() + kTail, 0);
  if (room != nullptr) out.data.assign(data.begin(), data.end());
  else out.data.shrink_to_fit();
  splitRiceMark(out);
}
}  // namespace

bool encodeSplitRice(const int32_t* samples, uint64_t frames, int channels, int bitDepth,
                     SplitRiceStream& out, CodecError* error, SplitRiceLevel level, SampleBytes* room) {
  auto fail = [&](CodecError why) {
    if (error) *error = why;
    return false;
  };
  if (samples == nullptr || frames == 0) return fail(CodecError::BadHeader);
  if (channels < 1 || channels > kSplitRiceMaxChannels) return fail(CodecError::NotSupported);
  if (bitDepth < kSplitRiceMinBitDepth || bitDepth > kSplitRiceMaxBitDepth) return fail(CodecError::BadWidth);
  // Counted up from the lowest value, a sample within the width has no bit
  // above it; all of them or'ed together show whether any has.
  const auto low = static_cast<uint32_t>(codecSampleMin(bitDepth));
  const size_t total = static_cast<size_t>(frames) * static_cast<size_t>(channels);
  uint32_t used = 0;
  for (size_t i = 0; i < total; ++i) used |= static_cast<uint32_t>(samples[i]) - low;
  if ((used >> bitDepth) != 0) return fail(CodecError::BadWidth);

  if (level == SplitRiceLevel::Adaptive) {
    encodeAdaptive(samples, frames, channels, bitDepth, out, room);
    return true;
  }
  // High and Max pack 16-bit samples. Above 16 bits, the recording's noise
  // floor leaves them little to find for their extra work, so those samples
  // are coded medium.
  if (level > SplitRiceLevel::Medium && bitDepth > 16) level = SplitRiceLevel::Medium;

  out = SplitRiceStream{};  // with a serial of its own: other frames from here on
  out.numFrames = frames;
  out.channels = channels;
  out.bitDepth = bitDepth;
  // Room for the plain samples and each block's headers: a light level at
  // 24 bits may take most of that, and the stream is not moved as it grows.
  out.data.reserve(total * static_cast<size_t>((bitDepth + 7) / 8) + (frames / kBlock + 1) * 512 + kTail);

  // The signals a block may be held as: left (or the only channel), right,
  // side and mid.
  const int signals = channels == 1 ? 1 : 4;
  const bool packed = level <= SplitRiceLevel::Light;
  const int packing = level == SplitRiceLevel::UltraLight   ? kUltra
                      : packed                              ? kPacked
                                                            : kRice;
  const bool aligned = packing == kUltra;
  const int topOrder = packing == kUltra ? kUltraOrder : packed ? kLightOrder : kEncodeOrder;
  // High: the pipe's period, once for the sample; every block tries the
  // cycle stage at it.
  const int period = level >= SplitRiceLevel::High ? samplePeriod(samples, frames, channels) : 0;
  std::vector<int32_t> sig[4];
  Candidate cand[4][kEncodeOrder + 1];
  Candidate cyc[4];
  Candidate lin[4], linWork;
  std::vector<int32_t> cycleE, cycleR;
  for (uint64_t f0 = 0; f0 < frames; f0 += kBlock) {
    if (out.data.size() > 0xFFFFFFFFu) return fail(CodecError::NotSupported);
    out.blockOffsets.push_back(static_cast<uint32_t>(out.data.size()));
    const int n = static_cast<int>(std::min<uint64_t>(kBlock, frames - f0));
    const int padded = (n + kGroup - 1) / kGroup * kGroup;
    // The block's frames and the kBack before it, zero before the sample.
    const int before = static_cast<int>(std::min<uint64_t>(kBack, f0));
    const int lead = kBack - before;
    for (int s = 0; s < signals; ++s) {
      sig[s].resize(static_cast<size_t>(n + kBack));
      std::fill(sig[s].begin(), sig[s].begin() + lead, 0);
    }
    const int32_t* src = samples + (f0 - static_cast<uint64_t>(before)) * static_cast<uint64_t>(channels);
    const int count = before + n;
    if (channels == 1) {
      std::memcpy(sig[0].data() + lead, src, sizeof(int32_t) * static_cast<size_t>(count));
    } else {
      int32_t* s0 = sig[0].data() + lead;
      int32_t* s1 = sig[1].data() + lead;
      int32_t* s2 = sig[2].data() + lead;
      int32_t* s3 = sig[3].data() + lead;
      for (int i = 0; i < count; ++i) {
        const int32_t L = src[2 * i], R = src[2 * i + 1];
        s0[i] = L;
        s1[i] = R;
        s2[i] = L - R;
        s3[i] = static_cast<int32_t>((static_cast<int64_t>(L) + R) >> 1);
      }
    }
    // Ultra light stereo: in lanes.
    if (packing == kUltra && channels == 2) {
      const int32_t* lanesSig[4] = {sig[0].data() + kBack, sig[1].data() + kBack, sig[2].data() + kBack,
                                    sig[3].data() + kBack};
      encodeLanesBlock(lanesSig, n, out.data);
      continue;
    }
    const Candidate* chosen[4] = {};
    for (int s = 0; s < signals; ++s) {
      uint64_t bits = ~0ull;
      const int32_t* t = sig[s].data() + kBack;
      for (int order = 0; order <= topOrder; ++order) {
        analyse(t, n, padded, order, packing, cand[s][order]);
        if (cand[s][order].bits < bits) {
          bits = cand[s][order].bits;
          chosen[s] = &cand[s][order];
        }
      }
      if (period > 0 && bestCycle(t, n, padded, period, cycleE, cycleR, cyc[s]) && cyc[s].bits < bits) {
        bits = cyc[s].bits;
        chosen[s] = &cyc[s];
      }
      if (level == SplitRiceLevel::Max && bestLpc(t, n, padded, cycleR, lin[s], linWork) && lin[s].bits < bits)
        chosen[s] = &lin[s];
    }
    // The smallest pair: left and right, left and side, side and right, or
    // mid and side, the stereo modes in that order.
    int mode = 0;
    int pick[2] = {0, 1};
    if (channels == 2) {
      static constexpr int kPairs[4][2] = {{0, 1}, {0, 2}, {2, 1}, {3, 2}};
      uint64_t least = ~0ull;
      for (int m = 0; m < 4; ++m) {
        const uint64_t bits = chosen[kPairs[m][0]]->bits + chosen[kPairs[m][1]]->bits;
        if (bits < least) {
          least = bits;
          mode = m;
          pick[0] = kPairs[m][0];
          pick[1] = kPairs[m][1];
        }
      }
    }
    out.data.push_back(static_cast<uint8_t>(mode | (packed ? kPackedMode : 0) | (aligned ? kAlignedMode : 0)));
    for (int c = 0; c < channels; ++c) {
      const Candidate& k = *chosen[pick[c]];
      if (k.lpc != 0) {
        out.data.push_back(static_cast<uint8_t>(kLpcBit | k.lpc));
        out.data.push_back(static_cast<uint8_t>(k.shift));
        for (int i = 0; i < k.lpc; ++i) {
          out.data.push_back(static_cast<uint8_t>(static_cast<uint16_t>(k.q[i])));
          out.data.push_back(static_cast<uint8_t>(static_cast<uint16_t>(k.q[i]) >> 8));
        }
        for (int i = 0; i < k.lpc; ++i) {
          out.data.push_back(static_cast<uint8_t>(static_cast<uint16_t>(k.back[i])));
          out.data.push_back(static_cast<uint8_t>(static_cast<uint16_t>(k.back[i]) >> 8));
        }
        continue;
      }
      // The gain bits: 1, 2 or 3 for a gain of 2, 3 or 4 quarters.
      const int gainBits = k.gain != 0 ? k.gain - 1 : 0;
      out.data.push_back(static_cast<uint8_t>(k.order | (gainBits << 4) | (k.half << 6)));
      if (k.gain != 0) {
        out.data.push_back(static_cast<uint8_t>(k.lag));
        out.data.push_back(static_cast<uint8_t>(k.lag >> 8));
      }
      for (int i = 0; i < k.order; ++i) st32(out.data, static_cast<uint32_t>(k.hist[i]));
    }
    const size_t lengthAt = out.data.size();
    if (channels == 2) st32(out.data, 0);
    const size_t bodyAt = out.data.size();
    for (int c = 0; c < channels; ++c) {
      if (aligned)
        writeAlignedBody(*chosen[pick[c]], out.data);
      else if (packed)
        writePackedBody(*chosen[pick[c]], out.data);
      else
        writeBody(*chosen[pick[c]], out.data);
      if (c == 0 && channels == 2) {
        const uint32_t length = static_cast<uint32_t>(out.data.size() - bodyAt);
        for (int i = 0; i < 4; ++i) out.data[lengthAt + static_cast<size_t>(i)] = static_cast<uint8_t>(length >> (8 * i));
      }
    }
  }
  out.data.insert(out.data.end(), kTail, 0);
  // The reserve above is a guess at the worst case, about twice what a
  // sample codes to. A stream lives as long as the organ, so it keeps only
  // what it uses; otherwise every sample holds its surplus resident.
  out.data.shrink_to_fit();
  out.blockOffsets.shrink_to_fit();
  if (error) *error = CodecError::None;
  return true;
}

namespace {
// A lossy stream's values from `firstFrame` on, shifted back up by their
// blocks' shifts.
void undoShifts(const SplitRiceStream& stream, uint64_t firstFrame, uint64_t count, int32_t* values) {
  const auto ch = static_cast<size_t>(stream.channels);
  uint64_t f = firstFrame;
  const uint64_t end = firstFrame + count;
  while (f < end) {
    const size_t blk = static_cast<size_t>(f / kSplitRiceShiftFrames);
    const uint64_t stop = std::min<uint64_t>(end, (static_cast<uint64_t>(blk) + 1) * kSplitRiceShiftFrames);
    const int s = blk < stream.shifts.size() ? stream.shifts[blk] : 0;
    if (s != 0) {
      int32_t* v = values + static_cast<size_t>(f - firstFrame) * ch;
      const size_t n = static_cast<size_t>(stop - f) * ch;
      for (size_t i = 0; i < n; ++i) v[i] = static_cast<int32_t>(static_cast<uint32_t>(v[i]) << s);
    }
    f = stop;
  }
}
}  // namespace

bool decodeSplitRiceBlock(const SplitRiceStream& stream, size_t index, int32_t* out,
                          SplitRiceScratch& scratch, CodecError* error) {
  const CodecError why = out == nullptr ? CodecError::BadHeader
                                        : decodeBlockRaw(stream.data.data(), stream.data.size(),
                                                         stream.blockOffsets.data(), stream.blockOffsets.size(),
                                                         stream.numFrames, stream.channels, stream.bitDepth,
                                                         index, out, scratch);
  if (why == CodecError::None && !stream.shifts.empty())
    undoShifts(stream, static_cast<uint64_t>(index) * kBlock, stream.framesInBlock(index), out);
  if (error) *error = why;
  return why == CodecError::None;
}

bool decodeSplitRiceBlockInto(const SplitRiceStream& stream, size_t index, ValueForm form, unsigned char* out,
                              SplitRiceScratch& scratch, CodecError* error) {
  CodecError why = CodecError::BadHeader;
  if (out != nullptr && !stream.shifts.empty()) {
    // Lossy: the block as 32 bits, shifted back, then stored.
    why = decodeBlockRaw(stream.data.data(), stream.data.size(), stream.blockOffsets.data(),
                         stream.blockOffsets.size(), stream.numFrames, stream.channels, stream.bitDepth,
                         index, scratch.lossy.data(), scratch);
    if (why == CodecError::None) {
      const uint32_t n = stream.framesInBlock(index);
      undoShifts(stream, static_cast<uint64_t>(index) * kBlock, n, scratch.lossy.data());
      storeSplitRiceValues(scratch.lossy.data(), static_cast<size_t>(n) * static_cast<size_t>(stream.channels),
                           form, out);
    }
  } else if (out != nullptr) {
    why = decodeBlockRaw(stream.data.data(), stream.data.size(), stream.blockOffsets.data(),
                         stream.blockOffsets.size(), stream.numFrames, stream.channels, stream.bitDepth, index,
                         nullptr, scratch, out, form);
  }
  if (error) *error = why;
  return why == CodecError::None;
}

void splitRiceMark(SplitRiceStream& s) {
  static_assert(kAdaptiveFrames == kGroup && kAdaptiveTail <= kTail);
  s.adaptive = s.shifts.empty() && !s.blockOffsets.empty() && s.blockOffsets[0] < s.data.size() &&
               s.data[s.blockOffsets[0]] == kAdaptiveMode;
}

bool splitRiceHasGroups(const SplitRiceStream& s) {
  static_assert(kSplitRiceGroupFrames == kGroup);
  if (splitRiceIsAdaptive(s)) return true;
  if (s.channels != 2 || !s.shifts.empty() || s.blockOffsets.empty()) return false;
  const size_t at = s.blockOffsets[0];
  return at < s.data.size() && (s.data[at] & kLanesMode) != 0;
}

bool decodeSplitRiceGroups(const SplitRiceStream& s, int64_t group, int count, ValueForm form,
                           unsigned char* out, SplitRiceScratch& scratch, SplitRiceGroupCursor& cur,
                           int* frames) {
  constexpr int kGroupsPerBlock = static_cast<int>(kSplitRiceBlockFrames) / kGroup;
  if (group < 0 || count < 1 || out == nullptr || !s.shifts.empty()) return false;
  const auto block = static_cast<size_t>(group / kGroupsPerBlock);
  const int first = static_cast<int>(group % kGroupsPerBlock);
  if (block >= s.blockOffsets.size() || s.data.size() < kTail) return false;
  const size_t limit = s.data.size() - kTail;
  const size_t begin = s.blockOffsets[block];
  const size_t end = block + 1 < s.blockOffsets.size() ? s.blockOffsets[block + 1] : limit;
  if (begin >= end || end > limit) return false;
  const uint8_t* const data = s.data.data();
  const int modeByte = data[begin];
  const int n = static_cast<int>(s.framesInBlock(block));
  if (modeByte == kAdaptiveMode) {
    if (s.channels < 1 || s.channels > kSplitRiceMaxChannels ||
        decodeAdaptiveGroups(data, begin, end, n, s.channels, s.bitDepth, first, count, nullptr, out, form) !=
            CodecError::None)
      return false;
    if (frames != nullptr) *frames = std::min(count * kGroup, n - first * kGroup);
    return true;
  }
  constexpr int kWanted = kPackedMode | kAlignedMode | kLanesMode;
  if (s.channels != 2 || (modeByte & kWanted) != kWanted) return false;
  const int groups = (n + kGroup - 1) / kGroup;
  if (first + count > groups) return false;
  const size_t startBytes = static_cast<size_t>(groups) * 32;
  const size_t codeBytes = (static_cast<size_t>(groups * kLaneRunsPerGroup) * 3 + 7) / 8;
  const size_t head = begin + 1 + startBytes + codeBytes;
  if (head > end) return false;
  const uint8_t* const codes = data + begin + 1 + startBytes;
  // A group's eight codes are three bytes of their own.
  const auto widthOf = [&](int run) -> int {
    const unsigned bit = static_cast<unsigned>(run) * 3;
    const int code = static_cast<int>((ld32(codes + (bit >> 3)) >> (bit & 7)) & 7);
    return code < kAlignedCodes ? static_cast<int>(kAlignedWidths[code]) : -1;
  };
  size_t at = head;
  if (cur.serial == s.serial && cur.group == group && first > 0) {
    at = cur.valuesAt;
  } else {
    for (int j = 0; j < first * kLaneRunsPerGroup; ++j) {
      const int w = widthOf(j);
      if (w < 0) return false;
      at += static_cast<size_t>(w) * (kRun / 8);
    }
  }
  LanesBlock b;
  b.mode = modeByte & 3;
  b.groups = count;
  b.starts = data + begin + 1 + 32 * static_cast<size_t>(first);
  size_t body = 0;
  for (int r = 0; r < count * kLaneRunsPerGroup; ++r) {
    const int w = widthOf(first * kLaneRunsPerGroup + r);
    if (w < 0) return false;
    b.w[r] = static_cast<uint8_t>(w);
    body += static_cast<size_t>(w) * (kRun / 8);
  }
  if (at > end || end - at < body) return false;
  b.values = data + at;
  const int got = std::min(count * kGroup, n - first * kGroup);
  int32_t* const counts = form != ValueForm::F32 ? scratch.cycle.data() : nullptr;
  unsigned char* const floats = form == ValueForm::F32 ? out : nullptr;
  CodecError why;
#if defined(MP_SR_X86)
  const bool vector = machineHasVector() && vectorWanted().load(std::memory_order_relaxed);
  if (vector && machineHasAvx2() && avx2Wanted().load(std::memory_order_relaxed))
    why = decodeLanesAvx2(b, got, s.bitDepth, counts, floats);
  else if (vector)
    why = decodeLanesSse41(b, got, s.bitDepth, counts, floats);
  else
#elif defined(MP_SR_NEON)
  if (vectorWanted().load(std::memory_order_relaxed))
    why = decodeLanesNeon(b, got, s.bitDepth, counts, floats);
  else
#endif
    why = decodeLanesPlain(b, got, s.bitDepth, counts, floats);
  if (why != CodecError::None) return false;
  if (counts != nullptr) storeSplitRiceValues(counts, static_cast<size_t>(got) * 2, form, out);
  cur.serial = s.serial;
  cur.group = group + count;
  cur.valuesAt = at + body;
  if (frames != nullptr) *frames = got;
  return true;
}

const uint8_t* splitRiceGroupAt(const SplitRiceStream& s, int64_t group, uint32_t& room) {
  constexpr int64_t kGroups = kSplitRiceBlockFrames / kGroup;
  const auto block = static_cast<size_t>(group / kGroups);
  if (group < 0 || block >= s.blockOffsets.size() || s.data.size() < kTail) return nullptr;
  const size_t limit = s.data.size() - kTail, begin = s.blockOffsets[block];
  const size_t end = block + 1 < s.blockOffsets.size() ? s.blockOffsets[block + 1] : limit;
  const int groups = static_cast<int>((s.framesInBlock(block) + kGroup - 1) / kGroup), g = static_cast<int>(group % kGroups);
  const size_t head = 1 + 2 * static_cast<size_t>(groups);
  if (g >= groups || begin >= end || end > limit || end - begin < head || s.data[begin] != kAdaptiveMode) return nullptr;
  const uint8_t* const h = s.data.data() + begin + 1 + 2 * g;
  const size_t at = static_cast<size_t>(h[0]) | static_cast<size_t>(h[1]) << 8;
  if (at < head || at >= end - begin) return nullptr;
  room = static_cast<uint32_t>(end - begin - at);
  return s.data.data() + begin + at;
}

bool decodeSplitRiceGroup(const SplitRiceStream& s, int64_t group, int32_t* out) {
  constexpr int64_t kGroups = kSplitRiceBlockFrames / kGroup;
  const auto block = static_cast<size_t>(group / kGroups);
  if (group < 0 || out == nullptr || block >= s.blockOffsets.size() || s.data.size() < kTail || s.channels < 1 ||
      s.channels > kSplitRiceMaxChannels)
    return false;
  const size_t limit = s.data.size() - kTail, begin = s.blockOffsets[block];
  const size_t end = block + 1 < s.blockOffsets.size() ? s.blockOffsets[block + 1] : limit;
  if (begin >= end || end > limit || s.data[begin] != kAdaptiveMode) return false;
  return decodeAdaptiveGroups(s.data.data(), begin, end, static_cast<int>(s.framesInBlock(block)), s.channels, s.bitDepth,
                              static_cast<int>(group % kGroups), 1, out, nullptr, ValueForm::F32) == CodecError::None;
}

bool decodeSplitRiceFrames(const SplitRiceStream& stream, uint64_t firstFrame, uint64_t count,
                           int32_t* out, CodecError* error) {
  const CodecError why =
      out == nullptr ? CodecError::BadHeader
                     : decodeFramesRaw(stream.data.data(), stream.data.size(), stream.blockOffsets.data(),
                                       stream.blockOffsets.size(), stream.numFrames, stream.channels,
                                       stream.bitDepth, firstFrame, count, out);
  if (why == CodecError::None && !stream.shifts.empty()) undoShifts(stream, firstFrame, count, out);
  if (error) *error = why;
  return why == CodecError::None;
}

namespace {
void storeValuesPlain(const int32_t* v, size_t count, ValueForm form, unsigned char* out, size_t from) {
  if (form == ValueForm::I24) {
    for (size_t i = from; i < count; ++i) {
      const auto x = static_cast<uint32_t>(v[i]);
      out[i * 3] = static_cast<unsigned char>(x);
      out[i * 3 + 1] = static_cast<unsigned char>(x >> 8);
      out[i * 3 + 2] = static_cast<unsigned char>(x >> 16);
    }
  } else if (form == ValueForm::F32) {
    for (size_t i = from; i < count; ++i) {
      const auto x = static_cast<float>(v[i]);
      std::memcpy(out + i * 4, &x, 4);
    }
  } else {
    auto* p = reinterpret_cast<int16_t*>(out);
    for (size_t i = from; i < count; ++i) {
      const auto x = static_cast<int16_t>(v[i]);
      std::memcpy(p + i, &x, 2);
    }
  }
}

#if defined(MP_SR_X86)
// Four values to floats with one conversion; eight to sixteen bytes with
// one pack, which saturates nothing: every value fits 16 bits.
MP_SSE41 void storeValuesVector(const int32_t* v, size_t count, ValueForm form, unsigned char* out) {
  size_t i = 0;
  if (form == ValueForm::I24) {
    // Four counts to twelve bytes with one shuffle. Each store writes four
    // bytes past them, which the next store or the plain tail writes over:
    // two values are always left for the tail.
    const __m128i pick = _mm_setr_epi8(0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, -1, -1, -1, -1);
    for (; i + 6 <= count; i += 4)
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i * 3),
                       _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(v + i)), pick));
  } else if (form == ValueForm::F32) {
    for (; i + 4 <= count; i += 4)
      _mm_storeu_ps(reinterpret_cast<float*>(out + i * 4),
                    _mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(v + i))));
  } else {
    for (; i + 8 <= count; i += 8)
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i * 2),
                       _mm_packs_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(v + i)),
                                       _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + i + 4))));
  }
  storeValuesPlain(v, count, form, out, i);
}
#elif defined(MP_SR_NEON)
void storeValuesVector(const int32_t* v, size_t count, ValueForm form, unsigned char* out) {
  size_t i = 0;
  if (form == ValueForm::I24) {
    // Four counts to twelve bytes with one lookup. Each store writes four
    // bytes past them, which the next store or the plain tail writes over:
    // two values are always left for the tail.
    static const uint8_t kPick[16] = {0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, 255, 255, 255, 255};
    const uint8x16_t pick = vld1q_u8(kPick);
    for (; i + 6 <= count; i += 4) vst1q_u8(out + i * 3, vqtbl1q_u8(vreinterpretq_u8_s32(vld1q_s32(v + i)), pick));
  } else if (form == ValueForm::F32) {
    for (; i + 4 <= count; i += 4) vst1q_u8(out + i * 4, vreinterpretq_u8_f32(vcvtq_f32_s32(vld1q_s32(v + i))));
  } else {
    for (; i + 8 <= count; i += 8)
      vst1q_u8(out + i * 2, vreinterpretq_u8_s16(vmovn_high_s32(vmovn_s32(vld1q_s32(v + i)), vld1q_s32(v + i + 4))));
  }
  storeValuesPlain(v, count, form, out, i);
}
#endif
}  // namespace

void storeSplitRiceValues(const int32_t* values, size_t count, ValueForm form, unsigned char* out) {
#if defined(MP_SR_X86) || defined(MP_SR_NEON)
  if (machineHasVector() && vectorWanted().load(std::memory_order_relaxed)) {
    storeValuesVector(values, count, form, out);
    return;
  }
#endif
  storeValuesPlain(values, count, form, out, 0);
}

std::unique_ptr<SampleCodec> makeSplitRiceCodec() { return std::make_unique<SplitRiceCodec>(); }

bool splitRiceVectorKernels() {
  return machineHasVector() && vectorWanted().load(std::memory_order_relaxed);
}

void setSplitRiceVectorKernels(bool on) { vectorWanted().store(on, std::memory_order_relaxed); }

bool splitRiceAvx2Kernels() {
  return splitRiceVectorKernels() && machineHasAvx2() && avx2Wanted().load(std::memory_order_relaxed);
}

void setSplitRiceAvx2Kernels(bool on) { avx2Wanted().store(on, std::memory_order_relaxed); }

} // namespace mp
