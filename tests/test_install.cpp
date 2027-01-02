// The organ installer (#1024): a package read as its components, installed
// into an organs folder, upgraded, cancelled, cut short, and removed again.
#include "MpTest.h"

#include "TestPackage.h"
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_ui/InstallWindow.h"
#endif

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

using mp::test::Category;

namespace {

namespace fs = std::filesystem;
using mp::test::byId;
using mp::test::Files;
using mp::test::openPackage;
using mp::test::organXml;
using mp::test::packageXml;
using mp::test::pattern;
using mp::test::rar4;
using mp::test::slurp;

}  // namespace

// Hundreds of files, unpacked by several threads at once (#1846), arrive each
// in its place and whole; a damaged one stops the install and is named.
class InstallManyFilesTest final : public mp::test::Test {
public:
  InstallManyFilesTest() : Test("functional.install.many-files", Category::Functional) {}
  void run() override {
    const fs::path dir = fs::temp_directory_path() / "mp-install-many";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    Files files{{"OrganInstallationPackages\\000777\\PackageID000777.InstallationPackageDefinition_Hauptwerk_xml",
                 packageXml("777", "Many", "1.00")}};
    for (int i = 0; i < 400; ++i)
      files.push_back({"OrganInstallationPackages\\000777\\rank" + std::to_string(i % 7) + "\\pipe" + std::to_string(i) + ".wav",
                       pattern(i, 500 + (i * 977) % 9000)});
    for (const bool solid : {false, true}) {
      const std::string which = solid ? " (solid)" : "";
      const std::string bytes = rar4(files, solid);
      mp::OrganArchive a;
      std::string small, error;
      if (!openPackage(dir, solid ? "s.rar" : "p.rar", bytes, a, small)) {
        // A solid RAR 4 package may be refused before any file is read.
        MP_CHECK(solid, "the package opens");
        continue;
      }
      const fs::path root = dir / (solid ? "solid" : "organs");
      double last = 0.0;
      bool back = false;
      MP_CHECK(mp::installComponents(a, mp::packageComponents(a, small), mp::utf8Of(root), error,
                                     [&](double f) {
                                       back = back || f < last;
                                       last = f;
                                       return true;
                                     }),
               "installs" + which + ": " + error);
      MP_CHECK(!back && last == 1.0, "the progress goes forward to the end" + which);
      int whole = 0;
      for (int i = 0; i < 400; ++i)
        whole += slurp(root / "OrganInstallationPackages" / "000777" / ("rank" + std::to_string(i % 7)) /
                       ("pipe" + std::to_string(i) + ".wav")) == pattern(i, 500 + (i * 977) % 9000);
      MP_CHECK(whole == 400, "every file is whole and in its place" + which + ": " + std::to_string(whole));
    }
    // One byte of one file changed.
    std::string bytes = rar4(files);
    const std::string named = "pipe299.wav";  // its data follows its name
    const size_t at = bytes.find(named);
    MP_CHECK(at != std::string::npos, "the file is found in the package");
    bytes[at + named.size() + 100] = static_cast<char>(bytes[at + named.size() + 100] ^ 0x55);
    mp::OrganArchive a;
    std::string small, error;
    MP_CHECK(openPackage(dir, "d.rar", bytes, a, small), "the damaged package opens");
    const fs::path root = dir / "damaged";
    const bool installed = mp::installComponents(a, mp::packageComponents(a, small), mp::utf8Of(root), error);
    MP_CHECK(!installed && error.find("pipe299") != std::string::npos, "the damaged file is named: " + error);
    MP_CHECK(!fs::exists(root / "OrganInstallationPackages") && !fs::exists(root / ".masterpiece-installing"),
             "and the organs folder stays as it was");
    fs::remove_all(dir, ec);
  }
};
static InstallManyFilesTest g_installManyFiles;

