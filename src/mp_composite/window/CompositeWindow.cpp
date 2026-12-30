#include "CompositeWindow.h"

#include "BlendPane.h"
#include "Panes.h"
#include "VoicePane.h"

namespace composite {

using namespace look;

namespace {

const char* const kDefinitions = "*.Organ_Hauptwerk_xml;*.CustomOrgan_Hauptwerk_xml;*.Organ.Hauptwerk.xml;*.CustomOrgan.Hauptwerk.xml;*.organ;*.orgue;*.rar;*.CompPkg_Hauptwerk_rar";

constexpr int kVoiceTab = 7;

}  // namespace

class CompositeWindow::Body : public juce::Component, public juce::DragAndDropContainer, public juce::FileDragAndDropTarget, private juce::ChangeListener, private juce::Timer {
 public:
  Body(Workshop& w, Player& player)
      : shop(w), player_(player), sources(w), stops(w, sources), couplers(w), swell(w), pistons(w), common(w), sound(w), blend(w), voice(w, player), console(w), properties(w, sources) {
    setWantsKeyboardFocus(true);
    const auto button = [this](juce::TextButton& b, const juce::String& tip, std::function<void()> clicked) {
      b.setTooltip(tip);
      b.onClick = std::move(clicked);
      addAndMakeVisible(b);
    };
    button(new_, "Starts an empty composite", [this] { newMenu(); });
    button(open_, "Opens a composite", [this] { ask([this] { openDialog(); }); });
    button(save_, "Saves the composite (Ctrl+S)", [this] { save(false); });
    button(undo_, "Takes the last change back (Ctrl+Z)", [this] { shop.undo(); });
    button(redo_, "Makes it again (Ctrl+Y)", [this] { shop.redo(); });
    button(compile_, "Writes the organ and opens it in the player (Ctrl+Enter)", [this] { compile(); });
    compile_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2f6b46));

    const auto combo = [this](juce::ComboBox& c, juce::StringArray items, const juce::String& tip, std::function<void(ConsoleSettings&, int)> set) {
      c.addItemList(items, 1);
      c.setTooltip(tip);
      c.onChange = [this, &c, set = std::move(set)] {
        const int i = c.getSelectedItemIndex();
        if (i >= 0)
          shop.edit([&](Composite& x) {
            set(x.console, i);
            return true;
          });
      };
      addAndMakeVisible(c);
    };
    combo(style_, {"Tabs", "Ivory drawknobs", "Ringed drawknobs", "Round knobs", "Standard drawknobs"}, "The stops' controls", [this](ConsoleSettings& s, int i) {
      s.style = kStyles[i];
      s.size = 0;
    });
    combo(couplerStyle_, {"Coupler tablets", "Coupler tabs", "Ivory coupler drawknobs", "Ringed coupler drawknobs", "Round coupler knobs"}, "The couplers' controls", [](ConsoleSettings& s, int i) { s.couplers = kCouplers[i]; });
    combo(tint_, {"Division rings", "Stop family rings", "Dark wood rings"}, "The colour of the rings and tabs", [](ConsoleSettings& s, int i) { s.tint = kTints[i]; });
    combo(size_, {}, "The size of the stops' controls", [this](ConsoleSettings& s, int i) {
      const auto sizes = controlSizes(s.style);
      s.size = i == 0 || i > static_cast<int>(sizes.size()) ? 0 : sizes[static_cast<size_t>(i - 1)].first;
    });
    combo(page_, {"1280 x 800", "1600 x 900", "1920 x 1080", "2560 x 1440", "3840 x 2160"}, "The console page", [](ConsoleSettings& s, int i) {
      s.width = kPages[i][0];
      s.height = kPages[i][1];
    });

