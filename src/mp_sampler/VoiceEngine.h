// Voice engine — the thing that actually makes sound (M2 acceptance gate).
//
// Deliberately JUCE-free. Everything musical lives here — voice allocation,
// stealing, cursors, attack->loop->release, resampling, mixing — so it is
// testable in seconds by the WSL fast loop with a synthesised sample instead
// of a 40 GB organ on disk. Reading real audio off a disk is a *backing store*
// concern and lives behind SampleProvider; per ADR-004 preloaded and streaming
// share this voice code and differ only in how frames arrive.
//
// Hard constraints (perf budget, docs/architecture/02):
//   - render() allocates nothing, locks nothing, touches no disk.
//   - Voice pool is fixed at prepare() time; 500-2000 concurrent voices.
//   - Per-voice cursors, so the same pipe retriggered keeps independent state.
//   - Stealing is musical, never random: sounding releases go first, then the
//     oldest quietest attack, and a note that just started is never stolen.
#pragma once
#include "../mp_core/Features.h"
#include "../mp_core/OrganModel.h"
#include "StreamingEngine.h" // NoteStrike / NoteRelease + the selection matrices
#include "SimdRun.h"
#include "DecodedWindow.h"
#include "ZeroPages.h"
#include "TailsAhead.h"
#include "TouchPages.h"
#include "SampleMemory.h"
#include "ReleaseStart.h"
#include "NoiseFloor.h"
#include "Spread.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <unordered_set>
#include <vector>

namespace mp {

// How resident audio is stored. This is the single biggest lever on how large
// an organ a machine can hold: an organ is nothing but sample data, so the
// resident format IS the memory footprint.
//
//   Float32 — what the decoder produces, no conversion, no loss. Four bytes a
//             frame per channel.
//   Int16   — half that, and what Hauptwerk loads by default. Each file is
//             scaled by its own peak before quantising, so a quiet sample
//             keeps the full sixteen bits rather than only the top few: this
//             is meaningfully better than a plain truncation, and it costs
//             nothing at run time because the scale folds into the voice gain.
// What a resident frame costs.
//
// Int24 is the default because it is what the material is: organ sample sets
// are 24-bit, and holding them as 32-bit float is exact but a third larger
// for nothing. It stores the source integers unchanged, so the audio is
// bit-for-bit what the file held.
//
// Int16 quantises against the file's OWN peak, so a stop recorded 20 dB down
// still uses every bit it is given; on real samples that is about 78 dB of
// signal to quantisation noise, which is inaudible, for two thirds of Int24.
//
// Int20 is the same idea one notch narrower: twenty bits a sample, packed so
// that two samples take five bytes. It costs two and a half bytes a sample, a
// sixth less than Int24, and quantises against each file's own peak, so a
// quiet stop keeps every bit it is given.
//
// Float32 remains for a set that is genuinely float, and because processing
// happens in float regardless -- that is where 32 bits belongs.
//
// An 8-bit width was built and withdrawn: it held about 32 dB, which is
// audible hiss under a quiet stop.
//
// The order matters: settings files store a bit WIDTH, not this ordinal, but
// tests pin it so a reordering cannot pass unnoticed. A new width goes at the
// END of the list: the ordinal is written into the sample cache's
// fingerprint, and a width inserted in the middle would give an old cache the
// fingerprint of a different one.
enum class SampleStorage { Float32, Int24, Int16, Int20 };

// Three bytes, little-endian, signed -- the layout a 24-bit WAV already uses.
// Converts to a raw count, like the other integer storage: the scale is folded
// into the voice gain once, not applied per tap.
struct Pcm24 {
  unsigned char b[3];
  operator float() const {
    int v = b[0] | (b[1] << 8) | (b[2] << 16);
    if (v & 0x800000) v -= 0x1000000;
    return static_cast<float>(v);
  }
};
static_assert(sizeof(Pcm24) == 3, "24-bit storage must not be padded");

// Twenty bits a sample, packed. The interleaved samples of a buffer form one
// little-endian bit stream: sample i occupies bits [20i, 20i+20), so two
// samples take five bytes and the byte a sample starts at is (i*5)>>1.
//
// NO conversion operator, on purpose. Any code that walks this as an array of
// samples and converts what it finds does not compile, which is what catches
// the places that need the decoder instead.
struct Pcm20 {
  unsigned char byte;
};
static_assert(sizeof(Pcm20) == 1, "20-bit storage is one byte a sample, packed");

// The bytes a buffer of `count` interleaved samples takes: the samples
// themselves, plus four bytes of padding, so the four-byte read of the last
// one never runs past the end. The padding is zeroed.
constexpr size_t pcm20Bytes(size_t count) { return (count * 20 + 7) / 8 + 4; }

// Read sample `i`: four bytes at its byte offset, little-endian and
// unaligned, of which the sample is the twenty bits at shift (i&1)*4.
inline int32_t pcm20At(const Pcm20* data, size_t i) {
  const size_t o = (i * 5) >> 1;
  const uint32_t s = static_cast<uint32_t>((i & 1) * 4);
  uint32_t raw = 0;
  std::memcpy(&raw, data + o, 4);
  const uint32_t v = (raw >> s) & 0xFFFFFu;
  return static_cast<int32_t>((v ^ 0x80000u) - 0x80000u);
}

// Write sample `i`: the inverse, a read-modify-write of the three bytes the
// sample touches. The bits of the neighbours in those bytes are kept.
inline void pcm20Put(Pcm20* data, size_t i, int32_t value) {
  const size_t o = (i * 5) >> 1;
  const uint32_t s = static_cast<uint32_t>((i & 1) * 4);
  uint32_t raw = 0;
  std::memcpy(&raw, data + o, 4);
  const uint32_t v = static_cast<uint32_t>(value) & 0xFFFFFu;
  const uint32_t merged = (raw & ~(0xFFFFFu << s)) | (v << s);
  data[o + 0].byte = static_cast<unsigned char>(merged & 0xFF);
  data[o + 1].byte = static_cast<unsigned char>((merged >> 8) & 0xFF);
  data[o + 2].byte = static_cast<unsigned char>((merged >> 16) & 0xFF);
}

// Where the rest of a sample lives when only its head is resident.
//
// The engine never opens a file. It is handed a reader and calls it from a
// BACKGROUND thread, well ahead of where the voice is playing, so the audio
// thread only ever touches memory. Per ADR-004 there is still one voice path:
// preloaded and streaming differ only in how the frames got there.
struct SampleTail {
  // Read `numFrames` starting at `startFrame` of the whole file into `dest`,
  // interleaved, `channels` per frame. Returns how many frames it managed.
  // Called on a background thread; may block on a disk.
  std::function<int64_t(int64_t startFrame, int numFrames, float* dest,
                        int channels)>
      read;
  int64_t totalFrames = 0; // the whole file, not just what is resident
};

// Resident audio for one attack or release sample. Interleaved, frame-major,
// which keeps a stereo voice's two channels on the same cache line.
//
// Exactly one of `frames` and `pcm16` is populated. Reading goes through
// sample(), which returns the true value either way; the voice engine's inner
// loop bypasses it and folds `pcmScale` into the voice gain instead, which is
// exact because interpolation is linear in its inputs.
// A pipe layer's high shelf (#815), the cookbook's biquad as the voices run
// it: b0, b1, b2, a1, a2 for `sampleRate`. Used to filter a sample at load.
void layerShelfFigures(double sampleRate, double kHz, double widthPct, double db, float out[5]);

struct alignas(64) SampleBuffer {
  // What a voice asks of it in every block comes first, in two cache lines: a
  // full organ sounds from thousands of these, and each line is a wait for
  // memory (VoiceEngine::prefetchSample).
  int64_t numFrames = 0;
  int numChannels = 1;
  // What an int16 count is worth as a float. Carries both the 1/32767 and the
  // per-file peak, so a sample that peaked at -20 dBFS still uses every bit.
  float pcmScale = 1.0f;
  // The rest of the file, when only the head is resident. Null means what is
  // here is all there is, which is what every preloaded sample looks like.
  std::shared_ptr<const SampleTail> tail;
  // The resident frames held split Rice coded (#447), in place of pcm16 or
  // pcm24: the same counts, at the same pcmScale, a third of the bytes. A
  // voice reads them through its windows (DecodedWindow.h). Null for a
  // sample held as plain counts.
  std::shared_ptr<const SplitRiceStream> coded;
  double sampleRate = 48000.0;
  // The tuning resampled into the frames at load (BakeResampler.h): they
  // sound this many times higher than the file did, a frame for a frame. A
  // voice divides the ratio it wants by it, and one that wants exactly this
  // plays its frames with no interpolation. 1 for a sample held as recorded.
  double bakedRatio = 1.0;
  // The frames themselves, in one of these: the second line, but for the last.
  std::vector<int16_t, SampleMemory<int16_t>> pcm16;  // Int16 storage
  std::vector<Pcm24, SampleMemory<Pcm24>> pcm24;    // Int24 storage
  std::vector<Pcm20, SampleMemory<Pcm20>> pcm20;    // Int20 storage: packed, two and a half bytes a sample
  std::vector<float, SampleMemory<float>> frames;   // Float32 storage
  // The loop's fade written into the frames at load, this many frames before
  // the loop's end: each is the blend of itself and the frame a loop earlier
  // that a voice makes while it plays. A voice on the buffer's own loop then
  // wraps with no fade to render. 0 for a loop left as recorded.
  int64_t loopFadeBaked = 0;
  // The pipe's own voicing shelf and harmonic level, filtered into the frames
  // at load: a voice on this buffer runs neither, only the player's shelves.
  bool shelfBaked = false;
  // Whether the frames are in memory. A sample on its way in while the organ
  // can already be played says all of the above and has no frames yet: they
  // are put in place first, and this is set after (SampleLibrary::Fill).
  struct Arrival {
    std::atomic<bool> here{true};
    std::atomic<int64_t> bytes{0};   // what its frames will take
    std::atomic<bool> coded{false};  // and whether they are coded
    Arrival() = default;
    Arrival(const Arrival& o) { *this = o; }
    Arrival& operator=(const Arrival& o) {
      bytes.store(o.bytes.load(std::memory_order_relaxed), std::memory_order_relaxed);
      coded.store(o.coded.load(std::memory_order_relaxed), std::memory_order_relaxed);
      here.store(o.here.load(std::memory_order_acquire), std::memory_order_release);
      return *this;
    }
  };
  Arrival arrival;
  bool here() const { return arrival.here.load(std::memory_order_acquire); }
  uint32_t coming = 0;  // its place among the samples on their way in
  // releaseHoldsNothing as the file's header answers it, asked while the
  // sample may be on its way in; -1 when read whole.
  int emptyRelease = -1;
  // Where the release begins inside THIS file, in frames; -1 when the file
  // holds no such marker. Some sets ship one recording per pipe holding the
  // attack, the sustain loop AND the release, and mark the release with a cue
  // point: the organ definition then names the same sample for both, and the
  // release is that file played from the marker rather than from its start.
  int64_t releaseCue = -1;
  // What the FILE says it sounds at: the smpl chunk's MIDIUnityNote plus its
  // MIDIPitchFraction, as a fractional concert-pitch MIDI note. Negative when
  // the file declares none. Sets whose organ definition says "the pitch is in
  // the sample" carry it nowhere else, and for a mixture -- where one
  // recording serves several pipes -- it is the only thing that puts the
  // upper pipes on the right note.
  double fileMidiNote = -1.0;
  // Loop points in frames; -1 disables looping (percussive ranks, releases).
  int64_t loopStart = -1;
  int64_t loopEnd = -1;
  // Every loop of the file a voice may play, the one above among them, when
  // the file holds more than one (#824). A held voice picks one of these at
  // random at each wrap, as GrandOrgue does. Empty for a file with one loop.
  struct LoopSpan {
    int64_t start;
    int64_t end;
  };
  std::vector<LoopSpan> allLoops;

  // Where the streamed remainder lives, and the two rates needed to read it
  // back. Only meaningful when `tail` is set. Held as data rather than only
  // inside the reader's closure so a cache can rebuild the tail later without
  // opening the file now.
  std::string tailPath;
  double tailSrcRate = 0.0;
  double tailDstRate = 0.0;

  // For a release: what the match with its attack needs of it, once known.
  mutable KnownStart releaseStart;
  // Length of the WHOLE file. Equal to numFrames when nothing is streamed.
  int64_t totalFrames() const {
    return tail ? tail->totalFrames : numFrames;
  }
  bool streams() const { return tail != nullptr && tail->totalFrames > numFrames; }

  // True when the audio is held as integer counts and pcmScale means
  // something. Which integer width is a separate question, asked below.
  // A coded sample is read as 16-bit counts up to sixteen bits and as 24-bit
  // counts above, the storage it was coded from.
  bool compact() const {
    return !pcm16.empty() || !pcm24.empty() || !pcm20.empty() || coded != nullptr;
  }
  bool wide() const { return !pcm24.empty() || (coded != nullptr && coded->bitDepth > 16); }
  // True when the samples are packed twenty bits: neither a plain integer
  // count nor a 24-bit one, so the engine asks for it on its own.
  bool packed20() const { return !pcm20.empty(); }
  // What one sample of one channel costs, resident. Asking compact() alone
  // cannot answer this any more: it is true of both integer widths. Twenty
  // bits is two and a half bytes, so the answer is not a whole number.
  double bytesPerSampleExact() const {
    if (!here())
      return numFrames > 0 && numChannels > 0
                 ? static_cast<double>(arrival.bytes.load(std::memory_order_relaxed)) /
                       static_cast<double>(numFrames * numChannels)
                 : 0.0;
    if (coded != nullptr)
      return numFrames > 0 && numChannels > 0
                 ? static_cast<double>(coded->bytes()) /
                       static_cast<double>(numFrames * numChannels)
                 : 0.0;
    if (packed20()) return 2.5;
    return wide() ? 3.0 : compact() ? 2.0 : 4.0;
  }
  int64_t residentBytes() const {
    if (!here()) return arrival.bytes.load(std::memory_order_relaxed);
    return static_cast<int64_t>(frames.size() * sizeof(float) +
                                pcm16.size() * sizeof(int16_t) +
                                pcm24.size() * sizeof(Pcm24) +
                                pcm20.size() * sizeof(Pcm20) +
                                (coded != nullptr ? coded->bytes() : 0));
  }

