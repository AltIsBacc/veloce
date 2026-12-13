#pragma once
#include "../../../core/Backend.hpp"
#include "../../../core/TaskQueue.hpp"
#include "Encoders.hpp"
#include "FFmpegProcess.hpp"
#include "FrameGrabber.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace rec {
    class FFmpegBackend final : public Backend {
    public:
        ~FFmpegBackend() override { shutdown(); }

        bool start(Config const& cfg, std::filesystem::path const& outFile) override;
        void submit(int64_t ptsUs) override;
        void stop(int64_t endPtsUs) override;
        bool roll(std::filesystem::path const& next, std::function<void()> const& onClosed) override;
        bool ok() const override { return !m_failed; }
        uint64_t dropped() const override { return m_dropped; }
        std::string describe() const override {
            return std::string("FFmpeg ") + m_encoder.name + " " + std::to_string(m_width) + "x" + std::to_string(m_height);
        }

    private:
        static constexpr size_t kMaxClosing = 2;

        struct Segment {
            ~Segment() { finish(); }
            void finish();

            FFmpegProcess proc;
            std::thread audioWriter;
            std::atomic_bool audioQuit = false;
            int audioState = 0;
            bool finished = false;
            std::filesystem::path file;
            std::function<void()> closed;
        };

        struct Item {
            std::vector<uint8_t> data;
            int64_t ptsUs = 0;
            std::shared_ptr<Segment> next;
        };

        std::shared_ptr<Segment> launch(std::filesystem::path const& file, bool audioOwner);
        void switchIfReady(int64_t ptsUs);
        void retire(std::shared_ptr<Segment> seg);
        void writerLoop(std::shared_ptr<Segment> segment);
        void audioLoop(Segment& seg);
        bool writeFrame(Segment& seg, std::vector<uint8_t> const& data);
        void shutdown();

        FrameGrabber m_grabber;
        Config m_cfg;
        EncoderChoice m_encoder;
        int m_width = 0;
        int m_height = 0;

        std::shared_ptr<Segment> m_cur;
        std::shared_ptr<Segment> m_upcoming;
        bool m_rolling = false;
        std::atomic_bool m_rollFailed = false;
        std::mutex m_audioMtx;

        std::thread m_writer;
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

        TaskQueue m_preparer;
        TaskQueue m_closer;
    };
}