class OrganInstallerTest final : public mp::test::Test {
public:
  OrganInstallerTest() : Test("functional.install.organ-package", Category::Functional) {}
  void run() override {
    const fs::path dir = fs::temp_directory_path() / "mp-installer";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path root = dir / "Organs";
    const std::string rootUtf8 = mp::utf8Of(root);

    const Files tiny = {
        {"OrganInstallationPackages\\000123\\PackageID000123.InstallationPackageDefinition_Hauptwerk_xml",
         packageXml("000123", "Tiny Package", "1.02")},
        {"OrganInstallationPackages\\000123\\pipe1.wav", pattern(1, 40000)},
        {"OrganInstallationPackages\\000123\\pipe2.wav", pattern(2, 30000)},
        {"OrganInstallationPackages\\000123\\Images\\console.png", pattern(3, 5000)},
        {"OrganInstallationPackages\\000123\\empty.txt", ""},
        {"Temperaments\\Werckmeister.Temperament_Hauptwerk_xml", "<Hauptwerk>t</Hauptwerk>"},
        {"Licence.rtf", "licence"},
        // A definition at the top: a Hauptwerk installation keeps it in
        // OrganDefinitions/.
        {"Tiny.Organ_Hauptwerk_xml", organXml({1, 123}, 3)}};

    // The components, as the Hauptwerk installer lists them.
    mp::OrganArchive a;
    std::string small;
    MP_CHECK(openPackage(dir, "Tiny.CompPkg.Hauptwerk.rar", rar4(tiny), a, small), "the package opens");
    const auto offered = mp::packageComponents(a, small);
    MP_CHECK(offered.size() == 4, "an organ, a data package and two others: " + std::to_string(offered.size()));
    const auto* organ = byId(offered, "OrganDefinitions/Tiny.Organ_Hauptwerk_xml");
    MP_CHECK(organ != nullptr && organ->kind == mp::InstallComponent::Kind::Organ && organ->name == "Tiny" &&
                 organ->version == "3",
             "the organ, by its definition's name and version");
    MP_CHECK(organ != nullptr && organ->needs == std::vector<std::string>{"000123"},
             "it needs its own package; the standard components are left out");
    const auto* data = byId(offered, "OrganInstallationPackages/000123");
    MP_CHECK(data != nullptr && data->kind == mp::InstallComponent::Kind::Data && data->name == "Tiny Package" &&
                 data->version == "1.02" && data->supplier == "Tiny & Sons" && data->packageId == "000123",
             "the package, by its own definition");
    MP_CHECK(data != nullptr && data->files == 5 && data->bytes == 75000 + static_cast<int64_t>(packageXml(
                                                                             "000123", "Tiny Package", "1.02")
                                                                             .size()),
             "with its files and their size");
    MP_CHECK(offered.front().kind == mp::InstallComponent::Kind::Organ && byId(offered, "Temperaments") != nullptr &&
                 byId(offered, "") != nullptr,
             "organs first; the other folders and the files at the top are components too");
    MP_CHECK(mp::installBytes(offered) == mp::installBytes({offered[0]}) + mp::installBytes({offered[1]}) +
                                             mp::installBytes({offered[2]}) + mp::installBytes({offered[3]}),
             "the bytes an install writes add up");

    // Nothing installed: every component is new, and installed by default.
    auto installed = mp::installedComponents(rootUtf8);
    MP_CHECK(installed.empty(), "an organs folder not made yet holds nothing");
    for (const auto& c : offered)
      MP_CHECK(mp::installStateOf(c, byId(installed, c.id)) == mp::InstallState::New &&
                   mp::installsByDefault(mp::InstallState::New),
               c.id + " is new");

    // Installed: every file in its place, the definition beside the packages.
    std::string error;
    std::vector<double> steps;
    MP_CHECK(mp::installComponents(a, offered, rootUtf8, error, [&](double f) { steps.push_back(f); return true; }),
             "installed: " + error);
    MP_CHECK(slurp(root / "OrganDefinitions" / "Tiny.Organ_Hauptwerk_xml") == organXml({1, 123}, 3) &&
                 slurp(root / "OrganInstallationPackages" / "000123" / "pipe1.wav") == pattern(1, 40000) &&
                 slurp(root / "OrganInstallationPackages" / "000123" / "Images" / "console.png") == pattern(3, 5000) &&
                 fs::exists(root / "OrganInstallationPackages" / "000123" / "empty.txt") &&
                 slurp(root / "Temperaments" / "Werckmeister.Temperament_Hauptwerk_xml") == "<Hauptwerk>t</Hauptwerk>" &&
                 slurp(root / "Licence.rtf") == "licence",
             "every file is where an installed organ has it");
    MP_CHECK(!fs::exists(root / ".masterpiece-installing"), "the folder it was put together in is gone");
    MP_CHECK(!steps.empty() && steps.front() == 0.0 && steps.back() == 1.0 &&
                 std::is_sorted(steps.begin(), steps.end()),
             "progress runs from 0 to 1");
    MP_CHECK(mp::installedOrganFiles(rootUtf8) ==
                 std::vector<std::string>{mp::utf8Of(root / "OrganDefinitions" / "Tiny.Organ_Hauptwerk_xml")},
             "the organ is listed for opening");

    installed = mp::installedComponents(rootUtf8);
    MP_CHECK(installed.size() == 4, "four components installed: " + std::to_string(installed.size()));
    const auto* had = byId(installed, "OrganInstallationPackages/000123");
    MP_CHECK(had != nullptr && had->version == "1.02" && had->files == 5,
             "the installed package reads back with its version");
    for (const auto& c : offered)
      MP_CHECK(mp::installStateOf(c, byId(installed, c.id)) == mp::InstallState::Same &&
                   !mp::installsByDefault(mp::InstallState::Same),
               c.id + " is the same version now, left alone by default");
    MP_CHECK(mp::organsNeeding(installed, "000123") == std::vector<std::string>{"Tiny"},
             "the package is needed by the organ");

    // Versions as packages write them.
    MP_CHECK(mp::compareVersions("1.02", "1.1") < 0 && mp::compareVersions("1.10", "1.02") > 0 &&
                 mp::compareVersions("2.1.3", "2.1.10") < 0 && mp::compareVersions("3", "3.0") == 0 &&
                 mp::compareVersions("", "1.0") == 0,
             "versions compare as numbers");

    // An upgrade that carries only what changed, as a patch does: its files
    // replace the installed ones, the rest stay.
    const Files patch = {
        {"OrganInstallationPackages\\000123\\PackageID000123.InstallationPackageDefinition_Hauptwerk_xml",
         packageXml("000123", "Tiny Package", "1.10")},
        {"OrganInstallationPackages\\000123\\pipe1.wav", pattern(9, 41000)}};
    mp::OrganArchive p;
    MP_CHECK(openPackage(dir, "TinyPatch.CompPkg.Hauptwerk.rar", rar4(patch), p, small), "the patch opens");
    const auto upgrade = mp::packageComponents(p, small);
    MP_CHECK(upgrade.size() == 1 &&
                 mp::installStateOf(upgrade[0], byId(installed, upgrade[0].id)) == mp::InstallState::Newer &&
                 mp::installsByDefault(mp::InstallState::Newer),
             "the patch is an upgrade, installed by default");

    // Cancelled half way: the installed organ is untouched.
    error.clear();
    MP_CHECK(!mp::installComponents(p, upgrade, rootUtf8, error, [](double f) { return f < 0.5; }) &&
                 error == "cancelled",
             "the upgrade can be cancelled: " + error);
    MP_CHECK(slurp(root / "OrganInstallationPackages" / "000123" / "pipe1.wav") == pattern(1, 40000) &&
                 !fs::exists(root / ".masterpiece-installing"),
             "a cancel leaves the organs folder as it was");

    error.clear();
    MP_CHECK(mp::installComponents(p, upgrade, rootUtf8, error), "upgraded: " + error);
    MP_CHECK(slurp(root / "OrganInstallationPackages" / "000123" / "pipe1.wav") == pattern(9, 41000) &&
                 slurp(root / "OrganInstallationPackages" / "000123" / "pipe2.wav") == pattern(2, 30000),
             "the patch's file replaced, the others kept");
    installed = mp::installedComponents(rootUtf8);
    MP_CHECK(byId(installed, "OrganInstallationPackages/000123")->version == "1.10", "now version 1.10");
    MP_CHECK(mp::installStateOf(offered[1], byId(installed, offered[1].id)) == mp::InstallState::Older &&
                 !mp::installsByDefault(mp::InstallState::Older),
             "the first package is now the older one, left alone by default");

    // A package cut short, as a download that stopped: it does not install,
    // and nothing installed changes.
    const Files second = {
        {"OrganInstallationPackages\\000124\\PackageID000124.InstallationPackageDefinition_Hauptwerk_xml",
         packageXml("000124", "Tiny Pedal", "1.00")},
        {"OrganInstallationPackages\\000124\\pedal1.wav", pattern(4, 50000)},
        {"OrganInstallationPackages\\000124\\pedal2.wav", pattern(5, 50000)}};
    const std::string whole = rar4(second);
    mp::OrganArchive cut;
    {
      const fs::path file = dir / "Cut.CompPkg.Hauptwerk.rar";
      std::ofstream(file, std::ios::binary) << whole.substr(0, whole.size() - 30000);
      small = mp::utf8Of(dir / "small-cut");
      MP_CHECK(cut.discover(mp::utf8Of(file), error) && cut.inspect(error), "the cut package opens: " + error);
      cut.index(error, {}, small);  // its list may stop short; what it has is listed
    }
    error.clear();
    const auto cutOffered = mp::packageComponents(cut, small);
    MP_CHECK(byId(cutOffered, "OrganInstallationPackages/000124") != nullptr, "the cut package is listed");
    MP_CHECK(!mp::installComponents(cut, cutOffered, rootUtf8, error) && !error.empty(),
             "a package cut short does not install");
    MP_CHECK(!fs::exists(root / "OrganInstallationPackages" / "000124") && !fs::exists(root / ".masterpiece-installing"),
             "and leaves nothing behind: " + error);

    // The set's second package, a download of its own (#701): installed into
    // the same organs folder, beside the first.
    mp::OrganArchive s;
    MP_CHECK(openPackage(dir, "TinyPedal.CompPkg.Hauptwerk.rar", whole, s, small), "the second package opens");
    error.clear();
    MP_CHECK(mp::installComponents(s, mp::packageComponents(s, small), rootUtf8, error), "second: " + error);
    installed = mp::installedComponents(rootUtf8);
    MP_CHECK(byId(installed, "OrganInstallationPackages/000124") != nullptr &&
                 byId(installed, "OrganInstallationPackages/000123") != nullptr,
             "both packages are installed side by side");

    // Removed again: the package, the temperaments by their record, the
    // organ. The rest stays.
    error.clear();
    MP_CHECK(mp::uninstallComponents(rootUtf8,
                                     {*byId(installed, "OrganInstallationPackages/000124"),
                                      *byId(installed, "Temperaments")},
                                     error),
             "uninstalled: " + error);
    MP_CHECK(!fs::exists(root / "OrganInstallationPackages" / "000124") && !fs::exists(root / "Temperaments") &&
                 fs::exists(root / "OrganInstallationPackages" / "000123" / "pipe2.wav") &&
                 fs::exists(root / "OrganDefinitions" / "Tiny.Organ_Hauptwerk_xml") && fs::exists(root / "Licence.rtf"),
             "only what was chosen is removed");
    installed = mp::installedComponents(rootUtf8);
    MP_CHECK(byId(installed, "Temperaments") == nullptr && byId(installed, "") != nullptr,
             "the record of the removed files goes with them");
    MP_CHECK(mp::uninstallComponents(rootUtf8, installed, error), "everything removed: " + error);
    MP_CHECK(mp::installedComponents(rootUtf8).empty() && mp::installedOrganFiles(rootUtf8).empty() &&
                 !fs::exists(root / "OrganDefinitions") && !fs::exists(root / "OrganInstallationPackages"),
             "the organs folder is empty again");

    // Nothing outside the organs folder is ever removed.
    fs::create_directories(dir / "outside");
    std::ofstream(dir / "outside" / "keep.txt") << "keep";
    mp::InstallComponent escape;
    escape.kind = mp::InstallComponent::Kind::Data;
    escape.id = "../outside";
    error.clear();
    MP_CHECK(!mp::uninstallComponents(rootUtf8, {escape}, error) && fs::exists(dir / "outside" / "keep.txt"),
             "a path that leads out of the organs folder is refused");

    // A GrandOrgue package: one organ, in a folder of its own.
    const Files go = {{"Small\\Small.organ", "[Organ]\nChurchName=Small\n"},
                      {"Small\\pipes\\c.wav", pattern(6, 9000)}};
    mp::OrganArchive g;
    MP_CHECK(openPackage(dir, "Small Organ.orgue", rar4(go), g, small), "the GrandOrgue package opens");
    const auto goOffered = mp::packageComponents(g, small);
    MP_CHECK(goOffered.size() == 1 && goOffered[0].kind == mp::InstallComponent::Kind::Organ &&
                 goOffered[0].id == "GrandOrgue/Small Organ" && goOffered[0].name == "Small",
             "one organ, named by its organ file");
    error.clear();
    MP_CHECK(mp::installComponents(g, goOffered, rootUtf8, error), "GrandOrgue installed: " + error);
    MP_CHECK(slurp(root / "GrandOrgue" / "Small Organ" / "Small" / "pipes" / "c.wav") == pattern(6, 9000) &&
                 mp::installedOrganFiles(rootUtf8) ==
                     std::vector<std::string>{mp::utf8Of(root / "GrandOrgue" / "Small Organ" / "Small" / "Small.organ")},
             "its files keep their layout, and the organ is listed");
    installed = mp::installedComponents(rootUtf8);
    MP_CHECK(installed.size() == 1 && installed[0].name == "Small", "and it reads back as one organ");
    MP_CHECK(mp::uninstallComponents(rootUtf8, installed, error) && !fs::exists(root / "GrandOrgue"),
             "and is removed whole");
    fs::remove_all(dir, ec);
  }
};
static OrganInstallerTest g_organInstaller;

