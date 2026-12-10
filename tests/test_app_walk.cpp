// The technician's walk of the whole program (probe.app.walk): the main
// window with an organ loaded, every item of every menu, every window or
// dialog an item opens and the controls inside it, the organ played after
// each change. Each step leaves its evidence in MP_APPWALK_OUT:
//
//   pictures   a PNG of every window the step opened, and of the main window
//   sound      the phrase as a WAV when the step changed what it sounds like
//   logs       every line the program logged during the step
//   anomalies  what the walk found wrong, by kind (report.html, summary.json)
//
// Skipped unless MP_APPWALK_OUT is set. It needs a screen: Xvfb on a server.
// The organ is MP_PROBE_ODF, or Test Sound generated in the output folder.
// The data folder is the output folder's own: the player's settings are
// never read or written.
//
//   MP_APPWALK_OUT=/tmp/walk xvfb-run -s "-screen 0 1920x1080x24" \
//     mp_tests --only probe.app.walk
#include "MpTest.h"

// JUCE defines the platform macros, so it comes before the guard below.
#include <juce_core/juce_core.h>

#if defined(MP_TEST_HAS_AUDIO) && (JUCE_WINDOWS || JUCE_LINUX)

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_core/TestSound.h"
#include "../src/mp_ui/Mobile.h"
#include "../src/mp_ui/Ui.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// JUCE's own step of its message loop (juce_Messaging_linux.cpp and
// juce_Messaging_windows.cpp). The tests run without modal loops, so the
// walk turns the loop itself while dialogs open and close.
namespace juce::detail {
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages);
}

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

int envInt(const char* name, int fallback) {
  const char* v = std::getenv(name);
  return v != nullptr && *v != 0 ? std::atoi(v) : fallback;
}

void pump(int ms) {
  const auto end = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(ms);
  while (juce::Time::getMillisecondCounter() < end)
    if (!juce::detail::dispatchNextMessageOnSystemQueue(true)) juce::Thread::sleep(2);
}

// Every line the program logs, kept for the step that wrote it.
class WalkLogger final : public juce::Logger {
public:
  explicit WalkLogger(juce::File file) : file_(std::move(file)) {}
  void logMessage(const juce::String& message) override {
    const std::lock_guard<std::mutex> lock(mutex_);
    lines_.add(message);
    file_.appendText(message + "\n", false, false, "\n");
  }
  juce::StringArray take() {
    const std::lock_guard<std::mutex> lock(mutex_);
    auto out = lines_;
    lines_.clear();
    return out;
  }

private:
  juce::File file_;
  std::mutex mutex_;
  juce::StringArray lines_;
};

// What the phrase sounded like.
struct Sound {
  double rmsDb = -200.0;   // whole phrase, both channels
  double peak = 0.0;
  double brightness = 0.0; // mean |difference| over mean |sample|: rises with the upper harmonics
  double tailS = 0.0;      // from the key release to 60 dB below the held level
  bool finite = true;
  int lateBlocks = 0;      // blocks that took longer than their own duration
  juce::AudioBuffer<float> audio;
};

bool soundDiffers(const Sound& a, const Sound& b) {
  return std::abs(a.rmsDb - b.rmsDb) > 0.5 || std::abs(a.brightness - b.brightness) > 0.03 * std::max(a.brightness, 1e-9) ||
         std::abs(a.tailS - b.tailS) > 0.1 + 0.1 * a.tailS;
}

juce::String jsonEscape(const juce::String& s) {
  return s.replace("\\", "\\\\").replace("\"", "\\\"").replace("\n", "\\n").replace("\r", "").replace("\t", " ");
}

juce::String htmlEscape(const juce::String& s) {
  return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;");
}

// Names that end the program, reach the network or remove the player's files:
// the walk notes them and leaves them alone.
bool leftAlone(const juce::String& text) {
  static const char* kWords[] = {"quit", "exit", "restart", "uninstall", "delete", "remove", "erase", "forget",
                                 "documentation", "release notes", "update", "website", "donate", "support",
                                 "report a problem", "send", "upload", "download", "github", "buy", "sign in"};
  const auto t = text.toLowerCase();
  for (const char* w : kWords)
    if (t.contains(w)) return true;
  return false;
}

juce::String describe(const juce::Component& c) {
  juce::String text;
  if (auto* b = dynamic_cast<const juce::Button*>(&c)) text = b->getButtonText();
  else if (auto* l = dynamic_cast<const juce::Label*>(&c)) text = l->getText();
  else if (auto* cb = dynamic_cast<const juce::ComboBox*>(&c)) text = cb->getText();
  if (text.isEmpty()) text = c.getTitle();
  if (text.isEmpty()) text = c.getName();
  if (text.isEmpty()) text = c.getComponentID();
  return text.substring(0, 60);
}

class AppWalk {
public:
  explicit AppWalk(juce::File out) : out_(std::move(out)) {}

  struct Step {
    int index = 0;
    juce::String path;  // "Menu > Settings > Audio...", "Window Audio > tab MIDI"
    juce::StringArray pictures, wavs, anomalies, notes, log;
    Sound sound;
    bool sounded = false;
    double seconds = 0.0;
  };

