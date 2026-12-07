// How many voices one core renders in real time: a chord of pipes with 30 harmonics.
#include <chrono>
#include <cstdio>
#include <vector>

#include "PipeVoice.h"

int main() {
  const double sr = 44100.0;
  const int block = 256, blocks = 400;
  for (const int count : {100, 300, 600}) {
    std::vector<ms::PipeVoice> voices(static_cast<size_t>(count));
    ms::PipeParams p;
    p.harmonics = 30;
    for (int k = 0; k < 30; ++k) p.hDb[static_cast<size_t>(k)] = -3.0f * static_cast<float>(k);
    p.tau1 = 0.03f; p.slope = 0.5f; p.ovDb = 6.0f; p.chiffDb = -40.0f; p.windDb = -60.0f;
    p.glideCents = 20.0f;
    for (size_t i = 0; i < voices.size(); ++i) {
      voices[i].prepare(sr);
      p.f0 = 65.4f * static_cast<float>(1 + i % 16);
      voices[i].start(p, 0.01f, static_cast<uint32_t>(i + 1));
    }
    std::vector<float> out(block);
    const auto t0 = std::chrono::steady_clock::now();
    double sum = 0;
    for (int b = 0; b < blocks; ++b) {
      std::fill(out.begin(), out.end(), 0.0f);
      for (auto& v : voices) v.render(out.data(), block);
      sum += out[0];
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double audio = blocks * block / sr;
    std::printf("%d voices: %.2f s of audio in %.3f s -> %.1f%% of one core (%.0f voices at 100%%) [%g]\n",
                count, audio, s, 100.0 * s / audio, count * audio / s, sum);
  }
}
