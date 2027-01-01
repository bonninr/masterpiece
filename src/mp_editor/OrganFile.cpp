#include "OrganFile.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_control/PedalCoupling.h"
#include "../mp_core/DivisionGround.h"
#include "../mp_core/GrandOrgueImport.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace mp::editor {

namespace {

juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }
std::string plain(const juce::String& s) { return s.toStdString(); }
std::string pathOf(const juce::File& f) { return plain(f.getFullPathName().replaceCharacter('\\', '/')); }

}  // namespace

std::unique_ptr<EditSession> openSession(MasterpieceProcessor& p, std::function<std::optional<Box>(Thing)> box) {
  const OrganModel& model = p.organModel();
  Live live;
  live.box = std::move(box);
  live.knobOf = [&p](Id stop) { return p.stopKnobFor(stop); };
  live.original = [&p](Id sw) { return p.keepSwitchFor(sw); };
  // The wires are followed once, and again when the organ has been loaded
  // again.
  struct Wires {
    const void* of = nullptr;
    std::unique_ptr<OrganWiring> wiring;
    std::vector<Live::Keys> keys;
  };
  const auto wires = [&p, known = std::make_shared<Wires>()]() -> Wires& {
    const OrganModel& m = p.organModel();
    const void* now = m.ranks.empty() ? nullptr : &*m.ranks.begin();
    if (known->wiring != nullptr && now == known->of) return *known;
    known->of = now;
    known->wiring = std::make_unique<OrganWiring>(m);
    known->keys.clear();
    for (const auto& [id, d] : m.divisions) {
      const auto ground = known->wiring->groundOf(id);
      if (!ground.plays()) continue;
      const bool pedal = pedal_coupling::namedPedal(d.name) || std::any_of(m.keyboards.begin(), m.keyboards.end(), [&, division = id](const auto& k) {
                           return (k.second.primaryDivisionHint == division || std::count(d.keyboardIds.begin(), d.keyboardIds.end(), k.first) != 0) &&
                                  (k.second.assignmentCode == 1 || pedal_coupling::namedPedal(k.second.name));
                         });
      known->keys.push_back({id, ground.lowest, ground.highest - ground.lowest + 1, pedal});
    }
    std::sort(known->keys.begin(), known->keys.end(), [](const Live::Keys& a, const Live::Keys& b) { return a.pedal != b.pedal ? a.pedal : a.division < b.division; });
    return *known;
  };
  live.ranksOf = [&p, wires](Id stop) {
    const auto it = p.organModel().stops.find(stop);
    return it != p.organModel().stops.end() ? wires().wiring->ranksOfStop(it->second) : std::vector<StopRankEntry>();
  };
  live.divisions = [wires] { return wires().keys; };
  if (model.edited != nullptr) {
    const std::shared_ptr<const OrganModel> base(model.edited, &model.edited->base);
    const juce::File file(str(model.edited->file.empty() ? model.edited->baseFile : model.edited->file));
    return std::make_unique<EditSession>(base, model.edited->edits, pathOf(file.getParentDirectory()), std::move(live));
  }
  OrganEdits none;
  none.name = model.organName;
  none.baseFile = pathOf(p.loadedOrganFile());
  none.baseName = model.organName;
  none.baseId = model.uniqueOrganId;
  return std::make_unique<EditSession>(std::make_shared<OrganModel>(outlineOf(model)), std::move(none), pathOf(p.loadedOrganFile().getParentDirectory()),
                                       std::move(live));
}

juce::File fileOf(const MasterpieceProcessor& p) {
  const auto& edited = p.organModel().edited;
  return edited != nullptr && !edited->file.empty() ? juce::File(str(edited->file)) : juce::File();
}

juce::File freeFileFor(const juce::File& organsFolder, const juce::String& name) {
  juce::String safe = juce::File::createLegalFileName(name).trim();
  while (safe.endsWithChar('.')) safe = safe.dropLastCharacters(1).trimEnd();
  if (safe.isEmpty()) safe = "Organ";
  const auto home = organsFolder.getChildFile("GrandOrgue");
  juce::File folder = home.getChildFile(safe);
  juce::String file = safe;
  for (int n = 2; folder.exists(); ++n) {
    file = safe + " " + juce::String(n);
    folder = home.getChildFile(file);
  }
  return folder.getChildFile(file + ".organ");
}

void christen(EditSession& s, const juce::String& name) {
  // Far from the numbers publishers give, which have six or seven digits.
  const Id id = 1000000000 + juce::Random::getSystemRandom().nextInt(1000000000);
  s.always([&](OrganEdits& e) {
    e.name = plain(name);
    e.organId = id;
  });
}

juce::Result writeOrgan(EditSession& s, const juce::File& to, const juce::File& from) {
  const juce::File had = to.existsAsFile() ? to : from;
  OrganText text;
  if (had.existsAsFile()) {
    juce::MemoryBlock bytes;
    if (!had.loadFileAsData(bytes)) return juce::Result::fail(had.getFullPathName());
    text = OrganText(grandOrgueText(std::string(static_cast<const char*>(bytes.getData()), bytes.getSize())));
  }
  s.edits().write(text);
  const juce::File folder = to.getParentDirectory();
  if (const auto made = folder.createDirectory(); made.failed()) return made;
  // The pictures the organ file names, from where they are now.
  const juce::File now(str(s.folder()));
  if (now != folder) {
    for (const auto& [n, image] : s.edits().images) {
      auto files = image.files;
      files.push_back(image.mask);
      for (const auto& name : files) {
        if (name.empty()) continue;
        const juce::File source = now.getChildFile(str(name)), copy = folder.getChildFile(str(name));
        if (!source.existsAsFile() || copy.existsAsFile() || !copy.isAChildOf(folder)) continue;
        copy.getParentDirectory().createDirectory();
        if (!source.copyFileTo(copy)) return juce::Result::fail(copy.getFullPathName());
      }
    }
  }
  // GrandOrgue takes a file for UTF-8 by the mark at its start.
  const std::string out = "\xef\xbb\xbf" + text.text();
  const juce::TemporaryFile temp(to);
  {
    juce::FileOutputStream stream(temp.getFile());
    if (stream.failedToOpen() || !stream.write(out.data(), out.size())) return juce::Result::fail(to.getFullPathName());
    stream.flush();
    if (stream.getStatus().failed()) return stream.getStatus();
  }
  if (!temp.overwriteTargetFileWithTemporary()) return juce::Result::fail(to.getFullPathName());
  if (now != folder) s.moveTo(pathOf(folder));
  s.saved();
  return juce::Result::ok();
}

}  // namespace mp::editor
