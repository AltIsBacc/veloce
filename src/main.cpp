#include <Geode/Geode.hpp>
#include "core/Overlay.hpp"
#include "core/Config.hpp"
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
        bool on = false, ended = false, complete = false, canBest = false;
        int start = 0, end = 0, best = 0, serial = 0;
        std::filesystem::path dir, file;
    } s;

    void settle(PlayLayer* pl, std::filesystem::path const& file) {
        std::error_code ec;
        auto cfg = rec::loadAutoRecord();
        bool keep = s.ended && ((s.complete && cfg.saveComplete) || (s.canBest && s.end > s.best && cfg.saveBest) || (cfg.minPercent > 0 && s.end - s.start >= cfg.minPercent));
        if (!keep) {
            std::filesystem::remove(file, ec);
            return;
        }

        std::filesystem::rename(file, rec::levelFile(pl->m_level, s.dir, s.start, s.end), ec);
    }

    void finish(PlayLayer* pl) {
        if (!s.on) return;
        s.on = false;
        auto& r = rec::Recorder::get();
        if (r.isRecording() && r.isSilent()) r.stop();
        settle(pl, s.file);
    }

    void arm(PlayLayer* pl) {
        s.ended = s.complete = false;
        s.end = 0;
        s.start = pl->getCurrentPercentInt();
        s.best = pl->m_level->m_normalPercent.value();
        s.canBest = !pl->m_isPracticeMode && !pl->m_startPosObject;
        s.on = true;
    }

    bool roll(PlayLayer* pl) {
        auto& r = rec::Recorder::get();
        if (!s.on || !r.isRecording() || !r.isSilent()) return false;
        auto cfg = rec::loadAutoRecord();
        if (!cfg.start || cfg.preRoll <= 0) return false;

        auto next = s.dir / fmt::format("pending-{}.mp4", ++s.serial);
        if (!r.rotate(next)) return false;
        settle(pl, s.file);
        s.file = next;
        arm(pl);
        return true;
    }

    void begin(PlayLayer* pl) {
        if (roll(pl)) return;
        finish(pl);
        auto& r = rec::Recorder::get();
        if (!rec::loadAutoRecord().start || r.isRecording()) return;

        s = {};
        s.dir = rec::loadConfig().outDir;
        s.file = s.dir / "pending.mp4";
        r.start(s.file);
        if (r.isRecording()) arm(pl);
    }
}

class $modify(RecPlayLayer, PlayLayer) {
    void startGame() {
        PlayLayer::startGame();
        if (!s.on) begin(this);
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        begin(this);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (s.on && !s.ended) {
            s.ended = true;
            s.end = getCurrentPercentInt();
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void levelComplete() {
        if (s.on && !s.ended) {
            s.ended = s.complete = true;
            s.end = 100;
        }
        PlayLayer::levelComplete();
    }

    void onQuit() {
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
