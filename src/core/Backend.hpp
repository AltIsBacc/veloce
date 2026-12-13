#pragma once
#include "Config.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace rec {
    class Backend {
    public:
        virtual ~Backend() = default;

        virtual bool start(Config const& cfg, std::filesystem::path const& outFile) = 0;

        virtual void submit(int64_t ptsUs) = 0;

        virtual void stop(int64_t endPtsUs) = 0;

        virtual bool roll(std::filesystem::path const&, std::function<void()> const&) { return false; }
        virtual bool detachable() const { return false; }

        virtual bool ok() const { return true; }
        virtual uint64_t dropped() const { return 0; }
        virtual std::string describe() const { return {}; }
    };

    std::unique_ptr<Backend> createBackend();
}
