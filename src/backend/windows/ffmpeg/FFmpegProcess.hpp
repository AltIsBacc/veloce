#pragma once
#include <atomic>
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
        void closeInput();                               // closes stdin only
        void close();                                    // closes stdin, waits for exit
        bool running() const;

        std::string createAudioPipe();                   // named pipe path to pass to ffmpeg, empty on failure
        bool connectAudio();                             // blocks until ffmpeg opens the pipe
        bool audioConnected() const { return m_audioConnected; }
        bool writeAudio(uint8_t const* data, size_t size);
        void unblockAudio();                             // releases a pending connectAudio
        void finishAudio(bool flush);
    private:
        void* m_process = nullptr;  // HANDLE
        void* m_thread = nullptr;   // HANDLE
        void* m_stdinWr = nullptr;  // HANDLE
        void* m_audioPipe = nullptr; // HANDLE
        std::wstring m_audioName;
        std::atomic_bool m_audioConnected = false;
    };

    // Runs a command to completion, returns exit code and captured stdout+stderr.
    int runCapture(std::filesystem::path const& exe, std::vector<std::string> const& args, std::string& out);
}
