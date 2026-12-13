#include <algorithm>
#include <functional>
#include <Geode/Geode.hpp>
#include "core/Overlay.hpp"
#include "core/Clips.hpp"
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
        bool on = false, started = false, complete = false, canBest = false;
        int start = 0, end = 0, best = 0;
        std::filesystem::path dir, file;
    } s;

    int s_serial = 0;

    std::function<void()> settle(PlayLayer* pl) {
        auto pending = s.file;
        auto cfg = rec::loadAutoRecord();
        bool keep = s.started && ((s.complete && cfg.saveComplete) || (s.canBest && s.end > s.best && cfg.saveBest) || (cfg.minPercent > 0 && s.end - s.start >= cfg.minPercent));
        log::info("Auto record attempt {}%-{}% best {} complete {} canBest {} minPercent {} keep {}", s.start, s.end, s.best, s.complete, s.canBest, cfg.minPercent, keep);
        if (!keep) {
            return [pending] {
                std::error_code ec;
                std::filesystem::remove(pending, ec);
            };
        }

        auto target = rec::clipFile(pl->m_level, s.dir, rec::rangeFolder(s.start, s.end));
        int keepLast = cfg.keepLast;
        Notification::create("Recording saved", NotificationIcon::Success)->show();
        return [pending, target, keepLast] {
            auto dest = rec::freeName(target);
            std::error_code ec;
            std::filesystem::rename(pending, dest, ec);
            if (ec) {
                log::error("Cannot save {}: {}", dest.string(), ec.message());
                return;
            }
            log::info("Auto record saved {}", dest.string());
            rec::scanMedia(dest);
            for (auto const& old : rec::trimClips(dest, keepLast)) {
                log::info("Auto record removed {}", old.string());
                rec::scanMedia(old);
            }
        };
    }

    void arm(PlayLayer* pl) {
        s = {};
        s.dir = rec::loadConfig().outDir;
        s.best = pl->m_level->m_normalPercent.value();
        s.canBest = !pl->m_isPracticeMode && !pl->m_startPosObject;
        s.file = s.dir / fmt::format("pending_{}.mp4", ++s_serial);
    }

    void finish(PlayLayer* pl) {
        if (!s.on) return;
        s.on = false;
        auto& r = rec::Recorder::get();
        auto closed = settle(pl);
        if (r.isRecording() && r.isSilent()) r.stop(std::move(closed));
        else closed();
    }

    void begin(PlayLayer* pl) {
        auto& r = rec::Recorder::get();
        if (!rec::loadAutoRecord().start) {
            finish(pl);
            return;
        }

        if (s.on && r.isRecording() && r.isSilent()) {
            auto closed = settle(pl);
            arm(pl);
            r.roll(s.file, std::move(closed));
            s.on = r.isRecording();
            log::info("Auto record attempt rolled best {} canBest {} recording {}", s.best, s.canBest, s.on);
            return;
        }

        finish(pl);
        if (r.isRecording()) return;

        arm(pl);
        r.start(s.file);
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
        PlayLayer::resetLevel();
        begin(this);
    }

    void postUpdate(float dt) {
        if (s.on && !s.started) {
            s.started = true;
            s.start = getCurrentPercentInt();
        }
        PlayLayer::postUpdate(dt);
        if (s.on) s.end = std::max(s.end, getCurrentPercentInt());
    }

    void levelComplete() {
        if (s.on) {
            s.complete = true;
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
    rec::initConfig();
    rec::Overlay::setEnabled(Mod::get()->getSettingValue<bool>("show-button"));
    listenForSettingChanges<bool>("show-button", [](bool enabled) {
        rec::Overlay::setEnabled(enabled);
    });
    listenForKeybindSettingPresses("record-hotkey", [](Keybind const&, bool down, bool repeat, double) {
        if (down && !repeat) rec::Recorder::get().toggle();
        return true;
    });
}
