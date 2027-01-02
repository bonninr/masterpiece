// A load from the moment it is asked for: the program counts as loading before
// the loader's thread has begun, a Cancel pressed that early holds, and an
// organ asked for from elsewhere closes the dialog open here.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_ui/Ui.h"

namespace {

using mp::test::Category;
using mp::test::Hands;
using mp::test::SmallOrgan;

class CancelBeforeStartTest final : public mp::test::Test {
public:
  CancelBeforeStartTest() : Test("functional.loading.cancel-before-start", Category::Functional) {}
  void run() override {
    const SmallOrgan first("mp-announced-first", 1, 7140), second("mp-announced-second", 1, 7141);
    Hands h(first.odf);
    auto& p = h.proc;
    const int loads = p.organLoads();
    p.announceLoad();
    MP_CHECK(p.organLoading() && p.organLoads() == loads, "the load counts from the moment it is asked for");
    p.cancelLoad();
    const auto r = p.loadOrgan(second.odf, 0, false);
    MP_CHECK(!r.ok && r.error == "cancelled", "a Cancel pressed before it began ends it: " + r.error);
    MP_CHECK(!p.organLoading() && p.organLoads() == loads + 1, "and it is over");

    p.announceLoad();
    MP_CHECK(p.loadOrgan(second.odf, 0, false).ok, "the next load is not cancelled");
    MP_CHECK(!p.organLoading() && p.loadedOrganFile() == second.odf, "and its organ is there");
  }
};
CancelBeforeStartTest g_cancelBeforeStart;

class LoadFromAfarTest final : public mp::test::Test {
public:
  LoadFromAfarTest() : Test("functional.ui.load-from-afar", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const SmallOrgan first("mp-afar-first", 1, 7142), second("mp-afar-second", 1, 7143);
    Hands h(first.odf);
    mp::ui::MasterpieceEditor editor(h.proc);
    editor.setSize(1000, 700);
    editor.organLoadedForTest();
    const auto modal = [] { return juce::ModalComponentManager::getInstance()->getNumModalComponents(); };
    const int before = modal();
    juce::AlertWindow question("Clear the recording?", "This recording has not been saved.", juce::MessageBoxIconType::NoIcon);
    question.enterModalState(false);
    MP_CHECK(modal() == before + 1, "a question is open");
    editor.loadFromAfar(second.odf);
    MP_CHECK(modal() == before, "an organ asked for from elsewhere closes it first");
  }
};
LoadFromAfarTest g_loadFromAfar;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
