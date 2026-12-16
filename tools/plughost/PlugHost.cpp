// mp_plughost: a minimal headless plugin host for testing the Masterpiece
// plugin without a DAW. It loads the plugin the way a DAW does (VST3 bundle,
// Audio Unit .component, LV2 bundle), checks its buses and layouts, plays a
// few chords, saves and restores its state, and unloads it. Every step prints
// PASS, FAIL or INFO; any FAIL makes the exit code 1.
//
// The organ reaches the plugin the way a DAW project gives it back: as the
// plugin's saved state, wrapped in the format's own container, through
// setStateInformation. The plugin's state is <MasterpieceState organ="...">
// (MasterpieceProcessor::getStateInformation).

#include <juce_audio_processors/juce_audio_processors.h>

#include "TestSound.h"

#include <cmath>
#include <cstdio>
#include <functional>

#if JUCE_MAC
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

int failures = 0;

void report(const char* verdict, const juce::String& step, const juce::String& detail = {}) {
  std::printf("%-4s  %s%s%s\n", verdict, step.toRawUTF8(), detail.isEmpty() ? "" : ": ",
              detail.toRawUTF8());
  std::fflush(stdout);
}
void check(bool ok, const juce::String& step, const juce::String& detail = {}) {
  report(ok ? "PASS" : "FAIL", step, detail);
  if (!ok) ++failures;
}
void info(const juce::String& step, const juce::String& detail) { report("INFO", step, detail); }

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

// ---- the plugin's own state inside each format's container ------------------

#if JUCE_MAC
// An Audio Unit's ClassInfo: a property list whose "jucePluginState" is the
// plugin's state.
bool auState(const juce::MemoryBlock& host, juce::MemoryBlock* raw, const juce::MemoryBlock* with,
             juce::MemoryBlock* out) {
  CFDataRef d = CFDataCreate(nullptr, static_cast<const UInt8*>(host.getData()), (CFIndex)host.getSize());
  CFPropertyListRef pl = CFPropertyListCreateWithData(nullptr, d, kCFPropertyListMutableContainersAndLeaves,
                                                      nullptr, nullptr);
  CFRelease(d);
  if (pl == nullptr) return false;
  bool ok = false;
  if (CFGetTypeID(pl) == CFDictionaryGetTypeID()) {
    auto dict = (CFMutableDictionaryRef)pl;
    if (raw != nullptr) {
      auto v = (CFDataRef)CFDictionaryGetValue(dict, CFSTR("jucePluginState"));
      if (v != nullptr && CFGetTypeID(v) == CFDataGetTypeID()) {
        raw->replaceAll(CFDataGetBytePtr(v), (size_t)CFDataGetLength(v));
        ok = true;
      }
    } else {
      CFDataRef v = CFDataCreate(nullptr, static_cast<const UInt8*>(with->getData()), (CFIndex)with->getSize());
      CFDictionarySetValue(dict, CFSTR("jucePluginState"), v);
      CFRelease(v);
      if (CFDataRef w = CFPropertyListCreateData(nullptr, pl, kCFPropertyListBinaryFormat_v1_0, 0, nullptr)) {
        out->replaceAll(CFDataGetBytePtr(w), (size_t)CFDataGetLength(w));
        CFRelease(w);
        ok = true;
      }
    }
  }
  CFRelease(pl);
  return ok;
}
#endif

// LV2: a Turtle document; the plugin's state is one string literal, base64.
bool lv2Literal(const juce::String& ttl, int& start, int& end, juce::MemoryBlock& raw) {
  for (int open = ttl.indexOfChar('"'); open >= 0; open = ttl.indexOfChar(end + 1, '"')) {
    end = ttl.indexOfChar(open + 1, '"');
    if (end < 0) return false;
    juce::MemoryBlock m;
    if (m.fromBase64Encoding(ttl.substring(open + 1, end)) &&
        juce::AudioProcessor::getXmlFromBinary(m.getData(), (int)m.getSize()) != nullptr) {
      start = open + 1;
      raw = m;
      return true;
    }
  }
  return false;
}

