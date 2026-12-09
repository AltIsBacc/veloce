#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include <cstdint>

namespace rec {
    // Spawns a hidden process and exposes its stdin as a write pipe (Windows only for now).
    class FFmpegProcess {
    public:
        ~FFmpegProcess() { close(); }
        bool start(std::filesystem::path const& exe, std::vector<std::string> const& args);
        bool write(uint8_t const* data, size_t size);   // blocking
        void close();                                    // closes stdin, waits for exit
        bool running() const;
    private:
        void* m_process = nullptr;  // HANDLE
        void* m_thread = nullptr;   // HANDLE
        void* m_stdinWr = nullptr;  // HANDLE
    };

    // Runs a command to completion, returns exit code and captured stdout+stderr.
    int runCapture(std::filesystem::path const& exe, std::vector<std::string> const& args, std::string& out);
}
