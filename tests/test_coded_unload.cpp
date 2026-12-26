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

// The cache grows when it gives up a loop's blocks before the loop comes round
// to them, with no block decoded twice yet. Blocks played once, and loops of
// notes let go long ago, make it no larger.
class CacheGrowsForLoopsTest final : public mp::test::Test {
public:
  CacheGrowsForLoopsTest() : Test("functional.codec.cache-grows-for-loops", Category::Functional) {}

  void run() override {
    constexpr size_t kChunk = mp::DecodedBlockCache::kChunkBytes;
    const int room = static_cast<int>(kChunk / mp::kWindowBytes);
    const int blocks = room + 64;  // more than a cache of one chunk holds
    const auto frames = static_cast<size_t>(blocks) * mp::kSplitRiceBlockFrames;
    std::vector<int32_t> s(frames);
    for (size_t i = 0; i < frames; ++i) s[i] = static_cast<int32_t>((i * 37) % 101) - 50;
    mp::SplitRiceStream coded;
    MP_CHECK(mp::encodeSplitRice(s.data(), frames, 1, 16, coded), "a long sample codes");

    enum class Played { Once, LoopHeld, LoopLongAgo };
    for (const auto played : {Played::Once, Played::LoopHeld, Played::LoopLongAgo}) {
      mp::DecodedBlockCache cache;
      cache.reset(kChunk, 4 * kChunk);
      mp::DecodeScratch sc;
      sc.cache = &cache;
      const size_t before = cache.blockCount();
      for (int b = 0; b < blocks; ++b) {
        // The loop comes round in a minute; the note let go, two minutes back.
        if (b == room && played == Played::LoopLongAgo) cache.advance(int64_t{120} * 48000);
        mp::CachedBlock* const c = cache.acquire(coded, b, sc);
        MP_CHECK(c != nullptr, "every block decodes");
        if (c == nullptr) return;
        if (played != Played::Once) cache.readInLoop(*c, int64_t{60} * 48000);
        mp::DecodedBlockCache::release(c);
      }
      MP_CHECK(cache.refaults() == 0, "no block was decoded twice");
      const bool grew = cache.watch(&sc);
      MP_CHECK(grew == (played == Played::LoopHeld), "only a loop still to come round makes the cache grow");
      MP_CHECK((cache.blockCount() > before) == grew, "and it holds more blocks then");
      MP_CHECK(!cache.watch(&sc), "once for what was given up");
    }
  }
};
static CacheGrowsForLoopsTest g_cacheGrowsForLoops;

#endif