// The plugin's own state, out of the host-side state of `p`.
bool rawState(juce::AudioPluginInstance& p, juce::MemoryBlock& raw) {
  juce::MemoryBlock host;
  p.getStateInformation(host);
  const auto format = p.getPluginDescription().pluginFormatName;
  if (format == "VST3") {
    auto xml = juce::AudioProcessor::getXmlFromBinary(host.getData(), (int)host.getSize());
    auto* c = xml != nullptr ? xml->getChildByName("IComponent") : nullptr;
    return c != nullptr && raw.fromBase64Encoding(c->getAllSubText());
  }
  if (format == "LV2") {
    int s = 0, e = 0;
    return lv2Literal(host.toString(), s, e, raw);
  }
#if JUCE_MAC
  if (format == "AudioUnit") return auState(host, &raw, nullptr, nullptr);
#endif
  return false;
}

// `p`'s host-side state with the plugin's own state replaced by `raw`.
bool hostStateWith(juce::AudioPluginInstance& p, const juce::MemoryBlock& raw, juce::MemoryBlock& out) {
  juce::MemoryBlock host;
  p.getStateInformation(host);
  const auto format = p.getPluginDescription().pluginFormatName;
  if (format == "VST3") {
    auto xml = juce::AudioProcessor::getXmlFromBinary(host.getData(), (int)host.getSize());
    auto* c = xml != nullptr ? xml->getChildByName("IComponent") : nullptr;
    if (c == nullptr) return false;
    c->deleteAllTextElements();
    c->addTextElement(raw.toBase64Encoding());
    juce::AudioProcessor::copyXmlToBinary(*xml, out);
    return true;
  }
  if (format == "LV2") {
    const auto ttl = host.toString();
    int s = 0, e = 0;
    juce::MemoryBlock old;
    if (!lv2Literal(ttl, s, e, old)) return false;
    const auto text = ttl.substring(0, s) + raw.toBase64Encoding() + ttl.substring(e);
    out.replaceAll(text.toRawUTF8(), text.getNumBytesAsUTF8());
    return true;
  }
#if JUCE_MAC
  if (format == "AudioUnit") return auState(host, nullptr, &raw, &out);
#endif
  return false;
}

juce::String organOf(juce::AudioPluginInstance& p) {
  juce::MemoryBlock raw;
  if (!rawState(p, raw)) return {};
  auto xml = juce::AudioProcessor::getXmlFromBinary(raw.getData(), (int)raw.getSize());
  return xml != nullptr ? xml->getStringAttribute("organ") : juce::String();
}

// Waits for the organ to load: the plugin loads it on its message thread and
// names it in its state once it is in.
bool waitForOrgan(juce::AudioPluginInstance& p, const juce::File& organ, int timeoutMs = 60000) {
  const auto until = juce::Time::getMillisecondCounter() + (juce::uint32)timeoutMs;
  while (juce::Time::getMillisecondCounter() < until) {
    pump(100);
    if (juce::File(organOf(p)) == organ) return true;
  }
  return false;
}

// Gives `p` the organ the way a DAW restores a project.
bool loadOrgan(juce::AudioPluginInstance& p, const juce::File& organ) {
  juce::XmlElement state("MasterpieceState");
  state.setAttribute("version", 1);
  state.setAttribute("organ", organ.getFullPathName());
  juce::MemoryBlock raw, host;
  juce::AudioProcessor::copyXmlToBinary(state, raw);
  if (!hostStateWith(p, raw, host)) return false;
  p.setStateInformation(host.getData(), (int)host.getSize());
  return waitForOrgan(p, organ);
}

// ---- buses ------------------------------------------------------------------

juce::AudioProcessor::BusesLayout stereoBuses(const juce::AudioProcessor& p, int buses) {
  juce::AudioProcessor::BusesLayout l;
  for (int i = 0; i < p.getBusCount(true); ++i) l.inputBuses.add(juce::AudioChannelSet::disabled());
  // Buses past the asked ones are off. AU has no bus that is off:
  // setStereoBuses takes those away first where the plugin lets it.
  const int count = std::max(buses, p.getBusCount(false));
  for (int i = 0; i < count; ++i)
    l.outputBuses.add(i < buses ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled());
  return l;
}

// A layout names as many buses as the plugin has, so a plugin that lets its
// bus count change gets the count first, as a DAW sets it: an AU plugin
// refused one main stereo bus asked for while it still had sixteen.
bool setStereoBuses(juce::AudioProcessor& p, int buses) {
  while (p.getBusCount(false) > buses && p.canRemoveBus(false) && p.removeBus(false)) {}
  while (p.getBusCount(false) < buses && p.canAddBus(false) && p.addBus(false)) {}
  return p.setBusesLayout(stereoBuses(p, buses));
}

