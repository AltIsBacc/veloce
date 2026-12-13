#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace rec {
    std::string rangeFolder(int start, int end);
    std::filesystem::path freeName(std::filesystem::path const& file);
    std::vector<std::filesystem::path> trimClips(std::filesystem::path const& latest, int keep);
}
