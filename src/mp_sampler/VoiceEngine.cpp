#include "VoiceEngine.h"
#include "../mp_core/Features.h"
#include "../mp_core/Prefetch.h"
#include "AtomicWait.h"
#include "ReleaseAlign.h"
#include "TouchPages.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <utility>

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
#include <sched.h>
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

#if defined(_WIN32)
void* takeSamplePages(size_t bytes) noexcept {
  return VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}
void giveSamplePages(void* p) noexcept { VirtualFree(p, 0, MEM_RELEASE); }
#endif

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
// Frames the vector code played on this thread since its last list of
// voices: added to the engine's count once a list, where one add a voice
// from every thread passed the count's cache line from core to core.
thread_local uint64_t simdFramesHere = 0;
inline void fetchLine(const char* p) {
#if defined(_M_X64) || defined(__x86_64__)
  _mm_prefetch(p, _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
  __builtin_prefetch(p, 0, 3);
#else
  (void)p;
#endif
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
// The same for a voice that reads from eight frames, which start two earlier.
constexpr int64_t kHoldAheadEight = kHoldAhead - 2;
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
  meterPeaks_.assign(voices_.size(), MeterPeak{});
  noRecording_ = SampleBuffer{};
  noRecording_.numChannels = 1;
  noRecording_.numFrames = 1;
  noRecording_.sampleRate = sampleRate_;
  noRecording_.frames.assign(8, 0.0f);
  if (source_ != nullptr) source_->prepare(sampleRate_, static_cast<int>(voices_.size()), maxFrames_);
  speaking_.assign(voices_.size(), SpeakingPipe{});
  {
    size_t buckets = 64;
    while (buckets < voices_.size() * 2) buckets *= 2;
    speakingHead_.assign(buckets, -1);
    speakingNext_.assign(voices_.size(), -1);
    speakingPrev_.assign(voices_.size(), -1);
  }
  heldSlots_.clear();
  heldAir_.clear();
  awaited_.clear();
  awaited_.reserve(kMaxAwaited);
  heldSlots_.reserve(voices_.size());
  heldAt_.assign(voices_.size(), -1);
  heldPipeHead_.assign(speakingHead_.size(), -1);
  heldPipeNext_.assign(voices_.size(), -1);
  heldPipePrev_.assign(voices_.size(), -1);
  heldPipe_.assign(voices_.size(), 0);
  heldKey_.assign(voices_.size(), kHeldByAny);
  glances_.assign(voices_.size(), Glance{});
  heldAir_.reserve(voices_.size());
  airWalk_.assign(voices_.size(), RandomWalkState{});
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
  pendingChosen_.assign(voices_.size(), kChooseHere);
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
  ringsMade_ = streamRings_;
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
  };
  if (codedWindows_) {
    windowBytes_.assign(voices_.size() * 2 * kWindowBytes);
    windows_.assign(windowBytes_.data() != nullptr ? voices_.size() * 2 : 0, DecodedWindow{});
    for (size_t w = 0; w < windows_.size(); ++w)
      windows_[w].own = windows_[w].data = windowBytes_.data() + w * kWindowBytes;
    const size_t fixed = fixedBlockCacheBytes();
    blockCache_.reset(fixed != 0 ? fixed : kBlockCacheStartBytes,
                      fixed != 0 ? fixed : std::max(kBlockCacheStartBytes, blockCacheCeiling_));
    decodeScratch_.resize(kMaxDecodeThreads);
    makeDecodeScratch(1);
    applyGroupReads();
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
  touchReserved(heldAir_);
  touchReserved(heldPipeScratch_);
  touchReserved(releasedQueue_);
  touchReserved(jobList_);
  for (auto& list : busLists_) touchReserved(list);
  touchReserved(stealList_);
  // The windows of the first slots only: the pool fills from slot 0 up, and
  // the rest stay lazy pages that cost nothing until voices come near them
  // (touchWindows).
  touchPages(windowBytes_.data(), std::min<size_t>(windowBytes_.size(), size_t{512} * 2 * kWindowBytes));
  windowSlotsAhead_ = windows_.empty() || !featureOn("windows-ahead", true)
                          ? 0
                          : std::clamp<size_t>(voices_.size() / 4, 512, 4096);
  windowSlotsTouched_ = std::min<size_t>(windows_.size() / 2, 512);
  windowSlotsWanted_.store(std::min(windowSlotsAhead_, windows_.size() / 2), std::memory_order_relaxed);
  touchWindows();

  tiltScratch_.clear();
  tiltScratch_.resize(kMaxDecodeThreads);
  makeTiltScratch(1);
  tiltState_.fill(0.0f);
  tiltSeen_.fill(0);
  tiltMode_ = TiltMode::Off;
  stretchesMade_ = tailStretches_;
  makeTails();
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
      decodeScratch_[t]->shareWindows = featureOn("shared-windows", true);
      decodeScratch_[t]->shareBlocks = featureOn("shared-blocks", true);
    }
}

void VoiceEngine::setGroupReads(bool on, bool tails) {
  groupReads_ = on ? 1 : 0;
  groupTails_ = tails;
  applyGroupReads();
}

