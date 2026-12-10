#include "VoiceEngine.h"
#include "AtomicWait.h"
#include "ReleaseAlign.h"
#include "TouchPages.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>  // _mm_pause

#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <time.h>
#endif

namespace mp {

bool ZeroPages::assign(size_t bytes) {
  clear();
  if (bytes == 0) return true;
#if defined(_WIN32)
  void* p = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  if (p == nullptr) return false;
#else
  void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED) return false;
#endif
  data_ = static_cast<unsigned char*>(p);
  size_ = bytes;
  return true;
}

void ZeroPages::clear() {
  if (data_ == nullptr) return;
#if defined(_WIN32)
  VirtualFree(data_, 0, MEM_RELEASE);
#else
  munmap(data_, size_);
#endif
  data_ = nullptr;
  size_ = 0;
}

}  // namespace mp

namespace mp {
namespace {
// Experiment switches of perf/memory-wait, read once.
int xEnv(const char* name, int fallback) {
  const char* e = std::getenv(name);
  return e != nullptr && *e != 0 ? std::atoi(e) : fallback;
}
// Frames a release tail takes back to its recorded pitch; 0 keeps its wind.
int xTailRest() {
  static const int frames = xEnv("MP_X_TAIL_REST", 0);
  return frames;
}
thread_local uint64_t simdFramesHere = 0;
inline void scanPrefetch(const char* p) {
#if defined(_M_X64) || defined(__x86_64__)
  _mm_prefetch(p, _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
  __builtin_prefetch(p, 0, 3);
#else
  (void)p;
#endif
}
// MP_X_TIMES=1: where renderBuses spends a block of MP_X_TIMES_MIN voices or
// more (8000), printed when the program ends.
struct XTimes {
  int64_t scan = 0, par = 0, sum = 0, end = 0, blocks = 0, voices = 0, busy = 0;
  ~XTimes() {
    if (blocks > 0)
      std::fprintf(stderr, "xtimes: blocks %lld voices %.0f scan %.0f us parallel %.0f us sum %.0f us end %.0f us busy(all threads) %.0f us\n",
                   static_cast<long long>(blocks), static_cast<double>(voices) / blocks, scan * 1e-3 / blocks,
                   par * 1e-3 / blocks, sum * 1e-3 / blocks, end * 1e-3 / blocks, busy * 1e-3 / blocks);
  }
};
XTimes xTimes;
std::atomic<int64_t> xBusyNs{0};  // time inside renderList, every thread, since the last block took it
inline int64_t xNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

namespace {

// Hermite (Catmull-Rom) interpolation. Organ pipes are held tones with strong
// partials well above the fundamental, and linear interpolation audibly dulls
// them once a rank is transposed by temperament; four-point Hermite costs a
// handful of flops per sample and keeps the reed edge.
inline float hermite(float xm1, float x0, float x1, float x2, float t) {
  const float c = (x1 - xm1) * 0.5f;
  const float v = x0 - x1;
  const float w = c + v;
  const float a = w + v + (x2 - x0) * 0.5f;
  const float b = w + a;
  return ((((a * t) - b) * t + c) * t + x0);
}

// Reading is parameterised on the storage type rather than branching per
// sample: the inner loop runs ~25 million times a second, and a resident
// format test inside it would cost more than the format saves.
//
// Both readers return RAW storage counts. For Int16 the scale is folded into
// the voice gain once per frame instead, which is exact — interpolation is
// linear in its inputs, so scaling the result equals scaling every tap.
template <typename T>
const T* storageOf(const SampleBuffer& buf);
template <>
inline const float* storageOf<float>(const SampleBuffer& buf) {
  return buf.frames.data();
}
template <>
inline const int16_t* storageOf<int16_t>(const SampleBuffer& buf) {
  return buf.pcm16.data();
}
template <>
inline const Pcm24* storageOf<Pcm24>(const SampleBuffer& buf) {
  return buf.pcm24.data();
}
template <>
inline const Pcm20* storageOf<Pcm20>(const SampleBuffer& buf) {
  return buf.pcm20.data();
}

inline float storageScale(const SampleBuffer& buf) {
  return buf.compact() ? buf.pcmScale : 1.0f;
}

template <typename T>
inline float rawSample(const SampleBuffer& buf, int64_t frame, int channel) {
  if (frame < 0 || frame >= buf.numFrames) return 0.0f;
  const int ch = channel < buf.numChannels ? channel : buf.numChannels - 1;
  return static_cast<float>(
      storageOf<T>(buf)[static_cast<size_t>(frame * buf.numChannels + ch)]);
}

// How much of the loop's own frame sounds with `left` of its fade to go, from
// 1 down to 0: an S-curve, within a percent of GrandOrgue's raised cosine.
inline float loopFadeOwn(float left) { return left * left * (3.0f - 2.0f * left); }

// A held voice that has just wrapped to `cursor` picks the loop it plays next
// from the file's loops (#824), as GrandOrgue's PickEndSegment does: a random
// one among those whose end, and the fade before it, still lie ahead. The
// voice keeps the loop it has when none does.
void pickNextLoop(Voice& v) {
  const auto wrapped = static_cast<int64_t>(v.cursor);
  v.loopRandom = v.loopRandom * 1664525u + 1013904223u;
  const uint32_t first = (v.loopRandom >> 8) % v.loopSetSize;
  for (uint32_t i = 0; i < v.loopSetSize; ++i) {
    const SampleBuffer::LoopSpan& l = v.loopSet[(first + i) % v.loopSetSize];
    const int64_t fade =
        std::max<int64_t>(0, std::min({v.loopFadeWanted, l.start - 1, l.end - l.start - 1}));
    if (l.end - std::max<int64_t>(3, fade) <= wrapped + 1) continue;
    v.loopStart = l.start;
    v.loopEnd = l.end;
    v.loopFade = fade;
    return;
  }
}

// Twenty-bit samples are packed: they are not an array of values, so they
// are read through the decoder and never indexed as one.
template <>
inline float rawSample<Pcm20>(const SampleBuffer& buf, int64_t frame, int channel) {
  if (frame < 0 || frame >= buf.numFrames) return 0.0f;
  const int ch = channel < buf.numChannels ? channel : buf.numChannels - 1;
  const auto i = static_cast<size_t>(frame * buf.numChannels + ch);
  return static_cast<float>(pcm20At(storageOf<Pcm20>(buf), i));
}

template <typename T>
inline float readInterpolated(const SampleBuffer& buf, double pos, int channel) {
  const auto i = static_cast<int64_t>(pos);
  const auto t = static_cast<float>(pos - static_cast<double>(i));
  return hermite(rawSample<T>(buf, i - 1, channel), rawSample<T>(buf, i, channel),
                 rawSample<T>(buf, i + 1, channel),
                 rawSample<T>(buf, i + 2, channel), t);
}

// How long a rank with no release sample takes to fade, in frames. Short
// enough not to smear the room tail, long enough that cutting a voice never
// clicks. Applies ONLY when no release sample matched: a real tail plays to
// its end, and fading it here is what ate every reverb tail in the program.
constexpr double kReleaseFadeSeconds = 0.12;
// How much of a real tail's end is faded, so a file cut dead at its last
// frame still never clicks.
constexpr int64_t kReleaseEndFadeFrames = 256;

// The shortest straight run worth handing to the vector code: below this the
// setup costs more than the frames save.
constexpr int kMinSimdRun = 8;

// The smallest change in a voice's level from one block to the next that is
// ramped across the block, as a fraction of the level. A smaller step is
// 74 dB under the note, below hearing, and leaves the voice on its straight
// runs.
constexpr float kLevelRampThreshold = 2.0e-4f;

// A release crossfade is run through the vector code this many frames at a
// time, into scratch of this many channels on the stack.
constexpr int kXfadeChunk = 256;
constexpr int kXfadeChannels = 2;
// A run under a moving tremulant is worked out this many frames at a time.
constexpr int kTremChunk = 256;

// A coded sample's window is made to hold the frame behind the cursor and
// this many after it: room for a straight run to start, and when that runs
// past the window's end, the window moves on to the next block.
constexpr int64_t kHoldAhead = kWindowMargin - 2;
// Render threads with a decoding scratch of their own: the audio thread and
// its workers. The list has this many places from prepare() on, filled as
// workers are made, so making them never moves a scratch in use.
constexpr size_t kMaxDecodeThreads = 64;

// A raw count from a buffer of any storage, for the one read that may meet a
// buffer of another storage than the voice's own: the attack under a
// release crossfade.
inline float rawAny(const SampleBuffer& buf, int64_t frame, int channel) {
  if (frame < 0 || frame >= buf.numFrames) return 0.0f;
  const int ch = channel < buf.numChannels ? channel : buf.numChannels - 1;
  const auto i = static_cast<size_t>(frame * buf.numChannels + ch);
  if (!buf.pcm20.empty()) return static_cast<float>(pcm20At(buf.pcm20.data(), i));
  if (!buf.pcm24.empty()) return static_cast<float>(buf.pcm24[i]);
  if (!buf.pcm16.empty()) return static_cast<float>(buf.pcm16[i]);
  return buf.frames[i];
}

} // namespace

void VoiceEngine::prepare(double sampleRate, int maxVoices, int numChannels,
                          int maxBlockFrames) {
  stopWorkers(); // pool sizes depend on everything below
  isa_ = simdWanted_ ? simd::detect() : simd::Isa::None;
  simdFrames_.store(0, std::memory_order_relaxed);
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  windTiltCoef_ = static_cast<float>(1.0 - std::exp(-2.0 * 3.141592653589793 * 1500.0 / sampleRate_));
  numChannels_ = numChannels > 0 ? numChannels : 2;
  maxFrames_ = maxBlockFrames > 0 ? maxBlockFrames : 2048;
  voices_.assign(static_cast<size_t>(std::max(1, maxVoices)), Voice{});
  speaking_.assign(voices_.size(), SpeakingPipe{});
  {
    size_t buckets = 64;
    while (buckets < voices_.size() * 2) buckets *= 2;
    speakingHead_.assign(buckets, -1);
    speakingNext_.assign(voices_.size(), -1);
    speakingPrev_.assign(voices_.size(), -1);
  }
  heldSlots_.clear();
  heldSlots_.reserve(voices_.size());
  heldAt_.assign(voices_.size(), -1);
  heldPipeHead_.assign(speakingHead_.size(), -1);
  heldPipeNext_.assign(voices_.size(), -1);
  heldPipePrev_.assign(voices_.size(), -1);
  heldPipe_.assign(voices_.size(), 0);
  heldKey_.assign(voices_.size(), kHeldByAny);
  heldPipeScratch_.clear();
  heldPipeScratch_.reserve(voices_.size());
  releasedQueue_.clear();
  releasedQueue_.reserve(voices_.size() * 2);
  releasedHead_ = 0;
  releasedTag_.assign(voices_.size(), 0);
  // Pipes held at once with an independent release: a key noise per key and
  // a few stop actions. Past this, a release is not sounded.
  heldReleases_.assign(std::min<size_t>(voices_.size(), 512), HeldRelease{});
  heldReleaseCount_ = 0;
  // The setup a voice's first render finishes: a slot's start and release.
  pendingStart_.assign(voices_.size(), PendingStart{});
  pendingRelease_.assign(voices_.size(), NoteRelease{});
  pendingChosen_.assign(voices_.size(), -1);
  lateCrossfades_.store(0, std::memory_order_relaxed);
  jobList_.clear();
  jobList_.reserve(voices_.size());
  for (auto& list : busLists_) {
    list.clear();
    list.reserve(voices_.size());
  }
  stealList_.clear();
  stealList_.reserve(voices_.size());
  stealStage_ = 0;
  freeHint_ = 0;
  liveCount_ = 0;
  scanEnd_ = 0;
  blockCounter_ = 0;
  // Room for every pipe a pool can sound, so a release on the audio thread
  // never makes the table grow.
  pipeClosedAt_.assign(kClosedPlaces, PipeClosed{});
  stats_ = EngineStats{};

  // One ring per voice, allocated here and never again: the audio thread must
  // not allocate, and a voice can start streaming at any note-off. Only when
  // something can stream: an organ loaded whole never reads a ring, and the
  // rings were most of the pool's memory.
  stopStreamer();
  const auto ringFrames =
      static_cast<size_t>(std::max(1.0, streamSeconds_ * sampleRate_));
  streams_.clear();
  streams_.reserve(voices_.size());
  for (size_t i = 0; i < voices_.size(); ++i) {
    auto st = std::make_unique<VoiceStream>();
    // Stereo worst case; a mono sample simply uses half of it.
    if (streamRings_) st->ring.assign(ringFrames * 2, 0.0f);
    streams_.push_back(std::move(st));
  }
  underruns_.store(0, std::memory_order_relaxed);
  streaming_.store(0, std::memory_order_relaxed);
  streamReads_.store(0, std::memory_order_relaxed);
  streamSamples_.store(0, std::memory_order_relaxed);
  streamPeak_.store(0, std::memory_order_relaxed);
  queueNow_.store(0, std::memory_order_relaxed);
  queuePeak_.store(0, std::memory_order_relaxed);
  lastUnderrunMs_.store(-1.0, std::memory_order_relaxed);
  preparedMs_.store(steadyMs(), std::memory_order_relaxed);
  readMicros_.reset();

  // Two windows a voice for samples held coded, and the audio thread's
  // scratch; the workers' scratch comes with the workers.
  windows_.clear();
  windowBytes_.clear();
  decodeScratch_.clear();
  blockCache_.reset(0, 0);
  blockCache_.onWantArg = this;
  blockCache_.onWant = [](void* self) {
    auto* e = static_cast<VoiceEngine*>(self);
    e->streamKick_.store(true, std::memory_order_release);
    e->streamCv_.notify_one();
    if (!e->aheadThreads_.empty()) e->aheadCv_.notify_all();
  };
  if (codedWindows_) {
    windowBytes_.assign(voices_.size() * 2 * kWindowBytes);
    laneCarry_.assign(voices_.size(), LaneCarry{});
    laneCarryValues_.assign(voices_.size() * kLaneCarryFloats, 0.0f);
    windows_.assign(windowBytes_.data() != nullptr ? voices_.size() * 2 : 0, DecodedWindow{});
    for (size_t w = 0; w < windows_.size(); ++w)
      windows_[w].own = windows_[w].data = windowBytes_.data() + w * kWindowBytes;
    const size_t fixed = fixedBlockCacheBytes();
    blockCache_.reset(fixed != 0 ? fixed : kBlockCacheStartBytes,
                      fixed != 0 ? fixed : std::max(kBlockCacheStartBytes, blockCacheCeiling_));
    decodeScratch_.resize(kMaxDecodeThreads);
    makeDecodeScratch(1);
  }
  // The voicing shelves: figures and state for every voice, and the audio
  // thread's buffer; the workers' come with the workers.
  shelfFigures_.assign(voices_.size(), ShelfFigures{});
  shelfState_.assign(voices_.size() * static_cast<size_t>(numChannels_) * kShelfStates, 0.0f);
  shelfScratch_.clear();
  shelfScratch_.resize(kMaxDecodeThreads);
  makeShelfScratch(1);
  // Every buffer above that only reserved memory or took zero pages from the
  // system is written once here, so the audio thread's first use of it is no
  // page fault.
  touchReserved(heldSlots_);
  touchReserved(heldPipeScratch_);
  touchReserved(releasedQueue_);
  touchReserved(jobList_);
  for (auto& list : busLists_) touchReserved(list);
  touchReserved(stealList_);
  // The windows of the first slots only: the pool fills from slot 0 up, and
  // the rest stay lazy pages that cost nothing until a voice uses them.
  touchPages(windowBytes_.data(), std::min<size_t>(windowBytes_.size(), size_t{512} * 2 * kWindowBytes));

  tiltScratch_.clear();
  tiltScratch_.resize(kMaxDecodeThreads);
  makeTiltScratch(1);
  tiltState_.fill(0.0f);
  tiltSeen_.fill(0);
  tiltMode_ = TiltMode::Off;
  startStreamer();
}

size_t VoiceEngine::fixedBlockCacheBytes() {
  const char* e = std::getenv("MP_BLOCK_CACHE_MB");
  if (e == nullptr || *e == '\0') return 0;
  return static_cast<size_t>(std::strtoull(e, nullptr, 10)) << 20;
}

void VoiceEngine::makeDecodeScratch(size_t threads) {
  if (windows_.empty()) return;
  threads = std::min(threads, decodeScratch_.size());
  for (size_t t = 0; t < threads; ++t)
    if (decodeScratch_[t] == nullptr) {
      decodeScratch_[t] = std::make_unique<DecodeScratch>();
      decodeScratch_[t]->cache = &blockCache_;
    }
}

void VoiceEngine::makeShelfScratch(size_t threads) {
  threads = std::min(threads, shelfScratch_.size());
  const size_t floats = static_cast<size_t>(numChannels_) * kShelfChunk;
  for (size_t t = 0; t < threads; ++t)
    if (shelfScratch_[t] == nullptr) shelfScratch_[t] = std::make_unique<std::vector<float>>(floats, 0.0f);
}

void VoiceEngine::makeTiltScratch(size_t threads) {
  threads = std::min(threads, tiltScratch_.size());
  const size_t floats = static_cast<size_t>(kTiltGroups) * 4 * static_cast<size_t>(maxFrames_);
  for (size_t t = 0; t < threads; ++t)
    if (tiltScratch_[t] == nullptr) {
      tiltScratch_[t] = std::make_unique<TiltScratch>();
      tiltScratch_[t]->planes.assign(floats, 0.0f);
    }
}

void VoiceEngine::beginTilt(TiltMode mode, int stride, int numFrames, int buses) {
  const bool on = chestTilt_ && windBrightness_ > 0.0f && windMods_ != nullptr && stride > 0 &&
                  numFrames <= maxFrames_ && !tiltScratch_.empty() && tiltScratch_[0] != nullptr;
  tiltMode_ = on ? mode : TiltMode::Off;
  tiltStride_ = stride;
  tiltFrames_ = numFrames;
  tiltBuses_ = buses;
}

int VoiceEngine::tiltGroupFor(const Voice& v, int thread, int framesNeeded) {
  if (tiltMode_ == TiltMode::Off || thread < 0 || static_cast<size_t>(thread) >= tiltScratch_.size() ||
      tiltScratch_[static_cast<size_t>(thread)] == nullptr || framesNeeded > tiltFrames_ || v.busIndex < 0 ||
      v.busIndex >= tiltStride_)
    return -1;
  // Each mix pair's buses are groups of their own in every mode, so a pair's
  // filter memory is never another pair's, even when render() or a flat
  // renderBuses() takes the pairs one after the other in the same block.
  if (v.mixBus < 0) return -1;
  const int g = v.busIndex + v.mixBus * tiltStride_;
  if (g >= kTiltGroups || (tiltMode_ == TiltMode::Paired && g >= tiltBuses_)) return -1;
  TiltScratch& ts = *tiltScratch_[static_cast<size_t>(thread)];
  if (ts.touched[static_cast<size_t>(g)] == 0) {
    ts.touched[static_cast<size_t>(g)] = 1;
    for (int s = 0; s < 2; ++s)
      for (int c = 0; c < 2; ++c) {
        float* p = tiltPlane(thread, g, s, c);
        std::fill(p, p + tiltFrames_, 0.0f);
      }
  }
  return g;
}

void VoiceEngine::flushTilt(float* const* out, float* const* const* busOut, int numBuses, int numChannels,
                            int numFrames) {
  if (tiltMode_ == TiltMode::Off) return;
  const int channels = std::min(numChannels, 2);
  const float a = windTiltCoef_;
  for (int g = 0; g < kTiltGroups; ++g) {
    // The threads' planes added in thread order into the first that holds
    // any, so the sum is the same whichever thread rendered which voice.
    int first = -1;
    for (size_t t = 0; t < tiltScratch_.size(); ++t) {
      if (tiltScratch_[t] == nullptr || tiltScratch_[t]->touched[static_cast<size_t>(g)] == 0) continue;
      tiltScratch_[t]->touched[static_cast<size_t>(g)] = 0;
      if (first < 0) {
        first = static_cast<int>(t);
        continue;
      }
      for (int s = 0; s < 2; ++s)
        for (int c = 0; c < channels; ++c) {
          float* dst = tiltPlane(first, g, s, c);
          const float* src = tiltPlane(static_cast<int>(t), g, s, c);
          for (int i = 0; i < numFrames; ++i) dst[i] += src[i];
        }
    }
    if (first < 0) continue;
    float* const* dest = out;
    if (tiltMode_ != TiltMode::Single) {
      // Flat: one pair's buses, each pair's group into its bus.
      const int bus = tiltMode_ == TiltMode::Flat ? g % tiltStride_ : g;
      if (busOut == nullptr || bus >= numBuses) continue;
      dest = busOut[bus];
    }
    if (dest == nullptr) continue;
    // A group silent for a block starts again from a silent filter: its
    // pipes are gone, and what the old state held decays within a few
    // samples anyway.
    if (blockCounter_ > tiltSeen_[static_cast<size_t>(g)] + 1)
      for (int k = 0; k < 4; ++k) tiltState_[static_cast<size_t>(g * 4 + k)] = 0.0f;
    tiltSeen_[static_cast<size_t>(g)] = blockCounter_;
    for (int c = 0; c < channels; ++c) {
      const float* cs = tiltPlane(first, g, 0, c);
      const float* ds = tiltPlane(first, g, 1, c);
      float* y = dest[c];
      float lpC = tiltState_[static_cast<size_t>(g * 4 + c)];
      // The slope stream starts each block from silence, as the slopes are new.
      float lpD = 0.0f;
      for (int i = 0; i < numFrames; ++i) {
        lpC += a * (cs[i] - lpC);
        lpD += a * (ds[i] - lpD);
        y[i] += (cs[i] - lpC) + static_cast<float>(i + 1) * (ds[i] - lpD);
      }
      // The next block's ramps start where these ended: what the start stream
      // holds moves on by the block's length of slope.
      lpC += static_cast<float>(numFrames) * lpD;
      tiltState_[static_cast<size_t>(g * 4 + c)] = std::fabs(lpC) < 1.0e-20f ? 0.0f : lpC;
    }
  }
  tiltMode_ = TiltMode::Off;
}

namespace {
// A high shelf (#815), as the audio EQ cookbook gives it: the boost above the
// transition frequency, half of it at that frequency. The definition states the
// transition's width as a percentage of the frequency; 100 % and wider take
// the cookbook's slope in proportion, 1 at 100 %, the steepest without a bump.
void shelfFigures(double sampleRate, double kHz, double widthPct, double db, float out[5]) {
  constexpr double kPi = 3.141592653589793;
  const double f0 = std::clamp(kHz * 1000.0, 20.0, 0.45 * sampleRate);
  const double slope = std::clamp(widthPct > 0.0 ? 100.0 / widthPct : 1.0, 0.05, 1.0);
  const double a = std::pow(10.0, db / 40.0);
  const double w0 = 2.0 * kPi * f0 / sampleRate;
  const double cw = std::cos(w0);
  const double alpha = std::sin(w0) / 2.0 * std::sqrt((a + 1.0 / a) * (1.0 / slope - 1.0) + 2.0);
  const double ra = 2.0 * std::sqrt(a) * alpha;
  const double b0 = a * ((a + 1.0) + (a - 1.0) * cw + ra);
  const double b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cw);
  const double b2 = a * ((a + 1.0) + (a - 1.0) * cw - ra);
  const double a0 = (a + 1.0) - (a - 1.0) * cw + ra;
  const double a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cw);
  const double a2 = (a + 1.0) - (a - 1.0) * cw - ra;
  out[0] = static_cast<float>(b0 / a0);
  out[1] = static_cast<float>(b1 / a0);
  out[2] = static_cast<float>(b2 / a0);
  out[3] = static_cast<float>(a1 / a0);
  out[4] = static_cast<float>(a2 / a0);
}
// The player's shelves for a pipe (#1188), the same as a rank's (RankEq.h):
// the cookbook's shelf with a slope of 1, a low one or a high one.
void playerShelfFigures(double sampleRate, bool high, double hz, double db, float out[5]) {
  constexpr double kPi = 3.141592653589793;
  const double A = std::pow(10.0, db / 40.0);
  const double w0 = 2.0 * kPi * std::min(hz, 0.45 * sampleRate) / sampleRate;
  const double cw = std::cos(w0);
  const double k = 2.0 * std::sqrt(A) * (std::sin(w0) / 2.0 * std::sqrt(2.0));
  double b0, b1, b2, a0, a1, a2;
  if (high) {
    b0 = A * ((A + 1) + (A - 1) * cw + k);
    b1 = -2 * A * ((A - 1) + (A + 1) * cw);
    b2 = A * ((A + 1) + (A - 1) * cw - k);
    a0 = (A + 1) - (A - 1) * cw + k;
    a1 = 2 * ((A - 1) - (A + 1) * cw);
    a2 = (A + 1) - (A - 1) * cw - k;
  } else {
    b0 = A * ((A + 1) - (A - 1) * cw + k);
    b1 = 2 * A * ((A - 1) - (A + 1) * cw);
    b2 = A * ((A + 1) - (A - 1) * cw - k);
    a0 = (A + 1) + (A - 1) * cw + k;
    a1 = -2 * ((A - 1) + (A + 1) * cw);
    a2 = (A + 1) + (A - 1) * cw - k;
  }
  out[0] = static_cast<float>(b0 / a0);
  out[1] = static_cast<float>(b1 / a0);
  out[2] = static_cast<float>(b2 / a0);
  out[3] = static_cast<float>(a1 / a0);
  out[4] = static_cast<float>(a2 / a0);
}
} // namespace

void VoiceEngine::armShelf(Voice& v, size_t index) {
  v.shelf = false;
  if (v.layer == nullptr || index >= shelfFigures_.size()) return;
  ShelfFigures fig;
  float f[5];
  if (v.layer->voicingShelfDb != 0.0) {
    shelfFigures(sampleRate_, v.layer->voicingShelfKHz, v.layer->voicingShelfWidthPct,
                 v.layer->voicingShelfDb, f);
    fig.section[fig.count++] = ShelfSection{f[0], f[1], f[2], f[3], f[4]};
  }
  // The third and upper harmonics (#809): a shelf at the geometric middle of
  // the second and third harmonic of the pipe's pitch, half its level there,
  // most of it from the third harmonic up. A pipe whose third harmonic lies
  // above the audible band has nothing to adjust.
  const double pitch = v.harmonicHz;
  if (v.layer->harmonicLevelDb != 0.0 && pitch > 0.0 && 3.0 * pitch < 0.45 * sampleRate_) {
    shelfFigures(sampleRate_, pitch * std::sqrt(6.0) / 1000.0, 100.0, v.layer->harmonicLevelDb, f);
    fig.section[fig.count++] = ShelfSection{f[0], f[1], f[2], f[3], f[4]};
  }
  // The player's own for this pipe, at a rank's frequencies.
  if (v.pipeBassDb != 0.0f) {
    playerShelfFigures(sampleRate_, false, kPipeBassHz, v.pipeBassDb, f);
    fig.section[fig.count++] = ShelfSection{f[0], f[1], f[2], f[3], f[4]};
  }
  if (v.pipeBrightDb != 0.0f) {
    playerShelfFigures(sampleRate_, true, kPipeBrightHz, v.pipeBrightDb, f);
    fig.section[fig.count++] = ShelfSection{f[0], f[1], f[2], f[3], f[4]};
  }
  if (fig.count == 0) return;
  v.shelf = true;
  shelfFigures_[index] = fig;
  float* z = shelfState_.data() + index * static_cast<size_t>(numChannels_) * kShelfStates;
  std::fill(z, z + static_cast<size_t>(numChannels_) * kShelfStates, 0.0f);
}

uint64_t VoiceEngine::blocksDecoded() const {
  uint64_t n = 0;
  for (const auto& s : decodeScratch_)
    if (s != nullptr) n += s->decodes.load(std::memory_order_relaxed);
  // And what the streamer thread decoded ahead of the voices.
  return n + aheadScratch_.decodes.load(std::memory_order_relaxed);
}

void VoiceEngine::setStreamSeconds(double seconds) {
  // Takes effect at the next prepare(), because the rings are sized there and
  // resizing them under a sounding voice is not something to do at all.
  streamSeconds_ = std::clamp(seconds, 0.1, 30.0);
}

void VoiceEngine::startStreamer() {
  {
    std::lock_guard<std::mutex> lock(streamMutex_);
    streamQuit_ = false;
  }
  // A read that throws -- a drive pulled out mid-note, memory refused --
  // costs that pass, never the program: an exception leaving this thread
  // would end it. The loop starts again after a pause, and a voice whose
  // file is gone runs out of its ring and falls silent.
  streamer_ = std::thread([this] {
    for (;;) {
      try {
        streamerLoop();
        return;
      } catch (...) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
    }
  });
  // Experiment: the threads that decode ahead beside the streamer. Each asks
  // the queue again a millisecond after it found it empty.
  const int more = std::clamp(xEnv("MP_X_AHEAD_THREADS", 0), 0, 16);
  {
    std::lock_guard<std::mutex> lock(aheadMutex_);
    aheadQuit_ = false;
  }
  aheadScratches_.resize(static_cast<size_t>(more));
  for (int t = 0; t < more; ++t) {
    if (aheadScratches_[static_cast<size_t>(t)] == nullptr)
      aheadScratches_[static_cast<size_t>(t)] = std::make_unique<DecodeScratch>();
    aheadThreads_.emplace_back([this, t] {
      DecodeScratch& sc = *aheadScratches_[static_cast<size_t>(t)];
      for (;;) {
        size_t done = 0;
        try {
          done = blockCache_.decodeAhead(sc);
        } catch (...) {
        }
        std::unique_lock<std::mutex> lock(aheadMutex_);
        if (aheadQuit_) return;
        if (done == 0)
          aheadCv_.wait_for(lock, std::chrono::milliseconds(1), [this] { return aheadQuit_ || blockCache_.wanted(); });
        if (aheadQuit_) return;
      }
    });
  }
}

void VoiceEngine::stopStreamer() {
  // MP_X_TIMES=1: what the coded samples cost, as the engine stops.
  if (xEnv("MP_X_TIMES", 0) != 0) {
    uint64_t render = 0;
    for (const auto& s : decodeScratch_)
      if (s != nullptr) render += s->decodes.load(std::memory_order_relaxed);
    const uint64_t ahead = aheadScratch_.decodes.load(std::memory_order_relaxed);
    uint64_t byGroup = 0;
    for (const auto& s : decodeScratch_)
      if (s != nullptr) byGroup += s->groupDecodes.load(std::memory_order_relaxed);
    if (byGroup != 0) std::fprintf(stderr, "xcoded: windows moved on by groups %llu times\n", static_cast<unsigned long long>(byGroup));
    if (render + ahead != 0)
      std::fprintf(stderr, "xcoded: blocks decoded by render threads %llu, ahead %llu; cache blocks %llu, hits %llu, fills %llu, refaults %llu\n",
                   static_cast<unsigned long long>(render), static_cast<unsigned long long>(ahead),
                   static_cast<unsigned long long>(blockCache_.blockCount()),
                   static_cast<unsigned long long>(blockCache_.hits()), static_cast<unsigned long long>(blockCache_.fills()),
                   static_cast<unsigned long long>(blockCache_.refaults()));
  }
  {
    std::lock_guard<std::mutex> lock(streamMutex_);
    streamQuit_ = true;
  }
  streamCv_.notify_all();
  if (streamer_.joinable()) streamer_.join();
  {
    std::lock_guard<std::mutex> lock(aheadMutex_);
    aheadQuit_ = true;
  }
  aheadCv_.notify_all();
  for (std::thread& t : aheadThreads_)
    if (t.joinable()) t.join();
  aheadThreads_.clear();
}

int64_t VoiceEngine::bytesPerVoice(double sampleRate, double streamSeconds, bool rings,
                                   bool codedWindows) {
  const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
  const auto ringFrames = static_cast<int64_t>(std::max(1.0, streamSeconds * rate));
  // The voice, its stream record, and its places in the render and steal
  // lists; the ring, stereo, when there is one; its two windows, when samples
  // are held coded.
  return static_cast<int64_t>(sizeof(Voice) + sizeof(VoiceStream) + 2 * sizeof(uint32_t) +
                              sizeof(PendingStart) + sizeof(NoteRelease) + sizeof(int32_t)) +
         (rings ? ringFrames * 2 * static_cast<int64_t>(sizeof(float)) : 0) +
         (codedWindows ? static_cast<int64_t>(2 * (kWindowBytes + sizeof(DecodedWindow))) : 0);
}

int64_t VoiceEngine::poolBytes(int voices, double sampleRate, double streamSeconds, bool rings,
                              bool codedWindows) {
  const int64_t n = std::max(0, voices);
  const int64_t windowed = codedWindows ? std::min<int64_t>(n, kWindowedVoicesCounted) : 0;
  return n * bytesPerVoice(sampleRate, streamSeconds, rings, false) +
         windowed * (bytesPerVoice(sampleRate, streamSeconds, false, true) -
                     bytesPerVoice(sampleRate, streamSeconds, false, false));
}

void VoiceEngine::armStream(size_t voiceIndex, const SampleBuffer& buf,
                            int64_t fromFrame) {
  if (voiceIndex >= streams_.size()) return;
  VoiceStream& st = *streams_[voiceIndex];
  // A pool prepared without rings has nowhere to put a tail: the voice plays
  // what is resident and goes quiet at its end.
  if (st.ring.empty()) return;
  // Disarm, then a new generation, and only then change the slot. A fill
  // still in flight for the previous voice fails to publish. A streamer that
  // reads the new generation also reads the slot disarmed until it is armed
  // again, whole.
  // A slot taken over while its last voice was still streaming was counted
  // twice, and the count is what lets the streamer sleep.
  if (st.armed.exchange(false, std::memory_order_acq_rel))
    streaming_.fetch_sub(1, std::memory_order_relaxed);
  st.nextGeneration();
  st.readFrom.store(0, std::memory_order_release);
  st.starved.store(false, std::memory_order_relaxed);
  st.base = fromFrame;
  st.channels = buf.numChannels;
  st.tail = buf.tail;
  st.armed.store(true, std::memory_order_release);
  {
    const int64_t now = streaming_.fetch_add(1, std::memory_order_relaxed) + 1;
    int64_t peak = streamPeak_.load(std::memory_order_relaxed);
    while (now > peak && !streamPeak_.compare_exchange_weak(peak, now, std::memory_order_relaxed)) {}
  }
  streamKick_.store(true, std::memory_order_release);
  streamCv_.notify_one();
}

void VoiceEngine::disarmStream(size_t voiceIndex) {
  if (voiceIndex >= streams_.size()) return;
  VoiceStream& st = *streams_[voiceIndex];
  if (!st.armed.exchange(false, std::memory_order_acq_rel)) return;
  st.nextGeneration();
  streaming_.fetch_sub(1, std::memory_order_relaxed);
}

float VoiceEngine::streamedSample(size_t voiceIndex, const SampleBuffer& buf,
                                  int64_t frame, int channel) const {
  if (voiceIndex >= streams_.size()) return 0.0f;
  const VoiceStream& st = *streams_[voiceIndex];
  if (!st.armed.load(std::memory_order_acquire)) return 0.0f;
  const int64_t offset = frame - st.base;
  if (offset < 0) return 0.0f;
  // Past the end of the file: the interpolation's last taps reach beyond the
  // final frame of every release. That is the sample's end, and silence;
  // counted as a shortfall, every release that played out added to the
  // count, which reached the hundreds of millions in a session.
  if (frame >= buf.totalFrames()) return 0.0f;
  // Acquire: everything the streamer wrote before publishing `filled` is
  // visible here. This one load is the whole synchronisation.
  int64_t filled = st.filled();
  // Offline the render waits for the disk, once per shortfall: a wait that
  // ran out leaves the stream starved, and the frames after it play silence
  // with no wait of their own until the ring catches up.
  if (offset >= filled && waitForStreams_.load(std::memory_order_relaxed) &&
      !st.starved.load(std::memory_order_relaxed))
    filled = awaitStream(st, offset);
  if (offset >= filled) {
    // The disk did not keep up. Silence for this frame, and a count, because
    // a release that goes quiet halfway is exactly the fault a player would
    // hear and have no way to diagnose. Counted once per shortfall: this
    // runs for every frame, channel and interpolation tap.
    if (!st.starved.exchange(true, std::memory_order_relaxed)) {
      underruns_.fetch_add(1, std::memory_order_relaxed);
      lastUnderrunMs_.store(steadyMs(), std::memory_order_relaxed);
    }
    return 0.0f;
  }
  if (st.starved.load(std::memory_order_relaxed))
    st.starved.store(false, std::memory_order_relaxed);
  const int ch = channel < st.channels ? channel : st.channels - 1;
  const size_t idx = st.place(offset) + static_cast<size_t>(ch);
  return idx < st.ring.size() ? st.ring[idx] : 0.0f;
}

int64_t VoiceEngine::awaitStream(const VoiceStream& st, int64_t offset) const {
  // Beyond the ring's reach from where the voice last read: the streamer
  // cannot fill it before the voice moves on, so no wait.
  if (offset - st.readFrom.load(std::memory_order_acquire) >= st.frames()) return st.filled();
  const uint64_t generation = st.fill.load(std::memory_order_acquire) >> VoiceStream::kFillBits;
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(kStreamWaitMs);
  for (int64_t filled = st.filled();; filled = st.filled()) {
    if (offset < filled || !st.armed.load(std::memory_order_acquire) ||
        (st.fill.load(std::memory_order_acquire) >> VoiceStream::kFillBits) != generation ||
        std::chrono::steady_clock::now() >= until)
      return filled;
    streamKick_.store(true, std::memory_order_release);
    streamCv_.notify_one();
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
}

void VoiceEngine::publishReadPosition(size_t voiceIndex, const Voice& v) {
  if (voiceIndex >= streams_.size()) return;
  VoiceStream& st = *streams_[voiceIndex];
  if (!st.armed.load(std::memory_order_relaxed)) return;
  // The interpolation's first tap is the frame before the cursor's; one more
  // frame of margin keeps a rounding of the cursor from mattering.
  const int64_t at = static_cast<int64_t>(v.cursor) - st.base - 2;
  // Release: every read of the ring this block made comes before the
  // streamer's next write to the places it read.
  if (at > st.readFrom.load(std::memory_order_relaxed))
    st.readFrom.store(at, std::memory_order_release);
}

void VoiceEngine::streamerLoop() {
  // The voices with room in their rings, and how much each has read ahead of
  // where it plays. Kept between passes so a pass does not allocate.
  struct Due {
    int64_t ahead;
    size_t index;
  };
  std::vector<Due> due;
  bool worked = false;
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(streamMutex_);
      // With nothing streaming there is nothing to top up: sleep until a
      // voice is armed. An organ loaded whole never streams, and this thread
      // used to go over every voice a hundred times a second regardless.
      // The audio thread signals without taking the lock, so a signal can
      // fall between the test and the sleep; the timeout bounds what that
      // costs, and the resident head of a sample is far longer.
      if (streaming_.load(std::memory_order_acquire) == 0)
        streamCv_.wait_for(lock, std::chrono::milliseconds(50), [this] {
          return streamQuit_ || streaming_.load(std::memory_order_acquire) > 0 || blockCache_.wanted();
        });
      // A pass that read something goes round again at once: there may be
      // more due. One that found every ring full enough waits a little, and
      // a voice that starts streaming ends the wait: a release whose head is
      // short has no ten milliseconds to give.
      else if (!worked)
        streamCv_.wait_for(lock, std::chrono::milliseconds(10), [this] {
          return streamQuit_ || streamKick_.load(std::memory_order_acquire) || blockCache_.wanted();
        });
      if (streamQuit_) return;
    }
    // The decoded blocks' watchdog: a chunk more when the cache is too small
    // for what plays. Every pass, streaming or not: an organ loaded whole
    // streams nothing, and its coded samples need the cache all the same.
    blockCache_.watch();
    blockCache_.decodeAhead(aheadScratch_);
    // Cleared before the pass looks at the voices: one armed from here on
    // sets it again and is seen by the next pass.
    streamKick_.store(false, std::memory_order_relaxed);
    worked = false;
    if (streaming_.load(std::memory_order_acquire) == 0) {
      queueNow_.store(0, std::memory_order_relaxed);
      continue;
    }
    streamPasses_.fetch_add(1, std::memory_order_relaxed);

    // Which rings are due. A ring is topped up once half of it is free, in
    // one read of all that is free: on a hard disk every read of another
    // file costs a seek, and a few long reads keep many more voices fed
    // than many short ones. A ring is due sooner when its file ends within
    // the room it has.
    due.clear();
    for (size_t i = 0; i < streams_.size(); ++i) {
      VoiceStream& st = *streams_[i];
      if (!st.armed.load(std::memory_order_acquire)) continue;
      const auto tail = st.tail;
      if (!tail || !tail->read) continue;
      const int64_t capacity = st.frames();
      if (capacity <= 0) continue;
      const int64_t filled = st.filled();
      const int64_t readFrom = st.readFrom.load(std::memory_order_acquire);
      const int64_t room = readFrom + capacity - filled;
      const int64_t remaining = tail->totalFrames - (st.base + filled);
      if (room <= 0 || remaining <= 0) continue;
      if (room < capacity / 2 && room < remaining) continue;
      due.push_back({filled - readFrom, i});
    }
    {
      const auto waiting = static_cast<int64_t>(due.size());
      queueNow_.store(waiting, std::memory_order_relaxed);
      int64_t peak = queuePeak_.load(std::memory_order_relaxed);
      while (waiting > peak && !queuePeak_.compare_exchange_weak(peak, waiting, std::memory_order_relaxed)) {}
    }
    if (due.empty()) continue;
    // The voice closest to running out first. A pass takes a few of them and
    // then looks again, so a voice that comes due while a slow disk works
    // through the others waits for a few reads at most.
    constexpr size_t kPerPass = 8;
    const size_t take = std::min(due.size(), kPerPass);
    std::partial_sort(due.begin(), due.begin() + static_cast<std::ptrdiff_t>(take), due.end(),
                      [](const Due& a, const Due& b) { return a.ahead < b.ahead; });

    for (size_t d = 0; d < take; ++d) {
      VoiceStream& st = *streams_[due[d].index];
      // The word first, then the slot: a word of the voice now armed comes
      // with that voice's base, channels and tail, all set before it was
      // armed. The voice's own fields are taken once, here.
      uint64_t word = st.fill.load(std::memory_order_acquire);
      if (!st.armed.load(std::memory_order_acquire)) continue;
      const auto tail = st.tail;
      if (!tail || !tail->read) continue;
      const int64_t base = st.base;
      const int channels = std::max(1, st.channels);
      const auto capacity = static_cast<int64_t>(st.ring.size() / static_cast<size_t>(channels));
      if (capacity <= 0) continue;
      // Acquire: the voice has finished with every place below this, so they
      // can be written again.
      const int64_t readFrom = st.readFrom.load(std::memory_order_acquire);
      // Up to the ring's end, then on from its start: two reads at most.
      for (int piece = 0; piece < 2; ++piece) {
        const auto filled = static_cast<int64_t>(word & VoiceStream::kFillMask);
        const int64_t room = std::min(capacity, readFrom + capacity - filled);
        const int64_t remaining = tail->totalFrames - (base + filled);
        if (room <= 0 || remaining <= 0) break;
        const int64_t at = filled % capacity;
        const int64_t want = std::min({room, capacity - at, remaining});
        float* dest = st.ring.data() + static_cast<size_t>(at) * static_cast<size_t>(channels);
        const double readStart = steadyMs();
        const int64_t got = tail->read(base + filled, static_cast<int>(want), dest, channels);
        readMicros_.record(static_cast<int>((steadyMs() - readStart) * 1000.0));
        if (got <= 0) break;
        streamReads_.fetch_add(1, std::memory_order_relaxed);
        streamSamples_.fetch_add(got * channels, std::memory_order_relaxed);
        worked = true;
        // Publish only if the slot is still this voice's: taken over while
        // the read ran, the frames just written belong to nobody, and the
        // new voice's own fill overwrites them. Release: the frames are
        // seen with the count.
        const uint64_t next = word + static_cast<uint64_t>(got);
        if (!st.fill.compare_exchange_strong(word, next, std::memory_order_release,
                                             std::memory_order_relaxed))
          break;
        word = next;
        if (got < want) break;
      }
    }
  }
}