  bool loops() const {
    return loopStart >= 0 && loopEnd > loopStart && loopEnd <= numFrames;
  }
  // As a release read from its file's marker: nothing to play when the file
  // has no marker and its loop runs to its last frame (a GrandOrgue attack
  // file offered as its own release). A file with no loop at all is a
  // recorded release and holds all of it: Sonus Paradisi's separate release
  // files are that, and 0.7.6 left all 3847 of Friesach's out (#218).
  bool releaseHoldsNothing() const {
    if (emptyRelease >= 0) return emptyRelease != 0;
    return releaseCue <= 0 && loopEnd > 0 && loopEnd >= totalFrames();
  }
  // A coded sample decodes the frame here, which allocates: off the audio
  // thread only. The engine reads a coded sample through its windows.
  float sample(int64_t frame, int channel) const {
    if (frame < 0 || frame >= numFrames) return 0.0f;
    const int ch = channel < numChannels ? channel : numChannels - 1;
    if (coded != nullptr) {
      int32_t v[kSplitRiceMaxChannels] = {};
      if (!decodeSplitRiceFrames(*coded, static_cast<uint64_t>(frame), 1, v)) return 0.0f;
      return static_cast<float>(v[ch]) * pcmScale;
    }
    const auto i = static_cast<size_t>(frame * numChannels + ch);
    if (!pcm20.empty()) return static_cast<float>(pcm20At(pcm20.data(), i)) * pcmScale;
    if (!pcm24.empty()) return static_cast<float>(pcm24[i]) * pcmScale;
    if (!pcm16.empty()) return static_cast<float>(pcm16[i]) * pcmScale;
    return frames[i];
  }
};

// The buffer's 16-bit or 24-bit counts, coded split Rice in their place
// (#447). The counts play back the same to the bit. False, and the buffer
// left as it was, for any other storage or when the coding fails. Light
// packs the blocks for less work at decode. A lossy level (#1477) rounds
// away the bits under each block's noise floor first, the same shift on both
// sides of every loop's seam; None codes the counts as they are.
//
// `room` is the memory it works in, kept by who codes many samples in a row;
// the plain counts the buffer had stay in it for the next. `ready`: `values` has
// this sample's counts already, at 24 bits, and the buffer none.
struct CodeRoom {
  std::vector<int32_t> values;
  bool ready = false;
  SampleBytes coded;
  decltype(SampleBuffer::pcm24) counts;
};
bool codeSampleBuffer(SampleBuffer& buf, SplitRiceLevel level = SplitRiceLevel::Medium,
                      LossyLevel lossy = LossyLevel::None, CodeRoom* room = nullptr);

// The way back: the counts plain again, at 16 or 24 bits as they were coded.
// False, and the buffer left as it was, when it is not coded or does not
// decode.
bool uncodeSampleBuffer(SampleBuffer& buf);

// A 16-bit recording held at 24 bits, moved to 16-bit counts: every value
// has eight zero bits under it, so the counts shift down by eight and the
// scale takes the factor back. A power of two scales a float exactly, so what
// plays is the same to the bit, in two thirds of the memory (#676). False,
// and the buffer left as it was, for anything else.
bool narrowSampleBuffer(SampleBuffer& buf);

// How the engine gets at audio. Returns nullptr when a sample is not resident
// (still streaming in, or missing on disk) — the voice then stays silent
// rather than the engine blocking or faulting.
using SampleProvider = std::function<const SampleBuffer*(Id sampleId)>;

// Whether a sample the provider has none of yet is on its way in, with the
// organ already playable.
using SampleArriving = std::function<bool(Id sampleId)>;

// What a continuous control reads now: a layer can choose its release by one,
// and only the engine knows which layers a note reached.
using ControlReader = std::function<int(Id controlId)>;

enum class VoicePhase { Idle, Attack, Loop, Release };

struct Voice {
  VoicePhase phase = VoicePhase::Idle;
  const SampleBuffer* buffer = nullptr;

  Id pipeId = 0;
  Id sampleId = 0;
  uint64_t noteId = 0;   // groups the voices started by one key press

  double cursor = 0.0;   // fractional read position, frames
  double ratio = 1.0;    // playback speed: temperament * sample-rate conversion
  float gain = 1.0f;
  float releaseGain = 1.0f; // envelope during release crossfade
  // The release sample's own level, as GrandOrgue sets it at a note-off: lower
  // for a key let go during the attack, and falling to silence for a staccato
  // note: in a line through each block. 1 and no fall unless switched on.
  float releaseLevel = 1.0f;
  float releaseLevelStep = 0.0f;  // fall per frame
  // The longest release its rank allows, in milliseconds; 0 is any (#1784).
  int releaseTailMs = 0;
  // True once note-off has swapped in a real release sample. The 120 ms fade
  // below then does not apply: it exists to fade the attack itself when the
  // rank ships no release, and applying it to a real tail murders seconds of
  // room in a tenth of a second. A real tail plays to its end instead.
  bool releaseIsSample = false;
  // Attack->release overlap crossfade, GrandOrgue's way: note-off does not
  // cut the attack but keeps it sounding while fading out over the release's
  // own authored crossfade length, and the tail fades in from the matched
  // level over the same window. Without the overlap a tail recorded louder
  // than the sustain loop it follows steps up audibly at the swap.
  // The old attack stays readable because it lives inside its sustain loop,
  // which the preload head always covers — these reads never touch the
  // streaming ring, so one voice and one ring are enough.
  const SampleBuffer* xfadeBuf = nullptr;
  int relXfadeLeft = 0;

  // Which ENCLOSURE this voice sits behind. One bus per enclosure plus one for
  // unenclosed pipework, so the shades act only on what they actually cover.
  int busIndex = 0;
  // Which MIXER bus it speaks through — an independent axis. A rank in the
  // Swell is enclosed by the Swell shades whichever output pair the player
  // sends it to, so these two cannot share a field.
  int mixBus = 0;
  // Which windchest this pipe stands on, as an index into the engine's wind
  // table. -1 means the organ models no wind for it, and then nothing is
  // applied. The wind moves every block, so it cannot be baked into `gain`
  // and `ratio` at note-on the way the temperament is.
  // Frames of the next rendered block to leave before the voice begins; see
  // VoiceStart::startOffset.
  int delayFrames = 0;
  int windIndex = -1;
  // The wind this pipe last spoke with. Once its valve closes the chest no
  // longer reaches it -- what sounds is the release and the room -- so a
  // releasing voice keeps this instead of following the pressure as it
  // recovers, which slid every tail in pitch the moment a chord let go.
  float heldWindAmp = 1.0f;
  double heldWindPitch = 1.0;
  // The level its enclosure's shades let through when it last spoke. A tail
  // is the room's: the shades opening after the key is up do not make it
  // louder, so a releasing voice is scaled back to this level (a report on
  // the 0.10.0 release: a closed swell opened over a released chord swelled
  // the tail). 0 while the engine has no levels.
  float heldEnclosureLevel = 0.0f;
  // How much of the chest's movement reaches this pipe (#821): a factor on
  // the level's deviation from unity and on the pitch's in cents. 1 is all of
  // it, and then nothing is computed at all.
  float windAmpDepth = 1.0f;
  double windPitchDepth = 1.0;
  // Which tremulant reaches this pipe, as an index into the engine's table,
  // and how far it moves THIS pipe. Hauptwerk states the depth per pipe: a
  // tremulant belongs to a chest, and the stops on it wobble by different
  // amounts.
  int tremIndex = -1;
  // Which wind sway moves this pipe's pitch, as an index into the table
  // setSwayRatios() hands over; -1 for none.
  int swayIndex = -1;
  // Which rank's live level reaches this pipe, as an index into the table
  // setLiveGains() hands over; -1 for none (a noise). See LiveLevels.
  int rankIndex = -1;
  // Which of the organ's layer levels reaches this pipe, as an index into the
  // table setLayerLevels() hands over; -1 for a layer that names none.
  int levelIndex = -1;
  // Which of the organ's pitch controls moves this pipe while it sounds
  // (PitchLvl_IncrementingContinuousControlID), as an index into the table
  // setPitchControls() hands over; -1 for a layer that names none. The pipe
  // started with the control at pitchFrom. Each step away from it moves the
  // pitch by pitchPerUnit of the pitch it started at, never below pitchFloor:
  // the same arithmetic as detunedTargetHz(), carried on from the start.
  int pitchIndex = -1;
  // The voicing's level for this pipe, and the level it is moving to after
  // a change to the voicing (retargetVoicing).
  float voicingGain = 1.0f;
  float voicingTarget = 1.0f;
  // The level the last block ended on: the wind, the live faders, the layer
  // level and the voicing together. The next block ramps from it. -1 before
  // the voice's first block, which starts at its own level.
  float blockLevel = -1.0f;
  // The same level behind the shades of its enclosure, as it is heard.
  float heardLevel = -1.0f;
  // The attack's emphasis: a level that starts at 1 + attackBoost and falls
  // in a straight line to 1 over attackTotal frames, attackLeft of them to
  // go. 0 left is no emphasis, and then nothing is done for it.
  int attackLeft = 0;

  // Loop crossfade. The loop's last `loopFade` frames fade into the frames one
  // loop earlier, which lead up to the loop's start: the wrap lands where the
  // fade has arrived, so the two ends need not match, and nothing past the
  // loop's end is read, which many files do not have. GrandOrgue fades the
  // same frames into a tail buffer at load time. Here the blend is worked out
  // as the voice plays, because the length comes from the ODF layer and one
  // sample file may be shared by layers that specify different lengths.
  int64_t loopFade = 0;  // in the file's frames; 0 wraps hard

  // Loop actually in force for this voice. Normally copied from the backing
  // store (the file's smpl chunk), but a PipeLayer may override it: the same
  // sample can be shared by layers that loop it differently, so the loop
  // cannot live only on the shared buffer.
  int64_t loopStart = -1;
  int64_t loopEnd = -1;
  // The sample speaks with no loop and has no release to go to: it is the
  // sound of a strike, as a bell's is. The last key, stop or coupler to let
  // go of it leaves it to finish its recording, and the next strike sounds
  // it again. Only Panic cuts it short (releaseAll()).
  bool percussive = false;
  // Frames in a row this release has been heard below the engine's cutoff.
  int quietFrames = 0;
  // Frames the release cutoff leaves this tail unread: one heard far above
  // the cutoff cannot fall under it within a few blocks, and the read of its
  // level costs a cache miss a point.
  int loudFrames = 0;
  // A coded sample's windows: which of the voice's two reads `buffer`. The
  // other holds the attack a release fades from, or the frames past a loop's
  // end that its crossfade reads.
  uint8_t window = 0;
  // A release from or to a coded sample starts in phase where the voice is
  // rendered, where its blocks are decoded: the pipe's period, in release
  // frames, is kept until then.
  bool alignPending = false;
  // The layer's voicing shelf is on this voice (#815); its figures and state
  // are kept beside the voices, read only while this is set.
  bool shelf = false;
  // What the voice's first render still has to do (kPendingStart,
  // kPendingRelease): the setup of its start and of its release, run on the
  // thread that renders it (VoiceEngine::setLazyStarts).
  // The layer chooses its release by a control (releaseSelectControlId).
  bool releaseAsksControl = false;
  static constexpr uint8_t kPendingStart = 1;
  static constexpr uint8_t kPendingRelease = 2;
  uint8_t pending = 0;
  // Tails ahead of time (setTailsAhead). `rests`: the level heard stood still
  // in the last block. `ahead`: this tail goes into its bus's stretch.
  // `fromRest`: it comes out of there under a tremulant that has started
  // since, and swings from rest.
  bool rests = false;
  bool ahead = false;
  bool fromRest = false;
  // The wind's tilt on this pipe's upper harmonics last block, and its
  // low-pass state per channel (#1322).
  float windTiltWas = 0.0f;

  // Above: what every voice reads every block, packed into its first cache
  // lines, which renderList fetches ahead. Pipe drift's switch comes right
  // after them. Below: what only a note-off, a steal, a tremulant, a pitch
  // control, a loop's wrap or the meters read. A field moved down here costs
  // nothing; one read every block that lives down here costs a cache miss a
  // voice a block.
  // Pipe drift: this pipe's own slow wander in pitch while it sounds, up to
  // driftCents either way, stepped once a block; off unless asked for.
  RandomWalkState driftWalk;
  double driftCents = 0.0;
  // The other key presses holding this pipe open. A pipe that two keys reach
  // at once sounds once, as on an organ: the second key joins the voice the
  // first one started, and the pipe closes when the last of them lets go.
  // When noteId's key lets go first, the voice passes to one of these.
  static constexpr int kMaxHolders = 7;
  uint64_t holders[kMaxHolders] = {};
  int holderCount = 0;
  int attackId = 0;      // which attack played, for release pairing
  int attackIndex = 0;
  int attackVelocity = 64;
  double xfadeOldCursor = 0.0;
  // The attack's speed relative to the release's, while it fades out under
  // it: the release plays at its own recorded pitch, the attack at its own.
  double xfadeRatioScale = 1.0;
  int64_t xfadeOldLoopStart = -1, xfadeOldLoopEnd = -1;
  int64_t xfadeOldLoopFade = 0;
  int relXfadeLength = 0;
  uint8_t relXfadeCurve = 0;  // ReleaseCurve, chosen at the note-off
  uint64_t startedAtBlock = 0; // for stealing (oldest first)
  // The block its note-off came in. Releasing voices are stolen by this, the
  // longest decayed first: by startedAtBlock, a pedal note held through a
  // whole passage became the first one taken the moment it was let go, and
  // its release was cut on every note-off while the pool was full (#320).
  uint64_t releasedAtBlock = 0;
  // The frame the key went down, for how long it was held at the release:
  // the release a set recorded after a short note is not the one it recorded
  // after a held one.
  int64_t startedAtFrame = 0;
  const PipeLayer* layer = nullptr;
  float tremAmpDepth = 0.0f;   // linear gain swing, already out of decibels
  double tremPitchDepth = 0.0; // semitones
  // The slow drift of this pipe's share of the tremulant (#806), stepped
  // once a block; off for every pipe whose set states none.
  RandomWalkState tremWalk;
  int pitchFrom = 0;
  double pitchPerUnit = 0.0;
  double pitchFloor = 0.0;
  float attackBoost = 0.0f;
  int attackTotal = 0;
  // The fade the layer asks for, before a loop shortens it: a voice that
  // moves to another loop works its fade out again from this.
  int64_t loopFadeWanted = 0;
  // The file's loops a held voice picks from at each wrap (#824), and the
  // state of its own random sequence. Null when the voice keeps one loop.
  const SampleBuffer::LoopSpan* loopSet = nullptr;
  uint32_t loopSetSize = 0;
  uint32_t loopRandom = 0;
  double alignPeriod = 0.0;
  // The pitch the pipe sounds, for its harmonic level (#809); 0 when its
  // layer adjusts none.
  double harmonicHz = 0.0;
  // The layer's harmonics knob (#1626), as an index into the table
  // setHarmonicControls() hands over, -1 for none; the value its shelf was
  // last worked out for, and the knob's own starting value (no change).
  int harmonicIndex = -1;
  int harmonicNow = 0;
  int harmonicCentre = 0;
  // The wind brightness for this pipe against the template's.
  float windTiltScale = 1.0f;
  // The player's shelves for this one pipe (#1188), a bass shelf at 200 Hz and
  // a treble shelf at 3 kHz, as a rank's are. 0 dB is no shelf.
  float pipeBassDb = 0.0f;
  float pipeBrightDb = 0.0f;
  float windTiltLp[2] = {0.0f, 0.0f};

