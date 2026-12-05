// The headphone corrections in the program (#1440): resources/eq/corrections.bin,
// embedded with the other assets and unpacked on first use.
#include "EqCorrections.h"

#include "MpAssets.h"

#include <juce_core/juce_core.h>

namespace mp {

const EqCorrections& bundledEqCorrections() {
  static const EqCorrections corrections = [] {
    EqCorrections c;
    int size = 0;
    const char* data = MpAssets::getNamedResource("corrections_bin", size);
    size_t unpacked = 0, offset = 0;
    const auto* bytes = reinterpret_cast<const uint8_t*>(data);
    if (data == nullptr || !EqCorrections::header(bytes, static_cast<size_t>(size), unpacked, offset)) return c;
    juce::GZIPDecompressorInputStream in(new juce::MemoryInputStream(data + offset, static_cast<size_t>(size) - offset,
                                                                     false),
                                         true, juce::GZIPDecompressorInputStream::zlibFormat);
    juce::MemoryBlock raw;
    in.readIntoMemoryBlock(raw);
    if (raw.getSize() != unpacked || !c.read(static_cast<const uint8_t*>(raw.getData()), raw.getSize()))
      juce::Logger::writeToLog("headphone corrections: the bundle did not read");
    return c;
  }();
  return corrections;
}

} // namespace mp
