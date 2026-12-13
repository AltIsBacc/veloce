#pragma once
#include "../../core/Backend.hpp"
#include <filesystem>
#include <functional>
#include <memory>

namespace rec {
    class WindowsBackend final : public Backend {
    public:
        bool start(Config const& cfg, std::filesystem::path const& outFile) override;
        void submit(int64_t ptsUs) override;
        void stop(int64_t endPtsUs) override;
        bool roll(std::filesystem::path const& next, std::function<void()> const& onClosed) override;
        bool ok() const override;
        uint64_t dropped() const override;
        std::string describe() const override;

    private:
        std::unique_ptr<Backend> m_active;
    };
}
