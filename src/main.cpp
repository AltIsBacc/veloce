#include <Geode/Geode.hpp>
#include "core/RecordButton.hpp"
#include "core/Recorder.hpp"

using namespace geode::prelude;

namespace {
    void onFrameRendered() {
        rec::Recorder::get().onFrame();
        rec::RecordButton::renderFrame();
    }
}

#ifdef GEODE_IS_WINDOWS
#include <Geode/modify/CCEGLView.hpp>

// Grab the finished frame right before it is presented.
class $modify(RecEGLView, CCEGLView) {
    void swapBuffers() {
        onFrameRendered();
        CCEGLView::swapBuffers();
    }
};
#else
#include <Geode/modify/CCDirector.hpp>

// On Android the swap happens in Java after drawScene returns, so the frame is complete here.
class $modify(RecDirector, CCDirector) {
    void drawScene() {
        CCDirector::drawScene();
        onFrameRendered();
    }
};
#endif

$on_mod(Loaded) {
    rec::RecordButton::setEnabled(Mod::get()->getSettingValue<bool>("show-button"));
    listenForSettingChanges<bool>("show-button", [](bool enabled) {
        rec::RecordButton::setEnabled(enabled);
    });
    listenForKeybindSettingPresses("record-hotkey", [](Keybind const&, bool down, bool repeat, double) {
        if (down && !repeat) rec::Recorder::get().toggle();
        return true;
    });
}
