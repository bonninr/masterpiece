#include "Convolver.h"
#include "WavPackFormat.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace mp {

namespace {

// A room's power where an organ sounds: the mean, over the octaves from
// 63 Hz to 8 kHz, of its power within each. A room is far from flat: the
// ones measured stand 8 to 15 dB above their own average from 250 Hz to
// 1 kHz and fall away above 4 kHz, and an average over every frequency is
// mostly the top octaves, where an organ has little. On the same scale as
// the energy: a flat room gives its sum of squares.
double octavePower(const float* x, int n, double rate) {
  if (n <= 0 || rate <= 0.0) return 0.0;
  int order = 1;
  while ((1 << order) < n) ++order;
  const int size = 1 << order;
  juce::dsp::FFT fft(order);
  std::vector<float> data(static_cast<size_t>(2 * size), 0.0f);
  std::copy(x, x + n, data.begin());
  fft.performFrequencyOnlyForwardTransform(data.data(), true);
  double sum = 0.0;
  int bands = 0;
  for (double centre = 62.5; centre <= 8000.0; centre *= 2.0) {
    const int lo = static_cast<int>(std::ceil(centre / std::sqrt(2.0) * size / rate));
    const int hi = std::min(size / 2, static_cast<int>(std::floor(centre * std::sqrt(2.0) * size / rate)));
    if (lo < 1 || hi < lo) continue;
    double p = 0.0;
    for (int k = lo; k <= hi; ++k) p += static_cast<double>(data[static_cast<size_t>(k)]) * data[static_cast<size_t>(k)];
    sum += p / (hi - lo + 1);
    ++bands;
  }
  return bands > 0 ? sum / bands : 0.0;
}

// The silence before and after a room, below -80 dB in every channel, cut.
juce::AudioBuffer<float> trimmed(const juce::AudioBuffer<float>& in) {
  constexpr float kSilence = 1.0e-4f;
  const int n = in.getNumSamples();
  int first = n, last = -1;
  for (int ch = 0; ch < in.getNumChannels(); ++ch) {
    const float* x = in.getReadPointer(ch);
    for (int i = 0; i < first; ++i)
      if (std::abs(x[i]) >= kSilence) first = i;
    for (int i = n - 1; i > last; --i)
      if (std::abs(x[i]) >= kSilence) last = i;
  }
  juce::AudioBuffer<float> out(in.getNumChannels(), juce::jmax(1, last - first + 1));
  out.clear();
  if (last >= first)
    for (int ch = 0; ch < in.getNumChannels(); ++ch) out.copyFrom(ch, 0, in, ch, first, last - first + 1);
  return out;
}

// At another rate, with the level it had.
juce::AudioBuffer<float> resampled(juce::AudioBuffer<float> in, double from, double to) {
  if (juce::approximatelyEqual(from, to)) return in;
  const double ratio = from / to;
  juce::MemoryAudioSource memory(in, false);
  juce::ResamplingAudioSource source(&memory, false, in.getNumChannels());
  const int length = juce::roundToInt(juce::jmax(1.0, in.getNumSamples() / ratio));
  source.setResamplingRatio(ratio);
  source.prepareToPlay(length, from);
  juce::AudioBuffer<float> out(in.getNumChannels(), length);
  source.getNextAudioBlock({&out, 0, length});
  out.applyGain(static_cast<float>(ratio));
  return out;
}

} // namespace