  bool active() const { return phase != VoicePhase::Idle; }
  bool loops() const {
    return loopStart >= 0 && loopEnd > loopStart && buffer != nullptr &&
           loopEnd <= buffer->numFrames;
  }
  // Where a straight run stops: short of the loop's seam, by the frames a run
  // reads past its last position, and of its fade.
  int64_t loopRunEnd(int64_t seam) const { return loopEnd - std::max<int64_t>(seam, loopFade); }
};
// The fields every block reads stay in the four lines renderList fetches.
static_assert(offsetof(Voice, driftWalk) < 256, "the hot fields of Voice fit four cache lines");

// One key press asking for one pipe to speak.
struct VoiceStart {
  const Pipe* pipe = nullptr;
  const PipeLayer* layer = nullptr;
  int attackIndex = 0;
  int attackId = 0;
  int velocity = 64;
  double ratio = 1.0; // from the temperament solver
  float gain = 1.0f;
  // ODF-declared loop, overriding whatever the audio file carries.
  // -1 (the default) means "use the file's own loop".
  int64_t loopStartOverride = -1;
  int64_t loopEndOverride = -1;
  // Crossfade length at the loop's end, in milliseconds of the file. 0 = hard
  // wrap.
  double loopCrossfadeMs = 0.0;
  // See Voice::releaseTailMs.
  int releaseTailMs = 0;
  // Windchest index, and the air it draws from the chest while it speaks, in
  // kilograms per second: the engine knows which pipes sound, the wind model
  // what that costs.
  int windIndex = -1;
  float windFlowKgPerSec = 0.0f;
  // This pipe's share of the wind's movement; see Voice::windAmpDepth.
  float windAmpDepth = 1.0f;
  double windPitchDepth = 1.0;
  // Tremulant index and this pipe's own depths; see Voice::tremIndex.
  int tremIndex = -1;
  float tremAmpDepth = 0.0f;
  double tremPitchDepth = 0.0;
  // The pipe's drift of its tremulant depth (#806), and the seed this voice
  // starts it from.
  RandomWalk tremDepthRandom;
  uint64_t tremRandomSeed = 0;
  // The pipe's drift of its air draw (#807), and the seed this voice starts
  // it from.
  RandomWalk windFlowRandom;
  uint64_t windRandomSeed = 0;
  // How many frames into the next rendered block the voice begins: the place
  // of its note-on in that block, when the note came with one.
  int startOffset = 0;
  // Force a one-shot: ignore the file's own loop as well as any override.
  // A noise and a release must not sustain, and "-1 means use the file's loop"
  // cannot express that. A pipe whose sample file has no loop of its own is a
  // one-shot without this; see Voice::percussive.
  bool oneShot = false;
  // A pipe has one valve. Set, a key press that reaches a pipe already
  // speaking this layer holds it open with the key that opened it, and
  // starts nothing; the pipe closes when the last key holding it lets go.
  // The organ's pipes are started this way; a one-shot always starts anew.
  bool joinSpeaking = false;
  int busIndex = 0;  // enclosure
  int mixBus = 0;    // mixer output
  int swayIndex = -1;  // wind sway; see Voice::swayIndex
  // Pipe drift's depth in cents (0: none) and the seed its wander starts
  // from; see Voice::driftWalk.
  double driftCents = 0.0;
  uint64_t driftSeed = 0;
  int rankIndex = -1;  // live level; see Voice::rankIndex
  int levelIndex = -1;  // the layer's level; see Voice::levelIndex
  // The layer's pitch control; see Voice::pitchIndex.
  int pitchIndex = -1;
  int pitchFrom = 0;
  double pitchPerUnit = 0.0;
  double pitchFloor = 0.0;
  // The layer's harmonics knob; see Voice::harmonicIndex.
  int harmonicIndex = -1;
  int harmonicFrom = 0;
  int harmonicCentre = 0;
  float voicingGain = 1.0f;  // the voicing's level; see Voice::voicingGain
  // The pipe's own shelves; see Voice::pipeBassDb.
  float pipeBassDb = 0.0f;
  float pipeBrightDb = 0.0f;
  // The attack's emphasis; see Voice::attackBoost. 0 frames is none.
  float attackBoost = 0.0f;
  int attackFrames = 0;
};

struct EngineStats {
  // Samples sounding, as Hauptwerk counts polyphony: a voice crossfading into
  // its release counts twice.
  int activeVoices = 0;
  int stolenVoices = 0;    // cumulative; a rising count means under-provisioned
  int startsDropped = 0;   // note-ons that found no voice at all
  int samplesMissing = 0;  // starts whose audio was not resident
};

class VoiceEngine {
public:
  ~VoiceEngine();
  // Fixed pool. maxVoices is the ceiling the perf budget is written against;
  // maxBlockFrames sizes the worker scratch buffers, so a host that later
  // hands us a bigger block falls back to inline rendering rather than
  // overrunning them.
  void prepare(double sampleRate, int maxVoices, int numChannels,
               int maxBlockFrames = 2048);
  void setSampleProvider(SampleProvider provider) { provider_ = std::move(provider); }
  void setControlReader(ControlReader reader) { controlReader_ = std::move(reader); }
  void reset();
  // Forgets the blocks asked to be decoded ahead, before samples are freed.
  // Any thread but the audio's.
  void dropWants() { blockCache_.dropWants(); }
  // The engine at rest: the render workers and the streaming thread stopped
  // and joined, every voice silent. For a device that is about to change, so
  // nothing is half way through a block when prepare() rebuilds the pools
  // (#267); prepare() starts both again.
  void quiesce();

  // Start one voice. Returns its index, or -1 when nothing could be started
  // (no free voice and nothing stealable, or the audio is not resident).
  // With VoiceStart::joinSpeaking, a pipe already speaking this layer is not
  // started again: the key press joins that voice, and its index is returned.
  // A pipe whose sample is on its way in returns kAwaited, no voice's index:
  // it starts by itself in the block after the sample arrives, unless its
  // key is let go first.
  int startVoice(const VoiceStart& start, uint64_t noteId);
  // A chord's pipes started, or let go, together: a full registration moves
  // two thousand of them in one block, and what each one reads and writes of
  // its own is shared out among the render threads (runTasks). The audio
  // thread keeps what they share -- the slots, the lists of held and speaking
  // pipes, the order of the tails -- in the order the pipes come, so the
  // voices stand in the same slots, and sound the same to the bit, as with
  // startVoice() and noteOffPipe() called for one pipe after another.
  //
  // Whether it can be done now: not with a release sounding as a voice of its
  // own.
  bool chordsTogether() const;
  // Any thread, while no voice starts: the sample this layer starts with, or
  // null when startVoice() has to see to it -- a sample not in memory, a pipe
  // that speaks already.
  const SampleBuffer* chordSample(Id pipeId, const PipeLayer& layer, int attackIndex) const;
  // Audio thread: the slot of the next of them, or that startVoice() goes on
  // once those that have one are written. kReadsVoices: the pool is full, and
  // only the voices themselves say which to take, for every one from here on.
  // kJoins: the pipe has just started for another rank, which it holds too.
  static constexpr int kReadsVoices = -2, kJoins = -3;
  int takeStart(Id pipeId, const PipeLayer& layer, uint64_t noteId, int bus, int mixBus);
  // What takeStart() leaves for after it: the pipe's place among the held
  // ones. One thread for all of a chord, in the pipes' order, while the
  // others write the voices.
  void chainStart(Id pipeId, int slot);
  // Any thread, each slot on one: the start is made in place, then the voice.
  VoiceStart& chordStart(int slot) { return pendingStart_[static_cast<size_t>(slot)].start; }
  void writeChordStart(int slot, const SampleBuffer& buf, uint64_t noteId) {
    const auto s = static_cast<size_t>(slot);
    writeStart(s, pendingStart_[s].start, buf, noteId, false);
  }
  // Any thread, each pipe on one: the pipe's held voices go into their
  // releases. Their slots, for takeRelease(), and how many; one that only
  // stood in the list still comes as its complement. -1, and nothing done,
  // when noteOffPipe() has to see to it.
  int writeChordRelease(uint64_t noteId, Id pipeId, const NoteRelease& release, int32_t* slots, int room);
  // Then the lists follow, in the pipes' order: one thread for each of them,
  // or the audio thread for all.
  static constexpr int kReleaseLists = 4;
  void takeRelease(Id pipeId, const int32_t* slots, int count, int list);
  static constexpr int kAwaited = 1 << 30;
  void setSampleArriving(SampleArriving arriving) { arriving_ = std::move(arriving); }
  // For a render faster than real time (setWaitForStreams), with samples left
  // on the disk: reads one at once, on the audio thread. True when it is in
  // memory then, and the pipe starts in its place.
  using SampleBringer = std::function<bool(Id)>;
  void setSampleBringer(SampleBringer bring) { bring_ = std::move(bring); }
  // The samples whose frames a voice reads. Audio thread, between two events.
  void samplesRead(std::unordered_set<const SampleBuffer*>& out) const;
  // On while samples are on their way in; any thread. Off, a start asks
  // nothing more than it always did.
  void setFilling(bool on) { filling_.store(on, std::memory_order_relaxed); }
  int awaitedCount() const { return static_cast<int>(awaited_.size()); }

  // The vector unit the straight runs use, found when the engine is prepared
  // (see SimdRun.h). Off renders every frame on the per-frame path, which is
  // what a comparison or a suspicion of the vector code wants.
  // Off unless asked for: the vector path is new, and the player turns it on
  // (Settings, "Faster audio engine") until it has proved itself.
  // A release tail ends once it has stayed below this output level -- a
  // linear amplitude, 0 for never -- for a twentieth of a second. A tail
  // only fades, so one that is that far down stays there; and a passage on
  // every stop leaves hundreds of them sounding at once, each costing what a
  // note costs. Read at each block from sixteen of the frames the voice is
  // about to play.
  void setReleaseCutoff(float level) { releaseCutoff_.store(level > 0.0f ? level : 0.0f, std::memory_order_relaxed); }
  // The crossfade from the held sound into its release (#1411): at least
  // `minMs` whatever the organ gives, and its curve. 0 and Linear: as the
  // organ has it.
  enum class ReleaseCurve : uint8_t { Linear, EqualPower, Exponential };
  void setReleaseCrossfade(float minMs, ReleaseCurve curve) {
    releaseXfadeMinMs_.store(minMs > 0.0f ? minMs : 0.0f, std::memory_order_relaxed);
    releaseCurve_.store(curve, std::memory_order_relaxed);
  }
  // The release's gain coming in and the held sound's going out, `t` from 0
  // to 1 across the crossfade.
  static void releaseXfadeGains(uint8_t curve, float t, float& in, float& out) {
    switch (static_cast<ReleaseCurve>(curve)) {
      case ReleaseCurve::EqualPower:
        in = std::sin(t * 1.5707963f);
        out = std::cos(t * 1.5707963f);
        return;
      case ReleaseCurve::Exponential: {
        // The held sound dies away as a pipe's sound does, 43 dB down by the
        // end; the release takes what it leaves.
        constexpr float kEnd = 0.006737947f;  // e^-5
        out = (std::exp(-5.0f * t) - kEnd) / (1.0f - kEnd);
        in = 1.0f - out;
        return;
      }
      case ReleaseCurve::Linear:
      default:
        in = t;
        out = 1.0f - t;
        return;
    }
  }

  // The crossfade's gains for `n` frames, the first `left` frames before its
  // end, as releaseXfadeGains frame by frame: the curve chosen once for the
  // run, and the linear ramp, the usual one, in a loop the compiler puts in
  // vector registers.
  static void releaseXfadeRamp(uint8_t curve, int left, float length, int n, float* in, float* out) {
    switch (static_cast<ReleaseCurve>(curve)) {
      case ReleaseCurve::EqualPower: releaseXfadeRampOf<ReleaseCurve::EqualPower>(left, length, n, in, out); return;
      case ReleaseCurve::Exponential: releaseXfadeRampOf<ReleaseCurve::Exponential>(left, length, n, in, out); return;
      case ReleaseCurve::Linear:
      default: releaseXfadeRampOf<ReleaseCurve::Linear>(left, length, n, in, out); return;
    }
  }
  template <ReleaseCurve Curve>
  static void releaseXfadeRampOf(int left, float length, int n, float* in, float* out) {
    for (int k = 0; k < n; ++k)
      releaseXfadeGains(static_cast<uint8_t>(Curve), 1.0f - static_cast<float>(left - k) / length, in[k], out[k]);
  }

  void setSimd(bool on) {
    simdWanted_ = on;
    isa_ = on ? simd::detect() : simd::Isa::None;
  }
  // A particular unit, for the equivalence test: it must be one this
  // machine can run (simd::available()).
  void setSimdIsa(simd::Isa isa) {
    simdWanted_ = isa != simd::Isa::None;
    isa_ = isa;
  }
  simd::Isa simd() const { return isa_; }
  // Whether the per-frame path reads a streamed voice's ring a run of frames
  // at a time (the default) or one sample at a time, for the equivalence test.
  void setRingRunReads(bool on) { ringRunReads_ = on; }
  // Whether a voice that reads between the sample's frames -- under a
  // tremulant, at another pitch or rate than the recorded one -- makes each
  // from eight of them rather than four (simd::Taps). A bright pipe keeps its
  // sound to 14 kHz that way. A voice at the recorded pitch plays its frames
  // as they are, either way.
  void setEightTaps(bool on) { eightTaps_.store(on, std::memory_order_relaxed); }
  bool eightTaps() const { return eightTaps_.load(std::memory_order_relaxed); }
  // Voice-frames rendered by the vector code since prepare(). Counted once
  // per run, not per frame, so it costs nothing to keep.
  uint64_t simdFrames() const { return simdFrames_.load(std::memory_order_relaxed); }

  // Move every voice of this key press into release. `strike` carries the
  // key-off context the release matrix selects on.
  void noteOff(uint64_t noteId, const NoteRelease& release);
  // Every voice still sounding goes into its release, whatever note it
  // belongs to: Panic's last word, for a voice whose note-off was lost and
  // that no key the program knows of is holding (#276). A note for which
  // `keep(noteId)` is true sounds on: one a drawn switch holds, such as a
  // motor noise, which would otherwise stay silent until the switch moved.
  template <class Keep>
  void releaseAll(Keep keep) {
    for (size_t i = 0; i < awaited_.size();)
      if (keep(awaited_[i].noteId)) ++i;
      else dropAwaited(i);
    // A pipe whose release is independent and that no kept key holds lets go
    // in silence: Panic sounds no key noises.
    for (size_t e = 0; e < heldReleaseCount_;) {
      HeldRelease& h = heldReleases_[e];
      for (int n = 0; n < h.noteCount;)
        if (keep(h.notes[n])) ++n;
        else h.notes[n] = h.notes[--h.noteCount];
      if (h.noteCount == 0) heldReleases_[e] = heldReleases_[--heldReleaseCount_];
      else ++e;
    }
    for (size_t i = 0; i < scanEnd_; ++i) {
      Voice& v = voices_[i];
      if (!v.active() || v.phase == VoicePhase::Release || keep(v.noteId)) continue;
      bool held = false;
      for (int h = 0; h < v.holderCount && !held; ++h) held = keep(v.holders[h]);
      if (held) continue;
      v.holderCount = 0;
      releaseVoice(v, NoteRelease{});
    }
  }
  void releaseAll() {
    releaseAll([](uint64_t) { return false; });
  }
  // Release only the voices of ONE pipe of a held note, leaving the rest of
  // the note sounding. This is a stop pushed in while a key is down: that
  // rank stops speaking, the others carry on, and the key is still held.
  void noteOffPipe(uint64_t noteId, Id pipeId, const NoteRelease& release);

private:
  simd::Isa isa_ = simd::Isa::None;
  bool simdWanted_ = false;
  std::atomic<uint64_t> simdFrames_{0};
  // The body of both: one pipe of a note, or all of them. A voice another
  // key still holds stays open.
  void releaseVoices(uint64_t noteId, Id pipeId, const NoteRelease& release);
  // One voice into its release. `independent` is a release sounding as a
  // voice of its own (PipeLayer::independentRelease): from its head, at full
  // level, with no attack to fade from or to align with.
  void releaseVoice(Voice& v, const NoteRelease& release, bool independent = false);
  // The two parts of a start and of a release: the audio thread's lists, and
  // the voice's own, which any render thread may write.
  void listStart(size_t slot, Id pipeId, const PipeLayer* speaking, uint64_t noteId);
  void writeStart(size_t slot, const VoiceStart& start, const SampleBuffer& buf, uint64_t noteId, bool now);
  NoteRelease releaseAsLetGo(const Voice& v, const NoteRelease& release, bool independent) const;
  void writeRelease(Voice& v, size_t slot, const NoteRelease& rel);
  // The rest of a start: the voice's own setup, from its start and the note.
  void finishStart(Voice& v, size_t slot, const VoiceStart& start, uint64_t noteId);
  // The rest of a release: the release sample, its alignment and crossfade.
  // `release` carries the hold time and control value read at the note-off.
  // `mayLog` is false on a render thread: the release log has one writer.
  // `preChosen` is the release chosen at the note-off, its stream armed
  // there; kChooseHere chooses it and arms it here.
  static constexpr int kChooseHere = -2;
  void finishRelease(Voice& v, const NoteRelease& release, bool independent, bool mayLog,
                     int preChosen = kChooseHere);
  // The release a note-off sounds on this voice, -1 for none, and its buffer
  // (null when none is resident or readable).
  int chooseRelease(const Voice& v, const NoteRelease& release, bool independent) const;
  const SampleBuffer* releaseBufferFor(const Voice& v, int chosen) const;
  // Runs what a voice's first render waits for, a start then a release;
  // `count` adds the crossfade it makes to this block's count.
  void settleVoice(Voice& v, bool count);
  bool lazyStarts_ = true;
  struct PendingStart {
    VoiceStart start;
    uint64_t noteId = 0;
  };
  // Per slot, sized at prepare(): the start and the release a voice's first
  // render finishes.
  std::vector<PendingStart> pendingStart_;
  std::vector<NoteRelease> pendingRelease_;
  std::vector<int32_t> pendingChosen_;  // the release chosen at the note-off, or kChooseHere
  // Crossfades begun by settleVoice since the block's count was taken.
  std::atomic<int> lateCrossfades_{0};
  // At the end of a render: the crossfades settleVoice began join the count.
  struct CountLateCrossfades {
    VoiceEngine* e;
    ~CountLateCrossfades() { e->stats_.activeVoices += e->lateCrossfades_.exchange(0, std::memory_order_relaxed); }
  };

