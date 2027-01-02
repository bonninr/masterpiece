#include "PartitionedConvolver.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mp {

namespace {
constexpr double kPi = 3.14159265358979323846;

#if defined(_MSC_VER) && !defined(__clang__)
#define MP_RESTRICT __restrict
#else
#define MP_RESTRICT __restrict__
#endif

// The first stage: four inputs a quarter apart, four outputs side by side.
void firstStage(const float* MP_RESTRICT xr, const float* MP_RESTRICT xi, float* MP_RESTRICT yr,
                float* MP_RESTRICT yi, const float* MP_RESTRICT wr, const float* MP_RESTRICT wi, int m) {
  const float *MP_RESTRICT br = xr + m, *MP_RESTRICT bi = xi + m, *MP_RESTRICT cr = xr + 2 * m,
              *MP_RESTRICT ci = xi + 2 * m, *MP_RESTRICT dr = xr + 3 * m, *MP_RESTRICT di = xi + 3 * m;
  const float *MP_RESTRICT w2r = wr + m, *MP_RESTRICT w2i = wi + m, *MP_RESTRICT w3r = wr + 2 * m,
              *MP_RESTRICT w3i = wi + 2 * m;
  for (int p = 0; p < m; ++p) {
    const float acr = xr[p] + cr[p], aci = xi[p] + ci[p], sr = xr[p] - cr[p], si = xi[p] - ci[p];
    const float bdr = br[p] + dr[p], bdi = bi[p] + di[p], tr = br[p] - dr[p], ti = bi[p] - di[p];
    const float r1 = sr + ti, i1 = si - tr, r2 = acr - bdr, i2 = aci - bdi, r3 = sr - ti, i3 = si + tr;
    yr[4 * p] = acr + bdr;
    yr[4 * p + 1] = r1 * wr[p] - i1 * wi[p];
    yr[4 * p + 2] = r2 * w2r[p] - i2 * w2i[p];
    yr[4 * p + 3] = r3 * w3r[p] - i3 * w3i[p];
    yi[4 * p] = aci + bdi;
    yi[4 * p + 1] = r1 * wi[p] + i1 * wr[p];
    yi[4 * p + 2] = r2 * w2i[p] + i2 * w2r[p];
    yi[4 * p + 3] = r3 * w3i[p] + i3 * w3r[p];
  }
}

// One butterfly of a later stage, over the s transforms side by side.
void butterfly(const float* MP_RESTRICT xr, const float* MP_RESTRICT xi, float* MP_RESTRICT yr,
               float* MP_RESTRICT yi, int s, int far, float w1r, float w1i, float w2r, float w2i, float w3r,
               float w3i) {
  const float *MP_RESTRICT br = xr + far, *MP_RESTRICT bi = xi + far, *MP_RESTRICT cr = xr + 2 * far,
              *MP_RESTRICT ci = xi + 2 * far, *MP_RESTRICT dr = xr + 3 * far, *MP_RESTRICT di = xi + 3 * far;
  float *MP_RESTRICT y1r = yr + s, *MP_RESTRICT y1i = yi + s, *MP_RESTRICT y2r = yr + 2 * s,
        *MP_RESTRICT y2i = yi + 2 * s, *MP_RESTRICT y3r = yr + 3 * s, *MP_RESTRICT y3i = yi + 3 * s;
  for (int q = 0; q < s; ++q) {
    const float acr = xr[q] + cr[q], aci = xi[q] + ci[q], sr = xr[q] - cr[q], si = xi[q] - ci[q];
    const float bdr = br[q] + dr[q], bdi = bi[q] + di[q], tr = br[q] - dr[q], ti = bi[q] - di[q];
    const float r1 = sr + ti, i1 = si - tr, r2 = acr - bdr, i2 = aci - bdi, r3 = sr - ti, i3 = si + tr;
    yr[q] = acr + bdr;
    yi[q] = aci + bdi;
    y1r[q] = r1 * w1r - i1 * w1i;
    y1i[q] = r1 * w1i + i1 * w1r;
    y2r[q] = r2 * w2r - i2 * w2i;
    y2i[q] = r2 * w2i + i2 * w2r;
    y3r[q] = r3 * w3r - i3 * w3i;
    y3i[q] = r3 * w3i + i3 * w3r;
  }
}

void lastStage(const float* MP_RESTRICT xr, const float* MP_RESTRICT xi, float* MP_RESTRICT yr,
               float* MP_RESTRICT yi, int s) {
  for (int q = 0; q < s; ++q) {
    yr[q] = xr[q] + xr[q + s];
    yi[q] = xi[q] + xi[q + s];
    yr[q + s] = xr[q] - xr[q + s];
    yi[q + s] = xi[q] - xi[q + s];
  }
}

void addProduct(const float* MP_RESTRICT ar, const float* MP_RESTRICT ai, const float* MP_RESTRICT br,
                const float* MP_RESTRICT bi, float* MP_RESTRICT re, float* MP_RESTRICT im, int bins) {
  for (int k = 0; k < bins; ++k) {
    re[k] += ar[k] * br[k] - ai[k] * bi[k];
    im[k] += ar[k] * bi[k] + ai[k] * br[k];
  }
}
}  // namespace

