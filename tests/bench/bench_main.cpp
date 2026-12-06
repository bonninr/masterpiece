// The render-thread benchmarks on their own: the voice engine and nothing of
// the player, so the build needs no JUCE and takes a few minutes.
// Same arguments as mp_tests: --only <name prefix>.

#include "../MpTest.h"

#include <optional>
#include <string>

int main(int argc, char** argv) {
  std::string only;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--only" && i + 1 < argc) only = argv[++i];
  }
  return mp::test::runAll(std::nullopt, only) == 0 ? 0 : 1;
}
