#include "Room.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace mp::synth {
namespace {

constexpr int kFade = 2048;

// One second-order section.
struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  double run(double x) {
    const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1;
    x1 = x;
    y2 = y1;
    y1 = y;
    return y;
  }
};
Biquad pass(bool high, double hz, double q, double rate) {
  const double w = 2.0 * 3.141592653589793 * hz / rate, c = std::cos(w), alpha = std::sin(w) / (2.0 * q), a0 = 1.0 + alpha;
  Biquad s;
  s.b0 = s.b2 = (high ? 1.0 + c : 1.0 - c) / 2.0 / a0;
  s.b1 = (high ? -(1.0 + c) : 1.0 - c) / a0;
  s.a1 = -2.0 * c / a0;
  s.a2 = (1.0 - alpha) / a0;
  return s;
}

// The bands of a large stone room, and how long each rings against the
// middle one.
struct Band {
  double low, high, decay;
};
constexpr Band kBands[] = {{20, 250, 0.96}, {250, 1000, 1.0}, {1000, 4000, 0.92}, {4000, 8000, 0.62}, {8000, 20000, 0.4}};
constexpr double kButterworth[2] = {0.54119610014619701, 1.3065629648763766};

}  // namespace

RoomResponse RoomResponse::make(double seconds, double rate) {
  seconds = std::clamp(seconds, 0.2, 12.0);
  const auto n = static_cast<size_t>(seconds * 1.1 * rate);  // to where the middle has fallen 66 dB
  const double first = 0.008 * rate, build = 0.06 * rate;
  RoomResponse out;
  // Normal noise from a generator the standard fixes: the same room on every
  // computer.
  std::mt19937 rng(7);
  const auto uniform = [&rng] { return (static_cast<double>(rng()) + 0.5) / 4294967296.0; };
  std::vector<float> noise(n);
  for (auto* to : {&out.left, &out.right}) {
    to->assign(n, 0.0f);
    for (const Band& b : kBands) {
      for (size_t i = 0; i + 1 < n; i += 2) {
        const double r = std::sqrt(-2.0 * std::log(uniform())), a = 2.0 * 3.141592653589793 * uniform();
        noise[i] = static_cast<float>(r * std::cos(a));
        noise[i + 1] = static_cast<float>(r * std::sin(a));
      }
      const double high = std::min(b.high, 0.45 * rate);
      if (b.low >= high) continue;
      Biquad f[4] = {pass(true, b.low, kButterworth[0], rate), pass(true, b.low, kButterworth[1], rate),
                     pass(false, high, kButterworth[0], rate), pass(false, high, kButterworth[1], rate)};
      const double fall = std::exp(-6.907755 / (seconds * b.decay * rate));
      double gain = 1.0;
      for (size_t i = 0; i < n; ++i) {
        double x = noise[i];
        for (auto& s : f) x = s.run(x);
        (*to)[i] += static_cast<float>(x * gain);
        gain *= fall;
      }
    }
    // The sound fills the room over some 60 ms. Before that, single echoes.
    // `power`: what the middle band does to a steady tone.
    double power = 0.0, middle = 1.0;
    const double fall = std::exp(-2.0 * 6.907755 / (seconds * rate));
    for (size_t i = 0; i < n; ++i, middle *= fall) {
      const double full = std::clamp((static_cast<double>(i) - first) / build, 0.0, 1.0);
      (*to)[i] *= static_cast<float>(full);
      power += middle * full * full;
    }
    for (int k = 0; k < 8; ++k) {
      const auto at = static_cast<size_t>((0.008 + 0.062 * uniform()) * rate);
      const float e = 3.0f * static_cast<float>(uniform() < 0.5 ? -1.0 : 1.0) * static_cast<float>(std::exp(-static_cast<double>(k) / 6.0));
      if (at >= n) continue;
      (*to)[at] += e;
      power += static_cast<double>(e) * e;
    }
    const auto scale = static_cast<float>(1.0 / std::sqrt(power));
    for (float& v : *to) v *= scale;
  }
  return out;
}

// ------------------------------------------------------------ the two sides

void Widener::prepare(double rate) {
  // Milliseconds. Chosen for a bass in the middle, and for harmonics whose
  // levels and phases lie as they do in the recordings.
  static constexpr double kHeld[kSteps] = {1.1, 2.9, 0.6, 4.3, 1.9, 3.1};
  for (size_t i = 0; i < held_.size(); ++i)
    held_[i].assign(static_cast<size_t>(std::max(1L, std::lround(kHeld[i] * 0.001 * rate))), 0.0f);
  made_ = -1.0f;
  reset();
}