// A package of the format's version 3 names its files with dots where later
// ones use underscores. Its organ and its package install, list and uninstall
// under their own names, as the others do.
class InstallDottedNamesTest final : public mp::test::Test {
public:
  InstallDottedNamesTest() : Test("functional.install.dotted-names", Category::Functional) {}
  void run() override {
    const fs::path dir = fs::temp_directory_path() / "mp-install-dotted";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path root = dir / "Organs";
    const std::string rootUtf8 = mp::utf8Of(root);
    const Files older = {{"OrganInstallationPackages\\000321\\PackageID000321.InstallationPackageDefinition.Hauptwerk.xml",
                          packageXml("000321", "Older Package", "1.00")},
                         {"OrganInstallationPackages\\000321\\pipe.wav", pattern(1, 9000)},
                         {"OrganDefinitions\\Older - Full.Organ.Hauptwerk.xml", organXml({1, 321}, 2)},
                         {"OrganDefinitions\\Older - Mine.CustomOrgan.Hauptwerk.xml", organXml({1, 321}, 1)}};
    mp::OrganArchive a;
    std::string small, error;
    MP_CHECK(openPackage(dir, "Older.CompPkg.Hauptwerk.rar", rar4(older), a, small), "the package opens");
    const auto offered = mp::packageComponents(a, small);
    const auto* organ = byId(offered, "OrganDefinitions/Older - Full.Organ.Hauptwerk.xml");
    MP_CHECK(organ != nullptr && organ->kind == mp::InstallComponent::Kind::Organ && organ->name == "Older - Full" &&
                 organ->version == "2" && organ->needs == std::vector<std::string>{"000321"},
             "the definition is an organ, by its name, version and packages");
    const auto* custom = byId(offered, "OrganDefinitions/Older - Mine.CustomOrgan.Hauptwerk.xml");
    MP_CHECK(custom != nullptr && custom->name == "Older - Mine", "so is a custom organ's");
    const auto* data = byId(offered, "OrganInstallationPackages/000321");
    MP_CHECK(data != nullptr && data->name == "Older Package" && data->version == "1.00", "the package has its name");
    MP_CHECK(mp::installComponents(a, offered, rootUtf8, error), "installed: " + error);
    MP_CHECK(mp::installedOrganFiles(rootUtf8).size() == 2, "both are listed for opening");
    const auto installed = mp::installedComponents(rootUtf8);
    auto needing = mp::organsNeeding(installed, "000321");  // in the folder's order, which is any
    std::sort(needing.begin(), needing.end());
    MP_CHECK(needing == (std::vector<std::string>{"Older - Full", "Older - Mine"}), "and the package is needed by both");
    MP_CHECK(mp::uninstallComponents(rootUtf8, installed, error) && mp::installedOrganFiles(rootUtf8).empty(),
             "and removed: " + error);
    for (const auto& [file, title] : {std::pair<const char*, const char*>{"Older - Full.Organ.Hauptwerk.xml", "Older - Full"},
                                      {"Older - Mine.CustomOrgan.Hauptwerk.xml", "Older - Mine"},
                                      {"Hall No. 3.Organ_Hauptwerk_xml", "Hall No. 3"},
                                      {"Hall No. 3.organ", "Hall No. 3"}}) {
      MP_CHECK(mp::definitionTitle("C:\\Organs/" + std::string(file)) == title,
               std::string(file) + " is called " + mp::definitionTitle(file));
#ifdef MP_TEST_HAS_AUDIO
      MP_CHECK(mp::MasterpieceProcessor::organTitle(juce::File(mp::utf8Of(dir / file))) == title,
               std::string(file) + " shows as " + title);
#endif
    }
    fs::remove_all(dir, ec);
  }
};
static InstallDottedNamesTest g_installDottedNames;

