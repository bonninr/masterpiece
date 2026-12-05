#include "Codec.h"

namespace cb {

std::unique_ptr<Codec> makeNone();
std::unique_ptr<Codec> makeBfp(int block);
std::unique_ptr<Codec> makeSrice(bool lowbit);
std::unique_ptr<Codec> makeAdpcm();
std::unique_ptr<Codec> makeQoa();
std::unique_ptr<Codec> makeOpus();
std::unique_ptr<Codec> makeWavPack();

std::unique_ptr<Codec> makeCodec(const std::string& name) {
  if (name == "none") return makeNone();
  if (name == "srice") return makeSrice(false);
  if (name == "bfp") return makeBfp(32);
  if (name == "bfp16") return makeBfp(16);
  if (name == "lowbit") return makeSrice(true);
  if (name == "adpcm") return makeAdpcm();
  if (name == "qoa") return makeQoa();
  if (name == "opus") return makeOpus();
  if (name == "wavpack") return makeWavPack();
  return nullptr;
}

std::vector<std::string> codecNames() {
  return {"none", "srice", "bfp", "bfp16", "lowbit", "adpcm", "qoa", "opus", "wavpack"};
}

std::vector<double> ladder(const std::string& name) {
  if (name == "bfp" || name == "lowbit") return {14, 12, 11, 10, 9, 8, 7, 6};
  if (name == "bfp16") return {12, 10, 8};
  if (name == "adpcm") return {4, 3};
  if (name == "opus") return {256, 192, 160, 128, 96, 64, 48};
  if (name == "wavpack") return {6, 5, 4, 3.5, 3, 2.5};
  return {0};
}

const char* qualityUnit(const std::string& name) {
  if (name == "bfp" || name == "bfp16" || name == "lowbit") return "mantissa bits";
  if (name == "adpcm") return "bits/sample";
  if (name == "opus") return "kbit/s per pair";
  if (name == "wavpack") return "bits/sample";
  return "";
}

}  // namespace cb