  void run() {
    out_.createDirectory();
    pics_ = out_.getChildFile("pictures");
    wavs_ = out_.getChildFile("sound");
    pics_.createDirectory();
    wavs_.createDirectory();
    data_ = out_.getChildFile("data");
    data_.deleteRecursively();
    data_.createDirectory();
    previousData_ = mp::dataFolder();
    mp::setDataFolder(data_);
    logger_ = std::make_unique<WalkLogger>(out_.getChildFile("program.log"));
    juce::Logger::setCurrentLogger(logger_.get());
    maxSteps_ = envInt("MP_APPWALK_MAX_STEPS", 3000);
    maxControls_ = envInt("MP_APPWALK_MAX_CONTROLS", 60);

    {
      mp::MasterpieceProcessor proc;
      proc_ = &proc;
      proc.setRateAndBufferSizeDetails(kRate, kBlock);
      proc.prepareToPlay(kRate, kBlock);
      proc.licenceAsker = [](const std::string&, const std::string&) { return true; };

      mp::ui::MasterpieceEditor editor(proc);
      juce::DocumentWindow window("Masterpiece", juce::Colours::black, juce::DocumentWindow::allButtons, true);
      window.setUsingNativeTitleBar(true);
      window.setContentNonOwned(&editor, false);
      editor.setSize(envInt("MP_APPWALK_W", 1440), envInt("MP_APPWALK_H", 900));
      window.setResizable(true, false);
      window.setContentComponentSize(editor.getWidth(), editor.getHeight());
      window.centreWithSize(window.getWidth(), window.getHeight());
      window.setVisible(true);
      mp::ui::setDialogCentre(&window);
      editor_ = &editor;
      main_ = &window;

      begin("Start");
      pump(1500);
      settleNewWindows(0);  // a first start's wizard or check
      picture(editor, "main");
      end();

      loadOrgan();
      walkOrgan();
      walkTabs();
      walkMenus();

      begin("Close");
      closeAll();
      end();

      mp::ui::setDialogCentre(nullptr);
      window.clearContentComponent();
      editor_ = nullptr;
      main_ = nullptr;
      proc_ = nullptr;
    }
    juce::Logger::setCurrentLogger(nullptr);
    mp::setDataFolder(previousData_);
    writeReport();
  }

  int anomalyCount() const {
    int n = 0;
    for (const auto& s : steps_) n += s.anomalies.size();
    return n;
  }
  size_t stepCount() const { return steps_.size(); }

private:
  // ---- steps -----------------------------------------------------------
  void begin(const juce::String& path) {
    steps_.push_back({});
    auto& s = steps_.back();
    s.index = static_cast<int>(steps_.size());
    s.path = path;
    started_ = std::chrono::steady_clock::now();
    // The runner reads this back when the program dies: the step it died in.
    out_.getChildFile("progress.txt").replaceWithText(juce::String(s.index) + " " + path + "\n");
    std::printf("  step %d: %s\n", s.index, path.toRawUTF8());
    std::fflush(stdout);
  }
  Step& step() { return steps_.back(); }
  void anomaly(const juce::String& kind, const juce::String& what) {
    step().anomalies.add(kind + ": " + what);
    std::printf("    ANOMALY %s %s | %s\n", kind.toRawUTF8(), step().path.toRawUTF8(), what.toRawUTF8());
  }
  void note(const juce::String& what) { step().notes.add(what); }
  void end() {
    auto& s = step();
    s.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
    s.log = logger_->take();
    for (const auto& line : s.log) {
      const auto l = line.toLowerCase();
      if (l.contains("error") || l.contains("exception") || l.contains("assert") || l.contains("failed") ||
          l.contains("crash"))
        anomaly("log-error", line.substring(0, 200));
    }
    juce::String json = "{\"step\":" + juce::String(s.index) + ",\"path\":\"" + jsonEscape(s.path) + "\",\"seconds\":" +
                        juce::String(s.seconds, 2) + ",\"anomalies\":[";
    for (int i = 0; i < s.anomalies.size(); ++i) json << (i ? "," : "") << "\"" << jsonEscape(s.anomalies[i]) << "\"";
    json << "]";
    if (s.sounded)
      json << ",\"sound\":{\"rms_db\":" << juce::String(s.sound.rmsDb, 2) << ",\"peak\":" << juce::String(s.sound.peak, 4)
           << ",\"brightness\":" << juce::String(s.sound.brightness, 4) << ",\"tail_s\":" << juce::String(s.sound.tailS, 2)
           << ",\"late_blocks\":" << s.sound.lateBlocks << "}";
    json << ",\"pictures\":" << s.pictures.size() << ",\"wavs\":" << s.wavs.size() << ",\"log_lines\":" << s.log.size()
         << "}\n";
    out_.getChildFile("steps.jsonl").appendText(json, false, false, "\n");
    s.sound.audio.setSize(0, 0);  // kept in the WAV, if it was written
  }
  bool budgetLeft() const { return static_cast<int>(steps_.size()) < maxSteps_; }

  // ---- organ and sound --------------------------------------------------
  void loadOrgan() {
    begin("Load organ");
    juce::File odf;
    if (const char* p = std::getenv("MP_PROBE_ODF"); p != nullptr && *p != 0) {
      odf = juce::File(juce::String::fromUTF8(p));
    } else {
      const auto made = mp::writeTestSound(out_.getChildFile("organ").getFullPathName().toStdString());
      if (!made.ok) {
        anomaly("load-failed", "Test Sound not generated: " + juce::String(made.error));
        end();
        return;
      }
      odf = juce::File(juce::String(made.organFile.string()));
    }
    note("organ: " + odf.getFullPathName());
    const auto loaded = proc_->loadOrgan(odf, envInt("MP_PROBE_MAX_FRAMES", 0), false);
    if (!loaded.ok) {
      anomaly("load-failed", juce::String(loaded.error));
      end();
      return;
    }
    editor_->organLoadedForTest();
    pump(800);
    settleNewWindows(0);
    // A registration: up to six sounding stops, from every division.
    int drawn = 0;
    for (const auto& s : proc_->stopList())
      if (s.playable && !s.control && drawn < 6) {
        proc_->setStopEngaged(s.stopId, true);
        ++drawn;
      }
    note(juce::String(drawn) + " stops drawn");
    pump(300);
    picture(*editor_, "main");
    baseline_ = play();
    step().sound = baseline_;
    step().sounded = true;
    writeWav(baseline_.audio, "baseline");
    checkSound(baseline_, true);
    end();
  }