VoiceEngine::~VoiceEngine() {
  stopWorkers();
  stopStreamer();
}

void VoiceEngine::quiesce() {
  stopWorkers();
  stopStreamer();
  reset();
}

void VoiceEngine::reset() {
  for (size_t i = 0; i < voices_.size(); ++i) disarmStream(i);
  for (auto& v : voices_) v = Voice{};
  for (auto& s : speaking_) s = SpeakingPipe{};
  clearSpeakingIndex();
  heldSlots_.clear();
  std::fill(heldAt_.begin(), heldAt_.end(), -1);
  std::fill(heldPipeHead_.begin(), heldPipeHead_.end(), -1);
  std::fill(heldPipeNext_.begin(), heldPipeNext_.end(), -1);
  std::fill(heldPipePrev_.begin(), heldPipePrev_.end(), -1);
  releasedQueue_.clear();
  releasedHead_ = 0;
  std::fill(releasedTag_.begin(), releasedTag_.end(), 0u);
  heldReleaseCount_ = 0;
  stats_ = EngineStats{};
  freeHint_ = 0;
  liveCount_ = 0;
  scanEnd_ = 0;
  stealStage_ = 0;
}

int VoiceEngine::activeVoiceCount() const {
  int n = 0;
  for (size_t i = 0; i < scanEnd_; ++i)
    if (voices_[i].active()) ++n;
  return n;
}

int VoiceEngine::allocateVoice() {
  // 1. A free slot is always best, while the player's limit leaves one.
  //    Every slot below the hint was in use when render() last looked, so the
  //    search starts there: a chord of six hundred pipes used to walk the
  //    pool from its first slot for each of them.
  const int limit = polyphony_ > 0 ? std::min(polyphony_, static_cast<int>(voices_.size()))
                                   : static_cast<int>(voices_.size());
  if (liveCount_ < limit) {
    const size_t n = voices_.size();
    for (size_t k = 0; k < n; ++k) {
      const size_t i = freeHint_ + k < n ? freeHint_ + k : freeHint_ + k - n;
      if (voices_[i].active()) continue;
      freeHint_ = i + 1 < n ? i + 1 : 0;
      ++liveCount_;
      if (i + 1 > scanEnd_) scanEnd_ = i + 1;
      return static_cast<int>(i);
    }
  }

  // 2. Otherwise steal, and steal musically. A voice already releasing is the
  //    cheapest thing to lose — it is decaying anyway — so take the one
  //    released longest ago, the most decayed, before touching anything still
  //    speaking.
  // 3. Nothing releasing: take the oldest quietest sounding voice. Never the
  //    newest — stealing the note the player just pressed is the one failure
  //    they always hear.
  //
  // The order is worked out once and handed out from the front: a chord that
  // arrives with the pool full steals hundreds of voices in one block, and
  // looking over the whole pool twice for each was the dearest moment the
  // engine had, at the moment it had least to spare.
  // The voices dying away come off the front of the queue they joined at
  // release, so a full pool costs a step a stolen voice, however many tails
  // ring. A slot that went quiet or was taken since carries another tag.
  while (releasedHead_ < releasedQueue_.size()) {
    const ReleasedSlot e = releasedQueue_[releasedHead_++];
    if (voices_[e.slot].phase != VoicePhase::Release || releasedTag_[e.slot] != e.tag) continue;
    releasedTag_[e.slot] = 0;
    ++stats_.stolenVoices;
    return static_cast<int>(e.slot);
  }
  for (;;) {
    if (stealStage_ == 2 && stealBlock_ == blockCounter_) {
      while (stealNext_ < stealList_.size()) {
        const uint32_t i = stealList_[stealNext_++];
        const Voice& v = voices_[i];
        // Still what it was when the order was made: a slot already taken
        // from the list is a new voice now.
        if (!v.active() || v.startedAtBlock == blockCounter_) continue;
        ++stats_.stolenVoices;
        return static_cast<int>(i);
      }
      return -1;
    }
    stealList_.clear();
    for (size_t i = 0; i < voices_.size(); ++i) {
      const Voice& v = voices_[i];
      if (!v.active() || v.startedAtBlock == blockCounter_) continue; // started this block
      stealList_.push_back(static_cast<uint32_t>(i));
    }
    std::sort(stealList_.begin(), stealList_.end(), [this](uint32_t a, uint32_t b) {
      const Voice& x = voices_[a];
      const Voice& y = voices_[b];
      if (x.gain != y.gain) return x.gain < y.gain;
      if (x.startedAtBlock != y.startedAtBlock) return x.startedAtBlock < y.startedAtBlock;
      return a < b;
    });
    stealStage_ = 2;
    stealNext_ = 0;
    stealBlock_ = blockCounter_;
  }
}

void VoiceEngine::queueReleased(size_t slot) {
  if (releasedTag_.empty()) return;
  // Full: the entries already taken or gone stale leave, in order. At most
  // one entry a slot is live, so half the room is always free after.
  if (releasedQueue_.size() == releasedQueue_.capacity()) {
    size_t keep = 0;
    for (size_t i = releasedHead_; i < releasedQueue_.size(); ++i) {
      const ReleasedSlot e = releasedQueue_[i];
      if (voices_[e.slot].phase == VoicePhase::Release && releasedTag_[e.slot] == e.tag)
        releasedQueue_[keep++] = e;
    }
    releasedQueue_.resize(keep);
    releasedHead_ = 0;
  }
  if (++releasedSerial_ == 0) ++releasedSerial_;
  releasedTag_[slot] = releasedSerial_;
  releasedQueue_.push_back(ReleasedSlot{static_cast<uint32_t>(slot), releasedSerial_});
}

int VoiceEngine::startVoice(const VoiceStart& start, uint64_t noteId) {
  if (start.pipe == nullptr || start.layer == nullptr) return -1;
  if (start.attackIndex < 0 ||
      start.attackIndex >= static_cast<int>(start.layer->attacks.size()))
    return -1;

  // A pipe has one valve: a second key reaching it while it speaks holds it
  // open, it does not sound a second pipe (#521).
  if (start.joinSpeaking && !start.oneShot) {
    const int joined = joinSpeakingPipe(start, noteId);
    if (joined >= 0) {
      if (start.layer->independentRelease) {
        // The held release copies the voice as it started.
        Voice& j = voices_[static_cast<size_t>(joined)];
        if (j.pending != 0) settleVoice(j, false);
        holdRelease(j, noteId);
      }
      return joined;
    }
  }

  const AttackSample& attack =
      start.layer->attacks[static_cast<size_t>(start.attackIndex)];

  const SampleBuffer* buf =
      provider_ ? provider_(attack.sample.sampleId) : nullptr;
  if (buf == nullptr || buf->numFrames <= 0) {
    // Not resident: stay silent rather than block the audio thread on disk.
    ++stats_.samplesMissing;
    return -1;
  }
  // Held coded, and the pool was made without the windows to read it through.
  if (buf->coded != nullptr && windows_.empty()) {
    ++stats_.samplesMissing;
    return -1;
  }

  const int slot = allocateVoice();
  if (slot < 0) {
    ++stats_.startsDropped;
    return -1;
  }

  // What the audio thread's other work reads before this voice's first
  // render: its place in the indexes, its phase, routing, wind draw, steal
  // order and whether it is struck. The rest is finishStart's.
  Voice& v = voices_[static_cast<size_t>(slot)];
  v = Voice{};
  v.phase = VoicePhase::Attack;
  v.buffer = buf;
  v.pipeId = start.pipe->pipeId;
  addHeld(static_cast<size_t>(slot));  // after pipeId: the held chain files it by pipe
  v.sampleId = attack.sample.sampleId;
  v.noteId = noteId;
  heldKey_[static_cast<size_t>(slot)] = noteId;
  v.attackId = start.attackId != 0 ? start.attackId : attack.id;
  v.attackIndex = start.attackIndex;
  v.attackVelocity = start.velocity;
  v.gain = start.gain;
  v.layer = start.layer;
  v.busIndex = start.busIndex;
  v.mixBus = start.mixBus;
  v.windIndex = start.windIndex;
  v.windFlow = start.windFlowKgPerSec;
  v.windAmpDepth = start.windAmpDepth;
  v.windPitchDepth = start.windPitchDepth;
  {
    // A release started as a voice of its own begins from the chest as it
    // is now, and keeps that; a sustaining one follows it from here on.
    const WindMod w = windForPipe(windModFor(v.windIndex), v.windAmpDepth, v.windPitchDepth);
    v.heldWindAmp = w.ampMul;
    v.heldWindPitch = w.pitchRatio;
  }
  // The air draw's drift is stepped when the wind's demand is gathered, which
  // comes before the voice's first render.
  if (start.windIndex >= 0 && start.windFlowRandom.active())
    v.flowWalk.start(start.windFlowRandom, start.windRandomSeed);
  else
    v.flowWalk.stop();
  v.voicingGain = v.voicingTarget = start.voicingGain;
  v.startedAtBlock = blockCounter_;
  v.startedAtFrame = framesRendered_;

  // The ODF wins over the file when it declares a loop, because the sample set
  // author edited the ODF to fix a bad or missing chunk. A declared loop that
  // does not fit the resident audio is ignored rather than clamped — a clamped
  // loop invents a pitch, which is worse than a note that stops.
  // A percussive pipe is struck: its file's loop is not used, as GrandOrgue
  // leaves it unread.
  const bool once = start.oneShot || start.layer->percussive;
  v.loopStart = once ? -1 : buf->loopStart;
  v.loopEnd = once ? -1 : buf->loopEnd;
  if (!once && start.loopStartOverride >= 0 &&
      start.loopEndOverride > start.loopStartOverride &&
      start.loopEndOverride <= buf->numFrames) {
    v.loopStart = start.loopStartOverride;
    v.loopEnd = start.loopEndOverride;
  }
  // With no loop in force and no release to go to, there is nothing for a
  // held key to sustain or to let go into: the pipe is struck, as a bell is,
  // and its recording plays to its end, as GrandOrgue plays it. A pipe with a
  // release sample keeps its release at key-up, and a forced one-shot (a
  // noise) already says it for itself.
  // A pipe the definition calls percussive rings on whatever releases it
  // has: an independent one sounds beside it (holdRelease). A pipe whose
  // releases the player left out (Releases: None) still stops at key-up:
  // its file has a release, and only its loop is missing (#1126).
  v.percussive = start.layer->percussive ||
                 (!start.oneShot && !v.loops() && start.layer->releases.empty() &&
                  !start.layer->releasesLeftOut);
  setSpeaking(static_cast<size_t>(slot),
              start.joinSpeaking && !start.oneShot ? SpeakingPipe{v.pipeId, v.layer} : SpeakingPipe{});
  // If only this sample's head is resident, tell the streamer to start
  // fetching the rest. It has from now until the voice reaches the end of the
  // head — seconds — which is why a two second ring is ample. Armed here,
  // with a lazy start too: the streamer's lead starts at the note-on.
  if (buf->streams()) armStream(static_cast<size_t>(slot), *buf, buf->numFrames);
  else disarmStream(static_cast<size_t>(slot));
  // A held release copies the voice as it started, so its setup is not left
  // for later.
  if (!lazyStarts_ || start.layer->independentRelease || pendingStart_.size() != voices_.size()) {
    finishStart(v, static_cast<size_t>(slot), start, noteId);
  } else {
    PendingStart& p = pendingStart_[static_cast<size_t>(slot)];
    p.start = start;
    p.noteId = noteId;
    v.pending = Voice::kPendingStart;
  }
  if (start.layer->independentRelease) holdRelease(v, noteId);
  return slot;
}

