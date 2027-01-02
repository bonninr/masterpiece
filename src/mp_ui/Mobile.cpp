// JUCE's JNI helpers, for opening a picked document's descriptor. Defined
// before any JUCE header so juce_core includes them.
#if defined(__ANDROID__)
 #define JUCE_CORE_INCLUDE_JNI_HELPERS 1
#endif
#include "Mobile.h"
#include "CalloutGrip.h"
#include "ScrollHost.h"

#include <algorithm>
#include <atomic>
#include <cstdint>

#include "../mp_archive/OrganArchive.h"
#include "../mp_audio/DataFolder.h"

#if JUCE_ANDROID
 #include <map>
 #include <mutex>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace mp::ui {

namespace {
// A finger is about 9 mm across; at a tablet's density that is near 48
// logical pixels, the size both platforms recommend for a touch target.
constexpr int kTouchTitleBar = 48;

juce::Component::SafePointer<juce::Component>& hostPointer() {
  static juce::Component::SafePointer<juce::Component> host;
  return host;
}

}  // namespace

juce::PopupMenu::Options closingClickStays(juce::PopupMenu::Options o) {
  auto area = o.getTargetScreenArea();
  if (area.isEmpty()) area = juce::Rectangle<int>(juce::Desktop::getMousePosition(), juce::Desktop::getMousePosition());
  juce::Component* under = o.getTargetComponent();
  if (under == nullptr) under = juce::Desktop::getInstance().findComponentAt(area.getCentre());
  if (under == nullptr) return o;
  auto* top = under->getTopLevelComponent();
  if (top == nullptr || top == o.getTargetComponent()) return o;
  return o.withTargetComponent(top).withTargetScreenArea(area);
}

void showMenu(juce::PopupMenu& menu, const juce::PopupMenu::Options& o, std::function<void(int)> done) {
  // A host can take the plug-in's window away with a menu open: its answer
  // would reach what is no longer there.
  const juce::Component::SafePointer<juce::Component> window(dialogCentre());
  menu.showMenuAsync(closingClickStays(o), [window, had = window != nullptr, done = std::move(done)](int choice) {
    if (done && (!had || window != nullptr)) done(choice);
  });
}

bool isMobilePackage(const juce::String& fileName) {
  if (!kMobile) return true;
  const auto n = fileName.toLowerCase();
  return n.endsWith(".rar") || n.endsWith(".orgue") || n.endsWith("_hauptwerk_rar");
}

juce::File importedOrgansFolder() {
  return mp::dataFolder()
      .getChildFile("Organs");
}

namespace {
class ImportThread : public juce::ThreadWithProgressWindow {
public:
  ImportThread(const juce::URL& document, std::function<void(juce::File)> done)
      : juce::ThreadWithProgressWindow(TRANS("Copying the organ"), true, true),
        document_(document), done_(std::move(done)) {}

  void run() override {
   #if JUCE_ANDROID
    const auto doc = juce::AndroidDocument::fromDocument(document_);
    const auto info = doc.getInfo();
    const auto name = juce::File::createLegalFileName(info.getName());
    const juce::int64 size = info.getSizeInBytes();
    if (name.isEmpty()) { failure_ = TRANS("This document has no name."); return; }
    // The picker cannot always filter by extension (Android knows no type
    // for .orgue), so the choice is checked here, before anything is copied.
    if (!isMobilePackage(name)) {
      failure_ = TRANS("Masterpiece opens an organ from its package: a .rar or .orgue file.");
      return;
    }
    auto folder = importedOrgansFolder();
    folder.createDirectory();
    const auto target = folder.getChildFile(name);
    if (target.existsAsFile() && size > 0 && target.getSize() == size) {
      result_ = target;
      return;
    }
    auto in = doc.createInputStream();
    if (in == nullptr) { failure_ = TRANS("The document could not be read."); return; }
    // Written beside the target and renamed at the end, so a cancelled or
    // failed copy never looks like a finished one.
    const auto partial = folder.getChildFile(name + ".part");
    partial.deleteFile();
    {
      juce::FileOutputStream out(partial);
      if (!out.openedOk()) {
        // Space is the cause only when the volume lacks it; otherwise the
        // folder refuses the file (its owner or its permissions).
        failure_ = (size > 0 && folder.getBytesFreeOnVolume() < size)
                       ? TRANS("There is no room to copy it.")
                       : TRANS("Masterpiece cannot write to its organ folder.");
        return;
      }
      juce::HeapBlock<char> buffer(1 << 20);
      juce::int64 copied = 0;
      for (;;) {
        if (threadShouldExit()) { out.flush(); partial.deleteFile(); return; }
        const int n = in->read(buffer, 1 << 20);
        if (n <= 0) break;
        if (!out.write(buffer, (size_t)n)) {
          failure_ = TRANS("The copy stopped: the device may be full.");
          break;
        }
        copied += n;
        if (size > 0) setProgress((double)copied / (double)size);
        setStatusMessage(size > 0 ? TRANS("%1 of %2")
                                        .replace("%1", juce::File::descriptionOfSizeInBytes(copied))
                                        .replace("%2", juce::File::descriptionOfSizeInBytes(size))
                                  : juce::File::descriptionOfSizeInBytes(copied));
      }
      // The document's provider can stop giving before the end.
      out.flush();
      if (failure_.isEmpty() && (out.getStatus().failed() || copied < size))
        failure_ = TRANS("The copy could not be finished.");
    }
    if (failure_.isNotEmpty()) { partial.deleteFile(); return; }
    target.deleteFile();
    if (partial.moveFileTo(target)) result_ = target;
    else failure_ = TRANS("The copy could not be finished.");
   #endif
  }

