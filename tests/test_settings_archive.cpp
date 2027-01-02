// Back up and restore (SettingsArchive.h) on a settings folder of the test's
// own: an organ's settings and all of them exported and restored byte for
// byte, one organ restored without touching another, archives that are not
// ours refused without a change, and parts copied between organs.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/SettingsArchive.h"

#include <algorithm>
#include <map>
#include <string>

namespace {

using mp::test::Category;
namespace sa = mp::settings;

using Snapshot = std::map<juce::String, juce::MemoryBlock>;

// Every file under `root` but the backups, by relative path.
Snapshot snapshot(const juce::File& root) {
  Snapshot s;
  for (const auto& f : root.findChildFiles(juce::File::findFiles, true)) {
    const juce::String rel = f.getRelativePathFrom(root).replaceCharacter('\\', '/');
    if (rel.startsWith("backups/")) continue;
    juce::MemoryBlock data;
    f.loadFileAsData(data);
    s[rel] = data;
  }
  return s;
}

void put(const juce::File& root, const juce::String& rel, const juce::String& text) {
  const juce::File f = root.getChildFile(rel);
  f.getParentDirectory().createDirectory();
  f.replaceWithData(text.toRawUTF8(), text.getNumBytesAsUTF8());
}

// A set name with an accent, as a player types one.
const juce::String kSet = juce::String::fromUTF8("R\xc3\xa9" "cital");

// Organ B's own settings, with the mixer and voicing lines the copy below
// takes from it.
const juce::String kOrganB =
    "# Masterpiece per-organ settings\r\nstorage float\r\nroute 201 bus 1\r\n"
    "voicingadj a rank 201 2.000 0.000 0.000 0.000\r\nvoicingslot b\r\n";

juce::File freshRoot(const char* name) {
  const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
  root.deleteRecursively();
  put(root, "settings.mpglobal", "reopenlastorgan 1\r\nmemlimit 4096\r\n");
  put(root, "midi/console.mpmidi", "# console\r\nbind cc 1 7 stepper-next\r\n");
  put(root, "split-keyboard.txt", "on 1\n");
  put(root, "audio.xml", "<DEVICESETUP/>");
  put(root, "organs/Organ-A-12.mporgan",
      "# Masterpiece per-organ settings\r\nstorage int16\r\nroute 101 bus 2\r\nvoicingadj a rank 101 -3.000 0.000 0.000 0.000\r\n"
      "voicingadj a pipe 5001 1.000 2.000 0.000 0.000\r\ntranspose 2\r\n");
  put(root, "organs/Organ-A-12.mppanels", "# Masterpiece panels\npanel\nx 1\n");
  put(root, "midi/Organ-A-12.mpmidi", "# organ\r\nbind note 1 36 switch 9\r\n");
  put(root, "combinations/Organ-A-12.mpcomb", "general 1 9\n");
  put(root, "combinations/Organ-A-12." + kSet + ".mpcomb", "general 1 10\n");
  put(root, "split/Organ-A-12.mpsplit", "layout 2\n");
  put(root, "organs/Organ-B-7.mporgan", kOrganB);
  put(root, "midi/Organ-B-7.mpmidi", "# organ B\r\nbind note 2 40 switch 12\r\n");
  put(root, "combinations/Organ-B-7.mpcomb", "general 2 12\n");
  return root;
}

bool same(const Snapshot& a, const Snapshot& b) {
  if (a.size() != b.size()) return false;
  for (const auto& [k, v] : a) {
    const auto it = b.find(k);
    if (it == b.end() || it->second != v) return false;
  }
  return true;
}

class SettingsArchiveTest final : public mp::test::Test {
public:
  SettingsArchiveTest() : Test("functional.settings.archive", Category::Functional) {}
  void run() override {
    const juce::File root = freshRoot("mp-settings-archive");
    const juce::File out = root.getSiblingFile("mp-settings-archive-out");
    out.deleteRecursively();
    out.createDirectory();

    // What belongs to whom.
    const auto aFiles = sa::organFiles(root, "Organ-A-12");
    MP_CHECK(aFiles.size() == 6, "organ A's six files: " + aFiles.joinIntoString(", ").toStdString());
    MP_CHECK(sa::organKeys(root) == juce::StringArray({"Organ-A-12", "Organ-B-7"}), "the two organs");
    MP_CHECK(sa::globalFiles(root).size() == 3 && !sa::globalFiles(root).contains("audio.xml"),
             "the program's three files; the audio device stays with the computer");

    // One organ, there and back.
    const Snapshot original = snapshot(root);
    const juce::File zipA = out.getChildFile("a.zip");
    juce::String error;
    MP_CHECK(sa::exportOrgan(root, "Organ-A-12", "Organ A", "9.9.9", zipA, error), "exported: " + error.toStdString());
    sa::Contents c;
    MP_CHECK(sa::inspect(zipA, c, error) && c.scope == sa::Scope::Organ && c.organKey == "Organ-A-12" &&
                 c.organName == "Organ A" && c.program == "9.9.9" && c.paths.size() == 6,
             "and it says what it holds");

    // The player changes organ A afterwards: edits, a set removed, one added;
    // and organ B is changed too.
    put(root, "organs/Organ-A-12.mporgan", "# changed\r\n");
    root.getChildFile("combinations/Organ-A-12." + kSet + ".mpcomb").deleteFile();
    put(root, "combinations/Organ-A-12.Wedding.mpcomb", "general 3 1\n");
    put(root, "organs/Organ-B-7.mporgan", "# B changed\r\n");
    const Snapshot bChanged = snapshot(root);
    juce::File backup;
    MP_CHECK(sa::restore(zipA, root, "9.9.9", backup, error), "restored: " + error.toStdString());
    Snapshot now = snapshot(root);
    for (const auto& p : aFiles)
      MP_CHECK(now.count(p) == 1 && now[p] == original.at(p), "organ A's file back byte for byte: " + p.toStdString());
    MP_CHECK(now.count("combinations/Organ-A-12.Wedding.mpcomb") == 0, "a set the archive does not hold is gone");
    MP_CHECK(now["organs/Organ-B-7.mporgan"] == bChanged.at("organs/Organ-B-7.mporgan") &&
                 now["midi/Organ-B-7.mpmidi"] == original.at("midi/Organ-B-7.mpmidi") &&
                 now["settings.mpglobal"] == original.at("settings.mpglobal"),
             "organ B and the program's settings untouched");
    sa::Contents b;
    MP_CHECK(backup.existsAsFile() && backup.getParentDirectory() == root.getChildFile("backups") &&
                 sa::inspect(backup, b, error) && b.paths.contains("combinations/Organ-A-12.Wedding.mpcomb"),
             "what was there is in the backup, the added set too");

    // Everything, there and back.
    const Snapshot before = snapshot(root);
    const juce::File zipAll = out.getChildFile("all.zip");
    MP_CHECK(sa::exportAll(root, "9.9.9", zipAll, error), "all exported: " + error.toStdString());
    MP_CHECK(sa::inspect(zipAll, c, error) && c.scope == sa::Scope::All, "an archive of everything");
    put(root, "settings.mpglobal", "# changed\r\n");
    root.getChildFile("midi/Organ-B-7.mpmidi").deleteFile();
    put(root, "organs/Organ-C-3.mporgan", "# a new organ\r\n");
    MP_CHECK(sa::restore(zipAll, root, "9.9.9", backup, error), "all restored: " + error.toStdString());
    now = snapshot(root);
    Snapshot expected = before;
    MP_CHECK(same(now, expected), "every setting back as exported, the new organ's gone");
    MP_CHECK(now["audio.xml"] == original.at("audio.xml"), "the audio device left as it was");

    // Archives that are not ours: refused, nothing changed.
    const Snapshot steady = snapshot(root);
    const auto refused = [&](const juce::File& zip, const char* what) {
      juce::File bk;
      juce::String err;
      MP_CHECK(!sa::restore(zip, root, "9.9.9", bk, err) && err.isNotEmpty(), std::string("refused: ") + what);
      MP_CHECK(same(snapshot(root), steady) && bk == juce::File(), std::string("and nothing changed: ") + what);
    };
    const juce::File junk = out.getChildFile("junk.zip");
    junk.replaceWithText("this is no zip at all");
    refused(junk, "not a zip");
    const auto makeZip = [&](const char* name, const juce::String& manifest,
                             std::vector<std::pair<juce::String, juce::String>> entries) {
      juce::ZipFile::Builder z;
      if (manifest.isNotEmpty())
        z.addEntry(new juce::MemoryInputStream(manifest.toRawUTF8(), manifest.getNumBytesAsUTF8(), true), 9,
                   "masterpiece-settings.txt", juce::Time::getCurrentTime());
      for (auto& [entry, text] : entries)
        z.addEntry(new juce::MemoryInputStream(text.toRawUTF8(), text.getNumBytesAsUTF8(), true), 9, entry,
                   juce::Time::getCurrentTime());
      const juce::File f = out.getChildFile(name);
      f.deleteFile();
      juce::FileOutputStream os(f);
      z.writeToStream(os, nullptr);
      return f;
    };
    refused(makeZip("nomanifest.zip", {}, {{"f1", "x"}}), "a zip without a manifest");
    refused(makeZip("escape.zip", "Masterpiece settings 1\nscope all\nfile f1 ../escape.txt\n", {{"f1", "x"}}),
            "a path out of the folder");
    refused(makeZip("other.zip", "Masterpiece settings 1\nscope organ\norgan Organ-A-12\nfile f1 organs/Organ-B-7.mporgan\n",
                    {{"f1", "x"}}),
            "another organ's file in an organ's archive");
    refused(makeZip("stray.zip", "Masterpiece settings 1\nscope all\nfile f1 audio.xml\n", {{"f1", "x"}}),
            "a file that is no setting");
    refused(makeZip("missing.zip", "Masterpiece settings 1\nscope all\nfile f1 settings.mpglobal\n", {}),
            "an entry missing");
    refused(makeZip("newer.zip", "Masterpiece settings 2\nscope all\n", {}), "a newer format");
    MP_CHECK(!root.getChildFile("../escape.txt").existsAsFile(), "nothing written outside the folder");

    // Parts of organ B copied to organ A.
    // B's own settings were changed above, to prove that restoring A's
    // archive leaves B alone. The copy takes B's mixer and voicing lines, so
    // they are given back first: there is nothing to copy from "# B changed".
    put(root, "organs/Organ-B-7.mporgan", kOrganB);
    MP_CHECK(sa::copy(root, "Organ-B-7", "Organ-A-12", sa::MidiMap | sa::MixerAndVoicing, "9.9.9", backup, error),
             "copied: " + error.toStdString());
    now = snapshot(root);
    MP_CHECK(now["midi/Organ-A-12.mpmidi"] == now["midi/Organ-B-7.mpmidi"], "the MIDI map copied");
    const juce::String aSettings = root.getChildFile("organs/Organ-A-12.mporgan").loadFileAsString();
    MP_CHECK(aSettings.contains("storage int16") && aSettings.contains("transpose 2") &&
                 aSettings.contains("route 201 bus 1") && aSettings.contains("voicingslot b") &&
                 !aSettings.contains("route 101") && !aSettings.contains("pipe 5001"),
             "the mixer and voicing lines replaced, A's own loading kept");
    MP_CHECK(now["combinations/Organ-A-12.mpcomb"] == steady.at("combinations/Organ-A-12.mpcomb"),
             "combinations left alone when not asked for");
    MP_CHECK(backup.existsAsFile(), "A's settings saved before the copy");
    MP_CHECK(sa::copy(root, "Organ-B-7", "Organ-A-12", sa::Combinations, "9.9.9", backup, error) &&
                 !root.getChildFile("combinations/Organ-A-12." + kSet + ".mpcomb").existsAsFile() &&
                 root.getChildFile("combinations/Organ-A-12.mpcomb").loadFileAsString() == "general 2 12\n",
             "combinations copied, A's own sets replaced");
    const auto ids = sa::voicingIds(root, "Organ-B-7");
    MP_CHECK(ids.ranks.size() == 1 && ids.ranks[0] == 201 && ids.pipes.isEmpty(), "the ids B's voicing names");
    MP_CHECK(!sa::copy(root, "Organ-A-12", "Organ-A-12", sa::MidiMap, "9.9.9", backup, error), "not onto itself");

    // Organ A cleared: nothing of it is left, B and the program's own settings
    // stay, and the backup brings A back as it was.
    put(root, "played/Organ-A-12.mpplayed", "played\n");
    put(root, "consoles/organs/Organ-A-12.mpstamp", "console 1\n");
    put(root, "played/Organ-B-7.mpplayed", "played\n");
    const Snapshot uncleared = snapshot(root);
    MP_CHECK(sa::clear(root, "Organ-A-12", "9.9.9", backup, error), "cleared: " + error.toStdString());
    now = snapshot(root);
    MP_CHECK(sa::organFiles(root, "Organ-A-12").isEmpty() && sa::organKeys(root).size() == 1, "A has no settings");
    MP_CHECK(std::none_of(now.begin(), now.end(), [](const auto& f) { return f.first.contains("Organ-A-12"); }),
             "nor anything else");
    for (const auto& [path, data] : uncleared)
      MP_CHECK(path.contains("Organ-A-12") || now[path] == data, "left alone: " + path.toStdString());
    juce::File second;
    MP_CHECK(sa::clear(root, "Organ-A-12", "9.9.9", second, error) && second == juce::File(),
             "cleared again, with nothing to save: " + error.toStdString());
    MP_CHECK(sa::restore(backup, root, "9.9.9", second, error), "its backup restored: " + error.toStdString());
    now = snapshot(root);
    for (const auto& path : {"organs/Organ-A-12.mporgan", "organs/Organ-A-12.mppanels", "midi/Organ-A-12.mpmidi",
                             "combinations/Organ-A-12.mpcomb", "split/Organ-A-12.mpsplit"})
      MP_CHECK(now.count(path) == 1 && now[path] == uncleared.at(path), std::string("back as it was: ") + path);

    // The organ's name and definition file, as its settings recorded them.
    // Settings saved before they were recorded have neither; a copy keeps the
    // organ's own.
    MP_CHECK(sa::organLabel(root, "Organ-B-7").name.isEmpty() &&
                 sa::organLabel(root, "Organ-B-7").definition == juce::File(),
             "older settings: no name, no file");
    const juce::File definition = root.getChildFile("A").getChildFile("Organ A.Organ_Hauptwerk_xml");
    put(root, "organs/Organ-A-12.mporgan",
        juce::String::fromUTF8("# Masterpiece per-organ settings\norganname Organ A \xc3\xa9\ndefinition ") +
            definition.getFullPathName() +
            "\n" + root.getChildFile("organs/Organ-A-12.mporgan").loadFileAsString());
    MP_CHECK(sa::copy(root, "Organ-B-7", "Organ-A-12", sa::MixerAndVoicing, "9.9.9", backup, error), "copied again");
    const auto label = sa::organLabel(root, "Organ-A-12");
    MP_CHECK(label.name == juce::String::fromUTF8("Organ A \xc3\xa9") && label.definition == definition,
             "A's own name and file, kept through a copy: " + label.name.toStdString());

    // The path rules on their own.
    MP_CHECK(sa::allowedPath("combinations/Organ-A-12." + kSet + ".mpcomb", sa::Scope::Organ, "Organ-A-12"),
             "a set with an accent");
    MP_CHECK(!sa::allowedPath("combinations/Organ-A-12.mpcomb.exe", sa::Scope::All, {}), "a stray extension");
    MP_CHECK(!sa::allowedPath("midi/console.mpmidi", sa::Scope::Organ, "console"), "the console map is no organ's");
    MP_CHECK(sa::allowedPath("midi/console.mpmidi", sa::Scope::All, {}), "but is the program's");
    MP_CHECK(!sa::allowedPath("organs\\Organ-A-12.mporgan", sa::Scope::All, {}), "backslashes refused");
    for (const char* path : {"../Organ-A-12.mporgan", "combinations/..", "../combinations/Organ-A-12.mpcomb",
                             "combinations/../Organ-A-12.mpcomb", "combinations/..Organ-A-12.mpcomb"})
      MP_CHECK(!sa::allowedPath(path, sa::Scope::All, {}), std::string("no way out of the folder: ") + path);

    // A set whose name holds two dots is the organ's like any other.
    const juce::String dots = "combinations/Organ-B-7.Set..2.mpcomb";
    put(root, dots, "general 5 12\n");
    const juce::File zipB = out.getChildFile("b.zip");
    MP_CHECK(sa::exportOrgan(root, "Organ-B-7", "Organ B", "9.9.9", zipB, error), "B exported: " + error.toStdString());
    MP_CHECK(sa::inspect(zipB, c, error) && c.paths.contains(dots), "with the set \"Set..2\": " + error.toStdString());
    MP_CHECK(sa::clear(root, "Organ-B-7", "9.9.9", backup, error) && !root.getChildFile(dots).existsAsFile(),
             "B cleared, that set too");
    MP_CHECK(sa::restore(zipB, root, "9.9.9", backup, error) &&
                 root.getChildFile(dots).loadFileAsString() == "general 5 12\n",
             "and restored with it: " + error.toStdString());

    root.deleteRecursively();
    out.deleteRecursively();
  }
};
static SettingsArchiveTest g_settingsArchive;

// The mixer and voicing of another organ: its faders, mixes and tremulant
// rates come with its routes, and none of this organ's own stay.
class CopyMixerTest final : public mp::test::Test {
public:
  CopyMixerTest() : Test("functional.settings.copy-mixer", Category::Functional) {}
  void run() override {
    const juce::File root = freshRoot("mp-settings-copy-mixer");
    put(root, "organs/Organ-A-12.mporgan",
        "# Masterpiece per-organ settings\ntranspose 2\nrouting 2\nroute 101 bus 3\nmix 1 101 Flutes\n"
        "livelevel rank 101 50\nlivelevel mix 1 60\ntremulantrate 7 5.10\neq 1 0\n");
    const juce::String full =
        "# Masterpiece per-organ settings\ntranspose -1\nrouting 2\nroute 201 bus 1\nmix 1 201,202 Reeds\n"
        "livelevel rank 202 90\nlivelevel mix 1 80\nvoicingpipeeq a 5001 1 2\ntremulantrate 8 6.20\n";
    put(root, "organs/Organ-B-7.mporgan", full);
    const auto copied = [&root] {
      juce::File backup;
      juce::String error;
      MP_CHECK(sa::copy(root, "Organ-B-7", "Organ-A-12", sa::MixerAndVoicing, "9.9.9", backup, error),
               "copied: " + error.toStdString());
      return root.getChildFile("organs/Organ-A-12.mporgan").loadFileAsString();
    };
    const auto now = copied();
    for (const char* line : {"route 201 bus 1", "mix 1 201,202 Reeds", "livelevel rank 202 90", "livelevel mix 1 80",
                             "tremulantrate 8 6.20", "transpose 2", "eq 1 0"})
      MP_CHECK(juce::StringArray::fromLines(now).contains(line), std::string("there: ") + line + "\n" + now.toStdString());
    for (const char* line : {"route 101", "mix 1 101", "livelevel rank 101", "livelevel mix 1 60", "tremulantrate 7",
                             "transpose -1"})
      MP_CHECK(!now.contains(line), std::string("gone: ") + line);
    MP_CHECK(now.indexOf("routing 2") >= 0 && now.indexOf("routing 2") < now.indexOf("route 201"),
             "its routes read as chosen by hand");
    const auto ids = sa::voicingIds(root, "Organ-B-7");
    MP_CHECK(ids.ranks.size() == 2 && ids.pipes.size() == 1, "two ranks and a pipe named");

    // An older organ's file says nothing of its routes: neither does the copy.
    put(root, "organs/Organ-B-7.mporgan", full.replace("routing 2\n", ""));
    MP_CHECK(!copied().contains("routing"), "an older file's routes stay an older file's");
    root.deleteRecursively();
  }
};
static CopyMixerTest g_copyMixer;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