void VoiceEngine::finishStart(Voice& v, size_t slot, const VoiceStart& start, uint64_t noteId) {
  v.pending &= static_cast<uint8_t>(~Voice::kPendingStart);
  const SampleBuffer* const buf = v.buffer;
  if (!windows_.empty()) {
    windows_[slot * 2].clear();
    windows_[slot * 2 + 1].clear();
  }
  v.cursor = 0.0;
  // The file may have been recorded at a different rate than we are running at;
  // fold that into the same cursor step as the temperament ratio.
  v.ratio = start.ratio / buf->bakedRatio * (buf->sampleRate / sampleRate_);
  if (!(v.ratio > 0.0)) v.ratio = 1.0;
  v.gain = start.gain;
  v.releaseGain = 1.0f;
  // The releases the note may end on, decoded ahead (#1343): a release
  // starts at its first block, tens of milliseconds after the strike at the
  // soonest, and the streamer thread has them ready by then.
  if (start.layer != nullptr && provider_ && blockCache_.active())
    for (const auto& r : start.layer->releases)
      if (const SampleBuffer* rb = provider_(r.sample.sampleId); rb != nullptr && rb->coded != nullptr)
        blockCache_.want(*rb->coded, 0);
  v.pipeBassDb = start.pipeBassDb;
  v.pipeBrightDb = start.pipeBrightDb;
  // The pitch the pipe sounds: its recording's, else its key's at its rank's
  // footage.
  v.harmonicHz = 0.0;
  if (start.layer != nullptr && start.layer->harmonicLevelDb != 0.0) {
    const auto& atts = start.layer->attacks;
    if (start.attackIndex >= 0 && static_cast<size_t>(start.attackIndex) < atts.size())
      v.harmonicHz = atts[static_cast<size_t>(start.attackIndex)].sample.resolvedPitchHz;
    if (!(v.harmonicHz > 0.0) && start.pipe != nullptr)
      v.harmonicHz = 440.0 * std::pow(2.0, (start.pipe->midiNote - 69) / 12.0) *
                     (start.pipe->basePitch64ftHarmonicNum > 0 ? start.pipe->basePitch64ftHarmonicNum : 8) / 8.0;
  }
  armShelf(v, slot);
  v.delayFrames = start.startOffset > 0 ? start.startOffset : 0;
  v.windTiltWas = 0.0f;
  v.windTiltLp[0] = v.windTiltLp[1] = 0.0f;
  v.restLeft = -1;
  v.restTarget = -1.0;
  v.tremIndex = start.tremIndex;
  v.tremAmpDepth = start.tremAmpDepth;
  v.tremPitchDepth = start.tremPitchDepth;
  if (start.tremIndex >= 0 && start.tremDepthRandom.active())
    v.tremWalk.start(start.tremDepthRandom, start.tremRandomSeed);
  else
    v.tremWalk.stop();
  v.swayIndex = start.swayIndex;
  v.driftCents = start.driftCents;
  if (start.driftCents > 0.0)
    v.driftWalk.start(pipeDriftWalk(), start.driftSeed);
  else
    v.driftWalk.stop();
  v.rankIndex = start.rankIndex;
  v.levelIndex = start.levelIndex;
  v.pitchIndex = start.pitchIndex;
  v.pitchFrom = start.pitchFrom;
  v.pitchPerUnit = start.pitchPerUnit;
  v.pitchFloor = start.pitchFloor;
  v.attackBoost = start.attackBoost;
  v.attackTotal = v.attackLeft = start.attackBoost != 0.0f && start.attackFrames > 0 ? start.attackFrames : 0;
  // A fade stated longer than the loop, or than the frames before it, runs as
  // far as they go.
  if (v.loops()) {
    v.loopFadeWanted = static_cast<int64_t>(start.loopCrossfadeMs * 0.001 * buf->sampleRate);
    v.loopFade = std::max<int64_t>(
        0, std::min({v.loopFadeWanted, v.loopStart - 1, v.loopEnd - v.loopStart - 1}));
    // The fade is in the frames already (SampleBuffer::loopFadeBaked).
    if (buf->loopFadeBaked > 0 && v.loopStart == buf->loopStart && v.loopEnd == buf->loopEnd)
      v.loopFade = 0;
    // The file's loops, when it holds several and the layer names none of its
    // own (#824). The first pass plays the buffer's loop; each wrap picks.
    if (v.loopStart == buf->loopStart && v.loopEnd == buf->loopEnd &&
        buf->allLoops.size() > 1) {
      v.loopSet = buf->allLoops.data();
      v.loopSetSize = static_cast<uint32_t>(buf->allLoops.size());
      v.loopRandom = static_cast<uint32_t>(noteId * 2654435761u) ^
                     static_cast<uint32_t>(v.pipeId * 40503u) ^ static_cast<uint32_t>(slot);
    }
  }
}

void VoiceEngine::settleVoice(Voice& v, bool count) {
  const size_t slot = static_cast<size_t>(&v - voices_.data());
  if ((v.pending & Voice::kPendingStart) != 0) {
    const PendingStart& p = pendingStart_[slot];
    finishStart(v, slot, p.start, p.noteId);
  }
  if ((v.pending & Voice::kPendingRelease) != 0) {
    v.pending &= static_cast<uint8_t>(~Voice::kPendingRelease);
    finishRelease(v, pendingRelease_[slot], false, false, pendingChosen_[slot]);
    // The block's count was taken before this crossfade began.
    if (count && v.xfadeBuf != nullptr && v.relXfadeLeft > 0)
      lateCrossfades_.fetch_add(1, std::memory_order_relaxed);
  }
}

void VoiceEngine::holdRelease(const Voice& started, uint64_t noteId) {
  for (size_t e = 0; e < heldReleaseCount_; ++e) {
    HeldRelease& h = heldReleases_[e];
    if (h.start.pipeId != started.pipeId || h.start.layer != started.layer) continue;
    for (int n = 0; n < h.noteCount; ++n)
      if (h.notes[n] == noteId) return;
    if (h.noteCount < Voice::kMaxHolders + 1) h.notes[h.noteCount++] = noteId;
    return;
  }
  if (heldReleaseCount_ >= heldReleases_.size()) return;
  HeldRelease& h = heldReleases_[heldReleaseCount_++];
  h.start = started;
  h.notes[0] = noteId;
  h.noteCount = 1;
}

void VoiceEngine::letGoReleases(uint64_t noteId, Id pipeId, const NoteRelease& release) {
  for (size_t e = 0; e < heldReleaseCount_;) {
    HeldRelease& h = heldReleases_[e];
    int n = h.noteCount;
    if (pipeId == 0 || h.start.pipeId == pipeId)
      for (n = 0; n < h.noteCount && h.notes[n] != noteId; ++n) {
      }
    // Not this key's, or another key still holds the pipe.
    if (n == h.noteCount) {
      ++e;
      continue;
    }
    h.notes[n] = h.notes[--h.noteCount];
    if (h.noteCount > 0) {
      ++e;
      continue;
    }
    startIndependentRelease(h.start, release);
    h = heldReleases_[--heldReleaseCount_];
  }
}

void VoiceEngine::startIndependentRelease(const Voice& started, const NoteRelease& release) {
  if (started.layer == nullptr || started.layer->releases.empty()) return;
  const int slot = allocateVoice();
  if (slot < 0) {
    ++stats_.startsDropped;
    return;
  }
  const auto s = static_cast<size_t>(slot);
  Voice& r = voices_[s];
  // The attack's voice as it started: its pipe, level, routing and pitch,
  // and the moment of the strike, from which the hold time is read.
  r = started;
  if (!windows_.empty()) {
    windows_[s * 2].clear();
    windows_[s * 2 + 1].clear();
  }
  r.window = 0;
  r.cursor = 0.0;
  r.holderCount = 0;
  r.delayFrames = 0;
  r.attackLeft = r.attackTotal = 0;
  r.percussive = false;
  r.quietFrames = 0;
  armShelf(r, s);
  setSpeaking(s, SpeakingPipe{});
  releaseVoice(r, release, true);
  // No release to sound, or not resident: nothing plays.
  if (!r.releaseIsSample) {
    r.phase = VoicePhase::Idle;
    disarmStream(s);
  }
}

void VoiceEngine::setSpeaking(size_t slot, SpeakingPipe s) {
  SpeakingPipe& old = speaking_[slot];
  if (!speakingHead_.empty()) {
    if (old.pipeId != 0) {  // out of its chain
      const int32_t prev = speakingPrev_[slot], next = speakingNext_[slot];
      if (prev >= 0) speakingNext_[static_cast<size_t>(prev)] = next;
      else speakingHead_[speakingBucket(old.pipeId)] = next;
      if (next >= 0) speakingPrev_[static_cast<size_t>(next)] = prev;
      speakingPrev_[slot] = speakingNext_[slot] = -1;
    }
    if (s.pipeId != 0) {  // at the head of its own
      int32_t& head = speakingHead_[speakingBucket(s.pipeId)];
      speakingNext_[slot] = head;
      speakingPrev_[slot] = -1;
      if (head >= 0) speakingPrev_[static_cast<size_t>(head)] = static_cast<int32_t>(slot);
      head = static_cast<int32_t>(slot);
    }
  }
  old = s;
}

void VoiceEngine::clearSpeakingIndex() {
  std::fill(speakingHead_.begin(), speakingHead_.end(), -1);
  std::fill(speakingNext_.begin(), speakingNext_.end(), -1);
  std::fill(speakingPrev_.begin(), speakingPrev_.end(), -1);
}

int VoiceEngine::joinSpeakingPipe(const VoiceStart& start, uint64_t noteId) {
  const Id pipeId = start.pipe->pipeId;
  if (pipeId == 0) return -1;
  if (speakingHead_.empty()) return -1;
  for (int32_t at = speakingHead_[speakingBucket(pipeId)]; at >= 0;
       at = speakingNext_[static_cast<size_t>(at)]) {
    const size_t slot = static_cast<size_t>(at);
    const SpeakingPipe& s = speaking_[slot];
    if (s.pipeId != pipeId || s.layer != start.layer) continue;
    Voice& v = voices_[slot];
    // Gone quiet on its own, or the slot holds another voice now.
    if (!v.active() || v.phase == VoicePhase::Release || v.pipeId != pipeId ||
        v.layer != start.layer)
      continue;
    if (v.noteId == noteId) return static_cast<int>(slot);
    for (int h = 0; h < v.holderCount; ++h)
      if (v.holders[h] == noteId) return static_cast<int>(slot);
    if (v.holderCount >= Voice::kMaxHolders) return -1;
    v.holders[v.holderCount++] = noteId;
    heldKey_[slot] = kHeldByAny;
    return static_cast<int>(slot);
  }
  return -1;
}

void VoiceEngine::recordPipeClosed(Id pipeId, int64_t at) {
  if (pipeClosedAt_.size() != kClosedPlaces) return;
  const uint64_t key = static_cast<uint64_t>(pipeId) + 1;
  const size_t first = static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 48);
  size_t oldest = first;
  for (size_t p = 0; p < kClosedProbes; ++p) {
    const size_t i = (first + p) & (kClosedPlaces - 1);
    PipeClosed& e = pipeClosedAt_[i];
    if (e.key == key || e.key == 0) {
      e.key = key;
      e.at = at;
      return;
    }
    if (e.at < pipeClosedAt_[oldest].at || p == 0) oldest = i;
  }
  pipeClosedAt_[oldest] = PipeClosed{key, at};
}

bool VoiceEngine::findPipeClosed(Id pipeId, int64_t& at) const {
  if (pipeClosedAt_.size() != kClosedPlaces) return false;
  const uint64_t key = static_cast<uint64_t>(pipeId) + 1;
  const size_t first = static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 48);
  for (size_t p = 0; p < kClosedProbes; ++p) {
    const PipeClosed& e = pipeClosedAt_[(first + p) & (kClosedPlaces - 1)];
    if (e.key == key) {
      at = e.at;
      return true;
    }
  }
  return false;
}

int64_t VoiceEngine::msSincePipeClosed(Id pipeId) const {
  int64_t at = 0;
  if (!findPipeClosed(pipeId, at) || sampleRate_ <= 0.0) return INT64_MAX;
  return static_cast<int64_t>(static_cast<double>(framesRendered_ - at) * 1000.0 /
                              sampleRate_);
}

void VoiceEngine::noteOffPipe(uint64_t noteId, Id pipeId,
                              const NoteRelease& release) {
  releaseVoices(noteId, pipeId, release);
}

bool narrowSampleBuffer(SampleBuffer& buf) {
  if (buf.pcm24.empty() || !buf.pcm16.empty()) return false;
  for (const auto& p : buf.pcm24)
    if (p.b[0] != 0) return false;
  std::vector<int16_t> counts(buf.pcm24.size());
  for (size_t i = 0; i < counts.size(); ++i)
    counts[i] = static_cast<int16_t>(static_cast<uint16_t>(buf.pcm24[i].b[1] | (buf.pcm24[i].b[2] << 8)));
  buf.pcm16 = std::move(counts);
  buf.pcmScale = std::ldexp(buf.pcmScale, 8);
  std::vector<Pcm24>().swap(buf.pcm24);
  return true;
}

bool codeSampleBuffer(SampleBuffer& buf, SplitRiceLevel level, LossyLevel lossy) {
  if (buf.coded != nullptr) return true;
  if (buf.numFrames <= 0 || buf.numChannels < 1 || buf.numChannels > kSplitRiceMaxChannels)
    return false;
  const bool wide = !buf.pcm24.empty();
  if (!wide && buf.pcm16.empty()) return false;
  const auto count = static_cast<size_t>(buf.numFrames) * static_cast<size_t>(buf.numChannels);
  if ((wide ? buf.pcm24.size() : buf.pcm16.size()) != count) return false;
  std::vector<int32_t> values(count);
  uint32_t bits = 0;  // every value's bits, or'ed: the low ones no value uses
  for (size_t i = 0; i < count; ++i) {
    if (wide) {
      const auto& p = buf.pcm24[i];
      int32_t v = p.b[0] | (p.b[1] << 8) | (p.b[2] << 16);
      if (v & 0x800000) v -= 0x1000000;
      values[i] = v;
    } else {
      values[i] = buf.pcm16[i];
    }
    bits |=static_cast<uint32_t>(values[i]);
  }
  // A 16-bit recording held at 24 bits has eight zero bits under every
  // value, and a 20-bit one four: coded as they are, they cost those bits in
  // every sample. They are shifted out and the scale takes them back. A power
  // of two scales a float exactly, so what plays is the same to the bit.
  int shift = 0;
  while (bits != 0 && (bits & 1u) == 0 && shift < (wide ? 8 : 0)) {
    bits >>= 1;
    ++shift;
  }
  if (shift > 0)
    for (auto& v : values) v >>= shift;  // exact: the bits shifted out are zero
  const int depth = wide && shift < 8 ? 24 : 16;
  const auto frames = static_cast<uint64_t>(buf.numFrames);
  std::vector<uint8_t> shifts;
  if (lossy != LossyLevel::None) {
    std::vector<LoopSeam> seams;
    if (buf.loopStart >= 0 && buf.loopEnd > buf.loopStart) seams.emplace_back(buf.loopStart, buf.loopEnd);
    for (const SampleBuffer::LoopSpan& loop : buf.allLoops) seams.emplace_back(loop.start, loop.end);
    NoiseFloorPlan plan = planNoiseFloor(values.data(), frames, buf.numChannels, depth, buf.sampleRate,
                                         lossyMarginDb(lossy), seams);
    if (std::any_of(plan.shifts.begin(), plan.shifts.end(), [](uint8_t s) { return s != 0; })) {
      applyNoiseFloorShifts(values.data(), frames, buf.numChannels, depth, plan.shifts);
      shifts = std::move(plan.shifts);
    }
  }
  auto stream = std::make_shared<SplitRiceStream>();
  if (!encodeSplitRice(values.data(), frames, buf.numChannels, depth, *stream, nullptr, level))
    return false;
  stream->shifts = std::move(shifts);
  buf.coded = std::move(stream);
  buf.pcmScale = std::ldexp(buf.pcmScale, shift);
  std::vector<Pcm24>().swap(buf.pcm24);
  std::vector<int16_t>().swap(buf.pcm16);
  return true;
}

void VoiceEngine::noteOff(uint64_t noteId, const NoteRelease& release) {
  releaseVoices(noteId, 0, release);
}

// pipeId 0 means every pipe of the note; otherwise only that one.
void VoiceEngine::releaseVoices(uint64_t noteId, Id pipeId,
                                const NoteRelease& release) {
  if (heldReleaseCount_ > 0) letGoReleases(noteId, pipeId, release);
  if (pipeId != 0 && !heldPipeHead_.empty()) {
    // One pipe: its chain. Gathered first, since releasing drops slots from it.
    heldPipeScratch_.clear();
    for (int32_t at = heldPipeHead_[speakingBucket(pipeId)]; at >= 0; at = heldPipeNext_[static_cast<size_t>(at)])
      if (heldPipe_[static_cast<size_t>(at)] == pipeId) heldPipeScratch_.push_back(at);
    for (const int32_t at : heldPipeScratch_) {
      const size_t slot = static_cast<size_t>(at);
      const Voice& v = voices_[slot];
      if (!v.active() || v.phase == VoicePhase::Release) {
        if (heldAt_[slot] >= 0) dropHeldAt(static_cast<size_t>(heldAt_[slot]));
        continue;
      }
      if (v.pipeId != pipeId) continue;
      releaseHeldSlot(slot, noteId, release);
    }
    return;
  }
  for (size_t i = 0; i < heldSlots_.size();) {
    const size_t slot = static_cast<size_t>(heldSlots_[i]);
    // Another key's voice: left unread. One gone quiet stays listed until
    // the wind's reader or its own key finds it.
    if (const uint64_t key = heldKey_[slot]; key != noteId && key != kHeldByAny) {
      ++i;
      continue;
    }
    Voice& v = voices_[slot];
    if (!v.active() || v.phase == VoicePhase::Release) {
      dropHeldAt(i);
      continue;
    }
    ++i;
    if (pipeId != 0 && v.pipeId != pipeId) continue;
    releaseHeldSlot(slot, noteId, release);
  }
}

void VoiceEngine::releaseHeldSlot(size_t slot, uint64_t noteId, const NoteRelease& release) {
  Voice& v = voices_[slot];
  {
    if (v.noteId != noteId) {
      // Held by this key alongside another: it lets go, the pipe speaks on.
      for (int h = 0; h < v.holderCount; ++h)
        if (v.holders[h] == noteId) {
          v.holders[h] = v.holders[--v.holderCount];
          break;
        }
      heldKey_[slot] = v.holderCount > 0 ? kHeldByAny : v.noteId;
      return;
    }
    // Another key still holds it: the pipe passes to that key.
    if (v.holderCount > 0) {
      v.noteId = v.holders[--v.holderCount];
      heldKey_[slot] = v.holderCount > 0 ? kHeldByAny : v.noteId;
      return;
    }
    // A struck pipe let go by its last key rings on to the end of its
    // recording. It is no longer the pipe a key holds open, so the next key
    // to reach it strikes it again.
    if (v.percussive) {
      setSpeaking(slot, SpeakingPipe{});
      return;
    }
    releaseVoice(v, release);
  }
}

void VoiceEngine::releaseVoice(Voice& v, const NoteRelease& release, bool independent) {
  const size_t slot = static_cast<size_t>(&v - voices_.data());
  // A release that is a voice of its own, or is logged, is chosen here: the
  // caller reads its outcome, and the log's ring has one writer.
  const bool now = !lazyStarts_ || independent || logReleases_.load(std::memory_order_acquire) ||
                   pendingRelease_.size() != voices_.size() || pendingChosen_.size() != voices_.size();
  if (now && v.pending != 0) settleVoice(v, false);
  setSpeaking(slot, SpeakingPipe{});
  stealStage_ = 0;  // the voices to take first have changed
  if (v.pipeId != 0) recordPipeClosed(v.pipeId, framesRendered_);

  // How long the key was held, from when this voice started. Nothing
  // measured it before, so every release was chosen as if the key had been
  // held for no time at all: Nancy's held notes took the release written
  // for short ones, whose tail is shorter (#120). A caller that knows the
  // hold time better passes it.
  NoteRelease rel = release;
  int64_t heldMs = release.holdTimeMs;
  if (heldMs <= 0 && sampleRate_ > 0.0)
    heldMs = static_cast<int64_t>(
        static_cast<double>(framesRendered_ - v.startedAtFrame) * 1000.0 / sampleRate_);
  rel.holdTimeMs = heldMs;
  // A control moves between the note-off and the render: read it now.
  if (v.layer != nullptr && (independent || !v.layer->percussive) &&
      v.layer->releaseSelectControlId != 0 && controlReader_)
    rel.ctsValue = controlReader_(v.layer->releaseSelectControlId);

  v.phase = VoicePhase::Release;
  v.releasedAtBlock = blockCounter_;
  queueReleased(slot);
  if (now) {
    finishRelease(v, rel, independent, true);
  } else {
    // The release sample is chosen now and its tail's stream armed, so the
    // streamer's lead starts at the note-off, as an eager release gives it;
    // the swap, alignment and crossfade wait for the first render.
    const int chosen = chooseRelease(v, rel, independent);
    if (const SampleBuffer* relBuf = releaseBufferFor(v, chosen); relBuf != nullptr && relBuf->numFrames > 0) {
      if (relBuf->streams()) armStream(slot, *relBuf, relBuf->numFrames);
      else disarmStream(slot);
    }
    pendingRelease_[slot] = rel;
    pendingChosen_[slot] = chosen;
    v.pending |= Voice::kPendingRelease;
  }
}

int VoiceEngine::chooseRelease(const Voice& v, const NoteRelease& release, bool independent) const {
  // A struck pipe's release sounds only as a voice of its own: cut short
  // by Panic, its attack fades.
  if (v.layer == nullptr || (!independent && v.layer->percussive)) return -1;
  NoteRelease rel = release;
  rel.attackIndex = v.attackIndex;
  rel.attackId = v.attackId;
  rel.attackVelocity = v.attackVelocity;
  return selectRelease(*v.layer, rel);
}

const SampleBuffer* VoiceEngine::releaseBufferFor(const Voice& v, int chosen) const {
  if (chosen < 0 || v.layer == nullptr || !provider_) return nullptr;
  const SampleBuffer* b = provider_(v.layer->releases[static_cast<size_t>(chosen)].sample.sampleId);
  // Held coded, with no windows to read it through: as if not resident.
  if (b != nullptr && b->coded != nullptr && windows_.empty()) return nullptr;
  return b;
}

