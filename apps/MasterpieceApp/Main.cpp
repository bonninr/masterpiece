// Masterpiece — standalone application.
//
// This is the product (see the standalone-first decision): the plugin wrappers
// are secondary. It owns the audio device and MIDI input and drives the same
// MasterpieceProcessor the plugin and the headless renderer use, so there is
// one engine and three front ends rather than three engines.
#include <iostream>

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <csignal>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "../../src/mp_audio/MasterpieceProcessor.h"
#include "../../src/mp_audio/DataFolder.h"
#include "../../src/mp_audio/MidiPorts.h"
#include "../../src/mp_audio/StartBuffer.h"
#include "../../src/mp_audio/SystemMemory.h"
#include "../../src/mp_ui/Ui.h"
#include "../../src/mp_ui/InstallWindow.h"
#include "../../src/mp_ui/PerformanceCheckWindow.h"
#include "../../src/mp_ui/OrganSettings.h"
#include "../../src/mp_ui/Settings.h"
#include "../../src/mp_ui/UpdateCheck.h"
#include "../../src/mp_ui/Wizard.h"
#include "JackMidi.h"
#include "UsableDevices.h"
#include "ProfileTraining.h"
#include "../../src/mp_ui/Mobile.h"
#include "../../src/mp_ui/Styles.h"
#include "../../src/mp_control/Registration.h"
#if MP_ENABLE_API
#include "../../src/mp_api/ApiServer.h"
#include "../../src/mp_api/OscTransport.h"
#include "../../src/mp_api/SysexTransport.h"
#endif

#if JUCE_WINDOWS
// user32, which JUCE links: the main window made the active one at start.
extern "C" __declspec(dllimport) int __stdcall SetForegroundWindow(void* hwnd);
#endif

namespace {
// True when the open device can actually produce sound. A saved setup can
// name hardware that is gone — or select a type with no output at all while
// still reporting success — and either way the organ would run silent with
// flat meters and no MIDI processed. Checked after every open, so a dead
// setup falls back to defaults rather than running mute.
bool audioOutputAlive(juce::AudioDeviceManager& dm) {
  auto* dev = dm.getCurrentAudioDevice();
  return dev != nullptr &&
         dev->getActiveOutputChannels().countNumberOfSetBits() > 0;
}
// Set from a signal handler: SIGTERM or SIGHUP, as a system shutdown, a
// logout or a service manager stopping the program sends them. Only a flag
// may be touched there; the message thread acts on it (QuitWatch).
volatile std::sig_atomic_t quitSignalled = 0;
#if JUCE_LINUX || JUCE_MAC
extern "C" void onQuitSignal(int) { quitSignalled = 1; }
#endif
} // namespace

// The version on a tagged release, "main 3fa91" or "dev 3fa91" on any
// other build: what the title, the log and --help call the program.
#ifndef MP_BUILD_LABEL
#define MP_BUILD_LABEL MP_VERSION
#endif

