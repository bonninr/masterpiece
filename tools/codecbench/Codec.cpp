#include "Codec.h"

namespace cb {

std::unique_ptr<Codec> makeNone(const char* name);
std::unique_ptr<Codec> makePcm16();
std::unique_ptr<Codec> makePacked(int blockLen);
std::unique_ptr<Codec> makeDelta(int blockLen);
std::unique_ptr<Codec> makeBfp(int block, bool shaped);
std::unique_ptr<Codec> makeSrice(int kind, bool shaped);  // 0 srice, 1 lowbit, 2 nfloor
std::unique_ptr<Codec> makeAdpcm();
std::unique_ptr<Codec> makeQoa();
std::unique_ptr<Codec> makeOpus();
std::unique_ptr<Codec> makeWavPack();

std::unique_ptr<Codec> makeCodec(const std::string& name) {
  if (name == "none") return makeNone("none");
  if (name == "pcm24") return makeNone("pcm24");
  if (name == "pcm16") return makePcm16();
  if (name == "nfloor-delta") return makeDelta(512);
  if (name == "nfloor-delta64") return makeDelta(64);
  if (name == "nfloor-packed") return makePacked(32);
  if (name == "nfloor-packed64") return makePacked(64);
  if (name == "srice") return makeSrice(0, false);
  if (name == "nfloor") return makeSrice(2, false);
  if (name == "bfp") return makeBfp(32, false);
  if (name == "bfp16") return makeBfp(16, false);
  if (name == "bfp-ns") return makeBfp(32, true);
  if (name == "lowbit") return makeSrice(1, false);
  if (name == "lowbit-ns") return makeSrice(1, true);
  if (name == "adpcm") return makeAdpcm();
  if (name == "qoa") return makeQoa();
  if (name == "opus") return makeOpus();
  if (name == "wavpack") return makeWavPack();
  return nullptr;
}

std::vector<std::string> codecNames() {
  return {"none", "nfloor-delta", "nfloor-delta64", "nfloor", "nfloor-packed", "nfloor-packed64", "srice", "bfp", "bfp16", "lowbit", "bfp-ns",
          "lowbit-ns", "adpcm", "qoa", "opus", "wavpack", "pcm16", "pcm24"};
}

std::vector<double> ladder(const std::string& name) {
  if (name == "bfp" || name == "lowbit") return {14, 12, 11, 10, 9, 8, 7, 6};
  if (name == "bfp-ns" || name == "lowbit-ns") return {10, 9, 8, 7};
  if (name == "nfloor-delta" || name == "nfloor-delta64") return {6, 0, -6, -12};
  if (name == "nfloor" || name == "nfloor-packed" || name == "nfloor-packed64") return {6, 0, -3, -6, -10};
  if (name == "bfp16") return {12, 10, 8};
  if (name == "adpcm") return {4, 3};
  if (name == "opus") return {256, 192, 160, 128, 96, 64, 48};
  if (name == "wavpack") return {6, 5, 4, 3.5, 3, 2.5};
  return {0};
}

const char* qualityUnit(const std::string& name) {
  if (name == "bfp" || name == "bfp16" || name == "lowbit" || name == "bfp-ns" || name == "lowbit-ns")
    return "mantissa bits";
  if (name == "nfloor-delta" || name == "nfloor-delta64") return "dB under the noise floor, after 2 bits of safety";
  if (name == "nfloor" || name == "nfloor-packed" || name == "nfloor-packed64") return "dB margin under the noise floor";
  if (name == "adpcm") return "bits/sample";
  if (name == "opus") return "kbit/s per pair";
  if (name == "wavpack") return "bits/sample";
  return "";
}

}  // namespace cb