void VoiceEngine::finishRelease(Voice& v, const NoteRelease& release, bool independent, bool mayLog,
                                int preChosen) {
  // Pick the release sample that matches the attack this voice actually
  // played — that pairing is what makes a release sound like the same pipe.
  const int64_t heldMs = release.holdTimeMs;
  // Chosen at the note-off, with the stream armed there, when the release
  // waited for its first render.
  const bool armHere = preChosen == kChooseHere;
  const int chosen = armHere ? chooseRelease(v, release, independent) : preChosen;

  const SampleBuffer* relBuf = releaseBufferFor(v, chosen);
  Id relSampleId = 0;
  double xfadeMs = 0.0;
  if (chosen >= 0 && v.layer != nullptr) {
    const ReleaseSample& r = v.layer->releases[static_cast<size_t>(chosen)];
    relSampleId = r.sample.sampleId;
    // At least the player's minimum (#1411).
    xfadeMs = std::max(r.releaseCrossfadeMs, static_cast<double>(releaseXfadeMinMs_));
  }

  // The attack being left: it keeps sounding through the crossfade, so its
  // buffer, cursor and loop have to survive the swap below.
  const bool logging = mayLog && logReleases_.load(std::memory_order_acquire);
  ReleaseEvent ev;
  if (logging) {
    ev.pipeId = v.pipeId;
    ev.attackSampleId = v.sampleId;
    ev.heldMs = heldMs;
    ev.velocity = release.velocity;
    ev.releaseCount = v.layer != nullptr ? static_cast<int>(v.layer->releases.size()) : 0;
    ev.chosen = chosen;
    ev.attackFrame = static_cast<int64_t>(v.cursor);
    ev.attackRate = v.buffer != nullptr ? v.buffer->sampleRate : 0.0;
    ev.attackLooping = v.loops();
    ev.crossfadeMs = xfadeMs;
  }
  const SampleBuffer* oldBuf = v.buffer;
  const double oldCursor = v.cursor;
  const int64_t oldLoopStart = v.loopStart;
  const int64_t oldLoopEnd = v.loopEnd;

  v.releaseIsSample = (relBuf != nullptr && relBuf->numFrames > 0);
  if (v.releaseIsSample && independent) {
    // A sound of its own, at full level from its first frame.
    v.releaseGain = 1.0f;
    v.xfadeBuf = nullptr;
    v.relXfadeLength = 0;
    v.relXfadeLeft = 0;
  } else if (v.releaseIsSample) {
    v.xfadeBuf = oldBuf;
    v.xfadeOldCursor = oldCursor;
    v.xfadeOldLoopStart = oldLoopStart;
    v.xfadeOldLoopEnd = oldLoopEnd;
    v.xfadeOldLoopFade = v.loopFade;
    v.relXfadeLength = static_cast<int>(std::max(0.0, xfadeMs) * sampleRate_ / 1000.0);
    v.relXfadeCurve = static_cast<uint8_t>(releaseCurve_);
    v.relXfadeLeft = v.relXfadeLength;
    // The render loop ramps this 0 -> 1 over the crossfade; a zero-length
    // crossfade swaps instantly, as authored.
    v.releaseGain = v.relXfadeLength > 0 ? 0.0f : 1.0f;
    // A coded attack goes on being read through the window it was read
    // through, which becomes the voice's other one; the release takes the
    // first.
    if (oldBuf != nullptr && oldBuf->coded != nullptr) v.window ^= 1u;
  } else {
    v.releaseGain = 1.0f;
    v.xfadeBuf = nullptr;
    v.relXfadeLength = 0;
    v.relXfadeLeft = 0;
  }
  if (relBuf != nullptr && relBuf->numFrames > 0) {
    // A real release sample: swap the backing store and play from its head.
    // The playback ratio carries over unchanged — the release is the same
    // pipe at the same pitch, so it must be resampled identically.
    // At its own pitch. The ratio so far tunes the ATTACK's recording to the
    // pipe; a release is its own file, recorded -- or measured -- at a pitch
    // and a rate of its own, and played at the attack's speed it sounded
    // off by the difference (#90: the release "at a different pitch" on a
    // Tromba and a Trumpet). Rescaled by the two recorded pitches and rates;
    // the attack, fading out under it, keeps its speed.
    double scale = 1.0;
    const auto& att = v.layer->attacks;
    const double attackHz =
        v.attackIndex >= 0 && static_cast<size_t>(v.attackIndex) < att.size()
            ? att[static_cast<size_t>(v.attackIndex)].sample.resolvedPitchHz
            : 0.0;
    const double releaseHz = v.layer->releases[static_cast<size_t>(chosen)].sample.resolvedPitchHz;
    if (attackHz > 0.0 && releaseHz > 0.0) scale *= attackHz / releaseHz;
    if (oldBuf != nullptr && oldBuf->sampleRate > 0.0 && relBuf->sampleRate > 0.0)
      scale *= relBuf->sampleRate / oldBuf->sampleRate;
    // And by what each was retuned by at load: the attack's ratio has its
    // own divided out, the release's takes its place.
    if (oldBuf != nullptr) scale *= oldBuf->bakedRatio / relBuf->bakedRatio;
    if (scale > 0.0 && std::isfinite(scale)) {
      v.ratio *= scale;
      v.xfadeRatioScale = 1.0 / scale;
    }
    v.buffer = relBuf;
    v.sampleId = relSampleId;
    // ...unless the set ships attack, loop and release as ONE recording and
    // points the release at a marker inside it. Starting at the head then
    // replays the attack and the whole sustain: the note goes on sounding
    // for as long as the original took to reach its release, and a piece
    // piles up note on note. The organ says so in the release's load range;
    // the file says where, with a cue point.
    const ReleaseSample& row = v.layer->releases[static_cast<size_t>(chosen)];
    const bool fromMarker = row.loadStartValue > 0 || row.loadStartType > 0;
    // With no marker, the release is what follows the loop, as GrandOrgue
    // reads a pipe's own file; a file with nothing there was left out of
    // the choice at load (ReleaseSample::empty).
    v.cursor = !fromMarker ? 0.0
               : relBuf->releaseCue > 0 ? static_cast<double>(relBuf->releaseCue)
               : relBuf->loopEnd > 0 && relBuf->loopEnd < relBuf->totalFrames()
                   ? static_cast<double>(relBuf->loopEnd)
                   : 0.0;
    // In phase with the attack it follows: otherwise the two meet wherever
    // the key let go, and the crossfade cancels or adds by the timing of
    // the key (#525). Every release, as GrandOrgue aligns every release:
    // a definition that leaves PhaseAlignAutomatically off dipped or
    // swelled at the note-off by the moment the key let go (#565). The
    // attack keeps its own speed under the release; one release frame is
    // xfadeRatioScale of its frames.
    if (!independent && oldBuf != nullptr && phaseAlign_.load(std::memory_order_relaxed)) {
      const double hz = releaseHz > 0.0 ? releaseHz : attackHz;
      if (hz > 0.0 && relBuf->sampleRate > 0.0 &&
          (oldBuf->coded != nullptr || relBuf->coded != nullptr)) {
        // A coded sample is decoded on the thread that renders the voice:
        // the start is found there, before its first frame.
        v.alignPending = true;
        v.alignPeriod = relBuf->sampleRate / (hz * relBuf->bakedRatio);
      } else if (hz > 0.0 && relBuf->sampleRate > 0.0) {
        const ReleaseAlignment al =
            alignTable_.load(std::memory_order_relaxed)
                ? alignReleaseTableWith(
                      *oldBuf, [&](int64_t i, int ch) { return oldBuf->sample(i, ch); }, oldCursor,
                      oldLoopStart, oldLoopEnd, v.xfadeRatioScale, *relBuf,
                      [&](int64_t i, int ch) { return relBuf->sample(i, ch); }, v.cursor)
                : alignRelease(*oldBuf, oldCursor, oldLoopStart, oldLoopEnd, v.xfadeRatioScale,
                               *relBuf, v.cursor, relBuf->sampleRate / (hz * relBuf->bakedRatio));
        // A whole frame: a tail between frames reads every frame through the
        // interpolator for its whole life, even at its recorded pitch, and
        // tails are most of what a fast passage sounds. Half a frame is
        // 10 us at 48 kHz, inside the crossfade.
        if (al.aligned) v.cursor += std::round(al.offset);
        if (logging) {
          ev.aligned = al.aligned;
          ev.alignFrames = static_cast<float>(al.offset);
        }
      }
    }
    // GrandOrgue's scaled releases (CreateReleaseSampler). A key let go
    // during the attack: the release was recorded after a full-grown note,
    // so it is scaled down, from 0.2 at once to 1 at the attack's end, the
    // attack taken as 500 ms in the bass to 50 ms from MIDI 96.
    // An independent release is a noise of its own, played as recorded.
    if (!independent) {
      const bool shortGain = shortNoteGain_.load(std::memory_order_relaxed);
      const bool staccato = staccatoFade_.load(std::memory_order_relaxed);
      if (shortGain || staccato) {
        const double hz = releaseHz > 0.0 ? releaseHz : attackHz;
        int note = hz > 0.0 ? static_cast<int>(std::lround(69.0 + 12.0 * std::log2(hz / 440.0))) : 60;
        if (note > 133 || note <= 0) note = 60;
        const double held = static_cast<double>(heldMs);
        if (shortGain) {
          const double attackMs = note >= 96 ? 50.0 : note < 24 ? 500.0 : 500.0 + (24.0 - note) * 6.25;
          if (held < attackMs) {
            const double a = held / attackMs;
            v.releaseLevel = static_cast<float>(0.2 + 0.8 * (2.0 * a - a * a));
          }
        }
        // A staccato note: the room had no time to fill, so the release
        // fades to silence, over longer the longer the note was held.
        if (staccato && relBuf->sampleRate > 0.0) {
          const double releaseSeconds =
              std::max(0.0, static_cast<double>(relBuf->totalFrames()) - v.cursor) / relBuf->sampleRate;
          const double fullRoomMs = std::clamp(60.0 * releaseSeconds + 40.0, 100.0, 350.0);
          if (held < fullRoomMs) {
            const double fadeMs = fullRoomMs + 6000.0 * held / fullRoomMs;
            v.releaseLevelStep = static_cast<float>(v.releaseLevel / (fadeMs * sampleRate_ / 1000.0));
          }
        }
      }
    }
    // A release is a one-shot: it must not inherit the attack's loop.
    v.loopStart = -1;
    v.loopEnd = -1;
    // The voice has swapped to a different sample, so its ring has to follow.
    // Releases are the samples worth streaming: several seconds each, played
    // once, straight through, and never looped.
    const size_t slot = static_cast<size_t>(&v - voices_.data());
    if (armHere) {
      if (relBuf->streams()) armStream(slot, *relBuf, relBuf->numFrames);
      else disarmStream(slot);
    }
  }
  // No matching release sample: the voice fades from wherever it is, which
  // is what a rank without releases should do rather than cutting abruptly.
  if (logging) {
    if (v.releaseIsSample) {
      const ReleaseSample& row = v.layer->releases[static_cast<size_t>(chosen)];
      ev.releaseSampleId = relSampleId;
      ev.releaseFrames = relBuf->totalFrames();
      ev.releaseRate = relBuf->sampleRate;
      ev.startFrame = static_cast<int64_t>(v.cursor);
      ev.cueWanted = row.loadStartValue > 0 || row.loadStartType > 0;
      ev.cueFound = relBuf->releaseCue > 0;
      ev.streamed = relBuf->streams();
      ev.residentFrames = relBuf->numFrames;
    }
    const size_t head = releaseHead_.load(std::memory_order_relaxed);
    if (head - releaseTail_.load(std::memory_order_acquire) >= kReleaseRing) {
      releaseDropped_.fetch_add(1, std::memory_order_relaxed);
    } else {
      releaseRing_[head % kReleaseRing] = ev;
      releaseHead_.store(head + 1, std::memory_order_release);
    }
  }
}

int64_t VoiceEngine::takeReleaseEvents(std::vector<ReleaseEvent>& out) {
  const size_t head = releaseHead_.load(std::memory_order_acquire);
  size_t tail = releaseTail_.load(std::memory_order_relaxed);
  for (; tail != head; ++tail) out.push_back(releaseRing_[tail % kReleaseRing]);
  releaseTail_.store(tail, std::memory_order_release);
  return releaseDropped_.exchange(0, std::memory_order_relaxed);
}

// Interior fast path: all four Hermite taps are in range, so the per-tap
// bounds checks and channel clamp in SampleBuffer::sample() are dead weight.
// This is the whole inner loop of the engine — at 2000 voices it runs ~25
// million times a second — so hoisting the checks out of it is worth more
// than vectorising the arithmetic, which is gather-bound rather than
// compute-bound.
namespace {
template <typename T>
inline float readInterior(const T* frames, int channels, int channel, int64_t i,
                          float t) {
  const T* p = frames + (i - 1) * channels + channel;
  return hermite(static_cast<float>(p[0]), static_cast<float>(p[channels]),
                 static_cast<float>(p[2 * channels]),
                 static_cast<float>(p[3 * channels]), t);
}
// Packed twenty-bit samples: the four taps are four decoded values, not four
// neighbours in an array.
template <>
inline float readInterior<Pcm20>(const Pcm20* frames, int channels, int channel,
                                 int64_t i, float t) {
  const size_t base = static_cast<size_t>((i - 1) * channels + channel);
  const size_t step = static_cast<size_t>(channels);
  return hermite(static_cast<float>(pcm20At(frames, base)),
                 static_cast<float>(pcm20At(frames, base + step)),
                 static_cast<float>(pcm20At(frames, base + 2 * step)),
                 static_cast<float>(pcm20At(frames, base + 3 * step)), t);
}
} // namespace

// The resident format is decided once per voice per block, here, so nothing
// below it pays for the choice.
void VoiceEngine::alignPendingRelease(Voice& v, DecodeScratch& scratch) {
  v.alignPending = false;
  const SampleBuffer* ob = v.xfadeBuf;
  const SampleBuffer* rb = v.buffer;
  if (ob == nullptr || rb == nullptr || windows_.empty()) return;
  const size_t index = static_cast<size_t>(&v - voices_.data());
  const DecodedWindow* a = &windows_[index * 2];
  const DecodedWindow* b = &windows_[index * 2 + 1];
  // Each buffer answers as SampleBuffer::sample() does; a coded one from the
  // voice's windows and the thread's blocks.
  const auto reader = [&](const SampleBuffer& buf) {
    return [&buf, a, b, &scratch](int64_t i, int ch) -> float {
      if (buf.coded == nullptr) return buf.sample(i, ch);
      if (i < 0 || i >= buf.numFrames) return 0.0f;
      return static_cast<float>(codedValue(*buf.coded, a, b, i, ch, scratch)) * buf.pcmScale;
    };
  };
  const ReleaseAlignment al =
      alignTable_.load(std::memory_order_relaxed)
          ? alignReleaseTableWith(*ob, reader(*ob), v.xfadeOldCursor, v.xfadeOldLoopStart,
                                  v.xfadeOldLoopEnd, v.xfadeRatioScale, *rb, reader(*rb), v.cursor)
          : alignReleaseWith(*ob, reader(*ob), v.xfadeOldCursor, v.xfadeOldLoopStart,
                             v.xfadeOldLoopEnd, v.xfadeRatioScale, *rb, reader(*rb), v.cursor,
                             v.alignPeriod);
  if (al.aligned) v.cursor += std::round(al.offset);  // a whole frame, as above
}

void VoiceEngine::renderVoice(Voice& v, float* const* out, int numChannels,
                              int numFrames, int thread, int frameOffset) {
  const size_t index = static_cast<size_t>(&v - voices_.data());
  DecodeScratch* const scratch =
      thread >= 0 && static_cast<size_t>(thread) < decodeScratch_.size()
          ? decodeScratch_[static_cast<size_t>(thread)].get()
          : nullptr;
  // The setup the audio thread left for this voice's first render.
  if (v.pending != 0) settleVoice(v, true);
  if (v.alignPending) {
    if (scratch != nullptr) alignPendingRelease(v, *scratch);
    else v.alignPending = false;
  }
  // A voice started part-way into the block begins there: what comes before
  // its note-on stays as it was.
  if (v.delayFrames > 0) {
    const int skip = std::min(v.delayFrames, numFrames);
    v.delayFrames -= skip;
    if (skip >= numFrames) return;
    constexpr int kMaxChannels = 16;
    float* shifted[kMaxChannels];
    const int channels = std::min(numChannels, kMaxChannels);
    for (int c = 0; c < channels; ++c) shifted[c] = out[c] + skip;
    renderVoice(v, shifted, channels, numFrames - skip, thread, frameOffset + skip);
    return;
  }
  const bool meter = meterSlices_ > 0 && static_cast<int>(index % static_cast<size_t>(meterSlices_)) == meterSlice_;
  const float tilt = windTiltFor(v);
  if (!v.shelf && !meter && tilt == 0.0f && v.windTiltWas == 0.0f) {
    renderVoiceRaw(v, index, out, numChannels, numFrames, scratch);
    return;
  }
  const int group = (tilt != 0.0f || v.windTiltWas != 0.0f) && !v.shelf && !meter
                        ? tiltGroupFor(v, thread, frameOffset + numFrames)
                        : -1;
  renderVoiceNow(v, index, out, numChannels, numFrames, thread, scratch, meter, tilt, group, frameOffset);
}

float VoiceEngine::windTiltFor(const Voice& v) const {
  if (windBrightness_ <= 0.0f || v.windIndex < 0 || windMods_ == nullptr || v.windIndex >= windCount_) return 0.0f;
  // A tail keeps the wind it last spoke with, as its level does.
  const float amp = v.phase == VoicePhase::Release
                        ? v.heldWindAmp
                        : windForPipe(windModFor(v.windIndex), v.windAmpDepth, v.windPitchDepth).ampMul;
  float t = std::clamp((amp - 1.0f) * windBrightness_, -0.6f, 0.6f);
  // Experiment: a tail's tilt goes to none with its pitch.
  if (xTailRest() > 0 && v.phase == VoicePhase::Release && v.restLeft != -1)
    t = v.restLeft > 0 ? t * static_cast<float>(v.restLeft) / static_cast<float>(xTailRest()) : 0.0f;
  return std::fabs(t) < 1.0e-3f ? 0.0f : t;
}

// A shelved voice, or a voice the meters measure this block, is rendered
// alone into this thread's buffer, a chunk at a time, passed through its shelf
// channel by channel and added to the output. A metered voice keeps its peak.
void VoiceEngine::renderVoiceNow(Voice& v, size_t index, float* const* out, int numChannels,
                                 int numFrames, int thread, DecodeScratch* scratch, bool meter, float tilt,
                                 int tiltGroup, int frameOffset) {
  std::vector<float>* buf =
      thread >= 0 && static_cast<size_t>(thread) < shelfScratch_.size()
          ? shelfScratch_[static_cast<size_t>(thread)].get()
          : nullptr;
  if (buf == nullptr || numChannels > numChannels_) {
    renderVoiceRaw(v, index, out, numChannels, numFrames, scratch);
    return;
  }
  constexpr int kMaxChannels = 16;
  const int channels = std::min(numChannels, kMaxChannels);
  float* planes[kMaxChannels];
  for (int c = 0; c < channels; ++c) planes[c] = buf->data() + static_cast<size_t>(c) * kShelfChunk;
  const ShelfFigures& f = shelfFigures_[index];
  const int sections = v.shelf ? f.count : 0;
  float peak = v.meterPeak;
  float* const state = shelfState_.data() + index * static_cast<size_t>(numChannels_) * kShelfStates;
  for (int done = 0; done < numFrames && v.active();) {
    const int n = std::min(kShelfChunk, numFrames - done);
    for (int c = 0; c < channels; ++c) std::fill(planes[c], planes[c] + n, 0.0f);
    renderVoiceRaw(v, index, planes, channels, n, scratch);
    // The wind's tilt (#1322): the part above the low-pass, more or less of
    // it, ramped across the block from where it stood.
    // In a shared group (setChestTilt) the pipe adds its sound times the ramp's
    // start and times its slope to the group's planes, and the group is
    // filtered once after the render. A pipe that started late in the block
    // ramps from there: its start is moved back by the frames before it.
    if (tiltGroup >= 0) {
      const float step = (tilt - v.windTiltWas) / static_cast<float>(numFrames);
      const float start = v.windTiltWas - step * static_cast<float>(frameOffset);
      for (int c = 0; c < std::min(channels, 2); ++c) {
        const float* x = planes[c];
        float* cs = tiltPlane(thread, tiltGroup, 0, c) + frameOffset + done;
        float* ds = tiltPlane(thread, tiltGroup, 1, c) + frameOffset + done;
        if (step == 0.0f) {
          for (int i = 0; i < n; ++i) cs[i] += start * x[i];
        } else {
          for (int i = 0; i < n; ++i) {
            cs[i] += start * x[i];
            ds[i] += step * x[i];
          }
        }
      }
    } else if (tilt != 0.0f || v.windTiltWas != 0.0f)
      for (int c = 0; c < std::min(channels, 2); ++c) {
        float* x = planes[c];
        float lp = v.windTiltLp[c];
        const float a = windTiltCoef_;
        const float step = (tilt - v.windTiltWas) / static_cast<float>(numFrames);
        float t = v.windTiltWas + step * static_cast<float>(done);
        for (int i = 0; i < n; ++i) {
          lp += a * (x[i] - lp);
          t += step;
          x[i] += t * (x[i] - lp);
        }
        v.windTiltLp[c] = std::fabs(lp) < 1.0e-20f ? 0.0f : lp;
      }
    for (int c = 0; c < channels; ++c) {
      // Every section but the last filters the plane in place; the last adds
      // to the output. Metered, the last one stays in place too, and the
      // plane is measured and added below.
      float* x = planes[c];
      float* y = out[c] + done;
      // Only the wind's tilt: the plane as it is.
      if (sections == 0 && !meter) {
        for (int i = 0; i < n; ++i) y[i] += x[i];
        continue;
      }
      for (int s = 0; s < sections; ++s) {
        const ShelfSection& q = f.section[s];
        float* z = state + c * kShelfStates + s * 2;
        float z1 = z[0], z2 = z[1];
        if (s + 1 < sections || meter) {
          for (int i = 0; i < n; ++i) {
            const float in = x[i];
            const float o = q.b0 * in + z1;
            z1 = q.b1 * in - q.a1 * o + z2;
            z2 = q.b2 * in - q.a2 * o;
            x[i] = o;
          }
        } else {
          for (int i = 0; i < n; ++i) {
            const float in = x[i];
            const float o = q.b0 * in + z1;
            z1 = q.b1 * in - q.a1 * o + z2;
            z2 = q.b2 * in - q.a2 * o;
            y[i] += o;
          }
        }
        // A dying tail leaves the state far below hearing: let it be silent
        // there, short of the denormals.
        if (std::fabs(z1) < 1.0e-20f) z1 = 0.0f;
        if (std::fabs(z2) < 1.0e-20f) z2 = 0.0f;
        z[0] = z1;
        z[1] = z2;
      }
      if (meter) {
        for (int i = 0; i < n; ++i) {
          y[i] += x[i];
          peak = std::max(peak, std::fabs(x[i]));
        }
      }
    }
    done += n;
  }
  if (meter) v.meterPeak = peak;
  v.windTiltWas = tilt;
}

void VoiceEngine::renderVoiceRaw(Voice& v, size_t index, float* const* out, int numChannels,
                                 int numFrames, DecodeScratch* scratch) {
  // A coded sample is read through the voice's windows, decoded with this
  // thread's scratch. Without them it cannot sound.
  if (v.buffer != nullptr && v.buffer->coded != nullptr) {
    if (scratch == nullptr || windows_.empty()) {
      v.phase = VoicePhase::Idle;
      disarmStream(index);
      return;
    }
    // Its windows hold the sample's own width, as a plain sample does.
    if (v.buffer->coded->bitDepth <= 16)
      renderVoiceFrom<int16_t, true>(v, index, out, numChannels, numFrames, scratch);
    else
      renderVoiceFrom<Pcm24, true>(v, index, out, numChannels, numFrames, scratch);
    if (v.buffer->streams()) publishReadPosition(index, v);
    fallReleaseLevel(v, index, numFrames);
    return;
  }
  // Twenty-bit storage is tested before the others: it is compact too, and a
  // 20-bit buffer read as 16-bit counts sounds like noise.
  if (v.buffer != nullptr && v.buffer->packed20())
    renderVoiceFrom<Pcm20, false>(v, index, out, numChannels, numFrames, scratch);
  else if (v.buffer != nullptr && v.buffer->wide())
    renderVoiceFrom<Pcm24, false>(v, index, out, numChannels, numFrames, scratch);
  else if (v.buffer != nullptr && v.buffer->compact())
    renderVoiceFrom<int16_t, false>(v, index, out, numChannels, numFrames, scratch);
  else
    renderVoiceFrom<float, false>(v, index, out, numChannels, numFrames, scratch);
  // Only a streaming sample has a ring to tell where it reads.
  if (v.buffer != nullptr && v.buffer->streams()) publishReadPosition(index, v);
  fallReleaseLevel(v, index, numFrames);
}

void VoiceEngine::fallReleaseLevel(Voice& v, size_t index, int numFrames) {
  if (v.releaseLevelStep <= 0.0f || v.phase != VoicePhase::Release) return;
  v.releaseLevel -= v.releaseLevelStep * static_cast<float>(numFrames);
  if (v.releaseLevel <= 0.0f) {
    v.releaseLevel = 0.0f;
    v.phase = VoicePhase::Idle;
    disarmStream(index);
  }
}

