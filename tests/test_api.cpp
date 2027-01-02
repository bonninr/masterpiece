// The control API (protocol/control.yaml): the model on a small organ, then
// the same over HTTP, with the event stream and the permissions.
#ifdef MP_TEST_HAS_API
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#include <httplib.h>

#include "MpTest.h"
#include "../src/mp_api/ApiServer.h"
#include "../src/mp_api/ControlModel.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using mp::test::Category;
using namespace mp::api;

juce::var body(const httplib::Result& r) { return r ? juce::JSON::parse(juce::String(r->body)) : juce::var(); }

juce::File fixture() { return juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/m24.expression.Organ_Hauptwerk_xml"); }

int findSwitch(ControlModel& m, const char* name) {
  Error e;
  const juce::var list = m.list(Type::Switch, e);
  for (const auto& item : *list["items"].getArray())
    if (item["name"].toString() == name) return static_cast<int>(item["index"]);
  return -1;
}

class ControlModelTest final : public mp::test::Test {
public:
  ControlModelTest() : Test("functional.api.model", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    ControlModel m(proc);
    MP_CHECK(m.session() == 0 && m.count(Type::Switch) == 0, "before an organ, nothing to list");
    MP_CHECK(proc.loadOrgan(fixture(), 0, true).ok, "the organ loads");
    MP_CHECK(m.session() == 1, "the load is a new session");

    MP_CHECK(m.count(Type::Switch) == 3, "the organ's three switches");
    const int trem = findSwitch(m, "Swell Tremulant");
    const int blower = findSwitch(m, "Blower");
    MP_CHECK(trem >= 0 && blower >= 0, "found by name");
    Error e;
    MP_CHECK(m.describe(Type::Switch, trem, e)["role"].toString() == "tremulant", "a tremulant's switch says so");
    MP_CHECK(m.describe(Type::Switch, blower, e)["role"].toString() == "other", "the blower is another switch");

    int v = 1;
    MP_CHECK(m.set(Type::Switch, trem, v) == Error::None && v == 1, "drawn");
    int read = 0;
    MP_CHECK(m.get(Type::Switch, trem, read, e) && read == 1, "and read back");
    v = 2;
    MP_CHECK(m.set(Type::Switch, trem, v) == Error::None && v == 0, "2 toggles it off again");
    v = 5;
    MP_CHECK(m.set(Type::Switch, trem, v) == Error::BadValue, "a switch has no 5");
    v = 1;
    MP_CHECK(m.set(Type::Switch, 99, v) == Error::OutOfRange, "no switch 99");

    MP_CHECK(m.count(Type::Control) > 0, "the controls are listed");
    v = 64;
    MP_CHECK(m.set(Type::Control, 0, v) == Error::None && v == 64, "a shoe moves");
    v = 200;
    MP_CHECK(m.set(Type::Control, 0, v) == Error::BadValue, "past 127 is refused");

    MP_CHECK(m.setProgram(ProgramProp::Transpose, 2) == Error::None && proc.transpose() == 2, "transposed by the program");
    MP_CHECK(m.setProgram(ProgramProp::Transpose, 20) == Error::BadValue, "within the range only");
    MP_CHECK(m.setProgram(ProgramProp::SoundingVoices, 1) == Error::ReadOnly, "a reading cannot be set");
    MP_CHECK(m.press(Type::Eqpreset, 2) == Error::None && proc.currentVoicingEqPreset() == 3,
             "the third preset, Chiff, is recalled");
    int eqPreset = -2;
    MP_CHECK(m.get(Type::Program, static_cast<int>(ProgramProp::EqPreset), eqPreset, e) && eqPreset == 2,
             "and the program says which");
    // The sequencer's frame is the number the player sees, from 000.
    int frame = -1;
    MP_CHECK(m.get(Type::Program, static_cast<int>(ProgramProp::StepperFrame), frame, e) && frame == 0,
             "before the first frame reads 000");
    MP_CHECK(m.setProgram(ProgramProp::Setter, 1) == Error::None, "the setter is on");
    MP_CHECK(m.setProgram(ProgramProp::StepperFrame, 2) == Error::None && proc.playerCombinations().frame() == 3,
             "frame 002 is the third frame");
    MP_CHECK(m.get(Type::Program, static_cast<int>(ProgramProp::StepperFrame), frame, e) && frame == 2,
             "and reads back as 002");
    MP_CHECK(m.setProgram(ProgramProp::StepperFrame, 0) == Error::None && proc.playerCombinations().frame() == 1 &&
                 m.get(Type::Program, static_cast<int>(ProgramProp::StepperFrame), frame, e) && frame == 0,
             "frame 000 is the first");
    MP_CHECK(m.setProgram(ProgramProp::StepperFrame, 999) == Error::BadValue, "the last frame is 998");
    MP_CHECK(m.setProgram(ProgramProp::Setter, 0) == Error::None, "the setter is off again");
    MP_CHECK(m.press(Type::Command, static_cast<int>(Command::Panic)) == Error::None, "panic");
    MP_CHECK(m.press(Type::Command, static_cast<int>(Command::PowerOff)) == Error::NotAllowed &&
                 m.press(Type::Command, static_cast<int>(Command::Quit)) == Error::NotAllowed,
             "quitting and shutting down are refused unless the player allowed them");
    MP_CHECK(static_cast<int>(m.list(Type::Switch, e, true)["listed"]) == 3 &&
                 static_cast<int>(m.list(Type::Switch, e)["listed"]) == 3,
             "an organ with no console pictures shows every switch either way");
    MP_CHECK(m.count(Type::Temperament) > 1, "the organ's own temperament and the library's");
    MP_CHECK(m.count(Type::Rank) == static_cast<int>(proc.organModel().ranks.size()), "every rank");
    if (m.count(Type::Rank) > 0) {
      v = -35;
      MP_CHECK(m.set(Type::Rank, 0, v) == Error::None && v == -35, "a rank's level set");
      const auto rankId = static_cast<mp::Id>(static_cast<juce::int64>(m.describe(Type::Rank, 0, e)["odfId"]));
      MP_CHECK(std::fabs(proc.voicing().live().rank(rankId).gainDb + 3.5f) < 0.01f, "and the voicing has it");
      v = 500;
      MP_CHECK(m.set(Type::Rank, 0, v) == Error::BadValue, "within -24 and +12 dB");
    }
    MP_CHECK(m.count(Type::Note) == m.count(Type::Keyboard) * 128, "every key of every keyboard");
    size_t pipes = 0;
    for (const auto& [id, rank] : proc.organModel().ranks) pipes += rank.pipes.size();
    MP_CHECK(m.count(Type::Pipe) == static_cast<int>(pipes), "every pipe of every rank");
    MP_CHECK(m.count(Type::Enclosure) == static_cast<int>(proc.organModel().enclosures.size()) &&
                 m.count(Type::Enclosure) == 2,
             "the swell box and the empty box");
    MP_CHECK(m.count(Type::Tremulant) == static_cast<int>(proc.organModel().tremulants.size()),
             "every tremulant");
    if (m.count(Type::Tremulant) > 0) {
      v = 1;
      int now = 0;
      MP_CHECK(m.set(Type::Tremulant, 0, v) == Error::None && m.get(Type::Tremulant, 0, now, e) && now == 1,
               "a tremulant started from its own object");
      v = 0;
      m.set(Type::Tremulant, 0, v);
    }
    MP_CHECK(m.count(Type::Windchest) == static_cast<int>(proc.organModel().wind.size()), "every windchest");
    MP_CHECK(m.count(Type::Route) == m.count(Type::Rank), "a route per rank");
    if (m.count(Type::Route) > 0) {
      int output = 0;
      MP_CHECK(m.get(Type::Route, 0, output, e) && output >= 1, "a rank plays through an output, from 1");
      v = proc.mixBusCount() + 1;
      MP_CHECK(m.set(Type::Route, 0, v) == Error::BadValue, "only to an output or a group the mixer has");
      v = juce::jmax(1, proc.mixBusCount());
      int now = 0;
      MP_CHECK(m.set(Type::Route, 0, v) == Error::None && m.get(Type::Route, 0, now, e) && now == v,
               "routed to the last output and read back");
      MP_CHECK(m.describe(Type::Route, 0, e)["rank"].toString() == "0", "the route names its rank");
      MP_CHECK(m.describe(Type::Route, 0, e)["to"].toString() ==
                   "Output " + juce::String(proc.mixBusAt(v - 1).value),
               "and the output it plays through");
      // A speaker group counts after the outputs.
      mp::BusGroup group;
      group.groupId = 1;
      group.members = {proc.mixBusAt(0)};
      proc.setSpeakerGroups({group});
      v = proc.mixBusCount() + 1;
      MP_CHECK(m.set(Type::Route, 0, v) == Error::None && m.get(Type::Route, 0, now, e) && now == v,
               "routed to the speaker group and read back");
      bool inGroup = false;
      for (const auto& [id, r] : proc.mixer().rankRoutings)
        if (const int* g = std::get_if<int>(&r.perspectives[0].dest); g != nullptr && *g == 1) inGroup = true;
      MP_CHECK(inGroup, "the mixer has a rank routed to the group");
      MP_CHECK(m.describe(Type::Route, 0, e)["to"].toString() == "Speaker group 1", "named as the mixer names it");
      v = proc.mixBusCount() + 2;
      MP_CHECK(m.set(Type::Route, 0, v) == Error::BadValue, "only to a group the mixer has");
      proc.setSpeakerGroups({});
    }
    MP_CHECK(m.setProgram(ProgramProp::RoomWet, 40) == Error::None, "the room's wet share");
    int wet = 0;
    MP_CHECK(m.get(Type::Program, static_cast<int>(ProgramProp::RoomWet), wet, e) && wet == 40, "read back");
    // A tempo from the API is kept with the general settings: the save tick
    // writes it, with the metronome's tab closed.
    proc.saveGlobalIfDirty();
    MP_CHECK(m.setProgram(ProgramProp::MetronomeTempo, 96) == Error::None, "the metronome's tempo");
    MP_CHECK(proc.saveGlobalIfDirty(), "the save tick writes the tempo");

    // What a general holds: the tremulant drawn, stored in general 1.
    if (m.count(Type::General) > 0) {
      v = 1;
      m.set(Type::Switch, trem, v);
      proc.setCaptureMode(true);
      proc.pressGeneral(1);
      proc.setCaptureMode(false);
      const juce::var general = m.describe(Type::General, 0, e);
      bool holdsTrem = false;
      if (const auto* list = general["holds"].getArray())
        for (const auto& i : *list) holdsTrem = holdsTrem || static_cast<int>(i) == trem;
      MP_CHECK(static_cast<bool>(general["set"]) && holdsTrem, "a stored general says which switches it draws");
      v = 0;
      m.set(Type::Switch, trem, v);
    }

    // Changes, whatever made them.
    std::vector<ControlModel::Change> changes;
    m.poll(changes, true);  // the first look after a load
    changes.clear();
    proc.setSwitchEngaged(3, true);  // the window or MIDI, not the API
    m.poll(changes, true);
    bool seen = false;
    for (const auto& c : changes) seen = seen || (c.type == Type::Switch && c.index == blower && c.value == 1);
    MP_CHECK(seen, "a switch moved elsewhere is reported");
    changes.clear();
    m.poll(changes, true);
    MP_CHECK(changes.empty(), "and only once");
  }
};
static ControlModelTest g_controlModel;

class ApiHttpTest final : public mp::test::Test {
public:
  ApiHttpTest() : Test("functional.api.http", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(fixture(), 0, true).ok, "the organ loads");
    ApiServer server(proc);
    server.setExecutor([](std::function<void()> fn) { fn(); });
    ServerSettings s;
    s.enabled = true;
    s.port = 0;
    s.loopbackOnly = true;
    juce::String error;
    MP_CHECK(server.apply(s, error) && server.running() && server.port() > 0, "the server starts on a free port");

    httplib::Client cli("127.0.0.1", server.port());
    cli.set_read_timeout(5, 0);
    auto r = cli.Get("/api/v1");
    MP_CHECK(r && r->status == 200 && static_cast<int>(body(r)["session"]) == 1, "identify, with the session");
    r = cli.Get("/api/v1/switches");
    MP_CHECK(r && r->status == 200 && r->body.find("Swell Tremulant") != std::string::npos, "the switches with their names");
    r = cli.Get("/api/v1/nonsense");
    MP_CHECK(r && r->status == 404 && body(r)["error"].toString() == "unknown-type", "an unknown type is named");

    // The event stream, read on a thread of its own.
    std::atomic<bool> gotHello{false}, gotChange{false};
    std::thread reader([&] {
      httplib::Client ev("127.0.0.1", server.port());
      ev.set_read_timeout(5, 0);
      std::string seen;
      ev.Get("/api/v1/events?types=switches", [&](const char* data, size_t n) {
        seen.append(data, n);
        if (seen.find("event: hello") != std::string::npos) gotHello = true;
        if (seen.find("event: change") != std::string::npos && seen.find("switch") != std::string::npos) gotChange = true;
        return !gotChange.load();
      });
    });
    // A failed check throws: the reader is joined on every way out.
    struct Join {
      std::thread& t;
      ~Join() {
        if (t.joinable()) t.join();
      }
    } join{reader};
    for (int i = 0; i < 100 && !gotHello; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    MP_CHECK(gotHello.load(), "the stream says hello");
    server.pollNow();  // the first look after a load

    r = cli.Put("/api/v1/switches/0/value", "{\"value\": 1}", "text/plain");
    MP_CHECK(r && r->status == 400, "a change not sent as JSON is refused");
    r = cli.Put("/api/v1/switches/0/value", "{\"value\": \"toggle\"}", "application/json");
    MP_CHECK(r && r->status == 200 && static_cast<int>(body(r)["value"]) == 1, "toggled on over HTTP");
    server.pollNow();
    for (int i = 0; i < 100 && !gotChange; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    MP_CHECK(gotChange.load(), "and every subscriber hears of it");

    r = cli.Post("/api/v1/commands/0/press", "{}", "application/json");
    MP_CHECK(r && r->status == 200, "a command is pressed");
    r = cli.Get("/api/v1/switches/values");
    MP_CHECK(r && r->status == 200 && body(r)["values"].isArray(), "a dump");
    r = cli.Get("/");
    MP_CHECK(r && r->status == 200 && r->body.find("<title>Masterpiece</title>") != std::string::npos,
             "the web console is served");
    // Firefox may send a cookie holding %0A, a header value as any other (#1278).
    r = cli.Get("/", httplib::Headers{{"Cookie", "test=hello%0Aworld"}});
    MP_CHECK(r && r->status == 200, "a cookie holding %0A is no bad request");
    r = cli.Get("/api/v1/openapi.json");
    MP_CHECK(r && r->status == 200 && r->body.find("\"openapi\"") != std::string::npos, "and the API description");

    // A token, then read only.
    s.token = "organist";
    server.apply(s, error);
    r = cli.Put("/api/v1/switches/0/value", "{\"value\": 0}", "application/json");
    MP_CHECK(r && r->status == 403, "a change without the token is refused");
    httplib::Headers auth{{"Authorization", "Bearer organist"}};
    r = cli.Put("/api/v1/switches/0/value", auth, "{\"value\": 0}", "application/json");
    MP_CHECK(r && r->status == 200, "and allowed with it");
    s.allowChanges = false;
    server.apply(s, error);
    r = cli.Put("/api/v1/switches/0/value", auth, "{\"value\": 1}", "application/json");
    MP_CHECK(r && r->status == 403, "read only refuses every change");
    r = cli.Get("/api/v1/switches/0/value");
    MP_CHECK(r && r->status == 200, "and still answers reads");

    server.stop();
    MP_CHECK(!server.running(), "stopped");
  }
};
static ApiHttpTest g_apiHttp;

// Connections that open and send nothing, as a crowd of phones or a hostile
// client leaves them: the server still answers a request at once.
class ApiIdleConnectionsTest final : public mp::test::Test {
public:
  ApiIdleConnectionsTest() : Test("functional.api.idle-connections", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(fixture(), 0, true).ok, "the organ loads");
    ApiServer server(proc);
    server.setExecutor([](std::function<void()> fn) { fn(); });
    ServerSettings s;
    s.enabled = true;
    s.port = 0;
    s.loopbackOnly = true;
    juce::String error;
    MP_CHECK(server.apply(s, error) && server.running(), "the server starts");

    std::vector<std::unique_ptr<juce::StreamingSocket>> idle;
    for (int i = 0; i < 100; ++i) {
      auto socket = std::make_unique<juce::StreamingSocket>();
      if (socket->connect("127.0.0.1", server.port(), 1000)) idle.push_back(std::move(socket));
    }
    MP_CHECK(idle.size() == 100, "100 connections open and send nothing");

    httplib::Client cli("127.0.0.1", server.port());
    cli.set_read_timeout(30, 0);
    const auto t0 = std::chrono::steady_clock::now();
    const auto r = cli.Get("/api/v1");
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    MP_CHECK(r && r->status == 200, "a request beside them is answered");
    MP_CHECK(ms < 4000, "within 4 s; it took " + std::to_string(ms) + " ms");
    idle.clear();
    server.stop();
  }
};
static ApiIdleConnectionsTest g_apiIdleConnections;

// The favourite organs, listed and loaded from a client (#1097): there with no
// organ loaded, names only over the network, a press asks the program to open it.
class ApiOrgansTest final : public mp::test::Test {
public:
  ApiOrgansTest() : Test("functional.api.organs", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    ControlModel m(proc);
    Error e;
    MP_CHECK(m.count(Type::Organ) == mp::kFavouriteSlots, "one object per favourite slot");
    MP_CHECK(static_cast<int>(m.list(Type::Organ, e)["listed"]) == 0 && e == Error::None,
             "no favourites, none listed, with no organ loaded");

    const juce::File gone = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-no-such-drive")
                                .getChildFile("Gone.Organ_Hauptwerk_xml");
    proc.favourites().organs.set(3, {"Test organ", fixture().getFullPathName().toStdString()});
    proc.favourites().organs.set(5, {"Unplugged organ", gone.getFullPathName().toStdString()});
    const juce::var list = m.list(Type::Organ, e);
    MP_CHECK(static_cast<int>(list["listed"]) == 2 && list["items"][0]["name"].toString() == "Test organ" &&
                 static_cast<int>(list["items"][0]["index"]) == 2 && static_cast<int>(list["items"][1]["index"]) == 4,
             "the two favourites, by slot - 1");
    MP_CHECK(!juce::JSON::toString(list).contains(fixture().getFileName()), "no file names or paths");
    int v = -1;
    MP_CHECK(m.get(Type::Organ, 2, v, e) && v == 0, "not loaded yet");

    MP_CHECK(m.press(Type::Organ, 2) == Error::NotAllowed, "refused while the program takes no load requests");
    juce::File asked;
    proc.onLoadOrganRequest = [&asked](const juce::File& f) { asked = f; };
    MP_CHECK(m.press(Type::Organ, 0) == Error::NoOrgan && asked == juce::File(), "an empty slot opens nothing");
    MP_CHECK(m.press(Type::Organ, 4) == Error::NoOrgan && asked == juce::File(), "nor one whose file is not there");
    MP_CHECK(m.press(Type::Organ, 64) == Error::OutOfRange, "64 slots");
    MP_CHECK(m.press(Type::Organ, 2) == Error::None && asked == fixture(), "a favourite's file is asked for");

    // The program opens it; the favourite then reads 1.
    MP_CHECK(proc.loadOrgan(fixture(), 0, true).ok, "the organ loads");
    MP_CHECK(m.get(Type::Organ, 2, v, e) && v == 1, "the loaded favourite reads 1");
    MP_CHECK(m.get(Type::Organ, 4, v, e) && v == 0, "the other 0");

    ApiServer server(proc);
    server.setExecutor([](std::function<void()> fn) { fn(); });
    ServerSettings s;
    s.enabled = true;
    s.port = 0;
    s.loopbackOnly = true;
    juce::String error;
    MP_CHECK(server.apply(s, error) && server.running(), "the server starts");
    httplib::Client cli("127.0.0.1", server.port());
    cli.set_read_timeout(5, 0);
    auto r = cli.Get("/api/v1/organs");
    MP_CHECK(r && r->status == 200 && r->body.find("Test organ") != std::string::npos &&
                 r->body.find(fixture().getFileName().toStdString()) == std::string::npos,
             "listed over HTTP, by name only");
    asked = juce::File();
    r = cli.Post("/api/v1/organs/2/press", "{}", "application/json");
    MP_CHECK(r && r->status == 200 && asked == fixture(), "pressed over HTTP");
    r = cli.Post("/api/v1/organs/4/press", "{}", "application/json");
    MP_CHECK(r && r->status == 409 && body(r)["error"].toString() == "no-organ", "a missing file answers no-organ");
    s.allowChanges = false;
    server.apply(s, error);
    asked = juce::File();
    r = cli.Post("/api/v1/organs/2/press", "{}", "application/json");
    MP_CHECK(r && r->status == 403 && asked == juce::File(), "read only opens nothing");
    server.stop();
    proc.onLoadOrganRequest = nullptr;
  }
};
static ApiOrgansTest g_apiOrgans;

// A request hands its work to the message thread and answers busy when that
// thread is held up, as it is at the end of a long organ load. The work still
// queued must then never run: it writes into the request's own variables,
// which are gone, and the program crashed when the thread came free.
class ApiLateAnswerTest final : public mp::test::Test {
public:
  ApiLateAnswerTest() : Test("functional.api.late-answer", Category::Functional) {}
  void run() override {
    const std::atomic<bool> running{false};
    std::vector<std::function<void()>> queue;
    const auto toQueue = [&queue](std::function<void()> call) {
      queue.push_back(std::move(call));
      return true;
    };

    // Held up past the wait: busy, and the late call does nothing.
    auto ran = std::make_shared<int>(0);
    MP_CHECK(!ApiServer::runAndWait(toQueue, [ran] { ++*ran; }, 50, running),
             "a request the message thread does not reach in time answers busy");
    MP_CHECK(queue.size() == 1, "its work is still queued");
    queue.front()();
    MP_CHECK(*ran == 0, "and does not run when the thread comes free");
    queue.clear();

    // On time: the work runs and the request sees what it wrote.
    int value = 0;
    std::thread thread;
    const auto onThread = [&thread](std::function<void()> call) {
      thread = std::thread([call = std::move(call)] {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        call();
      });
      return true;
    };
    MP_CHECK(ApiServer::runAndWait(onThread, [&value] { value = 7; }, 2000, running) && value == 7,
             "work done in time is answered");
    thread.join();

    // Started before the wait ends and still running after: seen out, so the
    // request's variables outlive it.
    value = 0;
    // The wait begins once the work has: a busy computer may take longer than
    // the wait to start a thread.
    std::atomic<bool> begun{false};
    const auto atOnce = [&thread, &begun](std::function<void()> call) {
      thread = std::thread([call = std::move(call)] { call(); });
      while (!begun) std::this_thread::yield();
      return true;
    };
    const auto start = std::chrono::steady_clock::now();
    const bool done = ApiServer::runAndWait(
        atOnce,
        [&value, &begun] {
          begun = true;
          std::this_thread::sleep_for(std::chrono::milliseconds(200));
          value = 9;
        },
        20, running);
    const auto waited = std::chrono::steady_clock::now() - start;
    thread.join();
    MP_CHECK(done && value == 9, "work already running is waited for");
    MP_CHECK(waited >= std::chrono::milliseconds(190), "to its end");

    // Stopping: busy at once, and the queued work is dropped.
    const std::atomic<bool> stopping{true};
    *ran = 0;
    MP_CHECK(!ApiServer::runAndWait(toQueue, [ran] { ++*ran; }, 5000, stopping), "a stop answers busy");
    queue.front()();
    MP_CHECK(*ran == 0, "and drops the queued work");
    queue.clear();

    // Refused by the queue: busy.
    MP_CHECK(!ApiServer::runAndWait([](std::function<void()>) { return false; }, [] {}, 50, running),
             "work the queue refuses answers busy");
  }
};
static ApiLateAnswerTest g_apiLateAnswer;

// A GrandOrgue stop worked through an "And" of a switch already on (the
// blower) and its drawstop: one click on the drawstop draws it, and the stop
// follows the blower both ways (#1438).
class GoAndSwitchFollowsInputsTest final : public mp::test::Test {
public:
  GoAndSwitchFollowsInputsTest() : Test("functional.go.and-switch-follows-inputs", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\r\nChurchName=AndGate\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfRanks=1\r\n"
        "NumberOfSwitches=2\r\nNumberOfWindchestGroups=1\r\nNumberOfPanels=1\r\n"
        "[WindchestGroup001]\r\nName=W\r\n"
        "[Switch001]\r\nName=Blower\r\nDefaultToEngaged=Y\r\nDisplayed=N\r\n"
        "[Switch002]\r\nName=Principal\r\nDisplayed=Y\r\n"
        "[Rank001]\r\nName=P\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=1\r\nPipe001=p.wav\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=1\r\nNumberOfAccessibleKeys=1\r\n"
        "FirstAccessibleKeyMIDINoteNumber=36\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "[Stop001]\r\nName=Principal\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=1\r\n"
        "Function=And\r\nSwitchCount=2\r\nSwitch001=001\r\nSwitch002=002\r\n"
        "[Panel001]\r\nName=Jamb\r\nHasPedals=N\r\nNumberOfManuals=0\r\n"
        "NumberOfSwitches=1\r\nSwitch001=002\r\n";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-go-and-switch");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("andgate.organ");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      const mp::Id stop = 2001;
      MP_CHECK(!proc.stopEngaged(stop), "the stop starts off");
      proc.setSwitchEngaged(8002, true);
      MP_CHECK(proc.stopEngaged(stop), "one click on the drawstop draws it, the blower on");
      proc.setSwitchEngaged(8001, false);
      MP_CHECK(!proc.stopEngaged(stop), "the blower off takes it back");
      proc.setSwitchEngaged(8001, true);
      MP_CHECK(proc.stopEngaged(stop), "and on again draws it, the drawstop still out");
      proc.setSwitchEngaged(8002, false);
      MP_CHECK(!proc.stopEngaged(stop), "the drawstop in puts it off");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static GoAndSwitchFollowsInputsTest g_goAndSwitchFollowsInputs;

// GrandOrgue "And" and "Or" switches whatever the order of their inputs:
// Alessandria names the drawstop first and the Blower second, and every stop
// opened at load, its drawstop in (#1491). An Or of two switches off stays
// off, and follows either input.
class GoLogicSwitchOrderTest final : public mp::test::Test {
public:
  GoLogicSwitchOrderTest() : Test("functional.go.logic-switch-order", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\r\nChurchName=LogicOrder\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfRanks=1\r\n"
        "NumberOfSwitches=4\r\nNumberOfWindchestGroups=1\r\nNumberOfPanels=1\r\n"
        "[WindchestGroup001]\r\nName=W\r\n"
        "[Switch001]\r\nName=Principal\r\nDisplayed=Y\r\n"
        "[Switch002]\r\nName=Blower\r\nDefaultToEngaged=Y\r\nDisplayed=N\r\n"
        "[Switch003]\r\nName=Not Tremulant\r\nDefaultToEngaged=Y\r\nDisplayed=N\r\n"
        "[Switch004]\r\nName=Flute\r\nDisplayed=Y\r\n"
        "[Rank001]\r\nName=P\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=1\r\nPipe001=p.wav\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=1\r\nNumberOfAccessibleKeys=1\r\n"
        "FirstAccessibleKeyMIDINoteNumber=36\r\nNumberOfStops=2\r\nStop001=1\r\nStop002=2\r\n"
        "[Stop001]\r\nName=Principal\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=1\r\n"
        "Function=And\r\nSwitchCount=3\r\nSwitch001=001\r\nSwitch002=002\r\nSwitch003=003\r\n"
        "[Stop002]\r\nName=Either\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=1\r\n"
        "Function=Or\r\nSwitchCount=2\r\nSwitch001=001\r\nSwitch002=004\r\n"
        "[Panel001]\r\nName=Jamb\r\nHasPedals=N\r\nNumberOfManuals=0\r\n"
        "NumberOfSwitches=2\r\nSwitch001=001\r\nSwitch002=004\r\n";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-go-logic-order");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("logicorder.organ");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      const mp::Id principal = 2001, either = 2002;
      MP_CHECK(!proc.stopEngaged(principal), "the And starts off, its drawstop in and the Blower on");
      MP_CHECK(!proc.stopEngaged(either), "the Or starts off, both inputs off");
      proc.setSwitchEngaged(8001, true);
      MP_CHECK(proc.stopEngaged(principal), "the drawstop out draws the And");
      MP_CHECK(proc.stopEngaged(either), "and the Or");
      proc.setSwitchEngaged(8003, false);
      MP_CHECK(!proc.stopEngaged(principal), "the third input off takes the And back");
      proc.setSwitchEngaged(8003, true);
      MP_CHECK(proc.stopEngaged(principal), "and on again draws it");
      proc.setSwitchEngaged(8002, false);
      MP_CHECK(!proc.stopEngaged(principal), "the Blower off takes it back");
      proc.setSwitchEngaged(8002, true);
      proc.setSwitchEngaged(8004, true);
      proc.setSwitchEngaged(8001, false);
      MP_CHECK(!proc.stopEngaged(principal), "the drawstop in puts the And off");
      MP_CHECK(proc.stopEngaged(either), "the Or holds on its other input");
      proc.setSwitchEngaged(8004, false);
      MP_CHECK(!proc.stopEngaged(either), "both inputs off put the Or off");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static GoLogicSwitchOrderTest g_goLogicSwitchOrder;

// A saved state on a GrandOrgue set holds the switches the player draws: a
// Function gate follows them. An earlier save that recorded the gates on
// held Alessandria's Recitativo and Tuba drawn at every start (#1573).
class GoSavedStateGatesTest final : public mp::test::Test {
public:
  GoSavedStateGatesTest() : Test("functional.go.saved-state-gates", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\r\nChurchName=SavedGates\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfRanks=1\r\n"
        "NumberOfSwitches=3\r\nNumberOfWindchestGroups=1\r\nNumberOfPanels=1\r\n"
        "[WindchestGroup001]\r\nName=W\r\n"
        "[Switch001]\r\nName=Principal\r\nDisplayed=Y\r\n"
        "[Switch002]\r\nName=Blower\r\nDefaultToEngaged=Y\r\nDisplayed=N\r\n"
        "[Switch003]\r\nName=Not Tremulant\r\nDefaultToEngaged=Y\r\nDisplayed=N\r\n"
        "[Rank001]\r\nName=P\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=1\r\nPipe001=p.wav\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=1\r\nNumberOfAccessibleKeys=1\r\n"
        "FirstAccessibleKeyMIDINoteNumber=36\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "[Stop001]\r\nName=Principal\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=1\r\n"
        "Function=And\r\nSwitchCount=3\r\nSwitch001=001\r\nSwitch002=002\r\nSwitch003=003\r\n"
        "[Panel001]\r\nName=Jamb\r\nHasPedals=N\r\nNumberOfManuals=0\r\n"
        "NumberOfSwitches=1\r\nSwitch001=001\r\n";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-go-saved-gates");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("savedgates.organ");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    const mp::Id principal = 2001, drawstop = 8001;
    mp::MasterpieceProcessor probe;
    const juce::File settings = probe.settingsFileFor(file);
    settings.deleteFile();
    std::vector<mp::Id> gates;
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      for (const auto& [id, sw] : proc.organModel().switches)
        if (sw.computed) gates.push_back(id);
      MP_CHECK(!gates.empty(), "the And's gates are marked computed");
      proc.setSwitchEngaged(drawstop, true);
      MP_CHECK(proc.stopEngaged(principal), "the drawstop draws the stop");
      MP_CHECK(proc.saveCurrentState(), "the state saves");
      const juce::String text = settings.loadFileAsString();
      for (mp::Id g : gates)
        MP_CHECK(!text.contains("state " + juce::String(g) + " "), "a gate is left out of the saved state");
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads again");
      MP_CHECK(proc.stopEngaged(principal), "the saved drawstop draws the stop again");
      proc.setSwitchEngaged(drawstop, false);
      MP_CHECK(proc.saveCurrentState(), "the state saves with the drawstop in");
    }
    // A file an earlier version wrote: the gates recorded on.
    juce::String text = settings.loadFileAsString();
    for (mp::Id g : gates) text << "state " << juce::String(g) << " 1\n";
    settings.replaceWithText(text);
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads with the old file");
      MP_CHECK(!proc.switchEngaged(drawstop), "the drawstop stays in");
      MP_CHECK(!proc.stopEngaged(principal), "the stop stays off, its gates recorded on");
      for (mp::Id g : gates) MP_CHECK(!proc.switchEngaged(g), "each gate follows its inputs");
    }
    settings.deleteFile();
    dir.deleteRecursively();
  }
};
static GoSavedStateGatesTest g_goSavedStateGates;

// The console's switches on a GrandOrgue set: a stop drawn on two panels is
// listed once, and a stop worked through an "And" lists its drawstop, with
// the undrawn switch named first (#570).
class ApiHelperSwitchesTest final : public mp::test::Test {
public:
  ApiHelperSwitchesTest() : Test("functional.api.helper-switches", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\r\nChurchName=Helpers\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfRanks=1\r\n"
        "NumberOfSwitches=2\r\nNumberOfWindchestGroups=1\r\nNumberOfPanels=1\r\n"
        "[WindchestGroup001]\r\nName=W\r\n"
        "[Switch001]\r\nName=Blower\r\nDefaultToEngaged=Y\r\nDisplayed=N\r\n"
        "[Switch002]\r\nName=Principal\r\nDisplayed=Y\r\n"
        "[Rank001]\r\nName=P\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=1\r\nPipe001=p.wav\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=1\r\nNumberOfAccessibleKeys=1\r\n"
        "FirstAccessibleKeyMIDINoteNumber=36\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "[Stop001]\r\nName=Principal\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=1\r\n"
        "Function=And\r\nSwitchCount=2\r\nSwitch001=001\r\nSwitch002=002\r\n"
        "[Panel001]\r\nName=Jamb\r\nHasPedals=N\r\nNumberOfManuals=0\r\n"
        "NumberOfSwitches=1\r\nSwitch001=002\r\n";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-api-helper-switches");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("helpers.organ");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      ControlModel m(proc);
      Error e;
      const juce::var list = m.list(Type::Switch, e);
      int principals = 0;
      juce::String names, principalRole;
      for (const auto& item : *list["items"].getArray()) {
        const juce::String name = item["name"].toString();
        names << " [" << name << "]";
        if (name == "Principal") {
          ++principals;
          principalRole = item["role"].toString();
        }
      }
      MP_CHECK(principals == 1, "the drawstop is listed once:" + names.toStdString());
      MP_CHECK(principalRole == "stop", "as the stop it draws: " + principalRole.toStdString());
      MP_CHECK(!names.contains("mirror") && !names.contains("logic"),
               "no copy and no gate is listed:" + names.toStdString());
      const auto& model = proc.organModel();
      const auto stop = model.stops.find(2001);
      MP_CHECK(stop != model.stops.end(), "the stop is there");
      if (stop != model.stops.end())
        MP_CHECK(proc.playerSwitchFor(stop->second.controllingSwitchId) == 8002,
                 "the stop's knob is its drawstop, the blower named first notwithstanding");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static ApiHelperSwitchesTest g_apiHelperSwitches;

// A general drawn on the console and again on a panel: the second drawing
// springs back as the piston does. Latched, Begard's "Appel d'anches" on its
// jamb stayed in after one press, and the console's piston with it.
class GoPistonMirrorTest final : public mp::test::Test {
public:
  GoPistonMirrorTest() : Test("functional.grandorgue.piston-mirror-springs-back", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\r\nChurchName=Mirrors\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfRanks=1\r\n"
        "NumberOfWindchestGroups=1\r\nNumberOfGenerals=1\r\nNumberOfPanels=1\r\n"
        "[WindchestGroup001]\r\nName=W\r\n"
        "[Rank001]\r\nName=P\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=1\r\nPipe001=p.wav\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=1\r\nNumberOfAccessibleKeys=1\r\n"
        "FirstAccessibleKeyMIDINoteNumber=36\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "[Stop001]\r\nName=Principal\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=1\r\n"
        "Displayed=Y\r\n"
        "[General001]\r\nName=Appel\r\nDisplayed=Y\r\nProtected=Y\r\nNumberOfStops=1\r\nStopManual001=1\r\n"
        "StopNumber001=1\r\n"
        "[Panel001]\r\nName=Jamb\r\nHasPedals=N\r\nNumberOfManuals=0\r\nNumberOfGenerals=1\r\nGeneral001=001\r\n"
        "[Panel001General001]\r\nPositionX=10\r\nPositionY=10\r\n";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-go-piston-mirror");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("mirrors.organ");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      const auto& model = proc.organModel();
      int pistons = 0, latched = 0;
      for (const auto& [id, sw] : model.switches)
        if (id == 10001 || sw.name == "__mirror of 10001") {
          ++pistons;
          if (sw.latching) ++latched;
        }
      MP_CHECK(pistons == 2, "the piston is drawn twice, got " + std::to_string(pistons));
      MP_CHECK(latched == 0, "neither drawing latches, " + std::to_string(latched) + " did");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static GoPistonMirrorTest g_goPistonMirror;

// A switch every stop waits on is nobody's knob. Alessandria gates each stop
// on its drawstop and the Blower, which is drawn on the simple jambs, and its
// Tuba, which has no drawstop, on a hidden switch and the Blower. The stop
// list's Tuba moved the Blower, and every stop on the console fell silent
// (#1027, #1046).
class ApiSharedConditionTest final : public mp::test::Test {
public:
  ApiSharedConditionTest() : Test("functional.control.shared-condition-not-a-knob", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\r\nChurchName=Shared\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfRanks=1\r\n"
        "NumberOfSwitches=3\r\nNumberOfWindchestGroups=1\r\nNumberOfPanels=1\r\n"
        "[WindchestGroup001]\r\nName=W\r\n"
        "[Switch001]\r\nName=Blower\r\nDefaultToEngaged=Y\r\nGCState=-1\r\nDisplayed=N\r\n"
        "[Switch002]\r\nName=Principal\r\nDisplayed=Y\r\n"
        "[Switch003]\r\nName=Tuba\r\nDefaultToEngaged=Y\r\nGCState=-1\r\nDisplayed=N\r\n"
        "[Rank001]\r\nName=P\r\nFirstMidiNoteNumber=36\r\nNumberOfLogicalPipes=1\r\nPipe001=p.wav\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=1\r\nNumberOfAccessibleKeys=1\r\n"
        "FirstAccessibleKeyMIDINoteNumber=36\r\nNumberOfStops=2\r\nStop001=1\r\nStop002=2\r\n"
        "[Stop001]\r\nName=Principal\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=1\r\n"
        "Function=And\r\nSwitchCount=2\r\nSwitch001=002\r\nSwitch002=001\r\n"
        "[Stop002]\r\nName=Tuba\r\nNumberOfRanks=1\r\nRank001=1\r\nNumberOfAccessiblePipes=1\r\n"
        "Displayed=N\r\nFunction=And\r\nSwitchCount=2\r\nSwitch001=003\r\nSwitch002=001\r\n"
        "[Panel001]\r\nName=Jamb\r\nHasPedals=N\r\nNumberOfManuals=0\r\n"
        "NumberOfSwitches=2\r\nSwitch001=001\r\nSwitch002=002\r\n";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-shared-condition");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("shared.organ");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      const auto& model = proc.organModel();
      const auto principal = model.stops.find(2001);
      const auto tuba = model.stops.find(2002);
      MP_CHECK(principal != model.stops.end() && tuba != model.stops.end(), "both stops are there");
      if (principal == model.stops.end() || tuba == model.stops.end()) return;
      MP_CHECK(proc.playerSwitchFor(principal->second.controllingSwitchId) == 8002,
               "the Principal's knob is its drawstop");
      MP_CHECK(proc.playerSwitchFor(tuba->second.controllingSwitchId) != 8001,
               "the Blower is not the Tuba's knob");
      MP_CHECK(proc.switchEngaged(8001), "the Blower starts on");
      MP_CHECK(proc.stopEngaged(2002), "the Tuba starts drawn");

      // The stop list's Tuba, off and on: the wind stays.
      proc.setStopEngaged(2002, false);
      MP_CHECK(!proc.stopEngaged(2002), "the stop list puts the Tuba in");
      MP_CHECK(proc.switchEngaged(8001), "and the Blower stays on");
      proc.setStopEngaged(2002, true);
      MP_CHECK(proc.switchEngaged(8001), "the Tuba drawn again leaves the Blower on");

      // The Principal's drawstop still draws the Principal. Sanity: the
      // Blower's own knob still stops it.
      proc.setSwitchEngaged(8002, true);
      MP_CHECK(proc.stopEngaged(2001), "the Principal's drawstop draws the Principal");
      proc.setSwitchEngaged(8001, false);
      MP_CHECK(!proc.stopEngaged(2001), "the Blower's knob still puts the wind out");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static ApiSharedConditionTest g_apiSharedCondition;

// A divisional piston names its division, so a console can group pistons
// that share a name across divisions, as Wildervank's 1 to 5 do (#572).
class ApiPistonDivisionsTest final : public mp::test::Test {
public:
  ApiPistonDivisionsTest() : Test("functional.api.piston-divisions", Category::Functional) {}
  void run() override {
    const std::string organ =
        "[Organ]\r\nChurchName=Divisionals\r\nHasPedals=N\r\nNumberOfManuals=2\r\n"
        "NumberOfGenerals=1\r\nNumberOfDivisionals=2\r\n"
        "[General001]\r\nName=G1\r\nNumberOfStops=1\r\nStopManual001=1\r\nStopNumber001=1\r\n"
        "[Divisional001]\r\nName=1\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "[Divisional002]\r\nName=1\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "[Manual001]\r\nName=Hauptwerk\r\nNumberOfLogicalKeys=3\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
        "NumberOfAccessibleKeys=3\r\nNumberOfStops=1\r\nStop001=1\r\n"
        "NumberOfDivisionals=1\r\nDivisional001=1\r\n"
        "[Manual002]\r\nName=Schwellwerk\r\nNumberOfLogicalKeys=3\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
        "NumberOfAccessibleKeys=3\r\nNumberOfStops=1\r\nStop001=2\r\n"
        "NumberOfDivisionals=1\r\nDivisional001=2\r\n"
        "[Stop001]\r\nName=Principal 8\r\nNumberOfLogicalPipes=1\r\nNumberOfAccessiblePipes=1\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nPipe001=P8\\036.wav\r\n"
        "[Stop002]\r\nName=Viola 8\r\nNumberOfLogicalPipes=1\r\nNumberOfAccessiblePipes=1\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nPipe001=V8\\036.wav\r\n";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-api-piston-divisions");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("divisionals.organ");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      ControlModel m(proc);
      Error e;
      std::vector<std::string> divisionNames;
      const juce::var divisions = m.list(Type::Division, e);
      for (const auto& d : *divisions["items"].getArray())
        divisionNames.push_back(d["name"].toString().toStdString());
      std::vector<std::string> ones;
      int generalDivision = -2;
      std::string listed;
      const juce::var switches = m.list(Type::Switch, e, true);
      for (const auto& item : *switches["items"].getArray()) {
        listed += " [" + item["name"].toString().toStdString() + " " + item["role"].toString().toStdString() + " " +
                  item["division"].toString().toStdString() + "]";
        if (item["role"].toString() != "piston") continue;
        const int d = static_cast<int>(item["division"]);
        if (item["name"].toString() == "1")
          ones.push_back(d >= 0 && d < static_cast<int>(divisionNames.size()) ? divisionNames[static_cast<size_t>(d)]
                                                                              : "none");
        if (item["name"].toString() == "G1") generalDivision = d;
      }
      std::string seen;
      for (const auto& n : ones) seen += " [" + n + "]";
      MP_CHECK(ones.size() == 2 && ones[0] != ones[1] && ones[0] != "none" && ones[1] != "none",
               "each piston 1 names its own division:" + seen + " of" + listed);
      MP_CHECK(generalDivision == -1, "a general names none: " + std::to_string(generalDivision));
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static ApiPistonDivisionsTest g_apiPistonDivisions;

// The same on a definition whose panel pistons work the combinations' own
// switches through the wiring and whose combinations name their division by
// code alone, as Wildervank's do: "CustPg1_Comb piston: PED 01" engages
// switch 201, which fires "Div1 combination 01" (#572).
class ApiLinkedPistonDivisionsTest final : public mp::test::Test {
public:
  ApiLinkedPistonDivisionsTest() : Test("functional.api.linked-piston-divisions", Category::Functional) {}
  void run() override {
    const std::string organ =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><o><a>1</a><b>PED</b></o><o><a>2</a><b>HW</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<o><a>101</a><b>Comb piston: General 01</b><c>101</c><d>N</d></o>"
        "<o><a>201</a><b>Comb piston: PED 01</b><c>201</c><d>N</d></o>"
        "<o><a>10075</a><b>CustPg1_Comb piston: General 01</b><d>N</d></o>"
        "<o><a>10076</a><b>CustPg1_Comb piston: PED 01</b><d>N</d></o></ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\"><o><a>10075</a><b>101</b></o><o><a>10076</a><b>201</b></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Combination\">"
        "<o><a>3073</a><b>General 01</b><c>101</c></o>"
        "<o><a>55681</a><b>Div1 combination 01</b><c>201</c></o></ObjectList></Hauptwerk>";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-api-linked-pistons");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("linked.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      ControlModel m(proc);
      Error e;
      std::vector<std::string> divisionNames;
      const juce::var divisions = m.list(Type::Division, e);
      for (const auto& d : *divisions["items"].getArray())
        divisionNames.push_back(d["name"].toString().toStdString());
      std::map<juce::int64, std::string> divisionOf;
      std::string listed;
      const juce::var switches = m.list(Type::Switch, e, true);
      for (const auto& item : *switches["items"].getArray()) {
        const int d = static_cast<int>(item["division"]);
        const auto id = static_cast<juce::int64>(item["odfId"]);
        listed += " [" + std::to_string(id) + " " + item["role"].toString().toStdString() + " " + std::to_string(d) + "]";
        if (item["role"].toString() == "piston")
          divisionOf[id] = d >= 0 && d < static_cast<int>(divisionNames.size()) ? divisionNames[static_cast<size_t>(d)]
                                                                                 : "none";
      }
      MP_CHECK(divisionOf.count(10076) && divisionOf[10076] == "PED",
               "the panel's PED 01 piston, wired to the combination's switch, names the PED:" + listed);
      MP_CHECK(divisionOf.count(10075) && divisionOf[10075] == "none", "the panel's general names none:" + listed);
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static ApiLinkedPistonDivisionsTest g_apiLinkedPistonDivisions;

// A momentary switch pressed through the API is let go at once, as the
// console's buttons do. A reversible piston wired 3/7, as Giubiasco's
// Zimbelstern is, flips its stop at each press; left engaged, the second
// press found it still down and did nothing, and a noise pallet on it kept
// sounding (#776).
class ApiMomentaryPressTest final : public mp::test::Test {
public:
  ApiMomentaryPressTest() : Test("functional.api.momentary-press", Category::Functional) {}
  void run() override {
    const std::string organ =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<o><a>26</a><b>Zimbelstern</b><d>Y</d></o>"
        "<o><a>31</a><b>Piston: Zimbelstern</b><d>N</d></o></ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\"><o><a>31</a><b>26</b><f>3</f><g>7</g></o></ObjectList>"
        "</Hauptwerk>";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-api-momentary-press");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("reversible.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      ControlModel m(proc);
      const int piston = findSwitch(m, "Piston: Zimbelstern");
      MP_CHECK(piston >= 0, "the piston is listed");
      MP_CHECK(!proc.switchEngaged(26), "the Zimbelstern starts off");

      MP_CHECK(m.press(Type::Switch, piston) == Error::None, "pressed");
      MP_CHECK(!proc.switchEngaged(31), "the piston is let go after the press");
      MP_CHECK(proc.switchEngaged(26), "the first press draws the Zimbelstern");

      MP_CHECK(m.press(Type::Switch, piston) == Error::None, "pressed again");
      MP_CHECK(!proc.switchEngaged(31), "and let go again");
      MP_CHECK(!proc.switchEngaged(26), "the second press puts it back in");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static ApiMomentaryPressTest g_apiMomentaryPress;

// MIDI learn from the web console (#1675): a long press on a switch, a
// tremulant or a piston starts the learn its menu on the console starts.
class ApiLearnTest final : public mp::test::Test {
public:
  ApiLearnTest() : Test("functional.api.learn", Category::Functional) {}
  void run() override {
    const std::string organ =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<o><a>26</a><b>Zimbelstern</b><d>Y</d></o>"
        "<o><a>31</a><b>Piston: Zimbelstern</b><d>N</d></o></ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\"><o><a>31</a><b>26</b><f>3</f><g>7</g></o></ObjectList>"
        "</Hauptwerk>";
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-api-learn");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("learn.Organ_Hauptwerk_xml");
    file.replaceWithText(juce::String::fromUTF8(organ.c_str()));
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      ControlModel m(proc);
      const auto& map = proc.midiMap();
      const int stop = findSwitch(m, "Zimbelstern");
      const int piston = findSwitch(m, "Piston: Zimbelstern");
      MP_CHECK(stop >= 0 && piston >= 0, "the switches are listed");

      MP_CHECK(m.learn(Type::Switch, stop) == Error::None, "learning the stop");
      MP_CHECK(map.learning() && map.learningKind() == mp::MidiTargetKind::Switch && map.learningTarget() == 26,
               "the stop's switch is learning");
      MP_CHECK(m.cancelLearn() == Error::None && !map.learning(), "a cancel ends it");

      MP_CHECK(m.learn(Type::Switch, piston) == Error::None, "learning the piston");
      MP_CHECK(map.learning() && map.learningTarget() == 31, "the piston is learning");
      MP_CHECK(!proc.switchEngaged(26), "and learning it changes nothing");
      m.cancelLearn();

      if (m.count(Type::General) > 0) {
        MP_CHECK(m.learn(Type::General, 0) == Error::None, "learning the first general");
        MP_CHECK(map.learningKind() == mp::MidiTargetKind::PlayerGeneral && map.learningTarget() == 1,
                 "the player's general 1 is learning");
        m.cancelLearn();
      }
      MP_CHECK(m.learn(Type::Switch, 9999) == Error::OutOfRange, "a switch past the end is refused");
      MP_CHECK(m.learn(Type::Temperament, 0) == Error::ReadOnly, "a temperament has no learn");
      MP_CHECK(!map.learning(), "and nothing is learning");
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
static ApiLearnTest g_apiLearn;

// The organ's own console pages over HTTP: a page with one drawstop, drawn
// red when in and green when drawn. The picture shows the knob as it stands,
// a tap draws the stop, and the change comes back as the knob's rectangle
// alone, drawn green.
class ApiConsolePagesTest final : public mp::test::Test {
public:
  ApiConsolePagesTest() : Test("functional.api.console-pages", Category::Functional) {}

  static void png(const juce::File& f, int w, int h, juce::Colour c) {
    juce::Image img(juce::Image::RGB, w, h, false);
    img.clear(img.getBounds(), c);
    f.deleteFile();
    juce::FileOutputStream out(f);
    juce::PNGImageFormat().writeImageToStream(img, out);
  }

  void run() override {
    // Components belong to the message thread: this one. The server's work is
    // handed here and run while the requests wait on threads of their own.
    juce::MessageManager::getInstance();
    std::mutex m;
    std::deque<std::function<void()>> queue;
    const auto pump = [&] {
      for (;;) {
        std::function<void()> fn;
        {
          const std::lock_guard<std::mutex> lock(m);
          if (queue.empty()) return;
          fn = std::move(queue.front());
          queue.pop_front();
        }
        fn();
      }
    };
    const auto call = [&](std::function<httplib::Result()> request) {
      auto f = std::async(std::launch::async, std::move(request));
      while (f.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) pump();
      return f.get();
    };

    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-console-pages");
    root.deleteRecursively();
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    pkg.createDirectory();
    root.getChildFile("OrganDefinitions").createDirectory();
    png(pkg.getChildFile("back.png"), 300, 400, juce::Colours::grey);
    png(pkg.getChildFile("in.png"), 40, 60, juce::Colours::red);
    png(pkg.getChildFile("out.png"), 40, 60, juce::Colours::lime);
    const juce::File odf = root.getChildFile("OrganDefinitions").getChildFile("page.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Page</Identification_Name>"
        "<Identification_UniqueOrganID>78</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>1101</SwitchID><Name>Principal 8</Name><Latching>Y</Latching>"
        "<Disp_ImageSetInstanceID>20</Disp_ImageSetInstanceID>"
        "<Disp_ImageSetIndexEngaged>2</Disp_ImageSetIndexEngaged>"
        "<Disp_ImageSetIndexDisengaged>1</Disp_ImageSetIndexDisengaged></Switch></ObjectList>"
        "<ObjectList ObjectType=\"DisplayPage\">"
        "<DisplayPage><PageID>1</PageID><Name>Console</Name></DisplayPage></ObjectList>"
        "<ObjectList ObjectType=\"ImageSet\">"
        "<ImageSet><ImageSetID>10</ImageSetID><Name>Knob</Name><InstallationPackageID>1</InstallationPackageID>"
        "<ImageWidthPixels>40</ImageWidthPixels><ImageHeightPixels>60</ImageHeightPixels></ImageSet>"
        "<ImageSet><ImageSetID>11</ImageSetID><Name>Back</Name><InstallationPackageID>1</InstallationPackageID>"
        "<ImageWidthPixels>300</ImageWidthPixels><ImageHeightPixels>400</ImageHeightPixels></ImageSet></ObjectList>"
        "<ObjectList ObjectType=\"ImageSetElement\">"
        "<ImageSetElement><ImageSetID>10</ImageSetID><ImageIndexWithinSet>1</ImageIndexWithinSet><BitmapFilename>in.png</BitmapFilename></ImageSetElement>"
        "<ImageSetElement><ImageSetID>10</ImageSetID><ImageIndexWithinSet>2</ImageIndexWithinSet><BitmapFilename>out.png</BitmapFilename></ImageSetElement>"
        "<ImageSetElement><ImageSetID>11</ImageSetID><ImageIndexWithinSet>1</ImageIndexWithinSet><BitmapFilename>back.png</BitmapFilename></ImageSetElement>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"ImageSetInstance\">"
        "<ImageSetInstance><ImageSetInstanceID>21</ImageSetInstanceID><Name>Back</Name>"
        "<ImageSetID>11</ImageSetID><DefaultImageIndexWithinSet>1</DefaultImageIndexWithinSet>"
        "<DisplayPageID>1</DisplayPageID><ScreenLayerNumber>1</ScreenLayerNumber>"
        "<LeftXPosPixels>0</LeftXPosPixels><TopYPosPixels>0</TopYPosPixels></ImageSetInstance>"
        "<ImageSetInstance><ImageSetInstanceID>20</ImageSetInstanceID><Name>Principal knob</Name>"
        "<ImageSetID>10</ImageSetID><DefaultImageIndexWithinSet>1</DefaultImageIndexWithinSet>"
        "<DisplayPageID>1</DisplayPageID><ScreenLayerNumber>5</ScreenLayerNumber>"
        "<LeftXPosPixels>100</LeftXPosPixels><TopYPosPixels>200</TopYPosPixels></ImageSetInstance>"
        "</ObjectList></Hauptwerk>");
    struct Clean {
      juce::File dir;
      ~Clean() { dir.deleteRecursively(); }
    } clean{root};

    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    const auto block = [&proc] {
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer none;
      proc.processBlock(buf, none);
    };
    block();

    ApiServer server(proc);
    server.setExecutor([&](std::function<void()> fn) {
      std::promise<void> done;
      {
        const std::lock_guard<std::mutex> lock(m);
        queue.push_back([&] {
          fn();
          done.set_value();
        });
      }
      done.get_future().wait();
    });
    ServerSettings s;
    s.enabled = true;
    s.port = 0;
    s.loopbackOnly = true;
    juce::String error;
    MP_CHECK(server.apply(s, error) && server.running(), "the server starts");
    httplib::Client cli("127.0.0.1", server.port());
    cli.set_read_timeout(10, 0);
    const auto get = [&](const std::string& path) { return call([&cli, path] { return cli.Get(path); }); };
    const auto tap = [&](const std::string& phase, int x, int y, const httplib::Headers& h = {}) {
      const std::string b = "{\"phase\": \"" + phase + "\", \"x\": " + std::to_string(x) + ", \"y\": " + std::to_string(y) + "}";
      return call([&cli, b, h] { return cli.Post("/api/v1/pages/0/pointer", h, b, "application/json"); });
    };
    const auto image = [](const httplib::Result& r) {
      return r ? juce::ImageFileFormat::loadFrom(r->body.data(), r->body.size()) : juce::Image();
    };

    auto r = get("/api/v1/pages");
    const juce::var list = body(r);
    MP_CHECK(r && r->status == 200 && list["pages"].size() == 1, "one page is listed");
    const juce::var p0 = list["pages"][0];
    MP_CHECK(p0["name"].toString() == "Console" && static_cast<int>(p0["width"]) == 300 &&
                 static_cast<int>(p0["height"]) == 400,
             "with its name and size, got " + juce::JSON::toString(p0, true).toStdString());

    r = get("/api/v1/pages/0/picture");
    juce::Image whole = image(r);
    MP_CHECK(r && r->status == 200 && r->get_header_value("Content-Type") == "image/png" && whole.getWidth() == 300 &&
                 whole.getHeight() == 400,
             "the page's picture, at its own size");
    MP_CHECK(whole.getPixelAt(120, 230).getRed() > 200 && whole.getPixelAt(120, 230).getGreen() < 50,
             "the knob is drawn in, red");
    MP_CHECK(whole.getPixelAt(10, 10).getRed() == whole.getPixelAt(10, 10).getGreen(), "on the grey background");
    const std::string serial = r->get_header_value("X-Serial");

    r = get("/api/v1/pages/0/changes?since=" + serial);
    MP_CHECK(r && r->status == 200 && body(r)["areas"].size() == 0, "nothing changed yet");

    // A tap on the knob draws the stop, as a click does.
    r = tap("down", 120, 230);
    MP_CHECK(r && r->status == 200, "the press is taken");
    r = tap("up", 120, 230);
    MP_CHECK(r && r->status == 200, "and the release");
    block();
    MP_CHECK(proc.shownSwitchEngaged(1101), "the stop is drawn");

    r = get("/api/v1/pages/0/changes?since=" + serial);
    const juce::var ch = body(r);
    MP_CHECK(r && r->status == 200 && ch["areas"].size() == 1, "one rectangle changed, got " + r->body);
    const juce::var a = ch["areas"][0];
    const int ax = a["x"], ay = a["y"], aw = a["w"], ah = a["h"];
    MP_CHECK(ax <= 100 && ay <= 200 && ax + aw >= 140 && ay + ah >= 260 && aw < 60 && ah < 80,
             "the knob's, got " + r->body);
    r = get("/api/v1/pages/0/picture?x=" + std::to_string(ax) + "&y=" + std::to_string(ay) + "&w=" +
            std::to_string(aw) + "&h=" + std::to_string(ah));
    const juce::Image part = image(r);
    MP_CHECK(part.getWidth() == aw && part.getHeight() == ah, "that rectangle alone is sent");
    const auto c = part.getPixelAt(120 - ax, 230 - ay);
    MP_CHECK(c.getGreen() > 200 && c.getRed() < 50, "with the knob drawn out, green");

    r = get("/api/v1/pages/0/changes?since=" + juce::String(static_cast<juce::int64>(ch["serial"])).toStdString());
    MP_CHECK(r && body(r)["areas"].size() == 0, "and nothing since");

    // A tap on the background changes nothing.
    tap("down", 10, 10);
    tap("up", 10, 10);
    block();
    MP_CHECK(proc.shownSwitchEngaged(1101), "a tap beside the knob leaves the stop");

    // A finger (#1675): the stop changes as it lifts, and a press held for
    // the menu is let go with nothing changed.
    const auto touch = [&](const std::string& phase, int x, int y) {
      const std::string b = "{\"phase\": \"" + phase + "\", \"x\": " + std::to_string(x) + ", \"y\": " +
                            std::to_string(y) + ", \"touch\": true}";
      return call([&cli, b] { return cli.Post("/api/v1/pages/0/pointer", b, "application/json"); });
    };
    r = touch("down", 120, 230);
    MP_CHECK(r && r->status == 200, "a finger's press is taken");
    block();
    MP_CHECK(proc.shownSwitchEngaged(1101), "and leaves the stop drawn while it is down");
    r = touch("cancel", 120, 230);
    MP_CHECK(r && r->status == 200, "a cancel is taken");
    block();
    MP_CHECK(proc.shownSwitchEngaged(1101), "and leaves the stop drawn");
    touch("down", 120, 230);
    touch("up", 120, 230);
    block();
    MP_CHECK(!proc.shownSwitchEngaged(1101), "a finger's tap retires the stop as it lifts");
    tap("down", 120, 230);
    tap("up", 120, 230);
    block();
    MP_CHECK(proc.shownSwitchEngaged(1101), "and a click draws it again on the press");

    // MIDI learn for the stop under the finger.
    const auto learnAt = [&](int x, int y) {
      const std::string b = "{\"x\": " + std::to_string(x) + ", \"y\": " + std::to_string(y) + "}";
      return call([&cli, b] { return cli.Post("/api/v1/pages/0/learn", b, "application/json"); });
    };
    r = learnAt(120, 230);
    MP_CHECK(r && r->status == 200 && body(r)["name"].toString() == "Principal 8",
             "a learn at the knob names its stop, got " + (r ? r->body : std::string()));
    MP_CHECK(proc.midiMap().learning() && proc.midiMap().learningTarget() == 1101, "and the stop is learning");
    r = call([&cli] { return cli.Post("/api/v1/learn/cancel", "{}", "application/json"); });
    MP_CHECK(r && r->status == 200 && !proc.midiMap().learning(), "a cancel ends it");
    r = learnAt(10, 10);
    MP_CHECK(r && r->status == 404 && !proc.midiMap().learning(), "a learn beside the knob finds nothing");
    MP_CHECK(proc.shownSwitchEngaged(1101), "and learning changed no stop");

    r = tap("sideways", 120, 230);
    MP_CHECK(r && r->status == 400, "an unknown phase is refused");
    r = get("/api/v1/pages/3/picture");
    MP_CHECK(r && r->status == 404, "a page the organ lacks is out of range");

    s.token = "organist";
    server.apply(s, error);
    r = tap("down", 120, 230);
    MP_CHECK(r && r->status == 403, "a tap without the token is refused");
    r = get("/api/v1/pages/0/picture?w=10&h=10");
    MP_CHECK(r && r->status == 200, "and the picture is still there to read");
    block();
    MP_CHECK(proc.shownSwitchEngaged(1101), "the refused tap left the stop drawn");

    server.stop();
  }
};
static ApiConsolePagesTest g_apiConsolePages;

// The recorders from a remote (#1081): set 1 records, set 0 stops, and the
// audio goes to a dated file with no dialog.
class ApiRecordersTest final : public mp::test::Test {
public:
  ApiRecordersTest() : Test("functional.api.recorders", Category::Functional) {}
  void run() override {
    const juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp api recorders");
    folder.deleteRecursively();
    folder.createDirectory();
    juce::File global;
    juce::String before;
    bool existed = false;
    {
      mp::MasterpieceProcessor proc;
      global = proc.globalSettingsFile();
      existed = global.existsAsFile();
      before = existed ? global.loadFileAsString() : juce::String();
      global.getParentDirectory().createDirectory();
      // The rate the host sets: the recording is written at it.
      proc.setRateAndBufferSizeDetails(48000.0, 256);
      proc.prepareToPlay(48000.0, 256);
      ControlModel m(proc);
      MP_CHECK(proc.loadOrgan(fixture(), 0, true).ok, "the organ loads");
      proc.rememberDialogFolder("recording", folder);

      MP_CHECK(m.setProgram(ProgramProp::MidiRecorder, 1) == Error::None && proc.recorder().isRecording(),
               "the MIDI recorder records");
      MP_CHECK(m.setProgram(ProgramProp::MidiRecorder, 1) == Error::None && proc.recorder().isRecording(),
               "set 1 again: it keeps recording");
      MP_CHECK(m.setProgram(ProgramProp::MidiRecorder, 0) == Error::None && !proc.recorder().isRecording(),
               "and stops");
      MP_CHECK(m.setProgram(ProgramProp::MidiRecorder, 0) == Error::None && !proc.recorder().isRecording(),
               "set 0 again: it stays stopped");

      MP_CHECK(m.setProgram(ProgramProp::AudioRecorder, 1) == Error::None && proc.audioRecorder().isRecording(),
               "the audio recorder records");
      Error e;
      int v = 0;
      MP_CHECK(m.get(Type::Program, static_cast<int>(ProgramProp::AudioRecorder), v, e) && v == 1, "and reads 1");
      const juce::File file = proc.audioRecorder().file();
      MP_CHECK(file.getParentDirectory() == folder && file.hasFileExtension("wav"),
               "to a file in the recordings folder: " + file.getFullPathName().toStdString());
      MP_CHECK(m.setProgram(ProgramProp::AudioRecorder, 0) == Error::None && !proc.audioRecorder().isRecording(),
               "and stops");
      MP_CHECK(file.existsAsFile(), "the file is kept");
    }
    if (existed) global.replaceWithText(before);
    else global.deleteFile();
    folder.deleteRecursively();
  }
};
static ApiRecordersTest g_apiRecorders;

}  // namespace
#endif  // MP_TEST_HAS_API