  // A pipe struck with an independent release, held by its keys. Its release
  // sounds when the last of them lets go, whether the attack still plays or
  // has ended (#978); the attack's voice may be long gone by then, so what
  // the release needs is kept here, the attack's voice as it started.
  // Empty for every organ without such pipes, so a note-off pays one compare.
  struct HeldRelease {
    Voice start;
    uint64_t notes[Voice::kMaxHolders + 1] = {};
    int noteCount = 0;
  };
  std::vector<HeldRelease> heldReleases_;  // sized at prepare(), never grown
  size_t heldReleaseCount_ = 0;
  // A key reaching a pipe with an independent release: held by it from now.
  void holdRelease(const Voice& started, uint64_t noteId);
  // A key letting go: the pipes it was the last to hold sound their releases.
  void letGoReleases(uint64_t noteId, Id pipeId, const NoteRelease& release);
  // The release of a pipe let go, in a voice of its own.
  void startIndependentRelease(const Voice& started, const NoteRelease& release);
  // The voice already speaking this pipe's layer, which the key press then
  // holds too; -1 when there is none, or it has no room for another holder.
  int joinSpeakingPipe(const VoiceStart& start, uint64_t noteId);
  // What each slot speaks, kept apart from the voices so the search above
  // reads sixteen bytes a slot. Written when a voice starts, cleared when it
  // is released; a slot that went quiet on its own is caught by checking the
  // voice itself.
  struct SpeakingPipe {
    Id pipeId = 0;
    const PipeLayer* layer = nullptr;
  };
  std::vector<SpeakingPipe> speaking_;
  // The slots speaking each pipe, so a key finds its pipe without reading
  // every slot: a chain per bucket of pipe ids, linked through the slots.
  std::vector<int32_t> speakingHead_, speakingNext_, speakingPrev_;
  size_t speakingBucket(Id pipeId) const {
    return static_cast<size_t>((static_cast<uint64_t>(pipeId) * 0x9E3779B97F4A7C15ull) >> 40) &
           (speakingHead_.size() - 1);
  }
  void setSpeaking(size_t slot, SpeakingPipe s);
  // Whether a key holds this pipe's layer, as the glances tell it.
  bool speaks(Id pipeId, const PipeLayer& layer) const;
  // The slots a key may still hold, so a key-up and the wind demand read a
  // few hundred voices, not every release tail. A slot joins when its voice
  // starts and leaves when a reader finds it released or quiet.
  std::vector<int32_t> heldSlots_, heldAt_;
  // The same slots chained by pipe, in the speaking index's buckets: a key-up
  // for one pipe reads that pipe's held voices, not every held voice (a
  // chord of 3,000 voices let go pipe by pipe read 3,000 voices 16 times a
  // key).
  std::vector<int32_t> heldPipeHead_, heldPipeNext_, heldPipePrev_;
  std::vector<Id> heldPipe_;
  void linkHeldPipe(size_t slot, Id pipeId) {
    heldPipe_[slot] = pipeId;
    const size_t b = speakingBucket(pipeId);
    const int32_t head = heldPipeHead_[b];
    heldPipeNext_[slot] = head;
    heldPipePrev_[slot] = -1;
    if (head >= 0) heldPipePrev_[static_cast<size_t>(head)] = static_cast<int32_t>(slot);
    heldPipeHead_[b] = static_cast<int32_t>(slot);
  }
  void unlinkHeldPipe(size_t slot) {
    const int32_t prev = heldPipePrev_[slot], next = heldPipeNext_[slot];
    if (prev >= 0) heldPipeNext_[static_cast<size_t>(prev)] = next;
    else heldPipeHead_[speakingBucket(heldPipe_[slot])] = next;
    if (next >= 0) heldPipePrev_[static_cast<size_t>(next)] = prev;
    heldPipeNext_[slot] = heldPipePrev_[slot] = -1;
  }
  void addHeld(size_t slot, Id pipeId) {
    if (heldAt_[slot] >= 0) {
      if (heldPipe_[slot] != pipeId) {
        unlinkHeldPipe(slot);
        linkHeldPipe(slot, pipeId);
      }
      return;
    }
    placeHeld(slot);
    linkHeldPipe(slot, pipeId);
  }
  static constexpr Id kNoPipe = static_cast<Id>(-1);
  void placeHeld(size_t slot) {
    heldAt_[slot] = static_cast<int32_t>(heldSlots_.size());
    heldSlots_.push_back(static_cast<int32_t>(slot));
    heldAir_.push_back(HeldAir{});
  }
  void dropHeldAt(size_t i) {
    const int32_t slot = heldSlots_[i], last = heldSlots_.back();
    unlinkHeldPipe(static_cast<size_t>(slot));
    heldSlots_[i] = last;
    heldAt_[static_cast<size_t>(last)] = static_cast<int32_t>(i);
    heldSlots_.pop_back();
    heldAir_[i] = heldAir_.back();
    heldAir_.pop_back();
    heldAt_[static_cast<size_t>(slot)] = -1;
  }
  std::vector<int32_t> heldPipeScratch_;
  // What the passes over every voice read of it, eight bytes a slot beside
  // the voices: whether it sounds, held or let go, and its buses. The render
  // threads write the voices, so the audio thread's passes met each one's
  // lines in another core's cache, before the threads had anything to do.
  // Written with the voice: at its start, at its release and when the thread
  // that rendered it is done with it.
  // For the tails ahead of time: kFree, nothing the player does reaches what
  // it sounds next; kAhead, it goes into its bus's stretch, up to
  // soundsUntil_; kEnded, its slot is free and the last of it still sounds
  // from there; kFading, so does its crossfade, up to fadesUntil_.
  struct Glance {
    static constexpr uint8_t kActive = 1, kRelease = 2, kCrossfading = 4, kPlayable = 8;
    static constexpr uint8_t kFree = 16, kAhead = 32, kEnded = 64, kFading = 128;
    uint8_t flags = 0;
    uint8_t trem = 0;  // its tremulant's index and one, 255 for any past 253
    int16_t bus = 0;
    int16_t mixBus = 0;
    bool operator==(const Glance&) const = default;
  };
  std::vector<Glance> glances_;
  static bool freeToGoAhead(const Voice& v) {
    return v.phase == VoicePhase::Release && v.pending == 0 && v.rests && !v.alignPending && v.delayFrames <= 0 &&
           v.attackLeft <= 0 && v.buffer != nullptr && !v.buffer->streams() &&
           (v.xfadeBuf == nullptr || !v.xfadeBuf->streams());
  }
  static Glance glanceOf(const Voice& v) {
    Glance g;
    if (!v.active()) return g;
    g.flags = static_cast<uint8_t>(Glance::kActive | (v.phase == VoicePhase::Release ? Glance::kRelease : 0) |
                                   (v.xfadeBuf != nullptr && v.relXfadeLeft > 0 ? Glance::kCrossfading : 0) |
                                   (v.buffer != nullptr ? Glance::kPlayable : 0) |
                                   (freeToGoAhead(v) ? Glance::kFree : 0) | (v.ahead ? Glance::kAhead : 0));
    g.trem = static_cast<uint8_t>(std::clamp(v.tremIndex + 1, 0, 255));
    g.bus = static_cast<int16_t>(v.busIndex);
    g.mixBus = static_cast<int16_t>(v.mixBus);
    return g;
  }
  // Written only when it changes: a voice that goes on sounding leaves the line
  // in the caches of all the threads.
  void noteGlance(size_t slot) {
    if (const Glance g = glanceOf(voices_[slot]); !(g == glances_[slot])) glances_[slot] = g;
  }
  // The air each held voice draws, in the order of heldSlots_, so the wind's
  // demand reads one short list from end to end. The drift of a pipe whose set
  // states one (#807) is kept by slot and steps once a block as the demand is
  // gathered.
  struct HeldAir {
    float flow = 0.0f;  // kg/s
    int32_t windIndex = -1;
    bool drifts = false;
  };
  std::vector<HeldAir> heldAir_;
  std::vector<RandomWalkState> airWalk_;
  // The key each held slot answers to, beside the slots: a key-up for a whole
  // note reads eight bytes a held voice and opens only its own (#1582). It
  // read every held voice, 2,800 of them for each of 16 keys let go at once.
  // kHeldByAny for a voice several keys hold: the voice itself says which.
  static constexpr uint64_t kHeldByAny = ~0ull;
  std::vector<uint64_t> heldKey_;
  void releaseHeldSlot(size_t slot, uint64_t noteId, const NoteRelease& release);
  void clearSpeakingIndex();
public:

  // Mix active voices into `out` (numChannels planar buffers, additive).
  //
  // Both filters are "< 0 means every voice". They are ANDed, so one call
  // renders exactly the voices behind enclosure `busIndex` AND routed to
  // mixer bus `mixBus` — which is what lets a mix bus be assembled from
  // several enclosures, each filtered by its own shades, without a voice
  // being rendered twice or missed.
  // Allocation-free and lock-free; safe on the audio thread.
  void render(float* const* out, int numChannels, int numFrames,
              int busIndex = -1, int mixBus = -1);
  // Every enclosure bus of a block at once: busOut[b] is numChannels planar
  // buffers for bus b, added into. One pass over the pool and one hand-off
  // to the threads for the whole block, where render() per bus made one of
  // each per bus. The voices, their shares and the order things are summed
  // in are those of render() per bus, so the output is the same.
  // More buses than setBusCount() prepared go bus by bus.
  //
  // With mixBuses > 0, every output pair at once: numBuses is mixBuses
  // groups of numBuses / mixBuses, and a voice plays into bus
  // mixBus * (numBuses / mixBuses) + busIndex. One hand-off for the whole
  // block, where a call per pair made one each.
  void renderBuses(float* const* const* busOut, int numBuses, int numChannels, int numFrames,
                   int mixBus = -1, int mixBuses = 0);
  // Every voice, or those of one mixer bus, whatever enclosure they stand in,
  // into one output: renderBuses() for an organ with nothing to tell apart.
  void renderEvery(float* const* out, int numChannels, int numFrames, int mixBus = -1);
  // Release tails ahead of time (TailsAhead.h): renderBuses() and
  // renderEvery() render a tail for several blocks at one visit, as far ahead
  // as the block has room for, and play what is done from a stretch of its bus.
  // A tail under a moving tremulant, with a level that moves, or read from the
  // disk goes block by block, and so do all while the meters measure. Whether
  // the next prepare() makes the stretches; without them, nothing changes.
  void setTailStretches(bool on) { tailStretches_ = on; }
  // On the audio thread, before a block: whether tails go ahead in it. What is
  // done already is played either way.
  void setTailsAhead(bool on) { tailsAhead_ = on; }
  // Frames of tails rendered past the end of their block so far, for tests.
  int64_t framesAhead() const { return framesAhead_; }
  // Whether the next prepare() lets tails at their recorded pitch be read
  // straight into a sum (TailRun), and the frames read so, for tests.
  void setTailRuns(bool on) { tailRuns_ = on; }
  // The slots each thread takes at a time of the pass over the pool, from the
  // next prepare() on; 0 leaves it to one thread. And how often it was shared,
  // for tests.
  void setWalkSlots(size_t slots) { walkSlots_ = slots > 0 ? slots : kNoWalk; }
  uint64_t sharedWalks() const { return sharedWalks_; }
  uint64_t framesInRuns() const { return runFrames_.load(std::memory_order_relaxed); }
  // Whether the tails that read between their frames at the same places are
  // added up first and read once (RunClock), and the frames of them so played.
  void setSharedClocks(bool on) { sharedClocks_ = on; }
  uint64_t framesByClock() const { return clockFrames_.load(std::memory_order_relaxed); }
  // How many buses renderBuses() is given, so each thread has room for a
  // share of every one. Off the audio thread; restarts the threads.
  void setBusCount(int buses);
  // There are `outputs` mixer outputs from the next block on. What sounds on
  // one that is gone, or is still to begin there, goes on where `where` sends
  // its pipe: a voice that no output renders is silent and never ends. Not
  // while a block renders.
  void keepToOutputs(int outputs, const std::function<int(Id pipeId)>& where);
  // Advance the block counter once per audio block. render() does this itself
  // when called for all voices; a caller rendering bus by bus must call it
  // exactly once instead, or voice ages drift by the number of buses.
  // A caller that counts blocks this way owns the count from then on: render()
  // stops counting its own whole-block calls. Both counting doubled the clock
  // on every organ rendered without enclosures, and every key's hold time
  // with it: a note held 2 s chose the release written for 4 s.
  void beginBlock(int numFrames = 0) {
    callerCountsBlocks_ = true;
    ++blockCounter_;
    framesRendered_ += numFrames;
    blockCache_.advance(numFrames);
    if (!awaited_.empty()) startAwaited();
  }

  // Milliseconds since a pipe last let go -- its voice went into release --
  // or INT64_MAX if it has not sounded. An attack can be chosen by it: a
  // quick repetition of a note speaks differently from one after a rest.
  int64_t msSincePipeClosed(Id pipeId) const;
  // The table behind it: notes that `pipeId` closed at frame `at`, and finds
  // when it did; false when the table holds nothing of it.
  void recordPipeClosed(Id pipeId, int64_t at);
  bool findPipeClosed(Id pipeId, int64_t& at) const;

  // What the wind is doing to each windchest this block. Indices match
  // Voice::windIndex; anything a voice points past is treated as steady, so a
  // stale index can only ever mean "no wind", never a wild read.
  //
  // Set once per block from the control side. Not baked into the voice at
  // note-on the way the temperament is, because the whole point of a wind
  // model is that it moves under a held note.
  struct WindMod {
    float ampMul = 1.0f;
    double pitchRatio = 1.0;
    // The part of ampMul that is the chest running out of wind, below half
    // its pressure: 1 while it has enough. A pipe's depth trims the rest, the
    // pressure's movement, and never lets a pipe speak from an empty chest.
    float supply = 1.0f;
  };

