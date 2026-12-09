// A GrandOrgue definition saved gzip-compressed opens as the plain one does
// (#1572): GrandOrgue reads both, and some sets ship the packed one.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_core/GrandOrgueImport.h"

#include <juce_core/juce_core.h>

#include <string>

using mp::test::Category;

static std::string oneLine(std::string s) {
  for (char& c : s)
    if (c == '\n' || c == '\r') c = ' ';
  return s;
}

class GrandOrgueGzipTest final : public mp::test::Test {
public:
  GrandOrgueGzipTest() : Test("functional.load.grandorgue-gzip", Category::Functional) {}

  void run() override {
    const juce::String text =
        "[Organ]\r\nChurchName=Packed\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfWindchestGroups=1\r\n"
        "[WindchestGroup001]\r\nName=Main\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=3\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
        "NumberOfAccessibleKeys=3\r\nNumberOfStops=1\r\nStop001=001\r\n"
        "[Stop001]\r\nName=Principal 8\r\nNumberOfLogicalPipes=3\r\nNumberOfAccessiblePipes=3\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=001\r\nPipe001=P\\036.wav\r\n"
        "Pipe002=P\\037.wav\r\nPipe003=P\\038.wav\r\n";
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-go-gzip");
    root.deleteRecursively();
    root.createDirectory();
    // One file, plain and then packed: the converted organ carries its path.
    const juce::File organ = root.getChildFile("Organ.organ");
    const auto utf8 = text.toStdString();
    organ.replaceWithData(utf8.data(), utf8.size());
    const auto a = mp::convertGrandOrgue(organ.getFullPathName().toStdString());
    organ.deleteFile();
    {
      juce::FileOutputStream out(organ);
      juce::GZIPCompressorOutputStream gz(out, 9, juce::GZIPCompressorOutputStream::windowBitsGZIP);
      gz.write(utf8.data(), utf8.size());
    }
    juce::MemoryBlock head;
    organ.loadFileAsData(head);
    MP_CHECK(head.getSize() > 2 && static_cast<uint8_t>(head[0]) == 0x1f && static_cast<uint8_t>(head[1]) == 0x8b,
             "the packed file starts with the gzip mark");
    const auto b = mp::convertGrandOrgue(organ.getFullPathName().toStdString());
    MP_CHECK(a.ok, "the plain definition opens: " + a.error);
    MP_CHECK(b.ok, "the packed definition opens: " + b.error);
    MP_CHECK(b.xml.find("Principal 8") != std::string::npos, "the packed definition's stop is read");
    size_t at = 0;
    while (at < a.xml.size() && at < b.xml.size() && a.xml[at] == b.xml[at]) ++at;
    MP_CHECK(a.xml == b.xml, "both give the same organ; they part at " + std::to_string(at) + ": " +
                                 oneLine(a.xml.substr(at > 60 ? at - 60 : 0, 160)) + " | " +
                                 oneLine(b.xml.substr(at > 60 ? at - 60 : 0, 160)));
    root.deleteRecursively();
  }
};
static GrandOrgueGzipTest g_grandOrgueGzip;

#endif
