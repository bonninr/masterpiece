// The settings lock (#1843): an organ with many players keeps its settings as
// they are. A code opens it until the padlock is pressed or the program ends.
//
// It stops hands, and keeps no secret: the file beside the other settings
// holds the code only as a number made from it, and removing that file is the
// way back for a forgotten code.
#pragma once

#include <juce_core/juce_core.h>

#include <atomic>

namespace mp {

class SettingsLock {
public:
  static constexpr int kLeastCode = 4;

  explicit SettingsLock(juce::File file) : file_(std::move(file)) { read(); }

  bool on() const { return on_.load(std::memory_order_relaxed); }
  // Closed: nothing it covers may change until the code is given.
  bool closed() const { return on() && !open_.load(std::memory_order_relaxed); }
  bool coversCombinations() const { return combinations_.load(std::memory_order_relaxed); }
  // Read on the audio thread, where a piston stores.
  bool combinationsClosed() const { return closed() && coversCombinations(); }
  // Counts the changes, for a window that shows the lock.
  int changes() const { return changes_.load(std::memory_order_relaxed); }

  // Puts the lock on with `code`, or gives it a new one. Open afterwards: the
  // one who chose the code is at the settings.
  bool set(const juce::String& code) {
    if (closed() || code.trim().length() < kLeastCode) return false;
    salt_ = juce::String::toHexString(juce::Random::getSystemRandom().nextInt64());
    check_ = checkOf(code, salt_);
    open_ = true;
    on_ = true;
    return changed();
  }
  bool remove() {
    if (closed()) return false;
    on_ = false;
    combinations_ = false;
    return changed();
  }
  bool coverCombinations(bool cover) {
    if (closed()) return false;
    combinations_ = cover;
    return changed();
  }
  bool open(const juce::String& code) {
    if (on() && checkOf(code, salt_) != check_) return false;
    open_ = true;
    ++changes_;
    return true;
  }
  void close() {
    open_ = false;
    ++changes_;
  }

private:
  static juce::String checkOf(const juce::String& code, const juce::String& salt) {
    juce::uint64 h = 1469598103934665603ull;
    const juce::String text = salt + ":" + code.trim();
    const auto* bytes = text.toRawUTF8();
    const size_t n = text.getNumBytesAsUTF8();
    for (int round = 0; round < 20000; ++round)
      for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<juce::uint8>(bytes[i])) * 1099511628211ull;
    return juce::String::toHexString(static_cast<juce::int64>(h));
  }
  void read() {
    juce::StringArray lines;
    file_.readLines(lines);
    for (const auto& line : lines) {
      const auto key = line.upToFirstOccurrenceOf(" ", false, false);
      const auto value = line.fromFirstOccurrenceOf(" ", false, false).trim();
      if (key == "salt") salt_ = value;
      else if (key == "check") check_ = value;
      else if (key == "combinations") combinations_ = value == "1";
    }
    on_ = salt_.isNotEmpty() && check_.isNotEmpty();
  }
  bool changed() {
    ++changes_;
    if (!on()) return !file_.exists() || file_.deleteFile();
    file_.getParentDirectory().createDirectory();
    return file_.replaceWithText("salt " + salt_ + "\ncheck " + check_ + "\ncombinations " +
                                     (coversCombinations() ? "1" : "0") + "\n",
                                 false, false, "\n");
  }

  juce::File file_;
  juce::String salt_, check_;
  std::atomic<bool> on_{false}, open_{false}, combinations_{false};
  std::atomic<int> changes_{0};
};

}  // namespace mp