  // What a tremulant is doing this block, as a RAMP rather than a level.
  //
  // The wind can be a level: it moves over tenths of a second, so one value a
  // block is plenty. A tremulant cannot. It wobbles at six to eight hertz, and
  // at a 256-frame block that is only about thirty updates a cycle — held
  // constant across each block it steps rather than swings, which is audible
  // on the amplitude and worse on the pitch. So the caller gives the value at
  // the start of the block and the increment per frame, and the voice adds.
  // Both fields are the SAME signed swing, in -1..1, sampled at the start of
  // the block and stepped per frame. Zero is neutral for both — they are
  // swings, not multipliers, and the voice turns each into a gain and a pitch
  // using this pipe's own depths. Defaulting one of them to 1.0, as a
  // multiplier would, silently pinned every pitch to the top of its swing.
  struct TremMod {
    float ampStart = 0.0f;
    float ampStep = 0.0f;
    double pitchStart = 0.0;
    double pitchStep = 0.0;
  };
  void setTremMods(const TremMod* mods, int count) {
    tremMods_ = mods;
    tremCount_ = count;
  }
  TremMod tremModFor(int index) const {
    if (tremMods_ == nullptr || index < 0 || index >= tremCount_) return {};
    return tremMods_[index];
  }
  // The level each enclosure bus lets through this block, by busIndex, as
  // its shades set it. Null: no enclosures, and tails are left alone.
  void setEnclosureLevels(const float* levels, int count) {
    enclosureLevels_ = levels;
    enclosureCount_ = count;
  }
  void setWindMods(const WindMod* mods, int count) {
    windMods_ = mods;
    windCount_ = count;
  }
  // The wind sway for the next block: a pitch ratio per sway, multiplied on
  // once per voice per block like the wind's. Null while the sway is off.
  void setSwayRatios(const double* ratios, int count) {
    swayRatios_ = ratios;
    swayCount_ = count;
  }
  // The live levels for the next block: a gain per rank and per output pair,
  // multiplied on once per voice per block. Null while every fader is at
  // full, and then no voice does anything for them.
  void setLiveGains(const float* rankGains, int rankCount, const float* pairGains, int pairCount) {
    liveRankGains_ = rankGains;
    liveRankCount_ = rankCount;
    livePairGains_ = pairGains;
    livePairCount_ = pairCount;
  }
  // The mixer's meters, set before a block renders: the pipes in voice slots
  // whose number leaves `slice` over `slices` are rendered into their thread's
  // buffer, their peak taken, and then added to the output; the others
  // render as they always did. slices 0 is off: nothing is measured. Over
  // `slices` blocks every pipe is measured once, and each block costs the same.
  // A tail rendered ahead of its time is measured at each visit instead,
  // several times a reading.
  void setMetering(int slice, int slices) {
    meterSlice_ = slice;
    meterSlices_ = slices > 0 ? slices : 0;
  }
  bool metering() const { return meterSlices_ > 0; }
  // After a block: each pipe that sounded, with its rank's index, its mixer
  // bus and its peak; the peak is then cleared for the next block. Audio
  // thread, once the render is done.
  template <typename F>
  void takeMeterPeaks(F&& f) {
    for (MeterPeak& m : meterPeaks_) {
      if (m.peak <= 0.0f) continue;
      f(m.rank, m.pair, m.peak);
      m.peak = 0.0f;
    }
  }
  float liveGainFor(const Voice& v) const {
    float g = 1.0f;
    if (v.rankIndex >= 0 && v.rankIndex < liveRankCount_) g = liveRankGains_[v.rankIndex];
    if (v.mixBus >= 0 && v.mixBus < livePairCount_) g *= livePairGains_[v.mixBus];
    return g;
  }
  // The organ's own layer levels for the next block (a layer's
  // AmpLvl_ScalingContinuousControlID): one gain per control, multiplied on
  // once per voice per block, so a mixer slider or a blower level moves the
  // pipes already sounding (#765). Null for an organ that declares none.
  void setLayerLevels(const float* levels, int count) {
    layerLevels_ = levels;
    layerLevelCount_ = count;
  }
  // The organ's pitch controls for the next block: one value per control, in
  // the control's own steps. A pipe already sounding follows its control from
  // the value it started with (#828). Null for an organ that declares none.
  void setPitchControls(const int* values, int count) {
    pitchValues_ = values;
    pitchCount_ = count;
  }
  // The organ's harmonics knobs for the next block, the same way (#1626): a
  // pipe sounding works its shelf out again when its knob moves.
  void setHarmonicControls(const int* values, int count) {
    harmonicValues_ = values;
    harmonicCount_ = count;
  }
  // After a change to the voicing: each pipe sounding moves to the level
  // gainOf(pipeId) gives it, by `step` of the way each block (#765).
  template <class F>
  void retargetVoicing(float step, F&& gainOf) {
    voicingStep_ = step;
    for (size_t i = 0; i < voices_.size(); ++i) {
      Voice& v = voices_[i];
      if (v.phase == VoicePhase::Idle) continue;
      v.voicingTarget = gainOf(v.pipeId);
      if (v.ahead && v.voicingTarget != v.voicingGain) closeRun(i);
    }
  }
  // The pipe of each voice sounding, for a count by kind. Read between
  // blocks: the tests and probes.
  template <class F>
  void forEachSounding(F&& f) const {
    for (const Voice& v : voices_)
      if (v.phase != VoicePhase::Idle) f(v.pipeId);
  }
  // --- streaming --------------------------------------------------------
  // How far ahead of each voice the streamer keeps, in seconds. Generous: a
  // voice consumes one frame per output frame, so a couple of seconds of slack
  // is an enormous margin against a disk that stalls, and the memory is one
  // ring per VOICE rather than per sample.
  void setStreamSeconds(double seconds);
  // Whether the next prepare() gives each voice a ring for a streamed
  // release tail. Without streaming nothing ever reads one, and at 48 kHz a
  // ring is three quarters of a megabyte a voice.
  void setStreamRings(bool on) { streamRings_ = on; }
  // Whether the next prepare() gives each voice its two windows for samples
  // held coded (DecodedWindow.h), and each render thread its decoding
  // scratch. Without them a coded sample does not sound: its start is
  // counted as a sample not resident.
  void setCodedWindows(bool on) { codedWindows_ = on; }
  // Offline render, a bounce faster than real time (#1466): a voice that
  // reaches streamed material not read yet waits for the streamer, up to
  // kStreamWaitMs, in place of playing silence. Off: live playing, where
  // the audio thread never waits.
  void setWaitForStreams(bool on) { waitForStreams_.store(on, std::memory_order_relaxed); }
  bool waitsForStreams() const { return waitForStreams_.load(std::memory_order_relaxed); }
  static constexpr int kStreamWaitMs = 5000;
  // How near the recorded pitch a voice's step is taken for it: 0.05 cent.
  static constexpr double kUnitySnap = 2.9e-5;
  bool codedWindows() const { return codedWindows_; }
  // Blocks of coded samples decoded since prepare(), on every render thread
  // and ahead of them on the streamer thread.
  uint64_t blocksDecoded() const;
  // What one voice of the pool holds in memory, with or without its ring and
  // its windows.
  static int64_t bytesPerVoice(double sampleRate, double streamSeconds, bool rings,
                               bool codedWindows = false);
  // A pool of `voices`, counted as it is held: the windows of the most
  // voices a large organ sounds at once, as only a voice that sounds writes
  // to its windows (ZeroPages.h).
  static constexpr int kWindowedVoicesCounted = 2048;
  static int64_t poolBytes(int voices, double sampleRate, double streamSeconds, bool rings,
                           bool codedWindows);
  double streamSeconds() const { return streamSeconds_; }
  // What the pool built now holds in rings and decode windows: freed when
  // the next is built, so a new pool may count it as room. Read while the
  // engine is suspended.
  int64_t poolBytes() const {
    int64_t bytes = static_cast<int64_t>(windows_.capacity() * sizeof(DecodedWindow) +
                                         windowBytes_.size());
    for (const auto& st : streams_)
      if (st != nullptr) bytes += static_cast<int64_t>(st->ring.capacity() * sizeof(float));
    return bytes;
  }
  // Underruns since prepare(): a voice reached material the streamer had not
  // fetched yet and played silence. Should be zero; anything else is a disk
  // that cannot keep up, and the player needs to be told rather than left
  // wondering why the releases sound clipped.
  // What became of each key release, for --log-releases: which of the pipe's
  // releases was chosen, how long it is, where it starts and how it joins the
  // attack. Written on the audio thread into a fixed ring and taken on the
  // message thread; when the reader falls behind, events are dropped and
  // counted, never waited for.
  struct ReleaseEvent {
    Id pipeId = 0;
    Id attackSampleId = 0;
    Id releaseSampleId = 0;    // 0: no release sample, the voice just fades
    int64_t heldMs = 0;
    int velocity = 64;
    int releaseCount = 0;      // releases the pipe offers
    int chosen = -1;           // which of them, -1 for none
    // How far into the release its start was moved to meet the attack's
    // phase, in release frames; 0 when it was not aligned. Here, and the flag
    // below with the others, so the event keeps its size: the ring of them
    // lives inside the engine.
    float alignFrames = 0.0f;
    int64_t attackFrame = 0;   // where the attack was when the key let go
    double attackRate = 0.0;
    bool attackLooping = false;
    int64_t releaseFrames = 0; // the whole release file
    double releaseRate = 0.0;
    int64_t startFrame = 0;    // where in it playback starts
    bool cueWanted = false;    // the organ says to start at the file's marker
    bool cueFound = false;     // and the file has one
    bool aligned = false;      // started in phase with the attack
    double crossfadeMs = 0.0;
    bool streamed = false;
    int64_t residentFrames = 0;
  };
  void setReleaseLogging(bool on) { logReleases_.store(on, std::memory_order_release); }
  // Releases that ask for it start in phase with the attack they follow
  // (PhaseAlignAutomatically). On by default; off only to measure against.
  void setReleasePhaseAlign(bool on) { phaseAlign_.store(on, std::memory_order_release); }
  // GrandOrgue's release techniques, each off unless switched on:
  // - the start found with its table of 32 levels by 2 slopes, read over the
  //   release's first 50 ms (else: the pipe's first three harmonics);
  // - a release after a key let go during the attack scaled down, the attack
  //   taken as 500 ms in the bass to 50 ms from MIDI 96;
  // - a release after a staccato note faded to silence, the room not yet full.
  void setReleaseAlignTable(bool on) { alignTable_.store(on, std::memory_order_release); }
  void setReleaseShortNoteGain(bool on) { shortNoteGain_.store(on, std::memory_order_release); }
  void setReleaseStaccatoFade(bool on) { staccatoFade_.store(on, std::memory_order_release); }
  // Each release fades out over this many milliseconds from its note-off,
  // read at every note-off so a change sounds on the next release (#1747).
  // 0 plays every release to its end.
  void setReleaseTailMs(int ms) { releaseTailMs_.store(ms > 0 ? ms : 0, std::memory_order_release); }
  int releaseTailMs() const { return releaseTailMs_.load(std::memory_order_relaxed); }
  // Moves the events recorded since the last call into `out`, and returns how
  // many were dropped meanwhile.
  int64_t takeReleaseEvents(std::vector<ReleaseEvent>& out);

  int64_t streamUnderruns() const {
    return underruns_.load(std::memory_order_relaxed);
  }
  int64_t streamingVoices() const {
    return streaming_.load(std::memory_order_relaxed);
  }
  // Reads the streamer has made from the disk since prepare().
  int64_t streamReads() const { return streamReads_.load(std::memory_order_relaxed); }
  // What the streamer has done since prepare(), for Settings > Diagnostics
  // (#1455). Times are on the steady clock, in milliseconds.
  struct StreamDiagnostics {
    int64_t underruns = 0;
    double lastUnderrunMs = -1.0;  // -1: none
    double sinceMs = 0.0;          // when the engine was prepared
    int64_t reads = 0;
    int64_t samplesRead = 0;       // frames times channels
    int64_t streamingNow = 0, streamingPeak = 0;
    int64_t queueNow = 0, queuePeak = 0;  // rings due a read
    Spread<100, 1000>::Summary readMicros;  // the time one read took
  };
  StreamDiagnostics streamDiagnostics() const;
  static double steadyMs();
  // How many times the streamer has gone over the voices looking for a ring
  // to fill. It stands still while nothing streams.
  int64_t streamerPasses() const {
    return streamPasses_.load(std::memory_order_relaxed);
  }

  // How much air every windchest is being asked for right now, in kilograms
  // per second. Writes `count` entries; the caller owns the array.
  //
  // A pipe in its release no longer draws: the pallet has closed and what is
  // still sounding is the room, not the pipe. That is not a detail — it is why
  // the wind recovers the moment the keys come up rather than waiting for the
  // reverb to die.
  //
  // A pipe whose air draw drifts (#807) moves its drift on by `dtSeconds`
  // here, once a block.
  void gatherWindDemand(float* out, int count, double dtSeconds);

  // The tilt for a chest's level deviation: 3 makes a 10 % sag take 30 % off
  // the harmonics above about 1.5 kHz. 0 turns it off, and off it costs
  // nothing: on, every pipe on a moving chest renders through its own filter.
  static constexpr float kWindBrightnessOn = 3.0f;
  void setWindBrightness(float perDeviation) {
    // The value first: a pipe that sees the count move reads the new one.
    const float now = std::max(0.0f, perDeviation);
    if (now != windBrightness_.exchange(now, std::memory_order_relaxed))
      tiltSetting_.fetch_add(1, std::memory_order_release);
  }
  std::atomic<float> windBrightness_{0.0f};
  // One tilt filter for every pipe sounding into a bus (#1569), in place of one
  // for each pipe. The tilt is a fixed one-pole low-pass and a gain
  // t(n) = a + b * n that each pipe ramps across the block, so the pipes'
  // sounds are summed with their a (stream A) and their b (stream B) and each
  // stream is filtered once: the tilt is HP(A)(n) + n * HP(B)(n), exact inside
  // the block. Off, or for a voice with a shelf or a meter, every pipe filters
  // for itself.
  void setChestTilt(bool on) { chestTilt_ = on; }
  bool chestTilt() const { return chestTilt_; }
  bool chestTilt_ = true;
  float windTiltCoef_ = 0.18f;  // one-pole low-pass at 1.5 kHz, set in prepare
  WindMod windModFor(int index) const {
    if (windMods_ == nullptr || index < 0 || index >= windCount_) return {};
    return windMods_[index];
  }
  // The wind as one pipe feels it (#821): the chest's movement scaled by the
  // pipe's depths, the level about unity and the pitch in cents. A pipe at
  // full depth takes the chest's values untouched.
  static WindMod windForPipe(WindMod w, float ampDepth, double pitchDepth) {
    if (ampDepth != 1.0f && w.ampMul != 1.0f) {
      if (w.supply == 1.0f) {
        w.ampMul = std::max(0.0f, 1.0f + (w.ampMul - 1.0f) * ampDepth);
      } else if (w.supply > 0.0f) {
        const float moved = w.ampMul / w.supply;
        w.ampMul = w.supply * std::max(0.0f, 1.0f + (moved - 1.0f) * ampDepth);
      }
    }
    if (pitchDepth != 1.0 && w.pitchRatio != 1.0)
      w.pitchRatio = std::pow(w.pitchRatio, pitchDepth);
    return w;
  }

  // Voice rendering across worker threads (ADR-012). The audio thread renders
  // one share itself and waits on the rest, so it is never idle. Below
  // `minVoicesPerThread * threads` active voices the split costs more than it
  // saves and rendering stays inline — measured, not assumed.
  //
  // Threads are started here, never inside render(): starting a thread on the
  // audio thread would be exactly the kind of stall this is meant to avoid.
  void setRenderThreads(int numThreads, int minVoicesPerThread = 32);
  int renderThreads() const { return static_cast<int>(workers_.size()) + 1; }
  // Live statistics (#1421). While on, each render worker adds the time it
  // spends on a block's job; off, nothing is timed.
  void setTiming(bool on) { timing_.store(on, std::memory_order_relaxed); }
  bool timing() const { return timing_.load(std::memory_order_relaxed); }
  // Each worker's busy time so far, in nanoseconds; the audio thread, thread
  // 0, is not among them.
  std::vector<int64_t> threadBusyNs() const;
  struct PhaseCount {
    int attack = 0, loop = 0, release = 0;
  };
  // The sounding voices by phase: on the audio thread, or between blocks.
  PhaseCount countPhases() const;
  // Whether the table beside the voices says what the voices say. For tests.
  bool glancesTrue() const;

