// Blocks asked ahead and an organ unloaded: the streamer thread decodes the
// next block of a coded sample before a voice gets there. Unloading freed the
// samples with blocks still asked, and the thread read freed memory (a crash
// at the end of every run with compressed samples). dropWants() forgets what
// was asked; after it nothing asked before is decoded.
#include "MpTest.h"

#ifdef MP_TEST_HAS_SAMPLER

#include "../src/mp_sampler/DecodedBlockCache.h"
#include "../src/mp_sampler/DecodedWindow.h"
#include "../src/mp_sampler/SplitRice.h"

#include <cmath>
#include <memory>
#include <vector>

using mp::test::Category;

class DecodeAheadForgetsTest final : public mp::test::Test {
public:
  DecodeAheadForgetsTest() : Test("functional.codec.decode-ahead-forgets", Category::Functional) {}

  static std::unique_ptr<mp::SplitRiceStream> coded() {
    const int frames = 3 * static_cast<int>(mp::kSplitRiceBlockFrames);
    std::vector<int32_t> s(static_cast<size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) {
      s[static_cast<size_t>(i) * 2] = static_cast<int32_t>(std::lround(20000.0 * std::sin(i * 0.01)));
      s[static_cast<size_t>(i) * 2 + 1] = static_cast<int32_t>(std::lround(15000.0 * std::sin(i * 0.013)));
    }
    auto stream = std::make_unique<mp::SplitRiceStream>();
    if (!mp::encodeSplitRice(s.data(), static_cast<uint64_t>(frames), 2, 16, *stream)) return nullptr;

    return stream;
  }

  void run() override {
    mp::DecodedBlockCache cache;
    cache.reset(size_t{64} << 20, size_t{64} << 20);
    mp::DecodeScratch sc;
    sc.cache = &cache;

    // The cache serves once it holds a block: one decoded on the spot.
    auto first = coded();
    MP_CHECK(first != nullptr, "a sample codes");
    if (first == nullptr) return;
    mp::DecodedBlockCache::release(cache.acquire(*first, 0, sc));
    MP_CHECK(cache.active(), "the cache holds its first block");

    cache.want(*first, 1);
    MP_CHECK(cache.wanted(), "a block asked ahead waits for the decoding thread");
    cache.dropWants();
    MP_CHECK(!cache.wanted(), "dropWants forgets what was asked");
    first.reset();  // the organ unloads
    MP_CHECK(cache.decodeAhead(sc) == 0, "nothing asked before the unload is decoded after it");

    // The next organ's blocks are asked and decoded as before.
    auto second = coded();
    MP_CHECK(second != nullptr, "a second sample codes");
    if (second == nullptr) return;
    cache.want(*second, 1);
    MP_CHECK(cache.decodeAhead(sc) == 1, "a block asked after it is decoded ahead");
  }
};
static DecodeAheadForgetsTest g_decodeAheadForgets;

#endif
