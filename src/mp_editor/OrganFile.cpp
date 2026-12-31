#include "OrganFile.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_core/DivisionGround.h"
#include "../mp_core/GrandOrgueImport.h"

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
  live.knobOf = [&p](Id sw) { return p.playerSwitchFor(sw); };
  live.ranksOf = [&p](Id stop) {
    const OrganModel& m = p.organModel();
    const auto it = m.stops.find(stop);
    return it != m.stops.end() ? OrganWiring(m).ranksOfStop(it->second) : std::vector<StopRankEntry>();
  };
  live.keysOf = [&p](Id division) {
    const auto ground = OrganWiring(p.organModel()).groundOf(division);
    return ground.plays() ? std::pair<int, int>(ground.lowest, ground.highest - ground.lowest + 1) : std::pair<int, int>(36, 61);
  };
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
