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

    // Opens the state file and imports values the previous versions kept in Geode's saved data.
    void initConfig();
    // Validated snapshot of the mod settings.
    Config loadConfig();
    // Writes Geode setting changes to disk immediately.
    void saveSettings();

    struct AutoRecord {
        bool start = false;
        bool saveBest = true;
        bool saveComplete = true;
        int minPercent = 50;
        int keepLast = 3;

        void sanitize();
    };

    AutoRecord loadAutoRecord();
    void storeAutoRecord(AutoRecord a);
}