RealFft::RealFft(int size) : n_(size) {
  const int m = n_ / 2;
  for (int n = m; n >= 4; n /= 4)
    for (int k = 1; k <= 3; ++k)
      for (int p = 0; p < n / 4; ++p) {
        twRe_.push_back(static_cast<float>(std::cos(2.0 * kPi * k * p / n)));
        twIm_.push_back(static_cast<float>(-std::sin(2.0 * kPi * k * p / n)));
      }
  for (int k = 0; k <= m; ++k) {
    endRe_.push_back(static_cast<float>(std::cos(2.0 * kPi * k / n_)));
    endIm_.push_back(static_cast<float>(-std::sin(2.0 * kPi * k / n_)));
  }
}

void RealFft::complex(float* re, float* im, float* wre, float* wim) const {
  const int total = n_ / 2;
  const float *tr = twRe_.data(), *ti = twIm_.data();
  float *xr = re, *xi = im, *yr = wre, *yi = wim;
  int s = 1, n = total;
  for (; n >= 4; n /= 4, s *= 4) {
    const int m = n / 4;
    if (s == 1) {
      firstStage(xr, xi, yr, yi, tr, ti, m);
    } else {
      for (int p = 0; p < m; ++p)
        butterfly(xr + s * p, xi + s * p, yr + 4 * s * p, yi + 4 * s * p, s, s * m, tr[p], ti[p], tr[m + p],
                  ti[m + p], tr[2 * m + p], ti[2 * m + p]);
    }
    tr += 3 * m;
    ti += 3 * m;
    std::swap(xr, yr);
    std::swap(xi, yi);
  }
  if (n == 2) {
    lastStage(xr, xi, yr, yi, s);
    std::swap(xr, yr);
    std::swap(xi, yi);
  }
  if (xr != re) {
    std::memcpy(re, xr, static_cast<size_t>(total) * sizeof(float));
    std::memcpy(im, xi, static_cast<size_t>(total) * sizeof(float));
  }
}

void RealFft::forward(const float* x, float* re, float* im, float* scratch) const {
  const int m = n_ / 2;
  float* MP_RESTRICT zr = scratch;
  float* MP_RESTRICT zi = scratch + m;
  for (int k = 0; k < m; ++k) {
    zr[k] = x[2 * k];
    zi[k] = x[2 * k + 1];
  }
  complex(zr, zi, scratch + 2 * m, scratch + 3 * m);
  re[0] = zr[0] + zi[0];
  im[0] = 0.0f;
  re[m] = zr[0] - zi[0];
  im[m] = 0.0f;
  const float *MP_RESTRICT wr = endRe_.data(), *MP_RESTRICT wi = endIm_.data();
  float *MP_RESTRICT outR = re, *MP_RESTRICT outI = im;
  for (int k = 1; k < m; ++k) {
    const float er = 0.5f * (zr[k] + zr[m - k]), ei = 0.5f * (zi[k] - zi[m - k]);
    const float dr = 0.5f * (zi[k] + zi[m - k]), di = 0.5f * (zr[m - k] - zr[k]);
    outR[k] = er + dr * wr[k] - di * wi[k];
    outI[k] = ei + dr * wi[k] + di * wr[k];
  }
}

void RealFft::inverse(const float* re, const float* im, float* x, float* scratch) const {
  const int m = n_ / 2;
  float* MP_RESTRICT zr = scratch;
  float* MP_RESTRICT zi = scratch + m;
  const float *MP_RESTRICT inR = re, *MP_RESTRICT inI = im;
  const float *MP_RESTRICT wr = endRe_.data(), *MP_RESTRICT wi = endIm_.data();
  const float scale = 0.5f / static_cast<float>(m);
  for (int k = 0; k < m; ++k) {
    const float er = inR[k] + inR[m - k], ei = inI[k] - inI[m - k];
    const float tr = inR[k] - inR[m - k], ti = inI[k] + inI[m - k];
    // The odd half, with the twiddle undone.
    const float dr = tr * wr[k] + ti * wi[k], di = ti * wr[k] - tr * wi[k];
    zr[k] = (er - di) * scale;
    zi[k] = (ei + dr) * scale;
  }
  // The inverse is the forward transform with real and imaginary changed over.
  complex(zi, zr, scratch + 2 * m, scratch + 3 * m);
  for (int k = 0; k < m; ++k) {
    x[2 * k] = zr[k];
    x[2 * k + 1] = zi[k];
  }
}

