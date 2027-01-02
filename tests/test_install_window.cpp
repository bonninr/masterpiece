// The Install window (#1024): a look into a package leaves nothing on the
// disk, an organ in the folder before stays where it is, and a window closed
// at work clears away what it had begun.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "TestPackage.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_ui/InstallWindow.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using mp::test::Category;
using mp::test::Files;
using mp::ui::InstallPanel;

juce::File fileOf(const fs::path& p) { return juce::File(juce::String::fromUTF8(mp::utf8Of(p).c_str())); }

// What the window's jobs bring back, handed over here: a test runs no message
// loop.
class Results {
public:
  Results() {
    InstallPanel::deliverForTest = [this](std::function<void()> result) {
      const std::lock_guard<std::mutex> hold(lock_);
      waiting_.push_back(std::move(result));
    };
  }
  ~Results() {
    InstallPanel::waitForJobs(60000);
    InstallPanel::deliverForTest = nullptr;
  }
  // The job at work ends, and its window takes what it brings.
  void take() {
    MP_CHECK(InstallPanel::waitForJobs(60000), "the job ends");
    std::vector<std::function<void()>> results;
    {
      const std::lock_guard<std::mutex> hold(lock_);
      results.swap(waiting_);
    }
    for (const auto& result : results) result();
  }

private:
  std::mutex lock_;
  std::vector<std::function<void()>> waiting_;
};

template <class T>
T* find(juce::Component& in, const std::function<bool(T&)>& is) {
  for (auto* child : in.getChildren()) {
    if (auto* c = dynamic_cast<T*>(child); c != nullptr && is(*c)) return c;
    if (auto* found = find<T>(*child, is)) return found;
  }
  return nullptr;
}

juce::TextButton& button(InstallPanel& panel, const char* text) {
  auto* b = find<juce::TextButton>(panel, [&](juce::TextButton& c) { return c.getButtonText() == TRANS(text); });
  MP_CHECK(b != nullptr, std::string("the window has the button ") + text);
  return *b;
}

// What the window does with the component of this name.
std::string action(InstallPanel& panel, const char* name) {
  auto* box = find<juce::ComboBox>(panel, [&](juce::ComboBox& c) { return c.getTitle() == name; });
  return box != nullptr ? box->getText().toStdString() : "no row";
}

class InstallWindowTest final : public mp::test::Test {
public:
  InstallWindowTest() : Test("functional.ui.install-window", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const fs::path dir = fs::temp_directory_path() / "mp-install-window";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path first = dir / "First", second = dir / "Second";
    const std::string in = "OrganInstallationPackages\\000555\\";
    // The organ with so many samples of 20 kB, as a package file.
    const auto package = [&](const char* name, int samples) {
      Files files{{in + "PackageID000555.InstallationPackageDefinition_Hauptwerk_xml",
                   mp::test::packageXml("000555", "Tiny Data", "1.00")},
                  {"OrganDefinitions\\Tiny.Organ_Hauptwerk_xml", mp::test::organXml({1, 555}, 1)}};
      for (int i = 0; i < samples; ++i)
        files.push_back({in + "pipe" + std::to_string(i) + ".wav", mp::test::pattern(i, 20000)});
      std::ofstream(dir / name, std::ios::binary) << mp::test::rar4(files);
      return fileOf(dir / name);
    };
    const juce::File tiny = package("Tiny.CompPkg.Hauptwerk.rar", 3), large = package("Large.CompPkg.Hauptwerk.rar", 600);

    // What is unpacked for a look into a package, beside the settings. One
    // such folder is two days old, left by a program that ended in the
    // middle; one belongs to a window open now.
    const fs::path looks = mp::pathOf(mp::dataFolder().getChildFile("Installing").getFullPathName().toStdString());
    const auto there = [&] {
      std::string out;
      for (fs::directory_iterator it(looks, ec), stop; !ec && it != stop; it.increment(ec))
        out += " " + mp::utf8Of(it->path().filename());
      return out;
    };
    for (const char* name : {"old", "open"}) {
      fs::create_directories(looks / name);
      std::ofstream(looks / name / "organ.xml") << "x";
    }
    fs::last_write_time(looks / "old", fs::file_time_type::clock::now() - std::chrono::hours(48));

    mp::MasterpieceProcessor proc;
    proc.setOrgansFolder(fileOf(first));
    Results results;
    {
      InstallPanel panel(proc, InstallPanel::Mode::Install, tiny, {});
      results.take();
      MP_CHECK(action(panel, "Tiny") == TRANS("Install").toStdString(), "the organ is offered: " + action(panel, "Tiny"));
      MP_CHECK(there() == " open", "the look leaves nothing, and clears the old one away:" + there());

      // Installed in one folder, then another is chosen: the organ stays in
      // the first, and no second copy is offered.
      button(panel, "Install").onClick();
      results.take();
      const fs::path definition = fs::path("OrganDefinitions") / "Tiny.Organ_Hauptwerk_xml";
      MP_CHECK(fs::exists(first / definition), "the organ is installed");
      MP_CHECK(action(panel, "Tiny") == TRANS("Leave as it is").toStdString(), "and is left as it is: " + action(panel, "Tiny"));
      panel.useFolder(fileOf(second));
      MP_CHECK(action(panel, "Tiny") == TRANS("Leave as it is").toStdString(),
               "also with another folder chosen: " + action(panel, "Tiny"));
      MP_CHECK(!button(panel, "Install").isEnabled(), "so there is nothing to install");
      panel.useFolder(fileOf(first));
      MP_CHECK(action(panel, "Tiny") == TRANS("Leave as it is").toStdString(), "nor back in the first");
    }

    // Closed in the middle of its look.
    { InstallPanel panel(proc, InstallPanel::Mode::Install, large, {}); }
    MP_CHECK(InstallPanel::waitForJobs(60000), "the look ends with its window");
    MP_CHECK(there() == " open", "and leaves nothing:" + there());

    // Closed in the middle of an install, as the program does when it ends.
    proc.setOrgansFolder(fileOf(second));
    fs::remove_all(first, ec);
    {
      InstallPanel panel(proc, InstallPanel::Mode::Install, large, {});
      results.take();
      button(panel, "Install").onClick();
    }
    MP_CHECK(InstallPanel::waitForJobs(60000), "the install ends with its window");
    int samples = 0;
    for (fs::recursive_directory_iterator it(second, ec), stop; !ec && it != stop; it.increment(ec)) {
      MP_CHECK(mp::utf8Of(it->path().filename()).rfind(".masterpiece-", 0) != 0,
               "nothing half done is left: " + mp::utf8Of(it->path()));
      if (it->path().extension() == ".wav") ++samples;
    }
    if (samples == 600) std::puts("        the install was through before its window closed");
    else MP_CHECK(samples == 0, "and no part of the organ: " + std::to_string(samples));
    fs::remove_all(dir, ec);
  }
};
static InstallWindowTest g_installWindow;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
