#pragma once
#include "../../core/Backend.hpp"
#include <atomic>
#include <thread>

struct AMediaCodec;
struct AMediaMuxer;
struct ANativeWindow;

namespace rec {
    class MediaCodecBackend final : public Backend {
    public:
        ~MediaCodecBackend() override { release(); }

        bool start(Config const& cfg, std::filesystem::path const& outFile) override;
        void submit(int64_t ptsUs) override;
        void stop(int64_t endPtsUs) override;
        bool ok() const override { return !m_failed; }

    private:
        bool openCodec(Config const& cfg, int w, int h, bool highProfile);
        bool openGl();
        void closeGl();
        void drainLoop();
        void release();

        AMediaCodec* m_codec = nullptr;
        AMediaMuxer* m_muxer = nullptr;
        ANativeWindow* m_window = nullptr;
        int m_fd = -1;
        int m_track = -1;
        void* m_signalEos = nullptr;

        void* m_dpy = nullptr;
        void* m_ctx = nullptr;
        void* m_surf = nullptr;
        void* m_gameCtx = nullptr;
        bool m_hasFence = false;
        unsigned m_program = 0;
        unsigned m_tex = 0;
        int m_texLoc = -1;
        int m_posLoc = -1;
        int m_srcW = 0, m_srcH = 0;
        int m_encW = 0, m_encH = 0;

        std::thread m_drain;
        std::atomic_bool m_stopping = false;
        std::atomic_bool m_failed = false;
        std::atomic<int64_t> m_deadlineMs = 0;
    };
}