void Convolver::prepare(const juce::dsp::ProcessSpec& spec) {
  sampleRate_ = spec.sampleRate;
  // The dry path has to be kept whole so the mix is a real crossfade rather
  // than "wet plus whatever survived". The other holds the room being faded
  // out while a new one comes in.
  dry_.setSize(static_cast<int>(spec.numChannels),
               static_cast<int>(spec.maximumBlockSize), false, true, true);
  fade_.setSize(2, static_cast<int>(spec.maximumBlockSize), false, true, true);
  fadeLength_ = juce::jmax(1, juce::roundToInt(0.05 * sampleRate_));
  // Nothing plays while this runs: the room goes straight in, at the rate.
  pending_.reset();
  retired_.reset();
  previous_.reset();
  current_ = build();
  fadeLeft_ = 0;
  settled_.store(current_ != nullptr);
  // A room in place is heard from the first block. One still to come arrives
  // while the organ sounds.
  mixTo_ = current_ != nullptr ? -1.0f : 0.0f;
  wetNow_ = 0.0f;
  dryNow_ = 1.0f;
  glide_ = 0;
  prepared_ = true;
}

void Convolver::empty() {
  for (auto* room : {current_.get(), previous_.get()})
    if (room != nullptr) room->reset();
}

void Convolver::reset() {
  empty();
  mixTo_ = -1.0f;
  glide_ = 0;
}

std::unique_ptr<PartitionedConvolver> Convolver::build() const {
  const int channels = source_.taps.getNumChannels();
  if (channels <= 0 || source_.taps.getNumSamples() <= 0 || sampleRate_ <= 0.0) return nullptr;
  std::vector<PartitionedConvolver::Path> paths;
  // An input's two paths: trimmed together, as they arrive together.
  for (int in = 0; in * 2 < channels; ++in) {
    juce::AudioBuffer<float> pair(2, source_.taps.getNumSamples());
    for (int out = 0; out < 2; ++out) pair.copyFrom(out, 0, source_.taps, in * 2 + out, 0, pair.getNumSamples());
    pair = resampled(trimmed(pair), source_.rate, sampleRate_);
    for (int out = 0; out < 2; ++out) {
      const float* x = pair.getReadPointer(out);
      // True stereo sends each input to both sides; an ordinary room, each
      // side to itself.
      paths.push_back({channels >= 4 ? in : out, out, std::vector<float>(x, x + pair.getNumSamples())});
    }
  }
  return std::make_unique<PartitionedConvolver>(paths);
}

juce::File Convolver::fileForRate(const juce::File& irFile, double rate) {
  if (rate <= 0.0) return irFile;
  const juce::String name = irFile.getFileNameWithoutExtension();
  // "<room>-48000Hz": replace the rate, keep everything before it.
  const int dash = name.lastIndexOfChar('-');
  if (dash < 0 || !name.endsWithIgnoreCase("Hz")) return irFile;
  const juce::String stem = name.substring(0, dash);
  const auto sibling = irFile.getSiblingFile(
      stem + "-" + juce::String(juce::roundToInt(rate)) + "Hz" +
      irFile.getFileExtension());
  return sibling.existsAsFile() ? sibling : irFile;
}