class MasterpieceApp : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Masterpiece"; }
  const juce::String getApplicationVersion() override { return MP_VERSION; }
  bool moreThanOneInstanceAllowed() override { return true; }

  // The first argument that names an organ definition or package that exists.
  static juce::File organFileIn(const juce::StringArray& args) {
    for (const auto& a : args) {
      const auto path = a.unquoted();
      if (path.startsWithChar('-')) continue;
      const auto f = juce::File::getCurrentWorkingDirectory().getChildFile(path);
      const auto ext = f.getFileExtension().toLowerCase();
      const auto name = f.getFileName().toLowerCase();
      if (f.existsAsFile() && (ext == ".organ_hauptwerk_xml" || ext == ".customorgan_hauptwerk_xml" ||
                               name.endsWith(".organ.hauptwerk.xml") ||
                               name.endsWith(".customorgan.hauptwerk.xml") ||
                               ext == ".organ" || ext == ".disposition" || ext == ".orgue" || ext == ".rar"))
        return f;
    }
    return {};
  }

  // macOS hands a file chosen in Finder's "Open With" to the running app this
  // way, and so does a second launch where only one instance runs.
  void anotherInstanceStarted(const juce::String& commandLine) override {
    const auto f = organFileIn(juce::StringArray::fromTokens(commandLine, true));
    if (f != juce::File() && win_ != nullptr) win_->editor().loadFromAfar(f);
  }

  void initialise(const juce::String& commandLine) override {
    // A shutdown or reboot ends the program with SIGTERM. Left to its default
    // the signal ends it at once, without shutdown(), and at the next start
    // that looked like a crash. Handled, it is an ordinary quit.
   #if JUCE_LINUX || JUCE_MAC
    struct sigaction quitAction {};
    quitAction.sa_handler = onQuitSignal;
    sigemptyset(&quitAction.sa_mask);
    sigaction(SIGTERM, &quitAction, nullptr);
    sigaction(SIGHUP, &quitAction, nullptr);
   #endif
    quitWatch_ = std::make_unique<QuitWatch>();
    proc_ = std::make_unique<mp::MasterpieceProcessor>();
    // Remember which organ is loaded until a clean exit, so a crash is not
    // repeated by reopening the organ it happened with.
    proc_->setCrashGuard(true);

    // Automation surface (docs/automation/gui-automation.md), read before
    // anything is built, because some of it decides how things are built:
    //   --odf <path>       load an organ at startup
    //   --draw-only        draw the stops, then hand over the console
    //   --gui-only         draw its console without reading any audio
    //   --virtual-midi [n] publish a MIDI input port of our own
    //   --log <path>       write the load phase timings to a file
    //
    // fromTokens(..., true) PRESERVES the quotes it split on, so every token
    // is unquoted here, the options as well as their values: a launcher or a
    // script that quotes every argument passes "--play-midi" with its quotes,
    // and that has to read as --play-midi. Organ paths almost always contain
    // spaces.
    const auto args = [&commandLine] {
      auto tokens = juce::StringArray::fromTokens(commandLine, true);
      for (auto& t : tokens) t = t.unquoted();
      return tokens;
    }();
    // Say which build this is and stop. The window title carries it too, but
    // a player on a forum needs something they can copy.
    // What every option above and below does, for a player at a terminal
    // (#90). Kept beside the parser it describes.
    if (args.contains("--help") || args.contains("-h") || args.contains("/?")) {
      std::cout <<
          "Masterpiece " MP_BUILD_LABEL " - pipe organ sample player\n"
          "\n"
          "Usage: Masterpiece [options] [organ file]\n"
          "\n"
          "  <organ file>             an organ definition (.Organ_Hauptwerk_xml, .organ,\n"
          "                           .disposition) or\n"
          "                           package (.rar, .orgue) to open; the same as --odf\n"
          "  --odf <file>             open this organ\n"
          "  --gui-only               draw its console without reading any audio\n"
          "  --console-page <n>       show this console page once the organ is up (from 1)\n"
          "  --fullscreen             start in full screen\n"
          "  --storage <format>       int16, int20, int24 or float32 samples in memory\n"
          "  --load-mono <on|off>     load samples as mono\n"
          "  --compress-samples <adaptive|medium|max|on|off>  hold samples compressed, lossless\n"
          "  --stream-releases <on|off>  stream release tails from disk\n"
          "  --preload-head <frames>  minimum head of every sample (0 = whole file)\n"
          "  --load-rate <Hz>         convert samples to this rate as they load\n"
          "  --cache <off|single|per-organ>  the sample cache\n"
          "  --log <file>             write the log to this file\n"
          "  --log-midi               log every MIDI message and what became of it\n"
          "  --log-releases           log every key release\n"
          "  --record-midi <file>     record everything played, saved on quit\n"
          "  --virtual-midi [name]    publish a MIDI input port of Masterpiece's own\n"
          "  --play-midi <file>       play a MIDI file through the organ once it is up\n"
          "  --record-audio <file>    record the output while --play-midi plays\n"
          "  --draw-stops <all|n|ids> draw these stops for --play-midi\n"
          "  --registration <name>    draw a registration chosen from the stop names\n"
          "  --preload-drawn          load only the ranks the drawn stops use\n"
          "  --draw-only              draw the stops, then hand over the console\n"
          "  --stay-open              stay open after --play-midi has played\n"
          "  --preload-ranks <ids>    load only these ranks (comma-separated ids)\n"
          "  --organ-root <dir>       the folder that holds the organ's\n"
          "                           OrganInstallationPackages\n"
          "  --log-touches            log every press and what took it\n"
          "  --version                print the version and quit\n"
          "  --train-profile          play a built-in exercise offline and quit\n"
          "                           (the training run of a profile-guided build)\n"
          "  -h, --help               print this and quit\n";
      std::cout.flush();
      juce::JUCEApplication::getInstance()->setApplicationReturnValue(0);
      quit();
      return;
    }
    if (args.contains("--version")) {
      std::cout << "Masterpiece " << MP_VERSION << std::endl;
      juce::JUCEApplication::getInstance()->setApplicationReturnValue(0);
      quit();
      return;
    }
    // The profile-guided build plays this exercise in the instrumented
    // program, which is the only way MSVC's profile reaches the program.
    if (args.contains("--train-profile")) {
      juce::JUCEApplication::getInstance()->setApplicationReturnValue(mp::app::trainProfile());
      quit();
      return;
    }

    const bool guiOnly = args.contains("--gui-only");
    // Report every MIDI message and what became of it. The one question a
    // player with a silent console cannot answer from outside.
    const bool logMidi = args.contains("--log-midi");
    // Describe every key release: which of the pipe's releases played, its
    // length, where it started and how it joined the attack. For a click or
    // a noise heard when keys let go.
    const bool logReleases = args.contains("--log-releases");
    // Record everything played, from start to quit, as a MIDI file:
    //   --record-midi performance.mid
    // For a fault that cannot be reproduced on demand: play until it happens,
    // quit, and the moment is in the last seconds of the file, which replays
    // it exactly.
    for (int i = 0; i + 1 < args.size(); ++i)
      if (args[i] == "--record-midi")
        recordMidiTo_ = juce::File::getCurrentWorkingDirectory().getChildFile(
            args[i + 1].unquoted());
    // Which console page to show once the organ is up, counting from 1. A set
    // that puts its jambs on their own pages needs this to be photographed,
    // and clicking the tab from a script is not reliable across display
    // scalings.
    int consolePage = 0;
    for (int i = 0; i + 1 < args.size(); ++i)
      if (args[i] == "--console-page") consolePage = args[i + 1].getIntValue();

    // Installed before anything is loaded, because the load is what it is
    // there to time. Nothing logs until this exists.
    for (int i = 0; i < args.size(); ++i)
      if (args[i] == "--log" && i + 1 < args.size()) {
        logger_ = std::make_unique<juce::FileLogger>(
            juce::File::getCurrentWorkingDirectory().getChildFile(
                args[i + 1].unquoted()),
            "Masterpiece load log");
        juce::Logger::setCurrentLogger(logger_.get());
      }
    // Without --log, a log anyway: when an organ will not open on someone
    // else's machine, this file is what they can send. This session's, and
    // the one before it, so a crash does not lose the run that crashed.
    if (logger_ == nullptr) {
      const auto dir = mp::dataFolder();
      dir.createDirectory();
      const auto current = dir.getChildFile("masterpiece.log");
      if (current.existsAsFile()) current.moveFileTo(dir.getChildFile("masterpiece.previous.log"));
      logger_ = std::make_unique<juce::FileLogger>(current, "Masterpiece " MP_BUILD_LABEL " log");
      juce::Logger::setCurrentLogger(logger_.get());
    }

    // --log-touches: every press written down with the component that took
    // it, for finding what a tap that does nothing landed on (#197).
    if (args.contains("--log-touches")) {
      touchLog_ = std::make_unique<TouchLog>();
      juce::Desktop::getInstance().addGlobalMouseListener(touchLog_.get());
    }
    heldFinger_ = std::make_unique<HeldFingerOpensLists>();
    juce::Desktop::getInstance().addGlobalMouseListener(heldFinger_.get());

    // Audio first: the device's real rate and block size are what the engine
    // must be prepared for, and asking for them before the organ loads means
    // the voice pool and DSP are sized once rather than twice.
    player_ = std::make_unique<juce::AudioProcessorPlayer>();
    devices_ = std::make_unique<UsableDeviceManager>();
    // The automatic setup tries drivers and buffer sizes on these.
    mp::ui::setAudioDevices(devices_.get());
    // The driver, rate and buffer a player chose are properties of the
    // machine, not of any organ, and re-choosing them every launch is the
    // kind of thing that makes a program feel unfinished. JUCE serialises
    // the lot; a saved state that no longer matches the hardware is ignored
    // and the defaults come back.
    std::unique_ptr<juce::XmlElement> saved(
        juce::XmlDocument::parse(audioSettingsFile()));
    // Whether the setup is the player's or one Masterpiece picked: only the
    // second gets the organ-worthy defaults below.
    bool pickedHere = saved == nullptr;
    auto audioError =
        devices_->initialise(0, 2, saved.get(), /*selectDefaultDeviceOnFailure*/ true);
    if (audioError.isNotEmpty() || !audioOutputAlive(*devices_)) {
      // Not merely a failed open: a setup that opens with no live output is
      // the same silence. Fall back to factory defaults, which is what a
      // fresh install gets and what the user expects on relaunch.
      if (audioError.isNotEmpty())
        juce::Logger::writeToLog("audio device: " + audioError);
      else
        juce::Logger::writeToLog("audio device: saved setup has no live output,"
                                 " falling back to defaults");
      devices_->closeAudioDevice();
      audioError = devices_->initialise(0, 2, nullptr, true);
      pickedHere = true;
      if (audioError.isNotEmpty())
        juce::Logger::writeToLog("audio device: " + audioError);
    }
    // A device can open at a rate no organ survives: some default to 8 kHz
    // (a virtual "Steam Streaming" output did), where nothing above 4 kHz can
    // sound and every top octave comes out wrong (#90). Nobody chooses that
    // for an organ, so a rate below 44.1 kHz moves to 48 kHz, or 44.1 kHz,
    // whatever was saved. And a setup Masterpiece picked itself -- a first
    // start, or the defaults after a saved one failed -- gets about 20 ms of
    // buffer: the smallest size the device offers at 20 ms or more, 1024
    // frames at 48 kHz. Not every player has a professional interface, and a
    // first start that stutters is worse than one a little late; the player
    // lowers it in the audio settings.
    if (auto* dev = devices_->getCurrentAudioDevice()) {
      auto setup = devices_->getAudioDeviceSetup();
      bool change = false;
      if (dev->getCurrentSampleRate() < 44100.0) {
        const auto rates = dev->getAvailableSampleRates();
        const double better = rates.contains(48000.0) ? 48000.0 : rates.contains(44100.0) ? 44100.0 : 0.0;
        if (better > 0.0) {
          juce::Logger::writeToLog("audio device: " + juce::String(dev->getCurrentSampleRate(), 0) +
                                   " Hz is too low for an organ; using " + juce::String(better, 0) + " Hz");
          setup.sampleRate = better;
          change = pickedHere = true;
        }
      }
      if (pickedHere) {
        const double rate = setup.sampleRate > 0.0 ? setup.sampleRate : dev->getCurrentSampleRate();
        const int best = mp::safeStartBuffer(dev->getAvailableBufferSizes(), rate);
        if (best > 0 && best != dev->getCurrentBufferSizeSamples()) {
          setup.bufferSize = best;
          change = true;
        }
      }
      if (change) devices_->setAudioDeviceSetup(setup, true);
    }
    if (auto* dev = devices_->getCurrentAudioDevice())
      juce::Logger::writeToLog(
          "audio device: " + dev->getName() + ", " +
          juce::String(dev->getCurrentSampleRate(), 0) + " Hz, " +
          juce::String(dev->getCurrentBufferSizeSamples()) + " samples");

    player_->setProcessor(proc_.get());
    devices_->addAudioCallback(player_.get());
    // The mixer's pairs on device channels of their own, as many as the
    // device has: opened now, again when the mixer asks for more, and when
    // the player picks another device.
    proc_->onOutputChannelsWanted = [this] {
      juce::MessageManager::callAsync([this] { applyOutputChannels(); });
    };
    deviceWatch_.changed = [this] {
      juce::MessageManager::callAsync([this] { applyOutputChannels(); });
      deviceSave_.startTimer(2000);
    };
    deviceSave_.save = [this] { writeAudioState(); };
    devices_->addChangeListener(&deviceWatch_);
    applyOutputChannels();

    // Every MIDI input, enabled by default: an organist plugging in a console
    // expects it to play, not to hunt through a settings dialog first.
    //
    // Each device gets its OWN callback rather than all of them feeding the
    // player's merged buffer, because the merged buffer has no device in it —
    // and a rig with two manuals plugged in sends the same note on the same
    // channel from both. Telling them apart is the whole point of "this
    // keyboard plays the Great and that one plays the Swell".
    // Every one except those the player switched off (#230): a console
    // plugged in for the first time plays at once.
    proc_->readMidiInputSwitches();
    for (const auto& in : juce::MidiInput::getAvailableDevices()) routeMidiInput(in);
    midiRetry_ = std::make_unique<MidiRetry>(*devices_, *proc_);
    // A device that appears later -- plugged in, or on Android listed only
    // once the player allows it -- gets its route as it appears. Without one
    // it was opened and its notes went nowhere (#474).
    midiRetry_->routeNew = [this](const juce::MidiDeviceInfo& in) { routeMidiInput(in); };
    midiRetry_->closeGone = [this](const juce::Array<juce::MidiDeviceInfo>& inputs) { closeGoneInputs(inputs); };
    // And JACK's MIDI, which the inputs above do not include (#198).
    jackMidi_ = JackMidiInput::open(*proc_);

    // A port of our own, so anything that can send MIDI can play this organ
    // without a console plugged in. macOS and Linux let a process publish one;
    // Windows has no such API, and needs a helper such as loopMIDI, whose port
    // the loop above picks up like any other device.
#if JUCE_MAC || JUCE_LINUX
    for (int i = 0; i < args.size(); ++i)
      if (args[i] == "--virtual-midi") {
        const auto name = (i + 1 < args.size() && !args[i + 1].startsWith("--"))
                              ? args[i + 1].unquoted()
                              : juce::String("Masterpiece");
        virtualRoute_ = std::make_unique<DeviceRoute>(
            *this, proc_->registerOwnMidiInput(name));
        virtualInput_ = juce::MidiInput::createNewDevice(name, virtualRoute_.get());
        if (virtualInput_ != nullptr) {
          virtualInput_->start();
          juce::Logger::writeToLog("virtual MIDI input: " + name);
        } else {
          juce::Logger::writeToLog("could not create a virtual MIDI input");
        }
      }
#endif

    // The top bar's labels are translated as the window is made, so the
    // language comes first.
    proc_->applyChosenLanguage();
    juce::Desktop::getInstance().setGlobalScaleFactor(static_cast<float>(proc_->textSizeSetting()) / 100.0f);
    // The chosen styles and font on every window (#1751).
    mp::ui::applyStyle(mp::ui::StyleParts::fromString(proc_->styleSetting()), proc_->textFontSetting());
    mp::ui::keepFileDialogsWithProgram();
    mp::ui::restoreLinkedDocuments();
    win_ = std::make_unique<DocWindow>(*proc_, *devices_);
    win_->setVisible(true);
    // Shown in front of the other programs, with the keyboard focus (#1030):
    // on Windows a window made visible stays behind whatever was active, and
    // bringing it to the top does not make it the active one.
    win_->toFront(true);
#if JUCE_WINDOWS
    if (void* hwnd = win_->getWindowHandle()) SetForegroundWindow(hwnd);
#endif
    // A phone or tablet plays full screen, with the system's bars hidden
    // until a swipe from the edge brings them back. Not on iOS: kiosk mode
    // sizes the window to JUCE's display, which stays upright on a turned
    // iPad, and there the window follows the scene instead (DocWindow).
   #if !JUCE_IOS
    if (mp::ui::kMobile) juce::Desktop::getInstance().setKioskModeComponent(win_.get(), false);
   #endif

    juce::File odf;
    for (int i = 0; i < args.size(); ++i)
      if (args[i] == "--odf" && i + 1 < args.size()) {
        // fromTokens(..., true) PRESERVES the quotes it split on, so a path
        // with spaces arrives as "C:\...xml" including the quote characters
        // and resolves to nothing. Organ paths almost always contain spaces.
        const auto path = args[++i].unquoted();
        odf = juce::File::getCurrentWorkingDirectory().getChildFile(path);
      }
    // An organ file on its own, as "Open with Masterpiece" passes it (#90).
    if (odf == juce::File())
      odf = organFileIn(args);

    // Nothing named on the command line: pick up where the player left off.
    // loadGlobalDefaults is what knows which organ that was, and it answers
    // with nothing if the file has since moved or the drive is unplugged.
    // Read the global file first in any case: it is also what says whether
    // the last session ended cleanly.
    proc_->loadGlobalDefaults();
    proc_->readConsoleMidi();
    // The master volume the player chose to start at (D#1774); an organ
    // reopened below with a volume of its own loads at that.
    proc_->applyStartVolume();
    // The console's output, as the player left it: its lamps and displays
    // follow the organ from the start.
    if (const auto outs = proc_->midiOutputNames(); !outs.isEmpty() && !proc_->openMidiOutputs(outs))
      juce::Logger::writeToLog("midi: an output of " + outs.joinIntoString(", ") +
                               " is not connected; it opens once it is");
    // Whether a newer version is out, once a day, ten seconds in: after the
    // window and well clear of an organ's load. Not for a scripted run.
    if (!args.contains("--play-midi") && !args.contains("--gui-only") && !args.contains("--draw-only") &&
        juce::SystemStats::getEnvironmentVariable("MASTERPIECE_UPDATE_CHECK", "1") != "0")
      juce::Timer::callAfterDelay(10000, [this] {
        if (proc_ == nullptr) return;
        mp::ui::checkForUpdate(*proc_, MP_VERSION, [this](const juce::String& latest) {
          if (win_ != nullptr) win_->editor().showUpdateNotice(latest);
        });
      });
#if MP_ENABLE_API
    // The control API and the web console, when the player turned them on.
    api_ = std::make_unique<mp::api::ApiServer>(*proc_);
    proc_->remoteStatus = [this]() -> juce::String {
      if (api_ == nullptr) return {};
      if (!api_->running())
        return remoteError_.isNotEmpty() ? TRANS("Not running: %1").replace("%1", remoteError_) : TRANS("Off");
      juce::String status =
          proc_->remoteSettings().thisComputerOnly
              ? TRANS("Running. Open on this computer:") + "\nhttp://127.0.0.1:" + juce::String(api_->port()) + "/"
              : TRANS("Running. Open on this network:") + "\nhttp://" +
                    mp::api::ApiServer::addresses(api_->port()).joinIntoString("/\nhttp://") + "/";
      if (oscError_.isNotEmpty()) status << "\nOSC: " << oscError_;
      return status;
    };
    proc_->onRemoteSettingsChanged = [this] { applyRemoteSettings(); };
    // The quit and power-off commands: the program closes as by its own menu,
    // which saves everything, and the computer is told to shut down a few
    // seconds later, once it has.
    proc_->onPowerRequest = [this](bool powerOff) {
      juce::Logger::writeToLog(powerOff ? "control API: shutting the computer down" : "control API: quitting");
      if (powerOff) {
#if JUCE_WINDOWS
        const auto shutdownExe =
            juce::File::getSpecialLocation(juce::File::windowsSystemDirectory).getChildFile("shutdown.exe");
        if (!juce::ChildProcess().start(juce::StringArray{shutdownExe.getFullPathName(), "/s", "/t", "10"}, 0))
          juce::Logger::writeToLog("control API: " + shutdownExe.getFullPathName() + " could not be started");
#elif JUCE_MAC
        juce::ChildProcess().start(juce::StringArray{
            "/bin/sh", "-c", "(sleep 5; osascript -e 'tell application \"System Events\" to shut down') &"});
#elif JUCE_LINUX
        juce::ChildProcess().start(
            juce::StringArray{"/bin/sh", "-c", "(sleep 5; systemctl poweroff) >/dev/null 2>&1 &"});
#endif
      }
      quit();  // asked from afar: no favourites question on the screen
    };
    // A favourite organ chosen in the web console (#1097), opened once the
    // request has been answered: the load holds the message thread a while.
    proc_->onLoadOrganRequest = [this](const juce::File& organ) {
      juce::Logger::writeToLog("control API: opening " + organ.getFileName());
      juce::MessageManager::callAsync([this, organ] {
        if (proc_ != nullptr && win_ != nullptr) win_->editor().loadFromAfar(organ);
      });
    };
    applyRemoteSettings();
#endif
    const juce::File crashed = proc_->crashedOrgan();
    proc_->forgetCrash();
    if (odf == juce::File() && proc_->reopenLastOrgan()) {
      odf = proc_->lastOrgan();
     #if JUCE_IOS
      // A lent package may come back under another path at this start.
      odf = mp::ui::heldLocation(odf);
     #endif
      // Reopened after an unclean end too. That is usually a power cut or a
      // killed process, and a console with no screen has nobody to open the
      // organ by hand. The program is started once per login, so an organ
      // that did crash it is not reopened in a loop.
    }

    // Play MIDI through the organ as soon as it is up, with the stops drawn.
    // Together these turn "show me this organ playing" into one command --
    // what makes it repeatable across a shelf of them, and what lets the
    // console be filmed while it plays.
    //
    // A RECITAL rather than a single piece: every one of these switches may
    // be given more than once, and each --play-midi begins a new take that
    // the --draw-stops and --record-audio around it belong to.
    //
    //   --draw-stops 1,2,11 --play-midi toccata.mid --record-audio t.wav
    //   --draw-stops 4,9    --play-midi chorale.mid --record-audio c.wav
    //
    // This exists because loading is the expensive part. A large set takes
    // fifteen minutes off this disk, and recording three pieces used to mean
    // paying that three times over for the same organ.
    struct Take {
      juce::File midi;
      juce::File audio;
      juce::Array<int> stopIds;   // explicit ids
      juce::String registration;  // or a recipe read off the stop names
      int firstN = 0;             // or the first N stops
      bool all = false;           // or everything
      bool wants() const {
        return midi != juce::File() || audio != juce::File() || all ||
               firstN > 0 || registration.isNotEmpty() || !stopIds.isEmpty();
      }
    };
    std::vector<Take> takes(1);
    // Draw the stops and hand the console over, rather than treating the
    // request as a recital. --draw-stops exists to set up a take: it draws,
    // plays, and quits, which is right for rendering and wrong for a player
    // who only wanted a few stops out without waiting for the whole organ to
    // preload. Asked for interactively it looks exactly like a crash, and was
    // reported as one. --draw-only says what it does and keeps the window.
    const bool drawOnly = args.contains("--draw-only");
    bool stayOpen = args.contains("--stay-open") || drawOnly;

    auto cwdFile = [](const juce::String& s) {
      return juce::File::getCurrentWorkingDirectory().getChildFile(s.unquoted());
    };

    for (int i = 0; i < args.size(); ++i) {
      if (args[i] == "--play-midi" && i + 1 < args.size()) {
        // A second piece starts a new take rather than replacing the first.
        if (takes.back().midi != juce::File()) takes.emplace_back();
        takes.back().midi = cwdFile(args[++i]);
      } else if (args[i] == "--record-audio" && i + 1 < args.size()) {
        takes.back().audio = cwdFile(args[++i]);
      } else if (args[i] == "--draw-stops" && i + 1 < args.size()) {
        const auto v = args[++i].unquoted();
        // "all", a count, or the stops themselves by id. The last is how a
        // registration chosen by ear gets played: --registration is a guess
        // from the stop names, and a named list is the answer.
        //
        // Applied to the NEXT take when the current one already has its
        // music, so the switches may be written either side of --play-midi.
        Take& t = (takes.back().midi != juce::File()) ? takes.emplace_back()
                                                      : takes.back();
        if (v == "all") {
          t.all = true;
        } else if (v.containsChar(',')) {
          for (const auto& tok : juce::StringArray::fromTokens(v, ",", ""))
            if (tok.trim().isNotEmpty()) t.stopIds.add(tok.trim().getIntValue());
        } else {
          t.firstN = v.getIntValue();
        }
      }
      // Register by ear rather than by index. "--draw-stops 4" means the
      // first four stops in the list, and stop lists are ordered by division
      // -- so on most organs that is four pedal stops and silent manuals.
      // --registration reads the stop NAMES and picks a combination that
      // means something, on an organ nobody has written a preset for.
      else if (args[i] == "--registration" && i + 1 < args.size()) {
        Take& t = (takes.back().midi != juce::File()) ? takes.emplace_back()
                                                      : takes.back();
        t.registration = args[++i].unquoted().toLowerCase();
      }
    }
    while (takes.size() > 1 && !takes.back().wants()) takes.pop_back();

    if (takes.front().wants()) {
      // A script plays this organ, and nobody is there to press Keep changes:
      // an organ opened for the first time would otherwise wait in Organ
      // settings with its samples unloaded, and the piece play in silence.
      win_->editor().onBeforeFirstLoad = nullptr;
      win_->onLoaded = [this, takes, stayOpen, drawOnly, begun = false]() mutable {
        // For the organ this start opens: one opened later, or this one read
        // again after a setting, is the player's own.
        if (std::exchange(begun, true)) return;
        // Held by the chain of callbacks below rather than by the lambda, so
        // that each take can hand the next one on without copying the list.
        auto list = std::make_shared<std::vector<Take>>(takes);
        auto playFrom = std::make_shared<std::function<void(size_t)>>();

        *playFrom = [this, list, playFrom, stayOpen, drawOnly](size_t index) {
          if (index >= list->size()) {
            // Deliberately still running unless told otherwise. Closing would
            // throw away a sample set that cost a quarter of an hour to read,
            // and the usual reason to script this is to record more than one
            // thing on the same organ.
            juce::Logger::writeToLog("recital finished");
            if (!stayOpen) juce::JUCEApplicationBase::quit();
            return;
          }
          const Take& t = (*list)[index];

          // Let go of anything the previous piece left holding. A file that
          // ends on a held chord leaves those pipes speaking, and an organ has
          // no decay to cover it: the note sounds through the gap and into the
          // next take.
          proc_->releaseAllKeys();

          // Each take registers from scratch: leaving the previous one drawn
          // would make take two the sum of both, which is the sort of thing
          // nobody notices until the recording is listened to.
          for (const auto& e : proc_->stopList())
            proc_->setStopEngaged(e.stopId, false);

          juce::String drawn;
          auto note = [&drawn, this](mp::Id id) {
            const auto it = proc_->organModel().stops.find(id);
            if (it != proc_->organModel().stops.end())
              drawn += (drawn.isEmpty() ? "" : ", ") + juce::String(it->second.name);
          };
          if (!t.stopIds.isEmpty()) {
            for (int id : t.stopIds) {
              if (proc_->organModel().stops.count(id) == 0) {
                juce::Logger::writeToLog("no stop " + juce::String(id) +
                                         " on this organ");
                continue;
              }
              proc_->setStopEngaged(id, true);
              note(id);
            }
          } else if (t.registration.isNotEmpty()) {
            const auto style =
                mp::registrationFromName(t.registration.toStdString());
            for (mp::Id id : mp::chooseRegistration(proc_->organModel(), style)) {
              proc_->setStopEngaged(id, true);
              note(id);
            }
          } else if (t.all) {
            proc_->engageAllStops();
            drawn = "everything";
          } else if (t.firstN > 0) {
            int n = 0;
            for (const auto& e : proc_->stopList()) {
              if (n++ >= t.firstN) break;
              proc_->setStopEngaged(e.stopId, true);
              note(e.stopId);
            }
          }
          juce::Logger::writeToLog("take " + juce::String((int)index + 1) + "/" +
                                   juce::String((int)list->size()) +
                                   " drawn: " + drawn);

          // Stop here under --draw-only: no piece to play, nothing to advance
          // to, and above all no quit. The organ is loaded and the stops are
          // out; the console belongs to whoever is sitting at it.
          if (drawOnly) {
            juce::Logger::writeToLog("draw-only: console ready, stops drawn");
            return;
          }

          if (!t.midi.existsAsFile()) {
            if (t.midi != juce::File())
              juce::Logger::writeToLog("no such MIDI: " + t.midi.getFullPathName());
            (*playFrom)(index + 1);
            return;
          }
          if (!proc_->loadTake(t.midi)) {
            juce::Logger::writeToLog("could not read MIDI: " +
                                     t.midi.getFullPathName());
            (*playFrom)(index + 1);
            return;
          }

          // A beat of silence first: a file that starts the instant the
          // console appears is cut off at the head by every recorder. The
          // same beat also lets the previous take's release tails die away
          // rather than bleeding into the next one.
          juce::Timer::callAfterDelay(1500, [this, list, playFrom, index] {
            const Take& take = (*list)[index];
            // Capture from inside the program rather than off the sound card.
            // What the engine produced is what gets written -- no loopback
            // device to find, no other application's sounds, and nothing lost
            // if the machine stutters. Started in the SAME callback as
            // playback, so the file begins where the music does.
            if (take.audio != juce::File()) {
              take.audio.getParentDirectory().createDirectory();
              if (!proc_->audioRecorder().start(take.audio,
                                                proc_->getSampleRate(), 2))
                juce::Logger::writeToLog("could not record to " +
                                         take.audio.getFullPathName());
            }
            // Wall-clock, to the millisecond, at the instant the music
            // starts. A screen recording of a whole recital is one long file,
            // and this is what lets it be cut back into takes afterwards
            // without lining anything up by eye.
            juce::Logger::writeToLog(
                "take " + juce::String((int)index + 1) + " starts at " +
                juce::String(juce::Time::getCurrentTime().toMilliseconds()));
            proc_->editRecorder([](mp::MidiRecorder& r) { r.startPlayback(); });

            // Poll for the end of the piece. The recorder reports whether it
            // is playing but announces nothing when it stops, and a poll at
            // this rate costs nothing next to rendering the organ.
            struct Watch : public juce::Timer {
              MasterpieceApp* app;
              std::shared_ptr<std::vector<Take>> list;
              std::shared_ptr<std::function<void(size_t)>> playFrom;
              size_t index;
              void timerCallback() override {
                if (app->proc_->recorder().isPlaying()) return;
                stopTimer();
                app->proc_->audioRecorder().stop();
                auto next = playFrom;
                const size_t i = index;
                // Deleted from outside its own callback.
                juce::MessageManager::callAsync([next, i] { (*next)(i + 1); });
                delete this;
              }
            };
            auto* w = new Watch{};
            w->app = this;
            w->list = list;
            w->playFrom = playFrom;
            w->index = index;
            w->startTimer(250);
          });
        };
        (*playFrom)(0);
      };
    }

    // Memory knobs, so a study of what an organ costs to hold can be driven
    // from a script rather than from the settings page. All three apply to
    // the NEXT load, which is why they are read before loadOrgan below.
    //
    //   --storage int24|int20|int16    what a resident frame costs
    //   --program-couplers on    the couplers between the manuals at 16', 8' and 4'
    //   --load-mono on           fold a stereo set to one channel
    //   --load-rate 48000        convert as it loads (0 = as recorded)
    //   --cache single|off       keep the decoded samples for the next load
    //   --stream-releases on     hold only the head of each release tail
    //   --preload-head <frames>  minimum head of every sample (0 = whole file)
    for (int i = 0; i < args.size(); ++i) {
      if (args[i] == "--storage" && i + 1 < args.size()) {
        const auto v = args[++i].unquoted().trim().toLowerCase();
        if (v == "int24") {
          proc_->setSampleStorage(mp::SampleStorage::Int24);
        } else if (v == "int20") {
          proc_->setSampleStorage(mp::SampleStorage::Int20);
        } else if (v == "int16") {
          proc_->setSampleStorage(mp::SampleStorage::Int16);
        } else if (v == "float32") {
          proc_->setSampleStorage(mp::SampleStorage::Float32);
        } else {
          juce::Logger::writeToLog(
              "--storage: expected int24, int20, int16 or float32, got " + v);
        }
        proc_->overrideSetting("storage");
      } else if (args[i] == "--program-couplers" && i + 1 < args.size()) {
        const auto v = args[++i].unquoted().trim().toLowerCase();
        proc_->setProgramCouplers(v == "on" || v == "1" || v == "true" || v == "yes");
        proc_->overrideSetting("programcouplers");
      } else if (args[i] == "--load-mono" && i + 1 < args.size()) {
        const auto v = args[++i].unquoted().trim().toLowerCase();
        proc_->setLoadMono(v == "on" || v == "1" || v == "true" || v == "yes");
        proc_->overrideSetting("mono");
      } else if (args[i] == "--compress-samples" && i + 1 < args.size()) {
        const auto v = args[++i].unquoted().trim().toLowerCase();
        // The presets by name, Adaptive by the name of the one before it too;
        // the codec's own levels by theirs.
        mp::SplitRiceLevel level = mp::presetLevel(mp::CompressPreset::Maximum);
        const bool adaptive = v == "adaptive" || v == "light";
        const bool preset = adaptive || v == "medium" || v == "max" || v == "maximum";
        if (preset)
          level = mp::presetLevel(adaptive        ? mp::CompressPreset::Adaptive
                                  : v == "medium" ? mp::CompressPreset::Medium
                                                  : mp::CompressPreset::Maximum);
        const bool named = preset || mp::splitRiceLevelFromName(v.toRawUTF8(), level);
        const bool numbered = v.containsOnly("01234568") && v.getIntValue() >= 1;
        if (numbered) level = mp::levelFromCompressSetting(v.getIntValue());
        proc_->setCodeSamples(named || numbered || v == "on" || v == "true" || v == "yes");
        proc_->setCodeLevel(level);
        proc_->overrideSetting("compress");
      } else if (args[i] == "--cache" && i + 1 < args.size()) {
        const auto v = args[++i].unquoted().trim().toLowerCase();
        proc_->overrideCacheMode(v == "off"        ? mp::SampleLibrary::CacheMode::Off
                                 : v == "per-organ" ? mp::SampleLibrary::CacheMode::PerOrgan
                                                    : mp::SampleLibrary::CacheMode::Single);
      } else if (args[i] == "--load-rate" && i + 1 < args.size()) {
        proc_->setLoadSampleRate(args[++i].unquoted().getDoubleValue());
        proc_->overrideSetting("rate");
      } else if (args[i] == "--stream-releases" && i + 1 < args.size()) {
        const auto v = args[++i].unquoted().trim().toLowerCase();
        proc_->setStreamReleases(v == "on" || v == "1" || v == "true" || v == "yes");
        proc_->overrideSetting("stream");
      } else if (args[i] == "--preload-head" && i + 1 < args.size()) {
        proc_->setPreloadHeadFrames((int64_t)args[++i].unquoted().getLargeIntValue());
        proc_->overrideSetting("preload");
      }
    }
    juce::Logger::writeToLog(
        juce::String("memory config: storage=") +
        (proc_->sampleStorage() == mp::SampleStorage::Int16   ? "int16"
         : proc_->sampleStorage() == mp::SampleStorage::Int20 ? "int20"
         : proc_->sampleStorage() == mp::SampleStorage::Int24 ? "int24"
                                                              : "float32") +
        ", mono=" + (proc_->loadMono() ? "on" : "off") +
        ", compressed=" + (!proc_->codeSamples() ? "off" : mp::splitRiceLevelName(proc_->codeLevel())) +
        ", rate=" + (proc_->loadSampleRate() > 0.0
                         ? juce::String(proc_->loadSampleRate(), 0)
                         : juce::String("as recorded")) +
        ", streamReleases=" + (proc_->streamReleases() ? "on" : "off") +
        ", preloadHead=" + juce::String(proc_->preloadHeadFrames()) + " frames");
    // The share of memory the system allows this program, where it sets one (iOS).
    if (const int64_t ceiling = mp::processMemoryCeilingBytes(); ceiling > 0)
      juce::Logger::writeToLog("memory: the system allows this program " +
                               juce::String(ceiling / (1024 * 1024)) + " MB; loads stop at " +
                               juce::String(proc_->memoryLimitBytes() / (1024 * 1024)) + " MB");

    // --preload-drawn reads only the ranks the recital will actually draw.
    // On a large set that is the difference between a minute and a few
    // seconds, which is the whole cost of trying a registration. Everything
    // NOT in the list is silent afterwards, so it is opt-in and says so in
    // the log.
    if (args.contains("--preload-drawn")) {
      std::vector<mp::Id> wanted;
      for (const auto& t : takes)
        for (int id : t.stopIds) wanted.push_back(id);
      if (wanted.empty())
        juce::Logger::writeToLog(
            "--preload-drawn ignored: no --draw-stops id list to narrow to");
      else
        proc_->setPreloadStops(std::move(wanted));
    }

    // --organ-root <dir>: where this organ's OrganInstallationPackages is,
    // for a layout the definition's own path cannot reveal.
    {
      const int at = args.indexOf("--organ-root");
      if (at >= 0 && at + 1 < args.size())
        proc_->setOrganRootOverride(juce::File(args[at + 1]));
    }

    // --preload-ranks 2,4,14: load exactly these ranks. For organs whose
    // stops reach their pipes through pallets, where the drawn stops name no
    // ranks and --preload-drawn cannot narrow the load.
    {
      const int at = args.indexOf("--preload-ranks");
      if (at >= 0 && at + 1 < args.size()) {
        std::vector<mp::Id> ranks;
        for (const auto& s : juce::StringArray::fromTokens(args[at + 1], ",", ""))
          if (s.getIntValue() > 0) ranks.push_back(s.getIntValue());
        proc_->setPreloadRanks(std::move(ranks));
      }
    }

    if (consolePage > 0) {
      auto* win = win_.get();
      // Chained rather than assigned: a take list may already have claimed
      // this hook, and choosing a page must not cancel the performance.
      auto previous = std::move(win->onLoaded);
      win->onLoaded = [win, consolePage, previous, shown = false]() mutable {
        if (!std::exchange(shown, true)) win->editor().showConsolePage(consolePage);
        if (previous) previous();
      };
    }

    if (recordMidiTo_ != juce::File()) {
      proc_->editRecorder([](mp::MidiRecorder& r) { r.startRecording(); });
      juce::Logger::writeToLog("midi: recording to " + recordMidiTo_.getFullPathName() +
                               ", saved on quit");
    }

    if (logReleases) proc_->setReleaseLogging(true);

    if (logMidi) {
      proc_->setMidiLogging(true);
      juce::Logger::writeToLog(
          "midi: logging on. Every message and its outcome follows.");
      for (const auto& in : juce::MidiInput::getAvailableDevices())
        juce::Logger::writeToLog("midi: input device present: " + in.name);
      // The manual selector is built from this list, keyed by channel. Two
      // keyboards answering to the same channel collide in that menu, so the
      // list is worth seeing outright. Chained onto the load hook rather than
      // assigned, so it cannot cancel a performance that claimed it first.
      auto* win = win_.get();
      auto previous = std::move(win->onLoaded);
      win->onLoaded = [this, win, previous] {
        juce::Logger::writeToLog("midi: playable keyboards (id, channel, name):");
        for (mp::Id kb : proc_->playableKeyboards())
          juce::Logger::writeToLog(
              "midi:   keyboard " + juce::String(static_cast<int>(kb)) +
              " -> channel " + juce::String(proc_->channelForKeyboard(kb)) +
              "  code(model)=" +
              juce::String(proc_->organModel().keyboards.count(kb)
                               ? proc_->organModel().keyboards.at(kb).assignmentCode
                               : -1) +
              "  code(resolved)=" + juce::String(proc_->assignmentCodeOf(kb)) +
              "  \"" + juce::String(proc_->keyboardName(kb)) + "\"");
        (void)win;
        if (previous) previous();
      };
    }

    if (odf != juce::File()) win_->editor().loadOrgan(odf, guiOnly);

    // Full screen from the start (#1683): the setting, or --fullscreen for
    // this session alone. Asked once the window is on screen, where a Linux
    // window manager takes the request.
    if (!mp::ui::kMobile && (args.contains("--fullscreen") || proc_->startFullScreen()))
      juce::Timer::callAfterDelay(300, [this] {
        if (win_ != nullptr) win_->editor().setFullScreen(true);
      });

    // An unclean end is written to the log. Nothing waits for a click: on a
    // console that starts by itself there is nobody to give one.
    if (crashed != juce::File())
      juce::Logger::writeToLog("start: the last session did not end cleanly while " +
                               crashed.getFileName() + " was loaded" +
                               (odf == crashed ? "; reopened" : ""));

    // A fresh installation has no audio device chosen, no MIDI input enabled
    // and no organ. Offering the three in order beats three separate ways of
    // discovering that nothing happens when you press a key.
    //
    // Not in --gui-only: that mode exists for screenshots and smoke tests,
    // and a modal dialog over the console would defeat both.
    if (!guiOnly && mp::ui::WizardPanel::isFirstRun(*proc_))
      win_->showWizard(*proc_);
    // An installation from before a MIDI device played only what is set for
    // it (#942): its console has played no manual since. Its channels are
    // asked for once, filled in as the organs numbered them up to 0.9.
    else if (!guiOnly && mp::ui::WizardPanel::needsKeyboardStep(*proc_)) {
      proc_->setConsoleAsked();
      win_->showWizard(*proc_, true);
    }
    // No organ to open: straight to Open, its search box taking the keys
    // (#1271). Only with something to choose from: with no favourite and no
    // installed organ the Open window is a file dialog, which is not a thing
    // to put up unasked.
    else if (!guiOnly && !mp::ui::kMobile && odf == juce::File() &&
             (!proc_->favourites().organs.used().empty() || !proc_->installedOrgans().isEmpty()))
      juce::MessageManager::callAsync([this] {
        if (win_ != nullptr && proc_ != nullptr && proc_->loadedOrganFile() == juce::File())
          win_->editor().showOpenMenu();
      });
  }

  // Beside the player's own data, with the organ settings and the MIDI maps.
  // Where the main window was, and whether maximised, as JUCE writes it.
  static juce::File windowStateFile() {
    return mp::dataFolder()
        .getChildFile("window.txt");
  }

  static juce::File audioSettingsFile() {
    return mp::dataFolder()
        .getChildFile("audio.xml");
  }