    tabs.setOutline(0);
    tabs.setTabBarDepth(30);
    tabs.setColour(juce::TabbedComponent::backgroundColourId, kBack);
    const juce::Colour c = kPane;
    tabs.addTab("Stops", c, &stops, false);
    tabs.addTab("Couplers", c, &couplers, false);
    tabs.addTab("Swell and tremulants", c, &swell, false);
    tabs.addTab("Combinations", c, &pistons, false);
    tabs.addTab("In common", c, &common, false);
    tabs.addTab("Sound", c, &sound, false);
    tabs.addTab("Blend", c, &blend, false);
    tabs.addTab("Voice", c, &voice, false);
    tabs.addTab("Console", c, &console, false);
    for (juce::Component* p : std::initializer_list<juce::Component*>{&sources, &tabs, &properties, &status_}) addAndMakeVisible(p);
    status_.setColour(juce::Label::textColourId, kDim);
    status_.setFont(font(13.5f));
    status_.setMinimumHorizontalScale(1.0f);

    sources.onAddOrgan = [this] { addMenu(); };
    sources.onAudition = [this](const Pick& p) {
      shop.audition(p, [this](const Voice& v) { player_.hear(v, {}); });
    };
    properties.onFolder = [this] { addFolder(); };
    stops.onVoice = properties.onVoice = [this](int stop) {
      shop.select({Selection::Kind::Stops, 0, {stop}});
      tabs.setCurrentTabIndex(kVoiceTab);
      voice.listen(stop);
    };
    shop.addChangeListener(this);
    startTimer(150);
    changeListenerCallback(nullptr);
  }
  ~Body() override { shop.removeChangeListener(this); }

  void paint(juce::Graphics& g) override {
    g.fillAll(kBack);
    if (over_) {
      g.setColour(kAccent);
      g.drawRect(getLocalBounds(), 3);
    }
    const double p = shop.progress();
    auto line = getLocalBounds().removeFromBottom(3);
    if (shop.busy().isNotEmpty()) {
      g.setColour(kAccent.withAlpha(p >= 0 ? 0.9f : 0.35f));
      g.fillRect(p >= 0 ? line.withWidth(juce::roundToInt(line.getWidth() * p)) : line);
    }
  }

  void resized() override {
    auto r = getLocalBounds();
    auto top = r.removeFromTop(40).reduced(6, 5);
    for (auto* b : {&new_, &open_, &save_, &undo_, &redo_}) {
      b->setBounds(top.removeFromLeft(62));
      top.removeFromLeft(4);
    }
    compile_.setBounds(top.removeFromRight(150));
    top.removeFromRight(12);
    top.removeFromLeft(12);
    const int w = std::min(170, (top.getWidth() - 16) / 5);
    for (auto* c : {&style_, &couplerStyle_, &tint_, &size_, &page_}) {
      c->setBounds(top.removeFromLeft(w));
      top.removeFromLeft(4);
    }
    status_.setBounds(r.removeFromBottom(26).withTrimmedBottom(3).reduced(4, 0));
    const int side = juce::jlimit(240, 360, getWidth() / 5);
    sources.setBounds(r.removeFromLeft(side));
    properties.setBounds(r.removeFromRight(juce::jlimit(250, 350, getWidth() / 5)));
    tabs.setBounds(r.reduced(4, 0));
  }

  bool keyPressed(const juce::KeyPress& k) override {
    const auto mods = k.getModifiers();
    const int c = juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(k.getKeyCode()));
    if (mods.isCommandDown() && c == 'z') return mods.isShiftDown() ? shop.redo() : shop.undo(), true;
    if (mods.isCommandDown() && c == 'y') return shop.redo(), true;
    if (mods.isCommandDown() && c == 's') return save(mods.isShiftDown()), true;
    if (mods.isCommandDown() && c == 'o') return ask([this] { openDialog(); }), true;
    if (mods.isCommandDown() && k.getKeyCode() == juce::KeyPress::returnKey) return compile(), true;
    if ((k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) && shop.selection().kind == Selection::Kind::Stops) {
      const auto gone = shop.selection().stops;
      shop.edit([&](Composite& x) {
        bool any = false;
        for (const int id : gone) any = x.removeStop(id) || any;
        return any;
      });
      return true;
    }
    return false;
  }

  bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
  void fileDragEnter(const juce::StringArray&, int, int) override { setOver(true); }
  void fileDragExit(const juce::StringArray&) override { setOver(false); }
  void filesDropped(const juce::StringArray& files, int, int) override {
    setOver(false);
    for (const auto& f : files) {
      const juce::File file(f);
      if (file.hasFileExtension("mpcomposite;mastermix")) shop.open(file);
      else if (file.isDirectory()) {
        auto p = shop.places();
        p.addIfNotAlreadyThere(f);
        shop.setPlaces(p);
      } else add(file);
    }
  }

  void add(const juce::File& f) {
    shop.addOrgan(f, {}, [self = juce::Component::SafePointer<Body>(this)](const juce::StringArray& names, std::function<void(int)> chosen) {
      if (self == nullptr) return;
      juce::PopupMenu m;
      m.addSectionHeader("Definitions in the archive");
      for (int i = 0; i < names.size(); ++i) m.addItem(i + 1, names[i]);
      m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(self->sources), [chosen = std::move(chosen)](int r) {
        if (r > 0) chosen(r - 1);
      });
    });
  }

  // Runs `then` once the work in hand is safe or let go.
  void ask(std::function<void()> then) {
    if (!shop.changed() || shop.composite().stops.empty()) {
      then();
      return;
    }
    juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                     .withIconType(juce::MessageBoxIconType::QuestionIcon)
                                     .withTitle(str(shop.composite().name))
                                     .withMessage("The composite has changes that are not saved.")
                                     .withButton("Save", 1)
                                     .withButton("Leave them", 2)
                                     .withButton("Cancel", 0)
                                     .withAssociatedComponent(this),
                                 [self = juce::Component::SafePointer<Body>(this), then = std::move(then)](int r) {
                                   if (self == nullptr || r == 0 || r == 3) return;
                                   if (r == 1 && !self->save(false)) return;
                                   then();
                                 });
  }

  bool save(bool as) {
    if (!as && shop.file() != juce::File()) return shop.save();
    if (!as) return shop.save(shop.suggestedFile());
    chooser_ = std::make_unique<juce::FileChooser>("Save the composite as", shop.file() != juce::File() ? shop.file() : shop.suggestedFile(), "*.mpcomposite;*.mastermix");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this](const juce::FileChooser& c) {
                            if (c.getResult() != juce::File()) shop.save(c.getResult().withFileExtension("mpcomposite"));
                          });
    return false;
  }

  void compile() {
    // A field being typed in takes its value first.
    grabKeyboardFocus();
    if (shop.composite().stops.empty()) {
      shop.tell("The composite has no stops yet");
      return;
    }
    shop.compileTo([this](const juce::File& f) { player_.play(f); });
  }

  Workshop& shop;
  Player& player_;
  SourcesPane sources;
  StopsPane stops;
  CouplersPane couplers;
  SwellPane swell;
  PistonsPane pistons;
  CommonPane common;
  SoundPane sound;
  BlendPane blend;
  VoicePane voice;
  ConsolePane console;
  PropertiesPane properties;
  juce::TabbedComponent tabs{juce::TabbedButtonBar::TabsAtTop};

 private:
  static constexpr const char* kStyles[] = {"tab", "ivory", "ringed", "round", "stock"};
  static constexpr const char* kCouplers[] = {"tablet", "tab", "ivory", "ringed", "round"};
  static constexpr const char* kTints[] = {"division", "family", "wood"};
  static constexpr int kPages[][2] = {{1280, 800}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}};

  void setOver(bool on) {
    over_ = on;
    repaint();
  }

  void newMenu() {
    juce::PopupMenu m;
    m.addSectionHeader("Manuals and pedal");
    for (int i = 1; i <= 6; ++i) m.addItem(i, i == 1 ? "1 manual" : juce::String(i) + " manuals");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(new_), [this](int r) {
      if (r > 0) ask([this, r] { shop.start("New composite", r); });
    });
  }

  void openDialog() {
    chooser_ = std::make_unique<juce::FileChooser>("Open a composite", shop.file() != juce::File() ? shop.file().getParentDirectory() : shop.suggestedFile().getParentDirectory().getParentDirectory(), "*.mpcomposite;*.mastermix");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this](const juce::FileChooser& c) {
      if (c.getResult().existsAsFile()) shop.open(c.getResult());
    });
  }

  void addFolder() {
    chooser_ = std::make_unique<juce::FileChooser>("A folder with installed organs or archives");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this](const juce::FileChooser& c) {
      if (!c.getResult().isDirectory()) return;
      auto p = shop.places();
      p.addIfNotAlreadyThere(c.getResult().getFullPathName());
      shop.setPlaces(p);
    });
  }

  void addMenu() {
    juce::PopupMenu m;
    m.addItem("Choose a definition or an archive...", [this] {
      chooser_ = std::make_unique<juce::FileChooser>("Open an organ as a source", juce::File(), kDefinitions);
      chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems,
                            [this](const juce::FileChooser& c) {
                              for (const auto& f : c.getResults()) add(f);
                            });
    });
    m.addItem("Add a folder with organs...", [this] { addFolder(); });
    if (!shop.places().isEmpty()) {
      juce::PopupMenu forget;
      for (const auto& p : shop.places())
        forget.addItem(p, [this, p] {
          auto left = shop.places();
          left.removeString(p);
          shop.setPlaces(left);
        });
      m.addSubMenu("Forget a folder", forget);
    }
    if (!shop.found().isEmpty()) {
      m.addSeparator();
      // By letter, when they are many.
      const bool many = shop.found().size() > 30;
      juce::PopupMenu part;
      juce::juce_wchar letter = 0;
      const auto close = [&] {
        if (part.getNumItems() > 0) m.addSubMenu(juce::String::charToString(letter), part);
        part = {};
      };
      for (const auto& f : shop.found()) {
        juce::String name = f.getFileName();
        for (const char* end : {".Organ_Hauptwerk_xml", ".CustomOrgan_Hauptwerk_xml", ".Organ.Hauptwerk.xml", ".CustomOrgan.Hauptwerk.xml", ".CompPkg_Hauptwerk_rar", ".CompPkg.Hauptwerk.rar"})
          if (name.endsWithIgnoreCase(end)) name = name.dropLastCharacters(static_cast<int>(std::strlen(end)));
        const auto first = juce::CharacterFunctions::toUpperCase(name[0]);
        if (many && first != letter) {
          close();
          letter = first;
        }
        (many ? part : m).addItem(name, [this, f] { add(f); });
      }
      if (many) close();
    }
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(sources).withMaximumNumColumns(3));
  }

  void changeListenerCallback(juce::ChangeBroadcaster*) override {
    const Composite& c = shop.composite();
    const ConsoleSettings& s = c.console;
    undo_.setEnabled(shop.canUndo());
    redo_.setEnabled(shop.canRedo());
    const auto index = [](const auto& list, const std::string& v) {
      for (int i = 0; i < static_cast<int>(std::size(list)); ++i)
        if (v == list[i]) return i;
      return -1;
    };
    style_.setSelectedItemIndex(index(kStyles, s.style), juce::dontSendNotification);
    couplerStyle_.setSelectedItemIndex(index(kCouplers, s.couplers), juce::dontSendNotification);
    tint_.setSelectedItemIndex(index(kTints, s.tint), juce::dontSendNotification);
    const auto sizes = controlSizes(s.style);
    if (shownSizes_ != s.style) {
      shownSizes_ = s.style;
      size_.clear(juce::dontSendNotification);
      size_.addItem("Size to fit", 1);
      for (int i = 0; i < static_cast<int>(sizes.size()); ++i)
        size_.addItem(juce::String(sizes[static_cast<size_t>(i)].first) + " x " + juce::String(sizes[static_cast<size_t>(i)].second), i + 2);
    }
    int size = 0;
    for (int i = 0; i < static_cast<int>(sizes.size()); ++i)
      if (sizes[static_cast<size_t>(i)].first == s.size) size = i + 1;
    size_.setSelectedItemIndex(size, juce::dontSendNotification);
    int page = -1;
    for (int i = 0; i < 5; ++i)
      if (kPages[i][0] == s.width && kPages[i][1] == s.height) page = i;
    page_.setSelectedItemIndex(page, juce::dontSendNotification);

    const CompileReport& r = shop.report();
    juce::String t = shop.busy().isNotEmpty() ? shop.busy() : shop.message();
    if (t.isNotEmpty()) t << "      ";
    t << r.stops << " stops, " << r.ranks << " ranks, " << r.pipes << " pipes";
    if (const auto n = r.errors.size() + r.warnings.size(); n > 0) t << ", " << static_cast<int>(n) << (n == 1 ? " note" : " notes") << " in the composite's properties";
    status_.setText(t, juce::dontSendNotification);
    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
      window->setName(str(c.name) + (shop.changed() ? " *" : "") + " - " + TRANS("Composite organ"));
    repaint();
  }

  void timerCallback() override {
    if (shop.busy().isNotEmpty()) repaint(getLocalBounds().removeFromBottom(3));
  }

  juce::TextButton new_{"New"}, open_{"Open"}, save_{"Save"}, undo_{"Undo"}, redo_{"Redo"}, compile_{"Compile and play"};
  juce::ComboBox style_, couplerStyle_, tint_, size_, page_;
  juce::Label status_;
  std::string shownSizes_ = "none";
  std::unique_ptr<juce::FileChooser> chooser_;
  juce::TooltipWindow tips_{this, 600};
  bool over_ = false;
};

