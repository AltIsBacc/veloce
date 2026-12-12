#include "FFmpegBackend.hpp"
#include "Encoders.hpp"
#include "../../../core/AudioCapture.hpp"
#include <Geode/Geode.hpp>
#include <chrono>

using namespace geode::prelude;

namespace rec {

bool FFmpegBackend::start(Config const& cfg, std::filesystem::path const& outFile) {
    auto size = CCDirector::get()->getOpenGLView()->getFrameSize();
    int w = (int)size.width & ~1, h = (int)size.height & ~1;

    auto enc = pickEncoder(cfg.ffmpeg, cfg.encoder, cfg.codec, cfg.bitrateMbps);

    std::vector<std::string> args = {
        "-hide_banner", "-loglevel", "warning", "-y",
        "-f", "rawvideo", "-pix_fmt", "rgba",
        "-s", fmt::format("{}x{}", w, h),
        "-framerate", std::to_string(cfg.fps),
        "-i", "-",
    };

    std::string audioPipe;
    if (cfg.audio) audioPipe = m_ff.createAudioPipe();
    if (!audioPipe.empty()) {
        args.insert(args.end(), {
            "-thread_queue_size", "1024",
            "-f", "f32le", "-ar", std::to_string(cfg.audioRate), "-ac", std::to_string(AudioCapture::kChannels),
            "-i", audioPipe,
        });
    }

    args.insert(args.end(), {"-vf", "vflip,format=yuv420p", "-c:v", enc.name});
    args.insert(args.end(), enc.args.begin(), enc.args.end());
    if (!audioPipe.empty()) args.insert(args.end(), {"-c:a", "aac", "-b:a", "192k"});
    args.insert(args.end(), {"-movflags", "+faststart", outFile.string()});

    if (!m_ff.start(cfg.ffmpeg, args)) {
        Notification::create("Failed to start ffmpeg (check path)", NotificationIcon::Error)->show();
        return false;
    }
    if (!m_grabber.init(w, h)) {
        m_ff.close();
        return false;
    }

    m_intervalUs = 1'000'000 / cfg.fps;
    m_dropped = 0;
    m_failed = false;
    m_quit = false;
    m_endSlot = 0;
    m_queue.clear();
    m_audioQuit = false;
    m_started = true;
    m_writer = std::thread([this] { writerLoop(); });
    if (!audioPipe.empty()) m_audioWriter = std::thread([this] { audioLoop(); });
    return true;
}

void FFmpegBackend::submit(int64_t ptsUs) {
    Item item;
    {
        std::lock_guard l(m_mtx);
        if (!m_pool.empty()) {
            item.data = std::move(m_pool.back());
            m_pool.pop_back();
        }
    }
    if (!m_grabber.grab(item.data, ptsUs, item.ptsUs)) return;

    {
        std::lock_guard l(m_mtx);
        if (m_queue.size() >= m_maxQueue) {
            m_dropped++;
            m_pool.push_back(std::move(item.data));
            return;
        }
        m_queue.push_back(std::move(item));
    }
    m_cv.notify_one();
}

void FFmpegBackend::stop(int64_t endPtsUs) {
    if (!m_started) return;
    {
        std::lock_guard l(m_mtx);
        m_endSlot = endPtsUs / m_intervalUs;
        m_quit = true;
    }
    m_cv.notify_all();
    shutdown();
}

void FFmpegBackend::shutdown() {
    if (!m_started) return;
    m_started = false;
    if (m_writer.joinable()) m_writer.join();
    m_ff.closeInput();
    if (m_audioWriter.joinable()) {
        for (int i = 0; i < 300 && !m_ff.audioConnected(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        m_ff.unblockAudio();
        m_audioWriter.join();
    }
    m_ff.close();
    m_grabber.shutdown();
}

bool FFmpegBackend::writeFrame(std::vector<uint8_t> const& data) {
    if (m_ff.write(data.data(), data.size())) return true;
    log::error("ffmpeg pipe closed unexpectedly");
    m_failed = true;
    return false;
}

void FFmpegBackend::audioLoop() {
    constexpr size_t kChunk = 1024;
    auto& capture = AudioCapture::get();
    if (!m_ff.connectAudio()) return;

    std::vector<float> pcm(kChunk * AudioCapture::kChannels);
    while (true) {
        bool live = capture.active();
        size_t n = capture.read(pcm.data(), kChunk);
        if (n) {
            if (!m_ff.writeAudio(reinterpret_cast<uint8_t const*>(pcm.data()), n * AudioCapture::kChannels * sizeof(float))) break;
            continue;
        }
        if (!live || m_audioQuit) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    m_ff.finishAudio(true);
}

// ffmpeg reads constant-fps rawvideo, so gaps in capture time are filled by holding the previous frame.
void FFmpegBackend::writerLoop() {
    std::vector<uint8_t> last;
    int64_t lastSlot = -1;

    while (true) {
        Item item;
        {
            std::unique_lock l(m_mtx);
            m_cv.wait(l, [&] { return !m_queue.empty() || m_quit; });
            if (m_queue.empty()) break;
            item = std::move(m_queue.front());
            m_queue.pop_front();
        }

        int64_t slot = item.ptsUs / m_intervalUs;
        if (lastSlot < 0) lastSlot = slot - 1;
        if (slot <= lastSlot) {
            std::lock_guard l(m_mtx);
            m_pool.push_back(std::move(item.data));
            continue;
        }

        bool good = true;
        for (int64_t s = lastSlot + 1; s < slot && good; ++s) good = writeFrame(last);
        if (!good || !writeFrame(item.data)) return;
        lastSlot = slot;

        std::lock_guard l(m_mtx);
        if (!last.empty()) m_pool.push_back(std::move(last));
        last = std::move(item.data);
    }

    if (last.empty()) return;
    int64_t endSlot;
    {
        std::lock_guard l(m_mtx);
        endSlot = m_endSlot;
    }
    for (int64_t s = lastSlot + 1; s < endSlot; ++s) {
        if (!writeFrame(last)) return;
    }
}

}