  // How a block's voices are shared out among the render threads. Fixed
  // shares give each thread an equal slice of the list; dynamic chunks let
  // each thread take the next few voices until none are left, so a thread
  // on a slower core, or one the system took away, takes fewer. Setting it
  // restarts the workers: call it while nothing renders.
  struct ParallelTuning {
    // Chunks of voices taken in turn: with several outputs the threads
    // finish together, where fixed shares wait on the busiest.
    bool dynamic = true;
    int chunk = 16;          // voices a chunk, when dynamic
    int workerSpinUs = 40;   // a worker looks for its next job this long before it sleeps
    int barrierSpinUs = 150; // the audio thread looks for its workers this long
    // Workers sleep on their ticket and the audio thread on the count of
    // jobs outstanding (futex, WaitOnAddress, __ulock), with no lock.
    bool atomicWait = false;
    // alertWorkers() wakes every worker, which then looks for its job for
    // alertSpinUs: the wake overlaps the audio thread's own work before the
    // voices (MIDI, controls, wind).
    bool earlyWake = false;
    int alertSpinUs = 1000;
    // A worker that found no job wakes on its own this long before the next
    // block is due (a block's period after the last one was handed out) and
    // looks for it from then on. 0: off.
    int prewakeUs = 0;
    // Software prefetch: while a voice renders, the voice this many places
    // further down the list has its state and the first cache lines at its
    // read position fetched. 0: off.
    int prefetch = 0;
    int prefetchLines = 4;  // cache lines of sample data fetched a voice
  };
  void setParallelTuning(const ParallelTuning& tuning);
  const ParallelTuning& parallelTuning() const { return tuning_; }
  // Called at the start of an audio callback: with earlyWake, the workers
  // start waking now. Nothing otherwise.
  void alertWorkers();
  // A block that starts voices (#1676): a chord of a full registration
  // starts a thousand voices and more on the audio thread before the block
  // is handed out, and a worker woken only then starts late. Every worker
  // wakes now and looks for its job for `spinUs`, a block's time, so the
  // waking overlaps the starts. Whatever earlyWake says.
  void wakeForStarts(int spinUs);
  // What starting this pipe reads of the engine's own tables, fetched ahead.
  void prefetchStart(Id pipeId) const;
  // And what its note-off reads: in stage 0 the list it is found by, in 1 and
  // 2 the voice found there.
  void prefetchStop(Id pipeId, int stage) const;
  // Samples coded in groups read group by group where a voice plays them
  // once (DecodeScratch::groupReads). Left alone, on from kGroupReadThreads
  // render threads up: that many wait for memory when a chord's blocks are
  // decoded whole. Fewer wait for their own arithmetic, and whole blocks take
  // less of it. The switch MP_FEAT_GROUP_READS=0 keeps it off.
  // The sound is the same to the bit. Before playing starts.
  // Adaptive samples are read so from this many on. With fewer, the memory
  // keeps up with whole blocks: the streamer thread decodes them ahead, and
  // they serve the next strike of the same pipe. By groups the render threads
  // decode everything, and a chord of Friesach took a quarter more of four.
  static constexpr size_t kAdaptiveReadThreads = 6;
  static constexpr int kGroupReadThreads = 17;
  void setGroupReads(bool on, bool tails = true);
  bool groupReads() const { return !decodeScratch_.empty() && decodeScratch_[0] != nullptr && decodeScratch_[0]->groupReads; }
  // How many times wakeForStarts() woke the workers, for tests.
  int64_t startWakes() const { return startWakes_; }
  // The voices the audio thread rendered itself at the last renderBuses()
  // with fixed shares, for tests.
  size_t audioShareVoices() const { return audioShareVoices_; }

  // fn(ctx, 0) .. fn(ctx, count - 1) on the render threads and this one,
  // each task on one thread, in no set order; back when all are done. Tasks
  // are taken one at a time, so a slow one does not hold up the others.
  // Audio thread only, between renders. At most `maxHelpers` workers are
  // woken, and with 0 every task runs here: a small job ends sooner than a
  // worker wakes, and waits on no thread the system holds back.
  static constexpr int kEveryWorker = 1 << 20;
  void runTasks(int count, void (*fn)(void*, int), void* ctx, int maxHelpers = kEveryWorker);
  // The voices of one bus at the last renderBuses(), and one more for its
  // stretch of tails when that sounded. Where the call rendered bus by bus and
  // made no lists, every bus counts as playing.
  size_t voicesListed(int bus) const {
    if (!listsMade_ || bus < 0 || bus >= static_cast<int>(busLists_.size())) return 1;
    return busLists_[static_cast<size_t>(bus)].size() + tailsPlayed_[static_cast<size_t>(bus)];
  }
  // Whether the voices counted at the last render are enough for a second
  // thread, as render() itself decides.
  bool enoughVoicesToShare() const { return voiceHelpers() > 0; }
  // The workers those voices are worth, beside the audio thread.
  int voiceHelpers() const { return static_cast<int>(threadsWorth(static_cast<size_t>(std::max(0, static_cast<int>(liveCount_))))) - 1; }
  // The part of a block's time its voices must take, on one thread of a slow
  // computer, before other threads join. Below it the block waits for no
  // thread but the audio thread. 0, the default: minVoicesPerThread alone.
  void setShareFrom(double partOfBlock) { shareFrom_ = std::max(0.0, partOfBlock); }
  double shareFrom() const { return shareFrom_; }
  // How often runTasks() woke workers, for tests.
  int64_t sharedTaskRuns() const { return sharedTaskRuns_; }

  // Run on each render worker, on its own thread, between the shares it
  // renders, at once when it has none: no block waits for it. It does what
  // the platform asks of a thread that works to the audio
  // deadline (on Apple, joining the audio device's workgroup, so the
  // scheduler keeps it on a performance core). Set again to run it again, on
  // every worker; empty does nothing. The engine knows nothing of what it
  // does. One atomic load per wait while nothing changes.
  void setWorkerHook(std::function<void()> hook);
  // Late-block tracing: per block, how long the audio thread waited for the
  // render threads, how late the latest one started after its hand-out, and
  // the render threads' processor time against their clock time (a gap is
  // time the system took the thread away). Off: one flag test per job.
  struct BlockTrace {
    int64_t waitNs = 0;        // audio thread waiting for workers
    int64_t startLagNs = 0;    // latest worker start after hand-out
    int64_t workerWallNs = 0;  // longest worker job, clock time
    int64_t workerCpuNs = 0;   // that job's processor time
    int64_t stolenNs = 0;      // sum over jobs of clock minus processor time
    int jobs = 0;
  };
  void setTracing(bool on) { tracing_.store(on, std::memory_order_relaxed); }
  BlockTrace takeBlockTrace();
  static int64_t threadCpuNs();
  // Which render thread the caller is: 1 and up on a worker, 0 anywhere
  // else, the audio thread among them. For a hook that gives each worker a
  // processor of its own (#1483).
  static int currentRenderThread();

  const EngineStats& stats() const { return stats_; }
  // The stolen and dropped counts back to zero, for the status line's Reset
  // (#1484). Audio thread, or with it stopped.
  void clearCounters() {
    stats_.stolenVoices = 0;
    stats_.startsDropped = 0;
  }
  // How many voices sound through one bus, releases included.
  int voicesOnBus(int bus) const {
    int n = 0;
    for (size_t i = 0; i < scanEnd_ && i < voices_.size(); ++i)
      if ((glances_[i].flags & Glance::kActive) != 0 && glances_[i].bus == bus) ++n;
    for (int r = 0; r < rings_.count(); ++r)
      if (rings_.sounds(r) && rings_.bus(r) == bus) ++n;
    return n;
  }
  int activeVoiceCount() const;
  // A voice as its start and release leave it: setup waiting for the voice's
  // first render is done first, so the figures are the ones an eager start
  // gives. Between blocks only.
  const Voice& voice(int index) const {
    Voice& v = const_cast<Voice&>(voices_[static_cast<size_t>(index)]);
    if (v.pending != 0) const_cast<VoiceEngine*>(this)->settleVoice(v, false);
    if (v.ahead) const_cast<VoiceEngine*>(this)->closeRun(static_cast<size_t>(index));
    return v;
  }
  // Voice starts and releases leave the audio thread's serial key block: it
  // keeps the bookkeeping on shared structures (slots, held and speaking
  // indexes, phase, routing, wind and steal order), and each voice's private
  // setup (cursor and ratio, loop fade, shelf, stream, random walks, release
  // choice, alignment and crossfade) runs at its first render, on the thread
  // that renders it. The output is the same to the bit; off runs the setup
  // inside startVoice and releaseVoice, as before.
  void setLazyStarts(bool on) { lazyStarts_ = on; }
  bool lazyStarts() const { return lazyStarts_; }
  int poolSize() const { return static_cast<int>(voices_.size()); }

  // The most voices that sound at once, at or below the pool's size; 0 means
  // the whole pool. A voice started at the limit takes the place of one dying
  // away, or of the quietest, as it does when the pool itself is full. Set
  // from the audio thread or with it stopped.
  void setPolyphony(int voices) { polyphony_ = voices > 0 ? voices : 0; }
  int polyphony() const { return polyphony_; }

private:
  // Free slot, else the least musically costly voice to cut short.
  // `readVoices` false: kReadsVoices where only the voices say which.
  int allocateVoice(bool readVoices = true);
  // `thread` is the render thread: 0 the audio thread, k + 1 worker k. It
  // picks the scratch a coded sample is decoded with.
  // `frameOffset` is where `out` starts inside the block when a late note-on
  // shifted it.
  void renderVoice(Voice& v, float* const* out, int numChannels, int numFrames, int thread,
                   int frameOffset = 0);
  // Instantiated for each resident storage type, so the inner loop never
  // tests which one it is reading, and for a sample held coded or not, so a
  // plain sample's loop is the one it always was. Defined in the .cpp; every
  // instantiation is reached through renderVoice().
  // `at` is the place of the first of these frames in the block the mixer
  // asked for, from which the tremulant's ramp is counted: a shelved or
  // metered voice comes in pieces, and a late note-on part-way in.
  template <typename T, bool Coded>
  void renderVoiceFrom(Voice& v, size_t voiceIndex, float* const* out,
                       int numChannels, int numFrames, DecodeScratch* scratch, int at);
  // The voice as it reaches the output, once its start in the block is
  // placed: through its layer's shelf when it has one.
  void renderVoiceNow(Voice& v, size_t index, float* const* out, int numChannels, int numFrames,
                      int thread, DecodeScratch* scratch, bool meter, float tilt, int tiltGroup,
                      int frameOffset, float* const* tiltInto = nullptr);
  // How far the wind tilts this pipe's upper harmonics (#1322): below 0 a
  // sagging chest darkens them, above 0 a rising one brightens them. 0 off
  // the wind model and while the chest holds its pressure.
  float windTiltFor(const Voice& v) const;
  int fitCrossfade(Voice& v) const;
  void renderVoiceRaw(Voice& v, size_t index, float* const* out, int numChannels, int numFrames,
                      DecodeScratch* scratch, int at);
  // A release to or from a coded sample, started in phase (Voice::alignPending).
  void alignPendingRelease(Voice& v, DecodeScratch& scratch);
  // The frames until a tail heard at `level` has its level looked at again.
  int loudRest(float level) const;
  // A falling release level (the staccato fade) after a block: the voice ends
  // when it reaches silence.
  void fallReleaseLevel(Voice& v, size_t index, int numFrames);

  // Render the voices at these pool indices into `out`. This is the unit of
  // work a thread takes; the shares never overlap, so no voice is touched
  // twice and no locking is needed on the voices themselves.
  void renderList(const uint32_t* list, size_t count, float* const* out, int numChannels,
                  int numFrames, int thread);
  // Voice slotAt(0), slotAt(1) and on, each given to render() with those after
  // it fetched ahead.
  template <typename SlotAt, typename Render>
  void visitInOrder(size_t count, SlotAt slotAt, Render render);
  // The pipe's harmonics knob, when it moved since the last block (#1626).
  void followHarmonics(Voice& v, size_t index);

  // --- tails ahead of time (setTailsAhead) ---
  // A tail this block visits: its frames [from, to) past the block's start,
  // into a stretch.
  struct TailVisit {
    uint32_t slot = 0;
    uint16_t from = 0, to = 0;
    uint8_t ring = 0;
    bool twice = false;  // its crossfade still sounds: two samples a frame
    bool again = false;  // it has gone ahead before: its run is its own
    double cost() const {
      return AheadPlan::kVisit + static_cast<double>(to - from) * (twice ? AheadPlan::kFadeFrame : 1.0);
    }
  };
  // Where a run of them goes: a plane a channel from the block's start on, and
  // two for the wind's tilt, clear up to `end`.
  struct TailInto {
    float* const* planes = nullptr;
    float* const* tilt = nullptr;
    bool tilted = false;
    int end = 0;  // how far they went
  };
  bool tailStretches_ = false, stretchesMade_ = false;
  bool tailsAhead_ = true;
  TailRings rings_;
  AheadPlan plan_;
  int64_t framesAhead_ = 0;
  static constexpr int kMostRings = 64;
  static constexpr int kMostReach = 4096;
  static constexpr int kTailChannels = 16;
  // A visit goes this many frames at a time, the largest block most play in.
  static constexpr int kTailPiece = 1024;
  // The frame a block starts at, on a clock that wraps, and how far past it
  // another frame of that clock lies.
  uint32_t blockAt_ = 0;
  int pastBlock(uint32_t frame) const { return static_cast<int32_t>(frame - blockAt_); }
  std::vector<uint32_t> soundsUntil_, fadesUntil_;  // by slot, see Glance
  // Of this call: whether tails go ahead, how far, and from how much left on.
  bool aheadNow_ = false;
  bool tailsApart_ = false;     // each mixer bus's tails in stretches of their own
  bool tailsTogether_ = false;  // every bus's in one
  int aheadReach_ = 0, aheadMargin_ = 0, tailStep_ = 0;
  std::array<bool, 256> tremMoves_{};
  int tremSeen_ = 0;
  // The enclosures' levels in the block before and in this one.
  std::vector<float> boxWas_, boxNow_;
  uint64_t blockNoted_ = ~uint64_t{0};
  static float overBox(const std::vector<float>& level, int bus) {
    if (bus < 0 || bus >= static_cast<int>(level.size()) || level[static_cast<size_t>(bus)] <= 1.0e-4f) return 1.0f;
    return 1.0f / level[static_cast<size_t>(bus)];
  }
  // Tails with sound left for less than this block; those with more, by how
  // many blocks; and the visits the plan makes of them, stretch by stretch.
  std::vector<TailVisit> due_, visits_;
  static constexpr int kWaits = 5;
  std::array<std::vector<TailVisit>, kWaits> waiting_;
  // Where the pass over the pool puts a tail: with the block's own voices, or
  // nowhere, done far enough; with those due, or those waiting, in kWaits
  // steps. NoStretch: its bus has none to go to yet.
  enum class TailPlace : uint8_t { NotAhead, Done, NoStretch, Due, Waiting };
  TailPlace placeTail(size_t slot, const Glance& g, int list, int numFrames, TailVisit& t) const;
  // The pass over the pool (renderPool): what it is made for, and what it finds.
  struct WalkFor {
    int numBuses, numFrames, mixBus, mixBuses, perPair;
    bool every, tails;
  };
  struct WalkCount {
    int active = 0, crossfading = 0, ringingOn = 0;
    size_t firstFree = 0, lastActive = 0, listed = 0, twice = 0;
    void add(const WalkCount& o, size_t none) {
      active += o.active;
      crossfading += o.crossfading;
      ringingOn += o.ringingOn;
      if (firstFree == none) firstFree = o.firstFree;
      lastActive = std::max(lastActive, o.lastActive);
      listed += o.listed;
      twice += o.twice;
    }
  };
  // One stretch of it, by whichever thread takes it.
  size_t walkSlots_ = featureOn("walk-shared", true) ? 2048 : kNoWalk;
  static constexpr size_t kNoWalk = std::numeric_limits<size_t>::max();
  uint64_t sharedWalks_ = 0;
  struct WalkPart {
    struct Listed {
      uint32_t slot;
      int32_t list;
    };
    std::vector<Listed> voices;
    std::vector<TailVisit> due;
    std::array<std::vector<TailVisit>, kWaits> waiting;
    WalkCount found;
    bool lacksStretch = false;
    void makeRoom(size_t slots, bool tails) {
      voices.reserve(slots);
      touchReserved(voices);
      if (!tails) return;
      due.reserve(slots);
      touchReserved(due);
      for (auto& w : waiting) {
        w.reserve(slots);
        touchReserved(w);
      }
    }
    void clear() {
      voices.clear();
      due.clear();
      for (auto& w : waiting) w.clear();
      found = WalkCount{};
      lacksStretch = false;
    }
  };
  std::vector<WalkPart> walkParts_;
  template <typename Place, typename Tail>
  void walkSlots(size_t from, size_t to, const WalkFor& how, WalkCount& found, Place&& place, Tail&& tail);
  bool walkShared(const WalkFor& how, WalkCount& found);
  std::vector<int16_t> ringOf_;    // by list, the stretch its tails go into, -1 for none yet
  std::vector<int16_t> listOf_;    // by stretch, the list this call plays it with, -1 for none
  std::vector<uint8_t> tailsPlayed_;  // by list, whether a stretch sounded in it
  int startsNow_ = 0, releasesNow_ = 0;  // since the last block
  size_t tailsWorth_ = 0;  // the visits, counted in ordinary voices
  // The tails' chunks come first, each into a slot of its own.
  size_t tailChunks_ = 0;
  size_t tailSlots_ = 0;
  ZeroPages tailBytes_;
  struct TailDone {
    int end = 0;
    bool tilted = false;
  };
  std::vector<TailDone> tailDone_;
  int tailPlanes() const { return numChannels_ + TailRings::kTilts; }
  float* tailPlane(size_t slot, int plane) const {
    const size_t at = slot * static_cast<size_t>(tailPlanes()) + static_cast<size_t>(plane);
    return reinterpret_cast<float*>(tailBytes_.data()) + at * static_cast<size_t>(rings_.reach());
  }
  void makeTails();
  void makeTailSlots(size_t threads);
  void forgetTails();
  // Before anything of a block: where it starts, the enclosures' levels, and
  // which tremulants move something in it.
  void noteBlock(int numFrames);
  // One mixer bus a call: its own stretches, and with the first those that
  // hold every one's.
  bool ringIsOf(int ring, int mixBus) const {
    const int mix = rings_.mixBus(ring);
    return mixBus < 0 || (mix < 0 ? mixBus == 0 : mix == mixBus);
  }
  // Before the pass over the voices, for this layout of lists: the stretches
  // this call plays, and whether tails go ahead in it.
  bool beginTails(int lists, int numFrames, int numChannels, int mixBus, int mixBuses, bool every);
  // A voice of the pass that may go ahead or has: true when a stretch has it,
  // false when it renders with the others.
  bool sortTail(size_t slot, const Glance& g, int list, int numFrames);
  void planTails(int numFrames, size_t ordinary, size_t twice);
  // The visits cut into chunks of a share of `left`, the largest first.
  void cutTails(size_t left, size_t smallest, size_t parts, int numFrames);
  void renderChunk(size_t k, int numChannels, int numFrames, int thread);
  void renderTails(const TailVisit* list, size_t count, TailInto& into, int numChannels, int thread);
  void renderTail(const TailVisit& visit, TailInto& into, RunSums* sums, int numChannels, int thread);
  // The tails that only have to be read and added (TailRun), by slot; made with
  // the stretches. MP_FEAT_TAIL_RUNS=0 keeps every tail on the common route.
  std::vector<TailRun> runs_;
  bool tailRuns_ = featureOn("tail-runs", true);
  ZeroPages runSumBytes_;
  std::vector<RunSums> runSums_;  // by thread
  std::atomic<uint64_t> runFrames_{0};
  // Counts the changes to what a run's tilt was worked out from.
  std::atomic<uint16_t> tiltSetting_{0};
  // Whether a voice's tail can be a run from its next frame on, or from the
  // next group's: `lead` frames of it come first then.
  bool runFits(const Voice& v, int& lead) const;
  void openRun(const Voice& v, size_t slot);
  void closeRun(size_t slot);
  void closeQuiet(size_t slot, int frames);
  // A run's frames from `at` on, past the block's start: up to `to` or, in whole
  // groups, up to a group past it. Where they end; the run is closed when it
  // comes to its end, or something moved that a run does not follow.
  int playRun(size_t slot, int at, int to, RunSums& sums);
  // One read between the frames, exactly to `to`; `level` is what a count is worth.
  int playShifted(size_t slot, int at, int to, float level, RunSums& sums);
  bool shiftedRuns_ = featureOn("shifted-runs", true);
  // The same into the sum of the tails that read with its clock; false near its
  // sample's end. And that sum read between its frames, into the thread's.
  bool addToClock(size_t slot, int at, int to, float level, RunSums& sums);
  void readClock(RunSums& sums);
  bool sharedClocks_ = featureOn("shared-clocks", true);
  std::atomic<uint64_t> clockFrames_{0};
  void prefetchRun(const TailRun& r, int lines) const;
  // Back among the others: what is done of it already is waited for.
  void comeBack(uint32_t slot);
  void scaleFilters(Voice& v, size_t slot, float by);
  void playTails(float* const* const* busOut, int numChannels, int numFrames);
  void renderPool(float* const* const* busOut, int numBuses, int numChannels, int numFrames, int mixBus,
                  int mixBuses, bool every);
  void renderListed(float* const* const* busOut, int numBuses, int numChannels, int numFrames);
  // The voice's state and first sample lines fetched ahead (ParallelTuning::prefetch).
  void prefetchVoice(const Voice& v, int lines) const;
  // The same in three steps, for the voices at three distances down the list.
  void prefetchState(uint32_t index) const;
  void prefetchSample(uint32_t index) const;
  void prefetchFrames(uint32_t index, int lines) const;
  bool stagedPrefetch_ = featureOn("staged-prefetch", true);
  void stopWorkers();

