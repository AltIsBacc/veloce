#pragma once
#include "Backend.hpp"
#include "Pacer.hpp"
#include <atomic>
#include <memory>

namespace rec {
    class Recorder {
    public:
        static Recorder& get();

        bool isRecording() const { return m_recording; }
        int64_t elapsedUs() const { return m_recording ? m_pacer.nowUs() : 0; }

        void toggle();
        void start();
        void stop();

        // Call once per rendered frame on the GL thread, after the scene is drawn and before it is presented.
        void onFrame();

    private:
        std::atomic_bool m_recording = false;
        std::unique_ptr<Backend> m_backend;
        Pacer m_pacer;
    };
}
