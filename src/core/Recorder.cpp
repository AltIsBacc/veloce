#include "Recorder.hpp"
#include "AudioCapture.hpp"
#include <Geode/Geode.hpp>
#include <ctime>

using namespace geode::prelude;

namespace rec {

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
    if (outFile.empty()) {
        char stamp[32];
        std::time_t t = std::time(nullptr);
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", std::localtime(&t));
        outFile = cfg.outDir / fmt::format("rec_{}.mp4", stamp);
    }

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
    if (!m_silent) Notification::create("Recording saved", NotificationIcon::Success)->show();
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