CompositeWindow::CompositeWindow(juce::File folder, Player& player)
    : DocumentWindow(TRANS("Composite organ"), kBack, DocumentWindow::allButtons), folder_(folder), shop_(folder) {
  setUsingNativeTitleBar(true);
  body_ = new Body(shop_, player);
  body_->setSize(1500, 860);
  setContentOwned(body_, true);
  setResizable(true, false);
  setResizeLimits(1000, 600, 10000, 10000);
  const juce::String kept = folder_.getChildFile("composite-window.txt").loadFileAsString();
  if (kept.isEmpty() || !restoreWindowStateFromString(kept)) centreWithSize(getWidth(), getHeight());
}

CompositeWindow::~CompositeWindow() {
  folder_.getChildFile("composite-window.txt").replaceWithText(getWindowStateAsString());
  clearContentComponent();
}

void CompositeWindow::closeButtonPressed() {
  if (onClose) onClose();
}

void CompositeWindow::openComposite(const juce::File& f) { shop_.open(f); }

void CompositeWindow::picture(const juce::File& to, int tab, int stop) {
  body_->tabs.setCurrentTabIndex(tab);
  if (shop_.busy().isNotEmpty() || shop_.page().isNull()) {
    juce::Timer::callAfterDelay(500, [self = juce::Component::SafePointer<CompositeWindow>(this), to, tab, stop] {
      if (self != nullptr) self->picture(to, tab, stop);
    });
    return;
  }
  if (stop != 0) shop_.select({Selection::Kind::Stops, 0, {stop}});
  juce::Timer::callAfterDelay(400, [self = juce::Component::SafePointer<CompositeWindow>(this), to] {
    if (self == nullptr) return;
    const juce::Image image = self->body_->createComponentSnapshot(self->body_->getLocalBounds());
    to.deleteFile();
    if (auto out = to.createOutputStream()) juce::PNGImageFormat().writeImageToStream(image, *out);
    juce::Logger::writeToLog("composite: picture " + to.getFullPathName());
  });
}

}  // namespace composite