// What a package holds locked for another program is counted before anything
// is installed, and the Install window says it in an alert.
class InstallEncryptedPackageTest final : public mp::test::Test {
public:
  InstallEncryptedPackageTest() : Test("functional.install.encrypted-package", Category::Functional) {}
  void run() override {
    const fs::path dir = fs::temp_directory_path() / "mp-install-encrypted";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string in = "OrganInstallationPackages\\000555\\", odf = "OrganDefinitions\\";
    const std::string mark("\xff\xff\xff\xffHPWF", 8);
    std::string small;
    const auto locked = [&](const std::string& name, const Files& files) {
      mp::OrganArchive a;
      MP_CHECK(openPackage(dir, name, rar4(files), a, small), name + " opens");
      return mp::lockedFiles(a, small);
    };

    const auto all = locked("All.rar", {{in + "a.hbw", pattern(1, 4000)},
                                        {in + "b.hbw", pattern(2, 4000)},
                                        {in + "console.bmp", pattern(3, 400)},
                                        {odf + "Trial.Organ.Hauptwerk.hbx", mark + pattern(4, 900)}});
    MP_CHECK(all.samples == 2 && all.lockedSamples == 2 && all.definitions == 1 && all.lockedDefinitions == 1,
             "every sample and the definition are locked");
    MP_CHECK(!fs::exists(fs::path(small) / "OrganInstallationPackages" / "000555" / "a.hbw") &&
                 fs::exists(fs::path(small) / "OrganInstallationPackages" / "000555" / "console.bmp"),
             "reading the package unpacks no locked sample");
    const auto named = locked("Named.rar", {{in + "a.hbw", pattern(1, 4000)},
                                            {odf + "Later.Organ_Hauptwerk_hbx", pattern(6, 900)},
                                            {odf + "Paid.Organ_Hauptwerk_xml", mark + pattern(4, 900)}});
    MP_CHECK(named.definitions == 2 && named.lockedDefinitions == 2,
             "a definition is known by the later name and by the lock's mark too");
    const auto part = locked("Part.rar", {{in + "a.wav", pattern(1, 4000)},
                                          {in + "b.hbw", pattern(2, 4000)},
                                          {in + "c.hbw", pattern(5, 4000)},
                                          {odf + "Demo.Organ_Hauptwerk_xml", organXml({1, 555}, 1)}});
    MP_CHECK(part.samples == 3 && part.lockedSamples == 2 && part.definitions == 1 && part.lockedDefinitions == 0,
             "two samples of three, and a definition that opens");
    const auto open = locked("Open.rar", {{in + "a.wav", pattern(1, 4000)},
                                          {odf + "Free.Organ_Hauptwerk_xml", organXml({1, 555}, 1)}});
    MP_CHECK(open.samples == 1 && open.lockedSamples == 0 && open.lockedDefinitions == 0, "nothing locked");
#ifdef MP_TEST_HAS_AUDIO
    using Panel = mp::ui::InstallPanel;
    const auto alert = Panel::lockedText(all);
    MP_CHECK(alert.contains("cannot open this organ") && alert.contains("2 of its 2 samples"),
             "the alert names both: " + alert.toStdString());
    MP_CHECK(Panel::lockedText(part).startsWith("2 of its 3 samples") && !Panel::lockedText(part).contains("open this organ"),
             "an organ that opens is not said to be closed: " + Panel::lockedText(part).toStdString());
    MP_CHECK(Panel::lockedText(open).isEmpty(), "and a package with nothing locked raises no alert");
#endif
    fs::remove_all(dir, ec);
  }
};
static InstallEncryptedPackageTest g_installEncryptedPackage;

