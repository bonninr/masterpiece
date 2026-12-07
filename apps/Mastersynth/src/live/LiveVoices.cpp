#include "LiveVoices.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

#include "VoiceEngine.h"

namespace mastersynth::live {
namespace {

constexpr int kChunk = 64;        // frames between pitch updates
constexpr float kTargetRms = 0.1f;  // -20 dBFS

struct Slot {
  ms::PipeVoice voice;
  float norm = 1.0f;
  bool live = false;
};

// One engine's slots. An engine is prepared with its audio stopped, so its
// pool is replaced and freed then.
struct Pool {
  const void* engine = nullptr;
  std::vector<Slot> slots;
};

constexpr int kEngines = 8;  // the player's engine, the bench's, the tests'
std::array<std::atomic<Pool*>, kEngines> pools{};
std::mutex prepareLock;
int nextEvict = 0;

std::atomic<const Organ*> current{nullptr};
// The organs a voice may still read. Never destroyed: at exit the audio thread
// can still be rendering while static objects go, and a freed organ under a
// live voice crashed the program on quit.
auto& kept = *new std::vector<std::shared_ptr<const Organ>>();

Pool* poolFor(const void* engine) {
  for (auto& p : pools) {
    Pool* q = p.load(std::memory_order_acquire);
    if (q != nullptr && q->engine == engine) return q;
  }
  return nullptr;
}

Slot* slotFor(const void* engine, int slot) {
  Pool* p = poolFor(engine);
  if (p == nullptr || slot < 0 || static_cast<size_t>(slot) >= p->slots.size()) return nullptr;
  return &p->slots[static_cast<size_t>(slot)];
}

}  // namespace

void normalise(Organ& organ) {
  ms::PipeVoice probe;
  probe.prepare(48000.0);
  for (auto& [id, pipe] : organ.pipes) {
    probe.start(pipe.params, 1.0f, 1);
    const float rms = probe.sustainRms();
    pipe.norm = rms > 1.0e-9f ? kTargetRms / rms : 1.0f;
  }
}

void setOrgan(std::shared_ptr<const Organ> organ) {
  std::lock_guard<std::mutex> lock(prepareLock);
  current.store(organ.get(), std::memory_order_release);
  if (organ) kept.push_back(std::move(organ));
  // Voices copy their parameters at start; the last few organs stay for a
  // start racing a swap.
  if (kept.size() > 3) kept.erase(kept.begin());
}

void prepare(const void* engine, double sampleRate, int slots) {
  std::lock_guard<std::mutex> lock(prepareLock);
  auto* fresh = new Pool;
  fresh->engine = engine;
  fresh->slots.resize(static_cast<size_t>(std::max(1, slots)));
  for (auto& s : fresh->slots) s.voice.prepare(sampleRate);
  for (auto& p : pools) {
    Pool* q = p.load(std::memory_order_acquire);
    if (q != nullptr && q->engine == engine) {
      p.store(fresh, std::memory_order_release);
      delete q;
      return;
    }
  }
  for (auto& p : pools)
    if (p.load(std::memory_order_acquire) == nullptr) {
      p.store(fresh, std::memory_order_release);
      return;
    }
  // Every place taken, by engines since gone among them: the oldest goes.
  Pool* old = pools[static_cast<size_t>(nextEvict)].exchange(fresh, std::memory_order_acq_rel);
  nextEvict = (nextEvict + 1) % kEngines;
  delete old;
}

void started(const void* engine, int slot, mp::Voice& v, int pipeId, double ratio, unsigned long long noteId) {
  Slot* s = slotFor(engine, slot);
  if (s == nullptr) return;
  s->live = false;
  const Organ* organ = current.load(std::memory_order_acquire);
  if (organ == nullptr) return;
  const auto it = organ->pipes.find(pipeId);
  if (it == organ->pipes.end()) return;
  s->live = true;
  s->norm = it->second.norm;
  s->voice.start(it->second.params, 1.0f,
                 static_cast<uint32_t>(noteId * 2654435761ull) ^ static_cast<uint32_t>(pipeId * 40503));
  // A live pipe sustains while held and speaks its own release.
  v.loopStart = -1;
  v.loopEnd = -1;
  v.percussive = false;
  v.ratio = ratio > 0.0 ? ratio : 1.0;
}

bool released(const void* engine, int slot) {
  Slot* s = slotFor(engine, slot);
  if (s == nullptr || !s->live) return false;
  s->voice.release();
  return true;
}

bool isLive(const void* engine, int slot) {
  const Slot* s = slotFor(engine, slot);
  return s != nullptr && s->live;
}

bool render(const void* engine, int slot, float* const* out, int channels, int frames, float gain, double pitch,
            bool tremMoving, float tremPhase, float ampDepth, float ampStep, double tremRatio, double tremRatioStep) {
  Slot* s = slotFor(engine, slot);
  if (s == nullptr || !s->live) return false;
  const double step = tremMoving ? tremRatioStep : 1.0;
  double p = tremMoving ? pitch * tremRatio : pitch;
  const double chunkStep = tremMoving ? std::pow(step, kChunk) : 1.0;
  const float g = gain * s->norm;
  float mono[kChunk];
  for (int done = 0; done < frames;) {
    const int n = std::min(kChunk, frames - done);
    std::fill(mono, mono + n, 0.0f);
    s->voice.setPitch(p);
    const bool alive = s->voice.render(mono, n);
    if (tremMoving) {
      for (int i = 0; i < n; ++i) {
        mono[i] *= g * std::max(0.0f, 1.0f + ampDepth * tremPhase);
        tremPhase += ampStep;
      }
    } else {
      for (int i = 0; i < n; ++i) mono[i] *= g;
    }
    for (int c = 0; c < channels; ++c) {
      float* y = out[c] + done;
      for (int i = 0; i < n; ++i) y[i] += mono[i];
    }
    p *= chunkStep;
    done += n;
    if (!alive) {
      s->live = false;
      return false;
    }
  }
  return true;
}

}  // namespace mastersynth::live