  void threadComplete(bool cancelled) override {
    if (!cancelled && failure_.isNotEmpty())
      juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                             TRANS("Organ not copied"), failure_);
    if (done_) done_(cancelled ? juce::File() : result_);
    delete this;
  }

private:
  juce::URL document_;
  std::function<void(juce::File)> done_;
  juce::File result_;
  juce::String failure_;
};
}  // namespace

#if JUCE_ANDROID
namespace {
// A file descriptor for a picked document, from the system's own
// ContentResolver.openFileDescriptor; -1 if the provider will not give one.
int openDocumentDescriptor(const juce::URL& document) {
  auto* env = juce::getEnv();
  if (env == nullptr) return -1;
  const auto ctx = juce::getAppContext();
  int fd = -1;
  jclass ctxClass = env->GetObjectClass(ctx.get());
  jobject resolver = env->CallObjectMethod(
      ctx.get(), env->GetMethodID(ctxClass, "getContentResolver", "()Landroid/content/ContentResolver;"));
  jclass uriClass = env->FindClass("android/net/Uri");
  jstring text = env->NewStringUTF(document.toString(true).toRawUTF8());
  jobject uri = env->CallStaticObjectMethod(
      uriClass, env->GetStaticMethodID(uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;"), text);
  jclass resolverClass = env->GetObjectClass(resolver);
  jstring mode = env->NewStringUTF("r");
  jobject pfd = env->CallObjectMethod(
      resolver,
      env->GetMethodID(resolverClass, "openFileDescriptor",
                       "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;"),
      uri, mode);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
  } else if (pfd != nullptr) {
    jclass pfdClass = env->GetObjectClass(pfd);
    // Detached: the descriptor is ours to keep open for as long as the organ
    // is read, not the Java object's to close when it is collected.
    fd = env->CallIntMethod(pfd, env->GetMethodID(pfdClass, "detachFd", "()I"));
    if (env->ExceptionCheck()) { env->ExceptionClear(); fd = -1; }
    env->DeleteLocalRef(pfdClass);
    env->DeleteLocalRef(pfd);
  }
  for (jobject o : {(jobject)ctxClass, resolver, (jobject)uriClass, (jobject)text, uri,
                    (jobject)resolverClass, (jobject)mode})
    if (o != nullptr) env->DeleteLocalRef(o);
  return fd;
}

// Package name -> the descriptor its link points through. Kept open for the
// life of the app, so the link stays valid to look at (its size, that it
// exists); replaced when the same package is picked again.
std::map<juce::String, int>& openDescriptors() {
  static std::map<juce::String, int> fds;
  return fds;
}

// Link path -> the document behind it. The link cannot be opened by name
// (Android refuses to reopen a shared file through /proc), so the archive
// reader asks the system for a fresh descriptor every time it opens one.
std::map<std::string, juce::URL>& linkedDocuments() {
  static std::map<std::string, juce::URL> docs;
  return docs;
}
std::mutex& linkedDocumentsLock() {
  static std::mutex m;
  return m;
}

// Keeps read access to a picked document across restarts. Read only: that is
// all a package needs, and the one grant the picker always makes persistable.
void keepReadAccess(const juce::URL& document) {
  auto* env = juce::getEnv();
  if (env == nullptr) return;
  const auto ctx = juce::getAppContext();
  jclass ctxClass = env->GetObjectClass(ctx.get());
  jobject resolver = env->CallObjectMethod(
      ctx.get(), env->GetMethodID(ctxClass, "getContentResolver", "()Landroid/content/ContentResolver;"));
  jclass uriClass = env->FindClass("android/net/Uri");
  jstring text = env->NewStringUTF(document.toString(true).toRawUTF8());
  jobject uri = env->CallStaticObjectMethod(
      uriClass, env->GetStaticMethodID(uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;"), text);
  jclass resolverClass = env->GetObjectClass(resolver);
  constexpr jint kReadGrant = 1;  // Intent.FLAG_GRANT_READ_URI_PERMISSION
  env->CallVoidMethod(resolver,
                      env->GetMethodID(resolverClass, "takePersistableUriPermission",
                                       "(Landroid/net/Uri;I)V"),
                      uri, kReadGrant);
  if (env->ExceptionCheck()) env->ExceptionClear();
  for (jobject o : {(jobject)ctxClass, resolver, (jobject)uriClass, (jobject)text, uri,
                    (jobject)resolverClass})
    if (o != nullptr) env->DeleteLocalRef(o);
}

int openLinkedDocument(const std::string& path) {
  juce::URL url;
  {
    std::lock_guard<std::mutex> lock(linkedDocumentsLock());
    const auto it = linkedDocuments().find(path);
    if (it == linkedDocuments().end()) return -1;
    url = it->second;
  }
  return openDocumentDescriptor(url);
}
}  // namespace

juce::File linkedFolder() {
  return mp::dataFolder()
      .getChildFile("Linked");
}

// The documents read in place, one per line, so their links can be made again
// when the app starts: the descriptors behind them close with the process.
juce::File linkedList() { return linkedFolder().getChildFile("documents.txt"); }

// The document read where it is, through a link named like the package (the
// loader goes by the extension) that points at a descriptor the system gave
// us. Only for a file on the device: a provider that streams (a cloud drive)
// gives a descriptor that cannot seek, and the archive reader must seek.
static juce::File openInPlace(const juce::URL& document) {
  const auto name = juce::File::createLegalFileName(
      juce::AndroidDocument::fromDocument(document).getInfo().getName());
  if (name.isEmpty() || !isMobilePackage(name)) return {};
  const int fd = openDocumentDescriptor(document);
  if (fd < 0) return {};
  struct stat st {};
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || lseek(fd, 0, SEEK_END) < 0 ||
      lseek(fd, 0, SEEK_SET) != 0) {
    close(fd);
    return {};
  }
  auto folder = linkedFolder();
  folder.createDirectory();
  const auto link = folder.getChildFile(name);
  auto& fds = openDescriptors();
  if (const auto it = fds.find(name); it != fds.end()) {
    close(it->second);
    fds.erase(it);
  }
  unlink(link.getFullPathName().toRawUTF8());
  const auto target = "/proc/self/fd/" + juce::String(fd);
  if (symlink(target.toRawUTF8(), link.getFullPathName().toRawUTF8()) != 0 || !link.existsAsFile()) {
    close(fd);
    return {};
  }
  fds[name] = fd;
  {
    std::lock_guard<std::mutex> lock(linkedDocumentsLock());
    linkedDocuments()[link.getFullPathName().toStdString()] = document;
  }
  setArchiveOpenHook(&openLinkedDocument);
  juce::Logger::writeToLog("organ read in place: " + name);
  return link;
}

// Picked now: kept for the next start too.
static juce::File openInPlaceAndRemember(const juce::URL& document) {
  const auto link = openInPlace(document);
  if (!link.existsAsFile()) return link;
  keepReadAccess(document);
  juce::StringArray lines;
  lines.addLines(linkedList().loadFileAsString());
  lines.removeString(document.toString(true));
  lines.removeEmptyStrings();
  lines.add(document.toString(true));
  mp::writeTextFile(linkedList(), lines.joinIntoString("\n") + "\n");
  return link;
}
#endif

juce::String movedPath(const juce::String& path,
                       const std::vector<std::pair<juce::String, juce::String>>& moves) {
  for (const auto& [from, to] : moves) {
    if (from.isEmpty()) continue;
    if (path == from) return to;
    const juce::String folder = from.endsWithChar('/') ? from : from + "/";
    if (path.startsWith(folder)) return (to.endsWithChar('/') ? to : to + "/") + path.substring(folder.length());
  }
  return path;
}

juce::File pickedFile(const juce::FileChooser& chooser) {
 #if JUCE_IOS
  const auto picked = chooser.getURLResult();
  if (picked.isEmpty()) return {};
  return holdPickedAccess(picked);
 #elif JUCE_ANDROID
  // Some pickers give a plain path, which may still refuse to be read (#966).
  if (const auto f = chooser.getResult(); f.isDirectory() || juce::FileInputStream(f).openedOk()) return f;
  const auto document = chooser.getURLResult();
  if (document.isEmpty()) return {};
  const auto info = juce::AndroidDocument::fromDocument(document).getInfo();
  if (!info.isFile()) return {};
  return copyOfDocument(document, info.getName(), mp::dataFolder().getChildFile("Picked"));
 #else
  return chooser.getResult();
 #endif
}

bool savePicked(const juce::FileChooser& chooser, const juce::String& extension,
                const std::function<bool(const juce::File&)>& write, juce::File* saved) {
 #if JUCE_ANDROID
  const auto document = chooser.getURLResult();
  if (document.isEmpty()) return true;
  if (!document.isLocalFile()) return writeToDocument(document, extension, write);
 #endif
  auto f = pickedFile(chooser);
 #if JUCE_ANDROID
  if (f == juce::File()) f = chooser.getResult();  // a new file, not there to be read yet
 #endif
  if (f == juce::File()) return true;
  f = withEnding(f, extension);
  if (saved != nullptr) *saved = f;
  return write(f);
}

juce::File withEnding(const juce::File& chosen, const juce::String& extension) {
  if (chosen.hasFileExtension(extension)) return chosen;
  const auto named = chosen.getSiblingFile(chosen.getFileName() + extension);
  return named.exists() ? named.getNonexistentSibling() : named;
}

juce::File copyOfDocument(const juce::URL& document, const juce::String& name, const juce::File& folder) {
  const auto legal = juce::File::createLegalFileName(name);
  if (legal.isEmpty()) return {};
  const auto in = document.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress));
  if (in == nullptr || !folder.createDirectory()) return {};
  // Whole before it takes its name, so a copy cut short is never read.
  const juce::TemporaryFile partial(folder.getChildFile(legal));
  {
    juce::FileOutputStream out(partial.getFile());
    if (!out.openedOk()) return {};
    juce::HeapBlock<char> buffer(1 << 16);
    for (int n; (n = in->read(buffer, 1 << 16)) > 0;)
      if (!out.write(buffer, static_cast<size_t>(n))) return {};
    out.flush();
    if (out.getStatus().failed() || out.getPosition() < in->getTotalLength()) return {};
  }
  auto target = folder.getChildFile(legal);
  if (target.existsAsFile()) {
    if (target.hasIdenticalContentTo(partial.getFile())) return target;
    target = target.getNonexistentSibling();
  }
  return partial.getFile().moveFileTo(target) ? target : juce::File();
}