template <typename T, bool Coded>
void VoiceEngine::renderVoiceFrom(Voice& v, size_t voiceIndex,
                                  float* const* out, int numChannels,
                                  int numFrames, DecodeScratch* scratch) {
  const SampleBuffer& buf = *v.buffer;
  // The resident head, and the whole file. They are the same length unless
  // this sample streams, which is the only difference between the two modes:
  // per ADR-004 the voice path below does not otherwise know or care.
  const int64_t resident = buf.numFrames;
  const int64_t total = buf.totalFrames();
  const bool streaming = total > resident;
  const double fadeStep =
      1.0 / std::max(1.0, kReleaseFadeSeconds * sampleRate_);
  // Where the resident frames are read: the buffer, or for a coded sample
  // the window that holds them, its frames counted from `fbase`. hold() below
  // points these at the window.
  const T* frames = nullptr;
  int64_t fbase = 0;
  int64_t winEnd = Coded ? 0 : resident;
  if constexpr (!Coded) frames = storageOf<T>(buf);
  const SplitRiceStream* const coded = Coded ? buf.coded.get() : nullptr;
  DecodedWindow* const wins = Coded ? &windows_[voiceIndex * 2] : nullptr;
  const int bufChannels = buf.numChannels;
  // The wind, read once per voice per block rather than per sample: the
  // pressure moves on the order of tenths of a second and the inner loop runs
  // twenty-five million times a second.
  WindMod wind = windForPipe(windModFor(v.windIndex), v.windAmpDepth, v.windPitchDepth);
  if (v.phase == VoicePhase::Release) {
    wind.ampMul = v.heldWindAmp;
    wind.pitchRatio = v.heldWindPitch;
  } else {
    // The wind sway rides on the wind's own pitch, and a tail keeps where it
    // was as it does that. Constant across the block, so the voice keeps its
    // straight runs.
    if (swayRatios_ != nullptr && v.swayIndex >= 0 && v.swayIndex < swayCount_)
      wind.pitchRatio *= swayRatios_[v.swayIndex];
    // Pipe drift, the same way: the pipe's own wander, a step a block.
    if (v.driftWalk.on() && numFrames > 0) {
      v.driftWalk.step(static_cast<double>(numFrames) / sampleRate_);
      wind.pitchRatio *= std::exp2(v.driftCents * v.driftWalk.percent() / 120000.0);
    }
    // The organ's pitch control, from where it stood when the pipe started:
    // a detune slider, or a key's pitch settling once it is down (#828).
    // Nothing at all while the control has not moved, so the pipe renders
    // exactly as it started.
    if (pitchValues_ != nullptr && v.pitchIndex >= 0 && v.pitchIndex < pitchCount_) {
      const int now = pitchValues_[v.pitchIndex];
      if (now != v.pitchFrom)
        wind.pitchRatio *= std::max(v.pitchFloor, 1.0 + (now - v.pitchFrom) * v.pitchPerUnit);
    }
    v.heldWindAmp = wind.ampMul;
    v.heldWindPitch = wind.pitchRatio;
  }
  // A tail keeps the shades' level of its last speaking block: the bus
  // filter applies the level now, so the tail is scaled by then over now.
  if (enclosureLevels_ != nullptr && v.busIndex >= 0 && v.busIndex < enclosureCount_) {
    const float now = enclosureLevels_[v.busIndex];
    if (v.phase != VoicePhase::Release) v.heldEnclosureLevel = now;
    else if (v.heldEnclosureLevel > 0.0f && now > 1.0e-4f) wind.ampMul *= v.heldEnclosureLevel / now;
  }
  // The player's live levels, once per voice per block like the wind; held
  // tails follow them too. Nothing at all while every fader is at full.
  if (liveRankGains_ != nullptr) wind.ampMul *= liveGainFor(v);
  // The organ's layer level, the same way: a mixer slider, a blower level, a
  // tremulant's crossfade between its two recordings (#765).
  if (layerLevels_ != nullptr && v.levelIndex >= 0 && v.levelIndex < layerLevelCount_)
    wind.ampMul *= layerLevels_[v.levelIndex];
  // The voicing's level, which moves toward a new one a block at a time
  // after a change (retargetVoicing). Nothing for a pipe nobody has voiced.
  if (v.voicingGain != v.voicingTarget) {
    v.voicingGain += (v.voicingTarget - v.voicingGain) * voicingStep_;
    if (std::fabs(v.voicingTarget - v.voicingGain) < 1.0e-4f) v.voicingGain = v.voicingTarget;
  }
  if (v.voicingGain != 1.0f) wind.ampMul *= v.voicingGain;
  // On the grid the runs make their positions on at once (SimdRun.h), and
  // the voice's position with it: a tremulant's steps leave it off.
  // A step within a twentieth of a cent of the recorded pitch is the
  // recorded pitch: the voice plays its frames as they are stored.
  double wanted = v.ratio * wind.pitchRatio;
  if (std::fabs(wanted - 1.0) < kUnitySnap) wanted = 1.0;
  // Experiment (MP_X_TAIL_REST): a release sample past its crossfade goes
  // back to its recorded pitch along a straight ramp and lands on a whole
  // frame, from where it plays its frames as they are stored.
  if (xTailRest() > 0 && v.phase == VoicePhase::Release && v.releaseIsSample && v.xfadeBuf == nullptr &&
      numFrames > 0) {
    const double rest = static_cast<double>(xTailRest());
    if (v.restLeft == -1) {
      v.restLeft = xTailRest();
      const bool whole = v.cursor == std::floor(v.cursor);
      v.restTarget = std::fabs(v.ratio - 1.0) < kUnitySnap && !(wanted == 1.0 && whole)
                         ? std::round(v.cursor + rest * (wanted + 1.0) * 0.5)
                         : -1.0;
    }
    if (v.restLeft == -2) {
      const double at = std::round(v.cursor);
      if (std::fabs(v.cursor - at) < 1.0e-3) v.cursor = at;
      v.restLeft = 0;
    } else if (v.restLeft > 0) {
      const double left = static_cast<double>(v.restLeft);
      double step = wanted;
      if (v.restTarget >= 0.0) {
        if (v.restLeft <= numFrames) {
          step = (std::round(v.cursor + static_cast<double>(numFrames)) - v.cursor) / static_cast<double>(numFrames);
        } else {
          const double from = 2.0 * (v.restTarget - v.cursor) / left - 1.0;
          step = from + (1.0 - from) * static_cast<double>(numFrames) / (2.0 * left);
        }
        if (std::fabs(step - 1.0) > 0.02) {
          step = wanted;
          v.restTarget = -1.0;
        }
      }
      wanted = step;
      if (v.restLeft <= numFrames) {
        v.restLeft = v.restTarget >= 0.0 ? -2 : 0;
        if (v.restTarget >= 0.0) v.heldWindPitch = 1.0 / v.ratio;
      } else {
        v.restLeft -= numFrames;
      }
    }
  }
  const double windRatio = simd::onGrid(wanted);
  v.cursor = simd::onGrid(v.cursor);
  // The tremulant, as a ramp across the block. Its own value is a signed
  // swing in -1..1; this pipe's depths turn that into a gain and a pitch.
  const TremMod trem = tremModFor(v.tremIndex);
  float tremPhase = trem.ampStart;
  // Whether the tremulant moves anything in this block. A pipe that stands
  // under a tremulant is under it whether it is drawn or not, and most pipes
  // of most organs do: with the tremulant at rest its swing is zero from one
  // end of the block to the other, and the voice sounds exactly as one with
  // no tremulant. Treating it as one keeps it on the straight runs and spares
  // a pow() per frame. Before this, every such voice took the per-frame path
  // for as long as it sounded.
  bool tremMoving = v.tremIndex >= 0 &&
                          (trem.ampStart != 0.0f || trem.ampStep != 0.0f ||
                           trem.pitchStart != 0.0 || trem.pitchStep != 0.0);
  // The pitch the tremulant gives this pipe, as a ratio that is multiplied on
  // from one frame to the next. Its swing is a straight line across the block
  // in semitones, which is a geometric one in ratio: two pow() for the block
  // give every frame's ratio exactly, where one pow() per frame gave it at an
  // eighth of the engine's time with a tremulant running.
  double tremRatio = 1.0;
  double tremRatioStep = 1.0;
  if (tremMoving) {
    tremRatio = std::pow(2.0, v.tremPitchDepth * trem.pitchStart / 12.0);
    tremRatioStep = std::pow(2.0, v.tremPitchDepth * trem.pitchStep / 12.0);
  }
  // The level the tremulant swings this pipe by, frame by frame: 1 + depth x
  // phase, the phase moving by a step a frame.
  float ampDepth = tremMoving ? v.tremAmpDepth : 0.0f;
  float ampStep = trem.ampStep;
  // The drift of this pipe's share of the tremulant (#806). The depth moves
  // from one block to the next and is ramped across the block with the
  // swing, so the level and the pitch follow it without a step.
  if (tremMoving && v.tremWalk.on() && numFrames > 0) {
    const double m0 = v.tremWalk.multiplier();
    const double m1 = v.tremWalk.step(static_cast<double>(numFrames) / sampleRate_);
    const float n = static_cast<float>(numFrames);
    const float d0 = v.tremAmpDepth * static_cast<float>(m0) * tremPhase;
    const float d1 = v.tremAmpDepth * static_cast<float>(m1) * (tremPhase + trem.ampStep * n);
    ampDepth = 1.0f;
    tremPhase = d0;
    ampStep = (d1 - d0) / n;
    const double p0 = v.tremPitchDepth * m0 * trem.pitchStart;
    const double p1 = v.tremPitchDepth * m1 *
                      (trem.pitchStart + trem.pitchStep * static_cast<double>(numFrames));
    tremRatio = std::pow(2.0, p0 / 12.0);
    tremRatioStep = std::pow(2.0, (p1 - p0) / static_cast<double>(numFrames) / 12.0);
  }
  // The attack's emphasis, while it lasts: folded into that same ramp, so
  // every path that follows a tremulant's level follows it too. Over the
  // block the level goes in a straight line from what the tremulant and the
  // emphasis make together at its start to what they make at its end. A
  // pipe with none takes none of this, and sounds as before to the bit.
  if (v.attackLeft > 0 && numFrames > 0) {
    const float total = static_cast<float>(v.attackTotal);
    const int after = std::max(0, v.attackLeft - numFrames);
    const float e0 = 1.0f + v.attackBoost * static_cast<float>(v.attackLeft) / total;
    const float e1 = 1.0f + v.attackBoost * static_cast<float>(after) / total;
    const float t0 = 1.0f + ampDepth * tremPhase;
    const float t1 = 1.0f + ampDepth * (tremPhase + ampStep * static_cast<float>(numFrames));
    const float f0 = t0 * e0;
    const float f1 = t1 * e1;
    ampDepth = 1.0f;
    tremPhase = f0 - 1.0f;
    ampStep = (f1 - f0) / static_cast<float>(numFrames);
    tremMoving = true;
    v.attackLeft = after;
  }
  // The block's level -- the wind, the live faders, the layer level, the
  // voicing -- as a ramp from where the last block ended (#1121). Held for
  // the block, a level that moves from one block to the next steps at every
  // block boundary: a tremulant an organ makes with its wind, or a level
  // control following a pressure, crackled at the block rate. Folded into
  // the same ramp as the tremulant and the emphasis. A voice whose level has
  // not moved takes none of this, and sounds as before to the bit.
  if (numFrames > 0) {
    const float now = wind.ampMul;
    const float last = v.blockLevel;
    v.blockLevel = now;
    const float top = std::max(last, now);
    if (last >= 0.0f && top > 0.0f && std::fabs(now - last) > kLevelRampThreshold * top) {
      const float n = static_cast<float>(numFrames);
      const float t0 = 1.0f + ampDepth * tremPhase;
      const float t1 = 1.0f + ampDepth * (tremPhase + ampStep * n);
      const float f0 = t0 * last / top;
      const float f1 = t1 * now / top;
      wind.ampMul = top;
      ampDepth = 1.0f;
      tremPhase = f0 - 1.0f;
      ampStep = (f1 - f0) / n;
      tremMoving = true;
    }
  }
  // Folded in once rather than applied per tap. For Float32 this is 1.0f and
  // the multiply below is the one the gain needed anyway.
  // A release sample sounds at its own level, which is 1 unless a GrandOrgue
  // release technique lowered it (Voice::releaseLevel).
  const float storeScale =
      storageScale(buf) * (v.phase == VoicePhase::Release && v.releaseIsSample ? v.releaseLevel : 1.0f);

  // One raw count of the voice's sample, and four of them interpolated, for
  // the reads off the interior: a coded sample answers from either window,
  // or from the thread's blocks.
  const auto raw = [&](int64_t f, int ch) -> float {
    if constexpr (Coded)
      return static_cast<float>(codedValue(*coded, wins, wins + 1, f, ch, *scratch));
    else
      return rawSample<T>(buf, f, ch);
  };
  const auto interp = [&](double p, int ch) -> float {
    if constexpr (Coded) {
      const auto k = static_cast<int64_t>(p);
      const auto t = static_cast<float>(p - static_cast<double>(k));
      return hermite(raw(k - 1, ch), raw(k, ch), raw(k + 1, ch), raw(k + 2, ch), t);
    } else {
      return readInterpolated<T>(buf, p, ch);
    }
  };

  // A stereo sample coded in lanes (Light compression) at its recorded pitch:
  // the group of frames the voice is about to mix is decoded into this
  // thread's scratch and mixed from there. A whole block decoded into the
  // voice's window at once was sixteen audio blocks of frames written to
  // memory and read back later, every voice of a chord in the same block.
  static const bool xLaneStream = xEnv("MP_X_LANE_STREAM", 1) != 0;
  bool laneOK = false;
  if constexpr (Coded)
    laneOK = xLaneStream && scratch != nullptr && bufChannels == 2 && coded->channels == 2 &&
             coded->shifts.empty() && voiceIndex < laneCarry_.size();
  LaneCarry* const carry = laneOK ? &laneCarry_[voiceIndex] : nullptr;
  float* const carryValues = laneOK ? laneCarryValues_.data() + voiceIndex * kLaneCarryFloats + 8 : nullptr;
  const auto laneGroup = [&](int64_t f) -> const DecodeScratch::Group* {
    if constexpr (Coded) {
      constexpr int64_t kGroupFrames = kSplitRiceGroupFrames;
      constexpr auto kBlockFrames = static_cast<int64_t>(kSplitRiceBlockFrames);
      const int64_t first = f - f % kGroupFrames;
      for (const auto& g : scratch->groups)
        if (g.serial == coded->serial && g.first == first) return &g;
      DecodeScratch::Group& g = scratch->groups[scratch->nextGroup];
      scratch->nextGroup ^= 1;
      g.serial = 0;
      int got = 0;
      if (!decodeSplitRiceLanesGroup(*coded, static_cast<size_t>(first / kBlockFrames),
                                     static_cast<int>((first % kBlockFrames) / kGroupFrames), wins[0].lanes,
                                     g.values(), &got))
        return nullptr;
      // Nothing of the group before stays past a short one's end.
      std::fill(g.values() + 2 * got, g.values() + 2 * kGroupFrames + 16, 0.0f);
      g.serial = coded->serial;
      g.first = first;
      g.frames = got;
      return &g;
    } else {
      (void)f;
      return nullptr;
    }
  };

  // A coded stereo sample's window, moved on to hold what this block plays
  // before anything reads it: the release's level below and the runs find
  // the frames there, a group at a time (holdFrames).
  if constexpr (Coded) {
    static const bool xGroupWindows = xEnv("MP_X_GROUP_WINDOWS", 0) != 0;
    if (xGroupWindows && !laneOK && scratch != nullptr && v.xfadeBuf == nullptr && windRatio > 0.0 &&
        coded->channels == 2 && coded->shifts.empty()) {
      const auto p = static_cast<int64_t>(v.cursor);
      int64_t last = p + static_cast<int64_t>(windRatio * static_cast<double>(numFrames)) + kHoldAhead;
      if (v.phase != VoicePhase::Release && v.loops()) last = std::min(last, v.loopEnd - 1);
      last = std::min(last, resident - 1);
      if (p >= 1 && last > p) holdFrames(wins[v.window], *coded, p - 1, last, *scratch);
    }
  }

  // Where frame f of such a sample lies decoded: in what the voice kept of
  // its last group, or in a group of this thread's scratch, decoded now.
  struct LaneSpan {
    const float* data = nullptr;
    int64_t first = 0;
    int frames = 0;
    bool scratch = false;
  };
  const auto laneSpan = [&](int64_t f) -> LaneSpan {
    if (carry != nullptr && carry->serial == buf.coded->serial && f >= carry->first && f < carry->first + carry->frames)
      return {carryValues, carry->first, carry->frames, false};
    const DecodeScratch::Group* g = laneGroup(f);
    if (g == nullptr) return {};
    return {g->values(), g->first, g->frames, true};
  };

  // A release tail heard below the cutoff for a twentieth of a second ends.
  // Its level is read from sixteen frames across what this block will play,
  // at the level they will be played at.
  // A tail heard at least four times the cutoff is read again 20 ms later,
  // sixteen times the cutoff 40 ms later: a fall that steep takes longer.
  if (v.loudFrames > 0) v.loudFrames -= numFrames;
  static const int xCutEvery = std::max(1, xEnv("MP_X_CUT_EVERY", 1));
  if (releaseCutoff_ > 0.0f && v.phase == VoicePhase::Release && v.releaseIsSample &&
      v.xfadeBuf == nullptr && v.relXfadeLeft <= 0 && v.delayFrames <= 0 && v.loudFrames <= 0 &&
      (xCutEvery == 1 || numFrames <= 0 ||
       (static_cast<int64_t>(v.cursor) / numFrames + static_cast<int64_t>(voiceIndex)) % xCutEvery == 0)) {
    const double span = windRatio * static_cast<double>(numFrames);
    const VoiceStream* st =
        streaming && voiceIndex < streams_.size() ? streams_[voiceIndex].get() : nullptr;
    const int64_t filled =
        st != nullptr && st->armed.load(std::memory_order_acquire)
            ? st->filled()
            : 0;
    float peak = 0.0f;
    bool read = false;
    for (int k = 0; k < 16; ++k) {
      const auto f = static_cast<int64_t>(v.cursor + span * (k + 0.5) / 16.0);
      if (f >= total) break;
      for (int c = 0; c < bufChannels && c < 2; ++c) {
        float x;
        if (f < resident) {
          const LaneSpan s = laneOK ? laneSpan(f) : LaneSpan{};
          x = (s.data != nullptr && f - s.first < s.frames ? s.data[(f - s.first) * 2 + c] : raw(f, c)) * storeScale;
        } else if (st != nullptr && f - st->base >= 0 && f - st->base < filled) {
          const size_t idx = st->place(f - st->base) +
                             static_cast<size_t>(std::min(c, st->channels - 1));
          x = idx < st->ring.size() ? st->ring[idx] : 0.0f;
        } else {
          continue;  // not read yet: no judgement from it
        }
        read = true;
        peak = std::max(peak, std::abs(x));
      }
    }
    if (read) {
      const float level = peak * v.gain * wind.ampMul;
      if (level < releaseCutoff_) {
        v.quietFrames += numFrames * xCutEvery;
        if (static_cast<double>(v.quietFrames) >= 0.05 * sampleRate_) {
          // Faded out, not stopped: the tail plays on under the fade a pipe
          // with no release sample is given, a tenth of a second to nothing.
          // A room decay that stops dead is heard where one that fades is not.
          v.releaseIsSample = false;
          v.releaseGain = 1.0f;
        }
      } else {
        v.quietFrames = 0;
        const double rest = level >= 16.0f * releaseCutoff_ ? 0.04 : level >= 4.0f * releaseCutoff_ ? 0.02 : 0.0;
        v.loudFrames = static_cast<int>(rest * sampleRate_);
      }
    }
  }
  // Whether this voice can have straight runs at all this block, and whether
  // they are the plain kind. A tremulant in motion moves the pitch and the
  // level every frame; its runs are given both frame by frame.
  const bool canRun = isa_ != simd::Isa::None && simd::runSupports(isa_, bufChannels) &&
                      windRatio > 0.0;
  const bool runnable = canRun && !tremMoving;
  // The end of the resident head for the vector code, and where its reads of
  // the resident frames stop: the same for a sample held whole, the end of
  // the window for a coded one.
  const int64_t runEnd = resident - simd::kRunMargin;
  int64_t readEnd = Coded ? 0 : runEnd;

  // A coded sample: makes the window the voice reads hold frames first to
  // last, and points the reads at it. Mode 1 takes the other window when it
  // holds them already -- a loop's start, kept there from the wrap before.
  // Mode 2 moves to the other window whenever this one lacks them, and keeps
  // this one: a loop's end, for the next time round.
  const auto hold = [&](int64_t first, int64_t last, int mode) -> bool {
    if constexpr (Coded) {
      const auto n = static_cast<int64_t>(coded->numFrames);
      first = std::clamp<int64_t>(first, 0, n - 1);
      last = std::clamp<int64_t>(last, first, n - 1);
      if (!wins[v.window].holds(coded, first, last)) {
        if (mode == 2 || (mode == 1 && wins[v.window ^ 1u].holds(coded, first, last)))
          v.window ^= 1u;
        DecodedWindow& w = wins[v.window];
        if (!w.holds(coded, first, last) && !holdFrames(w, *coded, first, last, *scratch))
          return false;
        // At the loop's last block, its first one decoded ahead for the wrap.
        constexpr auto kBlockFrames = static_cast<int64_t>(kSplitRiceBlockFrames);
        if (scratch->cache != nullptr && v.phase != VoicePhase::Release && v.loops() &&
            wins[v.window].block == (v.loopEnd - 1) / kBlockFrames)
          scratch->cache->want(*coded, v.loopStart / kBlockFrames);
      }
      const DecodedWindow& w = wins[v.window];
      frames = reinterpret_cast<const T*>(w.data);
      fbase = w.start;
      winEnd = w.start + w.count;
      readEnd = std::min(runEnd, winEnd - simd::kRunMargin);
    } else {
      (void)first;
      (void)last;
      (void)mode;
    }
    return true;
  };
  // The attack under a release crossfade, for the vector code: its frames,
  // the frame they start at, and its limit, short of the window's end for a
  // coded attack. False when it is not held as the release is.
  const auto oldRun = [&](const SampleBuffer& ob, const T*& data, int64_t& base,
                          double& limit) -> bool {
    if ((ob.coded != nullptr) != Coded) return false;
    if constexpr (Coded) {
      if (valueFormFor(ob.coded->bitDepth) != valueFormFor(coded->bitDepth)) return false;
      const auto o = static_cast<int64_t>(v.xfadeOldCursor);
      int64_t last = o + kHoldAhead;
      if (v.xfadeOldLoopStart >= 0 && v.xfadeOldLoopEnd > v.xfadeOldLoopStart)
        last = std::min(last, v.xfadeOldLoopEnd - 1);
      DecodedWindow& w = wins[v.window ^ 1u];
      if (!holdFrames(w, *ob.coded, o - 1, last, *scratch)) return false;
      data = reinterpret_cast<const T*>(w.data);
      base = w.start;
      limit = std::min(limit, static_cast<double>(w.start + w.count - simd::kRunMargin));
    } else {
      data = storageOf<T>(ob);
      base = 0;
    }
    return true;
  };

  // A streamed voice's ring, for the frames the per-frame path reads from
  // it: copied out a run at a time, in file order and with the wrap undone,
  // so each tap is one load. Read a sample at a time, every tap of every
  // frame and channel took a call, its checks and a division to find its
  // place: a fifth of the render thread's time on a set that streams. The
  // run holds file frames [ringLo, ringHi), all of them published; a run
  // cut short by what is published or by the file's end says so, and the
  // frames past it are silence, looked at again on the next frame.
  constexpr int kRingRun = 64;
  constexpr int kRingRunChannels = 8;
  float ringRun[kRingRun * kRingRunChannels];
  int64_t ringLo = 0;
  int64_t ringHi = 0;
  bool ringShort = false;
  int ringAt = -1;
  // Offline the frames go one at a time through streamedSample(), which waits
  // for the disk; a run would play what the streamer has not reached yet as
  // a shortfall (#1466).
  const VoiceStream* const ringSt =
      streaming && ringRunReads_ && !waitForStreams_.load(std::memory_order_relaxed) &&
              voiceIndex < streams_.size() && bufChannels <= kRingRunChannels &&
              streams_[voiceIndex]->channels == bufChannels
          ? streams_[voiceIndex].get()
          : nullptr;
  const auto gatherRing = [&](int64_t f, int at) {
    ringLo = ringHi = f;
    ringShort = true;
    ringAt = at;
    const VoiceStream& st = *ringSt;
    if (!st.armed.load(std::memory_order_acquire)) return;
    const int64_t first = f - st.base;
    if (first < 0) return;
    // Acquire: every frame below what is published was written before it.
    const int64_t end = std::min({first + kRingRun, st.filled(), total - st.base});
    if (end <= first) return;
    const int64_t lap = st.frames();
    const auto chans = static_cast<size_t>(bufChannels);
    float* dest = ringRun;
    for (int64_t o = first; o < end;) {
      const int64_t at0 = o % lap;
      const int64_t n = std::min(end - o, lap - at0);
      std::memcpy(dest, st.ring.data() + static_cast<size_t>(at0) * chans,
                  static_cast<size_t>(n) * chans * sizeof(float));
      dest += static_cast<size_t>(n) * chans;
      o += n;
    }
    ringHi = st.base + end;
    ringShort = end < first + kRingRun;
    // Read in time: a shortfall counted before is over.
    if (st.starved.load(std::memory_order_relaxed)) st.starved.store(false, std::memory_order_relaxed);
  };
  // A frame past what the run holds, as streamedSample() answers it: silence,
  // and a shortfall counted once when the frame is in the file and the
  // streamer has not reached it.
  const auto ringShortfall = [&](int64_t f) -> float {
    const VoiceStream& st = *ringSt;
    if (!st.armed.load(std::memory_order_acquire) || f - st.base < 0 || f >= total) return 0.0f;
    if (!st.starved.load(std::memory_order_relaxed) && !st.starved.exchange(true, std::memory_order_relaxed)) {
      underruns_.fetch_add(1, std::memory_order_relaxed);
      lastUnderrunMs_.store(steadyMs(), std::memory_order_relaxed);
    }
    return 0.0f;
  };

  for (int i = 0; i < numFrames; ++i) {
    if (v.phase == VoicePhase::Idle) return;

    // A straight run of a sample coded in lanes, a group at a time from this
    // thread's scratch: the same frames at the same level as the run from
    // the window, with no window decoded.
    // Experiment (MP_X_LANE_SPAN): a straight run at any pitch from the
    // groups it reads, decoded in a row into this thread's scratch and mixed
    // at once: nothing of the voice's is written to memory between blocks.
    if constexpr (Coded) {
      static const bool xLaneSpan = xEnv("MP_X_LANE_SPAN", 0) != 0;
      if (xLaneSpan && laneOK && runnable && v.xfadeBuf == nullptr && windRatio > 0.0 && windRatio < 2.0) {
        const bool release = v.phase == VoicePhase::Release;
        if (!release || v.releaseIsSample) {
          constexpr int64_t kGroupFrames = kSplitRiceGroupFrames;
          constexpr auto kBlockFrames = static_cast<int64_t>(kSplitRiceBlockFrames);
          double limit = static_cast<double>(runEnd);
          if (!release && v.loops()) limit = std::min(limit, static_cast<double>(v.loopRunEnd()));
          if (release) limit = std::min(limit, static_cast<double>(total - kReleaseEndFadeFrames));
          const auto k = static_cast<int64_t>(v.cursor);
          const int64_t first = (k - 1) - (k - 1) % kGroupFrames;
          if (k >= 1 && v.cursor < limit) {
            const double room = (limit - v.cursor) / windRatio;
            int n = numFrames - i;
            if (room < static_cast<double>(n) + 1.0) n = static_cast<int>(room) - 1;
            if (n >= kMinSimdRun) {
              const auto lastRead =
                  static_cast<int64_t>(v.cursor + windRatio * static_cast<double>(n)) + simd::kRunMargin + 1;
              float* const data = scratch->span + 8;
              int64_t held = 0;
              for (int gi = 0; gi < DecodeScratch::kSpanGroups && first + held <= lastRead; ++gi) {
                const int64_t at = first + held;
                if (at >= resident) break;
                int got = 0;
                if (!decodeSplitRiceLanesGroup(*coded, static_cast<size_t>(at / kBlockFrames),
                                               static_cast<int>((at % kBlockFrames) / kGroupFrames), wins[0].lanes,
                                               data + 2 * held, &got))
                  break;
                held += got;
                if (got < kGroupFrames) break;
              }
              if (held > 0) {
                std::fill(data + 2 * held, data + 2 * held + 32, 0.0f);
                // Every position of the run lies short of the frames held.
                const double spanRoom =
                    (static_cast<double>(first + held - simd::kRunMargin) - v.cursor) / windRatio;
                if (spanRoom < static_cast<double>(n) + 1.0) n = static_cast<int>(spanRoom) - 1;
                if (n >= kMinSimdRun && v.cursor >= static_cast<double>(first) + 1.0) {
                  if (release) {
                    v.releaseGain = 1.0f;
                    v.relXfadeLeft = 0;
                  }
                  float envReal = v.gain * wind.ampMul;
                  if (release) envReal *= v.releaseGain;
                  const float env = envReal * storeScale;
                  v.cursor = simd::renderRun(isa_, data, 2, v.cursor, windRatio, env, out, numChannels, i, n, first);
                  simdFramesHere += static_cast<uint64_t>(n);
                  i += n - 1;
                  continue;
                }
              }
            }
          }
        }
      }
    }

    if constexpr (Coded) {
      // With the level moving and the pitch at rest (the wind, a tremulant's
      // level, an attack's emphasis) each frame has its own level, as on the
      // run from the window.
      const bool levels = tremMoving && tremRatio == 1.0 && tremRatioStep == 1.0;
      if (laneOK && canRun && (!tremMoving || levels) && v.xfadeBuf == nullptr && windRatio == 1.0 &&
          v.cursor == static_cast<double>(static_cast<int64_t>(v.cursor))) {
        const bool release = v.phase == VoicePhase::Release;
        if (!release || v.releaseIsSample) {
          double limit = static_cast<double>(runEnd);
          if (!release && v.loops()) limit = std::min(limit, static_cast<double>(v.loopRunEnd()));
          if (release) limit = std::min(limit, static_cast<double>(total - kReleaseEndFadeFrames));
          if (v.cursor >= 1.0 && v.cursor < limit) {
            const double room = limit - v.cursor;
            int n = numFrames - i;
            if (levels) n = std::min({n, kTremChunk, static_cast<int>(room)});
            else if (room < static_cast<double>(n) + 1.0) n = static_cast<int>(room) - 1;
            if (n >= kMinSimdRun) {
              const auto k = static_cast<int64_t>(v.cursor);
              const LaneSpan g = laneSpan(k);
              const int take = g.data != nullptr ? static_cast<int>(std::min<int64_t>(n, g.first + g.frames - k)) : 0;
              if (take > 0) {
                if (release) {
                  v.releaseGain = 1.0f;
                  v.relXfadeLeft = 0;
                }
                if (levels) {
                  float envs[kTremChunk];
                  const float base = v.gain * wind.ampMul;
                  float phase = tremPhase;
                  for (int q = 0; q < take; ++q) {
                    float e = base;
                    e *= 1.0f + ampDepth * phase;
                    if (e < 0.0f) e = 0.0f;
                    envs[q] = e * storeScale;
                    phase += ampStep;
                  }
                  v.cursor = simd::renderRunLevels(isa_, g.data, 2, v.cursor, 1.0, envs, out, numChannels, i, take,
                                                   g.first);
                  tremPhase = phase;
                } else {
                  float envReal = v.gain * wind.ampMul;
                  if (release) envReal *= v.releaseGain;
                  const float env = envReal * storeScale;
                  v.cursor = simd::renderRun(isa_, g.data, 2, v.cursor, 1.0, env, out, numChannels, i, take, g.first);
                }
                // The block ends inside a group decoded now: the rest of the
                // group is kept for the voice's next block.
                const int64_t rest = g.first + g.frames - (k + take);
                if (g.scratch && i + take == numFrames && rest > 0) {
                  const int64_t from = std::max(g.first, k + take - 4);
                  const auto count = static_cast<size_t>(g.first + g.frames - from);
                  std::memcpy(carryValues, g.data + (from - g.first) * 2, count * 2 * sizeof(float));
                  std::fill(carryValues + count * 2, carryValues + count * 2 + 8, 0.0f);
                  *carry = {buf.coded->serial, from, static_cast<int32_t>(count)};
                }
                simdFramesHere += static_cast<uint64_t>(take);
                i += take - 1;
                continue;
              }
              // A block coded another way: its window, as before.
              laneOK = false;
            }
          }
        }
      }
    }

    // A coded sample's window holds the frames about the cursor. A looping
    // voice's are held up to the loop's end: past it the voice wraps, and
    // the window is moved where it lands.
    if constexpr (Coded) {
      const auto p = static_cast<int64_t>(v.cursor);
      int64_t last = p + kHoldAhead;
      bool want = p - 1 < resident;
      if (v.phase != VoicePhase::Release && v.loops()) {
        if (v.cursor >= static_cast<double>(v.loopEnd)) want = false;
        else last = std::min(last, v.loopEnd - 1);
      }
      if (want && !hold(p - 1, last, v.phase == VoicePhase::Release ? 0 : 1)) {
        v.phase = VoicePhase::Idle;
        if (streaming) disarmStream(voiceIndex);
        return;
      }
    }

    // A release crossfade, as two straight runs. For the length the release
    // names -- tens of milliseconds -- the tail fades in over the attack fading
    // out, and both are being read well inside their samples. Every voice of a
    // chord does this at once when the keys are let go, a frame at a time it
    // was the most expensive thing the engine did: a full organ's note-off
    // took two blocks' time on one core. Each side goes to the vector code at
    // full level into a small scratch, and the two are mixed under the ramp.
    if (runnable && numChannels <= kXfadeChannels && v.phase == VoicePhase::Release &&
        v.releaseIsSample && v.xfadeBuf != nullptr && v.relXfadeLeft > 0 &&
        v.relXfadeLength > 0) {
      const SampleBuffer& ob = *v.xfadeBuf;
      const double oldRatio = windRatio * v.xfadeRatioScale;
      const bool oldLoops = v.xfadeOldLoopEnd > v.xfadeOldLoopStart && v.xfadeOldLoopStart >= 0;
      // Short of each side's own seam, which the per-frame path reads.
      const double newLimit =
          static_cast<double>(std::min(readEnd, total - kReleaseEndFadeFrames));
      double oldLimit = static_cast<double>(ob.numFrames - simd::kRunMargin);
      if (oldLoops)
        oldLimit = std::min(oldLimit, static_cast<double>(
                                          v.xfadeOldLoopEnd - std::max<int64_t>(3, v.xfadeOldLoopFade)));
      const T* oldFrames = nullptr;
      int64_t oldBase = 0;
      if (ob.wide() == buf.wide() && ob.compact() == buf.compact() &&
          ob.packed20() == buf.packed20() && oldRun(ob, oldFrames, oldBase, oldLimit) &&
          oldRatio > 0.0 && simd::runSupports(isa_, ob.numChannels) &&
          v.cursor >= static_cast<double>(fbase) + 1.0 && v.cursor < newLimit &&
          v.xfadeOldCursor >= static_cast<double>(oldBase) + 1.0 &&
          v.xfadeOldCursor < oldLimit) {
        int n = std::min({numFrames - i, v.relXfadeLeft, kXfadeChunk});
        const double newRoom = (newLimit - v.cursor) / windRatio;
        const double oldRoom = (oldLimit - v.xfadeOldCursor) / oldRatio;
        if (newRoom < static_cast<double>(n) + 1.0) n = static_cast<int>(newRoom) - 1;
        if (oldRoom < static_cast<double>(n) + 1.0) n = static_cast<int>(oldRoom) - 1;
        if (n >= kMinSimdRun) {
          // Each side straight into the output at its own level for each
          // frame: the same ramp the per-frame path walks, in the same
          // arithmetic, the tail added before the attack on every frame as
          // there. Rendering both into scratch first and mixing them after
          // cost a clear and a pass of its own, on every voice of a chord
          // at the moment it is let go.
          const float level = v.gain * wind.ampMul;
          const float oldScale = storageScale(ob);
          const float length = static_cast<float>(v.relXfadeLength);
          const int left = v.relXfadeLeft;
          double tailSteps[kXfadeChunk];
          double attackSteps[kXfadeChunk];
          float tailLevels[kXfadeChunk];
          float attackLevels[kXfadeChunk];
          float ins[kXfadeChunk];
          float gones[kXfadeChunk];
          releaseXfadeRamp(v.relXfadeCurve, left, length, n, ins, gones);
          for (int k = 0; k < n; ++k) {
            tailLevels[k] = (level * ins[k]) * storeScale;
            attackLevels[k] = level * oldScale * gones[k];
            tailSteps[k] = windRatio;
            attackSteps[k] = oldRatio;
          }
          v.cursor = simd::renderRunPerFrame(isa_, frames, bufChannels, v.cursor, tailSteps,
                                             tailLevels, out, numChannels, i, n, fbase);
          v.xfadeOldCursor =
              simd::renderRunPerFrame(isa_, oldFrames, ob.numChannels, v.xfadeOldCursor,
                                      attackSteps, attackLevels, out, numChannels, i, n, oldBase);
          // The last frame's gain, worked out with the run's.
          v.releaseGain = ins[n - 1];
          v.relXfadeLeft = left - n;
          if (v.relXfadeLeft <= 0) v.xfadeBuf = nullptr;
          simdFramesHere += static_cast<uint64_t>(n);
          i += n - 1;
          continue;
        }
      }
    }

    // The same crossfade under a tremulant in motion. Both sides move at the
    // tremulant's pitch and sound at its level, frame by frame, so each
    // frame's step and level are worked out first, as the per-frame path
    // works them out, and both sides go to the vector code with them.
    if (canRun && tremMoving && numChannels <= kXfadeChannels &&
        v.phase == VoicePhase::Release && v.releaseIsSample && v.xfadeBuf != nullptr &&
        v.relXfadeLeft > 0 && v.relXfadeLength > 0) {
      const SampleBuffer& ob = *v.xfadeBuf;
      const bool oldLoops = v.xfadeOldLoopEnd > v.xfadeOldLoopStart && v.xfadeOldLoopStart >= 0;
      const double newLimit =
          static_cast<double>(std::min(readEnd, total - kReleaseEndFadeFrames));
      double oldLimit = static_cast<double>(ob.numFrames - simd::kRunMargin);
      if (oldLoops)
        oldLimit = std::min(oldLimit, static_cast<double>(
                                          v.xfadeOldLoopEnd - std::max<int64_t>(3, v.xfadeOldLoopFade)));
      const T* oldFrames = nullptr;
      int64_t oldBase = 0;
      if (ob.wide() == buf.wide() && ob.compact() == buf.compact() &&
          ob.packed20() == buf.packed20() && oldRun(ob, oldFrames, oldBase, oldLimit) &&
          v.xfadeRatioScale > 0.0 && simd::runSupports(isa_, ob.numChannels) &&
          v.cursor >= static_cast<double>(fbase) + 1.0 && v.cursor < newLimit &&
          v.xfadeOldCursor >= static_cast<double>(oldBase) + 1.0 &&
          v.xfadeOldCursor < oldLimit) {
        double ratios[kXfadeChunk];
        double oldRatios[kXfadeChunk];
        float levels[kXfadeChunk];
        const int want = std::min({numFrames - i, v.relXfadeLeft, kXfadeChunk});
        const float base = v.gain * wind.ampMul;
        double p = v.cursor;
        double q = v.xfadeOldCursor;
        float phase = tremPhase;
        double swing = tremRatio;
        int n = 0;
        // Every frame of the run reads short of both limits.
        for (; n < want && p < newLimit && q < oldLimit; ++n) {
          float e = base;
          e *= 1.0f + ampDepth * phase;
          if (e < 0.0f) e = 0.0f;
          levels[n] = e;
          ratios[n] = windRatio * swing;
          oldRatios[n] = ratios[n] * v.xfadeRatioScale;
          p += ratios[n];
          q += oldRatios[n];
          phase += ampStep;
          swing *= tremRatioStep;
        }
        if (n >= kMinSimdRun) {
          // Straight into the output, as above, at the tremulant's level.
          const float oldScale = storageScale(ob);
          const float length = static_cast<float>(v.relXfadeLength);
          const int left = v.relXfadeLeft;
          float tailLevels[kXfadeChunk];
          float attackLevels[kXfadeChunk];
          float ins[kXfadeChunk];
          float gones[kXfadeChunk];
          releaseXfadeRamp(v.relXfadeCurve, left, length, n, ins, gones);
          for (int k = 0; k < n; ++k) {
            tailLevels[k] = (levels[k] * ins[k]) * storeScale;
            attackLevels[k] = levels[k] * oldScale * gones[k];
          }
          v.cursor = simd::renderRunPerFrame(isa_, frames, bufChannels, v.cursor, ratios,
                                             tailLevels, out, numChannels, i, n, fbase);
          v.xfadeOldCursor =
              simd::renderRunPerFrame(isa_, oldFrames, ob.numChannels, v.xfadeOldCursor,
                                      oldRatios, attackLevels, out, numChannels, i, n, oldBase);
          // The last frame's gain, worked out with the run's.
          v.releaseGain = ins[n - 1];
          v.relXfadeLeft = left - n;
          if (v.relXfadeLeft <= 0) v.xfadeBuf = nullptr;
          tremPhase = phase;
          tremRatio = swing;
          simdFramesHere += static_cast<uint64_t>(n);
          i += n - 1;
          continue;
        }
      }
    }

    // A straight run: nothing but interpolating and mixing until the cursor
    // reaches the loop end, the end of the resident head, or the fade at the
    // end of a release. Those frames go to the vector code at once and the
    // per-frame path picks up from where the run stops -- which is why the
    // run always ends short of anything that would need it.
    if (runnable && v.xfadeBuf == nullptr) {
      const bool release = v.phase == VoicePhase::Release;
      if (!release || v.releaseIsSample) {
        double limit = static_cast<double>(readEnd);
        // Short of the loop's seam, which the per-frame path reads (atSeam).
        if (!release && v.loops()) limit = std::min(limit, static_cast<double>(v.loopRunEnd()));
        if (release)
          limit = std::min(limit, static_cast<double>(total - kReleaseEndFadeFrames));
        if (v.cursor >= static_cast<double>(fbase) + 1.0 && v.cursor < limit) {
          // One frame of slack: the positions are summed a frame at a time
          // and must not cross the limit on the last of them.
          const double room = (limit - v.cursor) / windRatio;
          int n = numFrames - i;
          if (room < static_cast<double>(n) + 1.0) n = static_cast<int>(room) - 1;
          if (n >= kMinSimdRun) {
            if (release) {
              // What the per-frame path does on every frame of a release
              // sample that is past its crossfade.
              v.releaseGain = 1.0f;
              v.relXfadeLeft = 0;
            }
            float envReal = v.gain * wind.ampMul;
            if (release) envReal *= v.releaseGain;
            const float env = envReal * storeScale;
            v.cursor = simd::renderRun(isa_, frames, bufChannels, v.cursor, windRatio, env, out,
                                       numChannels, i, n, fbase);
            simdFramesHere += static_cast<uint64_t>(n);
            i += n - 1;
            continue;
          }
        }
      }
    }

    // The same straight run under a tremulant in motion: every frame has its
    // own step and its own level, worked out here as the per-frame path works
    // them out, and the vector code is given both.
    if (canRun && tremMoving && v.xfadeBuf == nullptr) {
      const bool release = v.phase == VoicePhase::Release;
      if (!release || v.releaseIsSample) {
        double limit = static_cast<double>(readEnd);
        if (!release && v.loops()) limit = std::min(limit, static_cast<double>(v.loopRunEnd()));
        if (release)
          limit = std::min(limit, static_cast<double>(total - kReleaseEndFadeFrames));
        if (v.cursor >= static_cast<double>(fbase) + 1.0 && v.cursor < limit) {
          double ratios[kTremChunk];
          float envs[kTremChunk];
          const int want = std::min(numFrames - i, kTremChunk);
          const float base = v.gain * wind.ampMul;
          double p = v.cursor;
          float phase = tremPhase;
          double swing = tremRatio;
          int n = 0;
          // Every frame of the run reads short of the limit.
          for (; n < want && p < limit; ++n) {
            float e = base;
            e *= 1.0f + ampDepth * phase;
            if (e < 0.0f) e = 0.0f;
            envs[n] = e * storeScale;
            ratios[n] = windRatio * swing;
            p += ratios[n];
            phase += ampStep;
            swing *= tremRatioStep;
          }
          if (n >= kMinSimdRun) {
            if (release) {
              v.releaseGain = 1.0f;
              v.relXfadeLeft = 0;
            }
            // The pitch at rest and only the level moving, as under the wind:
            // one step for the run.
            if (tremRatio == 1.0 && tremRatioStep == 1.0)
              v.cursor = simd::renderRunLevels(isa_, frames, bufChannels, v.cursor, windRatio, envs,
                                               out, numChannels, i, n, fbase);
            else
              v.cursor = simd::renderRunPerFrame(isa_, frames, bufChannels, v.cursor, ratios, envs,
                                                 out, numChannels, i, n, fbase);
            tremPhase = phase;
            tremRatio = swing;
            simdFramesHere += static_cast<uint64_t>(n);
            i += n - 1;
            continue;
          }
        }
      }
    }

    // A loop's fade, as two straight runs. A fade can be most of a treble
    // loop, and a compact definition that writes none means 80 ms, so a held
    // chord spends much of its time here. The loop's own frames and the frames
    // a loop earlier each go to the vector code at their side of the ramp,
    // straight into the output, in the per-frame path's arithmetic. The last
    // frames before the seam stay with the per-frame path, which reads over it.
    if (canRun && v.phase != VoicePhase::Release && v.xfadeBuf == nullptr && v.loopFade > 0 &&
        v.loops() && v.loopEnd <= resident &&
        v.cursor >= static_cast<double>(v.loopEnd - v.loopFade) &&
        v.cursor >= static_cast<double>(fbase) + 1.0) {
      const int64_t loopLen = v.loopEnd - v.loopStart;
      double limit = static_cast<double>(std::min(readEnd, v.loopEnd - 3));
      const T* earlier = frames;
      int64_t earlierBase = fbase;
      bool held = true;
      // A coded sample: the frames a loop earlier go in the other window.
      if constexpr (Coded) {
        const int64_t x = static_cast<int64_t>(v.cursor) - loopLen;
        DecodedWindow& w =
            wins[v.window].holds(coded, x - 1, x + 2) ? wins[v.window] : wins[v.window ^ 1u];
        held = w.holds(coded, x - 1, x + 2) ||
               holdFrames(w, *coded, x - 1, x + kHoldAhead, *scratch);
        if (held) {
          earlier = reinterpret_cast<const T*>(w.data);
          earlierBase = w.start;
          limit = std::min(limit, static_cast<double>(w.start + w.count - simd::kRunMargin + loopLen));
        }
      }
      if (held && v.cursor < limit) {
        double steps[kTremChunk];
        double left[kTremChunk];
        float levels[kTremChunk];
        float ownEnvs[kTremChunk];
        float earlierEnvs[kTremChunk];
        const int want = std::min(numFrames - i, kTremChunk);
        const float base = v.gain * wind.ampMul;
        const double end = static_cast<double>(v.loopEnd);
        const double fade = static_cast<double>(v.loopFade);
        double p = v.cursor;
        float phase = tremPhase;
        double swing = tremRatio;
        int n = 0;
        // No tremulant moving and the positions exact (SimdRun.h): frame m
        // is at cursor + m * step, so the run's length is counted and the
        // fade's ramp made with no chain from one frame to the next, and both
        // runs take one step for the run. The same numbers as the loop below.
        const bool steady = !tremMoving && simd::gridExact(v.cursor, windRatio, want);
        if (steady) {
          n = std::min(want, static_cast<int>((limit - v.cursor) / windRatio) + 1);
          while (n > 0 && v.cursor + static_cast<double>(n - 1) * windRatio >= limit) --n;
          while (n < want && v.cursor + static_cast<double>(n) * windRatio < limit) ++n;
          for (int m = 0; m < n; ++m) left[m] = end - (v.cursor + static_cast<double>(m) * windRatio);
          for (int m = 0; m < n; ++m) levels[m] = base;
          p = v.cursor + static_cast<double>(n) * windRatio;
        }
        // Every frame of the run reads short of the limit. The positions and
        // the tremulant's levels go a frame after another; the fade's ramp,
        // a division a frame, is worked out after them in a loop of its own,
        // which the compiler puts in vector registers.
        for (; !steady && n < want && p < limit; ++n) {
          float e = base;
          if (tremMoving) {
            e *= 1.0f + ampDepth * phase;
            if (e < 0.0f) e = 0.0f;
            phase += ampStep;
          }
          levels[n] = e;
          left[n] = end - p;
          steps[n] = tremMoving ? windRatio * swing : windRatio;
          p += steps[n];
          if (tremMoving) swing *= tremRatioStep;
        }
        for (int m = 0; m < n; ++m) {
          const float own = loopFadeOwn(static_cast<float>(left[m] / fade));
          ownEnvs[m] = (levels[m] * own) * storeScale;
          earlierEnvs[m] = (levels[m] * (1.0f - own)) * storeScale;
        }
        if (n >= kMinSimdRun) {
          const double before = v.cursor - static_cast<double>(loopLen);
          if (steady) {
            v.cursor = simd::renderRunLevels(isa_, frames, bufChannels, v.cursor, windRatio, ownEnvs,
                                             out, numChannels, i, n, fbase);
            simd::renderRunLevels(isa_, earlier, bufChannels, before, windRatio, earlierEnvs, out,
                                  numChannels, i, n, earlierBase);
          } else {
            v.cursor = simd::renderRunPerFrame(isa_, frames, bufChannels, v.cursor, steps, ownEnvs,
                                               out, numChannels, i, n, fbase);
            simd::renderRunPerFrame(isa_, earlier, bufChannels, before, steps, earlierEnvs, out,
                                    numChannels, i, n, earlierBase);
          }
          tremPhase = phase;
          tremRatio = swing;
          simdFramesHere += static_cast<uint64_t>(n);
          i += n - 1;
          continue;
        }
      }
    }

    // A streamed release tail, as straight runs over the voice's ring. Past
    // its resident start a release is read from the ring the streamer fills,
    // and every tap of every frame went through streamedSample() and its
    // checks. In a fast passage nearly every voice is such a tail a moment
    // after its note: on a two-core computer, half of the program's time.
    // The ring is plain samples in order between its wraps, so the vector
    // code reads one lap of it as it reads a resident sample, up to what the
    // streamer has published. What lies past that, the frames whose taps
    // straddle the wrap, and the fade at the file's end, stay frame by frame.
    if (canRun && streaming && v.phase == VoicePhase::Release && v.releaseIsSample &&
        v.xfadeBuf == nullptr && voiceIndex < streams_.size()) {
      const VoiceStream& st = *streams_[voiceIndex];
      if (st.armed.load(std::memory_order_acquire) && !st.ring.empty() &&
          simd::runSupports(isa_, st.channels)) {
        const int64_t filled = st.filled();
        const double lap = static_cast<double>(st.frames());
        // The file frame held at ring[0] on the lap the cursor is on.
        const double base = static_cast<double>(st.base) +
                            lap * std::floor((v.cursor - static_cast<double>(st.base)) / lap);
        // Every tap of every frame inside what is published, inside this
        // lap, and short of the fade at the end of the file.
        const double limit =
            std::min({static_cast<double>(st.base + filled - simd::kRunMargin),
                      base + lap - static_cast<double>(simd::kRunMargin),
                      static_cast<double>(total - kReleaseEndFadeFrames)});
        if (v.cursor >= static_cast<double>(st.base) + 1.0 && v.cursor >= base + 1.0 &&
            v.cursor < limit) {
          const float* ring = st.ring.data();
          // Read in time: a shortfall counted before is over.
          if (st.starved.load(std::memory_order_relaxed)) st.starved.store(false, std::memory_order_relaxed);
          if (!tremMoving) {
            const double room = (limit - v.cursor) / windRatio;
            int n = numFrames - i;
            if (room < static_cast<double>(n) + 1.0) n = static_cast<int>(room) - 1;
            if (n >= kMinSimdRun) {
              v.releaseGain = 1.0f;
              v.relXfadeLeft = 0;
              // The ring is in real units: the level goes on as it is, with
              // no storage scale, as the per-frame path does for it.
              const float env = v.gain * wind.ampMul * v.releaseGain;
              v.cursor = base + simd::renderRun(isa_, ring, st.channels, v.cursor - base,
                                                windRatio, env, out, numChannels, i, n);
              simdFramesHere += static_cast<uint64_t>(n);
              i += n - 1;
              continue;
            }
          } else {
            double ratios[kTremChunk];
            float envs[kTremChunk];
            const int want = std::min(numFrames - i, kTremChunk);
            const float level = v.gain * wind.ampMul;
            double p = v.cursor;
            float phase = tremPhase;
            double swing = tremRatio;
            int n = 0;
            for (; n < want && p < limit; ++n) {
              float e = level;
              e *= 1.0f + ampDepth * phase;
              if (e < 0.0f) e = 0.0f;
              envs[n] = e;
              ratios[n] = windRatio * swing;
              p += ratios[n];
              phase += ampStep;
              swing *= tremRatioStep;
            }
            if (n >= kMinSimdRun) {
              v.releaseGain = 1.0f;
              v.relXfadeLeft = 0;
              v.cursor = base + simd::renderRunPerFrame(isa_, ring, st.channels, v.cursor - base,
                                                        ratios, envs, out, numChannels, i, n);
              tremPhase = phase;
              tremRatio = swing;
              simdFramesHere += static_cast<uint64_t>(n);
              i += n - 1;
              continue;
            }
          }
        }
      }
    }

    // A key let go on a pipe with no release sample: the attack fades out
    // over a tenth of a second where it is. And the last frames of a release
    // sample, faded so a file cut dead at its end does not click. Both went
    // frame by frame: in a fast passage, nine tenths of what still did. Each
    // frame's level is worked out here as the per-frame path below works it
    // out, and the vector code is given the levels.
    if (canRun && v.phase == VoicePhase::Release &&
        v.xfadeBuf == nullptr) {
      const double endFade = static_cast<double>(total - kReleaseEndFadeFrames);
      const bool fading = !v.releaseIsSample;
      const bool ending = v.releaseIsSample && v.cursor >= endFade;
      // Where the frames are read from: the resident sample, or this voice's
      // ring for a streamed tail.
      const VoiceStream* st = nullptr;
      double base = static_cast<double>(fbase);
      double limit = static_cast<double>(readEnd);
      if (ending && streaming && v.cursor >= static_cast<double>(resident) + 1.0 &&
          voiceIndex < streams_.size()) {
        st = streams_[voiceIndex].get();
        if (st->armed.load(std::memory_order_acquire) && !st->ring.empty() &&
            simd::runSupports(isa_, st->channels)) {
          // One lap of the ring, as for the straight runs above.
          const double lap = static_cast<double>(st->frames());
          base = static_cast<double>(st->base) +
                 lap * std::floor((v.cursor - static_cast<double>(st->base)) / lap);
          limit = std::min(
              static_cast<double>(st->base + st->filled() -
                                  simd::kRunMargin),
              base + lap - static_cast<double>(simd::kRunMargin));
        } else {
          st = nullptr;
        }
      }
      if ((fading || ending) && v.cursor >= base + 1.0 && v.cursor < limit &&
          (!streaming || st != nullptr || v.cursor < static_cast<double>(runEnd))) {
        double ratios[kTremChunk];
        float envs[kTremChunk];
        const int want = std::min(numFrames - i, kTremChunk);
        const float level = v.gain * wind.ampMul;
        // The ring is in real units; the resident sample in storage counts.
        const float scale = st != nullptr ? 1.0f : storeScale;
        double p = v.cursor;
        float phase = tremPhase;
        double swing = tremRatio;
        float gain = fading ? v.releaseGain : 1.0f;
        bool ends = false;
        int n = 0;
        for (; n < want && p < limit; ++n) {
          float e = level;
          if (tremMoving) {
            e *= 1.0f + ampDepth * phase;
            if (e < 0.0f) e = 0.0f;
          }
          if (fading) {
            e *= gain;
            const float next = gain - static_cast<float>(fadeStep);
            // The frame whose fade reaches nothing is not played.
            if (next <= 0.0f) {
              ends = true;
              break;
            }
            gain = next;
          } else {
            const double framesLeft = static_cast<double>(total) - p;
            if (framesLeft < static_cast<double>(kReleaseEndFadeFrames))
              e *= static_cast<float>(
                  std::max(0.0, framesLeft / static_cast<double>(kReleaseEndFadeFrames)));
          }
          envs[n] = e * scale;
          ratios[n] = tremMoving ? windRatio * swing : windRatio;
          p += ratios[n];
          phase += ampStep;
          swing *= tremRatioStep;
        }
        if (n >= kMinSimdRun || (ends && n > 0)) {
          if (st != nullptr)
            v.cursor = base + simd::renderRunPerFrame(isa_, st->ring.data(), st->channels,
                                                      v.cursor - base, ratios, envs, out,
                                                      numChannels, i, n);
          else
            v.cursor = simd::renderRunPerFrame(isa_, frames, bufChannels, v.cursor, ratios, envs,
                                               out, numChannels, i, n, fbase);
          if (fading) v.releaseGain = gain;
          else v.releaseGain = 1.0f;
          v.relXfadeLeft = 0;
          tremPhase = phase;
          tremRatio = swing;
          simdFramesHere += static_cast<uint64_t>(n);
          if (ends) {
            v.releaseGain -= static_cast<float>(fadeStep);
            v.phase = VoicePhase::Idle;
            if (streaming) disarmStream(voiceIndex);
            return;
          }
          i += n - 1;
          continue;
        }
      }
    }

    // Loop handling: wrap inside the sustain loop while the key is held. The
    // loop is the voice's, not the buffer's, so a layer override applies.
    if (v.phase != VoicePhase::Release && v.loops()) {
      if (v.cursor >= static_cast<double>(v.loopEnd)) {
        const double loopLen = static_cast<double>(v.loopEnd - v.loopStart);
        if (loopLen > 0.0) {
          v.cursor -= loopLen * std::floor(
              (v.cursor - static_cast<double>(v.loopStart)) / loopLen);
        }
        v.phase = VoicePhase::Loop;
        if (v.loopSet != nullptr) pickNextLoop(v);
        // A coded sample: the window moves where the cursor lands, and the
        // one it leaves keeps the loop's end for the next time round.
        if constexpr (Coded) {
          const auto p = static_cast<int64_t>(v.cursor);
          if (!hold(p - 1, std::min(p + kHoldAhead, v.loopEnd - 1), 2)) {
            v.phase = VoicePhase::Idle;
            if (streaming) disarmStream(voiceIndex);
            return;
          }
        }
      }
    }

    if (v.cursor >= static_cast<double>(total)) {
      v.phase = VoicePhase::Idle; // ran off the end of a one-shot
      if (streaming) disarmStream(voiceIndex);
      return;
    }

    // Two envelopes: one for taps that are still in their storage units (the
    // resident head, which may be 16-bit counts) and one for taps already in
    // real units (the streamed ring, which is always float).
    float envReal = v.gain * wind.ampMul;
    // A tremulant swings the level and the pitch together, which is what makes
    // it sound like wind rather than like a volume pedal. Shared by both
    // sides of a release crossfade: the wind does not jump at note-off.
    if (tremMoving) {
      envReal *= 1.0f + ampDepth * tremPhase;
      if (envReal < 0.0f) envReal = 0.0f;
    }
    // The attack side of a release crossfade sounds through this level while
    // the tail sounds through envReal below; the two meet in the middle.
    const float xfadeEnv = envReal;
    float xfadeOld = 0.0f;
    if (v.phase == VoicePhase::Release) {
      if (v.releaseIsSample) {
        // Overlap crossfade over the release's own authored length: the old
        // attack fades out while the tail fades in from the matched level,
        // so a tail recorded louder than the sustain loop never steps.
        // There is deliberately no 120 ms fade on this path.
        if (v.relXfadeLeft > 0 && v.relXfadeLength > 0 &&
            v.xfadeBuf != nullptr) {
          const float t =
              1.0f - static_cast<float>(v.relXfadeLeft) /
                         static_cast<float>(v.relXfadeLength);
          float in, gone;
          releaseXfadeGains(v.relXfadeCurve, t, in, gone);
          v.releaseGain = in;
          xfadeOld = gone;
        } else {
          v.releaseGain = 1.0f;
          v.xfadeBuf = nullptr;
          v.relXfadeLeft = 0;
        }
        envReal *= v.releaseGain;
        // A file cut dead at its end still must not click.
        const double framesLeft = static_cast<double>(total) - v.cursor;
        if (framesLeft < static_cast<double>(kReleaseEndFadeFrames))
          envReal *= static_cast<float>(
              std::max(0.0, framesLeft /
                                static_cast<double>(kReleaseEndFadeFrames)));
      } else {
        envReal *= v.releaseGain;
        v.releaseGain -= static_cast<float>(fadeStep);
        if (v.releaseGain <= 0.0f) {
          v.phase = VoicePhase::Idle;
          if (streaming) disarmStream(voiceIndex);
          return;
        }
      }
    }
    const float env = envReal * storeScale;
    const double ratio = tremMoving ? windRatio * tremRatio : windRatio;

    // One range test for all four taps and every channel, instead of one per
    // tap per channel. The edges fall back to the checked reader.
    const auto pos = static_cast<int64_t>(v.cursor);
    const float frac = static_cast<float>(v.cursor - static_cast<double>(pos));

    // The crossfade branch is hoisted out of the per-channel loop and out of
    // the common case entirely: a voice is blending for a few milliseconds
    // before a wrap and playing straight the rest of the time, so the ordinary
    // path must not pay for it. (Folding the interior test into the channel
    // loop cost ~30% of the engine when it was written that way.)
    // At the loop's seam the interpolation reaches past the loop end. What
    // follows the end, as the voice plays, is the loop's start: read from
    // there. Reading on into the file worked only where the file went on;
    // one that ends on its loop's last frame (St David's rear samples, and
    // many more) read silence there, and every wrap clicked.
    const bool atSeam = v.phase != VoicePhase::Release && v.loops() &&
                        pos + 2 >= v.loopEnd && pos >= v.loopStart + 1 &&
                        v.loopEnd - v.loopStart > 4 && v.loopEnd <= resident;
    const bool fading = v.loopFade > 0 && v.loops() && v.loopEnd <= resident &&
                        v.cursor < static_cast<double>(v.loopEnd) &&
                        v.cursor >= static_cast<double>(v.loopEnd - v.loopFade);
    if (fading) {
      // Blending. Weight 1 is fully the loop's own frame, 0 fully the frame a
      // loop earlier, which is the frame the wrap continues from. Equal-gain
      // rather than equal-power: the two streams are the same pipe a loop-length
      // apart and correlate strongly, so equal-power would bulge the level at
      // every wrap.
      const int64_t loopLen = v.loopEnd - v.loopStart;
      const int64_t x = pos - loopLen;
      // A coded sample: the frames a loop earlier go in the other window.
      if constexpr (Coded) {
        if (!wins[v.window].holds(coded, x - 1, x + 2) &&
            !wins[v.window ^ 1u].holds(coded, x - 1, x + 2))
          holdFrames(wins[v.window ^ 1u], *coded, x - 1, x + kHoldAhead, *scratch);
      }
      const float own = loopFadeOwn(static_cast<float>(
          (static_cast<double>(v.loopEnd) - v.cursor) / static_cast<double>(v.loopFade)));
      const float ownEnv = (envReal * own) * storeScale;
      const float earlierEnv = (envReal * (1.0f - own)) * storeScale;
      const auto tap = [&](int64_t f, int srcCh) {
        return raw(f >= v.loopEnd ? f - loopLen : f, srcCh);
      };
      for (int ch = 0; ch < numChannels; ++ch) {
        const int srcCh = ch < bufChannels ? ch : bufChannels - 1;
        out[ch][i] += hermite(tap(pos - 1, srcCh), tap(pos, srcCh), tap(pos + 1, srcCh),
                              tap(pos + 2, srcCh), frac) *
                      ownEnv;
        out[ch][i] += hermite(tap(x - 1, srcCh), tap(x, srcCh), tap(x + 1, srcCh),
                              tap(x + 2, srcCh), frac) *
                      earlierEnv;
      }
    } else if (atSeam) {
      const int64_t loopLen = v.loopEnd - v.loopStart;
      const auto tap = [&](int64_t f, int srcCh) {
        return raw(f >= v.loopEnd ? f - loopLen : f, srcCh) * storeScale;
      };
      for (int ch = 0; ch < numChannels; ++ch) {
        const int srcCh = ch < bufChannels ? ch : bufChannels - 1;
        out[ch][i] += hermite(tap(pos - 1, srcCh), tap(pos, srcCh), tap(pos + 1, srcCh),
                              tap(pos + 2, srcCh), frac) *
                      envReal;
      }
    } else {
      if (pos >= 1 && pos + 2 < resident && pos - 1 >= fbase && pos + 2 < winEnd) {
        for (int ch = 0; ch < numChannels; ++ch) {
          const int srcCh = ch < bufChannels ? ch : bufChannels - 1;
          out[ch][i] += readInterior<T>(frames, bufChannels, srcCh, pos - fbase, frac) * env;
        }
      } else if (streaming && pos + 2 >= resident) {
        // At and past the end of the resident head. Each of the four taps
        // comes from wherever that FRAME lives — the head, or this voice's
        // ring — and not from wherever the cursor happens to be.
        //
        // Reading all four from the ring is the obvious version and it is
        // wrong: the ring starts where the head ends, so on the last three
        // frames before the seam it answers with silence, and every streamed
        // sample gets a three-frame hole punched in it exactly once. Small
        // enough to pass a render comparison, loud enough to be a click.
        const auto tap = [&](int64_t f, int srcCh) -> float {
          if (f < resident) return raw(f, srcCh) * storeScale;
          if (ringSt == nullptr) return streamedSample(voiceIndex, buf, f, srcCh);
          if (f < ringLo || f >= ringHi) {
            // Past a run cut short: looked at again once a frame.
            if (!(ringShort && ringAt == i && f >= ringHi)) gatherRing(f, i);
            if (f < ringLo || f >= ringHi) return ringShortfall(f);
          }
          return ringRun[static_cast<size_t>(f - ringLo) * static_cast<size_t>(bufChannels) +
                         static_cast<size_t>(srcCh)];
        };
        for (int ch = 0; ch < numChannels; ++ch) {
          const int srcCh = ch < bufChannels ? ch : bufChannels - 1;
          out[ch][i] += hermite(tap(pos - 1, srcCh), tap(pos, srcCh),
                                tap(pos + 1, srcCh), tap(pos + 2, srcCh),
                                frac) *
                        envReal;
        }
      } else {
        for (int ch = 0; ch < numChannels; ++ch)
          out[ch][i] += interp(v.cursor, ch) * env;
      }
    }

    // The attack side of a release crossfade: the old sustain keeps sounding
    // while fading out, against the tail fading in above. It reads inside
    // its own sustain loop with the same wrap rule, and that loop is covered
    // by the preload head by construction; rawSample clamps anything past
    // the resident end to silence rather than faulting.
    if (xfadeOld > 0.0f && v.xfadeBuf != nullptr) {
      if (v.xfadeOldLoopEnd > v.xfadeOldLoopStart &&
          v.xfadeOldLoopStart >= 0 &&
          v.xfadeOldCursor >= static_cast<double>(v.xfadeOldLoopEnd)) {
        const double loopLen =
            static_cast<double>(v.xfadeOldLoopEnd - v.xfadeOldLoopStart);
        if (loopLen > 0.0)
          v.xfadeOldCursor -=
              loopLen * std::floor((v.xfadeOldCursor -
                                    static_cast<double>(v.xfadeOldLoopStart)) /
                                   loopLen);
      }
      const auto opos = static_cast<int64_t>(v.xfadeOldCursor);
      const float ofrac =
          static_cast<float>(v.xfadeOldCursor - static_cast<double>(opos));
      const SampleBuffer& ob = *v.xfadeBuf;
      // At the attack's own storage scale: 16-bit samples are each scaled by
      // their own peak, and the release's scale was used here for both.
      const float oldEnv = xfadeEnv * storageScale(ob) * xfadeOld;
      const bool oldAsHeld = ob.wide() == buf.wide() && ob.compact() == buf.compact() &&
                             ob.packed20() == buf.packed20();
      // Past the loop end comes the loop start, as on the attack's own path
      // (atSeam): a key let go just after a wrap clicked otherwise.
      const int64_t oldLoopLen = v.xfadeOldLoopEnd - v.xfadeOldLoopStart;
      const bool oldWraps = v.xfadeOldLoopStart >= 0 && oldLoopLen > 4;
      // A coded attack is read through the voice's other window.
      DecodedWindow* const ow = ob.coded != nullptr && !windows_.empty() && scratch != nullptr
                                    ? &windows_[voiceIndex * 2 + (v.window ^ 1u)]
                                    : nullptr;
      if (ow != nullptr)
        holdFrames(*ow, *ob.coded, opos - 1,
                   oldWraps ? std::min(opos + kHoldAhead, v.xfadeOldLoopEnd - 1)
                            : opos + kHoldAhead,
                   *scratch);
      const auto otap = [&](int64_t f, int srcCh) -> float {
        const int64_t g = oldWraps && f >= v.xfadeOldLoopEnd ? f - oldLoopLen : f;
        if (ob.coded != nullptr)
          return ow != nullptr ? static_cast<float>(codedValue(*ob.coded, ow, nullptr, g, srcCh, *scratch))
                               : 0.0f;
        // The release is coded and the attack is not, or the attack is held at
        // another width (a 16-bit attack stays 16-bit beside a 24-bit
        // release): read as it is held.
        if constexpr (Coded) return rawAny(ob, g, srcCh);
        else return oldAsHeld ? rawSample<T>(ob, g, srcCh) : rawAny(ob, g, srcCh);
      };
      // Its loop's crossfade, as on the attack's own path.
      const bool oldFading =
          oldWraps && v.xfadeOldLoopFade > 0 &&
          v.xfadeOldCursor >= static_cast<double>(v.xfadeOldLoopEnd - v.xfadeOldLoopFade);
      const float oldOwn =
          oldFading ? loopFadeOwn(static_cast<float>(
                          (static_cast<double>(v.xfadeOldLoopEnd) - v.xfadeOldCursor) /
                          static_cast<double>(v.xfadeOldLoopFade)))
                    : 1.0f;
      for (int ch = 0; ch < numChannels; ++ch) {
        const int srcCh = ch < ob.numChannels ? ch : ob.numChannels - 1;
        float value = hermite(otap(opos - 1, srcCh), otap(opos, srcCh), otap(opos + 1, srcCh),
                              otap(opos + 2, srcCh), ofrac);
        if (oldFading) {
          const int64_t x = opos - oldLoopLen;
          value = value * oldOwn + hermite(otap(x - 1, srcCh), otap(x, srcCh), otap(x + 1, srcCh),
                                           otap(x + 2, srcCh), ofrac) *
                                       (1.0f - oldOwn);
        }
        out[ch][i] += value * oldEnv;
      }
      v.xfadeOldCursor += ratio * v.xfadeRatioScale;
      if (--v.relXfadeLeft <= 0) v.xfadeBuf = nullptr;
    }

    v.cursor += ratio;
    tremPhase += ampStep;
    tremRatio *= tremRatioStep;
  }
}