  std::vector<Voice> voices_;
  // Finding a slot for a voice. Every slot below the hint was in use when
  // render() last looked; liveCount_ is the voices in use then plus the slots
  // given out since.
  size_t freeHint_ = 0;
  int liveCount_ = 0;
  // One past the highest slot that may hold a voice. Voices are given the
  // lowest free slots, so they sit together at the front of the pool, and
  // every pass that looks for them -- each render, each note-off, the wind --
  // stops here. They walked the whole pool: with ten thousand voices allowed,
  // tens of thousands of empty slots a block for a few hundred sounding.
  size_t scanEnd_ = 0;
  int meterSlice_ = 0, meterSlices_ = 0;
  // The largest sample the pipe of each voice slot has added to the output since
  // the meters last took it, every gain applied; written only while they are on.
  struct MeterPeak {
    float peak = 0.0f;
    int16_t rank = -1, pair = -1;
  };
  std::vector<MeterPeak> meterPeaks_;
  void heard(size_t slot, float peak, int rank, int pair) {
    MeterPeak& m = meterPeaks_[slot];
    const auto r = static_cast<int16_t>(rank), p = static_cast<int16_t>(pair);
    if (m.rank != r || m.pair != p) m = {0.0f, r, p};
    m.peak = std::max(m.peak, peak);
  }
  // Set by the player while the sound threads read them.
  std::atomic<float> releaseCutoff_{0.0f};
  std::atomic<float> releaseXfadeMinMs_{0.0f};
  std::atomic<ReleaseCurve> releaseCurve_{ReleaseCurve::Linear};
  int polyphony_ = 0;
  // The voices to take when there is no free slot. Those dying away wait in
  // the order they were released, oldest first: a slot with the tag it was
  // queued with is still that release. The rest are sorted once a block,
  // only when nothing is dying away.
  struct ReleasedSlot {
    uint32_t slot = 0;
    uint32_t tag = 0;
  };
  std::vector<ReleasedSlot> releasedQueue_;
  size_t releasedHead_ = 0;
  std::vector<uint32_t> releasedTag_;
  uint32_t releasedSerial_ = 0;
  void queueReleased(size_t slot);
  // The free slots from freeHint_ on, found so many at a time (allocateVoice).
  static constexpr size_t kFreeFound = 64;
  std::array<uint32_t, kFreeFound> freeSlots_{};
  size_t freeTaken_ = 0, freeFound_ = 0, freeGoesOn_ = 0;
  void findFree();
  std::vector<uint32_t> stealList_;
  size_t stealNext_ = 0;
  int stealStage_ = 0;
  uint64_t stealBlock_ = 0;
  SampleProvider provider_;
  SampleArriving arriving_;
  SampleBringer bring_;
  std::atomic<bool> filling_{false};
  bool bringsSamples() const {
    return filling_.load(std::memory_order_relaxed) && waitsForStreams() && bring_ != nullptr;
  }
  // The sample, read now where the render can wait for it; null when it is
  // not in memory.
  const SampleBuffer* sampleNow(Id id) const {
    const SampleBuffer* const buf = provider_ ? provider_(id) : nullptr;
    return buf == nullptr && bringsSamples() && bring_(id) ? provider_(id) : buf;
  }
  // The held keys whose pipe's sample is on its way in. The audio thread's
  // own; room made in prepare().
  struct Awaited {
    VoiceStart start;
    uint64_t noteId = 0;
  };
  static constexpr size_t kMaxAwaited = 2048;
  std::vector<Awaited> awaited_;
  void dropAwaited(size_t i) {
    awaited_[i] = awaited_.back();
    awaited_.pop_back();
  }
  // Those whose sample is in start here, at the head of the block.
  void startAwaited();
  // Asks for the releases a pipe may end on, while samples are on their way.
  void askReleases(const PipeLayer& layer) const;
  ControlReader controlReader_;
  double sampleRate_ = 48000.0;
  int numChannels_ = 2;
  uint64_t blockCounter_ = 0;
  // Frames rendered so far, the clock for msSincePipeClosed; and when each
  // pipe last let go, in those frames.
  int64_t framesRendered_ = 0;
  bool callerCountsBlocks_ = false;  // set by beginBlock(); see there
  // When each pipe last let go: a fixed open-addressing table made at
  // prepare(), so a release on the audio thread never allocates. A pipe takes
  // the first of kClosedProbes places from its hash that is its own or empty;
  // with none, the oldest of them gives way.
  struct PipeClosed {
    uint64_t key = 0;  // pipeId + 1; 0 for an empty place
    int64_t at = 0;    // framesRendered_ when it closed
  };
  static constexpr size_t kClosedPlaces = 65536;
  static constexpr size_t kClosedProbes = 32;
  std::vector<PipeClosed> pipeClosedAt_;
  // Borrowed, not owned: the caller keeps the table alive across the block.
  const WindMod* windMods_ = nullptr;
  int windCount_ = 0;
  const TremMod* tremMods_ = nullptr;
  const float* enclosureLevels_ = nullptr;
  int enclosureCount_ = 0;
  int tremCount_ = 0;
  const double* swayRatios_ = nullptr;
  int swayCount_ = 0;
  const float* liveRankGains_ = nullptr;
  int liveRankCount_ = 0;
  const float* livePairGains_ = nullptr;
  int livePairCount_ = 0;
  const float* layerLevels_ = nullptr;
  int layerLevelCount_ = 0;
  const int* pitchValues_ = nullptr;
  int pitchCount_ = 0;
  const int* harmonicValues_ = nullptr;
  int harmonicCount_ = 0;
  float voicingStep_ = 1.0f;

  // --- streaming --------------------------------------------------------
  // One ring per voice, parallel to `voices_`. Per voice and not per sample
  // because two voices can be playing the same release at different points —
  // the same reason the voices have their own cursors.
  //
  // Single producer, single consumer: the streamer thread writes and publishes
  // `filled`; the audio thread reads it, and publishes `readFrom` as it plays.
  //
  // The ring goes round. A streamed voice only ever reads forward (a release,
  // a one-shot), so frame `base + o` of the file lives at place `o` modulo
  // the ring's frames, and the streamer refills behind the voice as it plays.
  // A ring that was filled once and never again let a release sound for its
  // head and two seconds more, then go silent: most releases of a large
  // church are longer than that (#548).
  struct VoiceStream {
    std::vector<float> ring;   // interleaved; capacity fixed at prepare()
    int64_t base = 0;          // file frame of offset 0: the end of the head
    // What has been written, and for which voice, in one word: the slot's
    // generation above kFillBits, and below it how many offsets from 0 hold
    // frames. The generation moves on every time the slot is armed or
    // disarmed, so the streamer publishes with one compare-and-swap that
    // fails when the slot was taken over while it read: a fill in flight for
    // the previous voice cannot land in the new one's.
    static constexpr int kFillBits = 40;
    static constexpr uint64_t kFillMask = (uint64_t{1} << kFillBits) - 1;
    std::atomic<uint64_t> fill{0};
    // Offsets [0, filled()) have been written. Acquire: so have their frames.
    int64_t filled() const {
      return static_cast<int64_t>(fill.load(std::memory_order_acquire) & kFillMask);
    }
    // The offset below which the voice reads nothing again. The streamer
    // writes offset `o` only while `o < readFrom + frames()`, so a place is
    // overwritten only once the voice has left the frame it held.
    std::atomic<int64_t> readFrom{0};
    // Frames the ring holds for this voice's channel count.
    int64_t frames() const {
      return static_cast<int64_t>(ring.size() / static_cast<size_t>(std::max(1, channels)));
    }
    // Where offset `o` is in the ring, in floats, for channel 0.
    size_t place(int64_t o) const {
      return static_cast<size_t>(o % frames()) * static_cast<size_t>(channels);
    }
    std::shared_ptr<const SampleTail> tail;
    int channels = 1;
    // Set by the audio thread when it starts a streaming voice, cleared when
    // the voice ends. The streamer only touches armed slots.
    std::atomic<bool> armed{false};
    // A new generation with nothing written: the slot changes hands. Only on
    // the thread that starts or releases the slot's voice.
    void nextGeneration() {
      const uint64_t gen = (fill.load(std::memory_order_relaxed) >> kFillBits) + 1;
      fill.store(gen << kFillBits, std::memory_order_release);
    }
    // Whether the last read found the ring short, so one shortfall counts
    // once however many frames and taps it lasts. Set from the const read
    // path, hence mutable.
    mutable std::atomic<bool> starved{false};
  };
  std::vector<std::unique_ptr<VoiceStream>> streams_;
  std::thread streamer_;
  std::mutex streamMutex_;
  mutable std::condition_variable streamCv_;
  bool streamQuit_ = false;
  // Set when a voice starts streaming: the streamer's short wait ends for it,
  // and a voice armed while a pass runs gets a pass of its own straight after.
  mutable std::atomic<bool> streamKick_{false};
  std::atomic<bool> waitForStreams_{false};
  // The streamer's own scratch for decoding ahead (DecodedBlockCache::want).
  DecodeScratch aheadScratch_;
  double streamSeconds_ = 2.0;
  bool streamRings_ = true;
  bool ringsMade_ = false;  // what the pool was prepared with
  bool ringRunReads_ = true;
  std::atomic<bool> eightTaps_{false};
  // Samples held coded: two windows a voice, their bytes in one block, and a
  // scratch for each render thread. All empty unless setCodedWindows().
  bool codedWindows_ = false;
  // Zero pages: a window takes memory once a voice decodes into it, and
  // free slots are taken from the lowest, so the windows held are about the
  // most voices that sounded at once.
  ZeroPages windowBytes_;
  // The first pages of the windows of the slots a chord may take next: the
  // streamer's thread takes them from the system ahead of the voices, so a
  // chord larger than any before it meets no page fault for each of its pipes.
  static constexpr size_t kWindowHead = 8192;
  size_t windowSlotsAhead_ = 0;
  size_t windowSlotsTouched_ = 0;  // the streamer's own while it runs
  std::atomic<size_t> windowSlotsWanted_{0};
  void wantWindows() {
    const size_t want = std::min(scanEnd_ + windowSlotsAhead_, windows_.size() / 2);
    if (want > windowSlotsWanted_.load(std::memory_order_relaxed))
      windowSlotsWanted_.store(want, std::memory_order_relaxed);
  }
  void touchWindows();
  std::vector<DecodedWindow> windows_;
  // Decoded blocks every voice reads, so a held note's loop is decoded once
  // (#1343). Made with the windows.
  DecodedBlockCache blockCache_;
public:
  // The shared decoded blocks start at 128 MB when samples are held coded,
  // and the streamer's watchdog grows them up to the ceiling as refaults ask.
  // MP_BLOCK_CACHE_MB fixes the size, for the benchmarks.
  static constexpr size_t kBlockCacheStartBytes = size_t{128} << 20;
  static size_t fixedBlockCacheBytes();
  int groupReads_ = -1;     // see setGroupReads(): -1 by the thread count
  bool groupTails_ = true;  // see DecodeScratch::groupTails
  // What applyGroupReads() gave every thread's scratch. Written before playing
  // starts, read by all the render threads.
  bool groupReadsNow_ = true;
  bool adaptiveReadsNow_ = false;
  void applyGroupReads();
  // The most the cache may grow to; set before prepare(). 1 GB by default:
  // a cache that thrashes never runs away with the memory the samples need.
  void setBlockCacheCeiling(size_t bytes) { blockCacheCeiling_ = bytes; }
  const DecodedBlockCache& blockCache() const { return blockCache_; }
private:
  size_t blockCacheCeiling_ = size_t{1} << 30;
  std::vector<std::unique_ptr<DecodeScratch>> decodeScratch_;
  void makeDecodeScratch(size_t threads);
  // The voicing shelves (#815): a biquad's figures per voice, its state per
  // voice and output channel, and a buffer per render thread that a shelved
  // voice renders into before it is filtered. A voice without a shelf never
  // reads any of them.
  // A voice has up to four: the layer's voicing EQ, its level of the third
  // and upper harmonics (#809), then the player's bass and treble shelves
  // for the pipe (#1188).
  static constexpr int kShelfChunk = 256;
  static constexpr int kShelfSections = 4;
  static constexpr int kShelfStates = kShelfSections * 2;
  // A pipe's own shelves stand where a rank's do (RankEq.h).
  static constexpr double kPipeBassHz = 200.0;
  static constexpr double kPipeBrightHz = 3000.0;
  struct ShelfSection {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
  };
  struct ShelfFigures {
    ShelfSection section[kShelfSections];
    int count = 0;
  };
  std::vector<ShelfFigures> shelfFigures_;
  std::vector<float> shelfState_;  // voices x numChannels_ x kShelfStates
  std::vector<std::unique_ptr<std::vector<float>>> shelfScratch_;
  void makeShelfScratch(size_t threads);
  // The shared tilt filters (setChestTilt). Each render thread sums its
  // voices into planes of its own, per group and channel: stream 0 the sound
  // times the pipe's ramp start, stream 1 the sound times the ramp's slope. After
  // the threads are done the audio thread adds the threads' planes in order,
  // filters each group once with state the engine keeps, and adds the result
  // to the bus. A group is a destination bus; there is room for kTiltGroups.
  static constexpr int kTiltGroups = 32;
  enum class TiltMode { Off, Single, Flat, Paired };
  struct TiltScratch {
    std::vector<float> planes;  // kTiltGroups x 2 streams x 2 channels x maxFrames_
    std::array<uint8_t, kTiltGroups> touched{};
  };
  std::vector<std::unique_ptr<TiltScratch>> tiltScratch_;
  std::array<float, kTiltGroups * 4> tiltState_{};   // low-pass state: group, stream, channel
  std::array<uint64_t, kTiltGroups> tiltSeen_{};     // the block each group last sounded in
  TiltMode tiltMode_ = TiltMode::Off;
  int tiltStride_ = 0;
  int tiltFrames_ = 0;
  int tiltBuses_ = 0;
  void makeTiltScratch(size_t threads);
  // Armed by render() and renderBuses() before any voice renders.
  // `buses` is how many destinations renderBuses() has, for Paired.
  void beginTilt(TiltMode mode, int stride, int numFrames, int buses);
  // The group a voice's tilt sums into, or -1 when it filters for itself; For()
  // readies the thread's planes for it.
  int tiltGroupOf(const Voice& v) const;
  int tiltGroupFor(const Voice& v, int thread, int framesNeeded);
  float* tiltPlane(int thread, int group, int stream, int channel) {
    return tiltScratch_[static_cast<size_t>(thread)]->planes.data() +
           static_cast<size_t>(((group * 2 + stream) * 2 + channel)) * static_cast<size_t>(maxFrames_);
  }
  // Filters every group the threads summed into and adds it to its bus: `out`
  // for render(), busOut[group] (Paired) or busOut[group % stride] (Flat) for
  // renderBuses().
  void flushTilt(float* const* out, float* const* const* busOut, int numBuses, int numChannels, int numFrames);
  // Sets the voice's shelf from its layer, its state silent.
  // keepState: a shelf already running keeps its filter state, for a knob
  // that moves while the pipe sounds.
  void armShelf(Voice& v, size_t index, bool keepState = false);
  // Counted from the read path, which is const because reading a sample does
  // not change the engine — but an underrun is exactly the thing a player must
  // be told about, so it is recorded rather than swallowed.
  mutable std::atomic<int64_t> underruns_{0};
  static constexpr size_t kReleaseRing = 1024;
  std::array<ReleaseEvent, kReleaseRing> releaseRing_{};
  std::atomic<size_t> releaseHead_{0}; // written by the audio thread
  std::atomic<size_t> releaseTail_{0}; // written by the reader
  std::atomic<int64_t> releaseDropped_{0};
  std::atomic<bool> logReleases_{false};
  std::atomic<bool> phaseAlign_{true};
  std::atomic<bool> alignTable_{false};
  std::atomic<bool> shortNoteGain_{false};
  std::atomic<bool> staccatoFade_{false};
  std::atomic<int> releaseTailMs_{0};
  std::atomic<int64_t> streaming_{0};
  std::atomic<int64_t> streamPasses_{0};
  std::atomic<int64_t> streamReads_{0};
  std::atomic<int64_t> streamSamples_{0};
  std::atomic<int64_t> streamPeak_{0};
  std::atomic<int64_t> queueNow_{0};
  std::atomic<int64_t> queuePeak_{0};
  mutable std::atomic<double> lastUnderrunMs_{-1.0};
  std::atomic<double> preparedMs_{0.0};
  Spread<100, 1000> readMicros_;

