#include "Config.hpp"
#include <Geode/Geode.hpp>

using namespace geode::prelude;

namespace rec {

Config loadConfig() {
    auto mod = Mod::get();
    Config c;
    c.outDir = mod->getSettingValue<std::filesystem::path>("output-dir");
    c.codec = mod->getSettingValue<std::string>("codec");
    c.fps = (int)mod->getSettingValue<int64_t>("fps");
    c.bitrateMbps = (int)mod->getSettingValue<int64_t>("bitrate-mbps");
#ifdef GEODE_IS_WINDOWS
    c.ffmpeg = mod->getSettingValue<std::filesystem::path>("ffmpeg-path");
    if (c.ffmpeg.empty()) c.ffmpeg = "ffmpeg";
    c.encoder = mod->getSettingValue<std::string>("encoder");
#endif
    return c;
}

}
