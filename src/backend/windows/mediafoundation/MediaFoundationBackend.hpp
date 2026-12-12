#pragma once
#include "../../../core/Backend.hpp"
#include <atomic>
#include <cstdint>
#include <memory>

namespace rec {
    class MediaFoundationBackend final : public Backend {
    public:
        MediaFoundationBackend();
        ~MediaFoundationBackend() override;

        bool start(Config const& cfg, std::filesystem::path const& outFile) override;
        void submit(int64_t ptsUs) override;
        void stop(int64_t endPtsUs) override;
        bool ok() const override { return !m_failed; }
        uint64_t dropped() const override { return m_dropped; }

    private:
        struct State;
        void release(bool finalize);

        std::unique_ptr<State> m_state;
        std::atomic_bool m_failed = false;
        std::atomic<uint64_t> m_dropped = 0;
    };
}
