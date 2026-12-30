// The composite on the bench: the sources opened, every edit with its undo,
// and the slow work -- opening an organ, compiling, drawing the page -- on a
// thread of its own. The windows listen to it and hold no state of the
// composite themselves.
#pragma once

#include "../blend/Measure.h"
#include "../blend/Choose.h"
#include "../compile/Bench.h"
#include "../compile/Compiler.h"
#include "../compile/Shelf.h"
#include "../console/RenderedArt.h"

#include <atomic>
#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace composite {

inline juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }

// What the properties show.
struct Selection {
  enum class Kind { Composite, Stops, Division, Source };
  Kind kind = Kind::Composite;
  int id = 0;           // the division's or the source's
  std::vector<int> stops;
  bool operator==(const Selection&) const = default;
  bool has(int stop) const { return std::find(stops.begin(), stops.end(), stop) != stops.end(); }
};

// Something of a source, picked to be added.
struct Pick {
  enum class What { Organ, Division, Stop, Rank };
  What what = What::Stop;
  int source = 0;
  long long id = 0;
};

// One stop compiled alone, to be heard and voiced. A composite's own is
// written without its level and tuning: the player adds those as they move.
struct Voice {
  int stop = 0;  // of the composite; 0 for a source's
  bool pedal = false;
  int firstKey = 0, lastKey = 127;  // the keys that sound it
  juce::File definition;
  std::vector<CompileReport::Part> parts;
  size_t samples = 0, absent = 0;  // asked of archives, and not in them
};

class Workshop : public juce::ChangeBroadcaster, private juce::Timer {
 public:
  // `folder`: the program's data folder, for the work in hand and the cache.
  explicit Workshop(juce::File folder);
  ~Workshop() override;

  const Composite& composite() const { return composite_; }
  const SourceShelf& shelf() const { return shelf_; }
  const SourceOrgan* organ(int source) const;
  // Of the last check, a moment behind the last edit.
  const CompileReport& report() const { return report_; }
  const juce::Image& page() const { return page_; }
  bool showsOn() const { return showsOn_; }
  void showOn(bool on);

  juce::File file() const { return file_; }
  bool changed() const { return changed_; }
  // What the background thread does now; empty when it rests.
  juce::String busy() const { return busy_; }
  double progress() const { return progress_; }
  // The last thing worth telling the player.
  juce::String message() const { return message_; }
  void tell(const juce::String& text);

  const Selection& selection() const { return selection_; }
  void select(Selection s);
  // Where a double click adds a manual's stop.
  int target() const;

  // `change` returns false when it changed nothing. Edits with the same
  // `merge` in a row are one step of undo: a fader's way from end to end.
  bool edit(const std::function<bool(Composite&)>& change, const juce::String& merge = {});
  bool canUndo() const { return history_.canUndo(); }
  bool canRedo() const { return history_.canRedo(); }
  void undo();
  void redo();

  void start(const juce::String& name, int manuals);
  void open(const juce::File& composite);
  bool save(const juce::File& to = {});
  // Documents/Masterpiece/Composites/<name>/<name>.mpcomposite, free of another composite's.
  juce::File suggestedFile() const;

  // Opens a definition or an archive and puts it on the shelf. An archive with
  // several definitions asks `choose` which.
  using Choose = std::function<void(const juce::StringArray&, std::function<void(int)>)>;
  void addOrgan(const juce::File& definition, const juce::String& inside, Choose choose);
  // Into `division` at `position`, or each to the division of its kind.
  void add(const std::vector<Pick>& picks, int division = 0, int position = -1);
  // Stops added from now on play this microphone position alone, the others
  // kept but off; empty for all.
  void addFrom(const std::string& position) { addFrom_ = position; }

  // Saves, writes the definition, and hands it over once it is ready.
  void compileTo(std::function<void(const juce::File&)> play);
  // One stop alone, as an organ of its own: a source's, or the composite's
  // to be voiced. What lies in an archive comes out to a folder that is kept.
  using Hear = std::function<void(const Voice&)>;
  void audition(const Pick& pick, Hear play);
  void audition(int stop, Hear play);
  // Reads a few samples of every rank in use and measures them.
  void measure();
  const Figures& figures() const { return figures_; }
  int figuresCount() const { return figuresCount_; }  // moves with each measuring
  // The disk space for samples out of archives.
  int benchGigabytes() const { return benchGigabytes_; }
  void setBenchGigabytes(int gigabytes);
  void clearBench();
  juce::File benchFolder() const { return benchFolder_; }
  // The samples in the old folder are cleared.
  void setBenchFolder(const juce::File& folder);

  // Folders searched for organs, and the definitions and archives in them and
  // in the folders Masterpiece has its installed organs in.
  juce::StringArray places() const { return places_; }
  void setPlaces(const juce::StringArray& places);
  const juce::Array<juce::File>& found() const { return found_; }

 private:
  void timerCallback() override;
  void touched();             // after an edit: a check soon, the work kept
  void check();
  void keepWork();
  void findOrgans();
  void openMissing(std::function<void()> then);
  void run(const juce::String& what, std::function<void()> work);
  template <typename Then>
  void post(Then then);
  CompileOptions options(const juce::File& folder) const;
  Composite alone() const;  // the composite's sources and tuning, no stops
  void listen(Composite one, Voice voice, Hear play);
  std::string atHand(const std::string& archive, const std::vector<std::pair<long long, std::string>>& files);
  Figures figures_;
  int figuresCount_ = 0;
  std::atomic<size_t> asked_{0}, absent_{0};  // by atHand(), for the voice in hand
  SampleBench bench() const;
  std::string cache() const;

  juce::File folder_;
  Composite composite_;
  SourceShelf shelf_;
  History history_;
  CompileReport report_;
  juce::Image page_;
  bool showsOn_ = false;
  juce::File file_;
  bool changed_ = false;
  Selection selection_;
  int target_ = 0;
  std::string addFrom_;
  int benchGigabytes_ = 20;
  juce::File benchFolder_;
  std::atomic<int> listening_{0};  // the voice asked for last; the passes for older ones stop
  juce::String busy_, message_, lastMerge_;
  juce::uint32 lastMergeAt_ = 0;
  std::atomic<double> progress_{-1.0};
  std::atomic<bool> leaving_{false};
  std::atomic<int> wanted_{0};   // the check the player waits for; older ones stop
  int jobs_ = 0;
  juce::StringArray places_, installedPlaces_;  // the player's own, and Masterpiece's
  std::shared_ptr<KnownPackages> known_ = std::make_shared<KnownPackages>();
  juce::Array<juce::File> found_;
  RenderedArt art_;              // the background thread's
  // The rest of a solid archive, while the voice already plays.
  juce::ThreadPool benchPool_{juce::ThreadPoolOptions{}.withNumberOfThreads(1).withThreadName("Composite samples")};
  juce::ThreadPool pool_{juce::ThreadPoolOptions{}.withNumberOfThreads(1).withThreadName("Composite")};

  JUCE_DECLARE_WEAK_REFERENCEABLE(Workshop)
};

}  // namespace composite