void PartitionedConvolver::Spectra::make(int binCount, int partitions) {
  bins = binCount;
  stride = (binCount + 15) / 16 * 16;
  count = partitions;
  re.assign(static_cast<size_t>(stride) * static_cast<size_t>(partitions), 0.0f);
  im.assign(re.size(), 0.0f);
}

PartitionedConvolver::PartitionedConvolver(const std::vector<Path>& paths) {
  scratch_.assign(tailFft_.scratchSize(), 0.0f);
  time_.assign(static_cast<size_t>(2 * kTail), 0.0f);
  // `taps` from `from` to `to`, in partitions of half the transform.
  const auto spectra = [&](const RealFft& fft, const std::vector<float>& taps, int from, int to) {
    const int part = fft.size() / 2, n = std::max(0, std::min(to, static_cast<int>(taps.size())) - from);
    Spectra s;
    s.make(fft.bins(), (n + part - 1) / part);
    for (int i = 0; i < s.count; ++i) {
      std::fill(time_.begin(), time_.end(), 0.0f);
      const int at = from + i * part, frames = std::min(part, from + n - at);
      std::copy_n(taps.begin() + at, frames, time_.begin());
      fft.forward(time_.data(), s.r(i), s.i(i), scratch_.data());
    }
    return s;
  };
  for (const auto& p : paths) {
    Room r;
    r.in = p.in != 0 ? 1 : 0;
    r.out = p.out != 0 ? 1 : 0;
    r.head = spectra(headFft_, p.taps, 0, kHeadFrames);
    r.tail = spectra(tailFft_, p.taps, kHeadFrames, static_cast<int>(p.taps.size()));
    head_.count = std::max(head_.count, r.head.count);
    tail_.count = std::max(tail_.count, r.tail.count);
    length_ = std::max(length_, static_cast<int>(p.taps.size()));
    rooms_.push_back(std::move(r));
  }
  head_.count = std::max(1, head_.count);
  head_.sum.make(headFft_.bins(), 2);
  for (int c = 0; c < 2; ++c) {
    head_.in[c].make(headFft_.bins(), head_.count);
    window_[c].assign(static_cast<size_t>(2 * kHead), 0.0f);
    if (tail_.count == 0) continue;
    tail_.in[c].make(tailFft_.bins(), tail_.count);
    for (auto* v : {&tailIn_[c], &tailJob_[c]}) v->assign(static_cast<size_t>(2 * kTail), 0.0f);
    for (auto* v : {&tailOut_[c], &tailNext_[c]}) v->assign(static_cast<size_t>(kTail), 0.0f);
  }
  if (tail_.count > 0) tail_.sum.make(tailFft_.bins(), 2);
  sumRe_.assign(static_cast<size_t>(headFft_.bins()), 0.0f);
  sumIm_.assign(sumRe_.size(), 0.0f);
}

void PartitionedConvolver::reset() {
  for (int c = 0; c < 2; ++c)
    for (auto* v : {&window_[c], &tailIn_[c], &tailJob_[c], &tailOut_[c], &tailNext_[c]})
      std::fill(v->begin(), v->end(), 0.0f);
  quietFrames_ = 0;
  resting_ = true;
}

// Partitions `from` to `to` of a room over the inputs they meet: partition i
// the input `i - skip` partitions before the newest one in the ring, of which
// the last `known` count.
void PartitionedConvolver::addProducts(const Spectra& in, int newest, int ring, int known, const Spectra& room,
                                       int from, int to, int skip, float* re, float* im) {
  for (int i = from; i < std::min({to, room.count, known + skip}); ++i) {
    const int at = ((newest - (i - skip)) % ring + ring) % ring;
    addProduct(in.r(at), in.i(at), room.r(i), room.i(i), re, im, room.bins);
  }
}

// Before a segment's first frame: what the segments before it leave in it,
// and one share of the tail's work.
void PartitionedConvolver::startSegment() {
  std::fill(head_.sum.re.begin(), head_.sum.re.end(), 0.0f);
  std::fill(head_.sum.im.begin(), head_.sum.im.end(), 0.0f);
  for (const Room& r : rooms_)
    addProducts(head_.in[r.in], head_.newest, head_.count, head_.known, r.head, 1, r.head.count, 1,
                head_.sum.r(r.out), head_.sum.i(r.out));
  if (tail_.count > 0) tailStep(segment_);
}

