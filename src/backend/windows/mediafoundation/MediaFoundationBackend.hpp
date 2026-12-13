#pragma once
#include "../../../core/Backend.hpp"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>

namespace rec {
    class MediaFoundationBackend final : public Backend {
    public:
        MediaFoundationBackend();
        ~MediaFoundationBackend() override;

        bool start(Config const& cfg, std::filesystem::path const& outFile) override;
        void submit(int64_t ptsUs) override;
        void stop(int64_t endPtsUs) override;
        bool roll(std::filesystem::path const& next, std::function<void()> const& onClosed) override;
        bool ok() const override { return !m_failed; }
        uint64_t dropped() const override { return m_dropped; }
        std::string describe() const override;

    private:
        struct State;
        void release(bool finalize);

        std::unique_ptr<State> m_state;
        std::atomic_bool m_failed = false;
        std::atomic<uint64_t> m_dropped = 0;
    };
}
