#pragma once
#include "Config.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>

namespace rec {
    class Backend {
    public:
        virtual ~Backend() = default;

        virtual bool start(Config const& cfg, std::filesystem::path const& outFile) = 0;

        virtual void submit(int64_t ptsUs) = 0;

        virtual void stop(int64_t endPtsUs) = 0;

        virtual bool rotate(std::filesystem::path const& nextFile, int64_t nowPtsUs) { return false; }

        virtual bool ok() const { return true; }
        virtual uint64_t dropped() const { return 0; }
    };

    std::unique_ptr<Backend> createBackend();
}