bool writeToDocument(const juce::URL& document, const juce::String& extension,
                     const std::function<bool(const juce::File&)>& write) {
  const juce::TemporaryFile whole(extension);
  if (!write(whole.getFile())) return false;
  juce::FileInputStream in(whole.getFile());
  if (!in.openedOk()) return false;
  const auto out = document.createOutputStream();
  if (out == nullptr) return false;
  const bool sent = out->writeFromInputStream(in, -1) == in.getTotalLength();
  out->flush();
  return sent;
}

void restoreLinkedDocuments() {
 #if JUCE_IOS
  restoreHeldAccess();
 #endif
 #if JUCE_ANDROID
  juce::StringArray lines, kept;
  lines.addLines(linkedList().loadFileAsString());
  for (const auto& line : lines)
    if (line.isNotEmpty() && openInPlace(juce::URL(line)).existsAsFile()) kept.add(line);
  // A document that has gone (deleted, or its access withdrawn) is dropped.
  if (kept.size() != lines.size())
    mp::writeTextFile(linkedList(), kept.joinIntoString("\n") + (kept.isEmpty() ? "" : "\n"));
 #endif
}

void importDocument(const juce::URL& document, std::function<void(juce::File)> done) {
 #if JUCE_ANDROID
  // In place when the file allows it: nothing copied, no space used.
  if (const auto direct = openInPlaceAndRemember(document); direct.existsAsFile()) {
    if (done) done(direct);
    return;
  }
  juce::Logger::writeToLog("organ copied: its document cannot be read in place");
 #endif
  // Deletes itself when the copy ends.
  (new ImportThread(document, std::move(done)))->launchThread();
}