void Widener::reset() noexcept {
  for (auto& h : held_) std::fill(h.begin(), h.end(), 0.0f);
  at_ = {};
}

void Widener::play(float* middle, float* side, int frames, float likeness) noexcept {
  if (frames <= 0 || held_[0].empty()) return;
  // Each turn leaves cos(2 a) of what the sides had in common.
  float c0 = cos_, s0 = sin_;
  if (likeness != made_) {
    const double turn = 0.5 * std::acos(std::pow(std::clamp(static_cast<double>(likeness), 0.0, 1.0), 1.0 / kSteps));
    cos_ = static_cast<float>(std::cos(turn));
    sin_ = static_cast<float>(std::sin(turn));
    if (made_ < 0.0f) {
      c0 = cos_;
      s0 = sin_;
    }
    made_ = likeness;
  }
  const float cs = (cos_ - c0) / static_cast<float>(frames), ss = (sin_ - s0) / static_cast<float>(frames);
  for (size_t i = 0; i < held_.size(); ++i) {
    const float way = i % 2 == 0 ? 1.0f : -1.0f;
    for (int n = 0; n < frames; ++n) {
      const float c = c0 + cs * static_cast<float>(n), s = way * (s0 + ss * static_cast<float>(n));
      const float m = middle[n], d = side[n];
      middle[n] = c * m - s * d;
      side[n] = s * m + c * d;
    }
    // The difference changes places with what it was that much earlier.
    auto& held = held_[i];
    for (int n = 0; n < frames;) {
      const int run = std::min(frames - n, static_cast<int>(held.size() - at_[i]));
      std::swap_ranges(side + n, side + n + run, held.begin() + static_cast<std::ptrdiff_t>(at_[i]));
      at_[i] = (at_[i] + static_cast<size_t>(run)) % held.size();
      n += run;
    }
  }
}

// ----------------------------------------------------------------- the room

Room::Room() = default;
Room::~Room() {
  delete next_.exchange(nullptr);
  delete done_.exchange(nullptr);
}

void Room::prepare(double rate, int frames) {
  frames_ = std::max(1, frames);
  for (Lane& l : lanes_) {
    l.direct.assign(static_cast<size_t>(frames_), 0);
    l.church.assign(static_cast<size_t>(frames_), 0);
  }
  sum_.assign(static_cast<size_t>(frames_), 0);
  for (auto* v : {&middle_, &side_, &left_, &right_, &oldLeft_, &oldRight_}) v->assign(static_cast<size_t>(frames_), 0.0f);
  widener_.prepare(rate);
  widenerFrames_ = static_cast<int64_t>(std::ceil(Widener::kSeconds * rate)) + Widener::kSteps;
  reset();
}

void Room::set(const RoomResponse& response) {
  delete done_.exchange(nullptr);
  if (response.left.empty()) return;
  std::vector<PartitionedConvolver::Path> paths(2);
  paths[0].taps = response.left;
  paths[1].taps = response.right;
  paths[1].out = 1;
  delete next_.exchange(new PartitionedConvolver(paths));
}

void Room::reset() noexcept {
  // The room before is not freed here, which may be the audio thread: it goes
  // back with the next change.
  if (now_ != nullptr) now_->reset();
  widener_.reset();
  fade_ = 0;
  alike_ = -1.0f;
  directQuiet_ = churchQuiet_ = kLongAgo;
  for (Lane& l : lanes_) l.filled = 0;
  bus_.store(-1, std::memory_order_release);
}

Room::Lane* Room::open(int to) noexcept {
  if (to > frames_) return nullptr;
  for (size_t tries = 0;; ++tries) {
    Lane& l = lanes_[tries % lanes_.size()];
    if (l.busy.exchange(true, std::memory_order_acquire)) continue;
    if (l.filled < to) {
      std::fill(l.direct.begin() + l.filled, l.direct.begin() + to, 0);
      std::fill(l.church.begin() + l.filled, l.church.begin() + to, 0);
      l.filled = to;
    }
    return &l;
  }
}

// The next room, if one is waiting: the one of now fades into it.
void Room::take() noexcept {
  if (fade_ > 0 || next_.load(std::memory_order_relaxed) == nullptr) return;
  // The one before last goes back to the message thread; while that has not
  // freed the last, the change waits.
  if (before_ != nullptr) {
    PartitionedConvolver* none = nullptr;
    if (!done_.compare_exchange_strong(none, before_.get())) return;
    (void)before_.release();
  }
  before_ = std::move(now_);
  now_.reset(next_.exchange(nullptr));
  fade_ = before_ != nullptr ? kFade : 0;
}

