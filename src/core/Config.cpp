#include "Config.hpp"
#include <Geode/Geode.hpp>
#include <asp/fs/std.hpp>

using namespace geode::prelude;

namespace rec {

Config loadConfig() {
    auto mod = Mod::get();
    Config c;
    c.outDir = mod->getSettingValue<asp::fs::Path>("output-dir").toStdPath().unwrapOrDefault();
    if (c.outDir.empty()) c.outDir = mod->getSaveDir().toStdPath().unwrapOrDefault() / "recordings";
    c.codec = mod->getSettingValue<std::string>("codec");
    c.fps = (int)mod->getSettingValue<int64_t>("fps");
    c.bitrateMbps = (int)mod->getSettingValue<int64_t>("bitrate-mbps");
    c.audio = mod->getSettingValue<bool>("record-audio");
#ifdef GEODE_IS_WINDOWS
    c.ffmpeg = mod->getSettingValue<asp::fs::Path>("ffmpeg-path").toStdPath().unwrapOrDefault();
    if (c.ffmpeg.empty()) c.ffmpeg = "ffmpeg";
    c.encoder = mod->getSettingValue<std::string>("encoder");
#endif
    return c;
}

}
