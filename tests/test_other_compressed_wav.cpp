// SPDX-License-Identifier: GPL-3.0-only
// #1522: a .wav in another program's own compressed format (format tag
// 0xFFFF and an HWc4 chunk before the data) is told apart from a damaged
// file, so the load names it once instead of one error per sample.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/SampleLibrary.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

void put32(std::string& s, uint32_t v) {
  for (int i = 0; i < 4; ++i) s.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}
void put16(std::string& s, uint32_t v) {
  s.push_back(static_cast<char>(v & 0xFF));
  s.push_back(static_cast<char>((v >> 8) & 0xFF));
}

// RIFF/WAVE with a fmt chunk of `tag`, an optional extra chunk, then data.
std::string wav(uint16_t tag, const std::string& extraId) {
  std::string body = "WAVE";
  body += "fmt ";
  put32(body, 16);
  put16(body, tag);
  put16(body, 2);
  put32(body, 48000);
  put32(body, 384000);
  put16(body, 8);
  put16(body, 32);
  if (!extraId.empty()) {
    body += extraId;
    put32(body, 12);
    body += std::string(12, '\x01');
  }
  body += "data";
  put32(body, 16);
  body += std::string(16, '\0');
  std::string out = "RIFF";
  put32(out, static_cast<uint32_t>(body.size()));
  return out + body;
}

std::filesystem::path write(const std::string& name, const std::string& bytes) {
  const auto p = std::filesystem::temp_directory_path() / name;
  std::ofstream(p, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  return p;
}

class OtherCompressedWavTest final : public mp::test::Test {
public:
  OtherCompressedWavTest() : Test("unit.samples.other-compressed-wav", mp::test::Category::Functional) {}
  void run() override {
    const auto other = write("mp-1522-hwc4.wav", wav(0xFFFF, "HWc4"));
    const auto pcm = write("mp-1522-pcm.wav", wav(1, ""));
    const auto pcmChunk = write("mp-1522-pcm-chunk.wav", wav(1, "HWc4"));
    const auto tagOnly = write("mp-1522-tag.wav", wav(0xFFFF, "smpl"));
    MP_CHECK(mp::isOtherCompressedWav(other), "format 0xFFFF with an HWc4 chunk: another program's format");
    MP_CHECK(!mp::isOtherCompressedWav(pcm), "a plain PCM file is not");
    MP_CHECK(!mp::isOtherCompressedWav(pcmChunk), "PCM with the chunk is not: the format tag decides too");
    MP_CHECK(!mp::isOtherCompressedWav(tagOnly), "format 0xFFFF alone is not: a damaged file stays damaged");
    MP_CHECK(!mp::isOtherCompressedWav(std::filesystem::temp_directory_path() / "mp-1522-none.wav"),
             "a missing file is not");
    // The same from an archive's bytes.
    const std::string otherBytes = wav(0xFFFF, "HWc4"), pcmBytes = wav(1, "");
    MP_CHECK(mp::isOtherCompressedWav(otherBytes.data(), otherBytes.size()), "from an archive: another program's format");
    MP_CHECK(!mp::isOtherCompressedWav(pcmBytes.data(), pcmBytes.size()), "from an archive: plain PCM is not");
    // The reason in the log (#1487).
    const auto says = [](const std::string& why, const std::string& part) {
      MP_CHECK(why.find(part) != std::string::npos, "the reason says \"" + part + "\": " + why);
    };
    says(mp::whyUnreadable(tagOnly), "WAV format 0xFFFF, 2 channels, 48000 Hz, 32 bits, 16 bytes of audio");
    says(mp::whyUnreadable(std::filesystem::temp_directory_path() / "mp-1522-none.wav"), "the file does not open: ");
    says(mp::whyUnreadable("", 0), "the file is empty");
    says(mp::whyUnreadable("wvpk....", 8), "no WAV header, the file begins with 77 76 70 6B");
    says(mp::whyUnreadable(pcmBytes.data(), pcmBytes.size() - 6), "16 bytes of audio, 10 of them in the file");
    const std::string bare = pcmBytes.substr(0, 12);
    says(mp::whyUnreadable(bare.data(), bare.size()), "a WAV file with no format chunk");
    std::error_code ec;
    for (const auto& p : {other, pcm, pcmChunk, tagOnly}) std::filesystem::remove(p, ec);
  }
};

OtherCompressedWavTest g_otherCompressedWav;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