  void startStreamer();
  void stopStreamer();
  void streamerLoop();
  // Arm a voice's ring for a streaming sample, or disarm it. Audio thread.
  void armStream(size_t voiceIndex, const SampleBuffer& buf, int64_t fromFrame);
  void disarmStream(size_t voiceIndex);
  // After a voice's block: tells the streamer the ring behind it is free.
  void publishReadPosition(size_t voiceIndex, const Voice& v);
  // One frame of a streaming voice, or 0 when the streamer has not reached it.
  float streamedSample(size_t voiceIndex, const SampleBuffer& buf,
                       int64_t frame, int channel) const;
  // Offline: waits until the stream holds `offset`, the slot changes hands,
  // or kStreamWaitMs pass; returns what the ring then holds.
  int64_t awaitStream(const VoiceStream& st, int64_t offset) const;
  EngineStats stats_;

  // --- worker pool ---
  // The voices one render() call plays, by pool index, found in one pass and
  // shared out in equal parts. Each worker takes one part and one scratch
  // buffer; the audio thread sums the scratches after the barrier. Summing on
  // the audio thread, rather than having workers accumulate into a shared
  // buffer, makes the result deterministic: fixed shares summed in a fixed
  // order give the same samples every run. It is NOT bit-identical to inline
  // rendering, because parallel partial sums group float additions
  // differently.
  std::vector<uint32_t> jobList_;
  struct Worker {
    std::thread thread;
    std::vector<float> scratch; // buses * numChannels * maxFrames, planar
    std::vector<float*> planes;
    size_t begin = 0, end = 0;  // its share of jobList_
    // Its share of each bus's list, for renderBuses().
    std::vector<size_t> busBegin, busEnd;
    // The number of the last job the audio thread called this worker for, and
    // only this worker: a render that needs two threads wakes one.
    std::atomic<uint32_t> ticket{0};
    std::condition_variable wake;
    // Whether it rendered a share into its planes this job; the audio thread
    // sums only those. Dynamic chunks sum from their slots instead.
    bool rendered = false;
    // Rung for a job, an alert or the end: what a worker sleeps on with
    // atomicWait.
    std::atomic<uint32_t> bell{0};
    // Live statistics: its time on jobs, in nanoseconds, while timing_ is on.
    std::atomic<int64_t> busyNs{0};
  };
  std::atomic<bool> timing_{false};
  std::atomic<bool> tracing_{false};
  std::atomic<int64_t> traceHandoutNs_{0}, traceWaitNs_{0}, traceStartLagNs_{0}, traceWallNs_{0},
      traceCpuNs_{0}, traceStolenNs_{0};
  std::atomic<int> traceJobs_{0};
  static thread_local int64_t tlTraceT0, tlTraceC0;
  std::vector<std::unique_ptr<Worker>> workers_;
  // Held where the list of workers changes, and by setWorkerHook() to wake
  // them, which may come from another thread.
  std::mutex workerListMutex_;
  // setWorkerHook(): the hook, and how many times it was set. A worker takes
  // the lock only when the count moved.
  std::mutex workerHookMutex_;
  std::function<void()> workerHook_;
  std::atomic<uint32_t> workerHookGeneration_{0};
  int minVoicesPerThread_ = 32;
  bool listsMade_ = false;  // by the last renderBuses()
  double shareFrom_ = 0.0;
  // What a voice costs one frame on a slow computer, measured on a two-core
  // 3.3 GHz processor of 2012 with every realism option on: the least a voice
  // is taken to cost here.
  static constexpr double kVoiceFrameSeconds = 6.0e-9;
  // What a voice costs one frame on this computer, as the audio thread timed
  // it rendering alone (#1704): a Raspberry Pi takes several times the
  // figure above. Audio thread only.
  double voiceFrameSeconds_ = kVoiceFrameSeconds;
  // Times a render the audio thread does alone, of enough voices to time.
  struct AloneTimer {
    VoiceEngine* engine = nullptr;
    size_t voices = 0;
    int frames = 0;
    std::chrono::steady_clock::time_point start;
    AloneTimer(VoiceEngine* e, size_t v, int f) : voices(v), frames(f) {
      if (e->shareFrom_ <= 0.0 || v < kTimedVoices || f <= 0) return;
      engine = e;
      start = std::chrono::steady_clock::now();
    }
    ~AloneTimer() {
      if (engine == nullptr) return;
      const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
      engine->noteVoiceCost(seconds / (static_cast<double>(voices) * frames));
    }
    AloneTimer(const AloneTimer&) = delete;
    AloneTimer& operator=(const AloneTimer&) = delete;
  };
  static constexpr size_t kTimedVoices = 32;

public:
  // A measured cost of one voice for one frame. Up at once, down slowly: one
  // block the system interrupted shares sooner, as before RC2, and one quick
  // block never keeps a slow computer on one thread. Public for tests.
  void noteVoiceCost(double seconds) {
    if (!(seconds > 0.0)) return;
    const double rate = seconds > voiceFrameSeconds_ ? 0.5 : 0.05;
    voiceFrameSeconds_ = std::max(kVoiceFrameSeconds, voiceFrameSeconds_ + rate * (seconds - voiceFrameSeconds_));
  }
  double voiceFrameSeconds() const { return voiceFrameSeconds_; }

private:
  // Threads worth using for this many voices, the audio thread counted.
  size_t threadsWorth(size_t voices) const {
    if (static_cast<double>(voices) * voiceFrameSeconds_ * sampleRate_ < shareFrom_) return 1;
    return std::max(size_t{1}, voices / static_cast<size_t>(std::max(1, minVoicesPerThread_)));
  }
  int maxFrames_ = 0;

  // Job handshake. A worker looks at its ticket for a few microseconds before
  // it sleeps on its condition variable, and the audio thread looks at the
  // threads holding the job the same way: the renders of one block follow
  // each other more closely than a thread can be put to sleep and woken.
  std::mutex jobMutex_;
  std::condition_variable doneCv_;
  // A job with a share for each worker called, in one word: its number, and how
  // many threads hold it, the audio thread among them.
  static constexpr int kJobNumberBits = 21;
  static constexpr int kJobNumberShift = 32 - kJobNumberBits;
  static constexpr uint32_t kJobHolders = (1u << kJobNumberShift) - 1;
  std::atomic<uint32_t> job_{0};
  uint32_t jobNumber_ = 0;  // audio thread only
  // Work taken a piece at a time needs no set number of threads. The job's
  // number, how many pieces it has and the next to take, in one word: a piece
  // is only ever taken of the job a worker was called for. And how many are
  // done. The audio thread waits for the pieces in hand, not for the threads: a
  // worker the system wakes late, or takes away between two pieces, holds
  // nothing, and the block ends without it. The job's fields are read with a
  // piece in hand alone, while they cannot change.
  static constexpr int kPieceBits = 21;
  static constexpr uint64_t kPieceMask = (uint64_t{1} << kPieceBits) - 1;
  alignas(64) std::atomic<uint64_t> pieces_{0};
  alignas(64) std::atomic<uint32_t> piecesDone_{0};
  // Under jobMutex_, the job's fields set: opens it to the first `helpers`
  // workers, a share for each of them, or `count` pieces for whoever comes.
  void openShares(size_t helpers);
  void openPieces(size_t count, size_t helpers);
  uint32_t nextJobNumber();
  // The next piece of that job, -1 when it has none left or is over.
  int takePiece(uint32_t number);
  void renderPiece(size_t k, int thread);
  // On a worker, from its first piece of a job on.
  void workPieces(uint32_t number, int piece, int thread);
  // On the audio thread: pieces while there are any, then the wait for those
  // the workers have in hand.
  void finishPieces(size_t helpers);
  std::atomic<bool> shuttingDown_{false};
  int jobChannels_ = 0;
  int jobFrames_ = 0;
  // A renderBuses() job: how many buses, each with its own list.
  int jobBuses_ = 0;
  ParallelTuning tuning_;
  int64_t sharedTaskRuns_ = 0;
  // A runTasks() job: the function and its argument.
  void (*jobTask_)(void*, int) = nullptr;
  void* jobTaskCtx_ = nullptr;
  uint32_t jobCount_ = 0;
  // runTasks() with at least one helper.
  void shareTasks(int count, void (*fn)(void*, int), void* ctx, size_t helpers);
  alignas(64) std::atomic<uint32_t> alertSeq_{0};
  // How long a worker looks for its job after alertWorkers(): alertSpinUs.
  // After wakeForStarts() it looks until the time below, and this is 0.
  std::atomic<int> alertSpinNowUs_{1000};
  // Until when the workers stay up between the jobs of a block that starts a
  // chord, on the steady clock; 0 once its voices are handed out, or the audio
  // thread takes them alone.
  std::atomic<int64_t> upUntilNs_{0};
  int64_t startWakes_ = 0;  // audio thread only
  size_t audioShareVoices_ = 0;  // audio thread only
  // When the last job was handed out and the block's period, for prewakeUs.
  std::atomic<int64_t> handoutNs_{0};
  std::atomic<int64_t> periodNs_{0};
  void noteHandout(int numFrames);
  struct Chunk {
    uint32_t bus, from, to;
  };
  std::vector<Chunk> chunks_;
  // Dynamic chunks each render into a slot of their own, whichever thread
  // takes them, and the slots are summed in chunk order: the same voices give
  // the same samples on every run. Made with the workers, never grown.
  std::vector<float> chunkScratch_;
  std::vector<float*> chunkPlanes_;  // numChannels_ a slot
  size_t chunkSlots_ = 0;
  float* const* chunkSlot(size_t k, int channels, int frames) {
    float* const* planes = chunkPlanes_.data() + k * static_cast<size_t>(numChannels_);
    for (int c = 0; c < channels; ++c) std::fill(planes[c], planes[c] + frames, 0.0f);
    return planes;
  }
  void sumChunkSlot(size_t k, float* const* out, int channels, int frames) const {
    const float* const* planes = chunkPlanes_.data() + k * static_cast<size_t>(numChannels_);
    for (int c = 0; c < channels; ++c)
      for (int i = 0; i < frames; ++i) out[c][i] += planes[c][i];
  }
  // Every chunk's sound into its bus and every tail chunk's into its stretch,
  // chunk by chunk in order. A large sum on up to `helpers` threads more.
  void addChunks(float* const* const* busOut, int numChannels, int numFrames, size_t helpers);
  std::vector<std::vector<uint32_t>> busLists_;
  int busCount_ = 1;
  int lastThreads_ = 1;
  // The audio thread lets go of a job of shares and waits for the workers.
  void waitForWorkers();
  // The wait itself: a look at `done` first, then asleep until `word` says so.
  template <typename Done, typename Word>
  void waitUntil(bool already, Done done, const Word& word);
  // Late-block tracing on a worker: a job's start and its end.
  void openTrace();
  void closeTrace();
  // A worker's end of a job of shares, the wake of the audio thread by whoever
  // ends a job, and the audio thread's wake of its helpers, by the lock and
  // condition variables or by the atomics themselves.
  void finishJob();
  template <typename Word>
  void wakeAudio(Word& word);
  void wakeWorkers(size_t helpers);
  // Every worker up to look for a job: alertWorkers() and wakeForStarts().
  void signalWorkers();
  // Whether the threads look before they sleep, and for how many more
  // renders they do not: see kSpinHoldoffRenders.
  std::atomic<bool> spinning_{true};
  int spinHoldoff_ = 0;
  int spinMisses_ = 0;
};

} // namespace mp