namespace {
std::atomic<bool> g_rememberWindowPlaces{true};
}

bool rememberWindowPlaces() { return g_rememberWindowPlaces.load(std::memory_order_relaxed); }
void setRememberWindowPlaces(bool on) { g_rememberWindowPlaces.store(on, std::memory_order_relaxed); }

void showInPlace(juce::TopLevelWindow& window) {
#if JUCE_LINUX || JUCE_BSD
  if (window.isOnDesktop() && !window.isVisible()) {
    window.removeFromDesktop();
    window.addToDesktop();
  }
#endif
  window.setVisible(true);
}

bool touchInput() {
  static const bool on =
      kMobile || juce::SystemStats::getEnvironmentVariable("MASTERPIECE_TOUCH", "0") == "1";
  return on;
}

static std::atomic<bool> mainTouchOn{false};

void setMainTouch(bool on) { mainTouchOn.store(on, std::memory_order_relaxed); }

bool mainTouch() { return touchInput() || mainTouchOn.load(std::memory_order_relaxed); }

bool fingerDown(int finger) {
  for (const auto& s : juce::Desktop::getInstance().getMouseSources())
    if (fingerOf(s) == finger && s.isDragging()) return true;
  return false;
}

namespace {
bool longerThanItsWindow(const juce::Viewport& v) { return v.canScrollVertically() || v.canScrollHorizontally(); }
}  // namespace

bool fingerScrolls(const juce::MouseEvent& e) {
  if (!e.source.isTouch()) return false;
  for (auto* c = e.eventComponent; c != nullptr; c = c->getParentComponent())
    if (const auto* view = dynamic_cast<const juce::Viewport*>(c); view != nullptr && longerThanItsWindow(*view))
      return true;
  return false;
}

// As far as JUCE lets a finger go before its page follows, the way the page
// can go: a tap that slides sideways on a page that scrolls down is a tap.
bool FingerScroll::movesPage(const juce::MouseEvent& e) {
  if (!e.source.isTouch()) return false;
  for (auto* c = e.eventComponent; c != nullptr; c = c->getParentComponent()) {
    if (const auto* view = dynamic_cast<const juce::Viewport*>(c)) {
      const auto by = e.getEventRelativeTo(c).getOffsetFromDragStart();
      if ((view->canScrollVertically() && std::abs(by.y) > 8) || (view->canScrollHorizontally() && std::abs(by.x) > 8))
        return true;
    }
    if (c->getViewportIgnoreDragFlag()) return false;
  }
  return false;
}

void FingerScroll::mouseDrag(const juce::MouseEvent& e) {
  if (!moved(e)) return;
  fingers_.insert(fingerOf(e));
  auto* button = dynamic_cast<juce::Button*>(e.eventComponent);
  if (button == nullptr) button = e.eventComponent->findParentComponentOfClass<juce::Button>();
  // Up before the finger lifts: no click.
  if (button != nullptr) button->setState(juce::Button::buttonNormal);
}

juce::Rectangle<int> screenArea() {
  // The whole display: on a phone or tablet the console runs in kiosk mode,
  // with the system's bars hidden (see the app's main window). Each panel is
  // a window of its own there, so leaving room for the bars would mean
  // finding them for every one; hiding them gives every panel the screen.
  //
  // An iPad keeps what kiosk mode cannot hide: since iPadOS 26 every app runs
  // in a window, with the window's controls drawn over its top-left corner,
  // and the screen's rounded corners and home indicator cut into the edges.
  // Those are the display's safe-area insets, and drawing under them put the
  // menu where no tap reaches it (#197).
  //
  // On iOS the scene's own figures: JUCE's display stays upright on a turned
  // iPad (see IosAccess.mm).
 #if JUCE_IOS
  juce::Rectangle<int> whole, safe;
  if (sceneBounds(whole, safe)) return safe;
 #endif
  if (const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) {
   #if JUCE_IOS
    return d->safeAreaInsets.subtractedFrom(d->totalArea);
   #else
    return kMobile ? d->totalArea : d->userArea;
   #endif
  }
  return {0, 0, 1280, 800};
}

