// An output pair's FIR room correction (#1434): an impulse response, as REW,
// rePhase and DRC-FIR export it, convolved with the pair after its EQ and
// before its crossover filters and the output limiter.
//
// The file: WAV, AIFF or FLAC, at any rate; mono for both sides, or two
// channels, the first for the pair's left and the second for its right. A
// file named "<name>-48000Hz.wav" beside siblings for other rates gives the
// sibling at the device's rate; any other rate is resampled on load, its
// level kept. The filter's own level is kept too (no normalising, as the
// reverb does), with a level trim on top.
//
// Zero latency: juce::dsp::Convolution, non-uniformly partitioned, a short
// head at the block size and the long tail in larger partitions. The
// filter's own delay, the place of its peak (half the length for a
// linear-phase filter), is a delay the pair then has: delay(). The other
// pairs are delayed to match (AlignDelay), so the pairs stay in time.
//
// Built on the message thread: load() reads the file and builds the
// engine there, before the audio thread ever sees the object; the audio
// thread only runs process(), which neither allocates nor locks.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <atomic>
#include <vector>

namespace mp {

class RoomCorrection {
public:
  // The partition after the head: the tail's FFTs. 1024 keeps a 65536-tap
  // filter to a few percent of a core at an ASIO-sized block.
  static constexpr int kHeadSize = 1024;

  // A file read and checked, at the file's own rate. Message thread.
  struct Filter {
    juce::AudioBuffer<float> taps;  // one or two channels
    double rate = 0.0;
    juce::File file;  // the file read: the chosen one or its sibling for the rate
  };
  // Reads `chosen`, or its sibling for `deviceRate`. False, with the reason
  // in `why`, when it cannot be read or holds no filter.
  static bool read(const juce::File& chosen, double deviceRate, Filter& out, juce::String* why = nullptr);

  // The engine for `filter` at `rate`, in blocks of at most `maxBlock`,
  // built and in place before this returns. Message thread.
  bool load(Filter filter, double rate, int maxBlock);
  // The same from taps already at `rate`, for the tests.
  bool load(const juce::AudioBuffer<float>& taps, double rate, int maxBlock);

  // The level trim, in dB, heard at once, ramped over one block.
  void setLevelDb(float db) { gain_.store(juce::Decibels::decibelsToGain(db)); }

  // The filter's own delay at the device rate, in frames: where its peak is.
  int delay() const { return delay_; }
  int length() const { return length_; }
  bool stereo() const { return stereo_; }
  bool loaded() const { return loaded_; }
  double rate() const { return rate_; }
  int maxBlock() const { return maxBlock_; }

  // Audio thread: `channels` (one or two) filtered in place.
  void process(float* const* channels, int numChannels, int numFrames);
  void reset();

private:
  juce::dsp::Convolution conv_{juce::dsp::Convolution::NonUniform{kHeadSize}};
  std::atomic<float> gain_{1.0f};
  float gainWas_ = 1.0f;
  int delay_ = 0, length_ = 0, maxBlock_ = 0;
  double rate_ = 0.0;
  bool stereo_ = false, loaded_ = false;
};

// A pure delay that keeps a pair in time with another whose correction
// delays it. Its memory is made on the message thread.
class AlignDelay {
public:
  explicit AlignDelay(int frames = 0) { setFrames(frames); }
  void setFrames(int frames) {
    frames_ = frames > 0 ? frames : 0;
    for (auto& l : line_) l.assign(static_cast<size_t>(frames_), 0.0f);
    write_ = 0;
  }
  int frames() const { return frames_; }
  void process(float* const* channels, int numChannels, int numFrames) {
    if (frames_ <= 0) return;
    const int chans = juce::jmin(numChannels, 2);
    size_t w = write_;
    for (int ch = 0; ch < chans; ++ch) {
      auto& line = line_[static_cast<size_t>(ch)];
      float* x = channels[ch];
      w = write_;
      for (int i = 0; i < numFrames; ++i) {
        const float in = x[i];
        x[i] = line[w];
        line[w] = in;
        if (++w == line.size()) w = 0;
      }
    }
    write_ = w;
  }

private:
  int frames_ = 0;
  std::vector<float> line_[2];
  size_t write_ = 0;
};

} // namespace mp