void describe(juce::AudioPluginInstance& p) {
  const auto d = p.getPluginDescription();
  info("plugin", d.name + " " + d.version + " by " + d.manufacturerName + ", " + d.pluginFormatName +
                     (d.isInstrument ? ", instrument" : ""));
  info("buses", juce::String(p.getBusCount(true)) + " in, " + juce::String(p.getBusCount(false)) + " out");
  const juce::AudioChannelSet sets[] = {juce::AudioChannelSet::mono(),         juce::AudioChannelSet::stereo(),
                                        juce::AudioChannelSet::quadraphonic(), juce::AudioChannelSet::create5point1(),
                                        juce::AudioChannelSet::create7point1(), juce::AudioChannelSet::discreteChannels(8),
                                        juce::AudioChannelSet::discreteChannels(16)};
  for (bool input : {true, false})
    for (int i = 0; i < p.getBusCount(input); ++i) {
      auto* bus = p.getBus(input, i);
      juce::StringArray offered;
      for (const auto& s : sets)
        if (bus->isLayoutSupported(s)) offered.add(s.getDescription());
      info(juce::String(input ? "in " : "out ") + juce::String(i),
           "\"" + bus->getName() + "\" now " + bus->getCurrentLayout().getDescription() + ", offers " +
               (offered.isEmpty() ? juce::String("none of the common layouts") : offered.joinIntoString(", ")));
    }
}

// ---- playing ----------------------------------------------------------------

struct Played {
  bool finite = true;
  float peak = 0.0f;  // the main bus
};

// `seconds` of blocks: a C major chord from 0.1 s to two thirds in, then its
// release, on channels 1 to 4. An organ's channels count from the pedal: with
// a pedal, its first manual is channel 2.
Played play(juce::AudioPluginInstance& p, double seconds) {
  Played r;
  const int channels = std::max(1, std::max(p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()));
  const int main = std::min(p.getTotalNumOutputChannels(), p.getChannelCountOfBus(false, 0));
  juce::AudioBuffer<float> buffer(channels, kBlock);
  const int blocks = std::max(1, (int)std::ceil(seconds * kRate / kBlock));
  const int on = (int)(0.1 * kRate / kBlock), off = blocks * 2 / 3;
  for (int b = 0; b < blocks; ++b) {
    juce::MidiBuffer midi;
    for (int channel = 1; channel <= 4; ++channel)
      for (int note : {60, 64, 67}) {
        if (b == on) midi.addEvent(juce::MidiMessage::noteOn(channel, note, (juce::uint8)100), 0);
        if (b == off) midi.addEvent(juce::MidiMessage::noteOff(channel, note), 0);
      }
    buffer.clear();
    p.processBlock(buffer, midi);
    for (int c = 0; c < channels; ++c) {
      const float* x = buffer.getReadPointer(c);
      for (int i = 0; i < kBlock; ++i) {
        if (!std::isfinite(x[i])) r.finite = false;
        if (c < main) r.peak = std::max(r.peak, std::abs(x[i]));
      }
    }
  }
  return r;
}

// prepareToPlay, then the organ again: a host may rebuild the plugin there
// and restore its state (JUCE's LV2 host does, as REAPER does), and the
// organ then loads anew.
// The state names the organ from the middle of its load on, and a load on a
// thread of the plugin's own (LV2) goes on after that: with an organ that
// must sound, short chords until it does; with another, a second's grace.
bool prepare(juce::AudioPluginInstance& p, const juce::File& organ, bool expectSound, bool offline = false) {
  p.setNonRealtime(offline);
  p.prepareToPlay(kRate, kBlock);
  if (organ == juce::File()) return true;
  if (!waitForOrgan(p, organ)) return false;
  if (!expectSound) {
    pump(1000);
    return true;
  }
  const auto until = juce::Time::getMillisecondCounter() + 60000u;
  while (juce::Time::getMillisecondCounter() < until) {
    pump(50);
    if (play(p, 0.3).peak > 1.0e-4f) {
      play(p, 1.0);  // nothing held: the chord is released two thirds in
      return true;
    }
  }
  return true;  // the playing check reports the silence
}

