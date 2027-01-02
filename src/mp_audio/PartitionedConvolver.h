// A room, convolved: the engine under Convolver.
//
// An impulse response is cut in two. Its first 4,096 frames go in partitions
// of 256, worked out with every block, so the reverb adds no latency. The
// rest goes in partitions of 2,048, eight times fewer, and that work is
// spread over the eight blocks of 256 before it is heard, so no block pays
// for all of it. juce::dsp::Convolution, used before, kept partitions of 256
// to the end of the room: a three-second one took more of a Raspberry Pi than
// eight hundred sounding pipes.
//
// The loops are plain C++ over separate real and imaginary arrays, which the
// compilers put in vector registers on every processor.
#pragma once
#include <cstddef>
#include <vector>

namespace mp {

// The spectrum of a real signal of N samples, N a power of two from 16 up:
// N/2 + 1 bins, real and imaginary parts apart. Scratch is the caller's, so
// one plan serves any thread.
class RealFft {
public:
  explicit RealFft(int size);
  int size() const { return n_; }
  int bins() const { return n_ / 2 + 1; }
  size_t scratchSize() const { return static_cast<size_t>(2 * n_); }
  void forward(const float* x, float* re, float* im, float* scratch) const;
  // The inverse, scaled: inverse(forward(x)) is x.
  void inverse(const float* re, const float* im, float* x, float* scratch) const;

private:
  // In place over re/im of N/2 points, with work arrays as long.
  void complex(float* re, float* im, float* wre, float* wim) const;
  int n_;
  std::vector<float> twRe_, twIm_;    // the stages' twiddles, one stage after another
  std::vector<float> endRe_, endIm_;  // the real transform's own
};

class PartitionedConvolver {
public:
  static constexpr int kHead = 256;
  static constexpr int kTail = 2048;
  static constexpr int kHeadFrames = 2 * kTail;  // what the short partitions cover

  // One path of the room: from an input to an output, 0 the left.
  struct Path {
    int in = 0, out = 0;
    std::vector<float> taps;
  };
  explicit PartitionedConvolver(const std::vector<Path>& paths);

  // The inputs' room in place of the inputs. Any number of frames; neither
  // allocates nor locks.
  void process(float* left, float* right, int numFrames);
  // Empty, as new. Little work, whatever the room's length: the past spectra
  // stay where they are and count no more.
  void reset();
  int length() const { return length_; }

private:
  struct Spectra {
    int bins = 0, stride = 0, count = 0;
    std::vector<float> re, im;
    void make(int binCount, int partitions);
    float* r(int i) { return re.data() + static_cast<size_t>(i) * static_cast<size_t>(stride); }
    float* i(int i) { return im.data() + static_cast<size_t>(i) * static_cast<size_t>(stride); }
    const float* r(int i) const { return re.data() + static_cast<size_t>(i) * static_cast<size_t>(stride); }
    const float* i(int i) const { return im.data() + static_cast<size_t>(i) * static_cast<size_t>(stride); }
  };
  struct Stage {  // the partitions of one size
    int count = 0;           // the longest path's
    int newest = 0;          // where in the ring the newest input spectrum is
    int known = 0;           // how many in the ring are of the sound since the room was empty
    Spectra in[2];           // the inputs' past spectra, a ring
    Spectra sum;             // the outputs' spectra, being added up
  };
  struct Room {
    int in = 0, out = 0;
    Spectra head, tail;
  };
  void startSegment();
  void tailStep(int step);
  static void addProducts(const Spectra& in, int newest, int ring, int known, const Spectra& room, int from, int to,
                          int skip, float* re, float* im);

  RealFft headFft_{2 * kHead};
  RealFft tailFft_{2 * kTail};
  int length_ = 0;
  std::vector<Room> rooms_;
  Stage head_, tail_;
  std::vector<float> window_[2];     // the last segment and this one
  std::vector<float> tailIn_[2];     // the last two tail partitions of input: a ring of two
  std::vector<float> tailJob_[2];    // the same, in order, being worked on
  std::vector<float> tailOut_[2];    // heard now
  std::vector<float> tailNext_[2];   // heard in the next tail partition
  std::vector<float> scratch_, time_, sumRe_, sumIm_;
  int at_ = 0;       // into the segment
  int segment_ = 0;  // into the tail partition
  // Silence long enough that nothing of the room is left: nothing is worked
  // out until a sound comes, and that starts a tail partition. Where in one a
  // sound begins changes the last bit of the sums, so without the rest an
  // offline take differed from the live one.
  int quietFrames_ = 0;
  bool resting_ = true;
};

}  // namespace mp
