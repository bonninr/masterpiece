// What a file chooser gives back on Android is a document, not a path: its
// bytes are copied in, and a file is written beside and sent to it. A saved
// performance was an empty file there, and a chosen one was never read.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MidiRecorder.h"
#include "../src/mp_ui/Mobile.h"

using mp::test::Category;

class PickedDocumentsTest final : public mp::test::Test {
public:
  PickedDocumentsTest() : Test("functional.ui.picked-documents", Category::Functional) {}

  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getNonexistentChildFile("mp-picked-documents", "", false);
    root.createDirectory();
    const auto theirs = root.getChildFile("theirs"), ours = root.getChildFile("ours");
    theirs.createDirectory();

    // A performance written to a document and read back from it.
    using Take = mp::MidiRecorder::TakeEvent;
    std::vector<Take> events(2);
    events[0].message = juce::MidiMessage::noteOn(2, 60, 0.8f);
    events[1].message = juce::MidiMessage::noteOff(2, 60);
    events[1].seconds = 1.5;
    const auto document = theirs.getChildFile("take 1.mid");
    juce::File handed;
    MP_CHECK(mp::ui::writeToDocument(juce::URL(document), ".mid",
                                     [&](const juce::File& to) {
                                       handed = to;
                                       return mp::MidiRecorder::writeTake(to, events, {}, "Test organ");
                                     }),
             "the performance is written");
    MP_CHECK(handed.hasFileExtension(".mid") && !handed.existsAsFile(), "the file sent from is gone afterwards");
    MP_CHECK(document.getSize() > 0, "the document is not empty");

    const auto copy = mp::ui::copyOfDocument(juce::URL(document), "take 1.mid", ours);
    MP_CHECK(copy.existsAsFile() && copy.hasIdenticalContentTo(document), "the copy is the document's bytes");
    mp::MidiRecorder recorder;
    MP_CHECK(recorder.loadFromFile(copy, {}), "the recorder reads it");
    MP_CHECK(recorder.takeEvents().size() == 2, "with both its events");

    // The same document again makes no second copy; another of that name does.
    MP_CHECK(mp::ui::copyOfDocument(juce::URL(document), "take 1.mid", ours) == copy, "picked again: the same copy");
    const auto other = theirs.getChildFile("other.mid");
    other.replaceWithText("something else");
    const auto second = mp::ui::copyOfDocument(juce::URL(other), "take 1.mid", ours);
    MP_CHECK(second.existsAsFile() && second != copy, "another document of that name has its own copy");
    MP_CHECK(copy.hasIdenticalContentTo(document), "and the first copy stays as it was");
    MP_CHECK(ours.getNumberOfChildFiles(juce::File::findFiles) == 2, "no part files are left");

    // The ending goes after the whole name, and a file the chooser did not
    // ask about is kept.
    const auto anne = theirs.getChildFile("St. Anne");
    MP_CHECK(mp::ui::withEnding(anne, ".mid") == theirs.getChildFile("St. Anne.mid"), "a name with a point is kept whole");
    MP_CHECK(mp::ui::withEnding(document, ".mid") == document, "a name with the ending stays");
    theirs.getChildFile("St. Anne.mid").replaceWithText("the first");
    const auto next = mp::ui::withEnding(anne, ".mid");
    MP_CHECK(!next.exists() && next.hasFileExtension(".mid") && next.getFileName().startsWith("St. Anne"),
             "a second one takes a name of its own: " + next.getFileName().toStdString());

    // Failures are told.
    MP_CHECK(!mp::ui::writeToDocument(juce::URL(theirs.getChildFile("no.mid")), ".mid",
                                      [](const juce::File&) { return false; }),
             "nothing written is a failure");
    MP_CHECK(!theirs.getChildFile("no.mid").existsAsFile(), "and leaves no empty document");
    MP_CHECK(mp::ui::copyOfDocument(juce::URL(theirs.getChildFile("gone.mid")), "gone.mid", ours) == juce::File(),
             "a document that is not there gives nothing");
    root.deleteRecursively();
  }
};

static PickedDocumentsTest pickedDocumentsTest;

#endif