#if MP_ENABLE_API
  void applyRemoteSettings() {
    if (api_ == nullptr || proc_ == nullptr) return;
    const auto& r = proc_->remoteSettings();
    mp::api::ServerSettings s;
    s.enabled = r.enabled;
    s.port = r.port;
    s.allowChanges = r.allowChanges;
    s.token = r.token;
    s.loopbackOnly = r.thisComputerOnly;
    remoteError_.clear();
    if (!api_->apply(s, remoteError_)) juce::Logger::writeToLog("control API: " + remoteError_);

    // SysEx: the MIDI inputs hand this protocol's messages over while it is
    // on, and replies join the console's output.
    sysexOn_ = false;
    if (r.sysex) {
      if (sysex_ == nullptr)
        sysex_ = std::make_unique<mp::api::SysexTransport>(*proc_, [this](const juce::MidiMessage& m) {
          if (proc_ != nullptr)
            proc_->sendSysexOut(std::vector<uint8_t>(m.getRawData(), m.getRawData() + m.getRawDataSize()));
        });
      sysex_->setUnit(r.sysexUnit);
      sysexOn_ = true;
    } else {
      sysex_.reset();
    }

    oscError_.clear();
    if (r.osc) {
      if (osc_ == nullptr) osc_ = std::make_unique<mp::api::OscTransport>(*proc_);
      osc_->setAllowChanges(r.allowChanges);
      if ((osc_->port() != r.oscPort || oscLocal_ != r.thisComputerOnly) &&
          !osc_->start(r.oscPort, oscError_, r.thisComputerOnly)) {
        juce::Logger::writeToLog("control API, OSC: " + oscError_);
        osc_.reset();
      }
      oscLocal_ = r.thisComputerOnly;
    } else {
      osc_.reset();
    }
  }
