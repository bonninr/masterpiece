// Masterpiece codec benchmark (#1469): comparing two renders.
#pragma once

#include <complex>
#include <string>
#include <vector>

namespace cb {

// In-place radix-2 FFT, size a power of two.
void fft(std::vector<std::complex<double>>& a);

struct Wav {
  int rate = 0;
  int channels = 0;
  long long frames = 0;
  std::vector<float> data;  // interleaved
};

bool readWav(const std::string& path, Wav& out);
bool writeWav24(const std::string& path, const std::vector<float>& interleaved, int channels, int rate);

struct Comparison {
  double snrOverall = 0;  // dB; +inf when the files are equal
  double snrTail = 0;     // from the last note-off to the end
  double snrWorst = 0;    // the worst 50 ms window above -60 dBFS
  double worstAtSeconds = 0;
  int windowsCounted = 0;
  std::vector<double> bandCentres;
  std::vector<double> bandSnr;  // dB below the signal, per octave band
};

// `tailFrom` in frames; negative: the end of the file (no tail).
bool compareWavs(const Wav& ref, const Wav& test, long long tailFrom, Comparison& out);

// "ref.wav.meta": key value lines written by the renderer.
bool readMeta(const std::string& path, std::vector<std::pair<std::string, double>>& out);
double metaValue(const std::vector<std::pair<std::string, double>>& m, const std::string& key, double fallback);

}  // namespace cb
