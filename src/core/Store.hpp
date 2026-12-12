#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>

namespace rec {
    class Store {
    public:
        static Store& get();

        void open(std::filesystem::path file);

        bool has(std::string const& key) const;
        bool getBool(std::string const& key, bool fallback) const;
        int64_t getInt(std::string const& key, int64_t fallback) const;
        double getFloat(std::string const& key, double fallback) const;

        void setBool(std::string const& key, bool value, bool persist = true);
        void setInt(std::string const& key, int64_t value, bool persist = true);
        void setFloat(std::string const& key, double value, bool persist = true);

        bool flush();

    private:
        void setRaw(std::string const& key, std::string value, bool persist);
        bool flushLocked();

        mutable std::mutex m_mtx;
        std::filesystem::path m_file;
        std::map<std::string, std::string> m_values;
        bool m_dirty = false;
    };
}