juce::Rectangle<int> screenBounds() {
 #if JUCE_IOS
  juce::Rectangle<int> whole, safe;
  if (sceneBounds(whole, safe)) return whole;
 #endif
  if (const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
    return d->totalArea;
  return {0, 0, 1280, 800};
}

void keepOnScreen(juce::Component& window) {
  const auto& displays = juce::Desktop::getInstance().getDisplays();
  auto b = window.getBounds();
  const auto* d = displays.getDisplayForRect(b);
  if (d == nullptr) d = displays.getPrimaryDisplay();
  if (d == nullptr) return;
  const auto area = d->userArea;
  b.setSize(std::min(b.getWidth(), area.getWidth()), std::min(b.getHeight(), area.getHeight()));
  b = b.constrainedWithin(area);
  if (b != window.getBounds()) window.setBounds(b);
}

void fitToScreen(juce::DocumentWindow& window) {
  if (!kMobile) return;
  // A native title bar is a desktop thing; the platform draws none.
  window.setUsingNativeTitleBar(false);
  window.setTitleBarHeight(kTouchTitleBar);
  window.setResizable(false, false);
  // Inside the main window it fills the layer it is in (setPanelHost).
  if (auto* parent = window.getParentComponent()) window.setBounds(parent->getLocalBounds());
  else window.setBounds(screenArea());
}

namespace {
// Whose window it is: a host can hold several plug-ins in one program.
const juce::Identifier kOwner{"mpOwner"};
void setOwner(juce::Component& window, const void* owner) {
  window.getProperties().set(kOwner, static_cast<juce::int64>(reinterpret_cast<std::intptr_t>(owner)));
}
const void* ownerOf(const juce::Component& window) {
  return reinterpret_cast<const void*>(
      static_cast<std::intptr_t>(static_cast<juce::int64>(window.getProperties()[kOwner])));
}

// What a call-out shows. JUCE deletes a call-out some time after it closes;
// the panel in this can go at once (closeCallOutsOf).
class CallOutPanel final : public juce::Component {
public:
  explicit CallOutPanel(std::unique_ptr<juce::Component> panel) : panel_(std::move(panel)) {
    addAndMakeVisible(*panel_);
    setSize(panel_->getWidth(), panel_->getHeight());
  }
  void empty() { panel_.reset(); }
  void resized() override {
    if (panel_ != nullptr) panel_->setBounds(getLocalBounds());
  }
  void childBoundsChanged(juce::Component* c) override {
    if (c == panel_.get()) setSize(c->getWidth(), c->getHeight());
  }

private:
  std::unique_ptr<juce::Component> panel_;
};
}  // namespace

void popUp(std::unique_ptr<juce::Component> panel, juce::Rectangle<int> area, const void* owner) {
  auto screen = screenArea();
  if (!kMobile)
    if (const auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(area))
      screen = d->userBounds.getLargestIntegerWithin();
  // JUCE draws a border around the panel, with the arrow in it.
  constexpr int kBorder = 20;
  setOwner(juce::CallOutBox::launchAsynchronously(
               std::make_unique<CallOutPanel>(fitted(std::move(panel), screen.reduced(kBorder))), area, nullptr),
           owner);
}

void setPanelHost(juce::Component* host) { hostPointer() = host; }
juce::Component* panelHost() { return hostPointer().getComponent(); }

namespace {
// Into the main window's layer, from the desktop or nowhere: a component
// added as a child leaves the desktop.
void hostIn(juce::Component& host, juce::DocumentWindow& window) {
  if (window.getParentComponent() != &host) host.addChildComponent(window);
  fitToScreen(window);
}
}  // namespace

void showFloating(juce::DocumentWindow& window, bool show, bool onTop) {
  if (auto* host = panelHost(); kMobile && host != nullptr) {
    juce::ignoreUnused(onTop);
    if (!show) {
      window.setVisible(false);
      host->removeChildComponent(&window);
      return;
    }
    hostIn(*host, window);
    window.setVisible(true);
    window.toFront(true);
    return;
  }
 #if JUCE_IOS
  // On iOS a hidden JUCE window hides its view and keeps its UIKit window,
  // which still covers the screen and takes every touch. The Combinations
  // window, built hidden at startup, became the key window once the first
  // dialog closed, and no tap reached the console again (#197). A hidden
  // window leaves the screen; shown, it comes back.
  juce::ignoreUnused(onTop);
  if (!show) {
    window.setVisible(false);
    window.removeFromDesktop();
    return;
  }
  if (!window.isOnDesktop()) window.addToDesktop();
  window.setVisible(true);
  window.toFront(true);
  return;
 #endif
  window.getProperties().set(kFollowsFront, true);
  if (!kLiveOnTop) {
    window.setVisible(false);
    window.removeFromDesktop();
    if (!show) return;
    window.setAlwaysOnTop(onTop);  // off the desktop: a flag, no window remade
    window.addToDesktop();
  } else {
    window.setAlwaysOnTop(onTop);
    // A window built hidden is kept off the desktop (CombinationsWindow).
    if (show && !window.isOnDesktop()) window.addToDesktop();
  }
  window.setVisible(show);
  if (show) window.toFront(true);
}

void followFront(bool front, const juce::Component* except) {
  if (!kLiveOnTop) return;
  for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;) {
    auto* w = juce::TopLevelWindow::getTopLevelWindow(i);
    if (w == nullptr || w == except || !w->isVisible() || !w->getProperties().contains(kFollowsFront)) continue;
    if (w->isAlwaysOnTop() != front) w->setAlwaysOnTop(front);
  }
}

namespace {
DriverPanel& driverPanel() {
  static DriverPanel panel;
  return panel;
}

const void* focusedWindow() {
  for (int i = juce::ComponentPeer::getNumPeers(); --i >= 0;)
    if (auto* peer = juce::ComponentPeer::getPeer(i); peer != nullptr && peer->isFocused()) return peer;
  return nullptr;
}
}  // namespace

bool floatsNow() {
  const bool panel = driverPanel().isOpen(focusedWindow());
  return !panel && juce::Process::isForegroundProcess();
}