#endif

  void shutdown() override {
    // Quitting in the middle of a load: its threads read the processor and
    // the editor's callbacks to the end, so it stops before either goes. A
    // load that does not stop leaves the processor alive; the program is
    // ending in any case.
    if (proc_ && !proc_->stopLoad(15000)) loadStillRunning_ = true;
    // The organ unloads with the program: its message, while the MIDI output
    // is still open.
    if (proc_ && !loadStillRunning_) proc_->sendUnloadMessage();
    // The console's displays go blank last: they keep their text otherwise.
    if (proc_) proc_->clearLcdPanels();
#if MP_ENABLE_API
    // First: its requests are carried out on the message thread, against the
    // processor, and neither may be gone under it.
    if (proc_) {
      proc_->onRemoteSettingsChanged = nullptr;
      proc_->remoteStatus = nullptr;
      proc_->onPowerRequest = nullptr;
      proc_->onLoadOrganRequest = nullptr;
    }
    sysexOn_ = false;
    sysex_.reset();
    osc_.reset();
    api_.reset();
#endif
    if (touchLog_ != nullptr) juce::Desktop::getInstance().removeGlobalMouseListener(touchLog_.get());
    if (heldFinger_ != nullptr) juce::Desktop::getInstance().removeGlobalMouseListener(heldFinger_.get());
    // The device state, once more on the way out.
    deviceSave_.stopTimer();
    writeAudioState();

    // The main window's place, for the next start (#53): where it was before
    // full screen, if it is full screen now.
    if (win_) {
      win_->editor().setFullScreen(false);
      mp::writeTextFile(windowStateFile(), win_->getWindowStateAsString());
    }

    // The archive's take in progress, while the log can still say where.
    if (proc_) proc_->serviceArchive(true);

    // Before the logger is destroyed: JUCE asserts on a dangling current
    // logger, and shutdown is the one place that is guaranteed to run.
    juce::Logger::setCurrentLogger(nullptr);

    // Stop the port before its callback can be destroyed under it.
    if (virtualInput_) virtualInput_->stop();
    virtualInput_.reset();
    virtualRoute_.reset();
    midiRetry_.reset();
    jackMidi_.reset();  // its process thread hands messages to the processor

    if (proc_) proc_->onOutputChannelsWanted = nullptr;
    if (devices_) devices_->removeChangeListener(&deviceWatch_);
    deviceWatch_.changed = nullptr;
    deviceSave_.save = nullptr;
    if (devices_ && player_) {
      devices_->removeAudioCallback(player_.get());
      for (auto& r : routes_)
        devices_->removeMidiInputDeviceCallback(r.port.identifier, r.route.get());
      routes_.clear();
    }
    if (player_) player_->setProcessor(nullptr);
    if (proc_ && !loadStillRunning_) proc_->putOutLamps();
    // Audio has stopped, so the recording is complete and safe to write.
    if (proc_ && recordMidiTo_ != juce::File()) {
      proc_->recorder().stopRecording();
      proc_->saveTake(recordMidiTo_);
    }
    // A clean exit: the organ that was loaded did not crash anything.
    if (proc_) proc_->clearRunningOrgan();
    // The dialogs still open -- Organ settings, the MIDI window -- hold the
    // processor and call it as they close, so they close while it is here.
    // Their modal manager lets go of a window deleted under it.
    auto& desktop = juce::Desktop::getInstance();
    for (int i = desktop.getNumComponents(); --i >= 0;)
      if (auto* dialog = dynamic_cast<juce::DialogWindow*>(desktop.getComponent(i))) delete dialog;
    // An install its window was closed on stops and clears away what it had
    // unpacked; a removal ends.
    mp::ui::InstallPanel::waitForJobs(15000);
    win_.reset();
    player_.reset();
    mp::ui::setAudioDevices(nullptr);
    devices_.reset();
    if (proc_) proc_->setReleaseLogging(false);
    if (loadStillRunning_)
      (void)proc_.release();
    else
      proc_.reset();
    // Every window is gone by now, so nothing still points at the look.
    mp::ui::releaseStyle();
  }

  // The window's close button, File > Quit and the system's own quit. An organ
  // on no favourite slot is offered once before quitting (#1286): a player who
  // only ever opens and quits never sees the Favourites list otherwise. Asked
  // once per organ; any answer quits.
  void systemRequestedQuit() override {
    if (mp::ui::kMobile || !proc_ || quitAsked_ || !proc_->shouldOfferFavourite()) {
      quit();
      return;
    }
    quitAsked_ = true;
    proc_->markFavouriteOffered();
    const auto& organ = proc_->organModel().organName;
    const auto name = organ.empty() ? proc_->loadedOrganFile().getFileNameWithoutExtension()
                                    : juce::String::fromUTF8(organ.c_str());
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, TRANS("Add to the favourites?"),
        TRANS("%1 is not among the favourites. A favourite opens from the Open window's list, or from a piston, "
              "without looking for the organ again.")
            .replace("%1", name),
        TRANS("Add and quit"), TRANS("Quit"), win_.get(), juce::ModalCallbackFunction::create([this](int result) {
          if (result == 1 && proc_) proc_->addCurrentOrganToFavourites();
          quit();
        }));
  }

  // A phone or tablet ends a backgrounded app whenever it wants its memory,
  // without calling shutdown(): to the crash guard that looked like a crash,
  // and the organ was not reopened. In the background the session counts as
  // ended cleanly; in front again, as running.
  //
  // iOS also ends an app that keeps a processor busy in the background
  // (80% over a minute): a load left running there was ended part way (#650).
  // The load waits in the background and goes on in front again.
  void suspended() override {
    if (mp::ui::kMobile && proc_) proc_->clearRunningOrgan();
   #if JUCE_IOS
    if (proc_) proc_->holdLoad(true);
   #endif
  }
  void resumed() override {
    if (mp::ui::kMobile && proc_) proc_->markRunningOrgan();
   #if JUCE_IOS
    if (proc_) proc_->holdLoad(false);
   #endif
  }

  // Android's back button closes the panel in front, as Escape does on a
  // desktop. With none open, the system's own back applies.
  bool backButtonPressed() override { return mp::ui::closeFrontWindow(win_.get()); }

