// SPDX-License-Identifier: GPL-3.0-only
// Android's performance hints (BlockHints.h) against a system of the test's
// own: which threads it hears of, the time a block may take, each block's
// report, and what happens when the threads change while the audio thread
// plays.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/BlockHints.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

using mp::BlockHints;

// The system, as Android's: a session holds its threads and its target, and
// hears of no block once it is closed.
struct Phone {
  struct Session {
    std::vector<int32_t> threads;
    int64_t target = 0;
    std::atomic<int> reports{0};
    std::atomic<int64_t> last{0};
    std::atomic<bool> closed{false};
  };
  std::mutex mutex;
  std::vector<std::unique_ptr<Session>> sessions;
  std::atomic<int> late{0};
  bool takesNone = false;
  Session* newest() {
    const std::lock_guard<std::mutex> lock(mutex);
    return sessions.empty() ? nullptr : sessions.back().get();
  }
  int openNow() {
    const std::lock_guard<std::mutex> lock(mutex);
    int n = 0;
    for (const auto& s : sessions) n += s->closed ? 0 : 1;
    return n;
  }
};
Phone* g_phone = nullptr;

BlockHints::System phoneSystem() {
  BlockHints::System s;
  s.manager = []() -> void* { return g_phone; };
  s.open = [](void* m, const int32_t* threads, size_t n, int64_t target) -> void* {
    Phone& p = *static_cast<Phone*>(m);
    const std::lock_guard<std::mutex> lock(p.mutex);
    if (p.takesNone) return nullptr;
    p.sessions.push_back(std::make_unique<Phone::Session>());
    p.sessions.back()->threads.assign(threads, threads + n);
    p.sessions.back()->target = target;
    return p.sessions.back().get();
  };
  s.report = [](void* v, int64_t ns) {
    Phone::Session& a = *static_cast<Phone::Session*>(v);
    if (a.closed) ++g_phone->late;
    a.last = ns;
    ++a.reports;
    return 0;
  };
  s.close = [](void* v) { static_cast<Phone::Session*>(v)->closed = true; };
  return s;
}

class BlockHintsTest final : public mp::test::Test {
public:
  BlockHintsTest() : Test("functional.audio.block-hints", mp::test::Category::Functional) {}
  void run() override {
    using namespace std::chrono_literals;
    const auto within = [](std::chrono::milliseconds most, auto done) {
      for (const auto until = std::chrono::steady_clock::now() + most; std::chrono::steady_clock::now() < until;) {
        if (done()) return true;
        std::this_thread::sleep_for(1ms);
      }
      return done();
    };
    {
      BlockHints none{BlockHints::System{}};
      none.setOn(true);
      none.setBlockTime(0.005);
      none.threadHere();
      none.block(500);
      MP_CHECK(!none.open(), "a system without hints: nothing opens");
    }

    Phone phone;
    g_phone = &phone;
    std::atomic<int> lines{0};
    BlockHints h{phoneSystem()};
    h.log = [&](const std::string&) { ++lines; };
    std::atomic<bool> play{true};
    std::atomic<int> workers{0}, named{0}, permille{300};
    std::vector<std::thread> threads;
    const auto worker = [&] {
      threads.emplace_back([&] {
        ++workers;
        for (int seen = 0; play; std::this_thread::sleep_for(1ms))
          if (seen != named) {
            seen = named;
            h.threadHere();
            h.threadHere();  // a hook may run twice
          }
      });
    };
    for (int i = 0; i < 3; ++i) worker();
    ++named;
    h.setBlockTime(0.008);
    h.setOn(true);
    std::this_thread::sleep_for(120ms);
    MP_CHECK(phone.newest() == nullptr, "no block yet: the audio thread is not known, and no session opens");
    std::thread audio([&] {
      for (; play; std::this_thread::sleep_for(200us)) h.block(permille);
    });
    MP_CHECK(within(20s, [&] { return h.open() && phone.newest()->threads.size() == 4; }),
             "a session with the three render threads and the audio thread");
    Phone::Session* a = phone.newest();
    MP_CHECK(std::set<int32_t>(a->threads.begin(), a->threads.end()).size() == 4, "each thread once");
    MP_CHECK(a->target == 8000000 * int64_t{BlockHints::kTargetPermille} / 1000,
             "a block may take " + std::to_string(a->target) + " ns");
    MP_CHECK(within(20s, [&] { return a->reports > 20 && a->last == 2400000; }), "every block is reported, 2.4 ms");
    permille = 900;
    MP_CHECK(within(20s, [&] { return a->last == 7200000; }), "and a longer one, 7.2 ms");
    permille = 0;
    std::this_thread::sleep_for(5ms);
    const int quiet = a->reports;
    std::this_thread::sleep_for(20ms);
    MP_CHECK(a->reports <= quiet + 1, "a block of no time says nothing: the system takes only positive ones");
    permille = 300;

    // Another block length, then more threads: a session of its own each.
    h.setBlockTime(0.002);
    MP_CHECK(within(20s, [&] { return phone.newest()->target == 900000; }), "a shorter block: a shorter time");
    h.forgetThreads();
    for (int i = 0; i < 2; ++i) worker();
    ++named;
    MP_CHECK(within(20s, [&] { return phone.newest()->threads.size() == 6; }), "two threads more: six in the session");
    MP_CHECK(within(20s, [&] { return phone.openNow() == 1; }), "and only the last session stays open");
    MP_CHECK(lines == 1, "one line for the log, " + std::to_string(lines.load()));

    // Off and on, and the block length changed, while the audio thread plays.
    for (int i = 0; i < 20; ++i) {
      h.setOn(i % 2 == 1);
      h.setBlockTime(0.002 + 0.001 * (i % 3));
    }
    MP_CHECK(within(20s, [&] { return h.open(); }), "on again");
    h.setOn(false);
    MP_CHECK(!h.open() && phone.openNow() == 0, "off: every session is closed");
    MP_CHECK(phone.late == 0, "no block was reported to a closed session");

    // A device that has the calls and takes no session.
    phone.takesNone = true;
    const int before = lines;
    h.setOn(true);
    MP_CHECK(within(20s, [&] { return lines == before + 1; }), "a line says so");
    MP_CHECK(!h.open(), "and nothing is open");
    play = false;
    audio.join();
    for (auto& t : threads) t.join();
  }
};
static BlockHintsTest g_blockHints;

}  // namespace

#endif
