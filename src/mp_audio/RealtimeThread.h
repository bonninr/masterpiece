#pragma once

#include <string>
#include <vector>

// Real-time scheduling for the threads that render audio, the way each system
// offers it: MMCSS "Pro Audio" on Windows (and never slowed down to save
// power), SCHED_FIFO on Linux where the user may have it, the Mach
// time-constraint policy on macOS and iOS. Each call acts on the calling
// thread. No JUCE here: the platform headers stay out of the rest.

namespace mp::realtime {

// Whether this system has a way the program uses. Android does not let an
// app have one; its audio callback is real-time already.
bool supported();

// What it is called here, for the log. Empty where the system gives none,
// and on Linux once rtkit has refused every thread that asked.
const char* method();

// What the system answered the first time it refused a thread, for the log;
// empty while nothing has been refused. Linux and rtkit only.
std::string refusal();

// Makes the calling thread real-time, for audio work of up to blockSeconds
// each block. False where the system refused: on Linux, a user without
// real-time rights (the audio group, or limits.conf). Called again, it
// updates the thread's setting.
bool makeRealtime(double blockSeconds);

// Undoes makeRealtime() on the calling thread; nothing if it never took.
// The thread keeps its full speed.
void makeNormal();

// Asks Windows never to slow the calling thread down to save power, real-time
// or not. False where the system has no such request or refused it.
bool keepFullSpeed();

// The audio thread itself. JUCE's ALSA thread on Linux and an ASIO driver's
// on Windows may be ordinary threads: on, it becomes real-time like the render
// threads, unless the driver or an audio server (JACK) has made it real-time
// already; off, it goes back to what it was. On Windows it keeps its full
// speed either way. On macOS and iOS the system's audio thread is real-time
// already and this does nothing.
enum class AudioThread {
  Unknown,    // no block yet
  Ordinary,   // an ordinary thread, as chosen or as the system leaves it
  FullSpeed,  // ordinary, never slowed down to save power
  Raised,     // made real-time here
  Already,    // real-time before
  Refused,    // asked for, and the system said no
};
AudioThread setAudioThread(bool on, double blockSeconds);

// Binding a render thread to one logical processor (#1483), a choice of its
// own beside real-time priority. Off, the system places the threads, on any
// core. On, each worker keeps to its own processor, the fastest first.

// A logical processor as the system describes it: its id here, how fast its
// core is (higher is faster: the efficiency class on Windows, the highest
// clock on Linux), and which physical core it is part of.
struct Processor {
  int id = 0;
  int speed = 0;
  int core = 0;
};

// The order the workers take the processors in: one on each physical core
// first, the fastest cores first, then the second thread of each core the
// same way. A worker on a core of its own renders more than one sharing a
// core with another worker.
std::vector<int> bindingOrder(const std::vector<Processor>& processors);

// Whether this system lets a thread be bound: Windows and Linux. macOS and
// iOS place every thread themselves.
bool bindingSupported();

// Binds the calling thread to the slot-th processor of bindingOrder() over
// the processors this program may use, counting round when there are more
// threads than processors. False where the system refused.
bool bindToSlot(int slot);

// Undoes bindToSlot() on the calling thread: every processor the program may
// use again. Nothing if it was never bound.
void unbind();

} // namespace mp::realtime
