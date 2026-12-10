#include <Geode/Geode.hpp>
#include "core/Overlay.hpp"
#include "core/Recorder.hpp"
#include <ctime>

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
        int start = 0, end = 0, best = 0;
        std::filesystem::path dir;
    } s;

    void finish(PlayLayer* pl) {
        if (!s.on) return;
        s.on = false;
        auto& r = rec::Recorder::get();
        if (r.isRecording() && r.isSilent()) r.stop();

        auto pending = s.dir / "pending.mp4";
        std::error_code ec;
        auto minRun = Mod::get()->getSettingValue<int64_t>("auto-record-min-percent");
        bool keep = s.ended && (s.complete || (s.canBest && s.end > s.best) || s.end - s.start >= minRun);
        if (!keep) {
            std::filesystem::remove(pending, ec);
            return;
        }

        std::string name = pl->m_level->m_levelName;
        std::erase_if(name, [](char c) { return c < 32 || std::string_view("<>:\"/\\|?*").contains(c); });
        auto dir = s.dir / fmt::format("{} ({})", name, pl->m_level->m_levelID.value());
        std::filesystem::create_directories(dir, ec);

        char stamp[32];
        std::time_t t = std::time(nullptr);
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", std::localtime(&t));
        std::filesystem::rename(pending, dir / fmt::format("{}_{}-{}.mp4", stamp, s.start, s.end), ec);
    }

    void begin(PlayLayer* pl) {
        finish(pl);
        auto& r = rec::Recorder::get();
        if (!Mod::get()->getSettingValue<bool>("auto-record") || r.isRecording()) return;

        s = {};
        s.dir = rec::loadConfig().outDir;
        s.start = pl->getCurrentPercentInt();
        s.best = pl->m_level->m_normalPercent.value();
        s.canBest = !pl->m_isPracticeMode && !pl->m_startPosObject;
        r.start(s.dir / "pending.mp4");
        s.on = r.isRecording();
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
