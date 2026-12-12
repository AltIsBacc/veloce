#include <Geode/Geode.hpp>
#include "core/Overlay.hpp"
#include "core/Config.hpp"
#include "core/MediaScan.hpp"
#include "core/Recorder.hpp"

using namespace geode::prelude;

namespace {
    void onFrameRendered() {
        rec::Recorder::get().onFrame();
        rec::Overlay::renderFrame();
    }
}

#include <Geode/modify/CCTouchDispatcher.hpp>

class $modify(RecTouchDispatcher, CCTouchDispatcher) {
    void touches(CCSet* touches, CCEvent* event, unsigned int type) {
        if (rec::Overlay::handleTouches(touches, type)) return;
        CCTouchDispatcher::touches(touches, event, type);
    }
};

#include <Geode/modify/PlayLayer.hpp>

namespace {
    struct Attempt {
        bool on = false, started = false, ended = false, complete = false, canBest = false;
        int start = 0, end = 0, best = 0;
        std::filesystem::path dir;
    } s;

    void endAttempt(int percent, bool complete = false) {
        if (!s.on || s.ended) return;
        s.ended = true;
        s.complete = complete;
        s.end = percent;
        if (!s.started) {
            s.started = true;
            s.start = percent;
        }
    }

    void finish(PlayLayer* pl) {
        if (!s.on) return;
        s.on = false;
        auto& r = rec::Recorder::get();
        if (r.isRecording() && r.isSilent()) r.stop();

        auto pending = s.dir / "pending.mp4";
        std::error_code ec;
        auto cfg = rec::loadAutoRecord();
        bool keep = s.ended && ((s.complete && cfg.saveComplete) || (s.canBest && s.end > s.best && cfg.saveBest) || (cfg.minPercent > 0 && s.end - s.start >= cfg.minPercent));
        log::info("Auto record attempt {}%-{}% best {} ended {} complete {} canBest {} keep {}", s.start, s.end, s.best, s.ended, s.complete, s.canBest, keep);
        if (!keep) {
            std::filesystem::remove(pending, ec);
            return;
        }

        auto dest = rec::levelFile(pl->m_level, s.dir, s.start, s.end);
        std::filesystem::rename(pending, dest, ec);
        if (!ec) rec::scanMedia(dest);
    }

    void begin(PlayLayer* pl) {
        finish(pl);
        auto& r = rec::Recorder::get();
        if (!rec::loadAutoRecord().start || r.isRecording()) return;

        s = {};
        s.dir = rec::loadConfig().outDir;
        s.best = pl->m_level->m_normalPercent.value();
        s.canBest = !pl->m_isPracticeMode && !pl->m_startPosObject;
        r.start(s.dir / "pending.mp4");
        s.on = r.isRecording();
        log::info("Auto record attempt armed best {} canBest {} recording {}", s.best, s.canBest, s.on);
    }
}

class $modify(RecPlayLayer, PlayLayer) {
    void startGame() {
        PlayLayer::startGame();
        if (!s.on) begin(this);
    }

    void resetLevel() {
        endAttempt(getCurrentPercentInt());
        PlayLayer::resetLevel();
        begin(this);
    }

    void postUpdate(float dt) {
        if (s.on && !s.started) {
            s.started = true;
            s.start = getCurrentPercentInt();
        }
        PlayLayer::postUpdate(dt);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        endAttempt(getCurrentPercentInt());
        PlayLayer::destroyPlayer(player, object);
    }

    void levelComplete() {
        endAttempt(100, true);
        PlayLayer::levelComplete();
    }

    void onQuit() {
        endAttempt(getCurrentPercentInt());
        finish(this);
        PlayLayer::onQuit();
    }
};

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
    rec::Overlay::setEnabled(Mod::get()->getSettingValue<bool>("show-button"));
    listenForSettingChanges<bool>("show-button", [](bool enabled) {
        rec::Overlay::setEnabled(enabled);
    });
    listenForKeybindSettingPresses("record-hotkey", [](Keybind const&, bool down, bool repeat, double) {
        if (down && !repeat) rec::Recorder::get().toggle();
        return true;
    });
}
