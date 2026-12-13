#include "Config.hpp"
#include "Store.hpp"
#include <Geode/Geode.hpp>
#include <asp/fs/std.hpp>

#include <algorithm>
#include <cstdint>

using namespace geode::prelude;

namespace rec {

void initConfig() {
    auto mod = Mod::get();
    auto& store = Store::get();
    auto dir = mod->getSaveDir().toStdPath().unwrapOrDefault();
    store.open(dir.empty() ? std::filesystem::path{} : dir / "state.txt");

    bool imported = false;
    auto importValue = [&](char const* key, auto get, auto set) {
        if (store.has(key) || !mod->hasSavedValue(key)) return;
        set(key, get(key));
        imported = true;
    };
    for (auto key : {"auto-start", "auto-save-best", "auto-save-complete"}) {
        importValue(key,
            [&](char const* k) { return mod->getSavedValue<bool>(k); },
            [&](char const* k, bool v) { store.setBool(k, v, false); });
    }
    importValue("auto-save-min-percent",
        [&](char const* k) { return mod->getSavedValue<int>(k); },
        [&](char const* k, int v) { store.setInt(k, v, false); });
    for (auto key : {"bubble-x", "bubble-y", "panel-x", "panel-y"}) {
        importValue(key,
            [&](char const* k) { return mod->getSavedValue<float>(k); },
            [&](char const* k, float v) { store.setFloat(k, v, false); });
    }
    if (imported) store.flush();
}

void saveSettings() {
    if (Mod::get()->saveData().isErr()) log::warn("Cannot save settings");
}

Config loadConfig() {
    auto mod = Mod::get();
    Config c;
    c.outDir = mod->getSettingValue<asp::fs::Path>("output-dir").toStdPath().unwrapOrDefault();
    if (c.outDir.empty()) c.outDir = mod->getSaveDir().toStdPath().unwrapOrDefault() / "recordings";
    c.codec = mod->getSettingValue<std::string>("codec") == "hevc" ? "hevc" : "h264";
    c.fps = (int)std::clamp<int64_t>(mod->getSettingValue<int64_t>("fps"), 15, 240);
    c.bitrateMbps = (int)std::clamp<int64_t>(mod->getSettingValue<int64_t>("bitrate-mbps"), 1, 200);
    c.audio = mod->getSettingValue<bool>("record-audio");
#ifdef GEODE_IS_WINDOWS
    c.ffmpeg = mod->getSettingValue<asp::fs::Path>("ffmpeg-path").toStdPath().unwrapOrDefault();
    if (c.ffmpeg.empty()) c.ffmpeg = "ffmpeg";
    c.encoder = mod->getSettingValue<std::string>("encoder");
#endif
    return c;
}

void AutoRecord::sanitize() {
    minPercent = std::clamp(minPercent, 0, 100);
    keepLast = std::clamp(keepLast, 0, 1000);
}

AutoRecord loadAutoRecord() {
    auto& store = Store::get();
    AutoRecord d;
    AutoRecord a;
    a.start = store.getBool("auto-start", d.start);
    a.saveBest = store.getBool("auto-save-best", d.saveBest);
    a.saveComplete = store.getBool("auto-save-complete", d.saveComplete);
    a.minPercent = (int)std::clamp<int64_t>(store.getInt("auto-save-min-percent", d.minPercent), INT32_MIN, INT32_MAX);
    a.keepLast = (int)std::clamp<int64_t>(store.getInt("auto-save-keep-last", d.keepLast), INT32_MIN, INT32_MAX);
    a.sanitize();
    return a;
}

void storeAutoRecord(AutoRecord a) {
    a.sanitize();
    auto& store = Store::get();
    store.setBool("auto-start", a.start, false);
    store.setBool("auto-save-best", a.saveBest, false);
    store.setBool("auto-save-complete", a.saveComplete, false);
    store.setInt("auto-save-min-percent", a.minPercent, false);
    store.setInt("auto-save-keep-last", a.keepLast, false);
    store.flush();
}

}
