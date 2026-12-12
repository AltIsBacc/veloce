#include "Store.hpp"
#include <Geode/Geode.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string_view>

using namespace geode::prelude;

namespace rec {

namespace {
    std::string trim(std::string_view s) {
        constexpr std::string_view ws = " \t\r\n";
        auto a = s.find_first_not_of(ws);
        if (a == std::string_view::npos) return {};
        auto b = s.find_last_not_of(ws);
        return std::string(s.substr(a, b - a + 1));
    }
}

Store& Store::get() {
    static Store s;
    return s;
}

void Store::open(std::filesystem::path file) {
    std::lock_guard l(m_mtx);
    m_file = std::move(file);
    m_values.clear();
    m_dirty = false;
    if (m_file.empty()) return;

    std::ifstream in(m_file);
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos || line.front() == '#') continue;
        auto key = trim(std::string_view(line).substr(0, eq));
        if (key.empty()) continue;
        m_values[std::move(key)] = trim(std::string_view(line).substr(eq + 1));
    }
}

bool Store::has(std::string const& key) const {
    std::lock_guard l(m_mtx);
    return m_values.contains(key);
}

bool Store::getBool(std::string const& key, bool fallback) const {
    std::lock_guard l(m_mtx);
    auto it = m_values.find(key);
    if (it == m_values.end()) return fallback;
    if (it->second == "1" || it->second == "true") return true;
    if (it->second == "0" || it->second == "false") return false;
    return fallback;
}

int64_t Store::getInt(std::string const& key, int64_t fallback) const {
    std::lock_guard l(m_mtx);
    auto it = m_values.find(key);
    if (it == m_values.end() || it->second.empty()) return fallback;
    char* end = nullptr;
    long long v = std::strtoll(it->second.c_str(), &end, 10);
    return *end == '\0' ? (int64_t)v : fallback;
}

double Store::getFloat(std::string const& key, double fallback) const {
    std::lock_guard l(m_mtx);
    auto it = m_values.find(key);
    if (it == m_values.end() || it->second.empty()) return fallback;
    char* end = nullptr;
    double v = std::strtod(it->second.c_str(), &end);
    return *end == '\0' && std::isfinite(v) ? v : fallback;
}

void Store::setBool(std::string const& key, bool value, bool persist) {
    setRaw(key, value ? "1" : "0", persist);
}

void Store::setInt(std::string const& key, int64_t value, bool persist) {
    setRaw(key, std::to_string(value), persist);
}

void Store::setFloat(std::string const& key, double value, bool persist) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.9g", value);
    setRaw(key, buf, persist);
}

void Store::setRaw(std::string const& key, std::string value, bool persist) {
    std::lock_guard l(m_mtx);
    auto it = m_values.find(key);
    if (it != m_values.end() && it->second == value && !m_dirty) return;
    m_values[key] = std::move(value);
    m_dirty = true;
    if (persist) flushLocked();
}

bool Store::flush() {
    std::lock_guard l(m_mtx);
    return flushLocked();
}

bool Store::flushLocked() {
    if (m_file.empty()) return false;

    auto tmp = m_file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << "# veloce state\n";
        for (auto const& [k, v] : m_values) out << k << '=' << v << '\n';
        out.flush();
        if (!out) {
            log::warn("Cannot write {}", tmp.string());
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename(tmp, m_file, ec);
    if (ec) {
        log::warn("Cannot replace {}: {}", m_file.string(), ec.message());
        return false;
    }
    m_dirty = false;
    return true;
}

}
