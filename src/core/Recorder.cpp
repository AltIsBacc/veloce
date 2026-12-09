#include "Recorder.hpp"
#include <Geode/Geode.hpp>
#include <ctime>

using namespace geode::prelude;

namespace rec {

Recorder& Recorder::get() { static Recorder r; return r; }

void Recorder::toggle() { m_recording ? stop() : start(); }

void Recorder::start() {
    if (m_recording) return;

    auto cfg = loadConfig();
    auto backend = createBackend();
    if (!backend) {
        Notification::create("Recording is not supported on this platform", NotificationIcon::Error)->show();
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(cfg.outDir, ec);

    char stamp[32];
    std::time_t t = std::time(nullptr);
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", std::localtime(&t));
    auto outFile = cfg.outDir / fmt::format("rec_{}.mp4", stamp);

    if (!backend->start(cfg, outFile)) {
        Notification::create("Failed to start recording", NotificationIcon::Error)->show();
        return;
    }

    m_backend = std::move(backend);
    m_pacer.start(cfg.fps);
    m_recording = true;
    Notification::create("Recording started", NotificationIcon::Success)->show();
}

void Recorder::stop() {
    if (!m_recording) return;
    m_recording = false;
    m_backend->stop(m_pacer.nowUs());
    log::info("Recording stopped, dropped {} frames", m_backend->dropped());
    m_backend.reset();
    Notification::create("Recording saved", NotificationIcon::Success)->show();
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