bool Convolver::loadImpulseResponse(const juce::File& chosen) {
  if (!chosen.existsAsFile()) return false;
  const juce::File irFile = fileForRate(chosen, sampleRate_);

  juce::AudioFormatManager formats;
  registerSampleFormats(formats);
  std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(irFile));
  // A room rings for seconds; a minute at 96 kHz is far beyond any of them.
  // A ten-minute file took over a gigabyte for nothing.
  constexpr juce::int64 kMaxLength = 60 * 96000;
  if (reader == nullptr || reader->lengthInSamples <= 0 || reader->lengthInSamples > kMaxLength ||
      reader->sampleRate <= 0.0 || reader->numChannels < 1)
    return false;

  // Four channels at most: true stereo uses no more.
  const int channels = juce::jmin(4, static_cast<int>(reader->numChannels));
  const int length = static_cast<int>(reader->lengthInSamples);
  juce::AudioBuffer<float> all(channels, length);
  reader->read(&all, 0, length, 0, true, channels > 1);
  // A float file can hold NaN or infinity, which the room would pass to every
  // block after it.
  for (int ch = 0; ch < channels; ++ch) {
    const float* t = all.getReadPointer(ch);
    for (int i = 0; i < length; ++i)
      if (!std::isfinite(t[i])) return false;
  }

  // One gain for every path, so a true-stereo room keeps its own balance
  // between them; normalising each engine separately would not. By power
  // where the organ sounds, octave by octave: at full wet, a pipe's tone
  // comes out of the room at about the level it went in, so the Wet control
  // runs from the dry organ to the room alone. Rooms on their own scale
  // come out 16 to 21 dB louder than the sound; JUCE's normalisation, by
  // energy and 18 dB below unity, left the room unheard at the default wet
  // (#494).
  double power = 0.0;
  for (int ch = 0; ch < channels; ++ch)
    power = juce::jmax(power, octavePower(all.getReadPointer(ch), length, reader->sampleRate));
  const float gain = power > 0.0 ? static_cast<float>(1.0 / std::sqrt(power)) : 1.0f;

  // Four channels is true stereo, in Hauptwerk's order: left input to the
  // left and right outputs, then right input to the left and right outputs.
  // Two is an ordinary stereo IR; one is mono, used for both sides.
  source_.taps.setSize(channels >= 4 ? 4 : 2, length);
  for (int ch = 0; ch < source_.taps.getNumChannels(); ++ch)
    source_.taps.copyFrom(ch, 0, all, juce::jmin(ch, channels - 1), 0, length);
  source_.taps.applyGain(gain);
  source_.rate = reader->sampleRate;
  auto next = build();
  std::unique_ptr<PartitionedConvolver> gone, unused;
  {
    const juce::SpinLock::ScopedLockType lock(swap_);
    settled_.store(false);
    unused = std::move(pending_);
    gone = std::move(retired_);
    pending_ = std::move(next);
  }

  irName_ = chosen.getFileNameWithoutExtension();
  irFile_ = chosen;
  loaded_ = true;
  return true;
}

void Convolver::clear() {
  loaded_ = false;
  source_ = {};
  std::unique_ptr<PartitionedConvolver> gone, unused;
  const juce::SpinLock::ScopedLockType lock(swap_);
  settled_.store(false);
  unused = std::move(pending_);
  gone = std::move(retired_);
  irName_ = {};
  irFile_ = juce::File();
}

void Convolver::processWet(float* left, float* right, int numSamples) {
  {
    const juce::SpinLock::ScopedTryLockType lock(swap_);
    // One room at a time: a third waits until the second is in and the first
    // has been handed back.
    if (lock.isLocked() && fadeLeft_ == 0) {
      if (previous_ != nullptr && retired_ == nullptr) retired_ = std::move(previous_);
      if (pending_ != nullptr && previous_ == nullptr) {
        previous_ = std::move(current_);
        current_ = std::move(pending_);
        fadeLeft_ = fadeLength_;
      }
    }
  }
  if (current_ == nullptr) return;
  if (fadeLeft_ <= 0) {
    current_->process(left, right, numSamples);
    return;
  }
  float* const out[2] = {left, right};
  for (int ch = 0; ch < 2; ++ch) fade_.copyFrom(ch, 0, out[ch], numSamples);
  if (previous_ != nullptr) previous_->process(fade_.getWritePointer(0), fade_.getWritePointer(1), numSamples);
  current_->process(left, right, numSamples);
  for (int i = 0; i < numSamples; ++i) {
    const float old = static_cast<float>(fadeLeft_) / static_cast<float>(fadeLength_);
    for (int ch = 0; ch < 2; ++ch) out[ch][i] += (fade_.getSample(ch, i) - out[ch][i]) * old;
    if (fadeLeft_ > 0) --fadeLeft_;
  }
  if (fadeLeft_ > 0) return;
  const juce::SpinLock::ScopedTryLockType lock(swap_);
  if (lock.isLocked() && pending_ == nullptr) settled_.store(true, std::memory_order_release);
}