// Prepares, plays and releases; checks the output.
void playAndCheck(juce::AudioPluginInstance& p, double seconds, const juce::String& step, const juce::File& organFile,
                  bool expectSound) {
  const bool organ = organFile != juce::File();
  if (!prepare(p, organFile, expectSound)) check(false, step + ", prepared", "the organ is not back after prepareToPlay");
  const auto r = play(p, seconds);
  p.releaseResources();
  check(r.finite, step + ", finite output", r.finite ? "no NaN or Inf" : "NaN or Inf in the output");
  const auto level = "peak " + juce::String(juce::Decibels::gainToDecibels(r.peak, -200.0f), 1) + " dBFS";
  if (!organ)
    info(step + ", sound", level + " with no organ");
  else if (expectSound)
    check(r.peak > 1.0e-4f, step + ", sound on the main bus", level);
  else
    info(step + ", sound on the main bus", level + (r.peak > 1.0e-4f ? "" : " (silent: no stop drawn or no samples)"));
}

// ---- parameters -------------------------------------------------------------

// The first registration slot, "reg001". Each format orders and names the
// parameters its own way (LV2 lists them in another order, labelled
// "unused" until an organ names them), so the slot is found by its id, by
// its name ("reg001", or the stop it carries once an organ is loaded), and
// last by its place right after "Simple WAV (no DSP)"; -1 when the plugin
// has none.
int firstStopSlot(const juce::AudioPluginInstance& p, const juce::String& stop) {
  const auto& params = p.getParameters();
  for (int i = 0; i < params.size(); ++i) {
    if (auto* h = dynamic_cast<const juce::HostedAudioProcessorParameter*>(params[i]))
      // VST3 "reg001"; LV2 the parameter's URI, ending in ":reg001".
      if (const auto id = h->getParameterID();
          id == "reg001" || (id.endsWith("reg001") && !juce::CharacterFunctions::isLetterOrDigit(
                                                          id[id.length() - 7])))
        return i;
    const auto name = params[i]->getName(64);
    if (name == "reg001" || (stop.isNotEmpty() && name == stop)) return i;
  }
  for (int i = 0; i + 1 < params.size(); ++i)
    if (params[i]->getName(64) == "Simple WAV (no DSP)") return i + 1;
  return -1;
}

// Empty blocks: the room rings out.
void rest(juce::AudioPluginInstance& p, double seconds) {
  const int channels = std::max(1, std::max(p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()));
  juce::AudioBuffer<float> buffer(channels, kBlock);
  for (int b = 0, n = (int)std::ceil(seconds * kRate / kBlock); b < n; ++b) {
    juce::MidiBuffer none;
    buffer.clear();
    p.processBlock(buffer, none);
  }
}

// A value set as a DAW sets it: handed over with the next block, applied by
// the plugin once that block is over.
void setParameter(juce::AudioPluginInstance& p, int index, float value) {
  p.getParameters()[index]->setValue(value);
  rest(p, 0.05);
  pump(300);
  rest(p, 2.0);
}

// The pool a DAW automates: the first stop retired through its slot falls
// silent, drawn again it sounds, and a project saved with it off opens with
// it off.
void checkParameters(juce::AudioPluginInstance& p, const juce::File& organ,
                     const std::function<std::unique_ptr<juce::AudioPluginInstance>(const juce::String&)>& create) {
  const auto& params = p.getParameters();
  check(params.size() >= 900, "parameters", juce::String(params.size()) + " parameters");
  if (!prepare(p, organ, true)) check(false, "parameters, prepared", "the organ is not back after prepareToPlay");
  pump(300);
  // The Test Sound organ's one stop carries its own name.
  const int firstSlot = firstStopSlot(p, organ.getFileNameWithoutExtension() == "TestSound" ? "Test Sound" : "");
  check(firstSlot >= 0, "parameters, first slot found", firstSlot >= 0 ? "index " + juce::String(firstSlot) : "none");
  if (firstSlot < 0) return;
  info("parameters, first slot", "\"" + params[firstSlot]->getName(64) + "\" reads " +
                                     params[firstSlot]->getCurrentValueAsText());
  setParameter(p, firstSlot, 0.0f);
  const float off = play(p, 1.0).peak;
  check(off < 1.0e-3f, "parameters, stop retired by its slot",
        "peak " + juce::String(juce::Decibels::gainToDecibels(off, -200.0f), 1) + " dBFS");
  rest(p, 2.0);
  juce::MemoryBlock saved;
  p.getStateInformation(saved);
  setParameter(p, firstSlot, 1.0f);
  const float on = play(p, 1.0).peak;
  check(on > 1.0e-4f, "parameters, stop drawn by its slot",
        "peak " + juce::String(juce::Decibels::gainToDecibels(on, -200.0f), 1) + " dBFS");
  p.releaseResources();

  auto q = create("parameters, fresh instance");
  if (q == nullptr) return;
  setStereoBuses(*q, 1);
  q->setStateInformation(saved.getData(), (int)saved.getSize());
  check(waitForOrgan(*q, organ), "parameters, project reopened", "the organ is back");
  prepare(*q, organ, false);
  pump(500);
  rest(*q, 2.0);
  const float back = play(*q, 1.0).peak;
  const float slot = q->getParameters().size() > firstSlot ? q->getParameters()[firstSlot]->getValue() : -1.0f;
  check(back < 1.0e-3f && slot < 0.5f, "parameters, registration recalled",
        "slot " + juce::String(slot, 2) + ", peak " + juce::String(juce::Decibels::gainToDecibels(back, -200.0f), 1) +
            " dBFS");
  // Drawn again for the runs after this one: the organ keeps its last registration.
  setParameter(*q, firstSlot, 1.0f);
  q->releaseResources();
}

