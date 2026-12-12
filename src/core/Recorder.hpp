#pragma once
#include "Backend.hpp"
#include "Pacer.hpp"
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

class GJGameLevel;

namespace rec {
    // <root>/<level name> (<id>)/<timestamp>_<start>-<end>.mp4, creating the folder.
    std::filesystem::path levelFile(GJGameLevel* level, std::filesystem::path const& root, int start, int end);

    class Recorder {
    public:
        static Recorder& get();

        ~Recorder();

        bool isRecording() const { return m_recording; }
        bool isSilent() const { return m_silent; }
        int64_t elapsedUs() const { return m_recording ? m_pacer.nowUs() : 0; }

        void toggle();
        // A non-empty path records to it without notifications.
        void start(std::filesystem::path out = {});
        // onClosed runs once the finished file is complete, possibly on another thread.
        void stop(std::function<void()> onClosed = {});
        // Ends the current silent recording and continues into next, reusing the encoder when the backend allows it.
        void roll(std::filesystem::path next, std::function<void()> onClosed);

        // Call once per rendered frame on the GL thread, after the scene is drawn and before it is presented.
        void onFrame();

    private:
        std::atomic_bool m_recording = false;
        bool m_silent = false;
        int m_start = 0;
        std::filesystem::path m_file;
        std::unique_ptr<Backend> m_backend;
        Pacer m_pacer;
        std::thread m_teardown;
    };
}
