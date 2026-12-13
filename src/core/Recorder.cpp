#include "Recorder.hpp"
#include "AudioCapture.hpp"
#include "Clips.hpp"
#include "MediaScan.hpp"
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

std::filesystem::path clipFile(GJGameLevel* level, std::filesystem::path const& root, std::string const& folder) {
    auto dir = root;
    if (level) {
        std::string name = level->m_levelName;
        std::erase_if(name, [](char c) { return c < 32 || std::string_view("<>:\"/\\|?*").contains(c); });
        dir /= fmt::format("{} ({})", name, level->m_levelID.value());
    }
    dir /= folder;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir / fmt::format("{}.mp4", stamp());
}

Recorder& Recorder::get() { static Recorder r; return r; }

Recorder::~Recorder() {
    if (m_teardown.joinable()) m_teardown.join();
}

void Recorder::toggle() { m_recording ? stop() : start(); }

RecorderStats Recorder::stats() const {
    if (!m_recording) return {m_encoder, m_lastDropped, 0};
    return {m_encoder, m_backend->dropped(), m_captureFps};
}

void Recorder::start(std::filesystem::path outFile) {
    if (m_recording) return;
    if (m_teardown.joinable()) m_teardown.join();

    auto cfg = loadConfig();
    auto backend = createBackend();
    if (!backend) {
        Notification::create("Recording is not supported on this platform", NotificationIcon::Error)->show();
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(cfg.outDir, ec);

    m_silent = !outFile.empty();
    if (outFile.empty()) outFile = cfg.outDir / fmt::format("rec_{}.mp4", stamp());
    m_file = outFile;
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
    m_encoder = m_backend->describe();
    m_fpsSinceUs = 0;
    m_fpsFrames = 0;
    m_captureFps = 0;
    m_pacer.start(cfg.fps);
    if (cfg.audio) audio.markSync();
    m_recording = true;
    if (!m_silent) Notification::create("Recording started", NotificationIcon::Success)->show();
}

void Recorder::roll(std::filesystem::path next, std::function<void()> onClosed) {
    if (!m_recording) return;
    if (m_silent && m_backend->roll(next, onClosed)) {
        m_file = next;
        return;
    }
    stop(std::move(onClosed));
    start(next);
}

void Recorder::stop(std::function<void()> onClosed) {
    if (!m_recording) return;
    m_recording = false;
    AudioCapture::get().stop();
    int64_t end = m_pacer.nowUs();
    m_lastDropped = m_backend->dropped();
    if (m_silent && m_backend->detachable()) {
        m_teardown = std::thread([backend = std::move(m_backend), end, onClosed = std::move(onClosed)] {
            backend->stop(end);
            log::info("Recording stopped, dropped {} frames", backend->dropped());
            if (onClosed) onClosed();
        });
        return;
    }
    m_backend->stop(end);
    m_lastDropped = m_backend->dropped();
    log::info("Recording stopped, dropped {} frames", m_lastDropped);
    m_backend.reset();
    if (m_silent) {
        if (onClosed) onClosed();
        return;
    }
    auto saved = m_file;
    auto pl = PlayLayer::get();
    auto dest = freeName(clipFile(pl ? pl->m_level : nullptr, m_file.parent_path(), "manual"));
    std::error_code renameError;
    std::filesystem::rename(m_file, dest, renameError);
    if (!renameError) saved = dest;
    scanMedia(saved);
    Notification::create("Recording saved", NotificationIcon::Success)->show();
}

void Recorder::onFrame() {
    if (!m_recording) return;

    int64_t pts;
    if (!m_pacer.tick(pts)) return;
    m_backend->submit(pts);

    ++m_fpsFrames;
    if (int64_t span = pts - m_fpsSinceUs; span >= 1'000'000) {
        m_captureFps = (int)((m_fpsFrames * 1'000'000LL + span / 2) / span);
        m_fpsFrames = 0;
        m_fpsSinceUs = pts;
    }

    if (!m_backend->ok()) {
        log::error("Backend failed, stopping recording");
        stop();
    }
}

}
