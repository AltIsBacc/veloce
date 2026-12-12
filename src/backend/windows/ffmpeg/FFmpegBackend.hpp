#pragma once
#include "../../../core/Backend.hpp"
#include "FFmpegProcess.hpp"
#include "FrameGrabber.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace rec {
    class FFmpegBackend final : public Backend {
    public:
        ~FFmpegBackend() override {
            m_audioQuit = true;
            shutdown();
        }

        bool start(Config const& cfg, std::filesystem::path const& outFile) override;
        void submit(int64_t ptsUs) override;
        void stop(int64_t endPtsUs) override;
        bool ok() const override { return !m_failed; }
        uint64_t dropped() const override { return m_dropped; }

    private:
        struct Item {
            std::vector<uint8_t> data;
            int64_t ptsUs = 0;
        };

        void writerLoop();
        void audioLoop();
        bool writeFrame(std::vector<uint8_t> const& data);
        void shutdown();

        FrameGrabber m_grabber;
        FFmpegProcess m_ff;

        std::thread m_writer;
        std::thread m_audioWriter;
        std::atomic_bool m_audioQuit = false;
        std::mutex m_mtx;
        std::condition_variable m_cv;
        std::deque<Item> m_queue;
        std::vector<std::vector<uint8_t>> m_pool;
        size_t m_maxQueue = 8;
        bool m_quit = false;
        int64_t m_endSlot = 0;

        int64_t m_intervalUs = 16'666;
        std::atomic_bool m_failed = false;
        std::atomic<uint64_t> m_dropped = 0;
        bool m_started = false;
    };
}
