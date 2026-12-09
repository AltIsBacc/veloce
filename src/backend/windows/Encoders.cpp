#include "Encoders.hpp"
#include "FFmpegProcess.hpp"
#include <Geode/Geode.hpp>

using namespace geode::prelude;

namespace rec {

static bool hasEncoder(std::string const& list, std::string const& name) {
    return list.find(" " + name + " ") != std::string::npos;
}

// Test-encode a few synthetic frames to confirm the encoder actually works on this GPU/driver.
static bool works(std::filesystem::path const& ff, std::string const& enc) {
    std::string out;
    int code = runCapture(ff, {
        "-hide_banner", "-loglevel", "error",
        "-f", "lavfi", "-i", "color=c=black:s=256x256:r=30:d=0.2",
        "-c:v", enc, "-f", "null", "-"
    }, out);
    return code == 0;
}

EncoderChoice pickEncoder(std::filesystem::path const& ff, std::string const& pref,
                          std::string const& codec, int mbps) {
    std::string list;
    runCapture(ff, {"-hide_banner", "-encoders"}, list);

    auto suffix = [&](char const* base) { return std::string(codec == "hevc" ? "hevc_" : "h264_") + base; };
    std::string br = std::to_string(mbps) + "M";

    struct Cand { char const* key; std::string name; std::vector<std::string> args; };
    std::vector<Cand> cands = {
        { "nvenc", suffix("nvenc"), {"-preset", "p4", "-tune", "ll", "-rc", "vbr", "-b:v", br, "-maxrate", br} },
        { "amf",   suffix("amf"),   {"-quality", "speed", "-rc", "vbr_peak", "-b:v", br} },
        { "qsv",   suffix("qsv"),   {"-preset", "veryfast", "-b:v", br} },
    };

    for (auto& c : cands) {
        if (pref != "auto" && pref != c.key) continue;
        if (hasEncoder(list, c.name) && works(ff, c.name)) {
            log::info("Using hardware encoder {}", c.name);
            return { c.name, c.args, true };
        }
    }
    if (pref != "auto" && pref != "software")
        log::warn("Requested encoder '{}' unavailable, falling back to software", pref);

    return { codec == "hevc" ? "libx265" : "libx264",
             {"-preset", "ultrafast", "-b:v", br}, false };
}

}