void stepDownForDriverPanel() {
  driverPanel().opens(focusedWindow());
  followFront(false);
}

namespace {
// The size and place each kind of dialog was last left at (#153, #637), one
// "kind=w h x y" line each, beside the main window's own place. A line from
// before places were kept has the size only.
juce::File dialogSizesFile() {
  return mp::dataFolder()
      .getChildFile("dialogs.txt");
}

// A kind of dialog, from its title. The MIDI dialogs are titled by what they
// set up ("Swell - MIDI"), and share one size.
juce::String dialogKind(const juce::String& title) {
  return title.contains(" - ") ? title.fromLastOccurrenceOf(" - ", false, false) : title;
}

// The bounds a kind of dialog was last left at; `placed` says whether the
// line had its place.
juce::Rectangle<int> savedDialogBounds(const juce::String& kind, bool& placed) {
  placed = false;
  juce::StringArray lines;
  lines.addLines(dialogSizesFile().loadFileAsString());
  for (const auto& line : lines)
    if (line.upToFirstOccurrenceOf("=", false, false) == kind) {
      const auto v = juce::StringArray::fromTokens(line.fromFirstOccurrenceOf("=", false, false), " ", "");
      if (v.size() == 4) {
        placed = true;
        return {v[2].getIntValue(), v[3].getIntValue(), v[0].getIntValue(), v[1].getIntValue()};
      }
      if (v.size() == 2) return {v[0].getIntValue(), v[1].getIntValue()};
    }
  return {};
}

void saveDialogBounds(const juce::String& kind, juce::Rectangle<int> b) {
  juce::StringArray lines;
  lines.addLines(dialogSizesFile().loadFileAsString());
  lines.removeEmptyStrings();
  for (int i = lines.size(); --i >= 0;)
    if (lines[i].upToFirstOccurrenceOf("=", false, false) == kind) lines.remove(i);
  lines.add(kind + "=" + juce::String(b.getWidth()) + " " + juce::String(b.getHeight()) + " " +
            juce::String(b.getX()) + " " + juce::String(b.getY()));
  dialogSizesFile().getParentDirectory().createDirectory();
  mp::writeTextFile(dialogSizesFile(), lines.joinIntoString("\n") + "\n");
}

// Writes the dialog's size and place down as it closes. Owned by nobody but
// itself: it goes with the dialog.
class SizeKeeper : public juce::ComponentListener {
public:
  explicit SizeKeeper(juce::String kind) : kind_(std::move(kind)) {}
  // A window that hides on close keeps its place as it hides (#1723).
  void componentVisibilityChanged(juce::Component& c) override {
    if (!c.isVisible() && c.getWidth() > 0 && c.getHeight() > 0) saveDialogBounds(kind_, c.getBounds());
  }
  void componentBeingDeleted(juce::Component& c) override {
    if (c.getWidth() > 0 && c.getHeight() > 0) saveDialogBounds(kind_, c.getBounds());
    c.removeComponentListener(this);
    delete this;
  }

private:
  juce::String kind_;
};

// Marks a dialog shown without a modal state (closeModelessDialogs).
const juce::Identifier kModeless{"mpModeless"};

// A dialog shown without a modal state: its close button only hides it, so
// it is deleted once hidden, after the click that closed it has finished.
// Owned by nobody but itself: it goes with the dialog.
class DeleteWhenHidden : public juce::ComponentListener {
public:
  explicit DeleteWhenHidden(juce::Component& dialog) { dialog.addComponentListener(this); }
  void componentVisibilityChanged(juce::Component& c) override {
    if (c.isVisible() || !c.isOnDesktop()) return;
    juce::Component::SafePointer<juce::Component> safe(&c);
    juce::MessageManager::callAsync([safe] {
      if (auto* dialog = safe.getComponent(); dialog != nullptr && !dialog->isVisible()) delete dialog;
    });
  }
  void componentBeingDeleted(juce::Component& c) override {
    c.removeComponentListener(this);
    delete this;
  }
};

// JUCE makes a new dialog always on top whenever another of the program's
// windows is, and the Recorder and Combinations windows are while the
// program is in front: such a dialog then stayed above every other
// program's windows (#492). It follows the program in and out of the front,
// as those windows do. Owned by nobody but itself: it goes with the dialog.
class FrontFollower : public juce::ComponentListener, private juce::Timer {
public:
  explicit FrontFollower(juce::Component& dialog) : dialog_(&dialog) {
    dialog.getProperties().set(kFollowsFront, true);
    dialog.addComponentListener(this);
    startTimer(250);
  }
  void componentBeingDeleted(juce::Component& c) override {
    stopTimer();
    c.removeComponentListener(this);
    delete this;
  }

private:
  void timerCallback() override {
    const bool front = floatsNow();
    if (dialog_ != nullptr && dialog_->isAlwaysOnTop() != front) dialog_->setAlwaysOnTop(front);
  }
  juce::Component::SafePointer<juce::Component> dialog_;
};

// Marks a component whose tooltips are drawn inside it.
const juce::Identifier kOwnTooltips{"mpOwnTooltips"};

// A dialog's own tooltips, in its content: a window JUCE manages takes no
// children of ours. Owned by nobody but itself: it goes with the content.
class DialogTooltips : public juce::ComponentListener {
public:
  explicit DialogTooltips(juce::Component& content) : tips_(&content, 700) {
    content.getProperties().set(kOwnTooltips, true);
    content.addComponentListener(this);
  }
  void componentBeingDeleted(juce::Component& c) override {
    c.removeComponentListener(this);
    delete this;
  }

private:
  juce::TooltipWindow tips_;
};
}  // namespace

