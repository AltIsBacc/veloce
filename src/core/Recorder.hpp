#pragma once
#include "Backend.hpp"
#include "Pacer.hpp"
#include <atomic>
#include <filesystem>
#include <memory>

namespace rec {
    class Recorder {
    public:
        static Recorder& get();

        bool isRecording() const { return m_recording; }
        bool isSilent() const { return m_silent; }
        int64_t elapsedUs() const { return m_recording ? m_pacer.nowUs() : 0; }

        void toggle();
        // A non-empty path records to it without notifications.
        void start(std::filesystem::path out = {});
        void stop();

        // Call once per rendered frame on the GL thread, after the scene is drawn and before it is presented.
        void onFrame();

    private:
        std::atomic_bool m_recording = false;
        bool m_silent = false;
        std::unique_ptr<Backend> m_backend;
        Pacer m_pacer;
    };
}
