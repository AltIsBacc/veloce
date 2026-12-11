#include "Recorder.hpp"
#include "AudioCapture.hpp"
#include <Geode/Geode.hpp>
#include <ctime>

using namespace geode::prelude;

namespace rec {

namespace {
    std::string stamp() {
        char buf[32];
        std::time_t t = std::time(nullptr);
        std::strftime(buf, sizeof(buf), "%Y-%m-%d_%H-%M-%S", std::localtime(&t));
        return buf;
    }
}

std::filesystem::path levelFile(GJGameLevel* level, std::filesystem::path const& root, int start, int end) {
    std::string name = level->m_levelName;
    std::erase_if(name, [](char c) { return c < 32 || std::string_view("<>:\"/\\|?*").contains(c); });
    auto dir = root / fmt::format("{} ({})", name, level->m_levelID.value());
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir / fmt::format("{}_{}-{}.mp4", stamp(), start, end);
}

Recorder& Recorder::get() { static Recorder r; return r; }

void Recorder::toggle() { m_recording ? stop() : start(); }

void Recorder::start(std::filesystem::path outFile) {
    if (m_recording) return;

    auto cfg = loadConfig();
    auto backend = createBackend();
    if (!backend) {
        Notification::create("Recording is not supported on this platform", NotificationIcon::Error)->show();
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(cfg.outDir, ec);

    m_silent = !outFile.empty();
    if (m_silent) cfg.preRollSec = loadAutoRecord().preRoll;
    if (outFile.empty()) outFile = cfg.outDir / fmt::format("rec_{}.mp4", stamp());
    m_file = outFile;
    auto pl = PlayLayer::get();
    m_start = pl ? pl->getCurrentPercentInt() : 0;

    auto& audio = AudioCapture::get();
    if (cfg.audio) {
        cfg.audio = audio.start();
        if (cfg.audio) cfg.audioRate = audio.sampleRate();
        else log::warn("Audio capture unavailable, recording video only");
    }

    if (!backend->start(cfg, outFile)) {
        audio.stop();
        Notification::create("Failed to start recording", NotificationIcon::Error)->show();
        return;
    }

    m_backend = std::move(backend);
    m_pacer.start(cfg.fps);
    if (cfg.audio) audio.markSync();
    m_recording = true;
    if (!m_silent) Notification::create("Recording started", NotificationIcon::Success)->show();
}

void Recorder::stop() {
    if (!m_recording) return;
    m_recording = false;
    AudioCapture::get().stop();
    m_backend->stop(m_pacer.nowUs());
    log::info("Recording stopped, dropped {} frames", m_backend->dropped());
    m_backend.reset();
    if (m_silent) return;
    if (auto pl = PlayLayer::get()) {
        std::error_code ec;
        std::filesystem::rename(m_file, levelFile(pl->m_level, m_file.parent_path(), m_start, pl->getCurrentPercentInt()), ec);
    }
    Notification::create("Recording saved", NotificationIcon::Success)->show();
}

bool Recorder::rotate(std::filesystem::path next) {
    if (!m_recording || !m_silent) return false;
    if (!m_backend->rotate(next, m_pacer.nowUs())) return false;
    m_file = std::move(next);
    auto pl = PlayLayer::get();
    m_start = pl ? pl->getCurrentPercentInt() : 0;
    return true;
}

void Recorder::onFrame() {
    if (!m_recording) return;

    int64_t pts;
    if (!m_pacer.tick(pts)) return;
    m_backend->submit(pts);

    if (!m_backend->ok()) {
        log::error("Backend failed, stopping recording");
        stop();
    }
}

}