bool inOwnTooltips(const juce::Component& component) {
  for (auto* c = &component; c != nullptr; c = c->getParentComponent())
    if (c->getProperties().contains(kOwnTooltips)) return true;
  return false;
}

juce::String DesktopTooltips::getTipFor(juce::Component& component) {
  window_ = component.getTopLevelComponent();
  return inOwnTooltips(component) ? juce::String() : juce::TooltipWindow::getTipFor(component);
}

float DesktopTooltips::getDesktopScaleFactor() const {
  if (auto* w = window_.getComponent()) return juce::Component::getApproximateScaleFactorForComponent(w);
  return juce::Component::getDesktopScaleFactor();
}

void giveOwnTooltips(juce::Component& content) {
  if (!content.getProperties().contains(kOwnTooltips)) new DialogTooltips(content);
}

namespace {
juce::Component::SafePointer<juce::Component>& centrePointer() {
  static juce::Component::SafePointer<juce::Component> centre;
  return centre;
}
}  // namespace

void setDialogCentre(juce::Component* main) { centrePointer() = main; }
juce::Component* dialogCentre() { return centrePointer().getComponent(); }

juce::Component* dialogCentreFor(const juce::TopLevelWindow* active) {
  return active == nullptr || active->isAlwaysOnTop() ? dialogCentre() : nullptr;
}

juce::Rectangle<int> reopenedDialogSize(juce::Rectangle<int> saved, juce::Rectangle<int> own,
                                        juce::Rectangle<int> screen) {
  // Never smaller than the dialog's own size: the MIDI windows share one
  // remembered size, and a manual's narrower window left a drawstop's rows
  // without their Listen and X buttons (#565).
  int w = juce::jmax(saved.getWidth(), own.getWidth());
  int h = juce::jmax(saved.getHeight(), own.getHeight());
  if (!screen.isEmpty()) {
    w = juce::jmin(w, screen.getWidth());
    h = juce::jmin(h, screen.getHeight());
  }
  return {w, h};
}

bool dialogPlaceUsable(juce::Rectangle<int> place, const juce::Array<juce::Rectangle<int>>& screens) {
  if (place.isEmpty()) return false;
  // The strip along the top, where the title bar is grabbed to move it: a
  // stretch of it on the screen, at its full height.
  const auto top = place.withHeight(juce::jmin(32, place.getHeight()));
  for (const auto& screen : screens) {
    const auto grab = screen.getIntersection(top);
    if (grab.getHeight() < top.getHeight() || grab.getWidth() < juce::jmin(120, top.getWidth())) continue;
    const auto shown = screen.getIntersection(place);
    if (2 * static_cast<juce::int64>(shown.getWidth()) * shown.getHeight() >=
        static_cast<juce::int64>(place.getWidth()) * place.getHeight())
      return true;
  }
  return false;
}

juce::Rectangle<int> keptOnScreen(juce::Rectangle<int> place, const juce::Array<juce::Rectangle<int>>& screens) {
  const juce::Rectangle<int>* best = nullptr;
  juce::int64 bestArea = -1;
  for (const auto& screen : screens) {
    const auto shown = screen.getIntersection(place);
    const auto area = static_cast<juce::int64>(shown.getWidth()) * shown.getHeight();
    if (area > bestArea) {
      bestArea = area;
      best = &screen;
    }
  }
  if (best == nullptr) return place;
  // The bounds are the dialog's content; the window manager puts its title
  // bar above them. The top strip, as in dialogPlaceUsable, is kept for it.
  const auto room = best->withTrimmedTop(juce::jmin(32, juce::jmax(0, best->getHeight() - place.getHeight())));
  return place.constrainedWithin(room);
}

juce::DialogWindow* launchDialog(juce::DialogWindow::LaunchOptions& options, bool modal, const void* owner) {
  if (kMobile) {
    options.useNativeTitleBar = false;
    options.resizable = false;
  }
  // Left to JUCE, a dialog is centred on whichever of the program's windows
  // is active: the Recorder placed at the side took the loading dialog there.
  // The windows kept above the others, the Recorder and Combinations, give
  // way to the main window; a page or panel window keeps its dialogs.
  if (options.componentToCentreAround == nullptr)
    options.componentToCentreAround = dialogCentreFor(juce::TopLevelWindow::getActiveTopLevelWindow());
  // On the desktop the dialog is built hidden and shown once it has its
  // size: shown first and sized after, it appeared where the window manager
  // put it and then jumped (#637).
  auto* dialog = kMobile ? options.launchAsync() : options.create();
  if (dialog == nullptr) return dialog;
  setOwner(*dialog, owner);
  if (auto* host = panelHost(); kMobile && host != nullptr) {
    hostIn(*host, *dialog);
    dialog->setVisible(true);
    dialog->toFront(true);
  }
  fitToScreen(*dialog);
  // A dialog the player can resize opens at the size and place they last
  // left it, as far as the screen it opens on allows; a place no longer on
  // a screen gives way to the middle of the main window.
  if (options.resizable && !kMobile) {
    const auto kind = dialogKind(options.dialogTitle);
    bool placed = false;
    const auto saved = savedDialogBounds(kind, placed);
    if (!saved.isEmpty()) {
      const auto& displays = juce::Desktop::getInstance().getDisplays();
      juce::Array<juce::Rectangle<int>> screens;
      for (const auto& d : displays.displays) screens.add(d.userArea);
      const auto* display = displays.getDisplayForRect(placed ? saved : dialog->getScreenBounds());
      const auto area = display != nullptr ? display->userBounds.toNearestInt() : juce::Rectangle<int>();
      const auto size = reopenedDialogSize(saved, dialog->getBounds(), area);
      const auto place = saved.withSize(size.getWidth(), size.getHeight());
      if (placed && rememberWindowPlaces() && dialogPlaceUsable(place, screens))
        dialog->setBounds(keptOnScreen(place, screens));
      else
        dialog->centreAroundComponent(options.componentToCentreAround, size.getWidth(), size.getHeight());
    }
    dialog->addComponentListener(new SizeKeeper(kind));
  }
  // Made afresh where it belongs on X11 (showInPlace), then shown modal; or
  // above the program's other windows, with the console in reach, and gone
  // once closed.
  if (!kMobile) {
    // Opened from a modal window (Organ settings before an organ's first
    // load), it is modal too: a window beside a modal one takes no clicks.
    if (juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0) modal = true;
    if (!modal) {
      dialog->getProperties().set(kModeless, true);
      if (kLiveOnTop) {
        dialog->setAlwaysOnTop(true);
      } else {
        // Over the main window alone: a file dialog or a browser is another
        // program's window on Linux, and it opens in front of this one. Set
        // off the desktop, where no window is remade and shown too early.
        dialog->removeFromDesktop();
        dialog->setAssociatedComponent(dialogCentre());
        dialog->addToDesktop();
      }
      new DeleteWhenHidden(*dialog);
    }
    showInPlace(*dialog);
    if (modal) dialog->enterModalState(true, nullptr, true);
  }
  if (kLiveOnTop && !kMobile && dialog->isAlwaysOnTop()) new FrontFollower(*dialog);
  if (auto* content = dialog->getContentComponent()) giveOwnTooltips(*content);
  return dialog;
}

