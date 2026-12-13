#pragma once
#include "../../core/Backend.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct AMediaCodec;
struct AMediaFormat;
struct AMediaMuxer;
struct ANativeWindow;

namespace rec {
    class MediaCodecBackend final : public Backend {
    public:
        ~MediaCodecBackend() override { release(); }

        bool start(Config const& cfg, std::filesystem::path const& outFile) override;
        void submit(int64_t ptsUs) override;
        void stop(int64_t endPtsUs) override;
        bool roll(std::filesystem::path const& next, std::function<void()> const& onClosed) override;
        bool detachable() const override { return true; }
        bool ok() const override { return !m_failed; }
        uint64_t dropped() const override { return m_dropped; }
        std::string describe() const override { return "MediaCodec " + std::to_string(m_encW) + "x" + std::to_string(m_encH); }

    private:
        bool openCodec(Config const& cfg, int w, int h, bool highProfile);
        bool openGl();
        void closeGl();
        void renderLoop();
        void stopRender();
        void drainLoop();
        bool openAudio(int sampleRate);
        void audioLoop();
        void disableAudio();
        void release();

        static constexpr size_t kSlots = 3;

        struct Slot {
            unsigned tex = 0;
            void* acquire = nullptr;
            void* release = nullptr;
            int64_t ptsUs = 0;
            bool filled = false;
        };

        struct PendingSample {
            int track = -1;
            std::vector<uint8_t> data;
            int64_t ptsUs = 0;
            uint32_t flags = 0;
        };

        struct Segment {
            AMediaMuxer* muxer = nullptr;
            int fd = -1;
            int videoTrack = -1;
            int audioTrack = -1;
            bool started = false;
            int64_t baseUs = 0;
            std::vector<PendingSample> pending;
            std::function<void()> closed;
        };

        bool openSegment(Segment& seg, std::filesystem::path const& file);
        void closeSegment(Segment& seg);
        void closeLoop();
        void retire(std::unique_ptr<Segment> seg);
        bool ensureTrackLocked(Segment& seg, bool audio);
        void startIfReadyLocked(Segment& seg);
        void emitLocked(Segment& seg, bool audio, uint8_t const* data, int32_t size, int64_t ptsUs, uint32_t flags);
        void routeAudioLocked(uint8_t const* data, int32_t size, int64_t ptsUs, uint32_t flags);
        void flushHoldLocked();
        bool switchLocked(int64_t ptsUs);
        void writeSample(bool audio, uint8_t const* data, int32_t offset, int32_t size, int64_t ptsUs, uint32_t flags);
        void requestSync();

        AMediaCodec* m_codec = nullptr;
        ANativeWindow* m_window = nullptr;
        AMediaCodec* m_audioCodec = nullptr;
        int m_audioRate = 48000;
        bool m_audioOn = false;
        std::mutex m_muxMtx;
        std::unique_ptr<Segment> m_cur;
        std::unique_ptr<Segment> m_next;
        std::unique_ptr<Segment> m_old;
        std::vector<PendingSample> m_hold;
        int64_t m_switchUs = 0;
        void* m_signalEos = nullptr;
        void* m_setParams = nullptr;

        std::thread m_closer;
        std::mutex m_closeMtx;
        std::condition_variable m_closeCv;
        std::deque<std::unique_ptr<Segment>> m_closeQueue;
        bool m_closeQuit = false;

        void* m_dpy = nullptr;
        void* m_ctx = nullptr;
        void* m_surf = nullptr;
        void* m_gameCtx = nullptr;
        bool m_hasFence = false;
        bool m_hasWait = false;
        unsigned m_vbo = 0;
        unsigned m_program = 0;
        std::array<Slot, kSlots> m_slots;
        size_t m_prod = 0;
        uint32_t m_frameNo = 0;
        bool m_sizeOk = true;
        std::mutex m_frameMtx;
        std::condition_variable m_frameCv;
        bool m_renderStop = false;
        int m_texLoc = -1;
        int m_posLoc = -1;
        int m_srcW = 0, m_srcH = 0;
        int m_encW = 0, m_encH = 0;

        std::thread m_render;
        std::thread m_drain;
        std::thread m_audioThread;
        std::atomic_bool m_stopping = false;
        std::atomic_bool m_failed = false;
        std::atomic<uint64_t> m_dropped = 0;
        std::atomic<int64_t> m_deadlineMs = 0;
    };
}