private:
  // Turns a quit signal into the same quit a closed window makes.
  struct QuitWatch : juce::Timer {
    QuitWatch() { startTimer(200); }
    void timerCallback() override {
      if (quitSignalled == 0) return;
      stopTimer();
      juce::Logger::writeToLog("quit: asked by the system (signal)");
      juce::JUCEApplicationBase::quit();  // no favourites question: nobody is at the screen
    }
  };
  std::unique_ptr<QuitWatch> quitWatch_;
  bool loadStillRunning_ = false;
  bool quitAsked_ = false;  // the favourites question is up: a second quit goes at once
  // An input the player wants and another program holds (Windows gives a MIDI
  // port to one program at a time) is opened as soon as it is free: before,
  // it stayed shut until Masterpiece was started again (#305). One that is
  // unplugged is closed, and opens again when it is back; so do the outputs.
  struct MidiRetry : juce::Timer {
    MidiRetry(juce::AudioDeviceManager& d, mp::MasterpieceProcessor& p) : devices(d), proc(p) {
      startTimer(3000);
      // And at once where the system tells of it: a plug taken out and put
      // back between two looks left the input open and deaf.
      listChanges = juce::MidiDeviceListConnection::make([this] { timerCallback(); });
    }
    void timerCallback() override {
      const auto inputs = juce::MidiInput::getAvailableDevices();
      if (closeGone) closeGone(inputs);
      // A console moved to another socket is the same console (D#1214).
      juce::StringArray connected;
      for (const auto& in : inputs) connected.add(mp::lastingMidiIdentifier(in));
      proc.setConnectedMidiInputs(connected);
      for (const auto& in : inputs) {
        if (routeNew) routeNew(in);
        // The device manager opens the inputs of the last session again when a
        // device is plugged in, one switched off since among them.
        const bool on = proc.midiInputEnabled(in.name);
        if (on == devices.isMidiInputDeviceEnabled(in.identifier)) continue;
        devices.setMidiInputDeviceEnabled(in.identifier, on);
        if (on && devices.isMidiInputDeviceEnabled(in.identifier))
          juce::Logger::writeToLog("midi: " + in.name + " is free now and has been opened");
      }
      proc.keepMidiOutputs();
    }
    juce::AudioDeviceManager& devices;
    mp::MasterpieceProcessor& proc;
    // Gives a device seen for the first time its route (routeMidiInput).
    std::function<void(const juce::MidiDeviceInfo&)> routeNew;
    // Takes it from a device that is not in the list any more.
    std::function<void(const juce::Array<juce::MidiDeviceInfo>&)> closeGone;
    juce::MidiDeviceListConnection listChanges;
  };
  std::unique_ptr<MidiRetry> midiRetry_;

  // An input's own callback, so its messages arrive tagged with the device
  // they came from, opened unless the player switched it off. Once per
  // device: a device already routed is left as it is.
  void routeMidiInput(const juce::MidiDeviceInfo& in) {
    for (const auto& r : routes_)
      if (r.port == in) return;
    const bool later = midiRetry_ != nullptr;  // after startup
    devices_->setMidiInputDeviceEnabled(in.identifier, proc_->midiInputEnabled(in.name));
    if (proc_->midiInputEnabled(in.name) && !devices_->isMidiInputDeviceEnabled(in.identifier))
      juce::Logger::writeToLog("midi: " + in.name + " could not be opened (another program may "
                               "be using it); it is tried again every few seconds");
    else if (later && proc_->midiInputEnabled(in.name))
      juce::Logger::writeToLog("midi: " + in.name + " appeared and has been opened");
    auto route = std::make_unique<DeviceRoute>(
        *this, proc_->registerMidiDevice(in.name, mp::lastingMidiIdentifier(in)));
    devices_->addMidiInputDeviceCallback(in.identifier, route.get());
    routes_.push_back({in, std::move(route)});
  }

  // The inputs that are no longer there are closed and what they held is let
  // go. Kept open, one plugged in again in the same socket stayed deaf, and a
  // key down as its plug came out sounded on. Linux gives the next device
  // plugged in the number of the last one taken out, so the name counts too.
  void closeGoneInputs(const juce::Array<juce::MidiDeviceInfo>& inputs) {
    for (size_t i = routes_.size(); i-- > 0;) {
      const auto& r = routes_[i];
      if (inputs.contains(r.port)) continue;
      juce::Logger::writeToLog("midi: " + r.port.name + " is no longer connected");
      devices_->removeMidiInputDeviceCallback(r.port.identifier, r.route.get());
      devices_->setMidiInputDeviceEnabled(r.port.identifier, false);
      proc_->midiInputGone(r.route->deviceId);
      routes_.erase(routes_.begin() + static_cast<std::ptrdiff_t>(i));
    }
  }
  struct DocWindow : juce::DocumentWindow {
    DocWindow(mp::MasterpieceProcessor& p, juce::AudioDeviceManager& dm)
        : DocumentWindow("Masterpiece " MP_BUILD_LABEL, juce::Colour(0xff15171c),
                         allButtons),
          devices_(dm) {
      auto* ed = new mp::ui::MasterpieceEditor(p);
      // The editor must not reach for hardware itself; the application owns
      // the device manager and hands the panel down.
      ed->onSettings = [this, &p] { showSettings(p); };
      ed->onSettingsTab = [this, &p](const juce::String& tab) { showSettings(p, tab); };
      ed->onOrganSettings = [this, &p] { showOrganSettings(p); };
      ed->onOrganSettingsTab = [this, &p](const juce::String& tab) { showOrganSettings(p, {}, tab); };
      // Each input the player has ticked is closed and opened again, as
      // unticking and ticking it in Settings > MIDI would (#637).
      ed->onPanic = [this, &p] {
        for (const auto& in : juce::MidiInput::getAvailableDevices()) {
          if (!p.midiInputEnabled(in.name)) continue;
          devices_.setMidiInputDeviceEnabled(in.identifier, false);
          devices_.setMidiInputDeviceEnabled(in.identifier, true);
          juce::Logger::writeToLog("midi: " + in.name +
                                   (devices_.isMidiInputDeviceEnabled(in.identifier)
                                        ? " opened again by Panic"
                                        : " could not be opened again; it is tried every few seconds"));
        }
      };
      ed->onBeforeFirstLoad = [this, &p](std::function<void()> load) {
        showOrganSettings(p, std::move(load));
      };
      // A document window should name its document. It also lets anything
      // driving the app from outside wait for the organ rather than guess at
      // a duration, which on a slow disk is the difference between a console
      // and a blank panel.
      ed->onOrganLoaded = [this](const juce::String& name) {
        // The version, or a test build's commit, stays in the title with the
        // organ's name. Asked for: a player who has downloaded a build has no
        // other way to tell which one they are running.
        setName("Masterpiece " MP_BUILD_LABEL " - " + name);
        if (onLoaded) onLoaded();
      };
      // View > Full screen, on a desktop: the window over the whole display
      // with no title bar, and back where it was.
      if (!mp::ui::kMobile) ed->onMinimise = [this] { setMinimised(true); };
      if (!mp::ui::kMobile)
        ed->onFullScreen = [this](bool on) {
         #if JUCE_MAC
          // The system's own full screen, in a space of its own, the same as
          // the green button's (#1429).
          fullScreenAsked_ = juce::Time::getMillisecondCounter();
          if (isFullScreen() != on) setFullScreen(on);
          return;
         #elif JUCE_LINUX
          // The desktop's own (cmake/JuceLinuxFullScreen.cmake), and the window
          // left as it is: one with a fixed size is refused it where there are
          // two screens.
          juce::Desktop::getInstance().setKioskModeComponent(on ? this : nullptr, false);
          return;
         #endif
          if (on) {
            setTitleBarHeight(0);
            setResizable(false, false);
            juce::Desktop::getInstance().setKioskModeComponent(this, false);
          } else {
            juce::Desktop::getInstance().setKioskModeComponent(nullptr, false);
            setUsingNativeTitleBar(true);
            setTitleBarHeight(26);
            setResizable(true, true);
          }
        };
      editor_ = ed;
      // On a desktop the window takes the console's size. On a phone or
      // tablet the screen gives the size, and the console sits inside the
      // safe area: a window that also followed its content shrank to fit it
      // and was placed smaller again, down to 2 by 2 pixels, a black screen.
      setContentOwned(ed, !mp::ui::kMobile);
      // A phone or tablet gives the console the whole screen: no title bar,
      // nothing to resize, and no place to remember.
      if (mp::ui::kMobile) {
        setUsingNativeTitleBar(false);
        setTitleBarHeight(0);
        setResizable(false, false);
       #if JUCE_IOS
        // The whole scene, the console placed inside its safe area by
        // resized(), and the scene watched: JUCE resizes nothing when an
        // iPad turns or its window is resized.
        setBounds(mp::ui::screenBounds());
        sceneWatch_.startTimer(500);
        // Every panel, dialog, menu and alert in a layer over the console.
        // A layer beside the content component, placed by resized(), so it is
        // added as a Component's child: ResizableWindow's own overload takes
        // only a pointer, hides the reference one on some compilers, and
        // asserts in a debug build that a child bypasses the content (#1201).
        juce::Component::addAndMakeVisible(panelHost_);
        mp::ui::setPanelHost(&panelHost_);
       #else
        setBounds(mp::ui::screenArea());
       #endif
        return;
      }
      setUsingNativeTitleBar(true);
      setResizable(true, true);
      centreWithSize(getWidth(), getHeight());
      // Where it was last time (#53), unless no screen shows it any more: a
      // second monitor unplugged must not leave the window off every screen.
      const auto saved = windowStateFile().loadFileAsString();
      if (saved.isNotEmpty() && restoreWindowStateFromString(saved) &&
          juce::Desktop::getInstance().getDisplays().getDisplayForPoint(getBounds().getCentre()) == nullptr)
        centreWithSize(getWidth(), getHeight());
     #if JUCE_LINUX
      else
        fullScreenSync_.place = saved;
     #endif
      if (!isFullScreen()) mp::ui::keepOnScreen(*this);
     #if JUCE_MAC || JUCE_LINUX
      fullScreenSync_.startTimer(250);
     #endif
    }

    void closeButtonPressed() override {
      juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }

   #if JUCE_IOS
    // The window covers the whole scene, and is sized again when
    // the iPad turns or its window changes. The console sits inside the
    // display's safe area, clear of the window controls, the rounded corners
    // and the home indicator, where every tap lands (#197).
    void resized() override {
      juce::DocumentWindow::resized();
      if (auto* content = getContentComponent()) {
        const auto safe = getLocalArea(nullptr, mp::ui::screenArea()).getIntersection(getLocalBounds());
        content->setBounds(safe);
        // The layer the panels open in, inside the safe area itself: a
        // dialog's title bar under the status bar takes no taps, and its
        // close button with it (#233).
        panelHost_.setBounds(safe);
        panelHost_.toFront(false);
      }
    }

    // The layer the panels open in: clear, and passing touches through where
    // it holds nothing; a panel in it fills it.
    struct PanelHost final : juce::Component {
      PanelHost() { setInterceptsMouseClicks(false, true); }
      void resized() override {
        for (auto* c : getChildren())
          if (auto* w = dynamic_cast<juce::ResizableWindow*>(c)) w->setBounds(getLocalBounds());
          else if (auto* a = dynamic_cast<juce::AlertWindow*>(c)) a->setCentrePosition(getLocalBounds().getCentre());
      }
    };
    PanelHost panelHost_;

    struct SceneWatch final : juce::Timer {
      juce::DocumentWindow& window;
      juce::Rectangle<int> area;
      explicit SceneWatch(juce::DocumentWindow& w) : window(w) {}
      void timerCallback() override {
        // A modal window behind the console takes every touch while nobody
        // can see it or close it (#197): it is kept in front.
        if (auto* m = juce::ModalComponentManager::getInstance()->getModalComponent(0))
          if (m->isOnDesktop() && m != &window && !m->isAlwaysOnTop()) {
            auto& desktop = juce::Desktop::getInstance();
            if (desktop.getComponent(desktop.getNumComponents() - 1) != m) m->toFront(true);
          }
        const auto whole = mp::ui::screenBounds();
        const auto safe = mp::ui::screenArea();
        if (whole == window.getBounds() && safe == area) return;
        // Written down at every change: what the scene, the window and JUCE's
        // display say is the record a report from an iPad needs.
        const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        juce::Logger::writeToLog("screen: scene " + whole.toString() + ", safe " + safe.toString() +
                                 ", window " + window.getBounds().toString() + ", display " +
                                 (d != nullptr ? d->totalArea.toString() : juce::String("none")));
        area = safe;
        // The whole layout again, the panel layer with the content: placing
        // the content alone left the layer the size of the first, unsafe
        // area, and a dialog's close button under the status bar (#233).
        if (whole != window.getBounds()) window.setBounds(whole);
        else window.resized();
      }
    };
    SceneWatch sceneWatch_{*this};
   #endif

    mp::ui::MasterpieceEditor& editor() { return *editor_; }
    // Run once the organ is up. Used to start a demonstration performance
    // without a human having to click through a file dialog first.
    std::function<void()> onLoaded;

    // Open beside the console already: brought to the front, at the tab asked.
    template <typename Window>
    static bool broughtToFront(juce::DialogWindow* open, const juce::String& tab) {
      if (open == nullptr || !open->isVisible()) return false;
      if (auto* panel = dynamic_cast<Window*>(open->getContentComponent()); panel != nullptr && tab.isNotEmpty())
        panel->showTab(tab);
      open->toFront(true);
      return true;
    }

    // Beside the console, as Organ settings: a modal window took every touch
    // and click from the pages on the other screens (#1842).
    void showSettings(mp::MasterpieceProcessor& proc, const juce::String& tab = {}) {
      if (mp::ui::settingsHeld(proc, [safe = juce::Component::SafePointer<DocWindow>(this), &proc, tab] {
            if (safe != nullptr) safe->showSettings(proc, tab);
          }))
        return;
      if (broughtToFront<mp::ui::SettingsWindow>(settings_.getComponent(), tab)) return;
      auto panel = std::make_unique<mp::ui::SettingsWindow>(proc, &devices_);
      panel->onReload = [this] { editor_->reloadOrgan(); };
      panel->onReopen = [this, &proc] { showSettings(proc, TRANS("Sample loading")); };
      if (tab.isNotEmpty()) panel->showTab(tab);
      juce::DialogWindow::LaunchOptions opts;
      opts.content.setOwned(panel.release());
      opts.dialogTitle = TRANS("Settings");
      opts.dialogBackgroundColour = juce::Colour(0xff15171c);
      opts.escapeKeyTriggersCloseButton = true;
      opts.useNativeTitleBar = true;
      opts.resizable = true;
      settings_ = mp::ui::launchDialog(opts, false);
    }

    void showOrganSettings(mp::MasterpieceProcessor& proc, std::function<void()> onClosed = {},
                           const juce::String& tab = {}) {
      // Locked, an organ's first load goes on with the settings as they are.
      if (onClosed && proc.settingsLock().closed()) {
        onClosed();
        return;
      }
      if (mp::ui::settingsHeld(proc, [safe = juce::Component::SafePointer<DocWindow>(this), &proc, tab] {
            if (safe != nullptr) safe->showOrganSettings(proc, {}, tab);
          }))
        return;
      if (!onClosed && broughtToFront<mp::ui::OrganSettingsWindow>(organSettings_.getComponent(), tab)) return;
      // Before an organ's first load the window decides how it loads, and
      // the load waits for it to close: modal. Otherwise beside the console,
      // so stops can be drawn and keys played while adjusting (#1091).
      const bool modal = static_cast<bool>(onClosed);
      auto panel = std::make_unique<mp::ui::OrganSettingsWindow>(
          proc, [this] { editor_->reloadOrgan(); }, &devices_);
      panel->onClosed = std::move(onClosed);
      if (tab.isNotEmpty()) panel->showTab(tab);
      panel->onReopen = [this, &proc] { showOrganSettings(proc); };
      juce::DialogWindow::LaunchOptions opts;
      opts.content.setOwned(panel.release());
      opts.dialogTitle = TRANS("Organ settings");
      opts.dialogBackgroundColour = juce::Colour(0xff15171c);
      opts.escapeKeyTriggersCloseButton = true;
      opts.useNativeTitleBar = true;
      opts.resizable = true;
      auto* dialog = mp::ui::launchDialog(opts, modal);
      if (!modal) organSettings_ = dialog;
    }

    void showWizard(mp::MasterpieceProcessor& proc, bool keyboardsOnly = false) {
      if (mp::ui::settingsHeld(proc, [safe = juce::Component::SafePointer<DocWindow>(this), &proc, keyboardsOnly] {
            if (safe != nullptr) safe->showWizard(proc, keyboardsOnly);
          }))
        return;
      auto panel = std::make_unique<mp::ui::WizardPanel>(proc, devices_, keyboardsOnly);
      panel->setSize(mp::ui::WizardPanel::kWidth, mp::ui::WizardPanel::kHeight);
      // Opening the organ is the application's business: the file dialog and
      // what happens after a load both live out here.
      panel->onOpenOrgan = [this] { editor_->chooseAndLoadOrgan(); };
      panel->onLoadOrgan = [this](const juce::File& organ) { editor_->loadOrgan(organ); };
      panel->onCheckPerformance = [this] { editor_->checkPerformanceAfterLoad(); };
      juce::DialogWindow::LaunchOptions opts;
      opts.content.setOwned(panel.release());
      opts.dialogTitle = keyboardsOnly ? TRANS("MIDI keyboards") : TRANS("Welcome to Masterpiece");
      opts.dialogBackgroundColour = juce::Colour(0xff15171c);
      opts.escapeKeyTriggersCloseButton = true;
      opts.useNativeTitleBar = true;
      opts.resizable = true;
      mp::ui::launchDialog(opts);
    }

   private:
    juce::AudioDeviceManager& devices_;
    mp::ui::MasterpieceEditor* editor_ = nullptr;
    juce::Component::SafePointer<juce::DialogWindow> settings_, organSettings_;
   #if JUCE_MAC
    // The console follows the system's full screen, entered or left with the
    // green button, Ctrl-Cmd-F or the window menu (#1429): it thought itself
    // full screen in a window, or in a window while the system's was on.
    juce::uint32 fullScreenAsked_ = 0;
    bool fullScreenSeen_ = false;
    struct FullScreenSync final : juce::Timer {
      explicit FullScreenSync(DocWindow& w) : window(w) {}
      void timerCallback() override {
        auto* ed = window.editor_;
        if (ed == nullptr) return;
        const bool now = window.isFullScreen();
        const bool settling = juce::Time::getMillisecondCounter() - window.fullScreenAsked_ < 2000;
        if (mp::ui::followsSystemFullScreen(now, window.fullScreenSeen_, ed->fullScreen(), settling))
          ed->setFullScreen(now);
        window.fullScreenSeen_ = now;
      }
      DocWindow& window;
    } fullScreenSync_{*this};
   #elif JUCE_LINUX
    // The desktop ended full screen by itself: the console follows (#1674).
    struct FullScreenSync final : juce::Timer {
      explicit FullScreenSync(DocWindow& w) : window(w) {}
      void timerCallback() override {
        auto* ed = window.editor_;
        if (ed == nullptr || window.isMinimised()) return;
        // The desktop puts its frame around a window it shows already, and the
        // place asked for before that was off by a title bar: GNOME showed a
        // maximised window unmaximised, and lower in height at each start.
        if (place.isNotEmpty() && !ed->fullScreen())
          if (const auto frame = window.getPeer()->getFrameSizeIfPresent(); frame && !(*frame).isEmpty()) {
            window.restoreWindowStateFromString(std::exchange(place, {}));
            if (!window.isFullScreen()) mp::ui::keepOnScreen(window);
          }
        bool covers = true;
        if (ed->fullScreen()) {
          const auto bounds = window.getScreenBounds();
          if (const auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(bounds))
            covers = mp::ui::coversDisplay(bounds, d->logicalBounds.getSmallestIntegerContainer());
        }
        if (cover.ended(ed->fullScreen(), covers)) ed->setFullScreen(false);
      }
      DocWindow& window;
      mp::ui::FullScreenCover cover;
      juce::String place;  // of the last time, asked for once more
    } fullScreenSync_{*this};
   #endif
  };

  std::unique_ptr<mp::MasterpieceProcessor> proc_;