void VoiceEngine::gatherWindDemand(float* out, int count, double dtSeconds) {
  if (out == nullptr || count <= 0) return;
  for (int i = 0; i < count; ++i) out[i] = 0.0f;
  for (size_t i = 0; i < heldSlots_.size();) {
    const size_t slot = static_cast<size_t>(heldSlots_[i]);
    Voice& v = voices_[slot];
    if (!v.active() || v.phase == VoicePhase::Release) {
      dropHeldAt(i);
      continue;
    }
    ++i;
    if (v.windIndex < 0 || v.windIndex >= count) continue;
    if (v.flowWalk.on())
      out[v.windIndex] += v.windFlow * static_cast<float>(v.flowWalk.step(dtSeconds));
    else
      out[v.windIndex] += v.windFlow;
  }
}

namespace {
// What a thread does while it waits a few microseconds for another: tell the
// processor so, where there is a way to.
inline void spinPause() {
#if defined(_M_X64) || defined(__x86_64__)
  _mm_pause();
#elif (defined(__aarch64__) || defined(__arm__)) && (defined(__GNUC__) || defined(__clang__))
  __asm__ __volatile__("yield");
#endif
}

// Spin until `done` says so or `microseconds` have gone by; whether it did.
template <typename Done>
inline bool spinFor(int microseconds, Done done) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(microseconds);
  for (;;) {
    for (int i = 0; i < 32; ++i) {
      if (done()) return true;
      spinPause();
    }
    if (std::chrono::steady_clock::now() >= until) return done();
  }
}