bool Room::gather(std::vector<int32_t> Lane::*sum, int frames, float* into) noexcept {
  std::fill_n(sum_.begin(), frames, 0);
  for (Lane& l : lanes_) {
    const int32_t* from = (l.*sum).data();
    for (int i = 0, n = std::min(l.filled, frames); i < n; ++i) sum_[static_cast<size_t>(i)] += from[i];
  }
  for (int i = 0; i < frames; ++i) into[i] = static_cast<float>(sum_[static_cast<size_t>(i)]) / kOne;
  return std::any_of(sum_.begin(), sum_.begin() + frames, [](int32_t v) { return v != 0; });
}

// What went into the church, in left_, becomes what comes out of it.
void Room::playChurch(int frames, float likeness) noexcept {
  std::fill_n(right_.begin(), frames, 0.0f);
  if (fade_ > 0) {
    std::copy_n(left_.begin(), frames, oldLeft_.begin());
    std::fill_n(oldRight_.begin(), frames, 0.0f);
    before_->process(oldLeft_.data(), oldRight_.data(), frames);
  }
  now_->process(left_.data(), right_.data(), frames);
  for (size_t i = 0; i < static_cast<size_t>(frames) && fade_ > 0; ++i, --fade_) {
    const float old = static_cast<float>(fade_) / kFade;
    left_[i] += old * (oldLeft_[i] - left_[i]);
    right_[i] += old * (oldRight_[i] - right_[i]);
  }
  // The two sides are strangers. A part of each in the other gives them the
  // likeness asked for, at the power they have.
  const auto own = [](float c) { return 0.5f * (std::sqrt(1.0f + c) + std::sqrt(1.0f - c)); };
  const auto other = [](float c) { return 0.5f * (std::sqrt(1.0f + c) - std::sqrt(1.0f - c)); };
  const float c = std::clamp(likeness, 0.0f, 1.0f), was = alike_ < 0.0f ? c : alike_;
  alike_ = c;
  const float p = own(was), q = other(was), ps = (own(c) - p) / static_cast<float>(frames), qs = (other(c) - q) / static_cast<float>(frames);
  for (int i = 0; i < frames; ++i) {
    const float l = left_[static_cast<size_t>(i)], r = right_[static_cast<size_t>(i)];
    const float a = p + ps * static_cast<float>(i), b = q + qs * static_cast<float>(i);
    left_[static_cast<size_t>(i)] = a * l + b * r;
    right_[static_cast<size_t>(i)] = b * l + a * r;
  }
}

void Room::play(float* const* out, int channels, int frames) noexcept {
  take();
  if (frames > frames_) return;
  directQuiet_ = gather(&Lane::direct, frames, middle_.data()) ? 0 : directQuiet_ + frames;
  churchQuiet_ = gather(&Lane::church, frames, left_.data()) ? 0 : churchQuiet_ + frames;
  for (Lane& l : lanes_) l.filled = 0;
  // By then neither has anything left of its past.
  const bool direct = directQuiet_ <= widenerFrames_ + frames;
  const bool church = now_ != nullptr && churchQuiet_ <= now_->length() + 6 * PartitionedConvolver::kTail;
  if (!church) fade_ = 0;
  if (!direct && !church) {
    settle(-1);
    return;
  }
  const bool swapped = (bus() & 1) != 0;
  const float likeness = likeness_.load(std::memory_order_relaxed);
  if (church) {
    playChurch(frames, channels == 1 ? 0.0f : likeness);
    const float *l = swapped ? right_.data() : left_.data(), *r = swapped ? left_.data() : right_.data();
    if (channels == 1) {
      for (int i = 0; i < frames; ++i) out[0][i] += 0.7071f * (l[i] + r[i]);
    } else {
      for (int i = 0; i < frames; ++i) out[0][i] += l[i];
      for (int i = 0; i < frames; ++i) out[1][i] += r[i];
    }
  }
  if (!direct) return;
  if (channels == 1) {
    for (int i = 0; i < frames; ++i) out[0][i] += middle_[static_cast<size_t>(i)];
    return;
  }
  std::fill_n(side_.begin(), frames, 0.0f);
  widener_.play(middle_.data(), side_.data(), frames, likeness);
  float *a = out[swapped ? 1 : 0], *b = out[swapped ? 0 : 1];
  for (int i = 0; i < frames; ++i) a[i] += middle_[static_cast<size_t>(i)] + side_[static_cast<size_t>(i)];
  for (int i = 0; i < frames; ++i) b[i] += middle_[static_cast<size_t>(i)] - side_[static_cast<size_t>(i)];
}

}  // namespace mp::synth
