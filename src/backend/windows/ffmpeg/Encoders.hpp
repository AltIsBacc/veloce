#pragma once
#include <string>
#include <vector>
#include <filesystem>

namespace rec {
    struct EncoderChoice {
        std::string name;                 // ffmpeg encoder name, e.g. h264_nvenc
        std::vector<std::string> args;    // encoder-specific args (preset, rc, ...)
        bool hardware = false;
    };

    // Runs `ffmpeg -hide_banner -encoders` and test-encodes 1 frame per candidate.
    // `pref` is one of: auto, nvenc, amf, qsv, software. `codec` is h264 or hevc.
    EncoderChoice pickEncoder(std::filesystem::path const& ffmpeg, std::string const& pref,
                              std::string const& codec, int bitrateMbps);
}