#if MP_ENABLE_API
  std::unique_ptr<mp::api::ApiServer> api_;
  juce::String remoteError_, oscError_;
  std::unique_ptr<mp::api::SysexTransport> sysex_;
  std::unique_ptr<mp::api::OscTransport> osc_;
  bool oscLocal_ = false;
  // Read on the MIDI threads: whether this protocol's System Exclusive
  // messages are taken off the inputs.
  std::atomic<bool> sysexOn_{false};
#endif
  std::unique_ptr<juce::AudioDeviceManager> devices_;
  // One per physical input, so every message arrives knowing where it came
  // from. Runs on the driver's MIDI thread: it does nothing but tag and hand
  // over, and the processor's queue is allocation-free for the same reason.
  struct DeviceRoute : juce::MidiInputCallback {
    DeviceRoute(MasterpieceApp& a, int id) : app(a), deviceId(id) {}
    void handleIncomingMidiMessage(juce::MidiInput*,
                                   const juce::MidiMessage& msg) override {
#if MP_ENABLE_API
      // A control request: carried out on the message thread, and kept away
      // from the organ.
      if (app.sysexOn_.load(std::memory_order_relaxed) && mp::api::SysexTransport::isOurs(msg)) {
        juce::MessageManager::callAsync([a = &app, msg] {
          if (a->sysex_ != nullptr) a->sysex_->handle(msg);
        });
        return;
      }
#endif
      app.proc_->pushMidi(deviceId, msg);
    }
    MasterpieceApp& app;
    int deviceId;
  };
  struct Routed {
    juce::MidiDeviceInfo port;
    std::unique_ptr<DeviceRoute> route;
  };
  std::vector<Routed> routes_;

  std::unique_ptr<juce::AudioProcessorPlayer> player_;
  // Told when the device manager changes device or channels.
  struct DeviceWatch : juce::ChangeListener {
    std::function<void()> changed;
    void changeListenerCallback(juce::ChangeBroadcaster*) override {
      if (changed) changed();
    }
  } deviceWatch_;
  // The device state is written two seconds after the last change, and at
  // quit: a new device survives a crash, and a player dragging a buffer-size
  // slider does not rewrite the file once per pixel. Only the player's own
  // choice is written; a device the program fell back to is not.
  struct DeviceSave : juce::Timer {
    std::function<void()> save;
    void timerCallback() override {
      stopTimer();
      if (save) save();
    }
  } deviceSave_;
  void writeAudioState() {
    if (devices_ == nullptr) return;
    if (auto state = devices_->createStateXml()) {
      const auto f = audioSettingsFile();
      f.getParentDirectory().createDirectory();
      mp::writeTextFile(f, state->toString());
    }
  }

  // The device channels the mixer's pairs need, up to what the device has:
  // the device opens them, and the engine is given that many outputs. The
  // processor is handed to the player again only when the count changes. A
  // device with fewer outputs than the pairs name plays them summed into its
  // first two, as a stereo device does.
  void applyOutputChannels() {
    if (devices_ == nullptr || player_ == nullptr || proc_ == nullptr) return;
    auto* dev = devices_->getCurrentAudioDevice();
    if (dev == nullptr) return;
    const int has = dev->getOutputChannelNames().size();
    const int wanted = juce::jmin(proc_->outputChannelsWanted(), juce::jmax(2, has),
                                  mp::MasterpieceProcessor::kMaxOutputChannels);
    if (wanted > 2 && dev->getActiveOutputChannels().countNumberOfSetBits() < wanted) {
      auto setup = devices_->getAudioDeviceSetup();
      setup.useDefaultOutputChannels = false;
      setup.outputChannels.clear();
      setup.outputChannels.setRange(0, wanted, true);
      const auto error = devices_->setAudioDeviceSetup(setup, true);
      if (error.isNotEmpty()) juce::Logger::writeToLog("audio device: " + error);
      dev = devices_->getCurrentAudioDevice();
      if (dev == nullptr) return;
    }
    const int open = juce::jlimit(1, mp::MasterpieceProcessor::kMaxOutputChannels,
                                  juce::jmax(2, dev->getActiveOutputChannels().countNumberOfSetBits()));
    const int outs = juce::jmin(open, juce::jmax(2, wanted));
    if (proc_->getTotalNumOutputChannels() == outs) return;
    devices_->removeAudioCallback(player_.get());
    player_->setProcessor(nullptr);
    juce::AudioProcessor::BusesLayout layout;
    layout.outputBuses.add(outs == 2 ? juce::AudioChannelSet::stereo()
                                     : juce::AudioChannelSet::discreteChannels(outs));
    if (!proc_->setBusesLayout(layout))
      juce::Logger::writeToLog("audio device: the engine kept its " +
                               juce::String(proc_->getTotalNumOutputChannels()) + " outputs");
    player_->setProcessor(proc_.get());
    devices_->addAudioCallback(player_.get());
    juce::Logger::writeToLog("audio device: " + juce::String(proc_->getTotalNumOutputChannels()) +
                             " output channels for the mixer's pairs");
  }
  // Where --record-midi saves the session on quit; empty when not asked.
  juce::File recordMidiTo_;
  std::unique_ptr<DocWindow> win_;
  std::unique_ptr<juce::FileLogger> logger_;
  // Also writes down the modal component whenever it changes: a modal window
  // the player cannot see takes every touch, and no listener hears them.
  struct TouchLog final : juce::MouseListener, juce::Timer {
    TouchLog() { startTimer(500); }
    juce::String lastModal, lastWindows, lastDesktop;
    void timerCallback() override {
      auto* mcm = juce::ModalComponentManager::getInstance();
      juce::String now = juce::String(mcm->getNumModalComponents()) + " modal";
      if (auto* m = mcm->getModalComponent(0))
        now << ": '" << m->getName() << "' " << typeid(*m).name() << " at "
            << m->getScreenBounds().toString() << (m->isShowing() ? " showing" : " NOT showing")
            << (m->isOnDesktop() ? "" : " off the desktop");
      // JUCE's own windows, back to front, named: which one a UIKit window
      // in the list below is.
      juce::String desk;
      auto& desktop = juce::Desktop::getInstance();
      for (int i = 0; i < desktop.getNumComponents(); ++i)
        if (auto* c = desktop.getComponent(i)) {
          bool self = true, children = true;
          c->getInterceptsMouseClicks(self, children);
          desk << "\n  '" << c->getName() << "' " << typeid(*c).name() << " "
               << c->getScreenBounds().toString() << (c->isVisible() ? " visible" : " hidden")
               << (self ? "" : " clicks-through") << (children ? "" : " children-deaf");
        }
      if (desk != lastDesktop) {
        lastDesktop = desk;
        juce::Logger::writeToLog("desktop:" + desk);
      }
     #if JUCE_IOS
      const auto windows = mp::ui::describeWindows();
      if (windows != lastWindows) {
        lastWindows = windows;
        juce::Logger::writeToLog("windows: " + windows);
      }
     #endif
      if (now == lastModal) return;
      lastModal = now;
      juce::Logger::writeToLog("modal: " + now);
    }
    void mouseDown(const juce::MouseEvent& e) override {
      juce::String chain;
      for (auto* c = e.eventComponent; c != nullptr; c = c->getParentComponent())
        chain << (chain.isEmpty() ? "" : " < ") << "'" << c->getName() << "' "
              << typeid(*c).name();
      juce::Logger::writeToLog("touch: at " + e.getScreenPosition().toString() + " by "
                               + (e.source.isTouch() ? "touch" : e.source.isPen() ? "pen" : "mouse")
                               + (e.mods.isPopupMenu() ? " (right button)" : "") + " on " + chain);
    }
  };
  std::unique_ptr<TouchLog> touchLog_;
  // Touch screens on Windows: a finger that rests a moment arrives as a
  // right click when it lifts, which is how a held finger opens the console's
  // menus. A drop-down list ignores a right click, so a list held a little
  // too long never opened (#1082). A held finger on a drop-down opens its
  // list, in every window.
  struct HeldFingerOpensLists final : juce::MouseListener {
    void mouseUp(const juce::MouseEvent& e) override {
      if (!e.source.isTouch() || !e.mods.isPopupMenu() || e.eventComponent == nullptr) return;
      auto* box = dynamic_cast<juce::ComboBox*>(e.eventComponent);
      if (box == nullptr) box = e.eventComponent->findParentComponentOfClass<juce::ComboBox>();
      if (box == nullptr || !box->isEnabled() || box->isPopupActive()) return;
      if (!box->getScreenBounds().contains(e.getScreenPosition())) return;
      box->showPopup();
    }
  };
  std::unique_ptr<HeldFingerOpensLists> heldFinger_;
  // Our own published port, where the platform allows one. The input holds a
  // pointer to its route, so the route is declared FIRST and therefore
  // destroyed last — the input goes away while its callback is still valid.
  std::unique_ptr<DeviceRoute> virtualRoute_;
  std::unique_ptr<juce::MidiInput> virtualInput_;
  // Linux: a JACK MIDI port, when a JACK server is running (#198).
  std::unique_ptr<JackMidiInput> jackMidi_;
};

START_JUCE_APPLICATION(MasterpieceApp)
