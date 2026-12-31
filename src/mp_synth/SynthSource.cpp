#include "SynthSource.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <thread>
#include <type_traits>

namespace mp::synth {

SynthSource::SynthSource() = default;
SynthSource::~SynthSource() = default;

std::unique_ptr<SynthSource::Table> SynthSource::tableOf(std::vector<VoicedRank>& ranks) {
  auto t = std::make_unique<Table>();
  size_t n = 0;
  for (const auto& r : ranks) n += r.pipes.size();
  t->pipes.reserve(n);
  for (auto& r : ranks) t->pipes.insert(t->pipes.end(), r.pipes.begin(), r.pipes.end());
  return t;
}

void SynthSource::setRanks(std::vector<VoicedRank> ranks) {
  dropAll();
  std::sort(ranks.begin(), ranks.end(), [](const VoicedRank& a, const VoicedRank& b) { return a.firstPipe < b.firstPipe; });
  firstIds_.clear();
  ranks_.clear();
  int32_t at = 0;
  for (const auto& r : ranks) {
    firstIds_.push_back(r.firstPipe);
    ranks_.push_back({r.firstPipe, at, static_cast<int32_t>(r.pipes.size())});
    at += static_cast<int32_t>(r.pipes.size());
  }
  rooms_.clear();
  if (!ranks.empty())
    for (int i = 0; i < kRooms; ++i) rooms_.push_back(std::make_unique<Room>());
  setWidth(width_);
  own_ = tableOf(ranks);
  table_.store(own_.get());
  version_.fetch_add(1);
  allocate();
}

void SynthSource::revoice(std::vector<VoicedRank> ranks) {
  std::sort(ranks.begin(), ranks.end(), [](const VoicedRank& a, const VoicedRank& b) { return a.firstPipe < b.firstPipe; });
  auto next = tableOf(ranks);
  if (own_ == nullptr || next->pipes.size() != own_->pipes.size()) return;
  table_.store(next.get());
  version_.fetch_add(1);
  // A thread that still reads the old table is done within microseconds.
  while (readers_.load() != 0) std::this_thread::yield();
  own_ = std::move(next);
}

int SynthSource::sounding() const {
  if (voices_.empty()) return 0;
  int n = kVoices;
  for (const auto& w : free_) n -= std::popcount(w.load(std::memory_order_relaxed));
  return n;
}

void SynthSource::prepare(double sampleRate, int slots, int maxFrames) {
  rate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  slots_ = std::max(0, slots);
  maxFrames_ = std::max(1, maxFrames);
  allocate();
}

void SynthSource::setReverbSeconds(double seconds) {
  if (seconds == reverbSeconds_ || !(seconds > 0.0)) return;
  reverbSeconds_ = seconds;
  makeRooms();
}

void SynthSource::setWidth(float width) {
  width_ = std::clamp(width, 0.0f, 1.0f);
  // Nothing at all in common leaves little of the sound where it began, and
  // no recording is like that.
  for (auto& r : rooms_) r->setLikeness(1.0f - kWidest * width_);
}

void SynthSource::makeRooms() {
  if (rooms_.empty()) return;
  if (response_.left.empty() || responseSeconds_ != reverbSeconds_ || responseRate_ != rate_) {
    response_ = RoomResponse::make(reverbSeconds_, rate_);
    responseSeconds_ = reverbSeconds_;
    responseRate_ = rate_;
  }
  for (auto& r : rooms_) r->set(response_);
}

// The room of a bus. The first pipe of one takes a room that is silent.
Room* SynthSource::roomOn(int bus) noexcept {
  for (auto& r : rooms_)
    if (r->bus() == bus) return r.get();
  while (settling_.exchange(true, std::memory_order_acquire)) {
  }
  Room* found = nullptr;
  for (auto& r : rooms_)
    if (r->bus() == bus) found = r.get();
  for (auto& r : rooms_)
    if (found == nullptr && r->bus() < 0) {
      found = r.get();
      found->settle(bus);
    }
  settling_.store(false, std::memory_order_release);
  for (auto& r : rooms_)
    if (found == nullptr && r->bus() / kBusesPerPair == bus / kBusesPerPair) found = r.get();
  return found != nullptr || rooms_.empty() ? found : rooms_.front().get();
}

void SynthSource::allocate() {
  if (firstIds_.empty() || slots_ == 0) {
    voices_ = {};
    voiceOf_ = {};
    return;
  }
  wind_.prepare(rate_);
  for (auto& r : rooms_) r->prepare(rate_, maxFrames_);
  makeRooms();
  voiceOf_.assign(static_cast<size_t>(slots_), -1);
  if (voices_.empty()) voices_.resize(static_cast<size_t>(kVoices));
  for (Voice& v : voices_) v.pipe.prepare(rate_, &wind_);
  for (auto& w : free_) w.store(~uint64_t{0});
  lookFrom_ = 0;
}

bool SynthSource::start(int slot, const Pipe& pipe, const PipeLayer&, uint64_t noteId) noexcept {
  if (static_cast<size_t>(slot) >= voiceOf_.size()) return false;
  auto it = std::upper_bound(firstIds_.begin(), firstIds_.end(), pipe.pipeId);
  if (it == firstIds_.begin()) return false;
  const Rank& rank = ranks_[static_cast<size_t>(it - firstIds_.begin()) - 1];
  const Id place = pipe.pipeId - rank.firstId;
  if (place >= rank.count) return false;
  giveBack(slot);
  for (size_t i = 0; i < free_.size(); ++i) {
    const size_t w = (lookFrom_ + i) % free_.size();
    const uint64_t bits = free_[w].load(std::memory_order_acquire);
    if (bits == 0) continue;
    const int bit = std::countr_zero(bits);
    free_[w].fetch_and(~(uint64_t{1} << bit), std::memory_order_relaxed);
    lookFrom_ = w;
    const auto n = static_cast<int32_t>(w * 64 + static_cast<size_t>(bit));
    Voice& v = voices_[static_cast<size_t>(n)];
    v.at = rank.first + place;
    v.seed = static_cast<uint32_t>(noteId * 2654435761ull) ^ (static_cast<uint32_t>(pipe.pipeId) * 40503u);
    v.begun = v.released = v.over = false;
    voiceOf_[static_cast<size_t>(slot)] = n;
    return true;
  }
  return false;
}

void SynthSource::release(int slot, int tailMs) noexcept {
  if (static_cast<size_t>(slot) >= voiceOf_.size() || voiceOf_[static_cast<size_t>(slot)] < 0) return;
  Voice& v = voices_[static_cast<size_t>(voiceOf_[static_cast<size_t>(slot)])];
  v.tail = tailMs > 0 ? static_cast<float>(tailMs) / 1000.0f : 0.0f;
  v.released = true;
  if (v.begun) v.pipe.release(static_cast<double>(v.tail));
}

void SynthSource::giveBack(int slot) noexcept {
  int32_t& n = voiceOf_[static_cast<size_t>(slot)];
  if (n < 0) return;
  Voice& v = voices_[static_cast<size_t>(n)];
  v.pipe.stop();
  free_[static_cast<size_t>(n) / 64].fetch_or(uint64_t{1} << (static_cast<size_t>(n) % 64), std::memory_order_release);
  n = -1;
}

void SynthSource::drop(int slot) noexcept {
  if (static_cast<size_t>(slot) < voiceOf_.size()) giveBack(slot);
}

void SynthSource::dropAll() noexcept {
  for (size_t i = 0; i < voiceOf_.size(); ++i) giveBack(static_cast<int>(i));
  for (auto& r : rooms_) r->reset();
}

void SynthSource::takeFigures(Voice& v) noexcept {
  readers_.fetch_add(1);
  v.version = version_.load();
  const Table* t = table_.load();
  if (t != nullptr && static_cast<size_t>(v.at) < t->pipes.size()) {
    const VoicedPipe& p = t->pipes[static_cast<size_t>(v.at)];
    // The pipe and its room together are as loud whatever the share.
    const float share = std::clamp(p.reverb, 0.0f, 1.0f);
    v.next = {std::sqrt(1.0f - share), std::sqrt(share)};
    if (v.begun) {
      v.pipe.revoice(p.params, p.gain);
    } else {
      v.now = v.next;
      v.pipe.start(p.params, p.gain, v.seed);
    }
  }
  readers_.fetch_sub(1);
}

bool SynthSource::render(int slot, float* sound, int frames, const Block& block) noexcept {
  if (static_cast<size_t>(slot) >= voiceOf_.size() || voiceOf_[static_cast<size_t>(slot)] < 0) return false;
  Voice& v = voices_[static_cast<size_t>(voiceOf_[static_cast<size_t>(slot)])];
  if (!v.begun || v.version != version_.load(std::memory_order_relaxed)) {
    takeFigures(v);
    if (!v.begun && v.released) v.pipe.release(static_cast<double>(v.tail));
    v.begun = true;
  }
  alignas(32) float made[PipeVoice::kBlock];
  for (int done = 0; !v.over && done < frames;) {
    const int n = std::min(PipeVoice::kBlock, frames - done);
    v.pipe.setPitch(block.pitch + block.pitchGrow * (done + 0.5 * n));
    v.over = !v.pipe.render(made, n);
    if (block.swings) {
      for (int i = 0; i < n; ++i) sound[done + i] += made[i] * block.levelAt(done + i);
    } else {
      for (int i = 0; i < n; ++i) sound[done + i] += made[i] * block.level;
    }
    done += n;
  }
  return !v.over;
}

void SynthSource::place(int slot, const float* sound, float* const* out, int channels, int frames, int at, int bus) noexcept {
  if (static_cast<size_t>(slot) >= voiceOf_.size() || voiceOf_[static_cast<size_t>(slot)] < 0) return;
  Voice& v = voices_[static_cast<size_t>(voiceOf_[static_cast<size_t>(slot)])];
  // Adds the pipe at a gain on its way from one to another.
  const auto add = [&](auto* to, float from, float into) {
    using Sample = std::remove_reference_t<decltype(*to)>;
    if (from == into) {
      for (int i = 0; i < frames; ++i) to[i] += static_cast<Sample>(from * sound[i]);
      return;
    }
    const float step = (into - from) / static_cast<float>(frames);
    for (int i = 0; i < frames; ++i) to[i] += static_cast<Sample>((from + step * static_cast<float>(i)) * sound[i]);
  };
  Room* const room = roomOn(bus);
  Room::Lane* const lane = room != nullptr ? room->open(at + frames) : nullptr;
  if (lane != nullptr && room->bus() == bus) {
    add(lane->direct.data() + at, v.now.direct * Room::kOne, v.next.direct * Room::kOne);
  } else {
    for (int c = 0; c < std::min(channels, 2); ++c) add(out[c], v.now.direct, v.next.direct);
  }
  if (lane != nullptr && (v.now.church > 0.0f || v.next.church > 0.0f))
    add(lane->church.data() + at, v.now.church * Room::kOne, v.next.church * Room::kOne);
  Room::close(lane);
  v.now = v.next;
  if (v.over) giveBack(slot);
}

}  // namespace mp::synth