int usage() {
  std::fprintf(stderr,
               "usage: mp_plughost <plugin path> [--organ <file> | --test-sound] [--buses N] [--seconds S]\n"
               "  <plugin path>  a .vst3 bundle, an .lv2 bundle or a .component\n"
               "  --organ F      an organ for the plugin to load through its state\n"
               "  --test-sound   generate the Test Sound organ (one stop, drawn) and expect sound\n"
               "  --buses N      also try N stereo output buses\n"
               "  --seconds S    playing time per run, default 2\n");
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  juce::String pluginPath, organPath;
  bool testSound = false;
  int buses = 0;
  double seconds = 2.0;
  for (int i = 1; i < argc; ++i) {
    const juce::String a(argv[i]);
    const bool more = i + 1 < argc;
    if (a == "--organ" && more) organPath = argv[++i];
    else if (a == "--test-sound") testSound = true;
    else if (a == "--buses" && more) buses = juce::String(argv[++i]).getIntValue();
    else if (a == "--seconds" && more) seconds = juce::String(argv[++i]).getDoubleValue();
    else if (!a.startsWith("--") && pluginPath.isEmpty()) pluginPath = a;
    else return usage();
  }
  if (pluginPath.isEmpty() || seconds <= 0.0 || (testSound && organPath.isNotEmpty())) return usage();

  juce::ScopedJuceInitialiser_GUI gui;
  const juce::File plugin = juce::File::getCurrentWorkingDirectory().getChildFile(pluginPath);

  juce::File organ;
  // The generated organ's folder, removed on the way out.
  struct Scratch {
    juce::File folder;
    ~Scratch() { folder.deleteRecursively(); }
  } scratch;
  if (testSound) {
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getNonexistentChildFile("mp_plughost", {});
    folder.createDirectory();
    scratch.folder = folder;
    mp::TestSoundOptions o;
    o.sampleRate = (int)kRate;
    o.firstKey = 48;
    o.lastKey = 72;
    o.roomSeconds = 1.0;
    const auto made = mp::writeTestSound(folder.getFullPathName().toStdString(), o);
    check(made.ok, "test sound organ", made.ok ? juce::String(made.samples) + " samples" : juce::String(made.error));
    if (!made.ok) return 1;
    organ = juce::File(juce::String(made.organFile.string()));
  } else if (organPath.isNotEmpty()) {
    organ = juce::File::getCurrentWorkingDirectory().getChildFile(organPath);
    if (!organ.existsAsFile()) {
      check(false, "organ", organ.getFullPathName() + " not found");
      return 1;
    }
  }

  // 1. Scan and load, as a DAW does.
  juce::AudioPluginFormatManager formats;
  juce::addDefaultFormatsToManager(formats);
  juce::OwnedArray<juce::PluginDescription> types;
  for (auto* f : formats.getFormats())
    if (types.isEmpty() && f->fileMightContainThisPluginType(plugin.getFullPathName()))
      f->findAllTypesForFile(types, plugin.getFullPathName());
  check(!types.isEmpty(), "scan", plugin.getFullPathName() +
                                      (types.isEmpty() ? " holds no plugin this host reads"
                                                       : " holds " + types[0]->name + " (" + types[0]->pluginFormatName + ")"));
  if (types.isEmpty()) return 1;
  const auto desc = *types[0];
  const auto create = [&](const juce::String& step) {
    juce::String error;
    auto p = formats.createPluginInstance(desc, kRate, kBlock, error);
    check(p != nullptr, step, p != nullptr ? juce::String("instance created") : error);
    return p;
  };
  auto p = create("load");
  if (p == nullptr) return 1;

  // 2. What it offers.
  describe(*p);

  // 3. Layouts.
  check(setStereoBuses(*p, 1), "layout: main stereo only");
  if (buses > 1) {
    const bool fits = p->getBusCount(false) >= buses || p->canAddBus(false);
    info("layout: " + juce::String(buses) + " stereo buses",
         !fits ? "not accepted: the plugin has " + juce::String(p->getBusCount(false)) + " output bus(es)"
               : (setStereoBuses(*p, buses) ? "accepted" : "not accepted"));
    setStereoBuses(*p, 1);
  }

  // 4. Playing, with the organ when there is one.
  const bool hasOrgan = organ != juce::File();
  if (hasOrgan) {
    const bool loaded = loadOrgan(*p, organ);
    check(loaded, "organ through the state", loaded ? organ.getFileName() + " loaded"
                                                     : "not loaded in time (the state names no organ)");
  } else {
    info("organ", "none given: plays with no organ; --test-sound or --organ for a sound check");
  }
  playAndCheck(*p, seconds, "play", organ, testSound);

  // 4b. An offline bounce, as a DAW exports: non-realtime, blocks back to
  // back from the first one (#1466).
  {
    if (!prepare(*p, organ, testSound, true))
      check(false, "bounce, prepared", "the organ is not back after prepareToPlay");
    const auto r = play(*p, seconds);
    p->releaseResources();
    p->setNonRealtime(false);
    check(r.finite, "bounce, finite output", r.finite ? "no NaN or Inf" : "NaN or Inf in the output");
    const auto level = "peak " + juce::String(juce::Decibels::gainToDecibels(r.peak, -200.0f), 1) + " dBFS";
    if (testSound)
      check(r.peak > 1.0e-4f, "bounce, sound on the main bus", level);
    else
      info("bounce, sound on the main bus", level);
  }

  // 5. The state, into a fresh instance.
  juce::MemoryBlock saved;
  p->getStateInformation(saved);
  check(saved.getSize() > 0, "state saved", juce::String(saved.getSize()) + " bytes");
  p.reset();
  if (auto q = create("fresh instance")) {
    setStereoBuses(*q, 1);
    q->setStateInformation(saved.getData(), (int)saved.getSize());
    if (hasOrgan) {
      const bool back = waitForOrgan(*q, organ);
      check(back, "state restored", back ? "the organ is back" : "the organ did not come back");
    } else {
      pump(200);
      juce::MemoryBlock raw;
      check(rawState(*q, raw), "state restored", "the plugin's state reads back");
    }
    playAndCheck(*q, seconds, "play after restore", organ, testSound);
  }

  // 6. The parameters a DAW automates, with an organ that sounds.
  if (testSound)
    if (auto pp = create("parameters")) {
      setStereoBuses(*pp, 1);
      check(loadOrgan(*pp, organ), "parameters, organ");
      checkParameters(*pp, organ, create);
    }

  // 7. Unload and load again, twice.
  for (int round = 1; round <= 2; ++round) {
    const auto step = "reload " + juce::String(round);
    auto r = create(step);
    if (r == nullptr) continue;
    setStereoBuses(*r, 1);
    if (hasOrgan) check(loadOrgan(*r, organ), step + ", organ");
    if (!prepare(*r, organ, testSound)) check(false, step + ", prepared", "the organ is not back after prepareToPlay");
    const auto played = play(*r, 0.5);
    r->releaseResources();
    r.reset();
    pump(100);
    check(played.finite, step + ", unloaded", "no crash on unload");
  }

  std::printf("%s: %d failure(s)\n", failures == 0 ? "PASS" : "FAIL", failures);
  return failures == 0 ? 0 : 1;
}
