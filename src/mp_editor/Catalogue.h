// The stops of the other organs installed here. Each organ is read once, on a
// thread of its own, and its list is kept for the next time.
#pragma once

#include "Offers.h"

#include <juce_events/juce_events.h>

#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace mp::editor {

class Catalogue final : private juce::Thread, private juce::AsyncUpdater {
public:
  // `folder` is where the lists are kept. `changed` is called on the message
  // thread for each list that comes in.
  Catalogue(juce::File folder, std::function<void()> changed);
  ~Catalogue() override;

  // `libraries`: the folders that hold packages. `recipes`: the program can
  // sound ranks without recordings.
  void look(const juce::Array<juce::File>& organs, const std::vector<juce::File>& libraries, bool recipes);
  // By name; one that is still being read says so.
  const std::vector<Shelf>& shelves() const { return shelves_; }
  bool isReading() const { return isThreadRunning(); }

  // An organ read here and now. One that nothing can be taken from says why:
  // "missing" and "encrypted" are for whyNot() to put in words.
  static Shelf read(const juce::File& organ, const std::vector<std::string>& libraries, bool recipes);
  static juce::String whyNot(const Shelf& shelf);

  // For the tests, which have no message loop: until all of them are read.
  bool waitForTest(int milliseconds);

private:
  void run() override;
  void handleAsyncUpdate() override;
  juce::File listOf(const juce::File& organ) const;
  static bool load(const juce::File& list, const juce::File& organ, Shelf& out);
  static void save(const juce::File& list, const juce::File& organ, const Shelf& shelf);

  const juce::File folder_;
  std::function<void()> changed_;
  std::vector<Shelf> shelves_;
  std::vector<std::string> libraries_;
  bool recipes_ = false;
  std::mutex mutex_;  // the three below
  std::vector<std::string> toRead_;
  std::vector<Shelf> done_;
  bool ending_ = false;  // the thread has found nothing more to read
};

}  // namespace mp::editor
