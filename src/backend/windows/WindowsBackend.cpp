#include "WindowsBackend.hpp"
#include "ffmpeg/FFmpegBackend.hpp"
#include "mediafoundation/MediaFoundationBackend.hpp"
#include <Geode/Geode.hpp>

using namespace geode::prelude;

namespace rec {

bool WindowsBackend::start(Config const& cfg, std::filesystem::path const& outFile) {
    auto mf = std::make_unique<MediaFoundationBackend>();
    if (mf->start(cfg, outFile)) {
        m_active = std::move(mf);
        log::info("Using Media Foundation GPU backend");
        return true;
    }

    log::info("Media Foundation GPU backend unavailable; falling back to FFmpeg");
    auto ffmpeg = std::make_unique<FFmpegBackend>();
    if (!ffmpeg->start(cfg, outFile)) return false;
    m_active = std::move(ffmpeg);
    return true;
}

void WindowsBackend::submit(int64_t ptsUs) {
    if (m_active) m_active->submit(ptsUs);
}

void WindowsBackend::stop(int64_t endPtsUs) {
    if (m_active) m_active->stop(endPtsUs);
}

bool WindowsBackend::roll(std::filesystem::path const& next, std::function<void()> const& onClosed) {
    return m_active && m_active->roll(next, onClosed);
}

bool WindowsBackend::ok() const {
    return !m_active || m_active->ok();
}

uint64_t WindowsBackend::dropped() const {
    return m_active ? m_active->dropped() : 0;
}

std::string WindowsBackend::describe() const {
    return m_active ? m_active->describe() : std::string{};
}

}
