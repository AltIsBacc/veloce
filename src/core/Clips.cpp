#include "Clips.hpp"

#include <algorithm>
#include <cstdio>
#include <string_view>
#include <system_error>

namespace rec {

namespace {
    constexpr std::u8string_view kStampShape = u8"0000-00-00_00-00-00";

    bool isDigit(char8_t c) { return c >= u8'0' && c <= u8'9'; }

    bool isStamped(std::filesystem::path const& file) {
        if (file.extension() != ".mp4") return false;
        auto name = file.stem().u8string();
        if (name.size() < kStampShape.size()) return false;
        for (size_t i = 0; i < kStampShape.size(); ++i) {
            if (kStampShape[i] == u8'0' ? !isDigit(name[i]) : name[i] != kStampShape[i]) return false;
        }
        auto suffix = std::u8string_view(name).substr(kStampShape.size());
        return suffix.empty() || (suffix.size() > 1 && suffix[0] == u8'_' && std::ranges::all_of(suffix.substr(1), isDigit));
    }

    bool isOlder(std::filesystem::path const& a, std::filesystem::path const& b) {
        auto x = a.stem().u8string();
        auto y = b.stem().u8string();
        if (int order = x.compare(0, kStampShape.size(), y, 0, kStampShape.size())) return order < 0;
        if (x.size() != y.size()) return x.size() < y.size();
        return x < y;
    }
}

std::string rangeFolder(int start, int end) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%03d-%03d", start, end);
    return buf;
}

std::filesystem::path freeName(std::filesystem::path const& file) {
    std::error_code ec;
    auto candidate = file;
    for (int n = 2; std::filesystem::exists(candidate, ec); ++n) {
        candidate = file.parent_path() / file.stem();
        candidate += "_" + std::to_string(n);
        candidate += file.extension();
    }
    return candidate;
}

std::vector<std::filesystem::path> trimClips(std::filesystem::path const& latest, int keep) {
    std::vector<std::filesystem::path> removed;
    if (keep <= 0) return removed;

    std::vector<std::filesystem::path> others;
    std::error_code ec;
    std::filesystem::directory_iterator it(latest.parent_path(), ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code typeError;
        if (it->is_regular_file(typeError) && it->path().filename() != latest.filename() && isStamped(it->path())) {
            others.push_back(it->path());
        }
    }
    if (ec || others.size() < (size_t)keep) return removed;

    std::ranges::sort(others, isOlder);
    size_t excess = others.size() - (size_t)(keep - 1);
    for (size_t i = 0; i < excess; ++i) {
        std::error_code removeError;
        if (std::filesystem::remove(others[i], removeError)) removed.push_back(others[i]);
    }
    return removed;
}

}
