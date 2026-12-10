#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace FMOD {
    class DSP;
    class ChannelGroup;
}

namespace rec {
    class AudioCapture {
    public:
        static constexpr int kChannels = 2;

        static AudioCapture& get();

        bool start();
        void stop();
        bool active() const { return m_active; }
        int sampleRate() const { return m_sampleRate; }

        void markSync();
        size_t available() const;
        size_t read(float* dst, size_t maxFrames);
        size_t readS16(int16_t* dst, size_t maxFrames);

        void push(float const* in, unsigned int frames, int channels);

    private:
        std::vector<float> m_ring;
        std::atomic<uint64_t> m_written = 0;
        std::atomic<uint64_t> m_read = 0;
        std::atomic<uint64_t> m_sync = 0;
        std::atomic<uint64_t> m_dropped = 0;
        std::atomic_bool m_active = false;
        int m_sampleRate = 48000;
        FMOD::DSP* m_dsp = nullptr;
        FMOD::ChannelGroup* m_group = nullptr;
    };
}