void keepWindowPlace(juce::ResizableWindow& window, const juce::String& kind) {
  if (kMobile) return;
  bool placed = false;
  const auto saved = savedDialogBounds("window:" + kind, placed);
  if (!saved.isEmpty() && placed && rememberWindowPlaces()) {
    juce::Array<juce::Rectangle<int>> screens;
    for (const auto& d : juce::Desktop::getInstance().getDisplays().displays) screens.add(d.userArea);
    // A window of a fixed size keeps its own size and takes the place only.
    const auto own = window.getBounds();
    const auto place = window.isResizable() ? saved.withSize(std::max(saved.getWidth(), 120), std::max(saved.getHeight(), 80))
                                            : saved.withSize(own.getWidth(), own.getHeight());
    if (dialogPlaceUsable(place, screens)) window.setBounds(keptOnScreen(place, screens));
  }
  window.addComponentListener(new SizeKeeper("window:" + kind));
}

juce::Point<int> savedCalloutExtra(const juce::String& kind) {
  bool placed = false;
  const auto b = savedDialogBounds("callout:" + kind, placed);
  return {std::max(0, b.getWidth()), std::max(0, b.getHeight())};
}

void saveCalloutExtra(const juce::String& kind, juce::Point<int> extra) {
  saveDialogBounds("callout:" + kind, {0, 0, std::max(0, extra.x), std::max(0, extra.y)});
}

namespace {
bool closingForLoadNow = false;

template <typename Which>
void deleteWindows(Which which) {
  auto& desktop = juce::Desktop::getInstance();
  juce::Array<juce::Component::SafePointer<juce::Component>> open;
  for (int i = desktop.getNumComponents(); --i >= 0;)
    if (auto* c = desktop.getComponent(i); c != nullptr && which(*c)) open.add(c);
  // Deleted after the list is made: each one leaves the desktop's list.
  for (auto& c : open)
    if (auto* window = c.getComponent()) delete window;
}
}  // namespace

bool closingForLoad() { return closingForLoadNow; }

void closeModelessDialogs(bool forLoad, const void* owner) {
  const juce::ScopedValueSetter<bool> why(closingForLoadNow, forLoad);
  deleteWindows([owner](juce::Component& c) {
    return static_cast<bool>(c.getProperties()[kModeless]) && (ownerOf(c) == owner || ownerOf(c) == nullptr);
  });
}

void closeCallOutsOf(const void* owner) {
  auto& desktop = juce::Desktop::getInstance();
  for (int i = desktop.getNumComponents(); --i >= 0;) {
    auto* box = dynamic_cast<juce::CallOutBox*>(desktop.getComponent(i));
    if (box == nullptr || ownerOf(*box) != owner) continue;
    for (auto* c : box->getChildren())
      if (auto* held = dynamic_cast<CallOutPanel*>(c)) held->empty();
    box->exitModalState(0);
    box->setVisible(false);
  }
}

void closeWindowsOf(const void* owner) {
  const juce::ScopedValueSetter<bool> why(closingForLoadNow, true);
  closeCallOutsOf(owner);
  deleteWindows([owner](juce::Component& c) {
    return dynamic_cast<juce::DialogWindow*>(&c) != nullptr && ownerOf(c) == owner;
  });
}

bool closeFrontWindow(juce::Component* mainWindow) {
  auto& desktop = juce::Desktop::getInstance();
  // The desktop lists its windows back to front.
  for (int i = desktop.getNumComponents(); --i >= 0;) {
    auto* window = dynamic_cast<juce::DocumentWindow*>(desktop.getComponent(i));
    if (window == nullptr || window == mainWindow || !window->isVisible()) continue;
    // A window the player may not leave (the load in progress): back does
    // nothing, rather than closing it or the app behind it.
    if (window->getProperties()[kStaysOpen]) return true;
    window->closeButtonPressed();
    return true;
  }
  return false;
}

}  // namespace mp::ui
