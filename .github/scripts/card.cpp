// card.cpp: a stand-in ASIO sound card for the check machine alone. It keeps time, drops the sound and has a panel of
// its own: an ordinary window, opened inside the program that asks for it. Every second panel holds its caller until it
// closes, as some drivers' panels do.
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

typedef long Err;
typedef double Rate;
struct ChannelInfo { long channel, isInput, isActive, group, type; char name[32]; };
struct BufferInfo { long isInput, channel; void* buffers[2]; };
struct Callbacks { void (*bufferSwitch)(long, long); void (*rateChanged)(Rate); long (*message)(long, long, void*, double*); void* (*timeInfo)(void*, long, long); };
struct ClockSource { long index, channel, group, current; char name[32]; };
enum : long { kOk = 0, kNotPresent = -1000, kInvalid = -998, kNoClock = -995, kInt32 = 18 };
HMODULE module = nullptr;

LRESULT CALLBACK panelProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

struct Card : IUnknown {
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { *out = this; AddRef(); return S_OK; }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override { const ULONG left = --refs; if (left == 0) { stop(); delete this; } return left; }
  virtual long init(void*) { return 1; }
  virtual void getDriverName(char* n) { std::strcpy(n, "Test card"); }
  virtual long getDriverVersion() { return 1; }
  virtual void getErrorMessage(char* s) { std::strcpy(s, "none"); }
  virtual Err start() {
    if (calls == nullptr || on) return kNotPresent;
    on = true;
    clock = std::thread([this] {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
      auto due = std::chrono::steady_clock::now();
      for (long side = 0; on; side ^= 1) {
        calls->bufferSwitch(side, 1);
        due += std::chrono::nanoseconds(static_cast<long long>(1.0e9 * size / rate));
        std::this_thread::sleep_until(due);
      }
    });
    return kOk;
  }
  virtual Err stop() { on = false; if (clock.joinable()) clock.join(); return kOk; }
  virtual Err getChannels(long* in, long* out) { *in = 0; *out = 2; return kOk; }
  virtual Err getLatencies(long* in, long* out) { *in = *out = size; return kOk; }
  virtual Err getBufferSize(long* least, long* most, long* best, long* step) { *least = 64; *most = 4096; *best = 512; *step = -1; return kOk; }
  virtual Err canSampleRate(Rate r) { return r == 44100.0 || r == 48000.0 || r == 96000.0 ? kOk : kNoClock; }
  virtual Err getSampleRate(Rate* r) { *r = rate; return kOk; }
  virtual Err setSampleRate(Rate r) { if (canSampleRate(r) != kOk) return kNoClock; rate = r; return kOk; }
  virtual Err getClockSources(ClockSource* c, long* n) { std::memset(c, 0, sizeof *c); c->current = 1; std::strcpy(c->name, "Internal"); *n = 1; return kOk; }
  virtual Err setClockSource(long) { return kOk; }
  virtual Err getSamplePosition(void*, void*) { return kNotPresent; }
  virtual Err getChannelInfo(ChannelInfo* i) { i->isActive = 1; i->group = 0; i->type = kInt32; std::strcpy(i->name, i->channel == 0 ? "Left" : "Right"); return kOk; }
  virtual Err createBuffers(BufferInfo* infos, long n, long frames, Callbacks* c) {
    size = frames; calls = c; store.assign(static_cast<size_t>(n) * 2, std::vector<int>(static_cast<size_t>(frames)));
    for (long i = 0; i < n; ++i) for (int side = 0; side < 2; ++side) infos[i].buffers[side] = store[static_cast<size_t>(i * 2 + side)].data();
    return kOk;
  }
  virtual Err disposeBuffers() { stop(); calls = nullptr; return kOk; }
  virtual Err controlPanel() {
    static int opened = 0;
    WNDCLASSW c{}; c.lpfnWndProc = panelProc; c.hInstance = module; c.lpszClassName = L"TestCardPanel"; c.hbrBackground = GetSysColorBrush(COLOR_BTNFACE); c.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); RegisterClassW(&c);
    HWND h = CreateWindowExW(0, L"TestCardPanel", L"Test card panel", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 1150, 220, 520, 300, nullptr, nullptr, module, nullptr);
    CreateWindowExW(0, L"STATIC", L"Buffer size: 512 samples", WS_CHILD | WS_VISIBLE, 30, 40, 400, 30, h, nullptr, module, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Safe mode", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 30, 90, 200, 30, h, nullptr, module, nullptr);
    ShowWindow(h, SW_SHOW); SetForegroundWindow(h);
    if (++opened % 2 == 0) { MSG m; while (IsWindow(h) && GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); } }
    return kOk;
  }
  virtual Err future(long, void*) { return kInvalid; }
  virtual Err outputReady() { return kNotPresent; }

  std::atomic<ULONG> refs{1};
  std::atomic<bool> on{false};
  std::thread clock;
  Callbacks* calls = nullptr;
  std::vector<std::vector<int>> store;
  long size = 512;
  Rate rate = 48000.0;
};

struct Factory : IClassFactory {
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { *out = this; return S_OK; }
  ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
  HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown*, REFIID, void** out) override { *out = new Card(); return S_OK; }
  HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }
} factory;

extern "C" __declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID, REFIID, void** out) { *out = &factory; return S_OK; }
extern "C" __declspec(dllexport) HRESULT WINAPI DllCanUnloadNow() { return S_FALSE; }
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, void*) { if (why == DLL_PROCESS_ATTACH) module = h; return TRUE; }
