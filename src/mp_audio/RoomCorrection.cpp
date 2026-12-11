#include "RoomCorrection.h"
#include "Convolver.h"
#include "WavPackFormat.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>

namespace mp {

namespace {

// Where the filter's peak is, over every channel.
int peakAt(const juce::AudioBuffer<float>& taps) {
  int at = 0;
  float top = -1.0f;
  for (int ch = 0; ch < taps.getNumChannels(); ++ch) {
    const float* x = taps.getReadPointer(ch);
    for (int i = 0; i < taps.getNumSamples(); ++i)
      if (std::fabs(x[i]) > top) {
        top = std::fabs(x[i]);
        at = i;
      }
  }
  return at;
}

} // namespace

bool RoomCorrection::read(const juce::File& chosen, double deviceRate, Filter& out, juce::String* why) {
  const auto fail = [why](const juce::String& text) {
    if (why != nullptr) *why = text;
    return false;
  };
  if (!chosen.existsAsFile()) return fail(TRANS("The file could not be read where it is."));
  const juce::File file = Convolver::fileForRate(chosen, deviceRate);
  juce::AudioFormatManager formats;
  registerSampleFormats(formats);
  std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
  // A filter longer than ten seconds at 48 kHz is no room correction.
  constexpr juce::int64 kMaxTaps = 1 << 19;
  if (reader == nullptr || reader->lengthInSamples <= 0 || reader->lengthInSamples > kMaxTaps ||
      reader->sampleRate <= 0.0)
    return fail(TRANS("%1 is not a correction filter Masterpiece can read (WAV, AIFF or FLAC, one or two channels).")
                    .replace("%1", file.getFileName()));
  const int channels = juce::jmin(2, static_cast<int>(reader->numChannels));
  const int length = static_cast<int>(reader->lengthInSamples);
  out.taps.setSize(channels, length);
  reader->read(&out.taps, 0, length, 0, true, channels > 1);
  // A float file can hold NaN or infinity, which the filter would pass to
  // every block after it.
  for (int ch = 0; ch < channels; ++ch) {
    const float* t = out.taps.getReadPointer(ch);
    for (int i = 0; i < length; ++i)
      if (!std::isfinite(t[i]))
        return fail(TRANS("%1 holds values that are not numbers: it is damaged.").replace("%1", file.getFileName()));
  }
  if (out.taps.getMagnitude(0, length) <= 0.0f)
    return fail(TRANS("%1 is silent: it holds no filter.").replace("%1", file.getFileName()));
  out.rate = reader->sampleRate;
  out.file = file;
  return true;
}

bool RoomCorrection::load(Filter filter, double rate, int maxBlock) {
  const int channels = filter.taps.getNumChannels();
  const int length = filter.taps.getNumSamples();
  if (channels <= 0 || length <= 0 || rate <= 0.0 || filter.rate <= 0.0 || maxBlock <= 0) return false;
  // Both sides in one engine: a mono filter on each.
  juce::AudioBuffer<float> two(2, length);
  two.copyFrom(0, 0, filter.taps, 0, 0, length);
  two.copyFrom(1, 0, filter.taps, juce::jmin(1, channels - 1), 0, length);
  stereo_ = channels > 1;
  delay_ = static_cast<int>(std::lround(peakAt(two) * rate / filter.rate));
  rate_ = rate;
  maxBlock_ = maxBlock;
  juce::dsp::ProcessSpec spec;
  spec.sampleRate = rate;
  spec.maximumBlockSize = static_cast<juce::uint32>(maxBlock);
  spec.numChannels = 2;
  using C = juce::dsp::Convolution;
  conv_.prepare(spec);
  // Resampled by JUCE when the rates differ, its level kept. Not trimmed:
  // the silence before the peak is the filter's delay.
  conv_.loadImpulseResponse(std::move(two), filter.rate, C::Stereo::yes, C::Trim::no, C::Normalise::no);
  // prepare() runs the load waiting on JUCE's loader thread and takes the
  // engine it made: in place now, with no crossfade from a placeholder.
  conv_.prepare(spec);
  conv_.reset();
  length_ = conv_.getCurrentIRSize();
  loaded_ = length_ > 0;
  gainWas_ = gain_.load();
  return loaded_;
}

bool RoomCorrection::load(const juce::AudioBuffer<float>& taps, double rate, int maxBlock) {
  Filter f;
  f.taps.makeCopyOf(taps);
  f.rate = rate;
  return load(std::move(f), rate, maxBlock);
}

void RoomCorrection::reset() {
  conv_.reset();
  gainWas_ = gain_.load();
}

void RoomCorrection::process(float* const* channels, int numChannels, int numFrames) {
  if (!loaded_ || numFrames <= 0 || numChannels <= 0) return;
  const int chans = juce::jmin(2, numChannels);
  // In pieces of the block size the engine was made for: a host handing a
  // bigger block than it promised is still filtered whole.
  for (int done = 0; done < numFrames;) {
    const int n = juce::jmin(maxBlock_, numFrames - done);
    juce::dsp::AudioBlock<float> block(channels, static_cast<size_t>(chans), static_cast<size_t>(done),
                                       static_cast<size_t>(n));
    conv_.process(juce::dsp::ProcessContextReplacing<float>(block));
    done += n;
  }
  const float to = gain_.load(std::memory_order_relaxed);
  const float from = gainWas_;
  gainWas_ = to;
  if (from == 1.0f && to == 1.0f) return;
  const float step = (to - from) / static_cast<float>(numFrames);
  for (int ch = 0; ch < chans; ++ch) {
    float* x = channels[ch];
    if (from == to) {
      juce::FloatVectorOperations::multiply(x, to, numFrames);
      continue;
    }
    for (int i = 0; i < numFrames; ++i) x[i] *= from + step * static_cast<float>(i);
  }
}

} // namespace mp
