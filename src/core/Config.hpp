#pragma once
#include <filesystem>
#include <string>

namespace rec {
    struct Config {
        std::filesystem::path outDir;
        std::string codec;
        int fps = 60;
        int bitrateMbps = 30;
        bool audio = true;
        int audioRate = 48000;
        std::filesystem::path ffmpeg;
        std::string encoder;
    };

    Config loadConfig();
}
