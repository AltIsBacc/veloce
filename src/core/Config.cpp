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

namespace {
    template <class T>
    T savedOr(char const* key, T fallback) {
        auto mod = Mod::get();
        return mod->hasSavedValue(key) ? mod->getSavedValue<T>(key) : fallback;
    }
}

AutoRecord loadAutoRecord() {
    AutoRecord d;
    return {
        .start = savedOr("auto-start", d.start),
        .saveBest = savedOr("auto-save-best", d.saveBest),
        .saveComplete = savedOr("auto-save-complete", d.saveComplete),
        .minPercent = savedOr("auto-save-min-percent", d.minPercent),
        .preRoll = savedOr("auto-pre-roll", d.preRoll),
    };
}

void storeAutoRecord(AutoRecord const& a) {
    auto mod = Mod::get();
    mod->setSavedValue<bool>("auto-start", a.start);
    mod->setSavedValue<bool>("auto-save-best", a.saveBest);
    mod->setSavedValue<bool>("auto-save-complete", a.saveComplete);
    mod->setSavedValue<int>("auto-save-min-percent", a.minPercent);
    mod->setSavedValue<int>("auto-pre-roll", a.preRoll);
}

}