// A package names its files as it likes. One whose path leads out of the
// folder is never written, neither when the package is read nor when it is
// installed; the rest of the package is there.
class InstallPathsOutsideTest final : public mp::test::Test {
public:
  InstallPathsOutsideTest() : Test("functional.install.paths-outside", Category::Functional) {}
  void run() override {
    const fs::path dir = fs::temp_directory_path() / "mp-install-outside";
    std::error_code ec;
    fs::remove_all(dir, ec);
    // Deep enough for every path below to end inside the test's own folder.
    const fs::path deep = dir / "1" / "2" / "3" / "4" / "5" / "6" / "7" / "8";
    fs::create_directories(deep);
    const std::string in = "OrganInstallationPackages\\000555\\";
    for (const bool grandOrgue : {false, true}) {
      Files files = grandOrgue
                        ? Files{{"Small\\Small.organ", "[Organ]\nChurchName=Small\n"}, {"Small\\c.wav", pattern(6, 9000)}}
                        : Files{{"OrganDefinitions\\Tiny.Organ_Hauptwerk_xml", organXml({1, 555}, 1)},
                                {in + "a.wav", pattern(1, 4000)},
                                {in + "a.png", pattern(2, 400)}};
      std::string up;
      for (int n = 1; n <= 7; ++n) {
        up += "..\\";
        files.push_back({up + "up" + std::to_string(n) + ".txt", "up"});
        files.push_back({up + "up" + std::to_string(n) + ".wav", "up"});
        files.push_back({in + up + "in" + std::to_string(n) + ".txt", "in"});
      }
      files.push_back({mp::utf8Of(dir / "absolute.txt"), "absolute"});
      const std::string label = grandOrgue ? "GrandOrgue: " : "Hauptwerk: ";
      const std::string name = grandOrgue ? "Small Organ..orgue" : "Tiny.CompPkg.Hauptwerk.rar";
      mp::OrganArchive a;
      std::string small, error;
      MP_CHECK(openPackage(deep, name, rar4(files), a, small), label + "the package opens");
      for (const auto& e : a.entries())
        MP_CHECK(e.path.find("..") == std::string::npos, label + "not listed: " + e.path);
      std::vector<std::string> damaged;
      MP_CHECK(a.unpackSmallFiles(small, error, damaged) && damaged.empty(), label + "unpacked: " + error);
      const fs::path organs = deep / "organs";
      const auto offered = mp::packageComponents(a, small);
      MP_CHECK(mp::installComponents(a, offered, mp::utf8Of(organs), error), label + "installed: " + error);
      const fs::path own = grandOrgue ? organs / "GrandOrgue" / "Small Organ" / "Small" / "c.wav"
                                      : organs / "OrganInstallationPackages" / "000555" / "a.wav";
      MP_CHECK(slurp(own) == (grandOrgue ? pattern(6, 9000) : pattern(1, 4000)), label + "its own files are in place");
      // Outside the two folders and the package itself, nothing.
      for (fs::recursive_directory_iterator it(dir, ec), stop; !ec && it != stop; it.increment(ec)) {
        if (it->path() == organs || it->path() == mp::pathOf(small)) it.disable_recursion_pending();
        else MP_CHECK(!it->is_regular_file() || it->path() == deep / name, label + "nothing at " + mp::utf8Of(it->path()));
      }
      fs::remove(deep / name, ec);
      fs::remove_all(mp::pathOf(small), ec);
      fs::remove_all(organs, ec);
    }
    MP_CHECK(mp::OrganArchive::placedPath("\\OrganDefinitions\\x.Organ_Hauptwerk_xml") ==
                 "OrganDefinitions/x.Organ_Hauptwerk_xml",
             "a path that begins with a slash begins in the package's folder");
    fs::remove_all(dir, ec);
  }
};
static InstallPathsOutsideTest g_installPathsOutside;