void Convolver::settleOffline(int numSamples, int maxMs) {
  if (!enabled_ || !loaded_ || !prepared_ || mix_ <= 0.0f || ready()) return;
  numSamples = juce::jmin(numSamples, fade_.getNumSamples());
  if (numSamples <= 0) return;
  std::vector<float> left(static_cast<size_t>(numSamples)), right(left.size());
  const auto until = juce::Time::getMillisecondCounterHiRes() + maxMs;
  while (!ready() && juce::Time::getMillisecondCounterHiRes() < until) {
    std::fill(left.begin(), left.end(), 0.0f);
    std::fill(right.begin(), right.end(), 0.0f);
    processWet(left.data(), right.data(), numSamples);
  }
  mixTo_ = -1.0f;
  glide_ = 0;
}

void Convolver::process(juce::AudioBuffer<float>& buffer) {
  const int numCh = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  if (!prepared_ || numCh <= 0 || numSamples <= 0) return;
  const float mix = enabled_ && loaded_ ? mix_.load() : 0.0f;
  if (mix <= 0.0f && mixTo_ <= 0.0f && glide_ == 0) {
    mixTo_ = wetNow_ = 0.0f;
    dryNow_ = 1.0f;
    return;
  }

  // Hold the dry signal aside. The buffers were sized at prepare(); a host
  // handing us a larger block than it promised falls back to bypass rather
  // than allocating on the audio thread.
  if (dry_.getNumChannels() < numCh || dry_.getNumSamples() < numSamples ||
      fade_.getNumSamples() < numSamples)
    return;
  for (int ch = 0; ch < numCh; ++ch)
    dry_.copyFrom(ch, 0, buffer, ch, 0, numSamples);

  if (numCh >= 2) {
    processWet(buffer.getWritePointer(0), buffer.getWritePointer(1), numSamples);
  } else {
    // One output: the left side, with nothing on the right. The right side
    // of the fade buffer is the fade's own, so the silence is made here.
    float silence[256];
    for (int done = 0; done < numSamples; done += 256) {
      const int n = juce::jmin(256, numSamples - done);
      std::fill(silence, silence + n, 0.0f);
      processWet(buffer.getWritePointer(0) + done, silence, n);
    }
  }

  // Equal-power crossfade: the room arrives spread over seconds and adds in
  // power with the dry, so the level holds at every mix (#1053). An
  // equal-gain crossfade lost 2 dB at the default mix and 3 dB at half.
  const float wet = std::sin(mix * juce::MathConstants<float>::halfPi);
  const float dryGain = std::cos(mix * juce::MathConstants<float>::halfPi);
  // A change goes in a line from where the gains stand: a step between two
  // blocks is a click.
  if (mix != mixTo_) {
    glide_ = mixTo_ < 0.0f ? 0 : fadeLength_;
    mixTo_ = mix;
  }
  const int gliding = juce::jmin(glide_, numSamples);
  const float wetStep = gliding > 0 ? (wet - wetNow_) / static_cast<float>(glide_) : 0.0f;
  const float dryStep = gliding > 0 ? (dryGain - dryNow_) / static_cast<float>(glide_) : 0.0f;
  for (int ch = 0; ch < numCh; ++ch) {
    float* out = buffer.getWritePointer(ch);
    const float* d = dry_.getReadPointer(ch);
    for (int i = 0; i < gliding; ++i) {
      const auto at = static_cast<float>(i + 1);
      out[i] = out[i] * (wetNow_ + wetStep * at) + d[i] * (dryNow_ + dryStep * at);
    }
    for (int i = gliding; i < numSamples; ++i)
      out[i] = out[i] * wet + d[i] * dryGain;
  }
  glide_ -= gliding;
  if (glide_ > 0) {
    wetNow_ += wetStep * static_cast<float>(gliding);
    dryNow_ += dryStep * static_cast<float>(gliding);
    return;
  }
  wetNow_ = wet;
  dryNow_ = dryGain;
  // The dry organ alone from here on. What the room holds would be heard
  // whenever it is back.
  if (mix <= 0.0f) empty();
}

} // namespace mp
