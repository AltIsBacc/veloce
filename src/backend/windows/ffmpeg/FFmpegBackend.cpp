#include "FFmpegBackend.hpp"
#include "Encoders.hpp"
#include "../../../core/AudioCapture.hpp"
#include <Geode/Geode.hpp>
#include <chrono>
#include <filesystem>
#include <utility>

using namespace geode::prelude;

namespace rec {

void FFmpegBackend::Segment::finish() {
    if (finished) return;
    finished = true;
    proc.closeInput();
    audioQuit = true;
    if (audioWriter.joinable()) {
        for (int i = 0; i < 300 && !proc.audioConnected(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        proc.unblockAudio();
        audioWriter.join();
    }
    proc.close();
}

std::shared_ptr<FFmpegBackend::Segment> FFmpegBackend::launch(std::filesystem::path const& file, bool audioOwner) {
    auto seg = std::make_shared<Segment>();
    seg->file = file;
    seg->audioState = audioOwner ? 1 : 0;

    std::vector<std::string> args = {
        "-hide_banner", "-loglevel", "warning", "-y",
        "-f", "rawvideo", "-pix_fmt", "rgba",
        "-s", fmt::format("{}x{}", m_width, m_height),
        "-framerate", std::to_string(m_cfg.fps),
        "-i", "-",
    };

    std::string audioPipe;
    if (m_cfg.audio) audioPipe = seg->proc.createAudioPipe();
    if (!audioPipe.empty()) {
        args.insert(args.end(), {
            "-thread_queue_size", "1024",
            "-f", "f32le", "-ar", std::to_string(m_cfg.audioRate), "-ac", std::to_string(AudioCapture::kChannels),
            "-i", audioPipe,
        });
    }

    args.insert(args.end(), {"-vf", "vflip,format=yuv420p", "-c:v", m_encoder.name});
    args.insert(args.end(), m_encoder.args.begin(), m_encoder.args.end());
    if (!audioPipe.empty()) args.insert(args.end(), {"-c:a", "aac", "-b:a", "192k"});
    args.insert(args.end(), {"-movflags", "+faststart", file.string()});

    if (!seg->proc.start(m_cfg.ffmpeg, args)) return nullptr;
    if (!audioPipe.empty()) {
        seg->audioWriter = std::thread([this, raw = seg.get()] { audioLoop(*raw); });
    }
    return seg;
}

bool FFmpegBackend::start(Config const& cfg, std::filesystem::path const& outFile) {
    auto size = CCDirector::get()->getOpenGLView()->getFrameSize();
    m_width = (int)size.width & ~1;
    m_height = (int)size.height & ~1;
    m_cfg = cfg;
    m_encoder = pickEncoder(cfg.ffmpeg, cfg.encoder, cfg.codec, cfg.bitrateMbps);

    m_cur = launch(outFile, true);
    if (!m_cur) {
        Notification::create("Failed to start ffmpeg (check path)", NotificationIcon::Error)->show();
        return false;
    }
    if (!m_grabber.init(m_width, m_height)) {
        m_cur.reset();
        return false;
    }

    m_intervalUs = 1'000'000 / cfg.fps;
    m_dropped = 0;
    m_failed = false;
    m_quit = false;
    m_endSlot = 0;
    m_queue.clear();
    m_upcoming.reset();
    m_rolling = false;
    m_rollFailed = false;
    m_started = true;
    m_writer = std::thread([this, seg = m_cur] { writerLoop(seg); });
    return true;
}

bool FFmpegBackend::roll(std::filesystem::path const& next, std::function<void()> const& onClosed) {
    if (!m_started || m_failed || m_rolling || !m_cur || m_closer.outstanding() >= kMaxClosing) return false;
    m_rolling = true;
    m_cur->closed = onClosed;
    m_preparer.post([this, next] {
        auto seg = launch(next, false);
        std::lock_guard l(m_mtx);
        if (seg) m_upcoming = std::move(seg);
        else m_rollFailed = true;
    });
    return true;
}

void FFmpegBackend::switchIfReady(int64_t ptsUs) {
    std::shared_ptr<Segment> previous;
    {
        std::lock_guard l(m_mtx);
        if (!m_upcoming) return;
        previous = std::move(m_cur);
        m_cur = std::move(m_upcoming);
        Item marker;
        marker.ptsUs = ptsUs;
        marker.next = m_cur;
        m_queue.push_back(std::move(marker));
    }
    m_rolling = false;
    {
        std::lock_guard l(m_audioMtx);
        if (previous) previous->audioState = 2;
        m_cur->audioState = 1;
    }
    m_cv.notify_one();
}

void FFmpegBackend::retire(std::shared_ptr<Segment> seg) {
    m_closer.post([seg = std::move(seg)] {
        seg->finish();
        if (seg->closed) std::exchange(seg->closed, nullptr)();
    });
}

void FFmpegBackend::submit(int64_t ptsUs) {
    if (m_rollFailed) {
        log::error("Cannot start ffmpeg for the next recording");
        m_failed = true;
        return;
    }
    switchIfReady(ptsUs);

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
    m_preparer.drain();
    std::shared_ptr<Segment> unused;
    {
        std::lock_guard l(m_mtx);
        m_quit = true;
        unused = std::move(m_upcoming);
    }
    m_cv.notify_all();
    if (m_writer.joinable()) m_writer.join();
    if (unused) {
        unused->finish();
        std::error_code ec;
        std::filesystem::remove(unused->file, ec);
        unused.reset();
    }
    if (m_cur) m_cur->finish();
    m_closer.drain();
    m_cur.reset();
    m_grabber.shutdown();
}

bool FFmpegBackend::writeFrame(Segment& seg, std::vector<uint8_t> const& data) {
    if (seg.proc.write(data.data(), data.size())) return true;
    log::error("ffmpeg pipe closed unexpectedly");
    m_failed = true;
    return false;
}

void FFmpegBackend::audioLoop(Segment& seg) {
    constexpr size_t kChunk = 1024;
    auto& capture = AudioCapture::get();
    if (!seg.proc.connectAudio()) return;

    std::vector<float> pcm(kChunk * AudioCapture::kChannels);
    while (true) {
        bool live = capture.active();
        size_t n = 0;
        int state;
        {
            std::lock_guard l(m_audioMtx);
            state = seg.audioState;
            if (state == 1) n = capture.read(pcm.data(), kChunk);
        }
        if (n) {
            if (!seg.proc.writeAudio(reinterpret_cast<uint8_t const*>(pcm.data()), n * AudioCapture::kChannels * sizeof(float))) break;
            continue;
        }
        if (state == 2 || seg.audioQuit || (state == 1 && !live)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    seg.proc.finishAudio(true);
}

// ffmpeg reads constant-fps rawvideo, so gaps in capture time are filled by holding the previous frame.
void FFmpegBackend::writerLoop(std::shared_ptr<Segment> cur) {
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

        if (item.next) {
            if (!last.empty()) {
                for (int64_t s = lastSlot + 1; s < item.ptsUs / m_intervalUs; ++s) {
                    if (!writeFrame(*cur, last)) return;
                }
            }
            retire(std::move(cur));
            cur = std::move(item.next);
            if (!last.empty()) {
                std::lock_guard l(m_mtx);
                m_pool.push_back(std::move(last));
            }
            last.clear();
            lastSlot = -1;
            continue;
        }

        int64_t slot = item.ptsUs / m_intervalUs;
        if (lastSlot < 0) lastSlot = slot - 1;
        if (slot <= lastSlot) {
            std::lock_guard l(m_mtx);
            m_pool.push_back(std::move(item.data));
            continue;
        }

        bool good = true;
        for (int64_t s = lastSlot + 1; s < slot && good; ++s) good = writeFrame(*cur, last);
        if (!good || !writeFrame(*cur, item.data)) return;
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
        if (!writeFrame(*cur, last)) return;
    }
}

}