// An upgrade that cannot put one of its files in place leaves the organ as it
// was, every file of it. What an install ended in the middle had set aside
// goes back with the next one.
class InstallAsItWasTest final : public mp::test::Test {
public:
  InstallAsItWasTest() : Test("functional.install.as-it-was", Category::Functional) {}
  void run() override {
    const fs::path dir = fs::temp_directory_path() / "mp-install-as-it-was";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path root = dir / "Organs", data = root / "OrganInstallationPackages" / "000555";
    const fs::path definition = root / "OrganDefinitions" / "Tiny.Organ_Hauptwerk_xml";
    const std::string in = "OrganInstallationPackages\\000555\\";
    std::string error;
    // One version of the organ, with seven pipes, into the organs folder.
    const auto install = [&](int version, const std::function<bool(double)>& progress = {}) {
      Files files{{in + "PackageID000555.InstallationPackageDefinition_Hauptwerk_xml",
                   packageXml("000555", "Tiny Data", std::to_string(version) + ".00")},
                  {"OrganDefinitions\\Tiny.Organ_Hauptwerk_xml", organXml({1, 555}, version)}};
      for (int i = 0; i < 7; ++i)
        files.push_back({in + "pipe" + std::to_string(i) + ".wav", pattern(10 * version + i, 3000)});
      const std::string name = "v" + std::to_string(version) + ".rar";
      mp::OrganArchive a;
      std::string small;
      MP_CHECK(openPackage(dir, name, rar4(files), a, small), "version " + std::to_string(version) + " opens");
      error.clear();
      return mp::installComponents(a, mp::packageComponents(a, small), mp::utf8Of(root), error, progress);
    };
    const auto stopped = [](double) { return false; };
    // Every file there with what it holds, every folder by its name.
    const auto holds = [&] {
      std::map<std::string, std::string> out;
      for (fs::recursive_directory_iterator it(root, ec), stop; !ec && it != stop; it.increment(ec))
        out[mp::utf8Of(it->path().lexically_relative(root))] = it->is_regular_file() ? slurp(it->path()) : "a folder";
      return out;
    };

    MP_CHECK(install(1), "version 1 goes in: " + error);
    // A folder where version 2 has a file: nothing replaces it, as nothing
    // replaces a file another program has open.
    fs::remove(data / "pipe4.wav", ec);
    fs::create_directories(data / "pipe4.wav");
    std::ofstream(data / "pipe4.wav" / "kept.txt") << "kept";
    const auto before = holds();
    MP_CHECK(!install(2) && error.find("pipe4.wav") != std::string::npos, "the file in the way is named: " + error);
    MP_CHECK(holds() == before, "and the organs folder is as it was");

    fs::remove_all(data / "pipe4.wav", ec);
    MP_CHECK(install(2), "with the way clear, version 2 goes in: " + error);
    MP_CHECK(slurp(definition) == organXml({1, 555}, 2) && slurp(data / "pipe4.wav") == pattern(24, 3000),
             "and is in place");
    const auto whole = holds();
    MP_CHECK(whole.count(".masterpiece-installing") == 0 && whole.count(".masterpiece-replaced") == 0,
             "with no folder of its own left");

    // An upgrade ended after two of its files: what they replaced is set
    // aside, and the rest waits in the other folder.
    const auto twoReplaced = [&](const std::string& text) {
      for (const fs::path& file : {definition, data / "pipe2.wav"}) {
        const fs::path aside = root / ".masterpiece-replaced" / file.lexically_relative(root);
        fs::create_directories(aside.parent_path(), ec);
        fs::rename(file, aside, ec);
        std::ofstream(file, std::ios::binary) << text;
      }
    };
    twoReplaced("half of it");
    fs::create_directories(root / ".masterpiece-installing", ec);
    std::ofstream(root / ".masterpiece-installing" / "pipe3.wav") << "not in place yet";
    MP_CHECK(!install(3, stopped) && error == "cancelled", "the next install is cancelled at once: " + error);
    MP_CHECK(holds() == whole, "and what the one before had set aside is back");

    // Ended after the last file, while it cleared up: the upgrade stays.
    twoReplaced("all of it");
    MP_CHECK(!install(3, stopped) && error == "cancelled", "cancelled again: " + error);
    MP_CHECK(slurp(definition) == "all of it" && slurp(data / "pipe2.wav") == "all of it" &&
                 holds().count(".masterpiece-replaced") == 0,
             "a finished upgrade is not taken back");
    fs::remove_all(dir, ec);
  }
};
static InstallAsItWasTest g_installAsItWas;