// A worker that has just finished a share looks for the next one for
// ParallelTuning::workerSpinUs before it sleeps: a block with enclosures is
// several renders a few microseconds apart, and going to sleep between them
// cost more than the renders. The audio thread looks for barrierSpinUs for
// its workers to finish.
// Looking instead of sleeping pays only while there is a core for every
// thread. When the workers were not done within the look -- fewer cores than
// threads, or a machine busy with something else -- nobody looks for this many
// renders, and the threads sleep and are woken as they always were.
constexpr int kSpinHoldoffRenders = 256;
constexpr int kSpinMissesBeforeHoldoff = 4;
} // namespace

namespace {
inline void prefetchLine(const void* p) {
#if defined(_M_X64) || defined(__x86_64__)
  _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
  __builtin_prefetch(p, 0, 3);
#else
  (void)p;
#endif
}
}  // namespace

// The voice's state and the sample bytes at its read position, ahead of its
// turn: with thousands of voices each one's first lines miss every cache.

void VoiceEngine::prefetchVoice(const Voice& v, int lines) const {
  prefetchLine(&v);
  prefetchLine(reinterpret_cast<const char*>(&v) + 64);
  const SampleBuffer* b = v.buffer;
  if (b == nullptr || b->coded != nullptr) return;
  const auto frame = static_cast<int64_t>(v.cursor);
  if (frame < 0 || frame >= b->numFrames) return;
  const auto at = static_cast<size_t>(frame) * static_cast<size_t>(b->numChannels);
  const char* p = nullptr;
  if (!b->pcm16.empty()) p = reinterpret_cast<const char*>(b->pcm16.data() + at);
  else if (!b->pcm24.empty()) p = reinterpret_cast<const char*>(b->pcm24.data() + at);
  else if (!b->pcm20.empty()) p = reinterpret_cast<const char*>(b->pcm20.data()) + ((at * 5) >> 1);
  else if (!b->frames.empty()) p = reinterpret_cast<const char*>(b->frames.data() + at);
  if (p == nullptr) return;
  for (int l = 0; l < lines; ++l) prefetchLine(p + 64 * l);
}

// The sample bytes one block reads of a voice: every line of them, or `lines`.
namespace {
void prefetchSpan(const Voice& v, int numFrames, int lines) {
  const SampleBuffer* b = v.buffer;
  if (b == nullptr || b->coded != nullptr) return;
  const auto frame = static_cast<int64_t>(v.cursor);
  if (frame < 0 || frame >= b->numFrames) return;
  const auto at = static_cast<size_t>(frame) * static_cast<size_t>(b->numChannels);
  const char* p = nullptr;
  size_t bytesPerFrame = 0;
  if (!b->pcm16.empty()) { p = reinterpret_cast<const char*>(b->pcm16.data() + at); bytesPerFrame = 2u * static_cast<size_t>(b->numChannels); }
  else if (!b->pcm24.empty()) { p = reinterpret_cast<const char*>(b->pcm24.data() + at); bytesPerFrame = 3u * static_cast<size_t>(b->numChannels); }
  else if (!b->pcm20.empty()) { p = reinterpret_cast<const char*>(b->pcm20.data()) + ((at * 5) >> 1); bytesPerFrame = (5u * static_cast<size_t>(b->numChannels) + 1) / 2; }
  else if (!b->frames.empty()) { p = reinterpret_cast<const char*>(b->frames.data() + at); bytesPerFrame = 4u * static_cast<size_t>(b->numChannels); }
  if (p == nullptr) return;
  const size_t left = static_cast<size_t>(b->numFrames - frame) * bytesPerFrame;
  if (lines < 0) {
    const double ratio = std::clamp(v.ratio, 0.25, 4.0);
    const auto span = static_cast<size_t>(static_cast<double>(numFrames) * ratio) + 8;
    lines = static_cast<int>(std::min<size_t>(span * bytesPerFrame / 64 + 2, 96));
  }
  lines = static_cast<int>(std::min<size_t>(static_cast<size_t>(lines), left / 64 + 1));
  for (int l = 0; l < lines; ++l) prefetchLine(p + 64 * l);
}
}  // namespace

void VoiceEngine::renderList(const uint32_t* list, size_t count, float* const* out,
                             int numChannels, int numFrames, int thread) {
  static const bool xTimedList = xEnv("MP_X_TIMES", 0) != 0;
  struct Flush {
    std::atomic<uint64_t>& total;
    int64_t from;
    ~Flush() {
      if (simdFramesHere != 0) total.fetch_add(simdFramesHere, std::memory_order_relaxed);
      simdFramesHere = 0;
      if (from != 0) xBusyNs.fetch_add(xNowNs() - from, std::memory_order_relaxed);
    }
  } flush{simdFrames_, xTimedList ? xNowNs() : 0};
  const auto ahead = static_cast<size_t>(tuning_.prefetch);
  if (ahead == 0) {
    for (size_t i = 0; i < count; ++i)
      renderVoice(voices_[list[i]], out, numChannels, numFrames, thread);
    return;
  }
  // Staged: the voice's own lines furthest ahead, then its sample's header,
  // then the sample bytes, each needing the one before it in the cache.
  static const int xLines = xEnv("MP_X_PF_LINES", 0);  // 0: as set; -1: the block's whole span
  static const int xState = xEnv("MP_X_PF_STATE", 0);  // voices ahead for the voice's lines; 0: with the bytes
  static const int xHead = xEnv("MP_X_PF_HEAD", 0);    // voices ahead for the sample's header; 0: not fetched
  static const int xAhead = xEnv("MP_X_PF_AHEAD", 0);  // voices ahead for the bytes; 0: as set
  if (xLines != 0 || xState != 0 || xHead != 0 || xAhead != 0) {
    const size_t dataAhead = xAhead > 0 ? static_cast<size_t>(xAhead) : ahead;
    const size_t headAhead = xHead > 0 ? std::max(static_cast<size_t>(xHead), dataAhead) : 0;
    const size_t stateAhead = xState > 0 ? std::max({static_cast<size_t>(xState), headAhead, dataAhead}) : 0;
    const int spanLines = xLines != 0 ? xLines : tuning_.prefetchLines;
    const auto state = [&](size_t i) {
      const char* p = reinterpret_cast<const char*>(&voices_[list[i]]);
      prefetchLine(p);
      prefetchLine(p + 64);
      prefetchLine(p + 128);
      prefetchLine(p + 192);
    };
    const auto head = [&](size_t i) {
      const auto* p = reinterpret_cast<const char*>(voices_[list[i]].buffer);
      if (p == nullptr) return;
      for (size_t o = 0; o < sizeof(SampleBuffer); o += 64) prefetchLine(p + o);
    };
    const auto data = [&](size_t i) {
      const Voice& v = voices_[list[i]];
      if (stateAhead == 0) {
        prefetchLine(&v);
        prefetchLine(reinterpret_cast<const char*>(&v) + 64);
      }
      prefetchSpan(v, numFrames, spanLines);
    };
    if (stateAhead != 0) for (size_t i = 0; i < std::min(stateAhead, count); ++i) state(i);
    if (headAhead != 0) for (size_t i = 0; i < std::min(headAhead, count); ++i) head(i);
    for (size_t i = 0; i < std::min(dataAhead, count); ++i) data(i);
    for (size_t i = 0; i < count; ++i) {
      if (stateAhead != 0 && i + stateAhead < count) state(i + stateAhead);
      if (headAhead != 0 && i + headAhead < count) head(i + headAhead);
      if (i + dataAhead < count) data(i + dataAhead);
      renderVoice(voices_[list[i]], out, numChannels, numFrames, thread);
    }
    return;
  }
  const int lines = tuning_.prefetchLines;
  // Voices of coded samples: what a group-by-group read touches is fetched
  // in two steps, the voice's cursor and carry first, then the bytes the
  // cursor points at.
  static const bool xCodedFetch = xEnv("MP_X_CODED_FETCH", 1) != 0;
  const bool codedPool = xCodedFetch && !windows_.empty() && !laneCarry_.empty();
  for (size_t i = 0; i < std::min(ahead, count); ++i) prefetchVoice(voices_[list[i]], lines);
  for (size_t i = 0; i < count; ++i) {
    if (i + ahead < count) prefetchVoice(voices_[list[i + ahead]], lines);
    if (codedPool) {
      if (i + 2 * ahead < count) {
        const size_t idx = list[i + 2 * ahead];
        const char* w = reinterpret_cast<const char*>(&windows_[idx * 2]);
        prefetchLine(w);
        prefetchLine(w + 64);
        prefetchLine(&laneCarry_[idx]);
      }
      if (i + ahead < count) {
        const size_t idx = list[i + ahead];
        const SplitRiceLanesCursor& cur = windows_[idx * 2].lanes;
        if (cur.low != nullptr) {
          for (int l = 0; l < 12; ++l) prefetchLine(cur.low + 64 * l);
          prefetchLine(cur.starts + 32 * static_cast<size_t>(cur.group));
          prefetchLine(cur.codes + 3 * static_cast<size_t>(cur.group));
        }
        const char* cv = reinterpret_cast<const char*>(laneCarryValues_.data() + idx * kLaneCarryFloats);
        for (int l = 0; l < 10; ++l) prefetchLine(cv + 64 * l);
      }
    }
    renderVoice(voices_[list[i]], out, numChannels, numFrames, thread);
  }
}

void VoiceEngine::stopWorkers() {
  if (workers_.empty()) return;
  {
    std::lock_guard<std::mutex> lock(jobMutex_);
    shuttingDown_.store(true, std::memory_order_release);
  }
  for (auto& w : workers_) {
    w->wake.notify_all();
    w->bell.fetch_add(1, std::memory_order_release);
    atomicNotifyAll(w->bell);
  }
  for (auto& w : workers_)
    if (w->thread.joinable()) w->thread.join();
  workers_.clear();
  shuttingDown_.store(false, std::memory_order_release);
}

void VoiceEngine::setBusCount(int buses) {
  buses = std::max(1, buses);
  if (buses == busCount_ && static_cast<int>(busLists_.size()) == buses) return;
  busCount_ = buses;
  busLists_.assign(static_cast<size_t>(buses), {});
  for (auto& list : busLists_) {
    list.reserve(voices_.size());
    touchReserved(list);
  }
  if (!workers_.empty()) setRenderThreads(lastThreads_, minVoicesPerThread_);
}

void VoiceEngine::setParallelTuning(const ParallelTuning& tuning) {
  const bool running = !workers_.empty();
  stopWorkers();
  tuning_ = tuning;
  tuning_.chunk = std::max(1, tuning_.chunk);
  if (const int c = xEnv("MP_X_CHUNK", 0); c > 0) tuning_.chunk = c;
  tuning_.workerSpinUs = std::max(0, tuning_.workerSpinUs);
  tuning_.barrierSpinUs = std::max(0, tuning_.barrierSpinUs);
  if (running) setRenderThreads(lastThreads_, minVoicesPerThread_);
}

namespace {
thread_local int renderThreadHere = 0;
}  // namespace

int VoiceEngine::currentRenderThread() { return renderThreadHere; }

void VoiceEngine::setWorkerHook(std::function<void()> hook) {
  {
    std::lock_guard<std::mutex> lock(workerHookMutex_);
    workerHook_ = std::move(hook);
  }
  workerHookGeneration_.fetch_add(1, std::memory_order_acq_rel);
}

void VoiceEngine::setRenderThreads(int numThreads, int minVoicesPerThread) {
  stopWorkers();
  minVoicesPerThread_ = minVoicesPerThread > 0 ? minVoicesPerThread : 1;
  lastThreads_ = numThreads;

  // numThreads counts the audio thread, which always renders a share itself.
  const int extra = numThreads > 1 ? numThreads - 1 : 0;
  if (extra <= 0 || maxFrames_ <= 0) return;

  // Every worker starts with a ticket of its own at zero, so a pool made new
  // cannot take the last job of the one before it: a worker that did rendered
  // it at once, at the old block size, into scratch sized for the new one --
  // past its end whenever the buffer got smaller (#267, found with
  // AddressSanitizer).
  jobsOutstanding_.store(0, std::memory_order_release);
  const int scratchFrames = maxFrames_;
  const size_t planesPerWorker =
      static_cast<size_t>(numChannels_) * static_cast<size_t>(std::max(1, busCount_));
  workers_.reserve(static_cast<size_t>(extra));
  // Every chunk a job can have, so the audio thread never allocates.
  chunks_.reserve(voices_.size() + static_cast<size_t>(std::max(1, busCount_)));
  touchReserved(chunks_);
  if (tuning_.dynamic) {
    chunkSlots_ = voices_.size() / static_cast<size_t>(tuning_.chunk) + static_cast<size_t>(std::max(1, busCount_)) + 1;
    const size_t planes = chunkSlots_ * static_cast<size_t>(numChannels_);
    chunkScratch_.assign(planes * static_cast<size_t>(maxFrames_), 0.0f);
    chunkPlanes_.resize(planes);
    for (size_t c = 0; c < planes; ++c) chunkPlanes_[c] = chunkScratch_.data() + c * static_cast<size_t>(maxFrames_);
  } else {
    chunkSlots_ = 0;
    chunkScratch_.clear();
    chunkScratch_.shrink_to_fit();
    chunkPlanes_.clear();
  }
  // A decoding scratch for each worker, the audio thread's being the first.
  makeDecodeScratch(static_cast<size_t>(extra) + 1);
  makeShelfScratch(static_cast<size_t>(extra) + 1);
  makeTiltScratch(static_cast<size_t>(extra) + 1);
  for (int n = 0; n < extra; ++n) {
    auto worker = std::make_unique<Worker>();
    worker->scratch.assign(planesPerWorker * static_cast<size_t>(maxFrames_), 0.0f);
    worker->planes.resize(planesPerWorker);
    for (size_t c = 0; c < planesPerWorker; ++c)
      worker->planes[c] = worker->scratch.data() + c * static_cast<size_t>(maxFrames_);
    worker->busBegin.assign(static_cast<size_t>(std::max(1, busCount_)), 0);
    worker->busEnd.assign(static_cast<size_t>(std::max(1, busCount_)), 0);
    workers_.push_back(std::move(worker));
  }

  for (size_t n = 0; n < workers_.size(); ++n) {
    Worker* const wk = workers_[n].get();
    // Thread 0 is the audio thread; worker n renders as thread n + 1.
    const int thread = static_cast<int>(n) + 1;
    wk->thread = std::thread([this, wk, scratchFrames, thread]() {
      renderThreadHere = thread;
      uint32_t seen = 0;
      uint32_t hookSeen = 0;
      const auto called = [&] {
        return wk->ticket.load(std::memory_order_acquire) != seen ||
               shuttingDown_.load(std::memory_order_acquire);
      };
      uint32_t alertSeen = alertSeq_.load(std::memory_order_acquire);
      const auto alerted = [&] { return alertSeq_.load(std::memory_order_acquire) != alertSeen; };
      const auto calledOrAlerted = [&] { return called() || alerted(); };
      // Sleeps until called or alerted, or until `until` when it is set.
      const auto sleepUntil = [&](std::chrono::steady_clock::time_point until, bool timed) {
        if (tuning_.atomicWait) {
          if (timed) {
            std::this_thread::sleep_until(until);
            return;
          }
          for (uint32_t b = wk->bell.load(std::memory_order_acquire); !calledOrAlerted();
               b = wk->bell.load(std::memory_order_acquire))
            atomicWait(wk->bell, b, std::memory_order_acquire);
          return;
        }
        std::unique_lock<std::mutex> lock(jobMutex_);
        if (timed)
          wk->wake.wait_until(lock, until, calledOrAlerted);
        else
          wk->wake.wait(lock, calledOrAlerted);
      };
      for (;;) {
        bool ready = spinning_.load(std::memory_order_relaxed) && spinFor(tuning_.workerSpinUs, called);
        while (!ready) {
          // Up on its own shortly before the next block is due.
          const int64_t period = periodNs_.load(std::memory_order_relaxed);
          if (tuning_.prewakeUs > 0 && period > 0) {
            const int64_t at = handoutNs_.load(std::memory_order_relaxed) + period -
                               static_cast<int64_t>(tuning_.prewakeUs) * 1000;
            const auto until = std::chrono::steady_clock::time_point(
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::nanoseconds(at)));
            if (until > std::chrono::steady_clock::now()) {
              sleepUntil(until, true);
              if (called() || spinFor(tuning_.prewakeUs * 2, called)) break;
            }
          }
          sleepUntil({}, false);
          if (called()) break;
          if (alerted()) {
            alertSeen = alertSeq_.load(std::memory_order_acquire);
            if (spinFor(tuning_.alertSpinUs, called)) break;
          }
        }
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        seen = wk->ticket.load(std::memory_order_acquire);
        // Live statistics: the time this job takes, while they are on.
        struct Busy {
          Worker* w;
          bool on;
          std::chrono::steady_clock::time_point t0;
          ~Busy() {
            if (on)
              w->busyNs.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                      std::chrono::steady_clock::now() - t0)
                                      .count(),
                                  std::memory_order_relaxed);
          }
        } busyTime{wk, timing_.load(std::memory_order_relaxed), {}};
        if (busyTime.on) busyTime.t0 = std::chrono::steady_clock::now();
        // Late-block tracing: the job's start, closed in finishJob() so the
        // audio thread sees it in the same block.
        if (tracing_.load(std::memory_order_relaxed)) {
          tlTraceT0 = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
          tlTraceC0 = threadCpuNs();
          const int64_t lag = tlTraceT0 - traceHandoutNs_.load(std::memory_order_relaxed);
          int64_t was = traceStartLagNs_.load(std::memory_order_relaxed);
          while (lag > was && !traceStartLagNs_.compare_exchange_weak(was, lag, std::memory_order_relaxed)) {}
        }
        // setWorkerHook() was called since this worker last looked: run the
        // hook here, on this thread.
        const uint32_t hookNow = workerHookGeneration_.load(std::memory_order_acquire);
        if (hookNow != hookSeen) {
          hookSeen = hookNow;
          std::function<void()> hook;
          {
            std::lock_guard<std::mutex> lock(workerHookMutex_);
            hook = workerHook_;
          }
          if (hook) hook();
        }
        // Never more than the scratch holds, whatever the job says.
        const int channels = std::min(jobChannels_, numChannels_);
        const int frames = std::min(jobFrames_, scratchFrames);

        // Dynamic chunks of every bus: each into its bus's planes, cleared
        // when the first chunk of that bus arrives.
        // Tasks: one at a time until none are left.
        if (jobTask_ != nullptr) {
          for (;;) {
            const size_t k = cursor_.fetch_add(1, std::memory_order_relaxed);
            if (k >= jobCount_) break;
            jobTask_(jobTaskCtx_, static_cast<int>(k));
          }
          finishJob();
          continue;
        }

        if (jobBuses_ > 0 && jobDynamic_) {
          const int buses = std::min(jobBuses_, static_cast<int>(wk->busBegin.size()));
          for (;;) {
            const size_t k = cursor_.fetch_add(1, std::memory_order_relaxed);
            if (k >= jobCount_) break;
            const Chunk& ch = chunks_[k];
            if (static_cast<int>(ch.bus) >= buses) continue;
            renderList(busLists_[ch.bus].data() + ch.from, ch.to - ch.from, chunkSlot(k, channels, frames), channels,
                       frames, thread);
          }
          finishJob();
          continue;
        }

        // A share of every bus, each into its own planes.
        if (jobBuses_ > 0) {
          const int buses = std::min(jobBuses_, static_cast<int>(wk->busBegin.size()));
          for (int b = 0; b < buses; ++b) {
            const size_t from = wk->busBegin[static_cast<size_t>(b)];
            const size_t to = wk->busEnd[static_cast<size_t>(b)];
            if (from >= to) continue;
            float* const* planes = wk->planes.data() + static_cast<size_t>(b) * static_cast<size_t>(numChannels_);
            for (int c = 0; c < channels; ++c) std::fill(planes[c], planes[c] + frames, 0.0f);
            renderList(busLists_[static_cast<size_t>(b)].data() + from, to - from, planes, channels,
                       frames, thread);
          }
          finishJob();
          continue;
        }

        // Each channel's own plane, for the frames of this block. The planes
        // stand maxFrames_ apart; clearing channels * frames from the start
        // of the scratch left the second channel of any block shorter than
        // the largest holding the block before it, and summed it in again.
        if (jobDynamic_) {
          const size_t chunk = static_cast<size_t>(tuning_.chunk);
          for (;;) {
            const size_t from = cursor_.fetch_add(chunk, std::memory_order_relaxed);
            if (from >= jobCount_) break;
            renderList(jobList_.data() + from, std::min(chunk, jobCount_ - from),
                       chunkSlot(from / chunk, channels, frames), channels, frames, thread);
          }
          wk->rendered = false;  // its chunks are summed from their slots
        } else {
          for (int c = 0; c < channels; ++c)
            std::fill(wk->planes[static_cast<size_t>(c)],
                      wk->planes[static_cast<size_t>(c)] + frames, 0.0f);
          renderList(jobList_.data() + wk->begin, wk->end - wk->begin, wk->planes.data(), channels,
                     frames, thread);
          wk->rendered = true;
        }

        finishJob();
      }
    });
  }
}