void VoiceEngine::applyGroupReads() {
  const bool on = groupReads_ >= 0 ? groupReads_ == 1
                                   : lastThreads_ >= kGroupReadThreads && featureOn("group-reads", true);
  groupReadsNow_ = on;
  adaptiveReadsNow_ = groupReads_ < 0 && lastThreads_ >= static_cast<int>(kAdaptiveReadThreads) && featureOn("adaptive-pieces", true);
  for (auto& s : decodeScratch_)
    if (s != nullptr) {
      s->groupReads = on;
      s->adaptiveReads = adaptiveReadsNow_;
      s->groupTails = groupTails_;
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

int VoiceEngine::tiltGroupOf(const Voice& v) const {
  if (tiltMode_ == TiltMode::Off || v.busIndex < 0 || v.busIndex >= tiltStride_) return -1;
  // Each mix pair's buses are groups of their own in every mode, so a pair's
  // filter memory is never another pair's, even when render() or a flat
  // renderBuses() takes the pairs one after the other in the same block.
  if (v.mixBus < 0) return -1;
  const int g = v.busIndex + v.mixBus * tiltStride_;
  return g >= kTiltGroups || (tiltMode_ == TiltMode::Paired && g >= tiltBuses_) ? -1 : g;
}

int VoiceEngine::tiltGroupFor(const Voice& v, int thread, int framesNeeded) {
  if (thread < 0 || static_cast<size_t>(thread) >= tiltScratch_.size() ||
      tiltScratch_[static_cast<size_t>(thread)] == nullptr || framesNeeded > tiltFrames_)
    return -1;
  const int g = tiltGroupOf(v);
  if (g < 0) return -1;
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
    // Its last pipes went into a stretch: what the filter holds of them dies
    // away here.
    const bool left = first < 0 && aheadNow_ && tiltSeen_[static_cast<size_t>(g)] + 1 == blockCounter_;
    if (first < 0 && !left) continue;
    float* const* dest = out;
    if (tiltMode_ != TiltMode::Single) {
      // Flat: one pair's buses, each pair's group into its bus.
      const int bus = tiltMode_ == TiltMode::Flat ? g % tiltStride_ : g;
      if (busOut == nullptr || bus >= numBuses) continue;
      dest = busOut[bus];
    }
    if (dest == nullptr) continue;
    if (left) {
      for (int c = 0; c < channels; ++c) {
        float lp = tiltState_[static_cast<size_t>(g * 4 + c)];
        for (int i = 0; i < numFrames && std::fabs(lp) > 1.0e-9f; ++i) {
          lp -= a * lp;
          dest[c][i] -= lp;
        }
      }
      continue;
    }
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

void layerShelfFigures(double sampleRate, double kHz, double widthPct, double db, float out[5]) {
  shelfFigures(sampleRate, kHz, widthPct, db, out);
}

void VoiceEngine::armShelf(Voice& v, size_t index, bool keepState) {
  const bool was = v.shelf;
  v.shelf = false;
  if (v.layer == nullptr || index >= shelfFigures_.size()) return;
  ShelfFigures fig;
  float f[5];
  // The pipe's own shelves are in the frames already (SampleBuffer::shelfBaked).
  const bool baked = v.buffer != nullptr && v.buffer->shelfBaked;
  if (!baked && v.layer->voicingShelfDb != 0.0) {
    shelfFigures(sampleRate_, v.layer->voicingShelfKHz, v.layer->voicingShelfWidthPct,
                 v.layer->voicingShelfDb, f);
    fig.section[fig.count++] = ShelfSection{f[0], f[1], f[2], f[3], f[4]};
  }
  // The third and upper harmonics (#809): a shelf at the geometric middle of
  // the second and third harmonic of the pipe's pitch, half its level there,
  // most of it from the third harmonic up. A pipe whose third harmonic lies
  // above the audible band has nothing to adjust.
  // Its knob moves the level from there, a step at a time (#1626).
  const double pitch = v.harmonicHz;
  const double harmonicDb =
      v.layer->harmonicLevelDb + (v.harmonicIndex >= 0 ? (v.harmonicNow - v.harmonicCentre) * PipeLayer::kHarmonicDbPerStep
                                                       : 0.0);
  if (!baked && std::fabs(harmonicDb) > 1.0e-3 && pitch > 0.0 && 3.0 * pitch < 0.45 * sampleRate_) {
    shelfFigures(sampleRate_, pitch * std::sqrt(6.0) / 1000.0, 100.0, harmonicDb, f);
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
  if (keepState && was) return;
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
}

void VoiceEngine::stopStreamer() {
  {
    std::lock_guard<std::mutex> lock(streamMutex_);
    streamQuit_ = true;
  }
  streamCv_.notify_all();
  if (streamer_.joinable()) streamer_.join();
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
  // A pool prepared without rings has nowhere to put a tail: the voice plays
  // what is resident and goes quiet at its end.
  if (!ringsMade_ || voiceIndex >= streams_.size()) return;
  VoiceStream& st = *streams_[voiceIndex];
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
  if (!ringsMade_ || voiceIndex >= streams_.size()) return;  // none was ever armed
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

void VoiceEngine::touchWindows() {
  const size_t to = windowSlotsWanted_.load(std::memory_order_relaxed);
  for (; windowSlotsTouched_ < to; ++windowSlotsTouched_)
    for (size_t w = 0; w < 2; ++w)
      touchSharedPages(windowBytes_.data() + (windowSlotsTouched_ * 2 + w) * kWindowBytes, kWindowHead);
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
    touchWindows();
    blockCache_.watch(&aheadScratch_);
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
  // Blocks asked ahead belong to the samples about to go: an organ unloaded
  // while the streamer thread decoded one read freed memory.
  blockCache_.dropWants();
  for (size_t i = 0; i < voices_.size(); ++i) disarmStream(i);
  for (auto& v : voices_) v = Voice{};
  if (source_ != nullptr) source_->dropAll();
  awaited_.clear();
  std::fill(glances_.begin(), glances_.end(), Glance{});
  forgetTails();
  for (auto& s : speaking_) s = SpeakingPipe{};
  clearSpeakingIndex();
  heldSlots_.clear();
  heldAir_.clear();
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

void VoiceEngine::setPipeSource(PipeSource* source) {
  if (source == source_) return;
  // Voices of the source being left end with it.
  for (size_t i = 0; i < voices_.size(); ++i)
    if (voices_[i].generated) {
      voices_[i] = Voice{};
      noteGlance(i);
    }
  if (source_ != nullptr) source_->dropAll();
  source_ = source;
  if (source_ != nullptr && !voices_.empty())
    source_->prepare(sampleRate_, static_cast<int>(voices_.size()), maxFrames_);
}

int VoiceEngine::activeVoiceCount() const {
  int n = 0;
  for (size_t i = 0; i < scanEnd_; ++i)
    if (voices_[i].active()) ++n;
  return n;
}

// The next free slots, from the hint on and round the pool once. Each look
// writes the slot down and counts it if it is free: one in seven is, in no
// order a processor could guess, and a wrong guess costs more than the look.
void VoiceEngine::findFree() {
  const size_t n = voices_.size();
  size_t found = 0;
  const auto look = [&](size_t from, size_t to) {
    for (size_t i = from; i < to && found < kFreeFound; ++i) {
      freeSlots_[found] = static_cast<uint32_t>(i);
      found += (glances_[i].flags & Glance::kActive) == 0 ? 1 : 0;
    }
  };
  look(freeHint_, n);
  look(0, std::min(freeHint_, n));
  freeTaken_ = 0;
  freeFound_ = found;
  freeGoesOn_ = freeHint_;
}

int VoiceEngine::allocateVoice(bool readVoices) {
  // 1. A free slot is always best, while the player's limit leaves one.
  //    Every slot below the hint was in use when render() last looked, so the
  //    search starts there: a chord of six hundred pipes used to walk the
  //    pool from its first slot for each of them.
  const int limit = polyphony_ > 0 ? std::min(polyphony_, static_cast<int>(voices_.size()))
                                   : static_cast<int>(voices_.size());
  if (liveCount_ < limit) {
    const size_t n = voices_.size();
    // Twice: what was found before may have been taken since.
    for (int look = 0; look < 2; ++look) {
      if (look > 0 || freeHint_ != freeGoesOn_ || freeTaken_ == freeFound_) findFree();
      if (freeTaken_ == freeFound_) break;
      const size_t i = freeSlots_[freeTaken_];
      if ((glances_[i].flags & Glance::kActive) != 0) continue;
      ++freeTaken_;
      freeHint_ = freeGoesOn_ = i + 1 < n ? i + 1 : 0;
      ++liveCount_;
      ++startsNow_;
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
    if ((glances_[e.slot].flags & Glance::kRelease) == 0 || releasedTag_[e.slot] != e.tag) continue;
    releasedTag_[e.slot] = 0;
    ++stats_.stolenVoices;
    ++startsNow_;
    return static_cast<int>(e.slot);
  }
  if (!readVoices) return kReadsVoices;
  for (;;) {
    if (stealStage_ == 2 && stealBlock_ == blockCounter_) {
      while (stealNext_ < stealList_.size()) {
        const uint32_t i = stealList_[stealNext_++];
        const Voice& v = voices_[i];
        // Still what it was when the order was made: a slot already taken
        // from the list is a new voice now.
        if (!v.active() || v.startedAtBlock == blockCounter_) continue;
        ++stats_.stolenVoices;
        ++startsNow_;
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
  ++releasesNow_;
  if (releasedTag_.empty()) return;
  // Full: the entries already taken or gone stale leave, in order. At most
  // one entry a slot is live, so half the room is always free after.
  if (releasedQueue_.size() == releasedQueue_.capacity()) {
    size_t keep = 0;
    for (size_t i = releasedHead_; i < releasedQueue_.size(); ++i) {
      const ReleasedSlot e = releasedQueue_[i];
      if ((glances_[e.slot].flags & Glance::kRelease) != 0 && releasedTag_[e.slot] == e.tag)
        releasedQueue_[keep++] = e;
    }
    releasedQueue_.resize(keep);
    releasedHead_ = 0;
  }
  if (++releasedSerial_ == 0) ++releasedSerial_;
  releasedTag_[slot] = releasedSerial_;
  releasedQueue_.push_back(ReleasedSlot{static_cast<uint32_t>(slot), releasedSerial_});
}

void VoiceEngine::askReleases(const PipeLayer& layer) const {
  for (const ReleaseSample& r : layer.releases) (void)provider_(r.sample.sampleId);
}

void VoiceEngine::startAwaited() {
  for (size_t i = 0; i < awaited_.size();) {
    const VoiceStart& s = awaited_[i].start;
    const Id sample = s.layer->attacks[static_cast<size_t>(s.attackIndex)].sample.sampleId;
    if (provider_(sample) == nullptr) {
      // Still on its way, or its file was damaged and it never comes.
      if (filling_.load(std::memory_order_relaxed) && arriving_ && arriving_(sample)) ++i;
      else dropAwaited(i);
      continue;
    }
    Awaited now = awaited_[i];
    dropAwaited(i);
    now.start.startOffset = 0;
    startVoice(now.start, now.noteId);
  }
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

  const bool generated = start.layer->generated;
  if (generated && source_ == nullptr) return -1;
  const SampleBuffer* buf =
      generated ? &noRecording_ : provider_ ? provider_(attack.sample.sampleId) : nullptr;
  const bool filling = !generated && filling_.load(std::memory_order_relaxed);
  if (buf == nullptr || buf->numFrames <= 0) {
    // On its way in: the key waits for it. A noise does not, it would sound
    // apart from what made it.
    if (buf == nullptr && filling && !start.oneShot && arriving_ && arriving_(attack.sample.sampleId) &&
        awaited_.size() < awaited_.capacity()) {
      awaited_.push_back({start, noteId});
      askReleases(*start.layer);
      return kAwaited;
    }
    // Not resident: stay silent rather than block the audio thread on disk.
    ++stats_.samplesMissing;
    return -1;
  }
  if (filling) askReleases(*start.layer);
  // Held coded, and the pool was made without the windows to read it through.
  if (buf->coded != nullptr && windows_.empty()) {
    ++stats_.samplesMissing;
    return -1;
  }

  const int taken = allocateVoice();
  if (taken < 0) {
    ++stats_.startsDropped;
    return -1;
  }
  const auto slot = static_cast<size_t>(taken);
  if (generated && !startGenerated(slot, start, noteId)) return -1;
  // The free slots mostly lie in a row, and a start writes all of one: the
  // slot after the next is on its way while this one is written.
  if (const size_t ahead = slot + 2; ahead < voices_.size()) {
    prefetchLines(&voices_[ahead], sizeof(Voice));
    if (ahead < pendingStart_.size()) prefetchLines(&pendingStart_[ahead], sizeof(PendingStart));
  }
  listStart(slot, start.pipe->pipeId, start.joinSpeaking && !start.oneShot ? start.layer : nullptr, noteId);
  // A held release copies the voice as it started, so its setup is not left
  // for later.
  const bool now = !lazyStarts_ || start.layer->independentRelease || pendingStart_.size() != voices_.size();
  if (!now) pendingStart_[slot].start = start;
  writeStart(slot, start, *buf, noteId, now);
  if (start.layer->independentRelease) holdRelease(voices_[slot], noteId);
  return taken;
}

// A pipe with no recording begins at its source, on the audio thread. False
// when the source has no such pipe or no voice left for it: the slot is then
// free, without the voice it was taken from.
bool VoiceEngine::startGenerated(size_t slot, const VoiceStart& start, uint64_t noteId) {
  dropGenerated(slot);
  if (source_->start(static_cast<int>(slot), *start.pipe, *start.layer, noteId)) return true;
  ++stats_.startsDropped;
  voices_[slot] = Voice{};
  setSpeaking(slot, SpeakingPipe{});
  if (heldAt_[slot] >= 0) dropHeldAt(static_cast<size_t>(heldAt_[slot]));
  noteGlance(slot);
  return false;
}

// The slot is wanted for another voice: its source lets go of the pipe that
// sounds there. On any render thread, as writeStart.
void VoiceEngine::dropGenerated(size_t slot) {
  Voice& v = voices_[slot];
  if (!v.generated) return;
  if (source_ != nullptr) source_->drop(static_cast<int>(slot));
  v.generated = false;
}

// The key let go: the pipe dies away on its own, within the release length set
// for the organ or its rank.
void VoiceEngine::letGoGenerated(const Voice& v, size_t slot) {
  if (source_ != nullptr) source_->release(static_cast<int>(slot), tailLimitMs(v));
}

int VoiceEngine::tailLimitMs(const Voice& v) const {
  const int organ = releaseTailMs_.load(std::memory_order_relaxed);
  return v.releaseTailMs > 0 && (organ <= 0 || v.releaseTailMs < organ) ? v.releaseTailMs : organ;
}

// A start's place among the others: the audio thread's part of it.
void VoiceEngine::listStart(size_t slot, Id pipeId, const PipeLayer* speaking, uint64_t noteId) {
  addHeld(slot, pipeId);
  heldKey_[slot] = noteId;
  setSpeaking(slot, speaking != nullptr ? SpeakingPipe{pipeId, speaking} : SpeakingPipe{});
}

// The voice in the slot it was given. Everything here is that slot's own, so
// any render thread may write it while the audio thread waits.
void VoiceEngine::writeStart(size_t slot, const VoiceStart& start, const SampleBuffer& buf, uint64_t noteId,
                             bool now) {
  // What the audio thread's other work reads before this voice's first
  // render: its phase, routing, wind draw, steal order and whether it is
  // struck. The rest is finishStart's.
  const AttackSample& attack = start.layer->attacks[static_cast<size_t>(start.attackIndex)];
  const bool generated = start.layer->generated;
  dropGenerated(slot);
  Voice& v = voices_[slot];
  v = Voice{};
  v.generated = generated;
  v.phase = VoicePhase::Attack;
  v.buffer = &buf;
  v.pipeId = start.pipe->pipeId;
  v.sampleId = attack.sample.sampleId;
  v.noteId = noteId;
  v.attackId = start.attackId != 0 ? start.attackId : attack.id;
  v.attackIndex = start.attackIndex;
  v.attackVelocity = start.velocity;
  v.gain = start.gain;
  v.layer = start.layer;
  v.releaseAsksControl = start.layer->releaseSelectControlId != 0;
  v.busIndex = start.busIndex;
  v.mixBus = start.mixBus;
  v.windIndex = start.windIndex;
  v.windAmpDepth = start.windAmpDepth;
  v.windPitchDepth = start.windPitchDepth;
  v.releaseTailMs = start.releaseTailMs;
  {
    // A release started as a voice of its own begins from the chest as it
    // is now, and keeps that; a sustaining one follows it from here on.
    const WindMod w = windForPipe(windModFor(v.windIndex), v.windAmpDepth, v.windPitchDepth);
    v.heldWindAmp = w.ampMul;
    v.heldWindPitch = w.pitchRatio;
  }
  // The air draw's drift is stepped when the wind's demand is gathered, which
  // comes before the voice's first render.
  HeldAir& air = heldAir_[static_cast<size_t>(heldAt_[slot])];
  air.windIndex = start.windIndex;
  air.flow = start.windFlowKgPerSec;
  air.drifts = start.windIndex >= 0 && start.windFlowRandom.active();
  if (air.drifts) airWalk_[slot].start(start.windFlowRandom, start.windRandomSeed);
  v.voicingGain = v.voicingTarget = start.voicingGain;
  v.startedAtBlock = blockCounter_;
  v.startedAtFrame = framesRendered_;

  // The ODF wins over the file when it declares a loop, because the sample set
  // author edited the ODF to fix a bad or missing chunk. A declared loop that
  // does not fit the resident audio is ignored rather than clamped — a clamped
  // loop invents a pitch, which is worse than a note that stops.
  // A percussive pipe is struck: its file's loop is not used, as GrandOrgue
  // leaves it unread.
  const bool once = start.oneShot || start.layer->percussive || generated;
  v.loopStart = once ? -1 : buf.loopStart;
  v.loopEnd = once ? -1 : buf.loopEnd;
  if (!once && start.loopStartOverride >= 0 &&
      start.loopEndOverride > start.loopStartOverride &&
      start.loopEndOverride <= buf.numFrames) {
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
  // A generated pipe sounds for as long as it is held.
  v.percussive = start.layer->percussive ||
                 (!start.oneShot && !v.loops() && start.layer->releases.empty() &&
                  !start.layer->releasesLeftOut && !generated);
  // If only this sample's head is resident, tell the streamer to start
  // fetching the rest. It has from now until the voice reaches the end of the
  // head — seconds — which is why a two second ring is ample. Armed here,
  // with a lazy start too: the streamer's lead starts at the note-on.
  if (buf.streams()) armStream(slot, buf, buf.numFrames);
  else disarmStream(slot);
  if (now) {
    finishStart(v, slot, start, noteId);
  } else {
    pendingStart_[slot].noteId = noteId;
    v.pending = Voice::kPendingStart;
  }
  noteGlance(slot);
}

bool VoiceEngine::chordsTogether() const {
  return lazyStarts_ && pendingStart_.size() == voices_.size() && pendingRelease_.size() == voices_.size() &&
         pendingChosen_.size() == voices_.size() && !heldPipeHead_.empty() && heldReleaseCount_ == 0 &&
         awaited_.empty() && !filling_.load(std::memory_order_relaxed) &&
         !logReleases_.load(std::memory_order_acquire);
}

const SampleBuffer* VoiceEngine::chordSample(Id pipeId, const PipeLayer& layer, int attackIndex) const {
  if (layer.independentRelease || layer.generated || !provider_ || attackIndex < 0 ||
      attackIndex >= static_cast<int>(layer.attacks.size()))
    return nullptr;
  const SampleBuffer* buf = provider_(layer.attacks[static_cast<size_t>(attackIndex)].sample.sampleId);
  if (buf == nullptr || buf->numFrames <= 0 || (buf->coded != nullptr && windows_.empty())) return nullptr;
  return speaks(pipeId, layer) ? nullptr : buf;
}

bool VoiceEngine::speaks(Id pipeId, const PipeLayer& layer) const {
  if (pipeId == 0) return false;
  for (int32_t at = speakingHead_[speakingBucket(pipeId)]; at >= 0; at = speakingNext_[static_cast<size_t>(at)]) {
    const auto slot = static_cast<size_t>(at);
    if (speaking_[slot].pipeId == pipeId && speaking_[slot].layer == &layer &&
        (glances_[slot].flags & (Glance::kActive | Glance::kRelease)) == Glance::kActive)
      return true;
  }
  return false;
}

int VoiceEngine::takeStart(Id pipeId, const PipeLayer& layer, uint64_t noteId, int bus, int mixBus) {
  if (speaks(pipeId, layer)) return kJoins;
  const int taken = allocateVoice(false);
  if (taken < 0) return taken;
  const auto slot = static_cast<size_t>(taken);
  // Its place in the chain of its pipe is chainStart's, unless a slot let go
  // and not passed by any reader since stands there for the same pipe.
  const bool held = heldAt_[slot] >= 0;
  if (!held) placeHeld(slot);
  if (!held || heldPipe_[slot] != pipeId) {
    if (held) unlinkHeldPipe(slot);
    heldPipe_[slot] = kNoPipe;
  }
  heldKey_[slot] = noteId;
  setSpeaking(slot, SpeakingPipe{pipeId, &layer});
  glances_[slot] = Glance{Glance::kActive | Glance::kPlayable, 0, static_cast<int16_t>(bus),
                          static_cast<int16_t>(mixBus)};
  return taken;
}

void VoiceEngine::chainStart(Id pipeId, int slot) {
  if (heldPipe_[static_cast<size_t>(slot)] == kNoPipe) linkHeldPipe(static_cast<size_t>(slot), pipeId);
}

int VoiceEngine::writeChordRelease(uint64_t noteId, Id pipeId, const NoteRelease& release, int32_t* slots, int room) {
  int n = 0;
  for (int32_t at = heldPipeHead_[speakingBucket(pipeId)]; at >= 0; at = heldPipeNext_[static_cast<size_t>(at)]) {
    const auto slot = static_cast<size_t>(at);
    if (heldPipe_[slot] != pipeId) continue;
    if (n == room) return -1;
    if ((glances_[slot].flags & (Glance::kActive | Glance::kRelease)) != Glance::kActive) {
      slots[n++] = ~at;
      continue;
    }
    // Held by another key too, or struck: one by one.
    const Voice& v = voices_[slot];
    if (v.pipeId != pipeId || v.noteId != noteId || v.holderCount > 0 || v.percussive) return -1;
    slots[n++] = at;
  }
  for (int k = 0; k < n; ++k)
    if (slots[k] >= 0) {
      Voice& v = voices_[static_cast<size_t>(slots[k])];
      writeRelease(v, static_cast<size_t>(slots[k]), releaseAsLetGo(v, release, false));
    }
  return n;
}

void VoiceEngine::takeRelease(Id pipeId, const int32_t* slots, int count, int list) {
  for (int k = 0; k < count; ++k) {
    if (slots[k] < 0) {
      if (list != 0) continue;
      if (const int32_t i = heldAt_[static_cast<size_t>(~slots[k])]; i >= 0) dropHeldAt(static_cast<size_t>(i));
      continue;
    }
    const auto slot = static_cast<size_t>(slots[k]);
    if (list == 1) setSpeaking(slot, SpeakingPipe{});
    if (list == 2 && pipeId != 0) recordPipeClosed(pipeId, framesRendered_);
    if (list == 3) {
      stealStage_ = 0;
      queueReleased(slot);
    }
  }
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
  // soonest, and the streamer thread has them ready by then. A set coded in
  // groups needs none of it: a tail decodes what its first block plays, and
  // a chord's thousands of requests, each under the cache's one lock, held
  // the render threads up (#1676).
  // Asked of the engine, never of a thread's scratch: that thread changes its
  // own while it lines a release up (alignPendingRelease).
  const bool byGroups = !decodeScratch_.empty() && decodeScratch_[0] != nullptr && groupTails_ &&
                        buf->coded != nullptr && splitRiceHasGroups(*buf->coded) &&
                        (groupReadsNow_ || (adaptiveReadsNow_ && splitRiceIsAdaptive(*buf->coded))) &&
                        !alignTable_.load(std::memory_order_relaxed);
  if (!byGroups && start.layer != nullptr && provider_ && blockCache_.active())
    for (const auto& r : start.layer->releases)
      if (const SampleBuffer* rb = provider_(r.sample.sampleId); rb != nullptr && rb->coded != nullptr)
        blockCache_.want(*rb->coded, 0);
  v.pipeBassDb = start.pipeBassDb;
  v.pipeBrightDb = start.pipeBrightDb;
  // The pitch the pipe sounds: its recording's, else its key's at its rank's
  // footage.
  v.harmonicHz = 0.0;
  v.harmonicIndex = start.harmonicIndex;
  v.harmonicNow = start.harmonicFrom;
  v.harmonicCentre = start.harmonicCentre;
  v.windTiltScale = start.layer != nullptr ? static_cast<float>(start.layer->harmonicFlowScale()) : 1.0f;
  if (start.layer != nullptr && (start.layer->harmonicLevelDb != 0.0 || start.harmonicIndex >= 0)) {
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
  dropGenerated(s);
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
    noteGlance(s);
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
  decltype(buf.pcm16) counts(buf.pcm24.size());
  for (size_t i = 0; i < counts.size(); ++i)
    counts[i] = static_cast<int16_t>(static_cast<uint16_t>(buf.pcm24[i].b[1] | (buf.pcm24[i].b[2] << 8)));
  buf.pcm16 = std::move(counts);
  buf.pcmScale = std::ldexp(buf.pcmScale, 8);
  decltype(buf.pcm24)().swap(buf.pcm24);
  return true;
}

bool codeSampleBuffer(SampleBuffer& buf, SplitRiceLevel level, LossyLevel lossy, CodeRoom* room) {
  const bool ready = room != nullptr && std::exchange(room->ready, false);
  if (buf.coded != nullptr) return true;
  if (buf.numFrames <= 0 || buf.numChannels < 1 || buf.numChannels > kSplitRiceMaxChannels)
    return false;
  const bool wide = ready || !buf.pcm24.empty();
  if (!wide && buf.pcm16.empty()) return false;
  const auto count = static_cast<size_t>(buf.numFrames) * static_cast<size_t>(buf.numChannels);
  std::vector<int32_t> own;
  std::vector<int32_t>& values = room != nullptr ? room->values : own;
  if ((ready ? values.size() : wide ? buf.pcm24.size() : buf.pcm16.size()) != count) return false;
  values.resize(count);
  uint32_t bits = 0;  // every value's bits, or'ed: the low ones no value uses
  if (ready) {
    for (const int32_t v : values) bits |= static_cast<uint32_t>(v);
  } else if (wide) {
    // A count and the byte before it are one read of four bytes; its sign
    // comes down with the shift. The first has no byte before it.
    const unsigned char* const p = buf.pcm24.data()->b;
    const auto count24 = [](uint32_t b0, uint32_t b1, uint32_t b2) {
      return static_cast<int32_t>(b0 << 8 | b1 << 16 | b2 << 24) >> 8;
    };
    bits = static_cast<uint32_t>(values[0] = count24(p[0], p[1], p[2]));
    for (size_t i = 1; i < count; ++i) {
      const unsigned char* const b = p + 3 * i - 1;
      values[i] = static_cast<int32_t>(static_cast<uint32_t>(b[0]) | static_cast<uint32_t>(b[1]) << 8 |
                                       static_cast<uint32_t>(b[2]) << 16 | static_cast<uint32_t>(b[3]) << 24) >> 8;
      bits |= static_cast<uint32_t>(values[i]);
    }
  } else {
    for (size_t i = 0; i < count; ++i) bits |= static_cast<uint32_t>(values[i] = buf.pcm16[i]);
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
  if (!encodeSplitRice(values.data(), frames, buf.numChannels, depth, *stream, nullptr, level,
                       room != nullptr ? &room->coded : nullptr)) {
    // Not coded: the counts the buffer never had are put in it.
    if (ready) buf.pcm24.resize(count);
    for (size_t i = 0; ready && i < count; ++i) {
      const auto v = static_cast<uint32_t>(values[i]) << shift;
      buf.pcm24[i] = {{static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v >> 16)}};
    }
    return false;
  }
  stream->shifts = std::move(shifts);
  buf.coded = std::move(stream);
  buf.pcmScale = std::ldexp(buf.pcmScale, shift);
  if (room != nullptr) room->counts.swap(buf.pcm24);
  decltype(buf.pcm24)().swap(buf.pcm24);
  decltype(buf.pcm16)().swap(buf.pcm16);
  return true;
}

bool uncodeSampleBuffer(SampleBuffer& buf) {
  if (buf.coded == nullptr || buf.numFrames <= 0 || buf.numChannels < 1) return false;
  const auto count = static_cast<size_t>(buf.numFrames) * static_cast<size_t>(buf.numChannels);
  std::vector<int32_t> values(count);
  if (!decodeSplitRiceFrames(*buf.coded, 0, static_cast<uint64_t>(buf.numFrames), values.data())) return false;
  if (buf.coded->bitDepth == 24) {
    buf.pcm24.resize(count);
    for (size_t i = 0; i < count; ++i) {
      const auto v = static_cast<uint32_t>(values[i]);
      buf.pcm24[i] = {{static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v >> 16)}};
    }
  } else if (buf.coded->bitDepth == 16) {
    buf.pcm16.resize(count);
    for (size_t i = 0; i < count; ++i) buf.pcm16[i] = static_cast<int16_t>(values[i]);
  } else {
    return false;
  }
  buf.coded.reset();
  return true;
}

void VoiceEngine::noteOff(uint64_t noteId, const NoteRelease& release) {
  releaseVoices(noteId, 0, release);
}

// pipeId 0 means every pipe of the note; otherwise only that one.
void VoiceEngine::releaseVoices(uint64_t noteId, Id pipeId,
                                const NoteRelease& release) {
  if (heldReleaseCount_ > 0) letGoReleases(noteId, pipeId, release);
  for (size_t i = 0; i < awaited_.size();)
    if (awaited_[i].noteId == noteId && (pipeId == 0 || awaited_[i].start.pipe->pipeId == pipeId)) dropAwaited(i);
    else ++i;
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

  const NoteRelease rel = releaseAsLetGo(v, release, independent);
  if (!now) {
    writeRelease(v, slot, rel);
    queueReleased(slot);
    return;
  }
  v.phase = VoicePhase::Release;
  v.releasedAtBlock = blockCounter_;
  noteGlance(slot);
  queueReleased(slot);
  if (v.generated)
    letGoGenerated(v, slot);
  else
    finishRelease(v, rel, independent, true);
  noteGlance(slot);
}

NoteRelease VoiceEngine::releaseAsLetGo(const Voice& v, const NoteRelease& release, bool independent) const {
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
  if (v.releaseAsksControl && (independent || !v.layer->percussive) && controlReader_)
    rel.ctsValue = controlReader_(v.layer->releaseSelectControlId);
  return rel;
}

// The voice's own part of a note-off, for any render thread, as writeStart.
// Which release, the swap, alignment and crossfade wait for the voice's
// first render, in this same block, on the thread that has it: a chord let go
// is thousands of them. Where releases can stream, the choice is made now and
// its tail's stream armed, so the streamer's lead starts at the note-off.
void VoiceEngine::writeRelease(Voice& v, size_t slot, const NoteRelease& rel) {
  v.phase = VoicePhase::Release;
  v.releasedAtBlock = blockCounter_;
  if (v.generated) {
    // No release to choose: the source ends the pipe its own way.
    letGoGenerated(v, slot);
    noteGlance(slot);
    return;
  }
  int chosen = kChooseHere;
  if (ringsMade_) {
    chosen = chooseRelease(v, rel, false);
    if (const SampleBuffer* relBuf = releaseBufferFor(v, chosen); relBuf != nullptr && relBuf->numFrames > 0) {
      if (relBuf->streams()) armStream(slot, *relBuf, relBuf->numFrames);
      else disarmStream(slot);
    }
  }
  pendingChosen_[slot] = chosen;
  pendingRelease_[slot] = rel;
  v.pending |= Voice::kPendingRelease;
  noteGlance(slot);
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
  const bool chooseHere = preChosen == kChooseHere;
  const int chosen = chooseHere ? chooseRelease(v, release, independent) : preChosen;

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
    // A release filtered at load and an attack that was not, or the other
    // way round: the voice's shelves follow the frames it now reads.
    const bool shelfWas = oldBuf != nullptr && oldBuf->shelfBaked;
    v.buffer = relBuf;
    v.sampleId = relSampleId;
    if (relBuf->shelfBaked != shelfWas) armShelf(v, static_cast<size_t>(&v - voices_.data()), true);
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
    if (v.layer->releaseDecayDbPerSec > 0.0)
      v.releaseFall = static_cast<uint16_t>(std::lround(100.0 * std::min(v.layer->releaseDecayDbPerSec, 600.0)));
    // The live release tail (#1747): the release falls to silence over the
    // set length, the steeper of this and a staccato fade winning. A rank's
    // own length counts where it is the shorter (#1784).
    if (const int tailMs = tailLimitMs(v); tailMs > 0) {
      const auto step = static_cast<float>(v.releaseLevel / (tailMs * sampleRate_ / 1000.0));
      if (step > v.releaseLevelStep) v.releaseLevelStep = step;
    }
    // A release is a one-shot: it must not inherit the attack's loop.
    v.loopStart = -1;
    v.loopEnd = -1;
    // The voice has swapped to a different sample, so its ring has to follow.
    // Releases are the samples worth streaming: several seconds each, played
    // once, straight through, and never looped.
    const size_t slot = static_cast<size_t>(&v - voices_.data());
    if (chooseHere) {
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
  DecodedWindow* const a = &windows_[index * 2];
  DecodedWindow* const b = &windows_[index * 2 + 1];
  // The two periods the match reads of each side, held in its window first:
  // by groups, not the whole block. A key let go in the attack had a block of
  // 4096 frames decoded for them, and a chord of a full registration as many
  // blocks as it has pipes.
  releasealign::Unpacked oldHeld, newHeld;
  const bool table = alignTable_.load(std::memory_order_relaxed);
  if (!table && v.alignPeriod > 0.0 && v.alignPeriod < 1900.0) {
    // So for this read, whatever the voices play by.
    const bool reads = scratch.groupReads, tails = scratch.groupTails;
    scratch.groupReads = scratch.groupTails = true;
    const auto hold = [&](const SampleBuffer& buf, DecodedWindow& w, double cursor, double step, int64_t loopEnd) {
      releasealign::Unpacked u;
      if (buf.coded == nullptr || cursor < 0.0 || !splitRiceHasGroups(*buf.coded)) return u;
      const auto at = static_cast<int64_t>(cursor);
      auto last = std::min<int64_t>(at + static_cast<int64_t>(2.0 * v.alignPeriod * step) + 2, buf.numFrames - 1);
      if (loopEnd > at) last = std::min(last, loopEnd - 1);
      if (last - at >= kWindowFrames - 2 * kSplitRiceGroupFrames) return u;
      scratch.onceUnlessCached = true;
      scratch.onceBefore = 0;
      scratch.ahead = 0;
      if (holdFrames(w, *buf.coded, std::max<int64_t>(0, at - 1), last, scratch))
        u = {w.data, w.form == ValueForm::I24, w.start, w.count};
      return u;
    };
    const bool loops = v.xfadeOldLoopStart >= 0 && v.xfadeOldLoopEnd > v.xfadeOldLoopStart;
    oldHeld = hold(*ob, v.window == 0 ? *b : *a, v.xfadeOldCursor, v.xfadeRatioScale, loops ? v.xfadeOldLoopEnd : 0);
    if (!rb->releaseStart.has(v.cursor, v.alignPeriod)) newHeld = hold(*rb, v.window == 0 ? *a : *b, v.cursor, 1.0, 0);
    scratch.groupReads = reads;
    scratch.groupTails = tails;
  }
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
      table
          ? alignReleaseTableWith(*ob, reader(*ob), v.xfadeOldCursor, v.xfadeOldLoopStart,
                                  v.xfadeOldLoopEnd, v.xfadeRatioScale, *rb, reader(*rb), v.cursor)
          : alignReleaseWith(*ob, reader(*ob), v.xfadeOldCursor, v.xfadeOldLoopStart,
                             v.xfadeOldLoopEnd, v.xfadeRatioScale, *rb, reader(*rb), v.cursor,
                             v.alignPeriod, oldHeld, newHeld);
  if (al.aligned) v.cursor += std::round(al.offset);  // a whole frame, as above
}

void VoiceEngine::renderVoice(Voice& v, float* const* out, int numChannels,
                              int numFrames, int thread, int frameOffset) {
  const size_t index = static_cast<size_t>(&v - voices_.data());
  DecodeScratch* const scratch =
      thread >= 0 && static_cast<size_t>(thread) < decodeScratch_.size()
          ? decodeScratch_[static_cast<size_t>(thread)].get()
          : nullptr;
  const SharedWindows lent(scratch);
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
  followHarmonics(v, index);
  const bool meter = meterSlices_ > 0 && static_cast<int>(index % static_cast<size_t>(meterSlices_)) == meterSlice_;
  const float tilt = windTiltFor(v);
  if (!v.shelf && !meter && tilt == 0.0f && v.windTiltWas == 0.0f && !v.generated) {
    renderVoiceRaw(v, index, out, numChannels, numFrames, scratch, frameOffset);
    return;
  }
  const int group = (tilt != 0.0f || v.windTiltWas != 0.0f) && !v.shelf && !v.generated
                        ? tiltGroupFor(v, thread, frameOffset + numFrames)
                        : -1;
  renderVoiceNow(v, index, out, numChannels, numFrames, thread, scratch, meter, tilt, group, frameOffset);
}

// A harmonics knob moved since the last block: the shelf follows (#1626).
void VoiceEngine::followHarmonics(Voice& v, size_t index) {
  if (harmonicValues_ == nullptr || v.harmonicIndex < 0 || v.harmonicIndex >= harmonicCount_) return;
  const int now = harmonicValues_[v.harmonicIndex];
  if (now == v.harmonicNow) return;
  v.harmonicNow = now;
  armShelf(v, index, true);
}

float VoiceEngine::windTiltFor(const Voice& v) const {
  if (windBrightness_ <= 0.0f || v.windIndex < 0 || windMods_ == nullptr || v.windIndex >= windCount_) return 0.0f;
  // A tail keeps the wind it last spoke with, as its level does.
  const float amp = v.phase == VoicePhase::Release
                        ? v.heldWindAmp
                        : windForPipe(windModFor(v.windIndex), v.windAmpDepth, v.windPitchDepth).ampMul;
  const float t = std::clamp((amp - 1.0f) * windBrightness_ * v.windTiltScale, -0.6f, 0.6f);
  return std::fabs(t) < 1.0e-3f ? 0.0f : t;
}

// A shelved voice, or a voice the meters measure this block, is rendered
// alone into this thread's buffer, a chunk at a time, passed through its shelf
// channel by channel and added to the output. A metered voice leaves its peak,
// taken before a filter it shares with its chest, and sounds as it did.
// A generated voice always is: it has one channel, and its source adds it.
void VoiceEngine::renderVoiceNow(Voice& v, size_t index, float* const* out, int numChannels,
                                 int numFrames, int thread, DecodeScratch* scratch, bool meter, float tilt,
                                 int tiltGroup, int frameOffset, float* const* tiltInto) {
  std::vector<float>* buf =
      thread >= 0 && static_cast<size_t>(thread) < shelfScratch_.size()
          ? shelfScratch_[static_cast<size_t>(thread)].get()
          : nullptr;
  const bool generated = v.generated;
  if (buf == nullptr || (numChannels > numChannels_ && !generated)) {
    if (!generated) renderVoiceRaw(v, index, out, numChannels, numFrames, scratch, frameOffset);
    return;
  }
  constexpr int kMaxChannels = 16;
  const int channels = generated ? 1 : std::min(numChannels, kMaxChannels);
  float* planes[kMaxChannels];
  for (int c = 0; c < channels; ++c) planes[c] = buf->data() + static_cast<size_t>(c) * kShelfChunk;
  const ShelfFigures& f = shelfFigures_[index];
  const int sections = v.shelf ? f.count : 0;
  float peak = 0.0f;
  float* const state = shelfState_.data() + index * static_cast<size_t>(numChannels_) * kShelfStates;
  for (int done = 0; done < numFrames && v.active();) {
    const int n = std::min(kShelfChunk, numFrames - done);
    for (int c = 0; c < channels; ++c) std::fill(planes[c], planes[c] + n, 0.0f);
    renderVoiceRaw(v, index, planes, channels, n, scratch, frameOffset + done);
    // The wind's tilt (#1322): the part above the low-pass, more or less of
    // it, ramped across the block from where it stood.
    // In a shared group (setChestTilt) the pipe adds its sound times the ramp's
    // start and times its slope to the group's planes, and the group is
    // filtered once after the render. A pipe that started late in the block
    // ramps from there: its start is moved back by the frames before it.
    // A tail ahead of time keeps the wind it last spoke with: its sound times
    // its tilt goes beside the stretch, filtered as that is played.
    if (tiltInto != nullptr) {
      const float step = (tilt - v.windTiltWas) / static_cast<float>(numFrames);
      for (int c = 0; c < std::min(channels, TailRings::kTilts); ++c) {
        const float* x = planes[c];
        float* t = tiltInto[c] + done;
        for (int i = 0; i < n; ++i) t[i] += (v.windTiltWas + step * static_cast<float>(done + i)) * x[i];
      }
    } else if (tiltGroup >= 0) {
      const float step = (tilt - v.windTiltWas) / static_cast<float>(numFrames);
      const float start = v.windTiltWas - step * static_cast<float>(frameOffset);
      for (int c = 0; c < std::min(channels, 2); ++c) {
        const float* x = planes[c];
        float* cs = tiltPlane(thread, tiltGroup, 0, c) + frameOffset + done;
        float* ds = tiltPlane(thread, tiltGroup, 1, c) + frameOffset + done;
        for (int i = 0; i < n; ++i) {
          cs[i] += start * x[i];
          ds[i] += step * x[i];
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
      // to the output. Metered or generated, the last one stays in place too,
      // and the plane is measured and added below.
      float* x = planes[c];
      float* y = out[c] + done;
      // Only the wind's tilt: the plane as it is.
      if (sections == 0 && !meter && !generated) {
        for (int i = 0; i < n; ++i) y[i] += x[i];
        continue;
      }
      for (int s = 0; s < sections; ++s) {
        const ShelfSection& q = f.section[s];
        float* z = state + c * kShelfStates + s * 2;
        float z1 = z[0], z2 = z[1];
        if (s + 1 < sections || meter || generated) {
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
        for (int i = 0; i < n; ++i) peak = std::max(peak, std::fabs(x[i]));
        if (!generated)
          for (int i = 0; i < n; ++i) y[i] += x[i];
      }
    }
    if (generated && source_ != nullptr) {
      float* to[kMaxChannels];
      const int outs = std::min(numChannels, kMaxChannels);
      for (int c = 0; c < outs; ++c) to[c] = out[c] + done;
      source_->place(static_cast<int>(index), planes[0], to, outs, n, frameOffset + done, PipeSource::busOf(v.mixBus, v.busIndex));
    }
    done += n;
  }
  // A tail ahead of its time goes through its swell box as it is played.
  if (meter) heard(index, peak * (v.ahead ? overBox(boxNow_, v.busIndex) : 1.0f), v.rankIndex, v.mixBus);
  v.windTiltWas = tilt;
}

void VoiceEngine::renderVoiceRaw(Voice& v, size_t index, float* const* out, int numChannels,
                                 int numFrames, DecodeScratch* scratch, int at) {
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
      renderVoiceFrom<int16_t, true>(v, index, out, numChannels, numFrames, scratch, at);
    else
      renderVoiceFrom<Pcm24, true>(v, index, out, numChannels, numFrames, scratch, at);
    if (v.buffer->streams()) publishReadPosition(index, v);
    fallReleaseLevel(v, index, numFrames);
    return;
  }
  // Twenty-bit storage is tested before the others: it is compact too, and a
  // 20-bit buffer read as 16-bit counts sounds like noise.
  if (v.buffer != nullptr && v.buffer->packed20())
    renderVoiceFrom<Pcm20, false>(v, index, out, numChannels, numFrames, scratch, at);
  else if (v.buffer != nullptr && v.buffer->wide())
    renderVoiceFrom<Pcm24, false>(v, index, out, numChannels, numFrames, scratch, at);
  else if (v.buffer != nullptr && v.buffer->compact())
    renderVoiceFrom<int16_t, false>(v, index, out, numChannels, numFrames, scratch, at);
  else
    renderVoiceFrom<float, false>(v, index, out, numChannels, numFrames, scratch, at);
  // Only a streaming sample has a ring to tell where it reads.
  if (v.buffer != nullptr && v.buffer->streams()) publishReadPosition(index, v);
  fallReleaseLevel(v, index, numFrames);
}

float VoiceEngine::releaseFallOver(const Voice& v, int numFrames) const {
  return static_cast<float>(std::pow(10.0, -0.01 * v.releaseFall * numFrames / sampleRate_ / 20.0));
}

void VoiceEngine::fallReleaseLevel(Voice& v, size_t index, int numFrames) {
  if (v.releaseFall > 0 && v.phase == VoicePhase::Release && v.releaseIsSample) {
    v.releaseLevel *= releaseFallOver(v, numFrames);
    // 100 dB down nothing is left of it.
    if (v.releaseLevel < 1.0e-5f) {
      v.releaseLevel = 0.0f;
      v.phase = VoicePhase::Idle;
      disarmStream(index);
      return;
    }
  }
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
                                  int numFrames, DecodeScratch* scratch, int at) {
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
  // A frame between two of the sample's is made from four of them, or from
  // eight (setEightTaps): how many lie before the position's own and after it.
  const bool eight = eightTaps_.load(std::memory_order_relaxed) && bufChannels <= 2 && v.ratio < 8.0;
  const simd::Taps taps = eight ? simd::Taps::Eight : simd::Taps::Four;
  const int64_t before = eight ? 3 : 1;
  const int64_t after = eight ? 4 : 2;
  const int64_t holdAhead = eight ? kHoldAheadEight : kHoldAhead;
  // The first position a run may read at from frames held from `base` on.
  // Before the sample's first one there is silence, which a run knows.
  const auto runStart = [&](int64_t base) { return static_cast<double>(base > 0 ? base + before : 1); };
  // The frames a loop's end is kept clear of: the last a run reads there.
  const int64_t seam = after + 1;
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
  // filter applies the level now, so the tail is scaled by then over now. One
  // that goes into a stretch is scaled by then alone: the stretch is played
  // at one over the level of its block.
  float behindBox = 1.0f;  // what the shades leave of the voice's own level
  bool boxKnown = true;
  if (enclosureLevels_ != nullptr && v.busIndex >= 0 && v.busIndex < enclosureCount_) {
    const float now = enclosureLevels_[v.busIndex];
    if (v.phase != VoicePhase::Release) v.heldEnclosureLevel = now;
    if (v.ahead) {
      wind.ampMul *= v.heldEnclosureLevel;
    } else {
      behindBox = now;
      boxKnown = v.heldEnclosureLevel > 0.0f;
      if (v.phase == VoicePhase::Release && boxKnown && now > 1.0e-4f) wind.ampMul *= v.heldEnclosureLevel / now;
    }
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
  const double windRatio = simd::onGrid(wanted);
  v.cursor = simd::onGrid(v.cursor);
  // The tremulant, as a ramp across the block. Its own value is a signed
  // swing in -1..1; this pipe's depths turn that into a gain and a pitch.
  TremMod trem = tremModFor(v.tremIndex);
  if (at > 0) {
    trem.ampStart += trem.ampStep * static_cast<float>(at);
    trem.pitchStart += trem.pitchStep * static_cast<double>(at);
  }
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
  // The pitch the tremulant gives this pipe: the step of the block's first
  // frame, and what the step grows by from one frame to the next. Both ends of
  // the block are the tremulant's own; between them the step goes in a
  // straight line, a ten-millionth of itself at most from the curve a line in
  // semitones makes. On the grid the positions are kept on (SimdRun.h) such a
  // line makes every position of a run exact, and all of them at once.
  double sweep = windRatio;
  double sweepGrow = 0.0;
  const auto sweepTo = [&](double semitones0, double semitones1) {
    if (semitones0 == 0.0 && semitones1 == 0.0) return;
    const double from = windRatio * std::exp2(semitones0 / 12.0);
    const double to = windRatio * std::exp2(semitones1 / 12.0);
    sweep = simd::onGrid(from);
    sweepGrow = simd::growOnGrid((to - from) / static_cast<double>(numFrames));
  };
  const bool drifting = tremMoving && v.tremWalk.on() && numFrames > 0;
  if (tremMoving && !drifting && numFrames > 0)
    sweepTo(v.tremPitchDepth * trem.pitchStart,
            v.tremPitchDepth * (trem.pitchStart + trem.pitchStep * static_cast<double>(numFrames)));
  // The level the tremulant swings this pipe by, frame by frame: 1 + depth x
  // phase, the phase moving by a step a frame.
  // Read only under a tremulant in motion: it lies in the voice's cold lines,
  // and at rest its product with the swing is zero either way.
  float ampDepth = tremMoving ? v.tremAmpDepth : 0.0f;
  float ampStep = trem.ampStep;
  // The drift of this pipe's share of the tremulant (#806). The depth moves
  // from one block to the next and is ramped across the block with the
  // swing, so the level and the pitch follow it without a step.
  if (drifting) {
    const double m0 = v.tremWalk.multiplier();
    const double m1 = v.tremWalk.step(static_cast<double>(numFrames) / sampleRate_);
    const float n = static_cast<float>(numFrames);
    const float d0 = v.tremAmpDepth * static_cast<float>(m0) * tremPhase;
    const float d1 = v.tremAmpDepth * static_cast<float>(m1) * (tremPhase + trem.ampStep * n);
    ampDepth = 1.0f;
    tremPhase = d0;
    ampStep = (d1 - d0) / n;
    sweepTo(v.tremPitchDepth * m0 * trem.pitchStart,
            v.tremPitchDepth * m1 * (trem.pitchStart + trem.pitchStep * static_cast<double>(numFrames)));
  }
  // Out of its stretch, where the tremulant stood still, under one that moves
  // by now: from rest to its swing over these frames.
  if (v.fromRest) {
    v.fromRest = false;
    if (tremMoving && numFrames > 0) {
      const float end = ampDepth * (tremPhase + ampStep * static_cast<float>(numFrames));
      ampDepth = 1.0f;
      tremPhase = 0.0f;
      ampStep = end / static_cast<float>(numFrames);
    }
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
    const float last = v.ahead ? v.heardLevel : v.blockLevel;
    v.blockLevel = now;
    const float heard = now * behindBox;
    v.rests = boxKnown && v.voicingGain == v.voicingTarget &&
              std::fabs(heard - v.heardLevel) <= kLevelRampThreshold * std::max(heard, v.heardLevel);
    v.heardLevel = heard;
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
  // The step after frame m of the block, and the factor on the voice's level
  // at it. Every path takes them from here, by the frame's own number, so a
  // run and the per-frame path give a frame the same.
  const auto stepAt = [&](int m) { return sweep + static_cast<double>(m) * sweepGrow; };
  const auto swingAt = [&](int m) {
    const float e = 1.0f + ampDepth * (tremPhase + static_cast<float>(m) * ampStep);
    return e < 0.0f ? 0.0f : e;
  };
  // The level of n frames from the block's frame `first`, `base` at rest.
  const auto fillLevels = [&](float base, int first, int n, float scale, float* to) {
    simd::fillLevels(isa_, base, ampDepth, tremPhase, ampStep, first, n, scale, to);
  };
  // How many frames of a sweep, up to `want`, read short of `limit`. The
  // positions only rise: when the last is short of it, all are.
  const auto framesShort = [](double cursor, double ratio, double grow, int want, double limit) {
    if (want <= 0 || cursor >= limit) return 0;
    if (simd::sweepAt(cursor, ratio, grow, want - 1) < limit) return want;
    int in = 0, past = want - 1;
    while (past - in > 1) {
      const int mid = (in + past) / 2;
      (simd::sweepAt(cursor, ratio, grow, mid) < limit ? in : past) = mid;
    }
    return past;
  };
  // The attack side of a release crossfade steps by its own ratio.
  if (v.xfadeBuf != nullptr) v.xfadeOldCursor = simd::onGrid(v.xfadeOldCursor);
  const double oldSweep = simd::onGrid(sweep * v.xfadeRatioScale);
  const double oldGrow = simd::growOnGrid(sweepGrow * v.xfadeRatioScale);
  const auto oldStepAt = [&](int m) { return oldSweep + static_cast<double>(m) * oldGrow; };
  // A pipe with no recording: its source plays the block, at the pitch and the
  // level worked out above as for any other. Such a voice stands on a
  // Float32 buffer, so the readers of samples do not carry the question.
  if constexpr (std::is_same_v<T, float> && !Coded) {
    if (v.generated) {
      PipeSource::Block block;
      block.pitch = sweep;
      block.pitchGrow = sweepGrow;
      block.level = v.gain * wind.ampMul;
      block.swings = tremMoving;
      block.swing = ampDepth;
      block.from = tremPhase;
      block.step = ampStep;
      if (source_ == nullptr || !source_->render(static_cast<int>(voiceIndex), out[0], numFrames, block))
        v.phase = VoicePhase::Idle;
      return;
    }
  }
  // Folded in once rather than applied per tap. For Float32 this is 1.0f and
  // the multiply below is the one the gain needed anyway.
  // A release sample sounds at its own level, which is 1 unless a GrandOrgue
  // release technique lowered it (Voice::releaseLevel). It keeps that level
  // while it is faded out at the cutoff, and where it is read from the disk.
  const float releaseLevel = v.phase == VoicePhase::Release ? v.releaseLevel : 1.0f;
  const float storeScale = storageScale(buf) * releaseLevel;
  // One that dies away faster than recorded goes in a straight line over the
  // block to the level fallReleaseLevel leaves after it: a run is given its
  // levels frame by frame, as under a tremulant.
  const float fallStep = v.releaseFall > 0 && v.phase == VoicePhase::Release && v.releaseIsSample && numFrames > 0
                             ? (releaseFallOver(v, numFrames) - 1.0f) / static_cast<float>(numFrames)
                             : 0.0f;
  if (fallStep != 0.0f) tremMoving = true;
  const auto fallen = [fallStep](int m) { return 1.0f + fallStep * static_cast<float>(m); };
  const auto fall = [&](float* levels, int first, int n) {
    if (fallStep != 0.0f)
      for (int k = 0; k < n; ++k) levels[k] *= fallen(first + k);
  };

  // What a coded sample's windows decode (DecodeScratch::groupReads): the
  // frames before the block its loop's reads start in are played once.
  if constexpr (Coded) {
    if (scratch != nullptr) {
      constexpr auto kBlockFrames = static_cast<int64_t>(kSplitRiceBlockFrames);
      const bool tail = v.phase == VoicePhase::Release;
      scratch->onceUnlessCached = tail;
      scratch->onceBefore =
          tail ? 0
               : v.loops() ? std::max<int64_t>(0, v.loopStart - v.loopFade - before - 1) / kBlockFrames * kBlockFrames
                           : static_cast<int64_t>(coded->numFrames);
      // In frames of the output, which is what the cache's clock counts.
      scratch->loopFrames =
          !tail && v.loops() && windRatio > 0.0 ? static_cast<int64_t>(static_cast<double>(v.loopEnd - v.loopStart) / windRatio) : 0;
      scratch->ahead = static_cast<int64_t>(windRatio * static_cast<double>(numFrames) * 1.02) + 2 * holdAhead;
    }
  }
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
  // The frame at `f` and `t` of the way to the next, `tap` giving the raw
  // frames, as the runs make it.
  const auto between = [&](const auto& tap, int64_t f, float t, int ch, bool wide) -> float {
    if (!wide) return hermite(tap(f - 1, ch), tap(f, ch), tap(f + 1, ch), tap(f + 2, ch), t);
    const float x[8] = {tap(f - 3, ch), tap(f - 2, ch), tap(f - 1, ch), tap(f, ch),
                        tap(f + 1, ch), tap(f + 2, ch), tap(f + 3, ch), tap(f + 4, ch)};
    return simd::eightTaps(x, t);
  };

  // A release tail heard below the cutoff for a twentieth of a second ends.
  // Its level is read from sixteen frames across what this block will play,
  // at the level they will be played at.
  // A tail heard at least four times the cutoff is read again 20 ms later,
  // sixteen times the cutoff 40 ms later: a fall that steep takes longer.
  if (v.loudFrames > 0) v.loudFrames -= numFrames;
  if (releaseCutoff_ > 0.0f && v.phase == VoicePhase::Release && v.releaseIsSample &&
      v.xfadeBuf == nullptr && v.relXfadeLeft <= 0 && v.delayFrames <= 0 && v.loudFrames <= 0) {
    const double span = windRatio * static_cast<double>(numFrames);
    const VoiceStream* st =
        streaming && voiceIndex < streams_.size() ? streams_[voiceIndex].get() : nullptr;
    const int64_t filled =
        st != nullptr && st->armed.load(std::memory_order_acquire)
            ? st->filled()
            : 0;
    float peak = 0.0f;
    bool read = false;
    // The frames this block plays, held first: read one at a time from
    // outside the window, each would decode its block whole.
    if constexpr (Coded) {
      const auto k = static_cast<int64_t>(v.cursor);
      if (k < total && scratch->byGroups(*coded))
        holdFrames(wins[v.window], *coded, k - 1, k + static_cast<int64_t>(span) + 2, *scratch);
    }
    for (int k = 0; k < 16; ++k) {
      const auto f = static_cast<int64_t>(v.cursor + span * (k + 0.5) / 16.0);
      if (f >= total) break;
      for (int c = 0; c < bufChannels && c < 2; ++c) {
        float x;
        if (f < resident) {
          x = raw(f, c) * storeScale;
        } else if (st != nullptr && f - st->base >= 0 && f - st->base < filled) {
          const size_t idx = st->place(f - st->base) +
                             static_cast<size_t>(std::min(c, st->channels - 1));
          x = idx < st->ring.size() ? st->ring[idx] * releaseLevel : 0.0f;
        } else {
          continue;  // not read yet: no judgement from it
        }
        read = true;
        peak = std::max(peak, std::abs(x));
      }
    }
    if (read) {
      const float level = peak * v.gain * wind.ampMul * (v.ahead ? overBox(boxNow_, v.busIndex) : 1.0f);
      if (level < releaseCutoff_) {
        v.quietFrames += numFrames;
        if (static_cast<double>(v.quietFrames) >= 0.05 * sampleRate_) {
          // Faded out, not stopped: the tail plays on under the fade a pipe
          // with no release sample is given, a tenth of a second to nothing.
          // A room decay that stops dead is heard where one that fades is not.
          v.releaseIsSample = false;
          v.releaseGain = 1.0f;
        }
      } else {
        v.quietFrames = 0;
        v.loudFrames = loudRest(level);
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
        if (scratch->cache != nullptr && (scratch->shareBlocks || !splitRiceIsAdaptive(*coded)) &&
            v.phase != VoicePhase::Release && v.loops() &&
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
  // The attack under a release crossfade, for the vector code: its frames as
  // they are held, the frame they start at, and its limit, short of the
  // window's end for a coded attack. The two sides are rendered one after the
  // other, so the attack may be held at another width than the release, or
  // coded beside one that is not: an organ with some samples retuned at load
  // has 16-bit attacks beside 24-bit releases, and those fades went a frame
  // at a time. False when its frames cannot be had.
  struct OldSide {
    const float* f32 = nullptr;
    const int16_t* i16 = nullptr;
    const Pcm24* i24 = nullptr;
    const Pcm20* i20 = nullptr;
    int64_t base = 0;
  };
  const auto oldRun = [&](const SampleBuffer& ob, OldSide& side, double& limit) -> bool {
    if (ob.coded != nullptr) {
      if (windows_.empty() || scratch == nullptr) return false;
      const auto o = static_cast<int64_t>(v.xfadeOldCursor);
      int64_t last = o + holdAhead;
      if (v.xfadeOldLoopStart >= 0 && v.xfadeOldLoopEnd > v.xfadeOldLoopStart)
        last = std::min(last, v.xfadeOldLoopEnd - 1);
      DecodedWindow& w = windows_[voiceIndex * 2 + (v.window ^ 1u)];
      if (!holdFrames(w, *ob.coded, o - before, last, *scratch)) return false;
      if (valueFormFor(ob.coded->bitDepth) == ValueForm::I16)
        side.i16 = reinterpret_cast<const int16_t*>(w.data);
      else
        side.i24 = reinterpret_cast<const Pcm24*>(w.data);
      side.base = w.start;
      limit = std::min(limit, static_cast<double>(w.start + w.count - simd::kRunMargin));
      return true;
    }
    if (ob.packed20()) side.i20 = ob.pcm20.data();
    else if (ob.wide()) side.i24 = ob.pcm24.data();
    else if (ob.compact()) side.i16 = ob.pcm16.data();
    else side.f32 = ob.frames.data();
    return true;
  };
  const auto renderOld = [&](const SampleBuffer& ob, const OldSide& side, const float* levels, int i,
                             int n) {
    const auto run = [&](const auto* data) {
      return simd::renderRunSweep(isa_, data, ob.numChannels, v.xfadeOldCursor, oldStepAt(i), oldGrow,
                                  levels, out, numChannels, i, n, side.base, taps);
    };
    return side.i16 != nullptr   ? run(side.i16)
           : side.i24 != nullptr ? run(side.i24)
           : side.i20 != nullptr ? run(side.i20)
                                 : run(side.f32);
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

    // A coded sample's window holds the frames about the cursor. A looping
    // voice's are held up to the loop's end: past it the voice wraps, and
    // the window is moved where it lands.
    if constexpr (Coded) {
      const auto p = static_cast<int64_t>(v.cursor);
      int64_t last = p + holdAhead;
      bool want = p - before < resident;
      if (v.phase != VoicePhase::Release && v.loops()) {
        if (v.cursor >= static_cast<double>(v.loopEnd)) want = false;
        else last = std::min(last, v.loopEnd - 1);
      }
      if (want && !hold(p - before, last, v.phase == VoicePhase::Release ? 0 : 1)) {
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
      const double oldRatio = oldSweep;
      const bool oldLoops = v.xfadeOldLoopEnd > v.xfadeOldLoopStart && v.xfadeOldLoopStart >= 0;
      // Short of each side's own seam, which the per-frame path reads.
      const double newLimit =
          static_cast<double>(std::min(readEnd, total - kReleaseEndFadeFrames));
      double oldLimit = static_cast<double>(ob.numFrames - simd::kRunMargin);
      if (oldLoops)
        oldLimit = std::min(oldLimit, static_cast<double>(
                                          v.xfadeOldLoopEnd - std::max<int64_t>(seam, v.xfadeOldLoopFade)));
      OldSide old;
      if (oldRun(ob, old, oldLimit) &&
          oldRatio > 0.0 && simd::runSupports(isa_, ob.numChannels) &&
          v.cursor >= runStart(fbase) && v.cursor < newLimit &&
          v.xfadeOldCursor >= runStart(old.base) &&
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
          float tailLevels[kXfadeChunk];
          float attackLevels[kXfadeChunk];
          float ins[kXfadeChunk];
          float gones[kXfadeChunk];
          releaseXfadeRamp(v.relXfadeCurve, left, length, n, ins, gones);
          for (int k = 0; k < n; ++k) {
            tailLevels[k] = (level * ins[k]) * storeScale;
            attackLevels[k] = level * oldScale * gones[k];
          }
          v.cursor = simd::renderRunLevels(isa_, frames, bufChannels, v.cursor, windRatio,
                                           tailLevels, out, numChannels, i, n, fbase, taps);
          v.xfadeOldCursor = renderOld(ob, old, attackLevels, i, n);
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
                                          v.xfadeOldLoopEnd - std::max<int64_t>(seam, v.xfadeOldLoopFade)));
      OldSide old;
      if (oldRun(ob, old, oldLimit) &&
          v.xfadeRatioScale > 0.0 && simd::runSupports(isa_, ob.numChannels) &&
          v.cursor >= runStart(fbase) && v.cursor < newLimit &&
          v.xfadeOldCursor >= runStart(old.base) &&
          v.xfadeOldCursor < oldLimit) {
        const int want = std::min({numFrames - i, v.relXfadeLeft, kXfadeChunk});
        // Every frame of the run reads short of both limits.
        const int n = framesShort(v.xfadeOldCursor, oldStepAt(i), oldGrow,
                                  framesShort(v.cursor, stepAt(i), sweepGrow, want, newLimit), oldLimit);
        if (n >= kMinSimdRun) {
          // Straight into the output, as above, at the tremulant's level.
          const float oldScale = storageScale(ob);
          const float length = static_cast<float>(v.relXfadeLength);
          const int left = v.relXfadeLeft;
          float levels[kXfadeChunk];
          float tailLevels[kXfadeChunk];
          float attackLevels[kXfadeChunk];
          float ins[kXfadeChunk];
          float gones[kXfadeChunk];
          fillLevels(v.gain * wind.ampMul, i, n, 1.0f, levels);
          releaseXfadeRamp(v.relXfadeCurve, left, length, n, ins, gones);
          for (int k = 0; k < n; ++k) {
            tailLevels[k] = (levels[k] * ins[k]) * storeScale;
            attackLevels[k] = levels[k] * oldScale * gones[k];
          }
          fall(tailLevels, i, n);
          v.cursor = simd::renderRunSweep(isa_, frames, bufChannels, v.cursor, stepAt(i), sweepGrow,
                                          tailLevels, out, numChannels, i, n, fbase, taps);
          v.xfadeOldCursor = renderOld(ob, old, attackLevels, i, n);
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
        if (!release && v.loops()) limit = std::min(limit, static_cast<double>(v.loopRunEnd(seam)));
        if (release)
          limit = std::min(limit, static_cast<double>(total - kReleaseEndFadeFrames));
        if (v.cursor >= runStart(fbase) && v.cursor < limit) {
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
                                       numChannels, i, n, fbase, taps);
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
        if (!release && v.loops()) limit = std::min(limit, static_cast<double>(v.loopRunEnd(seam)));
        if (release)
          limit = std::min(limit, static_cast<double>(total - kReleaseEndFadeFrames));
        if (v.cursor >= runStart(fbase) && v.cursor < limit) {
          // Every frame of the run reads short of the limit.
          const int n = framesShort(v.cursor, stepAt(i), sweepGrow, std::min(numFrames - i, kTremChunk), limit);
          if (n >= kMinSimdRun) {
            if (release) {
              v.releaseGain = 1.0f;
              v.relXfadeLeft = 0;
            }
            float envs[kTremChunk];
            fillLevels(v.gain * wind.ampMul, i, n, storeScale, envs);
            fall(envs, i, n);
            v.cursor = simd::renderRunSweep(isa_, frames, bufChannels, v.cursor, stepAt(i), sweepGrow,
                                            envs, out, numChannels, i, n, fbase, taps);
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
        v.cursor >= runStart(fbase)) {
      const int64_t loopLen = v.loopEnd - v.loopStart;
      double limit = static_cast<double>(std::min(readEnd, v.loopEnd - seam));
      const T* earlier = frames;
      int64_t earlierBase = fbase;
      bool held = true;
      // A coded sample: the frames a loop earlier go in the other window.
      if constexpr (Coded) {
        const int64_t x = static_cast<int64_t>(v.cursor) - loopLen;
        DecodedWindow& w =
            wins[v.window].holds(coded, x - before, x + after) ? wins[v.window] : wins[v.window ^ 1u];
        held = w.holds(coded, x - before, x + after) ||
               holdFrames(w, *coded, x - before, x + holdAhead, *scratch);
        if (held) {
          earlier = reinterpret_cast<const T*>(w.data);
          earlierBase = w.start;
          limit = std::min(limit, static_cast<double>(w.start + w.count - simd::kRunMargin + loopLen));
        }
      }
      if (held && v.cursor < limit) {
        double left[kTremChunk];
        float levels[kTremChunk];
        float ownEnvs[kTremChunk];
        float earlierEnvs[kTremChunk];
        const float base = v.gain * wind.ampMul;
        const double end = static_cast<double>(v.loopEnd);
        const double fade = static_cast<double>(v.loopFade);
        // Every frame of the run reads short of the limit. The positions, the
        // levels and the fade's ramp are each made in a loop of their own with
        // no chain from one frame to the next, which the compiler puts in
        // vector registers.
        const double step = stepAt(i);
        const int n = framesShort(v.cursor, step, sweepGrow, std::min(numFrames - i, kTremChunk), limit);
        for (int m = 0; m < n; ++m) left[m] = end - simd::sweepAt(v.cursor, step, sweepGrow, m);
        if (tremMoving) fillLevels(base, i, n, 1.0f, levels);
        else for (int m = 0; m < n; ++m) levels[m] = base;
        for (int m = 0; m < n; ++m) {
          const float own = loopFadeOwn(static_cast<float>(left[m] / fade));
          ownEnvs[m] = (levels[m] * own) * storeScale;
          earlierEnvs[m] = (levels[m] * (1.0f - own)) * storeScale;
        }
        if (n >= kMinSimdRun) {
          const double back = v.cursor - static_cast<double>(loopLen);
          v.cursor = simd::renderRunSweep(isa_, frames, bufChannels, v.cursor, step, sweepGrow, ownEnvs,
                                          out, numChannels, i, n, fbase, taps);
          simd::renderRunSweep(isa_, earlier, bufChannels, back, step, sweepGrow, earlierEnvs, out,
                               numChannels, i, n, earlierBase, taps);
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
        const auto lead = static_cast<double>(before);
        if (v.cursor >= static_cast<double>(st.base) + lead && v.cursor >= base + lead &&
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
              // The ring is in real units: no storage scale, as the
              // per-frame path does for it.
              const float env = v.gain * wind.ampMul * releaseLevel;
              v.cursor = base + simd::renderRun(isa_, ring, st.channels, v.cursor - base,
                                                windRatio, env, out, numChannels, i, n, 0, taps);
              simdFramesHere += static_cast<uint64_t>(n);
              i += n - 1;
              continue;
            }
          } else {
            const int n = framesShort(v.cursor, stepAt(i), sweepGrow, std::min(numFrames - i, kTremChunk), limit);
            if (n >= kMinSimdRun) {
              v.releaseGain = 1.0f;
              v.relXfadeLeft = 0;
              float envs[kTremChunk];
              fillLevels(v.gain * wind.ampMul, i, n, releaseLevel, envs);
              fall(envs, i, n);
              v.cursor = base + simd::renderRunSweep(isa_, ring, st.channels, v.cursor - base, stepAt(i),
                                                     sweepGrow, envs, out, numChannels, i, n, 0, taps);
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
      double lead = runStart(fbase) - base;
      double limit = static_cast<double>(readEnd);
      if (ending && streaming && v.cursor >= static_cast<double>(resident + before) &&
          voiceIndex < streams_.size()) {
        st = streams_[voiceIndex].get();
        if (st->armed.load(std::memory_order_acquire) && !st->ring.empty() &&
            simd::runSupports(isa_, st->channels)) {
          // One lap of the ring, as for the straight runs above.
          const double lap = static_cast<double>(st->frames());
          base = static_cast<double>(st->base) +
                 lap * std::floor((v.cursor - static_cast<double>(st->base)) / lap);
          lead = static_cast<double>(before);
          limit = std::min(
              static_cast<double>(st->base + st->filled() -
                                  simd::kRunMargin),
              base + lap - static_cast<double>(simd::kRunMargin));
        } else {
          st = nullptr;
        }
      }
      if ((fading || ending) && v.cursor >= base + lead && v.cursor < limit &&
          (!streaming || st != nullptr || v.cursor < static_cast<double>(runEnd))) {
        float envs[kTremChunk];
        const int want = std::min(numFrames - i, kTremChunk);
        const float level = v.gain * wind.ampMul;
        // The ring is in real units; the resident sample in storage counts.
        const float scale = st != nullptr ? releaseLevel : storeScale;
        double p = v.cursor;
        float gain = fading ? v.releaseGain : 1.0f;
        bool ends = false;
        int n = 0;
        for (; n < want && p < limit; ++n) {
          float e = level;
          if (tremMoving) e *= swingAt(i + n);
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
            e *= fallen(i + n);
          }
          envs[n] = e * scale;
          p += stepAt(i + n);
        }
        if (n >= kMinSimdRun || (ends && n > 0)) {
          if (st != nullptr)
            v.cursor = base + simd::renderRunSweep(isa_, st->ring.data(), st->channels, v.cursor - base,
                                                   stepAt(i), sweepGrow, envs, out, numChannels, i, n, 0, taps);
          else
            v.cursor = simd::renderRunSweep(isa_, frames, bufChannels, v.cursor, stepAt(i), sweepGrow,
                                            envs, out, numChannels, i, n, fbase, taps);
          if (fading) v.releaseGain = gain;
          else v.releaseGain = 1.0f;
          v.relXfadeLeft = 0;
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
          if (!hold(p - before, std::min(p + holdAhead, v.loopEnd - 1), 2)) {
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
    if (tremMoving) envReal *= swingAt(i);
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
        if (fallStep != 0.0f) envReal *= fallen(i);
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
    const double ratio = stepAt(i);

    // One range test for all four taps and every channel, instead of one per
    // tap per channel. The edges fall back to the checked reader.
    const auto pos = static_cast<int64_t>(v.cursor);
    const float frac = static_cast<float>(v.cursor - static_cast<double>(pos));
    // From eight frames, but for a voice at the recorded pitch from a whole
    // one: that reads its frames as they are, in a run and here.
    const bool wide = eight && !(frac == 0.0f && ratio == 1.0);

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
                        pos + after >= v.loopEnd && pos >= v.loopStart + 1 &&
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
        if (!wins[v.window].holds(coded, x - before, x + after) &&
            !wins[v.window ^ 1u].holds(coded, x - before, x + after))
          holdFrames(wins[v.window ^ 1u], *coded, x - before, x + holdAhead, *scratch);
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
        out[ch][i] += between(tap, pos, frac, srcCh, wide) * ownEnv;
        out[ch][i] += between(tap, x, frac, srcCh, wide) * earlierEnv;
      }
    } else if (atSeam) {
      const int64_t loopLen = v.loopEnd - v.loopStart;
      const auto tap = [&](int64_t f, int srcCh) {
        return raw(f >= v.loopEnd ? f - loopLen : f, srcCh) * storeScale;
      };
      for (int ch = 0; ch < numChannels; ++ch) {
        const int srcCh = ch < bufChannels ? ch : bufChannels - 1;
        out[ch][i] += between(tap, pos, frac, srcCh, wide) * envReal;
      }
    } else {
      if (!wide && pos >= 1 && pos + 2 < resident && pos - 1 >= fbase && pos + 2 < winEnd) {
        for (int ch = 0; ch < numChannels; ++ch) {
          const int srcCh = ch < bufChannels ? ch : bufChannels - 1;
          out[ch][i] += readInterior<T>(frames, bufChannels, srcCh, pos - fbase, frac) * env;
        }
      } else if (streaming && pos + after >= resident) {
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
          if (ringSt == nullptr) return streamedSample(voiceIndex, buf, f, srcCh) * releaseLevel;
          if (f < ringLo || f >= ringHi) {
            // Past a run cut short: looked at again once a frame.
            if (!(ringShort && ringAt == i && f >= ringHi)) gatherRing(f, i);
            if (f < ringLo || f >= ringHi) return ringShortfall(f);
          }
          return ringRun[static_cast<size_t>(f - ringLo) * static_cast<size_t>(bufChannels) +
                         static_cast<size_t>(srcCh)] * releaseLevel;
        };
        for (int ch = 0; ch < numChannels; ++ch) {
          const int srcCh = ch < bufChannels ? ch : bufChannels - 1;
          out[ch][i] += between(tap, pos, frac, srcCh, wide) * envReal;
        }
      } else if (wide) {
        const auto tap = [&](int64_t f, int srcCh) { return raw(f, srcCh); };
        for (int ch = 0; ch < numChannels; ++ch)
          out[ch][i] += between(tap, pos, frac, ch < bufChannels ? ch : bufChannels - 1, true) * env;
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
        holdFrames(*ow, *ob.coded, opos - before,
                   oldWraps ? std::min(opos + holdAhead, v.xfadeOldLoopEnd - 1)
                            : opos + holdAhead,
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
      const bool oldWide = eight && !(ofrac == 0.0f && oldStepAt(i) == 1.0);
      for (int ch = 0; ch < numChannels; ++ch) {
        const int srcCh = ch < ob.numChannels ? ch : ob.numChannels - 1;
        float value = between(otap, opos, ofrac, srcCh, oldWide);
        if (oldFading)
          value = value * oldOwn + between(otap, opos - oldLoopLen, ofrac, srcCh, oldWide) * (1.0f - oldOwn);
        out[ch][i] += value * oldEnv;
      }
      v.xfadeOldCursor += oldStepAt(i);
      if (--v.relXfadeLeft <= 0) v.xfadeBuf = nullptr;
    }

    v.cursor += ratio;
  }
}

void VoiceEngine::gatherWindDemand(float* out, int count, double dtSeconds) {
  if (out == nullptr || count <= 0) return;
  for (int i = 0; i < count; ++i) out[i] = 0.0f;
  for (size_t i = 0; i < heldSlots_.size();) {
    // Read beside the voices, which lie in the render threads' caches.
    const size_t slot = static_cast<size_t>(heldSlots_[i]);
    if ((glances_[slot].flags & (Glance::kActive | Glance::kRelease)) != Glance::kActive) {
      dropHeldAt(i);
      continue;
    }
    const HeldAir air = heldAir_[i++];
    if (air.windIndex < 0 || air.windIndex >= count) continue;
    if (air.drifts)
      out[air.windIndex] += air.flow * static_cast<float>(airWalk_[slot].step(dtSeconds));
    else
      out[air.windIndex] += air.flow;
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

// A worker woken onto the processor another one waits on stands behind it for as
// long as that looks for work: up to a block with a chord, and real-time
// threads of one priority do not take turns. The audio thread itself can stand
// there, where another program has its processor. Between two looks it is let
// past: on Windows by a sleep of nothing, which is over at once where no thread
// of this priority waits.
inline void letOthersPast() {
#if defined(__linux__)
  sched_yield();
#elif defined(_WIN32)
  Sleep(0);
#endif
}

// Spin until `done` says so or `microseconds` have gone by; whether it did.
// `letPast` for a thread with nothing in hand: the audio thread, stepping
// aside, would give a program of no concern to the block milliseconds of it.
template <typename Done>
inline bool spinFor(int microseconds, Done done, bool letPast = true) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(microseconds);
  for (;;) {
    for (int i = 0; i < 32; ++i) {
      if (done()) return true;
      spinPause();
    }
    if (std::chrono::steady_clock::now() >= until) return done();
    if (letPast) letOthersPast();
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

// The same in three steps, each reading only what the step before it fetched,
// so none waits for memory: the voice, then what its sample says of itself,
// then the sample's bytes, or the unpacked ones a coded voice reads.
void VoiceEngine::prefetchState(uint32_t index) const {
  constexpr size_t kLines = std::min<size_t>(sizeof(Voice), 384) / 64;
  const char* v = reinterpret_cast<const char*>(&voices_[index]);
  for (size_t l = 0; l < kLines; ++l) prefetchLine(v + 64 * l);
}

void VoiceEngine::prefetchSample(uint32_t index) const {
  const Voice& v = voices_[index];
  if (const SampleBuffer* b = v.buffer) {
    prefetchLine(b);
    prefetchLine(reinterpret_cast<const char*>(b) + 64);
  }
  if (!windows_.empty()) prefetchLine(&windows_[size_t{index} * 2 + v.window]);
}

void VoiceEngine::prefetchFrames(uint32_t index, int lines) const {
  const Voice& v = voices_[index];
  const SampleBuffer* b = v.buffer;
  if (b == nullptr) return;
  const auto frame = static_cast<int64_t>(v.cursor);
  if (frame < 0 || frame >= b->numFrames) return;
  const char* p = nullptr;
  const auto channels = static_cast<size_t>(b->numChannels);
  if (b->coded != nullptr) {
    prefetchLine(b->coded.get());
    if (windows_.empty()) return;
    const DecodedWindow& w = windows_[size_t{index} * 2 + v.window];
    if (w.serial == 0 || frame < w.start || frame >= w.start + w.count) return;
    p = reinterpret_cast<const char*>(w.data) + static_cast<size_t>(frame - w.start) * channels * valueBytes(w.form);
  } else {
    const size_t at = static_cast<size_t>(frame) * channels;
    if (!b->pcm16.empty()) p = reinterpret_cast<const char*>(b->pcm16.data() + at);
    else if (!b->pcm24.empty()) p = reinterpret_cast<const char*>(b->pcm24.data() + at);
    else if (!b->pcm20.empty()) p = reinterpret_cast<const char*>(b->pcm20.data()) + ((at * 5) >> 1);
    else if (!b->frames.empty()) p = reinterpret_cast<const char*>(b->frames.data() + at);
    else return;
  }
  for (int l = 0; l < lines; ++l) prefetchLine(p + 64 * l);
}

namespace {
// The frames a thread ran through the vector code, counted once a list.
struct CountRuns {
  std::atomic<uint64_t>& total;
  ~CountRuns() {
    if (simdFramesHere != 0) total.fetch_add(simdFramesHere, std::memory_order_relaxed);
    simdFramesHere = 0;
  }
};
// The step at which a run's bytes are fetched, and how many lines of them.
constexpr int kRunStep = 3, kRunLines = 16;
}  // namespace

template <typename SlotAt, typename Render>
void VoiceEngine::visitInOrder(size_t count, SlotAt slotAt, Render render) {
  const CountRuns counted{simdFrames_};
  const auto ahead = static_cast<size_t>(tuning_.prefetch);
  if (ahead == 0) {
    for (size_t i = 0; i < count; ++i) render(i);
    return;
  }
  const int lines = tuning_.prefetchLines;
  if (stagedPrefetch_) {
    const size_t second = ahead * 2, third = ahead * 3;
    for (size_t i = 0; i < std::min(third, count); ++i) prefetchState(slotAt(i));
    for (size_t i = 0; i < std::min(second, count); ++i) prefetchSample(slotAt(i));
    for (size_t i = 0; i < std::min(ahead, count); ++i) prefetchFrames(slotAt(i), lines);
    for (size_t i = 0; i < count; ++i) {
      if (i + third < count) prefetchState(slotAt(i + third));
      if (i + second < count) prefetchSample(slotAt(i + second));
      if (i + ahead < count) prefetchFrames(slotAt(i + ahead), lines);
      render(i);
    }
    return;
  }
  for (size_t i = 0; i < std::min(ahead, count); ++i) prefetchVoice(voices_[slotAt(i)], lines);
  for (size_t i = 0; i < count; ++i) {
    if (i + ahead < count) prefetchVoice(voices_[slotAt(i + ahead)], lines);
    render(i);
  }
}

void VoiceEngine::renderList(const uint32_t* list, size_t count, float* const* out,
                             int numChannels, int numFrames, int thread) {
  visitInOrder(count, [list](size_t i) { return list[i]; }, [&](size_t i) {
    const uint32_t slot = list[i];
    if ((glances_[slot].flags & Glance::kAhead) != 0) comeBack(slot);
    renderVoice(voices_[slot], out, numChannels, numFrames, thread);
    noteGlance(slot);
  });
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
  {
    std::lock_guard<std::mutex> lock(workerListMutex_);
    workers_.clear();
  }
  shuttingDown_.store(false, std::memory_order_release);
}

void VoiceEngine::setBusCount(int buses) {
  buses = std::max(1, buses);
  if (buses == busCount_ && static_cast<int>(busLists_.size()) == buses) return;
  busCount_ = buses;
  busLists_.assign(static_cast<size_t>(buses), {});
  roomOnBus_.assign(static_cast<size_t>(buses), 0);
  for (auto& list : busLists_) {
    list.reserve(voices_.size());
    touchReserved(list);
  }
  makeTails();
  if (!workers_.empty()) setRenderThreads(lastThreads_, minVoicesPerThread_);
}

void VoiceEngine::setParallelTuning(const ParallelTuning& tuning) {
  const bool running = !workers_.empty();
  stopWorkers();
  tuning_ = tuning;
  tuning_.chunk = std::max(1, tuning_.chunk);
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
  {
    // Under the lock, so no worker misses it between its test and its sleep.
    std::lock_guard<std::mutex> lock(jobMutex_);
    workerHookGeneration_.fetch_add(1, std::memory_order_acq_rel);
  }
  std::lock_guard<std::mutex> lock(workerListMutex_);
  for (auto& w : workers_) {
    w->bell.fetch_add(1, std::memory_order_release);
    atomicNotifyAll(w->bell);
    w->wake.notify_all();
  }
}

void VoiceEngine::setRenderThreads(int numThreads, int minVoicesPerThread) {
  stopWorkers();
  minVoicesPerThread_ = minVoicesPerThread > 0 ? minVoicesPerThread : 1;
  lastThreads_ = numThreads;
  applyGroupReads();

  // numThreads counts the audio thread, which always renders a share itself.
  const int extra = numThreads > 1 ? numThreads - 1 : 0;
  if (extra <= 0 || maxFrames_ <= 0) return;

  // Every worker starts with a ticket of its own at zero, so a pool made new
  // cannot take the last job of the one before it: a worker that did rendered
  // it at once, at the old block size, into scratch sized for the new one --
  // past its end whenever the buffer got smaller (#267, found with
  // AddressSanitizer).
  job_.store(0, std::memory_order_release);
  const int scratchFrames = maxFrames_;
  const size_t planesPerWorker =
      static_cast<size_t>(numChannels_) * static_cast<size_t>(std::max(1, busCount_));
  workers_.reserve(static_cast<size_t>(extra));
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
  makeTailSlots(static_cast<size_t>(extra) + 1);
  // A decoding scratch for each worker, the audio thread's being the first.
  makeDecodeScratch(static_cast<size_t>(extra) + 1);
  applyGroupReads();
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
    std::lock_guard<std::mutex> lock(workerListMutex_);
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
      const auto hookDue = [&] { return workerHookGeneration_.load(std::memory_order_acquire) != hookSeen; };
      const auto calledOrAlerted = [&] { return called() || alerted() || hookDue(); };
      // setWorkerHook() was called since this worker last looked: run the
      // hook here, on this thread. Between jobs, never inside one: asking the
      // system for real-time priority takes a time of its own, and the audio
      // thread waits for a job.
      const auto runHook = [&] {
        const uint32_t hookNow = workerHookGeneration_.load(std::memory_order_acquire);
        if (hookNow == hookSeen) return;
        hookSeen = hookNow;
        std::function<void()> hook;
        {
          std::lock_guard<std::mutex> lock(workerHookMutex_);
          hook = workerHook_;
        }
        if (hook) hook();
      };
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
      // A block that starts a chord hands out its pipes before its voices,
      // the audio thread at work alone in between: up until the voices come.
      const auto calledInChord = [&] {
        for (;;) {
          using Clock = std::chrono::steady_clock;
          const Clock::time_point until{std::chrono::duration_cast<Clock::duration>(
              std::chrono::nanoseconds(upUntilNs_.load(std::memory_order_relaxed)))};
          if (Clock::now() >= until) return false;
          if (spinFor(20, called)) return true;
        }
      };
      for (;;) {
        bool ready = spinning_.load(std::memory_order_relaxed) &&
                     (spinFor(tuning_.workerSpinUs, called) || calledInChord());
        while (!ready) {
          runHook();
          if (called()) break;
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
            if (calledInChord() || spinFor(alertSpinNowUs_.load(std::memory_order_relaxed), called)) break;
          }
        }
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        seen = wk->ticket.load(std::memory_order_acquire);
        // A piece of the job it was called for, or a share of its own, held for
        // it until it is done. Woken after the others took every piece: the
        // block goes on alone.
        const int piece = takePiece(seen);
        const uint32_t shares = piece < 0 ? job_.load(std::memory_order_acquire) : 0;
        if (piece < 0 && ((shares >> kJobNumberShift) != seen || (shares & kJobHolders) == 0)) continue;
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
        openTrace();
        if (piece >= 0) {
          workPieces(seen, piece, thread);
          continue;
        }
        // Never more than the scratch holds, whatever the job says.
        const int channels = std::min(jobChannels_, numChannels_);
        const int frames = std::min(jobFrames_, scratchFrames);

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
        for (int c = 0; c < channels; ++c)
          std::fill(wk->planes[static_cast<size_t>(c)],
                    wk->planes[static_cast<size_t>(c)] + frames, 0.0f);
        renderList(jobList_.data() + wk->begin, wk->end - wk->begin, wk->planes.data(), channels,
                   frames, thread);
        wk->rendered = true;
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
  noteBlock(numFrames);
  // Tails done ahead by calls that gave every bus at once: their stretches
  // play out here, each with its bus.
  for (int r = 0; r < rings_.count() && rings_.used() > 0; ++r) {
    if (!rings_.used(r) || !ringIsOf(r, mixBus)) continue;
    const int ringBus = rings_.bus(r);
    if (busIndex >= 0 && ringBus != busIndex && !(ringBus < 0 && busIndex == 0)) continue;
    rings_.begin(r, blockAt_);
    rings_.play(r, out, numChannels, numFrames, overBox(boxWas_, ringBus), overBox(boxNow_, ringBus), windTiltCoef_);
  }
  CountLateCrossfades lateCount{this};
  beginTilt(TiltMode::Single, std::max(1, busCount_), numFrames, kTiltGroups);
  struct TiltFlush {
    VoiceEngine* e;
    float* const* out;
    int channels, frames;
    ~TiltFlush() { e->flushTilt(out, nullptr, 0, channels, frames); }
  } tiltFlush{this, out, numChannels, numFrames};
  struct Rooms {
    VoiceEngine* e;
    float* const* out;
    int channels, frames, bus, mixBus;
    ~Rooms() {
      e->playRooms([this](int pair, int b) { return (bus < 0 || b == bus) && (mixBus < 0 || pair == mixBus) ? out : nullptr; },
                   channels, frames);
    }
  } rooms{this, out, numChannels, numFrames, busIndex, mixBus};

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
    const Glance g = glances_[i];
    if ((g.flags & Glance::kActive) == 0) {
      if (firstFree == voices_.size()) firstFree = i;
      continue;
    }
    ++active;
    // Two samples sound while an attack crossfades into its release.
    if ((g.flags & Glance::kCrossfading) != 0) ++crossfading;
    lastActive = i + 1;
    if ((g.flags & Glance::kPlayable) == 0) continue;
    if (busIndex >= 0 && g.bus != busIndex) continue;
    if (mixBus >= 0 && g.mixBus != mixBus) continue;
    jobList_.push_back(static_cast<uint32_t>(i));
  }
  // Counted as Hauptwerk counts its polyphony: every sample sounding, one
  // stereo sample a voice, the release of a note-off as one more while it
  // crossfades from the attack.
  stats_.activeVoices = active + crossfading;
  scanEnd_ = lastActive;
  wantWindows();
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
    shares = std::min(workers_.size() + 1, threadsWorth(count));
  if (shares <= 1) {
    const AloneTimer timer(this, count, numFrames);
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
    if (dynamic) {
      const size_t chunk = static_cast<size_t>(tuning_.chunk);
      openPieces((count + chunk - 1) / chunk, helpers);
    } else {
      for (size_t w = 0; w < helpers; ++w) {
        workers_[w]->begin = count * (w + 1) / shares;
        workers_[w]->end = count * (w + 2) / shares;
      }
      openShares(helpers);
    }
  }
  if (helpers > 0) {
    noteHandout(numFrames);
    wakeWorkers(helpers);
  }

  // The audio thread takes the first share rather than blocking idle; with
  // dynamic chunks, chunks as the workers do.
  if (dynamic) {
    finishPieces(helpers);
    // Every chunk in order, whichever thread rendered it.
    for (size_t k = 0; k < jobCount_; ++k) sumChunkSlot(k, out, numChannels, numFrames);
    return;
  }
  renderList(jobList_.data(), count / shares, out, numChannels, numFrames, 0);
  waitForWorkers();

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

uint32_t VoiceEngine::nextJobNumber() {
  jobNumber_ = (jobNumber_ + 1) & (UINT32_MAX >> kJobNumberShift);
  if (jobNumber_ == 0) jobNumber_ = 1;  // 0 is a worker never called
  return jobNumber_;
}

void VoiceEngine::openShares(size_t helpers) {
  const uint32_t number = nextJobNumber();
  for (size_t w = 0; w < helpers; ++w) workers_[w]->rendered = false;
  job_.store((number << kJobNumberShift) | (static_cast<uint32_t>(helpers) + 1), std::memory_order_release);
  for (size_t w = 0; w < helpers; ++w) workers_[w]->ticket.store(number, std::memory_order_release);
}

void VoiceEngine::openPieces(size_t count, size_t helpers) {
  const uint32_t number = nextJobNumber();
  jobCount_ = static_cast<uint32_t>(count);
  piecesDone_.store(0, std::memory_order_relaxed);
  pieces_.store((static_cast<uint64_t>(number) << (2 * kPieceBits)) | (static_cast<uint64_t>(count) << kPieceBits),
                std::memory_order_release);
  for (size_t w = 0; w < helpers; ++w) workers_[w]->ticket.store(number, std::memory_order_release);
}

int VoiceEngine::takePiece(uint32_t number) {
  uint64_t p = pieces_.load(std::memory_order_acquire);
  while ((p >> (2 * kPieceBits)) == number && (p & kPieceMask) < ((p >> kPieceBits) & kPieceMask))
    if (pieces_.compare_exchange_weak(p, p + 1, std::memory_order_acquire, std::memory_order_acquire))
      return static_cast<int>(p & kPieceMask);
  return -1;
}

void VoiceEngine::renderPiece(size_t k, int thread) {
  if (jobTask_ != nullptr) {
    jobTask_(jobTaskCtx_, static_cast<int>(k));
  } else if (jobBuses_ > 0) {
    renderChunk(k, jobChannels_, jobFrames_, thread);
  } else {
    const size_t chunk = static_cast<size_t>(tuning_.chunk), from = k * chunk;
    renderList(jobList_.data() + from, std::min(chunk, jobList_.size() - from),
               chunkSlot(k, jobChannels_, jobFrames_), jobChannels_, jobFrames_, thread);
  }
}

void VoiceEngine::workPieces(uint32_t number, int piece, int thread) {
  while (piece >= 0) {
    renderPiece(static_cast<size_t>(piece), thread);
    const uint32_t all = jobCount_;
    // No piece after this one: its trace ends before the job can, so the audio
    // thread sees it in the same block.
    if ((pieces_.load(std::memory_order_relaxed) & kPieceMask) >= all) closeTrace();
    if (piecesDone_.fetch_add(1, std::memory_order_acq_rel) + 1 == all) wakeAudio(piecesDone_);
    piece = takePiece(number);
  }
  closeTrace();
}

void VoiceEngine::finishPieces(size_t helpers) {
  uint32_t mine = 0;
  for (int k = takePiece(jobNumber_); k >= 0; k = takePiece(jobNumber_), ++mine) renderPiece(static_cast<size_t>(k), 0);
  // Its own counted now, all at once: until then no worker takes the job for
  // done and wakes a thread that is up.
  const bool already = piecesDone_.fetch_add(mine, std::memory_order_acq_rel) + mine == jobCount_;
  if (helpers > 0)
    waitUntil(already, [&] { return piecesDone_.load(std::memory_order_acquire) == jobCount_; }, piecesDone_);
}

void VoiceEngine::openTrace() {
  if (!tracing_.load(std::memory_order_relaxed)) return;
  tlTraceT0 = std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::steady_clock::now().time_since_epoch()).count();
  tlTraceC0 = threadCpuNs();
  const int64_t lag = tlTraceT0 - traceHandoutNs_.load(std::memory_order_relaxed);
  int64_t was = traceStartLagNs_.load(std::memory_order_relaxed);
  while (lag > was && !traceStartLagNs_.compare_exchange_weak(was, lag, std::memory_order_relaxed)) {}
}

void VoiceEngine::closeTrace() {
  if (tlTraceT0 < 0) return;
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

template <typename Word>
void VoiceEngine::wakeAudio(Word& word) {
  if (tuning_.atomicWait) {
    atomicNotifyOne(word);
    return;
  }
  // Under the lock, so the audio thread cannot miss it between its test and
  // its sleep.
  std::lock_guard<std::mutex> done(jobMutex_);
  doneCv_.notify_one();
}

void VoiceEngine::finishJob() {
  closeTrace();
  // The last one out wakes the audio thread; while that still holds the job,
  // nobody does.
  if ((job_.fetch_sub(1, std::memory_order_acq_rel) & kJobHolders) == 1) wakeAudio(job_);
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

void VoiceEngine::runTasks(int count, void (*fn)(void*, int), void* ctx, int maxHelpers) {
  if (count <= 0 || fn == nullptr) return;
  const size_t helpers =
      std::min({workers_.size(), static_cast<size_t>(count - 1), static_cast<size_t>(std::max(0, maxHelpers))});
  if (helpers == 0) {
    for (int k = 0; k < count; ++k) fn(ctx, k);
    return;
  }
  ++sharedTaskRuns_;
  shareTasks(count, fn, ctx, helpers);
}

void VoiceEngine::shareTasks(int count, void (*fn)(void*, int), void* ctx, size_t helpers) {
  {
    std::lock_guard<std::mutex> lock(jobMutex_);
    jobTask_ = fn;
    jobTaskCtx_ = ctx;
    openPieces(static_cast<size_t>(count), helpers);
  }
  wakeWorkers(helpers);
  finishPieces(helpers);
  jobTask_ = nullptr;
}

void VoiceEngine::noteHandout(int numFrames) {
  upUntilNs_.store(0, std::memory_order_relaxed);  // the voices are out: the threads sleep after them as ever
  if (tuning_.prewakeUs <= 0) return;
  handoutNs_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                       .count(),
                   std::memory_order_relaxed);
  periodNs_.store(static_cast<int64_t>(numFrames * 1.0e9 / sampleRate_), std::memory_order_relaxed);
}

void VoiceEngine::prefetchStart(Id pipeId) const {
  if (!speakingHead_.empty()) prefetchLines(&speakingHead_[speakingBucket(pipeId)], 1);
  if (!heldPipeHead_.empty()) prefetchLines(&heldPipeHead_[speakingBucket(pipeId)], 1);
  if (pipeClosedAt_.size() == kClosedPlaces)
    prefetchLines(&pipeClosedAt_[static_cast<size_t>(((static_cast<uint64_t>(pipeId) + 1) * 0x9E3779B97F4A7C15ull) >> 48)],
                  sizeof(PipeClosed));
}

void VoiceEngine::prefetchStop(Id pipeId, int stage) const {
  if (heldPipeHead_.empty()) return;
  const int32_t& head = heldPipeHead_[speakingBucket(pipeId)];
  if (stage == 0) {
    prefetchLines(&head, 1);
    return;
  }
  if (head < 0) return;
  const auto slot = static_cast<size_t>(head);
  const Voice& v = voices_[slot];
  if (stage == 1) {
    // What a note-off reads and writes of the voice, wherever it lies in it.
    for (const void* p : {static_cast<const void*>(&v.phase), static_cast<const void*>(&v.busIndex),
                          static_cast<const void*>(&v.pending), static_cast<const void*>(&v.holderCount),
                          static_cast<const void*>(&v.relXfadeLength), static_cast<const void*>(&v.layer)})
      prefetchLines(p, 1);
    prefetchLines(&heldPipeNext_[slot], 1);
    prefetchLines(&speaking_[slot], 1);
    prefetchLines(&heldAt_[slot], 1);
    if (slot < pendingRelease_.size()) prefetchLines(&pendingRelease_[slot], sizeof(NoteRelease));
    return;
  }
  prefetchLines(&glances_[slot], 1);
  prefetchLines(&heldKey_[slot], 1);
  prefetchLines(&speakingNext_[slot], 1);
  prefetchLines(&speakingPrev_[slot], 1);
  prefetchLines(&speakingHead_[speakingBucket(pipeId)], 1);
  if (slot < releasedTag_.size()) prefetchLines(&releasedTag_[slot], 1);
  if (pipeClosedAt_.size() == kClosedPlaces)
    prefetchLines(&pipeClosedAt_[static_cast<size_t>(((static_cast<uint64_t>(pipeId) + 1) * 0x9E3779B97F4A7C15ull) >> 48)],
                  sizeof(PipeClosed));
}

void VoiceEngine::wakeForStarts(int spinUs) {
  if (workers_.empty()) return;
  ++startWakes_;
  alertSpinNowUs_.store(0, std::memory_order_relaxed);
  upUntilNs_.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                       (std::chrono::steady_clock::now() + std::chrono::microseconds(spinUs)).time_since_epoch())
                       .count(),
                   std::memory_order_relaxed);
  signalWorkers();
}

void VoiceEngine::alertWorkers() {
  if (!tuning_.earlyWake || workers_.empty()) return;
  alertSpinNowUs_.store(tuning_.alertSpinUs, std::memory_order_relaxed);
  signalWorkers();
}

void VoiceEngine::signalWorkers() {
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
  const bool already = (job_.fetch_sub(1, std::memory_order_acq_rel) & kJobHolders) == 1;
  waitUntil(already, [&] { return (job_.load(std::memory_order_acquire) & kJobHolders) == 0; }, job_);
}

template <typename Done, typename Word>
void VoiceEngine::waitUntil(bool already, Done done, const Word& word) {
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
  const auto sleep = [&] {
    if (already) return;
    if (tuning_.atomicWait) {
      for (auto was = word.load(std::memory_order_acquire); !done(); was = word.load(std::memory_order_acquire))
        atomicWait(word, was, std::memory_order_acquire);
      return;
    }
    std::unique_lock<std::mutex> lock(jobMutex_);
    doneCv_.wait(lock, done);
  };
  if (spinHoldoff_ > 0) {
    if (--spinHoldoff_ == 0) spinning_.store(true, std::memory_order_relaxed);
    sleep();
  } else if (already || spinFor(tuning_.barrierSpinUs, done, false)) {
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
  renderPool(busOut, numBuses, numChannels, numFrames, mixBus, mixBuses, false);
}

void VoiceEngine::renderEvery(float* const* out, int numChannels, int numFrames, int mixBus) {
  float* const* const one[1] = {out};
  if (out != nullptr) renderPool(one, 1, numChannels, numFrames, mixBus, 0, true);
}

// The pass over the slots from `from` to `to`: what sounds is counted, a voice
// for this block goes to `place` with its list, a tail that goes ahead to
// `tail`, which says whether it took it.
template <typename Place, typename Tail>
void VoiceEngine::walkSlots(size_t from, size_t to, const WalkFor& how, WalkCount& found, Place&& place, Tail&& tail) {
  // The render threads wrote the glances, and after a chord most of them: the
  // lines are asked for well ahead of the pass, or it waits for each.
  constexpr size_t kFar = 256, kLine = 8;
  for (size_t i = from; i < to; ++i) {
    if (i % kLine == 0 && i + kFar < to) {
      prefetchLines(&glances_[i + kFar], 1);
      if (how.tails) prefetchLines(&soundsUntil_[i + kFar], 1);
    }
    const Glance g = glances_[i];
    if ((g.flags & Glance::kActive) == 0) {
      if (found.firstFree == voices_.size()) found.firstFree = i;
      if ((g.flags & Glance::kEnded) == 0) continue;
      if (pastBlock(soundsUntil_[i]) > 0) {
        ++found.ringingOn;  // ended, the last of it still in a stretch
        found.lastActive = i + 1;
      } else {
        glances_[i].flags = 0;
      }
      continue;
    }
    ++found.active;
    // Two samples sound while an attack crossfades into its release.
    if ((g.flags & Glance::kCrossfading) != 0 ||
        ((g.flags & Glance::kFading) != 0 && pastBlock(fadesUntil_[i]) > 0))
      ++found.crossfading;
    found.lastActive = i + 1;
    if ((g.flags & Glance::kPlayable) == 0) continue;
    int list = 0;
    if (how.mixBuses > 0) {
      if (g.mixBus < 0 || g.mixBus >= how.mixBuses || g.bus < 0 || g.bus >= how.perPair) continue;
      list = g.mixBus * how.perPair + g.bus;
    } else {
      if (how.mixBus >= 0 && g.mixBus != how.mixBus) continue;
      if (!how.every) {
        if (g.bus < 0 || g.bus >= how.numBuses) continue;
        list = g.bus;
      }
    }
    if (how.tails && (g.flags & (Glance::kFree | Glance::kAhead)) != 0 && tail(i, g, list)) continue;
    ++found.listed;
    if ((g.flags & Glance::kCrossfading) != 0) ++found.twice;
    place(static_cast<uint32_t>(i), list);
  }
}

// The pass on every thread, each with stretches of its own, joined in the
// order of the slots: the lists one thread makes. False where the pool is
// short, or where a bus has its first tail and no stretch of sound yet.
bool VoiceEngine::walkShared(const WalkFor& how, WalkCount& found) {
  if (scanEnd_ / 2 < walkSlots_ || workers_.empty() || walkParts_.empty()) return false;
  struct Job {
    VoiceEngine* e;
    const WalkFor* how;
  } job{this, &how};
  const int parts = static_cast<int>((scanEnd_ + walkSlots_ - 1) / walkSlots_);
  runTasks(
      parts,
      [](void* ctx, int k) {
        Job& j = *static_cast<Job*>(ctx);
        VoiceEngine& e = *j.e;
        WalkPart& part = e.walkParts_[static_cast<size_t>(k)];
        part.clear();
        part.found.firstFree = e.voices_.size();
        const size_t from = static_cast<size_t>(k) * e.walkSlots_;
        e.walkSlots(
            from, std::min(from + e.walkSlots_, e.scanEnd_), *j.how, part.found,
            [&part](uint32_t slot, int list) { part.voices.push_back({slot, list}); },
            [&](size_t slot, const Glance& g, int list) {
              TailVisit t;
              const TailPlace where = e.placeTail(slot, g, list, j.how->numFrames, t);
              if (where == TailPlace::NoStretch) part.lacksStretch = true;
              else if (where == TailPlace::Due) part.due.push_back(t);
              else if (where >= TailPlace::Waiting)
                part.waiting[static_cast<size_t>(where) - static_cast<size_t>(TailPlace::Waiting)].push_back(t);
              return where != TailPlace::NotAhead;
            });
      },
      &job);
  for (int k = 0; k < parts; ++k)
    if (walkParts_[static_cast<size_t>(k)].lacksStretch) return false;
  ++sharedWalks_;
  found = WalkCount{};
  found.firstFree = voices_.size();
  for (int k = 0; k < parts; ++k) {
    const WalkPart& part = walkParts_[static_cast<size_t>(k)];
    found.add(part.found, voices_.size());
    for (const auto& v : part.voices) busLists_[static_cast<size_t>(v.list)].push_back(v.slot);
    due_.insert(due_.end(), part.due.begin(), part.due.end());
    for (size_t w = 0; w < waiting_.size(); ++w) {
      // One that finds no place waits until it is due.
      const size_t room = std::min(part.waiting[w].size(), waiting_[w].capacity() - waiting_[w].size());
      waiting_[w].insert(waiting_[w].end(), part.waiting[w].begin(), part.waiting[w].begin() + static_cast<ptrdiff_t>(room));
    }
  }
  return true;
}

void VoiceEngine::renderPool(float* const* const* busOut, int numBuses, int numChannels, int numFrames,
                             int mixBus, int mixBuses, bool every) {
  if (busOut == nullptr || numBuses <= 0 || numFrames <= 0 || numChannels <= 0) return;
  // More buses than the threads were given room for, or the lists not made
  // yet: bus by bus, as before.
  listsMade_ = false;
  if (numBuses > static_cast<int>(busLists_.size()) ||
      (!workers_.empty() && numBuses > static_cast<int>(workers_.front()->busBegin.size()))) {
    if (mixBuses > 0) {
      const int perPair = numBuses / mixBuses;
      for (int b = 0; b < numBuses; ++b) render(busOut[b], numChannels, numFrames, b % perPair, b / perPair);
    } else {
      for (int b = 0; b < numBuses; ++b) render(busOut[b], numChannels, numFrames, every ? -1 : b, mixBus);
    }
    return;
  }

  CountLateCrossfades lateCount{this};
  if (every)
    beginTilt(TiltMode::Single, std::max(1, busCount_), numFrames, kTiltGroups);
  else
    beginTilt(mixBuses > 0 ? TiltMode::Paired : TiltMode::Flat, mixBuses > 0 ? numBuses / mixBuses : numBuses,
              numFrames, numBuses);
  struct TiltFlush {
    VoiceEngine* e;
    float* const* out;
    float* const* const* busOut;
    int buses, channels, frames;
    ~TiltFlush() { e->flushTilt(out, busOut, buses, channels, frames); }
  } tiltFlush{this, every ? busOut[0] : nullptr, busOut, numBuses, numChannels, numFrames};
  const bool tails = beginTails(numBuses, numFrames, numChannels, mixBus, mixBuses, every);
  if (source_ != nullptr) std::fill(roomOnBus_.begin(), roomOnBus_.end(), uint8_t{0});
  struct Rooms {
    VoiceEngine* e;
    float* const* const* busOut;
    int buses, channels, frames, mixBus, pairs;
    bool every;
    ~Rooms() {
      e->playRooms(
          [this](int pair, int bus) -> float* const* {
            const int perPair = pairs > 0 ? buses / pairs : buses;
            if (pairs > 0 ? pair >= pairs : mixBus >= 0 && pair != mixBus) return nullptr;
            if (!every && bus >= perPair) return nullptr;
            const int at = every ? 0 : (pairs > 0 ? pair * perPair : 0) + bus;
            e->roomOnBus_[static_cast<size_t>(at)] = 1;
            return busOut[at];
          },
          channels, frames);
    }
  } rooms{this, busOut, numBuses, numChannels, numFrames, mixBus, mixBuses, every};

  // One pass over the pool for every bus: the same voices, in the same
  // order, as render() finds for each bus.
  const int perPair = mixBuses > 0 ? numBuses / mixBuses : 0;
  for (int b = 0; b < numBuses; ++b) busLists_[static_cast<size_t>(b)].clear();
  listsMade_ = true;
  const WalkFor how{numBuses, numFrames, mixBus, mixBuses, perPair, every, tails};
  WalkCount found;
  if (!walkShared(how, found)) {
    found = WalkCount{};
    found.firstFree = voices_.size();
    const auto place = [&](uint32_t slot, int list) { busLists_[static_cast<size_t>(list)].push_back(slot); };
    const auto tail = [&](size_t slot, const Glance& g, int list) { return sortTail(slot, g, list, numFrames); };
    walkSlots(0, scanEnd_, how, found, place, tail);
  }
  const int active = found.active, crossfading = found.crossfading, ringingOn = found.ringingOn;
  size_t firstFree = found.firstFree;
  const size_t lastActive = found.lastActive, listed = found.listed, twice = found.twice;
  // Counted as Hauptwerk counts its polyphony: every sample sounding, one
  // stereo sample a voice, the release of a note-off as one more while it
  // crossfades from the attack.
  stats_.activeVoices = active + crossfading + ringingOn;
  scanEnd_ = lastActive;
  wantWindows();
  if (firstFree == voices_.size() && scanEnd_ < voices_.size()) firstFree = scanEnd_;
  freeHint_ = firstFree < voices_.size() ? firstFree : 0;
  liveCount_ = active;

  planTails(numFrames, listed, twice);
  renderListed(busOut, numBuses, numChannels, numFrames);
  for (const TailVisit& t : visits_)
    if ((glances_[t.slot].flags & Glance::kActive) == 0) {
      if (liveCount_ > 0) --liveCount_;
      if (t.slot < freeHint_) freeHint_ = t.slot;
    }
  if (tails) playTails(busOut, numChannels, numFrames);
}

// The lists the pass made and the visits planned, on as many threads as they
// are worth.
void VoiceEngine::renderListed(float* const* const* busOut, int numBuses, int numChannels, int numFrames) {
  // The visits of one stretch after another, straight into it.
  const auto tailsHere = [&] {
    for (size_t from = 0; from < visits_.size();) {
      const int ring = visits_[from].ring;
      size_t to = from;
      while (to < visits_.size() && visits_[to].ring == ring) ++to;
      float* planes[kTailChannels];
      float* tilt[TailRings::kTilts];
      for (int c = 0; c < numChannels; ++c) planes[c] = rings_.plane(ring, c);
      for (int c = 0; c < TailRings::kTilts; ++c) tilt[c] = rings_.tilt(ring, c);
      TailInto into{planes, tilt, false, 0};
      renderTails(visits_.data() + from, to - from, into, numChannels, 0);
      rings_.wrote(ring, into.end, into.tilted);
      from = to;
    }
  };
  // Each bus shared out exactly as render() shares it.
  const bool threaded =
      !workers_.empty() && numFrames <= maxFrames_ && numChannels <= numChannels_;
  size_t helpers = 0;
  // Dynamic chunks: every bus's list cut into chunks, taken by whichever
  // thread is free, as many threads as the whole block's voices call for.
  if (tuning_.dynamic && chunkSlots_ > 0) {
    size_t total = 0;
    chunks_.clear();
    for (int b = 0; b < numBuses; ++b) total += busLists_[static_cast<size_t>(b)].size();
    // Each chunk is a part of what is left, half a thread's share of it, down
    // to the size set. The first are long, so the audio thread has few buffers
    // to sum afterwards; the last are short, so the threads finish together
    // even where some cores are slower than others: with chunks of one size
    // the block waited on a slow core that took one of the last.
    const auto smallest = static_cast<size_t>(tuning_.chunk);
    const size_t parts = 2 * (workers_.size() + 1);
    // The tails first: theirs are the long visits.
    cutTails(total + tailsWorth_, smallest, parts, numFrames);
    size_t left = total;
    for (int b = 0; b < numBuses; ++b) {
      const size_t count = busLists_[static_cast<size_t>(b)].size();
      for (size_t from = 0; from < count;) {
        const size_t take = std::min(count - from, std::max(smallest, left / parts));
        chunks_.push_back({static_cast<uint32_t>(b), static_cast<uint32_t>(from), static_cast<uint32_t>(from + take)});
        from += take;
        left -= take;
      }
    }
    if (threaded)
      helpers = std::min(workers_.size() + 1, threadsWorth(total + tailsWorth_));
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
        openPieces(chunks_.size(), helpers);
      }
      if (helpers > 0) {
        noteHandout(numFrames);
        wakeWorkers(helpers);
      }
      finishPieces(helpers);
      addChunks(busOut, numChannels, numFrames, helpers);
    } else {
      upUntilNs_.store(0, std::memory_order_relaxed);  // no voices to hand out: up for nothing
      const AloneTimer timer(this, total + tailsWorth_, numFrames);
      tailsHere();
      for (int b = 0; b < numBuses; ++b) {
        const auto& list = busLists_[static_cast<size_t>(b)];
        renderList(list.data(), list.size(), busOut[b], numChannels, numFrames, 0);
      }
    }
    for (int b = 0; b < numBuses; ++b) {
      const auto& list = busLists_[static_cast<size_t>(b)];
      for (size_t i = 0; i < list.size(); ++i) {
        const uint32_t idx = list[i];
        if ((glances_[idx].flags & Glance::kActive) == 0) {
          if (liveCount_ > 0) --liveCount_;
          if (idx < freeHint_) freeHint_ = idx;
        }
      }
    }
    return;
  }
  // Fixed shares: the threads the whole block's voices are worth, and each
  // bus cut into that many (#1676). Counted bus by bus, eighteen outputs of
  // a few hundred voices each stayed under the bar one at a time, and the
  // audio thread played four voices in five alone; an organ with a few boxes
  // kept every voice on the audio thread (#1704).
  size_t total = 0;
  for (int b = 0; b < numBuses; ++b) total += busLists_[static_cast<size_t>(b)].size();
  size_t blockShares = 1;
  if (threaded) blockShares = std::max(size_t{1}, std::min(workers_.size() + 1, threadsWorth(total)));
  for (int b = 0; b < numBuses; ++b) {
    const size_t count = busLists_[static_cast<size_t>(b)].size();
    const size_t shares = std::max(size_t{1}, std::min(blockShares, count));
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
      openShares(helpers);
    }
    noteHandout(numFrames);
    wakeWorkers(helpers);
  }

  // The audio thread's share of every bus: the first, as render() takes it.
  // Timed when it renders them all alone.
  const AloneTimer timer(this, helpers == 0 ? total + tailsWorth_ : 0, numFrames);
  tailsHere();
  audioShareVoices_ = 0;
  for (int b = 0; b < numBuses; ++b) {
    const auto& list = busLists_[static_cast<size_t>(b)];
    size_t shares = 1;
    for (size_t w = 0; w < helpers; ++w)
      if (workers_[w]->busBegin[static_cast<size_t>(b)] < workers_[w]->busEnd[static_cast<size_t>(b)])
        shares = w + 2;
    audioShareVoices_ += list.size() / shares;
    renderList(list.data(), list.size() / shares, busOut[b], numChannels, numFrames, 0);
  }
  if (helpers > 0) waitForWorkers();
  // Voices that ended in this block's render are free for the next note-on,
  // as when each bus counted them out at its own pass.
  for (int b = 0; b < numBuses; ++b)
    for (const uint32_t idx : busLists_[static_cast<size_t>(b)])
      if ((glances_[idx].flags & Glance::kActive) == 0) {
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

// How long a tail heard at `level` is left alone: from four times the cutoff on
// 20 ms, and 20 ms more for each four times again. A fall that steep takes
// longer.
int VoiceEngine::loudRest(float level) const {
  int steps = 0;
  for (float at = 4.0f * releaseCutoff_; steps < 5 && level >= at; at *= 4.0f) ++steps;
  return static_cast<int>(0.02 * steps * sampleRate_);
}

// --- tails ahead of time (TailsAhead.h) ---------------------------------------

void VoiceEngine::makeTails() {
  const int rings = stretchesMade_ && numChannels_ <= kTailChannels ? std::clamp(busCount_, 1, kMostRings) : 0;
  // A run ends with a whole group: up to one past what the plan asked for.
  rings_.prepare(numChannels_, std::clamp(3 * maxFrames_, AheadPlan::kReach, kMostReach) + kAdaptiveFrames, rings);
  const size_t slots = stretchesMade_ ? voices_.size() : 0;
  // Every slot's sound ends at the last block: what waited is gone.
  soundsUntil_.assign(slots, blockAt_);
  fadesUntil_.assign(slots, blockAt_);
  runs_.assign(rings_.count() > 0 && tailRuns_ && isa_ != simd::Isa::None ? slots : 0, TailRun{});
  const auto room = [](std::vector<TailVisit>& list, size_t most) {
    list.clear();
    list.reserve(most);
    touchReserved(list);
  };
  room(due_, slots);
  room(visits_, slots);
  // A tail that finds no place among those waiting waits until it is due.
  for (auto& w : waiting_) room(w, slots / 4);
  ringOf_.assign(busLists_.size(), -1);
  tailsPlayed_.assign(busLists_.size(), 0);
  listOf_.assign(static_cast<size_t>(rings_.count()), -1);
  boxWas_.clear();
  boxNow_.clear();
  boxWas_.reserve(busLists_.size() + 1);
  boxNow_.reserve(busLists_.size() + 1);
  plan_ = AheadPlan{};
  startsNow_ = releasesNow_ = 0;
  blockNoted_ = ~uint64_t{0};
  makeTailSlots(workers_.size() + 1);
}

void VoiceEngine::makeTailSlots(size_t threads) {
  // For a pool that is worth more than one thread's pass.
  walkParts_.clear();
  if (threads > 1 && voices_.size() / 2 >= walkSlots_) {
    walkParts_.resize((voices_.size() + walkSlots_ - 1) / walkSlots_);
    for (WalkPart& part : walkParts_) part.makeRoom(walkSlots_, stretchesMade_);
  }
  // A slot for each stretch there may be, and for four rounds of chunks.
  tailSlots_ = rings_.count() > 0 && threads > 1 ? static_cast<size_t>(rings_.count()) + 8 * threads : 0;
  const size_t each = static_cast<size_t>(tailPlanes()) * static_cast<size_t>(rings_.reach()) * sizeof(float);
  if (tailSlots_ == 0 || !tailBytes_.assign(tailSlots_ * each)) {
    tailBytes_.clear();
    tailSlots_ = 0;
  }
  touchPages(tailBytes_.data(), std::min(tailBytes_.size(), 2 * threads * each));
  tailDone_.assign(tailSlots_, TailDone{});
  tailChunks_ = 0;
  // A thread's sums of runs: two channels side by side and one by itself, each
  // tilted too, and one pipe's; and those of the tails that share a clock.
  runSums_.assign(runs_.empty() ? 0 : std::max<size_t>(1, threads), RunSums{});
  const auto reach = static_cast<size_t>(rings_.reach());
  if (!runSums_.empty() && !runSumBytes_.assign(runSums_.size() * RunSums::floats(reach) * sizeof(float))) {
    runSums_.clear();
    runs_.clear();
  }
  for (size_t t = 0; t < runSums_.size(); ++t) {
    float* p = reinterpret_cast<float*>(runSumBytes_.data()) + t * RunSums::floats(reach);
    RunSums& s = runSums_[t];
    s.sum[1][0] = p;
    s.sum[0][0] = p + 2 * reach;
    s.one = p + 3 * reach;
    s.sum[1][1] = p + 5 * reach;
    s.sum[0][1] = p + 7 * reach;
    for (size_t k = 0; k < 4; ++k) s.flat[k / 2][k % 2] = p + (8 + k) * reach;
    p += 12 * reach;
    for (float*& h : s.held) {
      h = p + RunSums::kHeldBefore;
      p += RunSums::kHeldRoom + RunSums::kHeldBefore;
    }
    for (float** r : {&s.clock.raw[0], &s.clock.raw[1], &s.clock.alone}) {
      *r = p;
      p += 2 * RunClock::frames(reach);
    }
  }
  if (!runSums_.empty()) touchPages(runSumBytes_.data(), runSumBytes_.size());
  // Every chunk a job can have, so the audio thread never allocates.
  chunks_.clear();
  chunks_.reserve(voices_.size() + static_cast<size_t>(std::max(1, busCount_)) + tailSlots_);
  touchReserved(chunks_);
}

void VoiceEngine::forgetTails() {
  rings_.clear();
  plan_ = AheadPlan{};
  startsNow_ = releasesNow_ = 0;
  blockNoted_ = ~uint64_t{0};
}

void VoiceEngine::noteBlock(int numFrames) {
  aheadNow_ = false;
  blockAt_ = static_cast<uint32_t>(framesRendered_ - numFrames);
  if (rings_.count() == 0 || blockNoted_ == blockCounter_) return;
  blockNoted_ = blockCounter_;
  boxWas_.swap(boxNow_);
  boxNow_.clear();
  if (enclosureLevels_ != nullptr)
    for (int b = 0; b < enclosureCount_ && boxNow_.size() < boxNow_.capacity(); ++b)
      boxNow_.push_back(enclosureLevels_[b]);
  const int trems = std::min(tremCount_, 254);
  for (int t = 0; t < std::max(trems, tremSeen_); ++t) {
    const TremMod m = t < trems ? tremModFor(t) : TremMod{};
    tremMoves_[static_cast<size_t>(t) + 1] =
        m.ampStart != 0.0f || m.ampStep != 0.0f || m.pitchStart != 0.0 || m.pitchStep != 0.0;
  }
  tremSeen_ = trems;
  tremMoves_[255] = true;
}

bool VoiceEngine::beginTails(int lists, int numFrames, int numChannels, int mixBus, int mixBuses, bool every) {
  std::fill(tailsPlayed_.begin(), tailsPlayed_.end(), uint8_t{0});
  noteBlock(numFrames);
  if (rings_.count() == 0) return false;
  // Every voice in one call, so each block's work is planned as a whole. The
  // enclosures' levels belong to buses: a call that mixes them has none.
  aheadNow_ = tailsAhead_ && callerCountsBlocks_ && mixBus < 0 && numChannels <= numChannels_ &&
              2 * numFrames <= rings_.reach() - kAdaptiveFrames && !(every && enclosureLevels_ != nullptr && enclosureCount_ > 0) &&
              (workers_.empty() || (tuning_.dynamic && chunkSlots_ > 0 && tailSlots_ > 0));
  if (!aheadNow_ && rings_.used() == 0) return false;
  aheadReach_ = AheadPlan::reachFor(numFrames, rings_.reach() - kAdaptiveFrames);
  aheadMargin_ = std::max(numFrames, AheadPlan::marginFor(aheadReach_));
  tailStep_ = numFrames;
  tailsApart_ = mixBuses > 0;
  tailsTogether_ = every;
  std::fill(ringOf_.begin(), ringOf_.end(), int16_t{-1});
  const int perPair = mixBuses > 0 ? lists / mixBuses : lists;
  for (int r = 0; r < rings_.count(); ++r) {
    listOf_[static_cast<size_t>(r)] = -1;
    if (!rings_.used(r)) continue;
    if (!ringIsOf(r, mixBus)) continue;
    const int mix = rings_.mixBus(r), bus = rings_.bus(r);
    const bool known = every ? bus < 0 : bus >= 0 && bus < perPair && std::max(0, mix) < std::max(1, mixBuses);
    const int list = known && !every ? std::max(0, mixBuses > 0 ? mix : 0) * perPair + bus : 0;
    listOf_[static_cast<size_t>(r)] = static_cast<int16_t>(list);
    rings_.begin(r, blockAt_);
    if (known && (mix < 0) == !tailsApart_) ringOf_[static_cast<size_t>(list)] = static_cast<int16_t>(r);
  }
  return true;
}

VoiceEngine::TailPlace VoiceEngine::placeTail(size_t slot, const Glance& g, int list, int numFrames, TailVisit& t) const {
  if (!aheadNow_ || (g.flags & Glance::kFree) == 0 || tremMoves_[g.trem]) return TailPlace::NotAhead;
  const int done = (g.flags & Glance::kAhead) != 0 ? std::max(0, pastBlock(soundsUntil_[slot])) : 0;
  if (done >= aheadMargin_) return TailPlace::Done;
  const int ring = ringOf_[static_cast<size_t>(list)];
  if (ring < 0) return TailPlace::NoStretch;
  t.slot = static_cast<uint32_t>(slot);
  t.from = static_cast<uint16_t>(done);
  t.ring = static_cast<uint8_t>(ring);
  t.twice = (g.flags & Glance::kCrossfading) != 0;
  t.again = (g.flags & Glance::kAhead) != 0;
  if (done < numFrames) {
    t.to = static_cast<uint16_t>(numFrames);
    return TailPlace::Due;
  }
  t.to = static_cast<uint16_t>(aheadReach_);
  int w = 0;
  for (int most = 2 * numFrames; done >= most && w < kWaits - 1; most *= 2) ++w;
  return static_cast<TailPlace>(static_cast<int>(TailPlace::Waiting) + w);
}

bool VoiceEngine::sortTail(size_t slot, const Glance& g, int list, int numFrames) {
  TailVisit t;
  TailPlace where = placeTail(slot, g, list, numFrames, t);
  if (where == TailPlace::NoStretch) {
    const int ring = rings_.take(tailsApart_ ? g.mixBus : -1, tailsTogether_ ? -1 : g.bus, blockAt_);
    if (ring < 0) return false;
    ringOf_[static_cast<size_t>(list)] = static_cast<int16_t>(ring);
    listOf_[static_cast<size_t>(ring)] = static_cast<int16_t>(list);
    where = placeTail(slot, g, list, numFrames, t);
  }
  if (where == TailPlace::Due) {
    due_.push_back(t);
  } else if (where >= TailPlace::Waiting) {
    auto& waiting = waiting_[static_cast<size_t>(where) - static_cast<size_t>(TailPlace::Waiting)];
    if (waiting.size() < waiting.capacity()) waiting.push_back(t);
  }
  return where != TailPlace::NotAhead;
}

// Which tails this block visits, and how far each goes. Those due go to the end
// of the block at least, and to the reach as long as the plan has room; then
// those waiting, the ones with the least left first.
void VoiceEngine::planTails(int numFrames, size_t ordinary, size_t twice) {
  visits_.clear();
  tailsWorth_ = 0;
  const double frames = numFrames, each = AheadPlan::heldVisit(frames);
  const double moved = startsNow_ * AheadPlan::kStart + releasesNow_ * AheadPlan::kRelease;
  startsNow_ = releasesNow_ = 0;
  if (!aheadNow_) {
    plan_ = AheadPlan{};
    return;
  }
  double must = static_cast<double>(ordinary) * each +
                static_cast<double>(twice) * (AheadPlan::kFadeFrame - AheadPlan::kHeldFrame) * frames + moved;
  for (const TailVisit& t : due_) must += t.cost();
  double room = plan_.room(must, moved > 0.1 * must);
  const double had = room;
  for (TailVisit& t : due_) {
    TailVisit longer = t;
    longer.to = static_cast<uint16_t>(aheadReach_);
    const double more = longer.cost() - t.cost();
    if (more > room) break;
    room -= more;
    t = longer;
  }
  std::array<size_t, kWaits> taken{};
  bool full = false;
  for (size_t w = 0; w < taken.size() && !full; ++w)
    for (const TailVisit& t : waiting_[w]) {
      if (t.cost() > room) {
        full = true;
        break;
      }
      room -= t.cost();
      ++taken[w];
    }
  plan_.did(must + had - room, frames / sampleRate_);
  // Stretch by stretch, each one's visits in the order they were found.
  std::array<uint32_t, kMostRings + 1> at{};
  double cost = 0.0;
  const auto everyVisit = [&](auto&& one) {
    for (const TailVisit& t : due_) one(t);
    for (size_t w = 0; w < taken.size(); ++w)
      for (size_t i = 0; i < taken[w]; ++i) one(waiting_[w][i]);
  };
  everyVisit([&](const TailVisit& t) {
    ++at[static_cast<size_t>(t.ring) + 1];
    cost += t.cost();
    framesAhead_ += std::max(0, static_cast<int>(t.to) - numFrames);
  });
  for (size_t r = 1; r < at.size(); ++r) at[r] += at[r - 1];
  visits_.resize(at.back());
  everyVisit([&](const TailVisit& t) { visits_[at[t.ring]++] = t; });
  tailsWorth_ = static_cast<size_t>(cost / each);
  due_.clear();
  for (auto& w : waiting_) w.clear();
}

void VoiceEngine::cutTails(size_t left, size_t smallest, size_t parts, int numFrames) {
  const double each = AheadPlan::heldVisit(static_cast<double>(numFrames));
  size_t tails = tailsWorth_;
  for (size_t from = 0; from < visits_.size();) {
    const uint8_t ring = visits_[from].ring;
    // The slots that are left, but one for each stretch that may still come:
    // where they run short, all the chunks after this one grow alike.
    const size_t used = chunks_.size() + static_cast<size_t>(rings_.count());
    const size_t slots = tailSlots_ > used ? tailSlots_ - used : 0;
    const size_t least = std::max(smallest, tails / std::max<size_t>(1, slots) + 1);
    const double share = each * static_cast<double>(std::max(least, left / parts));
    double cost = 0.0;
    size_t to = from;
    while (to < visits_.size() && visits_[to].ring == ring && (slots == 0 || cost < share))
      cost += visits_[to++].cost();
    chunks_.push_back({ring, static_cast<uint32_t>(from), static_cast<uint32_t>(to)});
    const auto taken = static_cast<size_t>(cost / each);
    left -= std::min(left, taken);
    tails -= std::min(tails, taken);
    from = to;
  }
  tailChunks_ = chunks_.size();
}

void VoiceEngine::renderChunk(size_t k, int numChannels, int numFrames, int thread) {
  const Chunk& ch = chunks_[k];
  if (k >= tailChunks_) {
    renderList(busLists_[ch.bus].data() + ch.from, ch.to - ch.from, chunkSlot(k - tailChunks_, numChannels, numFrames),
               numChannels, numFrames, thread);
    return;
  }
  const TailVisit* const list = visits_.data() + ch.from;
  const size_t count = ch.to - ch.from;
  int end = 0;
  for (size_t i = 0; i < count; ++i) end = std::max<int>(end, list[i].to);
  if (!runs_.empty()) end += kAdaptiveFrames;
  float* planes[kTailChannels];
  float* tilt[TailRings::kTilts];
  for (int c = 0; c < numChannels; ++c) planes[c] = tailPlane(k, c);
  for (int c = 0; c < TailRings::kTilts; ++c) tilt[c] = tailPlane(k, numChannels_ + c);
  for (int c = 0; c < numChannels; ++c) std::fill(planes[c], planes[c] + end, 0.0f);
  for (float* t : tilt) std::fill(t, t + end, 0.0f);
  TailInto into{planes, tilt, false, 0};
  renderTails(list, count, into, numChannels, thread);
  tailDone_[k] = {into.end, into.tilted};
}

void VoiceEngine::renderTails(const TailVisit* list, size_t count, TailInto& into, int numChannels, int thread) {
  if (runs_.empty()) {
    visitInOrder(count, [list](size_t i) { return list[i].slot; },
                 [&](size_t i) { renderTail(list[i], into, nullptr, numChannels, thread); });
    return;
  }
  const CountRuns counted{simdFrames_};
  RunSums& sums = runSums_[static_cast<size_t>(thread)];
  // In four steps: a tail's run, then the sample's bytes where it has one, and
  // the voice in the three steps of the others where it has none.
  const auto open = [&](const TailVisit& t) { return t.again && runs_[t.slot].open(); };
  const auto ahead = static_cast<size_t>(tuning_.prefetch);
  // Those that read between their frames with one clock one after another, a
  // few hundred at a time: their order is worked out where there were any.
  ClockOrder order;
  bool inOrder = false;
  size_t some = count;
  const auto at = [&](size_t i) -> const TailVisit& { return list[inOrder ? order.at[i] : i]; };
  const auto fetch = [&](size_t i, int step) {
    if (i >= some) return;
    const TailVisit& t = at(i);
    if (step == 0) prefetchLine(&runs_[t.slot]);
    else if (open(t)) {
      if (step == kRunStep) prefetchRun(runs_[t.slot], kRunLines);
    } else if (step == 1) prefetchState(t.slot);
    else if (step == 2) prefetchSample(t.slot);
    else prefetchFrames(t.slot, tuning_.prefetchLines);
  };
  const bool clocks = sharedClocks_ && sums.between;
  sums.between = false;
  for (; count > 0; list += some, count -= some) {
    if (clocks) {
      some = std::min(count, ClockOrder::kMost);
      order.clear();
      for (size_t i = 0; i < some; ++i) {
        if (i + 8 < some) prefetchLine(&runs_[list[i + 8].slot]);
        const TailVisit& t = list[i];
        const TailRun& r = runs_[t.slot];
        order.add(i, t.again && RunClock::fits(r) ? &r : nullptr, static_cast<uint32_t>(t.from) << 16 | t.to);
      }
      inOrder = order.sort(some);
    }
    if (ahead > 0)
      for (int step = 0; step < 4; ++step)
        for (size_t i = 0; i < ahead * static_cast<size_t>(4 - step); ++i) fetch(i, step);
    uint16_t with = 0;  // the clock the visits read with, plus one
    for (size_t i = 0; i < some; ++i) {
      if (ahead > 0)
        for (int step = 0; step < 4; ++step) fetch(i + ahead * static_cast<size_t>(4 - step), step);
      const TailVisit& t = at(i);
      if (inOrder && order.runs[i] != with) {
        readClock(sums);
        with = order.runs[i];
        const TailRun& r = runs_[t.slot];
        RunClock& c = sums.clock;
        c.step = r.step;
        c.part = r.part;
        c.channels = r.channels;
        c.from = t.from;
        c.to = t.to;
        c.open = with != 0;
      }
      renderTail(t, into, &sums, numChannels, thread);
    }
    readClock(sums);
  }
  if (sums.frames > 0) runFrames_.fetch_add(sums.frames, std::memory_order_relaxed);
  if (sums.byClock > 0) clockFrames_.fetch_add(sums.byClock, std::memory_order_relaxed);
  sums.frames = sums.byClock = 0;
  into.tilted = into.tilted || sums.to[0][1] > 0 || sums.to[1][1] > 0 || sums.to[2][1] > 0;
  sums.part(into.planes, numChannels, into.tilt, TailRings::kTilts);
}

void VoiceEngine::prefetchRun(const TailRun& r, int lines) const {
  const uint8_t* p = r.at;
  const size_t at = static_cast<size_t>(r.frame) * r.channels;
  switch (r.form) {
    case TailRun::Form::I16: p += 2 * at; break;
    case TailRun::Form::I20: p += (at * 5) >> 1; break;
    case TailRun::Form::I24: p += 3 * at; break;
    case TailRun::Form::F32: p += 4 * at; break;
    default: break;
  }
  for (int l = 0; l < lines; ++l) prefetchLine(p + 64 * l);
}

bool VoiceEngine::runFits(const Voice& v, int& lead) const {
  if (v.phase != VoicePhase::Release || !v.releaseIsSample || v.xfadeBuf != nullptr || v.relXfadeLeft > 0 || !v.rests ||
      v.pending != 0 || v.alignPending || v.delayFrames > 0 || v.attackLeft > 0 || v.quietFrames > 0 || v.shelf ||
      v.releaseLevelStep > 0.0f || v.releaseFall > 0 || v.voicingGain != v.voicingTarget || (v.harmonicIndex >= 0 && harmonicValues_ != nullptr))
    return false;
  const SampleBuffer& b = *v.buffer;
  const int64_t total = b.totalFrames();
  if (b.streams() || b.numChannels > 2 || total > INT32_MAX) return false;
  const double step = v.ratio * v.heldWindPitch;
  const auto at = static_cast<int64_t>(v.cursor);
  if (at < 1 || v.windTiltWas != windTiltFor(v)) return false;
  int64_t left = total - kReleaseEndFadeFrames - at;
  lead = 0;
  if (b.coded != nullptr && !splitRiceIsAdaptive(*b.coded)) return false;
  if (std::fabs(step - 1.0) >= kUnitySnap || static_cast<double>(at) != v.cursor)
    return shiftedRuns_ && at >= simd::kShiftBefore && step >= 0.05 && step <= TailRun::kMostStep &&
           left >= 4 * kAdaptiveFrames;
  if (b.coded != nullptr) {
    lead = static_cast<int>((kAdaptiveFrames - at % kAdaptiveFrames) % kAdaptiveFrames);
    left -= lead;
  }
  // One that would be over at once is not worth the change.
  return left >= 2 * kAdaptiveFrames;
}

void VoiceEngine::openRun(const Voice& v, size_t slot) {
  TailRun r;
  const SampleBuffer& b = *v.buffer;
  const auto at = static_cast<int64_t>(v.cursor);
  r.frame = static_cast<uint32_t>(at);
  const double step = v.ratio * v.heldWindPitch;
  const bool unity = std::fabs(step - 1.0) < kUnitySnap;
  if (!unity || static_cast<double>(at) != v.cursor) {
    r.part = static_cast<uint32_t>((v.cursor - static_cast<double>(at)) * 4294967296.0);
    r.step = TailRun::held(unity ? 1.0 : simd::onGrid(step));
  }
  r.left = static_cast<int32_t>(b.totalFrames() - kReleaseEndFadeFrames - at);
  if (b.coded != nullptr) {
    // Between the frames, the group that holds the first tap.
    const int64_t first = r.step != 0 ? at - simd::kShiftBefore : at;
    r.at = splitRiceGroupAt(*b.coded, first / kAdaptiveFrames, r.room);
    // Whole groups only.
    r.left -= static_cast<int32_t>((at + r.left) % kAdaptiveFrames);
    r.form = r.at != nullptr ? TailRun::Form::Groups : TailRun::Form::None;
  } else if (b.packed20()) {
    r.at = reinterpret_cast<const uint8_t*>(b.pcm20.data());
    r.form = TailRun::Form::I20;
  } else if (b.wide()) {
    r.at = reinterpret_cast<const uint8_t*>(b.pcm24.data());
    r.form = TailRun::Form::I24;
  } else if (b.compact()) {
    r.at = reinterpret_cast<const uint8_t*>(b.pcm16.data());
    r.form = TailRun::Form::I16;
  } else {
    r.at = reinterpret_cast<const uint8_t*>(b.frames.data());
    r.form = TailRun::Form::F32;
  }
  r.channels = static_cast<uint8_t>(b.numChannels);
  r.rest = v.loudFrames;
  r.gain = v.gain;
  r.scale = storageScale(b) * v.releaseLevel;
  r.still = v.heldWindAmp;
  if (enclosureLevels_ != nullptr && v.busIndex >= 0 && v.busIndex < enclosureCount_) r.still *= v.heldEnclosureLevel;
  if (v.voicingGain != 1.0f) r.still *= v.voicingGain;
  r.level = v.heardLevel;
  r.tilt = v.windTiltWas;
  r.rank = static_cast<int16_t>(v.rankIndex);
  r.pair = static_cast<int16_t>(v.mixBus);
  r.layer = static_cast<int16_t>(v.levelIndex);
  r.box = static_cast<int16_t>(v.busIndex);
  r.setting = tiltSetting_;
  runs_[slot] = r;
}

void VoiceEngine::closeRun(size_t slot) {
  if (slot >= runs_.size() || !runs_[slot].open()) return;
  TailRun& r = runs_[slot];
  Voice& v = voices_[slot];
  v.cursor = static_cast<double>(r.frame) + static_cast<double>(r.part) / 4294967296.0;
  v.loudFrames = std::max(0, r.rest);
  v.heardLevel = v.blockLevel = r.level;
  r.form = TailRun::Form::None;
}

// Near the end of what is heard: the common route measures the tail from here
// on and says when it is over. These frames were quiet already, and a voice
// that has begun to count them starts no run (runFits): without that a run
// that was found quiet at the end of a visit began anew at the next one, and
// the tail played on to the end of its recording.
void VoiceEngine::closeQuiet(size_t slot, int frames) {
  runs_[slot].rest = 0;
  closeRun(slot);
  voices_[slot].quietFrames = frames;
}

int VoiceEngine::playRun(size_t slot, int at, int to, RunSums& sums) {
  TailRun& r = runs_[slot];
  float now = r.still;
  if (liveRankGains_ != nullptr) {
    float g = 1.0f;
    if (r.rank >= 0 && r.rank < liveRankCount_) g = liveRankGains_[r.rank];
    if (r.pair >= 0 && r.pair < livePairCount_) g *= livePairGains_[r.pair];
    now *= g;
  }
  if (layerLevels_ != nullptr && r.layer >= 0 && r.layer < layerLevelCount_) now *= layerLevels_[r.layer];
  if (std::fabs(now - r.level) > kLevelRampThreshold * std::max(now, r.level) || r.setting != tiltSetting_) {
    closeRun(slot);
    return at;
  }
  r.level = now;
  // Multiplied in the order the common route takes (renderVoice), so a tail
  // sounds the same to the bit on either.
  const float env = r.gain * now * r.scale;
  if (r.step != 0) return playShifted(slot, at, to, env, sums);
  const int channels = r.channels, from = at;
  const bool tilted = r.tilt != 0.0f;
  float* const sum = sums.sum[channels - 1][0];
  // One the wind tilts goes into two sums: made by itself first.
  int n = std::min(to - at, r.left);
  const bool groups = r.form == TailRun::Form::Groups;
  if (groups) n = (n + kAdaptiveFrames - 1) / kAdaptiveFrames * kAdaptiveFrames;
  float* into = sum + static_cast<ptrdiff_t>(at) * channels;
  if (tilted) {
    into = sums.one;
    std::fill(into, into + static_cast<ptrdiff_t>(n) * channels, 0.0f);
  }
  float loudest = 0.0f;
  const bool look = releaseCutoff_ > 0.0f && (r.rest -= n) <= 0, meter = meterSlices_ > 0;
  if (groups) {
    constexpr int kBlockGroups = static_cast<int>(kSplitRiceBlockFrames) / kAdaptiveFrames;
    const AdaptiveCode code = splitRiceAdaptiveCode();
    for (int done = 0; done < n;) {
      const int first = static_cast<int>(r.frame / kAdaptiveFrames) % kBlockGroups;
      const int count = std::min((n - done) / kAdaptiveFrames, kBlockGroups - first), frames = count * kAdaptiveFrames;
      const uint8_t* const next =
          adaptiveAdd(r.at, r.at + r.room, count, channels, env, into + static_cast<ptrdiff_t>(done) * channels, code);
      if (next == nullptr) {
        // Not what the packer writes: the common route ends the voice.
        r.left = 0;
        n = done;
        break;
      }
      if (look || meter) loudest = std::max(loudest, static_cast<float>(adaptiveReaches(r.at, count, channels)));
      r.frame += static_cast<uint32_t>(frames);
      r.left -= frames;
      done += frames;
      if (first + count < kBlockGroups) {
        r.room -= static_cast<uint32_t>(next - r.at);
        r.at = next;
      } else if (r.left > 0 && (r.at = splitRiceGroupAt(*voices_[slot].buffer->coded, r.frame / kAdaptiveFrames, r.room)) == nullptr) {
        r.left = 0;
        n = done;
      }
    }
  } else {
    const int64_t first = static_cast<int64_t>(r.frame) * channels;
    const int count = n * channels;
    const auto play = [&](const auto* data, auto&& value) {
      simd::addPlain(isa_, data, first, count, env, into);
      if (!look && !meter) return;
      for (int k = 0; k < 16; ++k)
        for (int c = 0; c < channels; ++c)
          loudest = std::max(loudest, std::fabs(static_cast<float>(value(first + static_cast<int64_t>(n * (2 * k + 1) / 32) * channels + c))));
    };
    switch (r.form) {
      case TailRun::Form::I16: {
        const auto* d = reinterpret_cast<const int16_t*>(r.at);
        play(d, [d](int64_t i) { return d[i]; });
        break;
      }
      case TailRun::Form::I20: {
        const auto* d = reinterpret_cast<const Pcm20*>(r.at);
        play(d, [d](int64_t i) { return pcm20At(d, static_cast<size_t>(i)); });
        break;
      }
      case TailRun::Form::I24: {
        const auto* d = reinterpret_cast<const Pcm24*>(r.at);
        play(d, [d](int64_t i) { return d[i]; });
        break;
      }
      default: {
        const auto* d = reinterpret_cast<const float*>(r.at);
        play(d, [d](int64_t i) { return d[i]; });
        break;
      }
    }
    r.frame += static_cast<uint32_t>(n);
    r.left -= n;
  }
  at += n;
  if (tilted) {
    const auto start = static_cast<ptrdiff_t>(from) * channels;
    simd::addTwo(isa_, into, n * channels, r.tilt, sum + start, sums.sum[channels - 1][1] + start);
    sums.wrote(channels, true, from, at);
  }
  if (n > 0) sums.wrote(channels, false, from, at);
  sums.frames += static_cast<uint64_t>(n);
  simdFramesHere += static_cast<uint64_t>(n);
  const float level = loudest * env * overBox(boxNow_, r.box);
  if (meter) heard(slot, level, r.rank, r.pair);
  if (look && n > 0) {
    if (level < releaseCutoff_) {
      closeQuiet(slot, n);
      return at;
    }
    r.rest = loudRest(level);
  }
  if (r.left < (groups ? kAdaptiveFrames : 1)) closeRun(slot);
  return at;
}

bool VoiceEngine::addToClock(size_t slot, int at, int to, float level, RunSums& sums) {
  constexpr int kTaps = simd::kShiftBefore, kPast = 5;
  constexpr int kBlockGroups = static_cast<int>(kSplitRiceBlockFrames) / kAdaptiveFrames;
  TailRun& r = runs_[slot];
  RunClock& clock = sums.clock;
  const int n = to - at, channels = r.channels;
  const uint64_t step = uint64_t{r.step} << 2;
  const uint64_t pos = uint64_t{r.frame} << 32 | r.part, after = pos + step * static_cast<uint64_t>(n);
  // From the first tap of the first frame to the last of the last one, and
  // where the next visit begins.
  const int64_t first = int64_t{r.frame} - kTaps, past = static_cast<int64_t>((after - step) >> 32) + kPast;
  const int64_t end = int64_t{r.frame} + r.left, now = static_cast<int64_t>(after >> 32);
  if (n <= 0 || past > end) return false;
  const bool tilted = r.tilt != 0.0f;
  const auto lies = [&](int64_t frame) { return static_cast<ptrdiff_t>(RunClock::kBefore + frame - first) * channels; };
  float* const into = tilted ? clock.alone : clock.raw[0];
  int64_t lo = first, hi = past;  // of the frames written
  const bool look = releaseCutoff_ > 0.0f && (r.rest -= n) <= 0, meter = meterSlices_ > 0;
  float loudest = 0.0f;
  if (r.form == TailRun::Form::Groups) {
    const AdaptiveCode code = splitRiceAdaptiveCode();
    const int64_t last = (past - 1) / kAdaptiveFrames, back = (now - kTaps) / kAdaptiveFrames;
    int64_t group = first / kAdaptiveFrames;
    lo = group * kAdaptiveFrames;
    hi = (last + 1) * kAdaptiveFrames;
    if (tilted) std::fill(into + lies(lo), into + lies(hi), 0.0f);
    const uint8_t* p = r.at;
    uint32_t room = r.room;
    r.at = nullptr;
    while (group <= last && p != nullptr) {
      // The next visit begins inside this one.
      if (group == back) {
        r.at = p;
        r.room = room;
      }
      const int64_t stop = std::min({last + 1, group < back ? back : last + 1, (group / kBlockGroups + 1) * kBlockGroups});
      const int count = static_cast<int>(stop - group);
      const uint8_t* const next = adaptiveAdd(p, p + room, count, channels, level, into + lies(group * kAdaptiveFrames), code);
      if (next == nullptr) {
        r.at = nullptr;  // not what the packer writes: the common route ends the voice
        break;
      }
      if (look || meter) loudest = std::max(loudest, static_cast<float>(adaptiveReaches(p, count, channels)));
      group = stop;
      if (group % kBlockGroups != 0) {
        room -= static_cast<uint32_t>(next - p);
        p = next;
      } else if (group <= last) {
        p = splitRiceGroupAt(*voices_[slot].buffer->coded, group, room);
      }
    }
  } else {
    if (tilted) std::fill(into + lies(lo), into + lies(hi), 0.0f);
    const auto frames = static_cast<int>(past - first);
    const auto play = [&](const auto* data, auto&& value) {
      simd::addPlain(isa_, data, first * channels, frames * channels, level, into + lies(first));
      if (!look && !meter) return;
      for (int k = 0; k < 16; ++k)
        for (int c = 0; c < channels; ++c)
          loudest = std::max(loudest, std::fabs(static_cast<float>(value((first + int64_t{frames} * (2 * k + 1) / 32) * channels + c))));
    };
    switch (r.form) {
      case TailRun::Form::I16: {
        const auto* d = reinterpret_cast<const int16_t*>(r.at);
        play(d, [d](int64_t i) { return d[i]; });
        break;
      }
      case TailRun::Form::I20: {
        const auto* d = reinterpret_cast<const Pcm20*>(r.at);
        play(d, [d](int64_t i) { return pcm20At(d, static_cast<size_t>(i)); });
        break;
      }
      case TailRun::Form::I24: {
        const auto* d = reinterpret_cast<const Pcm24*>(r.at);
        play(d, [d](int64_t i) { return d[i]; });
        break;
      }
      default: {
        const auto* d = reinterpret_cast<const float*>(r.at);
        play(d, [d](int64_t i) { return d[i]; });
        break;
      }
    }
  }
  if (tilted) {
    simd::addTwo(isa_, into + lies(lo), static_cast<int>(hi - lo) * channels, r.tilt, clock.raw[0] + lies(lo), clock.raw[1] + lies(lo));
    clock.tilted = true;
  }
  clock.any = true;
  r.left = static_cast<int32_t>(std::max<int64_t>(0, end - now));
  r.frame = static_cast<uint32_t>(now);
  r.part = static_cast<uint32_t>(after);
  sums.frames += static_cast<uint64_t>(n);
  sums.byClock += static_cast<uint64_t>(n);
  simdFramesHere += static_cast<uint64_t>(n);
  const float loud = loudest * level * overBox(boxNow_, r.box);
  if (meter) heard(slot, loud, r.rank, r.pair);
  if (look) {
    if (loud < releaseCutoff_) {
      closeQuiet(slot, n);
      return true;
    }
    r.rest = loudRest(loud);
  }
  if (r.at == nullptr || r.left < 2 * kAdaptiveFrames) closeRun(slot);
  return true;
}

void VoiceEngine::readClock(RunSums& sums) {
  RunClock& clock = sums.clock;
  clock.open = false;
  if (!clock.any) return;
  constexpr int kPiece = 1024;
  const int n = clock.to - clock.from, channels = clock.channels;
  const uint64_t step = uint64_t{clock.step} << 2;
  const simd::Taps taps = eightTaps_.load(std::memory_order_relaxed) ? simd::Taps::Eight : simd::Taps::Four;
  for (int t = 0; t < (clock.tilted ? 2 : 1); ++t) {
    const float* const raw = clock.raw[t] + static_cast<ptrdiff_t>(RunClock::kBefore) * channels;
    for (int done = 0; done < n; done += kPiece) {
      const int count = std::min(kPiece, n - done), at = clock.from + done;
      const uint64_t pos = clock.part + step * static_cast<uint64_t>(done);
      const float* const from = raw + static_cast<ptrdiff_t>(pos >> 32) * channels;
      const float* x[2] = {from, from};
      if (channels == 2) {
        const int frames = static_cast<int>(((pos & 0xFFFFFFFFu) + step * static_cast<uint64_t>(count - 1)) >> 32) + 8;
        for (int i = 0; i < frames; ++i) {
          sums.held[0][i] = from[2 * i];
          sums.held[1][i] = from[2 * i + 1];
        }
        x[0] = sums.held[0];
        x[1] = sums.held[1];
      }
      float* const plane[2] = {(channels == 1 ? sums.sum[0][t] : sums.flat[t][0]) + at, sums.flat[t][1] + at};
      simd::addShifted(isa_, x, channels, pos & 0xFFFFFFFFu, step, count, 1.0f, plane, taps);
    }
    if (channels == 1) sums.wrote(1, t == 1, clock.from, clock.to);
    else sums.wroteFlat(t == 1, clock.from, clock.to);
    // As far as a tail may have written: whole groups past the last tap.
    const auto reached = static_cast<ptrdiff_t>((clock.part + step * static_cast<uint64_t>(n)) >> 32) + 8 + 2 * RunClock::kBefore;
    std::fill(clock.raw[t], clock.raw[t] + reached * channels, 0.0f);
  }
  clock.any = clock.tilted = false;
}

int VoiceEngine::playShifted(size_t slot, int at, int to, float level, RunSums& sums) {
  sums.between = true;
  if (sums.clock.takes(runs_[slot], at, to) && addToClock(slot, at, to, level, sums)) return to;
  constexpr int kBefore = simd::kShiftBefore, kAfter = 4;
  constexpr int kBlockGroups = static_cast<int>(kSplitRiceBlockFrames) / kAdaptiveFrames;
  TailRun& r = runs_[slot];
  const int channels = r.channels, from = at;
  const bool tilted = r.tilt != 0.0f, groups = r.form == TailRun::Form::Groups;
  const uint64_t step = static_cast<uint64_t>(r.step) << 2;
  const int64_t end = int64_t{r.frame} + r.left;  // of the frames the run may read
  const simd::Taps taps = eightTaps_.load(std::memory_order_relaxed) ? simd::Taps::Eight : simd::Taps::Four;
  float* plane[2];
  for (int c = 0; c < 2; ++c) {
    plane[c] = channels == 1 ? sums.sum[0][0] + at : sums.flat[0][c] + at;
    if (tilted) {
      plane[c] = sums.one + static_cast<ptrdiff_t>(c) * rings_.reach();
      if (c < channels) std::fill(plane[c], plane[c] + (to - at), 0.0f);
    }
  }
  const bool look = releaseCutoff_ > 0.0f && (r.rest -= to - at) <= 0, meter = meterSlices_ > 0;
  float loudest = 0.0f;
  bool over = false;
  // The frames held: `have` of them from `first` on. Of groups, where each one
  // lies: the next visit begins inside one unpacked here.
  int64_t first = int64_t{r.frame} - kBefore;
  int have = 0;
  int64_t group = first / kAdaptiveFrames;
  const uint8_t* next = r.at;
  uint32_t room = r.room;
  struct Place {
    const uint8_t* at;
    uint32_t room;
  } places[8];
  if (groups) first = group * kAdaptiveFrames;
  const AdaptiveCode code = groups ? splitRiceAdaptiveCode() : AdaptiveCode{};
  // More frames into the hold, up to `wanted`; false when there are none.
  const auto fill = [&](int64_t wanted) {
    if (!groups) {
      const int n = static_cast<int>(std::min<int64_t>(RunSums::kHeld - have, std::min(wanted, end) - first - have));
      if (n <= 0) return false;
      const int64_t at0 = first + have;
      float *l = sums.held[0] + have, *rr = sums.held[1] + have;
      switch (r.form) {
        case TailRun::Form::I16: simd::holdFloats(isa_, reinterpret_cast<const int16_t*>(r.at), channels, at0, n, l, rr); break;
        case TailRun::Form::I20: simd::holdFloats(isa_, reinterpret_cast<const Pcm20*>(r.at), channels, at0, n, l, rr); break;
        case TailRun::Form::I24: simd::holdFloats(isa_, reinterpret_cast<const Pcm24*>(r.at), channels, at0, n, l, rr); break;
        default: simd::holdFloats(isa_, reinterpret_cast<const float*>(r.at), channels, at0, n, l, rr); break;
      }
      have += n;
      return true;
    }
    bool any = false;
    while (have + kAdaptiveFrames <= RunSums::kHeld && first + have < std::min(wanted, end)) {
      if (next == nullptr) return any;
      const auto most = static_cast<int>((std::min(wanted, end) - first - have + kAdaptiveFrames - 1) / kAdaptiveFrames);
      const int count = std::min({most, (RunSums::kHeld - have) / kAdaptiveFrames, kBlockGroups - static_cast<int>(group % kBlockGroups)});
      const uint8_t* starts[RunSums::kHeld / kAdaptiveFrames];
      const uint8_t* const past = adaptiveHold(next, next + room, count, channels, sums.held[0] + have, sums.held[1] + have, starts, code);
      if (past == nullptr) return any;
      for (int g = 0; g < count; ++g) places[(group + g) % 8] = {starts[g], room - static_cast<uint32_t>(starts[g] - next)};
      have += count * kAdaptiveFrames;
      group += count;
      any = true;
      if (group % kBlockGroups != 0) {
        room -= static_cast<uint32_t>(past - next);
        next = past;
      } else {
        next = group * kAdaptiveFrames < end ? splitRiceGroupAt(*voices_[slot].buffer->coded, group, room) : nullptr;
      }
    }
    return any;
  };
  uint64_t pos = (uint64_t{r.frame} << 32) | r.part;
  while (at < to) {
    // What the taps of the frames left reach, and as many of those as are held.
    const auto wanted = static_cast<int64_t>((pos + step * static_cast<uint64_t>(to - at - 1)) >> 32) + kAfter + 1;
    if (first + have < wanted && !fill(wanted) && first + have <= static_cast<int64_t>(pos >> 32) + kAfter) {
      over = true;
      break;
    }
    const uint64_t reach = static_cast<uint64_t>(first + have - kAfter) << 32;
    const int n = pos >= reach ? 0 : static_cast<int>(std::min<uint64_t>(static_cast<uint64_t>(to - at), (reach - pos + step - 1) / step));
    if (n > 0) {
      const auto skip = static_cast<int64_t>(pos >> 32) - kBefore - first;
      const float* const x[2] = {sums.held[0] + skip, sums.held[1] + skip};
      simd::addShifted(isa_, x, channels, pos & 0xFFFFFFFFu, step, n, level, plane, taps);
      if (look || meter)
        for (int c = 0; c < channels; ++c)
          for (int k = 0; k < 16; ++k) loudest = std::max(loudest, std::fabs(sums.held[c][skip + (have - skip) * (2 * k + 1) / 32]));
      pos += step * static_cast<uint64_t>(n);
      at += n;
      for (float*& p : plane) p += n;
    }
    // What the frames after these still need moves to the front.
    if (at < to) {
      const auto gone = static_cast<int>(std::min<int64_t>(static_cast<int64_t>(pos >> 32) - kBefore - first, have));
      for (int c = 0; c < channels; ++c) std::copy(sums.held[c] + gone, sums.held[c] + have, sums.held[c]);
      first += gone;
      have -= gone;
    }
  }
  const auto now = static_cast<int64_t>(pos >> 32);
  r.left = static_cast<int32_t>(std::max<int64_t>(0, end - now));
  r.frame = static_cast<uint32_t>(now);
  r.part = static_cast<uint32_t>(pos);
  if (groups && !over) {
    const int64_t g = (now - kBefore) / kAdaptiveFrames;
    if (g < group) {
      r.at = places[g % 8].at;
      r.room = places[g % 8].room;
    } else {
      r.at = next;
      r.room = room;
    }
  }
  const int n = at - from;
  if (tilted) {
    for (int c = 0; c < channels; ++c) {
      const float* const one = sums.one + static_cast<ptrdiff_t>(c) * rings_.reach();
      float* const s = (channels == 1 ? sums.sum[0][0] : sums.flat[0][c]) + from;
      float* const t = (channels == 1 ? sums.sum[0][1] : sums.flat[1][c]) + from;
      simd::addTwo(isa_, one, n, r.tilt, s, t);
    }
  }
  if (n > 0) {
    for (int t = 0; t < (tilted ? 2 : 1); ++t) {
      if (channels == 1) sums.wrote(1, t == 1, from, at);
      else sums.wroteFlat(t == 1, from, at);
    }
  }
  sums.frames += static_cast<uint64_t>(n);
  simdFramesHere += static_cast<uint64_t>(n);
  const float loud = loudest * level * overBox(boxNow_, r.box);
  if (meter) heard(slot, loud, r.rank, r.pair);
  if (look && n > 0) {
    if (loud < releaseCutoff_) {
      closeQuiet(slot, n);
      return at;
    }
    r.rest = loudRest(loud);
  }
  // The common route plays the last of it, and looks for the end.
  if (over || r.at == nullptr || r.left < 2 * kAdaptiveFrames) closeRun(slot);
  return at;
}

void VoiceEngine::renderTail(const TailVisit& visit, TailInto& into, RunSums* sums, int numChannels, int thread) {
  const size_t slot = visit.slot;
  int at = visit.from;
  if (sums != nullptr) {
    TailRun& r = runs_[slot];
    if (!visit.again) r.form = TailRun::Form::None;  // another tail's, whose slot it was
    if (r.open()) {
      at = playRun(slot, at, visit.to, *sums);
      if (at >= visit.to) {
        into.end = std::max(into.end, at);
        soundsUntil_[slot] = blockAt_ + static_cast<uint32_t>(at);
        return;
      }
    }
  }
  Voice& v = voices_[slot];
  DecodeScratch* const scratch =
      thread >= 0 && static_cast<size_t>(thread) < decodeScratch_.size()
          ? decodeScratch_[static_cast<size_t>(thread)].get()
          : nullptr;
  const SharedWindows lent(scratch);
  if (!v.ahead) {
    v.ahead = true;
    if (v.blockLevel > 0.0f) scaleFilters(v, slot, v.heardLevel / v.blockLevel);
  }
  followHarmonics(v, slot);
  const int fade = v.xfadeBuf != nullptr ? v.relXfadeLeft : 0;
  const float tilt = windTiltFor(v);
  // A level that falls by a step a block falls by the same steps here.
  const int piece = v.releaseLevelStep > 0.0f ? tailStep_ : kTailPiece;
  const bool meter = meterSlices_ > 0;
  bool mayRun = sums != nullptr && at == visit.from;
  while (at < visit.to && v.active()) {
    int n = std::min<int>(piece, visit.to - at);
    if (int lead = 0; mayRun && runFits(v, lead)) {
      if (lead == 0) {
        openRun(v, slot);
        if (runs_[slot].open()) at = playRun(slot, at, visit.to, *sums);
        // One that did not go all the way says why on the common route.
        mayRun = false;
        continue;
      }
      n = std::min(n, lead);
    } else if (mayRun && v.xfadeBuf != nullptr && v.relXfadeLeft > 0) {
      n = std::min(n, v.relXfadeLeft);
    }
    const double from = v.cursor;
    float* out[kTailChannels];
    for (int c = 0; c < numChannels; ++c) out[c] = into.planes[c] + at;
    if (!v.shelf && !meter && tilt == 0.0f && v.windTiltWas == 0.0f) {
      // A tail goes ahead only while its tremulant rests (placeTail), so no
      // frame of it lies further along a swing than another.
      renderVoiceRaw(v, slot, out, numChannels, n, scratch, 0);
    } else {
      float* beside[TailRings::kTilts];
      for (int c = 0; c < TailRings::kTilts; ++c) beside[c] = into.tilt[c] + at;
      const bool shared = !v.shelf && (tilt != 0.0f || v.windTiltWas != 0.0f) && tiltGroupOf(v) >= 0;
      renderVoiceNow(v, slot, out, numChannels, n, thread, scratch, meter, tilt, -1, 0, shared ? beside : nullptr);
      into.tilted = into.tilted || shared;
    }
    // One that ended on the way sounded up to where it stopped reading.
    const double step = v.ratio * v.heldWindPitch;
    at += v.active() || step <= 0.0 ? n : std::clamp(static_cast<int>(std::ceil((v.cursor - from) / step)), 0, n);
  }
  // One that ended on the way may ring on, through its filter, to the visit's end.
  into.end = std::max({into.end, at, int{visit.to}});
  soundsUntil_[slot] = blockAt_ + static_cast<uint32_t>(at);
  Glance g = glanceOf(v);
  if (!v.active()) {
    g.flags = Glance::kEnded;
  } else if (fade > 0 && (g.flags & Glance::kCrossfading) == 0) {
    fadesUntil_[slot] = blockAt_ + static_cast<uint32_t>(visit.from + fade);
    g.flags |= Glance::kFading;
  } else if ((glances_[slot].flags & Glance::kFading) != 0 && pastBlock(fadesUntil_[slot]) > 0) {
    g.flags |= Glance::kFading;
  }
  if (!(g == glances_[slot])) glances_[slot] = g;
}

void VoiceEngine::comeBack(uint32_t slot) {
  Voice& v = voices_[slot];
  if (!v.ahead) return;
  closeRun(slot);
  const int done = pastBlock(soundsUntil_[slot]);
  v.ahead = false;
  if (done > 0) v.delayFrames = done;
  // The level its bus gave it at the end of the last block.
  const float over = overBox(boxWas_, v.busIndex);
  v.blockLevel = v.heardLevel * over;
  scaleFilters(v, slot, over);
  v.fromRest = tremMoves_[glances_[slot].trem];
}

// Its own filters hold what they last heard, at the level it had there: the
// stretches are played through the shades' level, and it goes in without it.
void VoiceEngine::scaleFilters(Voice& v, size_t slot, float by) {
  if (by == 1.0f) return;
  for (float& lp : v.windTiltLp) lp *= by;
  if (!v.shelf) return;
  float* const state = shelfState_.data() + slot * static_cast<size_t>(numChannels_) * kShelfStates;
  for (int i = 0; i < numChannels_ * kShelfStates; ++i) state[i] *= by;
}

void VoiceEngine::addChunks(float* const* const* busOut, int numChannels, int numFrames, size_t helpers) {
  // The first frames of every channel are one piece, the next ones another; for
  // the stretches, of one plane. Within it chunk after chunk, whoever adds it:
  // each frame's sum is the one a thread alone makes, to the bit.
  constexpr int kFrames = 32, kTailFrames = 128;
  struct Sum {
    VoiceEngine& e;
    float* const* const* out;
    int channels, frames, planes, end;
    static int pieces(int frames, int each) { return (frames + each - 1) / each; }
    static void add(float* to, const float* from, const float* next, int n) {
      for (int i = 0; i < n; i += 16) prefetchLine(next + i);
      for (int i = 0; i < n; ++i) to[i] += from[i];
    }
    void stretches(int plane, int from, int to) const {
      const bool tilt = plane >= channels;
      const int of = tilt ? e.numChannels_ + plane - channels : plane;
      for (size_t k = 0; k < e.tailChunks_; ++k) {
        const TailDone& d = e.tailDone_[k];
        const int ring = static_cast<int>(e.chunks_[k].bus), n = std::min(to, d.end) - from;
        if (n <= 0 || (tilt && !d.tilted)) continue;
        float* const into = tilt ? e.rings_.tilt(ring, plane - channels) : e.rings_.plane(ring, plane);
        add(into + from, e.tailPlane(k, of) + from, e.tailPlane(std::min(k + 2, e.tailChunks_ - 1), of) + from, n);
      }
    }
    void buses(int from, int to) const {
      const size_t tails = e.tailChunks_, count = e.chunks_.size();
      const size_t each = static_cast<size_t>(e.numChannels_);
      for (size_t k = tails; k < count; ++k) {
        float* const* const planes = e.chunkPlanes_.data() + (k - tails) * each;
        float* const* const later = e.chunkPlanes_.data() + (std::min(k + 2, count - 1) - tails) * each;
        for (int c = 0; c < channels; ++c)
          add(out[e.chunks_[k].bus][c] + from, planes[c] + from, later[c] + from, to - from);
      }
    }
    static void piece(void* ctx, int k) {
      const Sum& s = *static_cast<const Sum*>(ctx);
      const int each = pieces(s.end, kTailFrames), tails = each * s.planes;
      if (k < tails)
        s.stretches(k / each, k % each * kTailFrames, std::min(s.end, (k % each + 1) * kTailFrames));
      else
        s.buses((k - tails) * kFrames, std::min(s.frames, (k - tails + 1) * kFrames));
    }
  };
  Sum sum{*this, busOut, numChannels, numFrames, numChannels, 0};
  size_t floats = (chunks_.size() - tailChunks_) * static_cast<size_t>(numChannels * numFrames);
  for (size_t k = 0; k < tailChunks_; ++k) {
    sum.end = std::max(sum.end, tailDone_[k].end);
    if (tailDone_[k].tilted) sum.planes = numChannels + TailRings::kTilts;
    floats += static_cast<size_t>(tailDone_[k].end * numChannels);
  }
  // Another thread for each 32 KB, while the threads look for work between the
  // renders of a block: asleep, they cost more to wake than they add.
  const int pieces = Sum::pieces(sum.end, kTailFrames) * sum.planes + Sum::pieces(numFrames, kFrames);
  helpers = std::min({helpers, floats / 8192, static_cast<size_t>(pieces - 1)});
  if (helpers > 0 && spinning_.load(std::memory_order_relaxed)) {
    shareTasks(pieces, &Sum::piece, &sum, helpers);
  } else {
    for (int p = 0; p < sum.planes && tailChunks_ > 0; ++p) sum.stretches(p, 0, sum.end);
    sum.buses(0, numFrames);
  }
  for (size_t k = 0; k < tailChunks_; ++k)
    rings_.wrote(static_cast<int>(chunks_[k].bus), tailDone_[k].end, tailDone_[k].tilted);
}

// Every stretch of this call into its list's bus, at one over what the bus's
// shades let through: a tail in it is as loud as when its pipe last spoke.
void VoiceEngine::playTails(float* const* const* busOut, int numChannels, int numFrames) {
  for (int r = 0; r < rings_.count(); ++r) {
    const int list = listOf_[static_cast<size_t>(r)];
    if (list < 0 || !rings_.used(r)) continue;
    const int bus = rings_.bus(r);
    if (rings_.play(r, busOut[list], numChannels, numFrames, overBox(boxWas_, bus), overBox(boxNow_, bus),
                    windTiltCoef_))
      tailsPlayed_[static_cast<size_t>(list)] = 1;
  }
}

std::vector<int64_t> VoiceEngine::threadBusyNs() const {
  std::vector<int64_t> out;
  out.reserve(workers_.size());
  for (const auto& w : workers_) out.push_back(w->busyNs.load(std::memory_order_relaxed));
  return out;
}

bool VoiceEngine::glancesTrue() const {
  for (size_t i = 0; i < voices_.size(); ++i) {
    Glance a = glances_[i];
    const Glance b = glanceOf(voices_[i]);
    a.flags &= static_cast<uint8_t>(~(Glance::kEnded | Glance::kFading));  // of the stretches, not of the voice
    if (!(a == b)) return false;
  }
  return true;
}

VoiceEngine::PhaseCount VoiceEngine::countPhases() const {
  PhaseCount c;
  // Up to the last one sounding: every slot of a 65,536-voice pool is 48 MB
  // to read, a millisecond of the audio thread at every block.
  for (size_t i = 0; i < scanEnd_; ++i) {
    const Voice& v = voices_[i];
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