  // The phrase: a chord held `holdS` on the first `channels` MIDI channels
  // (every keyboard on its default channel), released, `tailS` of tail.
  Sound play(double holdS = 1.5, double tailS = 1.5, int channels = 1) {
    Sound s;
    const int hold = static_cast<int>(holdS * kRate / kBlock), tail = static_cast<int>(tailS * kRate / kBlock);
    s.audio.setSize(2, (hold + tail) * kBlock);
    s.audio.clear();
    juce::AudioBuffer<float> buf(2, kBlock);
    const int chord[] = {48, 55, 60, 64, 67};
    const double blockSeconds = kBlock / kRate;
    for (int b = 0; b < hold + tail; ++b) {
      juce::MidiBuffer midi;
      for (int ch = 1; ch <= channels; ++ch) {
        if (b == 0)
          for (int n : chord) midi.addEvent(juce::MidiMessage::noteOn(ch, n, 0.8f), 0);
        if (b == hold)
          for (int n : chord) midi.addEvent(juce::MidiMessage::noteOff(ch, n), 0);
      }
      buf.clear();
      const auto t0 = std::chrono::steady_clock::now();
      proc_->processBlock(buf, midi);
      if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > blockSeconds) ++s.lateBlocks;
      for (int c = 0; c < 2; ++c) s.audio.copyFrom(c, b * kBlock, buf, std::min(c, buf.getNumChannels() - 1), 0, kBlock);
    }
    // Measures.
    double sum = 0.0, absSum = 0.0, diffSum = 0.0;
    const int n = s.audio.getNumSamples();
    for (int c = 0; c < 2; ++c) {
      const float* x = s.audio.getReadPointer(c);
      for (int i = 0; i < n; ++i) {
        if (!std::isfinite(x[i])) {
          s.finite = false;
          continue;
        }
        sum += double(x[i]) * x[i];
        absSum += std::abs(x[i]);
        if (i > 0) diffSum += std::abs(x[i] - x[i - 1]);
        s.peak = std::max(s.peak, double(std::abs(x[i])));
      }
    }
    s.rmsDb = sum > 0.0 ? 10.0 * std::log10(sum / (2.0 * n)) : -200.0;
    s.brightness = absSum > 0.0 ? diffSum / absSum : 0.0;
    // The tail: 10 ms windows after the release, until 60 dB under the last held window.
    const int win = static_cast<int>(0.01 * kRate), rel = hold * kBlock;
    auto level = [&](int from) {
      double e = 0.0;
      for (int c = 0; c < 2; ++c)
        for (int i = from; i < std::min(from + win, n); ++i) e += double(s.audio.getSample(c, i)) * s.audio.getSample(c, i);
      return e;
    };
    const double held = level(rel - win);
    s.tailS = 0.0;
    if (held > 0.0)
      for (int i = rel; i + win <= n; i += win) {
        if (level(i) < held * 1e-6) break;
        s.tailS = double(i + win - rel) / kRate;
      }
    return s;
  }

  void checkSound(const Sound& s, bool mustSound) {
    if (!s.finite) anomaly("audio-nan", "the phrase holds NaN or infinite samples");
    if (s.peak > 1.0) anomaly("audio-clip", "peak " + juce::String(s.peak, 3));
    if (mustSound && s.rmsDb < -70.0) anomaly("audio-silent", "the phrase at " + juce::String(s.rmsDb, 1) + " dB");
    if (s.lateBlocks > 0) note(juce::String(s.lateBlocks) + " late blocks");
  }

  // After a change: the phrase again; a WAV when it sounds different.
  void listen(const juce::String& label) {
    auto s = play();
    checkSound(s, false);
    step().sounded = true;
    if (soundDiffers(baseline_, s)) {
      note("sound changed (" + label + "): " + juce::String(s.rmsDb - baseline_.rmsDb, 1) + " dB, brightness " +
           juce::String(s.brightness / std::max(baseline_.brightness, 1e-9), 2) + "x, tail " + juce::String(s.tailS, 2) +
           " s against " + juce::String(baseline_.tailS, 2) + " s");
      writeWav(s.audio, label);
    }
    step().sound = std::move(s);
  }

  // After the change is undone, the phrase must sound as it did.
  void listenRestored(const juce::String& what) {
    auto s = play();
    if (soundDiffers(baseline_, s)) {
      anomaly("sound-not-restored", what + ": " + juce::String(s.rmsDb - baseline_.rmsDb, 1) + " dB, tail " +
                                        juce::String(s.tailS, 2) + " s against " + juce::String(baseline_.tailS, 2) + " s");
      writeWav(s.audio, "not-restored");
      baseline_ = std::move(s);  // the next comparisons start from here
    }
  }

  void writeWav(const juce::AudioBuffer<float>& audio, const juce::String& label) {
    if (audio.getNumSamples() == 0) return;
    const auto name = juce::String(step().index).paddedLeft('0', 4) + "-" + juce::File::createLegalFileName(label).substring(0, 40) + ".wav";
    const auto file = wavs_.getChildFile(name);
    auto os = std::make_unique<juce::FileOutputStream>(file);
    if (!os->openedOk()) return;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.get(), kRate, 2, 24, {}, 0));
    if (w == nullptr) return;
    os.release();
    w->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    step().wavs.add(name);
  }


  // ---- the organ itself -----------------------------------------------------
  void idle(int blocks) {
    juce::AudioBuffer<float> buf(2, kBlock);
    for (int i = 0; i < blocks; ++i) {
      juce::MidiBuffer none;
      buf.clear();
      proc_->processBlock(buf, none);
    }
  }

  // How much the held part of a phrase swells and fades: the spread of its
  // 10 ms levels over their mean, the first and last quarter left out.
  static double wobble(const Sound& s, double holdS) {
    const int win = static_cast<int>(0.01 * kRate);
    const int from = static_cast<int>(holdS * 0.25 * kRate), to = static_cast<int>(holdS * 0.9 * kRate);
    std::vector<double> levels;
    for (int i = from; i + win <= to && i + win <= s.audio.getNumSamples(); i += win) {
      double e = 0.0;
      for (int c = 0; c < s.audio.getNumChannels(); ++c)
        for (int k = i; k < i + win; ++k) e += double(s.audio.getSample(c, k)) * s.audio.getSample(c, k);
      levels.push_back(std::sqrt(e / win));
    }
    if (levels.size() < 4) return 0.0;
    double mean = 0.0, var = 0.0;
    for (double l : levels) mean += l;
    mean /= double(levels.size());
    for (double l : levels) var += (l - mean) * (l - mean);
    return mean > 0.0 ? std::sqrt(var / double(levels.size())) / mean : 0.0;
  }

  std::vector<mp::Id> drawnNow() const {
    std::vector<mp::Id> out;
    for (const auto& s : proc_->stopList())
      if (proc_->stopEngaged(s.stopId)) out.push_back(s.stopId);
    return out;
  }

  void drawOnly(const std::vector<mp::Id>& ids) {
    for (const auto& s : proc_->stopList()) {
      const bool want = std::find(ids.begin(), ids.end(), s.stopId) != ids.end();
      if (proc_->stopEngaged(s.stopId) != want) proc_->setStopEngaged(s.stopId, want);
    }
    idle(20);
  }

  void walkOrgan() {
    const auto registration = drawnNow();
    const auto& model = proc_->organModel();
    std::vector<mp::Id> sounding;
    for (const auto& s : proc_->stopList())
      if (s.playable && !s.control) sounding.push_back(s.stopId);

    // Every stop alone: it sounds, and it stays drawn.
    const int maxStops = envInt("MP_APPWALK_MAX_STOPS", 200);
    int n = 0, silent = 0;
    for (const auto& s : proc_->stopList()) {
      if (!s.playable || s.control || n++ >= maxStops || !budgetLeft()) continue;
      begin("Organ > stop alone > " + juce::String(s.name));
      drawOnly({s.stopId});
      auto sound = play(0.6, 0.4, 6);
      checkSound(sound, false);
      step().sound = sound;
      step().sounded = true;
      if (!proc_->stopEngaged(s.stopId)) anomaly("stop-jump-back", juce::String(s.name) + " is off after playing");
      if (sound.rmsDb < -70.0) {
        anomaly("stop-silent", juce::String(s.name) + " at " + juce::String(sound.rmsDb, 1) + " dB");
        writeWav(sound.audio, "silent " + juce::String(s.name));
        ++silent;
      }
      end();
    }

    // Each tremulant on the full organ: the held chord must swell and fade
    // more with it than without it.
    for (const auto& [id, t] : model.tremulants) {
      if (t.controllingSwitchId == 0 || !budgetLeft()) continue;
      begin("Organ > tremulant > " + juce::String(t.name));
      drawOnly(sounding);
      const mp::Id sw = proc_->playerSwitchFor(t.controllingSwitchId);
      const bool was = proc_->switchEngaged(sw);
      proc_->setSwitchEngaged(sw, false);
      idle(40);
      const auto off = play(2.0, 0.3, 6);
      proc_->setSwitchEngaged(sw, true);
      idle(40);
      const auto on = play(2.0, 0.3, 6);
      proc_->setSwitchEngaged(sw, was);
      idle(20);
      const double w0 = wobble(off, 2.0), w1 = wobble(on, 2.0);
      note("level wobble " + juce::String(w0, 3) + " off, " + juce::String(w1, 3) + " on");
      writeWav(on.audio, "tremulant " + juce::String(t.name));
      if (on.rmsDb > -70.0 && w1 < w0 * 1.2 + 0.005)
        anomaly("tremulant-inaudible", juce::String(t.name) + ": wobble " + juce::String(w0, 3) + " -> " + juce::String(w1, 3));
      step().sound = on;
      step().sounded = true;
      end();
    }

    // Each swell box on the full organ: open louder than closed.
    for (const auto& [id, e] : model.enclosures) {
      if (e.continuousControlId == 0 || !budgetLeft()) continue;
      begin("Organ > swell box > " + juce::String(e.name));
      drawOnly(sounding);
      const mp::Id control = proc_->playerControlFor(e.continuousControlId);
      proc_->setContinuousControl(control, 0);
      idle(80);
      const auto closed = play(1.0, 0.3, 6);
      proc_->setContinuousControl(control, 127);
      idle(80);
      const auto open = play(1.0, 0.3, 6);
      note("closed " + juce::String(closed.rmsDb, 1) + " dB, open " + juce::String(open.rmsDb, 1) + " dB");
      if (std::abs(open.rmsDb - closed.rmsDb) < 1.0)
        anomaly("swell-no-effect", juce::String(e.name) + ": " + juce::String(closed.rmsDb, 1) + " dB closed, " +
                                       juce::String(open.rmsDb, 1) + " dB open");
      step().sound = open;
      step().sounded = true;
      end();
    }

    // General cancel: nothing of the registration stays drawn.
    if (budgetLeft()) {
      begin("Organ > general cancel");
      drawOnly(sounding);
      proc_->pressGeneralCancel();
      idle(200);
      pump(100);
      int left = 0;
      for (mp::Id id : sounding)
        if (proc_->stopEngaged(id)) ++left;
      if (left > 0) anomaly("cancel-left", juce::String(left) + " of " + juce::String((int)sounding.size()) + " stops still drawn");
      picture(*editor_, "after cancel");
      end();
    }

    drawOnly(registration);
    std::printf("  organ: %d silent stops\n", silent);
  }

  // ---- pictures and their checks -----------------------------------------
  void picture(juce::Component& c, const juce::String& label) {
    if (c.getWidth() <= 0 || c.getHeight() <= 0) {
      anomaly("window-empty", describe(c) + " has no size");
      return;
    }
    const auto img = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
    const auto name = juce::String(step().index).paddedLeft('0', 4) + "-" + juce::String(step().pictures.size()) + "-" +
                      juce::File::createLegalFileName(label).substring(0, 40) + ".png";
    juce::FileOutputStream os(pics_.getChildFile(name));
    if (os.openedOk() && juce::PNGImageFormat().writeImageToStream(img, os)) step().pictures.add(name);
    // One colour over 98 % of the window: drawn blank.
    std::map<juce::uint32, int> counts;
    int samples = 0;
    for (int y = 0; y < img.getHeight(); y += 4)
      for (int x = 0; x < img.getWidth(); x += 4, ++samples) ++counts[img.getPixelAt(x, y).getARGB()];
    int most = 0;
    for (const auto& [colour, n] : counts) most = std::max(most, n);
    if (samples > 0 && most > samples * 98 / 100) anomaly("window-blank", label + " is one colour");
    inspect(c, c, false);
  }

  static bool isControl(const juce::Component& c) {
    return dynamic_cast<const juce::Button*>(&c) != nullptr || dynamic_cast<const juce::ComboBox*>(&c) != nullptr ||
           dynamic_cast<const juce::Slider*>(&c) != nullptr || dynamic_cast<const juce::Label*>(&c) != nullptr ||
           dynamic_cast<const juce::TextEditor*>(&c) != nullptr;
  }

  // Controls outside their window, cut text, overlapping neighbours.
  void inspect(juce::Component& root, juce::Component& c, bool scrolled) {
    std::vector<juce::Component*> shown;
    for (auto* child : c.getChildren())
      if (child->isVisible()) shown.push_back(child);
    for (auto* child : shown) {
      const auto area = root.getLocalArea(child, child->getLocalBounds());
      const bool inViewport = scrolled || dynamic_cast<juce::Viewport*>(&c) != nullptr;
      if (isControl(*child)) {
        if (child->getWidth() < 4 || child->getHeight() < 4) {
          if (describe(*child).isNotEmpty()) anomaly("control-zero", describe(*child) + " at " + area.toString());
        } else if (!inViewport && !root.getLocalBounds().expanded(1).contains(area)) {
          anomaly("control-offscreen", describe(*child) + " at " + area.toString() + " in " + root.getLocalBounds().toString());
        }
        checkText(*child);
      }
      inspect(root, *child, inViewport);
    }
    // Neighbours: two controls of one parent covering each other.
    for (size_t i = 0; i < shown.size(); ++i)
      for (size_t j = i + 1; j < shown.size(); ++j) {
        if (!isControl(*shown[i]) || !isControl(*shown[j])) continue;
        const auto a = shown[i]->getBounds(), b = shown[j]->getBounds();
        const auto both = a.getIntersection(b);
        const int smaller = std::min(a.getWidth() * a.getHeight(), b.getWidth() * b.getHeight());
        if (smaller > 16 && both.getWidth() * both.getHeight() * 4 > smaller)
          anomaly("control-overlap", describe(*shown[i]) + " " + a.toString() + " and " + describe(*shown[j]) + " " + b.toString());
      }
  }

  void checkText(juce::Component& c) {
    if (auto* l = dynamic_cast<juce::Label*>(&c)) {
      const auto text = l->getText();
      if (text.isEmpty() || l->isBeingEdited()) return;
      const auto box = l->getBorderSize().subtractedFrom(l->getLocalBounds());
      const auto font = l->getFont();
      const int lines = std::max(1, static_cast<int>(box.getHeight() / std::max(1.0f, font.getHeight())));
      const float needed = juce::GlyphArrangement::getStringWidth(font, text) * l->getMinimumHorizontalScale();
      if (box.getWidth() > 0 && needed > static_cast<float>(box.getWidth() * lines) + 2.0f)
        anomaly("text-cut", "label \"" + text.substring(0, 60) + "\" needs " + juce::String(int(needed)) + " px of " +
                                juce::String(box.getWidth() * lines));
    } else if (auto* b = dynamic_cast<juce::TextButton*>(&c)) {
      const auto text = b->getButtonText();
      if (text.isEmpty()) return;
      const auto font = b->getLookAndFeel().getTextButtonFont(*b, b->getHeight());
      const int lines = b->getHeight() >= font.getHeight() * 2.2f ? 2 : 1;
      const float room = static_cast<float>(b->getWidth()) - std::min(font.getHeight(), 2.0f + 6.0f) * 2.0f;
      const float needed = juce::GlyphArrangement::getStringWidth(font, text) * 0.7f;
      if (room > 0 && needed > room * lines + 2.0f)
        anomaly("text-cut", "button \"" + text.substring(0, 60) + "\" needs " + juce::String(int(needed)) + " px of " +
                                juce::String(int(room * lines)));
    }
  }

  // ---- windows -----------------------------------------------------------
  std::vector<juce::Component::SafePointer<juce::Component>> desktopNow() const {
    std::vector<juce::Component::SafePointer<juce::Component>> out;
    auto& d = juce::Desktop::getInstance();
    for (int i = 0; i < d.getNumComponents(); ++i) {
      auto* c = d.getComponent(i);
      if (c == nullptr || c == main_ || !c->isVisible()) continue;
      if (dynamic_cast<juce::TooltipWindow*>(c) != nullptr) continue;
      out.emplace_back(c);
    }
    return out;
  }

  static bool contains(const std::vector<juce::Component::SafePointer<juce::Component>>& v, const juce::Component* c) {
    for (const auto& p : v)
      if (p.getComponent() == c) return true;
    return false;
  }

  void closeWindow(juce::Component* c) {
    juce::Component::SafePointer<juce::Component> safe(c);
    if (auto* dw = dynamic_cast<juce::DocumentWindow*>(c)) dw->closeButtonPressed();
    else if (auto* box = dynamic_cast<juce::CallOutBox*>(c)) box->dismiss();
    else if (c->isCurrentlyModal()) c->exitModalState(0);
    pump(250);
    if (safe != nullptr && safe->isVisible() && safe->isCurrentlyModal()) {
      safe->exitModalState(0);
      pump(250);
    }
    if (safe != nullptr && safe->isVisible()) {
      anomaly("window-not-closed", describe(*safe));
      safe->setVisible(false);
    }
  }

  // Windows that appeared since `before`: pictured, walked, closed.
  void handleNew(const std::vector<juce::Component::SafePointer<juce::Component>>& before, int depth) {
    juce::PopupMenu::dismissAllActiveMenus();
    for (int round = 0; round < 4; ++round) {
      std::vector<juce::Component*> fresh;
      for (const auto& p : desktopNow())
        if (!contains(before, p.getComponent())) fresh.push_back(p.getComponent());
      if (fresh.empty()) return;
      for (auto* w : fresh) {
        juce::Component::SafePointer<juce::Component> safe(w);
        const auto name = describe(*w);
        note("window: " + name);
        picture(*w, name);
        if (depth < 2 && safe != nullptr) walkControls(*w, name, depth);
        if (safe != nullptr) closeWindow(safe.getComponent());
      }
    }
  }

  void settleNewWindows(int depth) { handleNew({}, depth); }

  void closeAll() {
    juce::PopupMenu::dismissAllActiveMenus();
    for (const auto& p : desktopNow())
      if (p != nullptr) closeWindow(p.getComponent());
  }

  // ---- controls inside a window -------------------------------------------
  static void collect(juce::Component& c, std::vector<juce::Component::SafePointer<juce::Component>>& out) {
    for (auto* child : c.getChildren()) {
      if (!child->isVisible() || !child->isEnabled()) continue;
      if (dynamic_cast<juce::ToggleButton*>(child) != nullptr || dynamic_cast<juce::ComboBox*>(child) != nullptr ||
          dynamic_cast<juce::Slider*>(child) != nullptr || dynamic_cast<juce::TabbedComponent*>(child) != nullptr ||
          dynamic_cast<juce::TextButton*>(child) != nullptr)
        out.emplace_back(child);
      if (dynamic_cast<juce::TabbedComponent*>(child) == nullptr) collect(*child, out);
    }
  }

  void walkControls(juce::Component& window, const juce::String& windowName, int depth) {
    juce::Component::SafePointer<juce::Component> win(&window);
    std::vector<juce::Component::SafePointer<juce::Component>> controls;
    collect(window, controls);
    int done = 0;
    for (auto& p : controls) {
      if (win == nullptr || !win->isVisible() || !budgetLeft() || done >= maxControls_) break;
      auto* c = p.getComponent();
      if (c == nullptr || !c->isShowing() || !c->isEnabled()) continue;
      const auto what = describe(*c);
      if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(c)) {
        walkTabbed(*tabs, windowName, depth);
        ++done;
        continue;
      }
      if (leftAlone(what)) continue;
      if (auto* t = dynamic_cast<juce::ToggleButton*>(c)) {
        begin(windowName + " > toggle " + what);
        const auto before = desktopNow();
        t->triggerClick();
        pump(150);
        listen("toggle " + what);
        handleNew(before, depth + 1);
        if (p != nullptr) {
          t->triggerClick();
          pump(150);
        }
        listenRestored("toggle " + what);
        end();
      } else if (auto* cb = dynamic_cast<juce::ComboBox*>(c)) {
        const int was = cb->getSelectedId();
        const int items = std::min(cb->getNumItems(), 8);
        begin(windowName + " > choice " + what + " (" + juce::String(cb->getNumItems()) + " items)");
        for (int i = 0; i < items && p != nullptr; ++i) {
          const int id = cb->getItemId(i);
          if (id == was || !cb->isItemEnabled(id)) continue;
          const auto before = desktopNow();
          cb->setSelectedId(id, juce::sendNotificationSync);
          pump(100);
          listen("choice " + what + " = " + cb->getItemText(i));
          handleNew(before, depth + 1);
        }
        if (p != nullptr && was != 0) {
          cb->setSelectedId(was, juce::sendNotificationSync);
          pump(100);
        }
        listenRestored("choice " + what);
        end();
      } else if (auto* s = dynamic_cast<juce::Slider*>(c)) {
        const double was = s->getValue();
        begin(windowName + " > slider " + what);
        s->setValue(s->getMinimum(), juce::sendNotificationSync);
        pump(80);
        listen("slider " + what + " min");
        if (p != nullptr) {
          s->setValue(s->getMaximum(), juce::sendNotificationSync);
          pump(80);
          listen("slider " + what + " max");
        }
        if (p != nullptr) {
          s->setValue(was, juce::sendNotificationSync);
          pump(80);
        }
        listenRestored("slider " + what);
        end();
      } else if (auto* b = dynamic_cast<juce::TextButton*>(c)) {
        // Buttons that open a window ("...") are walked one level down; the
        // others act on the organ or close the window, and are noted.
        if (!b->getButtonText().endsWith("...") && !b->getButtonText().endsWith(juce::String::fromUTF8("\xe2\x80\xa6")))
          continue;
        begin(windowName + " > button " + what);
        const auto before = desktopNow();
        b->triggerClick();
        pump(400);
        handleNew(before, depth + 1);
        end();
      }
      ++done;
    }
  }

  void walkTabbed(juce::TabbedComponent& tabs, const juce::String& windowName, int depth) {
    juce::Component::SafePointer<juce::TabbedComponent> safe(&tabs);
    const int was = tabs.getCurrentTabIndex();
    for (int i = 0; i < tabs.getNumTabs() && safe != nullptr && budgetLeft(); ++i) {
      const auto tabName = tabs.getTabNames()[i];
      begin(windowName + " > tab " + tabName);
      tabs.setCurrentTabIndex(i, true);
      pump(300);
      if (auto* top = tabs.getTopLevelComponent()) picture(*top, windowName + " " + tabName);
      end();
      if (auto* content = tabs.getCurrentContentComponent(); content != nullptr && depth < 2)
        walkControls(*content, windowName + " > " + tabName, depth + 1);
    }
    if (safe != nullptr && was >= 0) tabs.setCurrentTabIndex(was, true);
  }

  // ---- the main window's tabs and menus -----------------------------------
  void walkTabs() {
    for (int t = 0; t < editor_->tabCountForTest() && budgetLeft(); ++t) {
      begin("Main tab " + juce::String(t + 1));
      editor_->pressTabForTest(t);
      pump(400);
      note("drawn: " + editor_->drawnForTest());
      picture(*editor_, "tab " + juce::String(t + 1));
      end();
    }
    if (editor_->tabCountForTest() > 0) editor_->pressTabForTest(0);
  }

  void walkMenus() {
    auto* bar = editor_->menuBarForTest();
    if (bar == nullptr) {
      begin("Menus");
      anomaly("menu-missing", "no menu bar");
      end();
      return;
    }
    const auto names = bar->getMenuBarNames();
    for (int m = 0; m < names.size(); ++m) {
      // The items first, then each one chosen with a fresh menu: a choice
      // that loads or reloads changes the menus.
      struct Item { int id; juce::String text; bool ticked; };
      std::vector<Item> items;
      std::function<void(const juce::PopupMenu&, const juce::String&)> gather = [&](const juce::PopupMenu& menu,
                                                                                    const juce::String& prefix) {
        for (juce::PopupMenu::MenuItemIterator it(menu, false); it.next();) {
          const auto& item = it.getItem();
          if (item.isSeparator || item.isSectionHeader) continue;
          if (item.subMenu != nullptr) {
            gather(*item.subMenu, prefix + item.text + " > ");
            continue;
          }
          if (item.itemID == 0) continue;
          if (!item.isEnabled) {
            notesDisabled_.add(names[m] + " > " + prefix + item.text);
            continue;
          }
          items.push_back({item.itemID, prefix + item.text, item.isTicked});
        }
      };
      gather(bar->getMenuForIndex(m, names[m]), {});
      for (const auto& item : items) {
        if (!budgetLeft()) return;
        const auto path = "Menu " + names[m] + " > " + item.text;
        if (leftAlone(item.text)) {
          skipped_.add(path);
          continue;
        }
        begin(path);
        const auto before = desktopNow();
        (void)bar->getMenuForIndex(m, names[m]);
        bar->menuItemSelected(item.id, m);
        pump(600);
        const bool opened = desktopNow().size() > before.size();
        listen(item.text);
        handleNew(before, 0);
        if (!opened) picture(*editor_, item.text);
        // A ticked choice flipped: flipped back.
        bool tickedNow = item.ticked;
        const auto menuNow = bar->getMenuForIndex(m, names[m]);  // the iterator keeps a reference
        for (juce::PopupMenu::MenuItemIterator it(menuNow, true); it.next();)
          if (it.getItem().itemID == item.id) tickedNow = it.getItem().isTicked;
        if (tickedNow != item.ticked) {
          const auto again = desktopNow();
          (void)bar->getMenuForIndex(m, names[m]);
          bar->menuItemSelected(item.id, m);
          pump(400);
          handleNew(again, 1);
          note("ticked choice set back");
        }
        listenRestored(item.text);
        end();
      }
    }
  }

  // ---- report --------------------------------------------------------------
  void writeReport() {
    std::map<juce::String, int> kinds;
    for (const auto& s : steps_)
      for (const auto& a : s.anomalies) ++kinds[a.upToFirstOccurrenceOf(":", false, false)];
    juce::String json = "{\"steps\":" + juce::String(static_cast<int>(steps_.size())) + ",\"anomalies\":{";
    bool first = true;
    for (const auto& [k, n] : kinds) {
      json << (first ? "" : ",") << "\"" << jsonEscape(k) << "\":" << n;
      first = false;
    }
    json << "},\"skipped\":[";
    for (int i = 0; i < skipped_.size(); ++i) json << (i ? "," : "") << "\"" << jsonEscape(skipped_[i]) << "\"";
    json << "],\"disabled\":[";
    for (int i = 0; i < notesDisabled_.size(); ++i) json << (i ? "," : "") << "\"" << jsonEscape(notesDisabled_[i]) << "\"";
    json << "]}\n";
    out_.getChildFile("summary.json").replaceWithText(json, false, false, "\n");

    juce::String h;
    h << "<!doctype html><meta charset=utf-8><title>App walk</title><style>"
         "body{font:14px system-ui;background:#111;color:#ddd;margin:20px}td{vertical-align:top;padding:6px;border-bottom:1px solid #333}"
         "img{max-width:360px;border:1px solid #444;margin:2px}.a{color:#f88}.n{color:#9a9}a{color:#8bf}</style>";
    h << "<h1>App walk</h1><p>" << juce::String(static_cast<int>(steps_.size())) << " steps, " << anomalyCount()
      << " anomalies</p><ul>";
    for (const auto& [k, n] : kinds) h << "<li>" << htmlEscape(k) << ": " << n << "</li>";
    h << "</ul><p>Left alone: " << htmlEscape(skipped_.joinIntoString("; ")) << "</p><table>";
    for (const auto& s : steps_) {
      h << "<tr><td>" << s.index << "</td><td><b>" << htmlEscape(s.path) << "</b> <small>" << juce::String(s.seconds, 1)
        << " s</small>";
      for (const auto& a : s.anomalies) h << "<div class=a>" << htmlEscape(a) << "</div>";
      for (const auto& n : s.notes) h << "<div class=n>" << htmlEscape(n) << "</div>";
      if (s.sounded)
        h << "<div>sound " << juce::String(s.sound.rmsDb, 1) << " dB, peak " << juce::String(s.sound.peak, 3) << ", tail "
          << juce::String(s.sound.tailS, 2) << " s</div>";
      for (const auto& w : s.wavs) h << "<div><audio controls preload=none src=\"sound/" << w << "\"></audio> " << w << "</div>";
      if (!s.log.isEmpty())
        h << "<details><summary>log, " << s.log.size() << " lines</summary><pre>"
          << htmlEscape(s.log.joinIntoString("\n").substring(0, 4000)) << "</pre></details>";
      h << "</td><td>";
      for (const auto& p : s.pictures) h << "<a href=\"pictures/" << p << "\"><img loading=lazy src=\"pictures/" << p << "\"></a>";
      h << "</td></tr>";
    }
    h << "</table>";
    out_.getChildFile("report.html").replaceWithText(h, false, false, "\n");
  }

  juce::File out_, pics_, wavs_, data_, previousData_;
  std::unique_ptr<WalkLogger> logger_;
  mp::MasterpieceProcessor* proc_ = nullptr;
  mp::ui::MasterpieceEditor* editor_ = nullptr;
  juce::Component* main_ = nullptr;
  std::vector<Step> steps_;
  Sound baseline_;
  juce::StringArray skipped_, notesDisabled_;
  std::chrono::steady_clock::time_point started_;
  int maxSteps_ = 3000, maxControls_ = 60;
};

bool screenToShowOn() {
#if JUCE_LINUX
  if (juce::SystemStats::getEnvironmentVariable("DISPLAY", {}).isEmpty() &&
      juce::SystemStats::getEnvironmentVariable("WAYLAND_DISPLAY", {}).isEmpty())
    return false;
#endif
  const auto* primary = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
  return primary != nullptr && primary->userArea.getWidth() >= 1000 && primary->userArea.getHeight() >= 700;
}

}  // namespace

class AppWalkProbe final : public mp::test::Test {
public:
  AppWalkProbe() : Test("probe.app.walk", mp::test::Category::Functional) {}

  void run() override {
    const char* out = std::getenv("MP_APPWALK_OUT");
    if (out == nullptr || *out == 0) return;
    juce::MessageManager::getInstance();
    MP_CHECK(screenToShowOn(), "the walk needs a screen of at least 1000 x 700 (Xvfb on a server)");
    AppWalk walk{juce::File(juce::String::fromUTF8(out))};
    walk.run();
    std::printf("  app walk: %zu steps, %d anomalies, report in %s\n", walk.stepCount(), walk.anomalyCount(), out);
  }
};
static AppWalkProbe g_appWalk;

#endif
