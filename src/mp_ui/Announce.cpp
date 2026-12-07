#include "Announce.h"

#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace mp::ui {
namespace {

std::function<bool()>& probeSlot() {
  static std::function<bool()> p;
  return p;
}

std::function<void(const juce::String&)>& sinkSlot() {
  static std::function<void(const juce::String&)> s;
  return s;
}

}  // namespace

bool screenReaderRunning() {
  if (probeSlot()) return probeSlot()();
#if JUCE_WINDOWS
  BOOL on = FALSE;
  return SystemParametersInfoW(SPI_GETSCREENREADER, 0, &on, 0) && on != FALSE;
#else
  return true;
#endif
}

void announce(const juce::String& text) {
  if (!screenReaderRunning()) return;
  if (sinkSlot()) {
    sinkSlot()(text);
    return;
  }
  juce::AccessibilityHandler::postAnnouncement(text, juce::AccessibilityHandler::AnnouncementPriority::medium);
}

void setAnnounceProbeForTest(std::function<bool()> probe, std::function<void(const juce::String&)> sink) {
  probeSlot() = std::move(probe);
  sinkSlot() = std::move(sink);
}

}  // namespace mp::ui