void PartitionedConvolver::tailStep(int step) {
  constexpr int kSteps = kTail / kHead, kSums = kSteps - 4;
  if (step < 2) {
    if (step == 0) {
      tail_.newest = (tail_.newest + 1) % tail_.count;
      tail_.known = std::min(tail_.known + 1, tail_.count);
      std::fill(tail_.sum.re.begin(), tail_.sum.re.end(), 0.0f);
      std::fill(tail_.sum.im.begin(), tail_.sum.im.end(), 0.0f);
    }
    tailFft_.forward(tailJob_[step].data(), tail_.in[step].r(tail_.newest), tail_.in[step].i(tail_.newest),
                     scratch_.data());
  } else if (step < 2 + kSums) {
    const int k = step - 2;
    for (const Room& r : rooms_)
      addProducts(tail_.in[r.in], tail_.newest, tail_.count, tail_.known, r.tail, r.tail.count * k / kSums,
                  r.tail.count * (k + 1) / kSums, 0, tail_.sum.r(r.out), tail_.sum.i(r.out));
  } else {
    const int c = step - 2 - kSums;
    tailFft_.inverse(tail_.sum.r(c), tail_.sum.i(c), time_.data(), scratch_.data());
    std::copy_n(time_.begin() + kTail, kTail, tailNext_[c].begin());
  }
}

void PartitionedConvolver::process(float* left, float* right, int numFrames) {
  float* const io[2] = {left, right};
  const auto silent = [numFrames](const float* x) { return std::all_of(x, x + numFrames, [](float v) { return v == 0.0f; }); };
  if (!silent(left) || !silent(right)) {
    // All it has heard before is silence by now, or forgotten.
    if (resting_) at_ = segment_ = head_.known = tail_.known = 0;
    resting_ = false;
    quietFrames_ = 0;
  } else if (resting_) {
    return;
  } else {
    quietFrames_ += numFrames;
    // Every past spectrum and every tail partition under way is silence by then.
    resting_ = quietFrames_ >= (head_.count + 1) * kHead + (tail_.count + 4) * kTail;
  }
  for (int done = 0; done < numFrames;) {
    if (at_ == 0) startSegment();
    const int n = std::min(numFrames - done, kHead - at_);
    // The ring's place for this segment's spectrum: after the newest whole one.
    const int now = (head_.newest + 1) % head_.count;
    for (int c = 0; c < 2; ++c) {
      std::copy_n(io[c] + done, n, window_[c].begin() + kHead + at_);
      if (tail_.count > 0) std::copy_n(io[c] + done, n, tailIn_[c].begin() + kTail + segment_ * kHead + at_);
      headFft_.forward(window_[c].data(), head_.in[c].r(now), head_.in[c].i(now), scratch_.data());
    }
    for (int c = 0; c < 2; ++c) {
      std::copy_n(head_.sum.r(c), headFft_.bins(), sumRe_.begin());
      std::copy_n(head_.sum.i(c), headFft_.bins(), sumIm_.begin());
      for (const Room& r : rooms_)
        if (r.out == c)
          addProducts(head_.in[r.in], now, head_.count, 1, r.head, 0, 1, 0, sumRe_.data(), sumIm_.data());
      headFft_.inverse(sumRe_.data(), sumIm_.data(), time_.data(), scratch_.data());
      std::copy_n(time_.begin() + kHead + at_, n, io[c] + done);
      if (tail_.count > 0) {
        const float* t = tailOut_[c].data() + segment_ * kHead + at_;
        float* o = io[c] + done;
        for (int i = 0; i < n; ++i) o[i] += t[i];
      }
    }
    done += n;
    at_ += n;
    if (at_ < kHead) continue;
    at_ = 0;
    head_.newest = now;
    head_.known = std::min(head_.known + 1, head_.count);
    for (auto& w : window_) {
      std::copy_n(w.begin() + kHead, kHead, w.begin());
      std::fill(w.begin() + kHead, w.end(), 0.0f);
    }
    if (tail_.count == 0 || ++segment_ < kTail / kHead) continue;
    segment_ = 0;
    for (int c = 0; c < 2; ++c) {
      std::swap(tailOut_[c], tailNext_[c]);
      std::copy_n(tailIn_[c].begin(), 2 * kTail, tailJob_[c].begin());
      std::copy_n(tailIn_[c].begin() + kTail, kTail, tailIn_[c].begin());
    }
  }
}

}  // namespace mp