void VoiceEngine::render(float* const* out, int numChannels, int numFrames,
                         int busIndex, int mixBus) {
  // Rendering everything is one block by definition. Per-bus rendering makes
  // several calls per block, so the caller owns the counter via beginBlock().
  if (busIndex < 0 && mixBus < 0 && !callerCountsBlocks_) {
    ++blockCounter_;
    framesRendered_ += numFrames;
  }
  if (out == nullptr || numFrames <= 0 || numChannels <= 0) return;
  CountLateCrossfades lateCount{this};
  beginTilt(TiltMode::Single, std::max(1, busCount_), numFrames, kTiltGroups);
  struct TiltFlush {
    VoiceEngine* e;
    float* const* out;
    int channels, frames;
    ~TiltFlush() { e->flushTilt(out, nullptr, 0, channels, frames); }
  } tiltFlush{this, out, numChannels, numFrames};

  // The voices this call renders, found in one pass over the pool. The split
  // below is of these: sharing out the pool by slot gave the first threads
  // every voice of an organ that fills a third of it and the rest nothing,
  // and counting the whole organ's voices woke every thread for an enclosure
  // with five pipes in it.
  int active = 0;
  size_t firstFree = voices_.size();
  size_t lastActive = 0;
  int crossfading = 0;
  jobList_.clear();
  for (size_t i = 0; i < scanEnd_; ++i) {
    const Voice& v = voices_[i];
    if (!v.active()) {
      if (firstFree == voices_.size()) firstFree = i;
      continue;
    }
    ++active;
    // Two samples sound while an attack crossfades into its release.
    if (v.xfadeBuf != nullptr && v.relXfadeLeft > 0) ++crossfading;
    lastActive = i + 1;
    if (v.buffer == nullptr) continue;
    if (busIndex >= 0 && v.busIndex != busIndex) continue;
    if (mixBus >= 0 && v.mixBus != mixBus) continue;
    jobList_.push_back(static_cast<uint32_t>(i));
  }
  // Counted as Hauptwerk counts its polyphony: every sample sounding, one
  // stereo sample a voice, the release of a note-off as one more while it
  // crossfades from the attack.
  stats_.activeVoices = active + crossfading;
  scanEnd_ = lastActive;
  // Where the next voice looks for a slot, and how many are in use: voices
  // end inside the render below, and are counted out at the next one.
  if (firstFree == voices_.size() && scanEnd_ < voices_.size()) firstFree = scanEnd_;
  freeHint_ = firstFree < voices_.size() ? firstFree : 0;
  liveCount_ = active;

  // As many threads as have minVoicesPerThread voices each to render: below
  // that a thread's handoff costs more than its share saves.
  const size_t count = jobList_.size();
  size_t shares = 1;
  if (!workers_.empty() && numFrames <= maxFrames_ && numChannels <= numChannels_)
    shares = std::min(workers_.size() + 1,
                      count / static_cast<size_t>(std::max(1, minVoicesPerThread_)));
  if (shares <= 1) {
    renderList(jobList_.data(), count, out, numChannels, numFrames, 0);
    return;
  }

  // Equal shares of the list, in order: the same voices and the same thread
  // count give the same shares on every run. Or chunks, each into its slot.
  const bool dynamic = tuning_.dynamic && count <= chunkSlots_ * static_cast<size_t>(tuning_.chunk);
  size_t helpers = shares - 1;
  // A helper is woken only when there is a chunk or a share for it.
  if (dynamic) {
    const size_t chunk = static_cast<size_t>(tuning_.chunk);
    helpers = std::min(helpers, (count + chunk - 1) / chunk - 1);
  }
  {
    std::lock_guard<std::mutex> lock(jobMutex_);
    jobChannels_ = numChannels;
    jobFrames_ = numFrames;
    jobBuses_ = 0;
    jobDynamic_ = dynamic;
    jobCount_ = count;
    cursor_.store(0, std::memory_order_relaxed);
    for (size_t w = 0; w < helpers; ++w) {
      workers_[w]->begin = count * (w + 1) / shares;
      workers_[w]->end = count * (w + 2) / shares;
    }
    jobsOutstanding_.store(static_cast<int>(helpers), std::memory_order_release);
    for (size_t w = 0; w < helpers; ++w)
      workers_[w]->ticket.fetch_add(1, std::memory_order_release);
  }
  if (helpers > 0) {
    noteHandout(numFrames);
    wakeWorkers(helpers);
  }

  // The audio thread takes the first share rather than blocking idle; with
  // dynamic chunks, chunks as the workers do.
  if (dynamic) {
    const size_t chunk = static_cast<size_t>(tuning_.chunk);
    for (;;) {
      const size_t from = cursor_.fetch_add(chunk, std::memory_order_relaxed);
      if (from >= count) break;
      renderList(jobList_.data() + from, std::min(chunk, count - from), chunkSlot(from / chunk, numChannels, numFrames),
                 numChannels, numFrames, 0);
    }
  } else {
    renderList(jobList_.data(), count / shares, out, numChannels, numFrames, 0);
  }
  if (helpers > 0) waitForWorkers();
  // Every chunk in order, whichever thread rendered it.
  if (dynamic) {
    const size_t chunk = static_cast<size_t>(tuning_.chunk);
    for (size_t k = 0; k * chunk < count; ++k) sumChunkSlot(k, out, numChannels, numFrames);
  }

  // Sum the scratches of the workers that rendered, in a fixed order. This
  // does NOT reproduce the inline path bit for bit — float addition is not
  // associative, and parallel partial sums group the terms differently, so
  // the two differ in the last ulp or so. What the fixed order does guarantee
  // is that the threaded path is deterministic: the same voices and the same
  // shares give the same samples on every run, whatever order the workers
  // happen to finish in. That is the property worth having, because it makes
  // renders reproducible and bugs repeatable; exact equality with inline
  // rendering is not achievable without giving up the parallelism.
  for (size_t w = 0; w < helpers; ++w) {
    if (!workers_[w]->rendered) continue;
    for (int c = 0; c < numChannels; ++c) {
      const float* src = workers_[w]->planes[static_cast<size_t>(c)];
      float* dst = out[c];
      for (int i = 0; i < numFrames; ++i) dst[i] += src[i];
    }
  }
}

void VoiceEngine::finishJob() {
  if (tlTraceT0 >= 0) {
    const int64_t wall = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count() - tlTraceT0;
    const int64_t cpu = threadCpuNs() - tlTraceC0;
    tlTraceT0 = -1;
    int64_t was = traceWallNs_.load(std::memory_order_relaxed);
    while (wall > was && !traceWallNs_.compare_exchange_weak(was, wall, std::memory_order_relaxed)) {}
    if (wall >= was) traceCpuNs_.store(cpu, std::memory_order_relaxed);
    traceStolenNs_.fetch_add(std::max<int64_t>(0, wall - cpu), std::memory_order_relaxed);
    traceJobs_.fetch_add(1, std::memory_order_relaxed);
  }
  if (jobsOutstanding_.fetch_sub(1, std::memory_order_acq_rel) != 1) return;
  if (tuning_.atomicWait) {
    atomicNotifyOne(jobsOutstanding_);
    return;
  }
  // Under the lock, so the audio thread cannot miss it between its test and
  // its sleep.
  std::lock_guard<std::mutex> done(jobMutex_);
  doneCv_.notify_one();
}

void VoiceEngine::wakeWorkers(size_t helpers) {
  if (tracing_.load(std::memory_order_relaxed))
    traceHandoutNs_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch()).count(),
                          std::memory_order_relaxed);
  for (size_t w = 0; w < helpers; ++w) {
    if (tuning_.atomicWait) {
      workers_[w]->bell.fetch_add(1, std::memory_order_release);
      atomicNotifyOne(workers_[w]->bell);
    } else {
      workers_[w]->wake.notify_one();
    }
  }
}

void VoiceEngine::runTasks(int count, void (*fn)(void*, int), void* ctx) {
  if (count <= 0 || fn == nullptr) return;
  const size_t helpers = std::min(workers_.size(), static_cast<size_t>(count - 1));
  if (helpers == 0) {
    for (int k = 0; k < count; ++k) fn(ctx, k);
    return;
  }
  {
    std::lock_guard<std::mutex> lock(jobMutex_);
    jobTask_ = fn;
    jobTaskCtx_ = ctx;
    jobCount_ = static_cast<size_t>(count);
    cursor_.store(0, std::memory_order_relaxed);
    jobsOutstanding_.store(static_cast<int>(helpers), std::memory_order_release);
    for (size_t w = 0; w < helpers; ++w) workers_[w]->ticket.fetch_add(1, std::memory_order_release);
  }
  wakeWorkers(helpers);
  for (;;) {
    const size_t k = cursor_.fetch_add(1, std::memory_order_relaxed);
    if (k >= static_cast<size_t>(count)) break;
    fn(ctx, static_cast<int>(k));
  }
  waitForWorkers();
  jobTask_ = nullptr;
}

void VoiceEngine::noteHandout(int numFrames) {
  if (tuning_.prewakeUs <= 0) return;
  handoutNs_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                       .count(),
                   std::memory_order_relaxed);
  periodNs_.store(static_cast<int64_t>(numFrames * 1.0e9 / sampleRate_), std::memory_order_relaxed);
}

void VoiceEngine::alertWorkers() {
  if (!tuning_.earlyWake || workers_.empty()) return;
  if (tuning_.atomicWait) {
    alertSeq_.fetch_add(1, std::memory_order_acq_rel);
    for (auto& w : workers_) {
      w->bell.fetch_add(1, std::memory_order_release);
      atomicNotifyOne(w->bell);
    }
    return;
  }
  {
    std::lock_guard<std::mutex> lock(jobMutex_);
    alertSeq_.fetch_add(1, std::memory_order_acq_rel);
  }
  for (auto& w : workers_) w->wake.notify_one();
}

thread_local int64_t VoiceEngine::tlTraceT0 = -1;
thread_local int64_t VoiceEngine::tlTraceC0 = 0;

int64_t VoiceEngine::threadCpuNs() {
#if defined(_WIN32)
  // Cycles of this thread, at the processor's nominal rate: precise to the
  // cycle, where the thread times tick at the scheduler's quantum.
  static const double nsPerCycle = [] {
    ULONG64 c0 = 0, c1 = 0;
    LARGE_INTEGER f, q0, q1;
    QueryPerformanceFrequency(&f);
    QueryThreadCycleTime(GetCurrentThread(), &c0);
    QueryPerformanceCounter(&q0);
    do QueryPerformanceCounter(&q1); while ((q1.QuadPart - q0.QuadPart) * 1000 < f.QuadPart * 20);
    QueryThreadCycleTime(GetCurrentThread(), &c1);
    const double ns = 1.0e9 * static_cast<double>(q1.QuadPart - q0.QuadPart) / static_cast<double>(f.QuadPart);
    return c1 > c0 ? ns / static_cast<double>(c1 - c0) : 0.0;
  }();
  ULONG64 c = 0;
  QueryThreadCycleTime(GetCurrentThread(), &c);
  return static_cast<int64_t>(static_cast<double>(c) * nsPerCycle);
#else
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000 + ts.tv_nsec;
#endif
}

VoiceEngine::BlockTrace VoiceEngine::takeBlockTrace() {
  BlockTrace t;
  t.waitNs = traceWaitNs_.exchange(0, std::memory_order_relaxed);
  t.startLagNs = traceStartLagNs_.exchange(0, std::memory_order_relaxed);
  t.workerWallNs = traceWallNs_.exchange(0, std::memory_order_relaxed);
  t.workerCpuNs = traceCpuNs_.exchange(0, std::memory_order_relaxed);
  t.stolenNs = traceStolenNs_.exchange(0, std::memory_order_relaxed);
  t.jobs = traceJobs_.exchange(0, std::memory_order_relaxed);
  return t;
}

void VoiceEngine::waitForWorkers() {
  const bool tracing = tracing_.load(std::memory_order_relaxed);
  const auto w0 = tracing ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  struct WaitTrace {
    VoiceEngine* e;
    bool on;
    std::chrono::steady_clock::time_point w0;
    ~WaitTrace() {
      if (on)
        e->traceWaitNs_.fetch_add(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - w0).count(),
            std::memory_order_relaxed);
    }
  } waitTrace{this, tracing, w0};
  const auto finished = [&] { return jobsOutstanding_.load(std::memory_order_acquire) == 0; };
  const auto sleep = [&] {
    if (tuning_.atomicWait) {
      for (int n = jobsOutstanding_.load(std::memory_order_acquire); n != 0;
           n = jobsOutstanding_.load(std::memory_order_acquire))
        atomicWait(jobsOutstanding_, n, std::memory_order_acquire);
      return;
    }
    std::unique_lock<std::mutex> lock(jobMutex_);
    doneCv_.wait(lock, finished);
  };
  if (spinHoldoff_ > 0) {
    if (--spinHoldoff_ == 0) spinning_.store(true, std::memory_order_relaxed);
    sleep();
  } else if (spinFor(tuning_.barrierSpinUs, finished)) {
    spinMisses_ = 0;
  } else {
    // One late worker is a worker the system took away for a moment; several
    // in a row are threads without cores.
    if (++spinMisses_ >= kSpinMissesBeforeHoldoff) {
      spinMisses_ = 0;
      spinHoldoff_ = kSpinHoldoffRenders;
      spinning_.store(false, std::memory_order_relaxed);
    }
    sleep();
  }
}

void VoiceEngine::renderBuses(float* const* const* busOut, int numBuses, int numChannels,
                              int numFrames, int mixBus, int mixBuses) {
  if (busOut == nullptr || numBuses <= 0 || numFrames <= 0 || numChannels <= 0) return;
  // More buses than the threads were given room for, or the lists not made
  // yet: bus by bus, as before.
  if (numBuses > static_cast<int>(busLists_.size()) ||
      (!workers_.empty() && numBuses > static_cast<int>(workers_.front()->busBegin.size()))) {
    if (mixBuses > 0) {
      const int perPair = numBuses / mixBuses;
      for (int b = 0; b < numBuses; ++b) render(busOut[b], numChannels, numFrames, b % perPair, b / perPair);
    } else {
      for (int b = 0; b < numBuses; ++b) render(busOut[b], numChannels, numFrames, b, mixBus);
    }
    return;
  }

  CountLateCrossfades lateCount{this};
  beginTilt(mixBuses > 0 ? TiltMode::Paired : TiltMode::Flat, mixBuses > 0 ? numBuses / mixBuses : numBuses,
            numFrames, numBuses);
  struct TiltFlush {
    VoiceEngine* e;
    float* const* const* busOut;
    int buses, channels, frames;
    ~TiltFlush() { e->flushTilt(nullptr, busOut, buses, channels, frames); }
  } tiltFlush{this, busOut, numBuses, numChannels, numFrames};

  static const bool xTimed = xEnv("MP_X_TIMES", 0) != 0;
  static const int xTimedMin = xEnv("MP_X_TIMES_MIN", 8000);
  const int64_t xt0 = xTimed ? xNowNs() : 0;
  // One pass over the pool for every bus: the same voices, in the same
  // order, as render() finds for each bus.
  int active = 0;
  size_t firstFree = voices_.size();
  size_t lastActive = 0;
  int crossfading = 0;
  for (int b = 0; b < numBuses; ++b) busLists_[static_cast<size_t>(b)].clear();
  static const int xScanAhead = xEnv("MP_X_SCAN_AHEAD", 12);
  for (size_t i = 0; i < scanEnd_; ++i) {
    const Voice& v = voices_[i];
    // Thousands of voices, each read once a block from a line another core
    // wrote last: the ones ahead are fetched while this one is read.
    if (xScanAhead > 0 && i + static_cast<size_t>(xScanAhead) < scanEnd_) {
      const char* q = reinterpret_cast<const char*>(&voices_[i + static_cast<size_t>(xScanAhead)]);
      scanPrefetch(q);
      scanPrefetch(q + 64);
    }
    if (!v.active()) {
      if (firstFree == voices_.size()) firstFree = i;
      continue;
    }
    ++active;
    // Two samples sound while an attack crossfades into its release.
    if (v.xfadeBuf != nullptr && v.relXfadeLeft > 0) ++crossfading;
    lastActive = i + 1;
    if (v.buffer == nullptr) continue;
    if (mixBuses > 0) {
      const int perPair = numBuses / mixBuses;
      if (v.mixBus < 0 || v.mixBus >= mixBuses || v.busIndex < 0 || v.busIndex >= perPair) continue;
      busLists_[static_cast<size_t>(v.mixBus * perPair + v.busIndex)].push_back(static_cast<uint32_t>(i));
      continue;
    }
    if (mixBus >= 0 && v.mixBus != mixBus) continue;
    if (v.busIndex < 0 || v.busIndex >= numBuses) continue;
    busLists_[static_cast<size_t>(v.busIndex)].push_back(static_cast<uint32_t>(i));
  }
  // Counted as Hauptwerk counts its polyphony: every sample sounding, one
  // stereo sample a voice, the release of a note-off as one more while it
  // crossfades from the attack.
  stats_.activeVoices = active + crossfading;
  scanEnd_ = lastActive;
  if (firstFree == voices_.size() && scanEnd_ < voices_.size()) firstFree = scanEnd_;
  freeHint_ = firstFree < voices_.size() ? firstFree : 0;
  liveCount_ = active;
  const int64_t xt1 = xTimed ? xNowNs() : 0;

  // Each bus shared out exactly as render() shares it.
  const bool threaded =
      !workers_.empty() && numFrames <= maxFrames_ && numChannels <= numChannels_;
  size_t helpers = 0;
  // Dynamic chunks: every bus's list cut into chunks, taken by whichever
  // thread is free, as many threads as the whole block's voices call for.
  if (tuning_.dynamic && chunkSlots_ > 0) {
    size_t total = 0;
    chunks_.clear();
    const auto chunk = static_cast<size_t>(tuning_.chunk);
    for (int b = 0; b < numBuses; ++b) {
      const size_t count = busLists_[static_cast<size_t>(b)].size();
      total += count;
      for (size_t from = 0; from < count; from += chunk)
        chunks_.push_back({static_cast<uint32_t>(b), static_cast<uint32_t>(from),
                           static_cast<uint32_t>(std::min(count, from + chunk))});
    }
    if (threaded)
      helpers = std::min(workers_.size() + 1, total / static_cast<size_t>(std::max(1, minVoicesPerThread_)));
    helpers = helpers > 1 ? helpers - 1 : 0;
    const bool viaSlots = helpers > 0;
    // A helper is woken only when there is a chunk for it.
    if (!chunks_.empty()) helpers = std::min(helpers, chunks_.size() - 1);
    if (viaSlots) {
      {
        std::lock_guard<std::mutex> lock(jobMutex_);
        jobChannels_ = numChannels;
        jobFrames_ = numFrames;
        jobBuses_ = numBuses;
        jobDynamic_ = true;
        jobCount_ = chunks_.size();
        cursor_.store(0, std::memory_order_relaxed);
        jobsOutstanding_.store(static_cast<int>(helpers), std::memory_order_release);
        for (size_t w = 0; w < helpers; ++w) workers_[w]->ticket.fetch_add(1, std::memory_order_release);
      }
      if (helpers > 0) {
        noteHandout(numFrames);
        wakeWorkers(helpers);
      }
      for (;;) {
        const size_t k = cursor_.fetch_add(1, std::memory_order_relaxed);
        if (k >= chunks_.size()) break;
        const Chunk& ch = chunks_[k];
        renderList(busLists_[ch.bus].data() + ch.from, ch.to - ch.from, chunkSlot(k, numChannels, numFrames),
                   numChannels, numFrames, 0);
      }
      if (helpers > 0) waitForWorkers();
      const int64_t xt2 = xTimed ? xNowNs() : 0;
      const int64_t xBusy = xTimed ? xBusyNs.exchange(0, std::memory_order_relaxed) : 0;
      // Every chunk in order, whichever thread rendered it.
      for (size_t k = 0; k < chunks_.size(); ++k) sumChunkSlot(k, busOut[chunks_[k].bus], numChannels, numFrames);
      if (xTimed && active >= xTimedMin) {
        const int64_t xt3 = xNowNs();
        for (int b = 0; b < numBuses; ++b) {
          const auto& list = busLists_[static_cast<size_t>(b)];
          for (size_t i = 0; i < list.size(); ++i) {
            if (xScanAhead > 0 && i + static_cast<size_t>(xScanAhead) < list.size())
              scanPrefetch(reinterpret_cast<const char*>(&voices_[list[i + static_cast<size_t>(xScanAhead)]]));
            const uint32_t idx = list[i];
            if (!voices_[idx].active()) {
              if (liveCount_ > 0) --liveCount_;
              if (idx < freeHint_) freeHint_ = idx;
            }
          }
        }
        const int64_t xt4 = xNowNs();
        xTimes.scan += xt1 - xt0;
        xTimes.par += xt2 - xt1;
        xTimes.sum += xt3 - xt2;
        xTimes.end += xt4 - xt3;
        xTimes.voices += active;
        xTimes.busy += xBusy;
        ++xTimes.blocks;
        return;
      }
    } else {
      for (int b = 0; b < numBuses; ++b) {
        const auto& list = busLists_[static_cast<size_t>(b)];
        renderList(list.data(), list.size(), busOut[b], numChannels, numFrames, 0);
      }
    }
    for (int b = 0; b < numBuses; ++b)
      for (const uint32_t idx : busLists_[static_cast<size_t>(b)])
        if (!voices_[idx].active()) {
          if (liveCount_ > 0) --liveCount_;
          if (idx < freeHint_) freeHint_ = idx;
        }
    return;
  }
  for (int b = 0; b < numBuses; ++b) {
    const size_t count = busLists_[static_cast<size_t>(b)].size();
    size_t shares = 1;
    if (threaded)
      shares = std::min(workers_.size() + 1,
                        count / static_cast<size_t>(std::max(1, minVoicesPerThread_)));
    if (shares < 1) shares = 1;
    for (size_t w = 0; w < workers_.size(); ++w) {
      Worker& wk = *workers_[w];
      if (w + 1 < shares) {
        wk.busBegin[static_cast<size_t>(b)] = count * (w + 1) / shares;
        wk.busEnd[static_cast<size_t>(b)] = count * (w + 2) / shares;
      } else {
        wk.busBegin[static_cast<size_t>(b)] = wk.busEnd[static_cast<size_t>(b)] = 0;
      }
    }
    helpers = std::max(helpers, shares - 1);
  }

  if (helpers > 0) {
    {
      std::lock_guard<std::mutex> lock(jobMutex_);
      jobChannels_ = numChannels;
      jobFrames_ = numFrames;
      jobBuses_ = numBuses;
      jobDynamic_ = false;
      jobsOutstanding_.store(static_cast<int>(helpers), std::memory_order_release);
      for (size_t w = 0; w < helpers; ++w) workers_[w]->ticket.fetch_add(1, std::memory_order_release);
    }
    noteHandout(numFrames);
    wakeWorkers(helpers);
  }

  // The audio thread's share of every bus: the first, as render() takes it.
  for (int b = 0; b < numBuses; ++b) {
    const auto& list = busLists_[static_cast<size_t>(b)];
    size_t shares = 1;
    for (size_t w = 0; w < helpers; ++w)
      if (workers_[w]->busBegin[static_cast<size_t>(b)] < workers_[w]->busEnd[static_cast<size_t>(b)])
        shares = w + 2;
    renderList(list.data(), list.size() / shares, busOut[b], numChannels, numFrames, 0);
  }
  if (helpers > 0) waitForWorkers();
  // Voices that ended in this block's render are free for the next note-on,
  // as when each bus counted them out at its own pass.
  for (int b = 0; b < numBuses; ++b)
    for (const uint32_t idx : busLists_[static_cast<size_t>(b)])
      if (!voices_[idx].active()) {
        if (liveCount_ > 0) --liveCount_;
        if (idx < freeHint_) freeHint_ = idx;
      }
  if (helpers == 0) return;

  // Each bus summed as render() sums it: its workers in order.
  for (int b = 0; b < numBuses; ++b)
    for (size_t w = 0; w < helpers; ++w) {
      const Worker& wk = *workers_[w];
      if (wk.busBegin[static_cast<size_t>(b)] >= wk.busEnd[static_cast<size_t>(b)]) continue;
      const size_t first = static_cast<size_t>(b) * static_cast<size_t>(numChannels_);
      for (int c = 0; c < numChannels; ++c) {
        const float* src = wk.planes[first + static_cast<size_t>(c)];
        float* dst = busOut[b][c];
        for (int i = 0; i < numFrames; ++i) dst[i] += src[i];
      }
    }
}

std::vector<int64_t> VoiceEngine::threadBusyNs() const {
  std::vector<int64_t> out;
  out.reserve(workers_.size());
  for (const auto& w : workers_) out.push_back(w->busyNs.load(std::memory_order_relaxed));
  return out;
}

VoiceEngine::PhaseCount VoiceEngine::countPhases() const {
  PhaseCount c;
  for (const Voice& v : voices_) {
    if (v.phase == VoicePhase::Attack) ++c.attack;
    else if (v.phase == VoicePhase::Loop) ++c.loop;
    else if (v.phase == VoicePhase::Release) ++c.release;
  }
  return c;
}

double VoiceEngine::steadyMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

VoiceEngine::StreamDiagnostics VoiceEngine::streamDiagnostics() const {
  StreamDiagnostics d;
  d.underruns = underruns_.load(std::memory_order_relaxed);
  d.lastUnderrunMs = lastUnderrunMs_.load(std::memory_order_relaxed);
  d.sinceMs = preparedMs_.load(std::memory_order_relaxed);
  d.reads = streamReads_.load(std::memory_order_relaxed);
  d.samplesRead = streamSamples_.load(std::memory_order_relaxed);
  d.streamingNow = streaming_.load(std::memory_order_relaxed);
  d.streamingPeak = streamPeak_.load(std::memory_order_relaxed);
  d.queueNow = queueNow_.load(std::memory_order_relaxed);
  d.queuePeak = queuePeak_.load(std::memory_order_relaxed);
  d.readMicros = readMicros_.summary();
  return d;
}

} // namespace mp
