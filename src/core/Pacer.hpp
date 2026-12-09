#pragma once
#include <chrono>
#include <cstdint>

namespace rec {
    class Pacer {
    public:
        void start(int fps) {
            m_interval = 1'000'000 / (fps > 0 ? fps : 60);
            m_lastSlot = -1;
            m_t0 = Clock::now();
        }

        int64_t nowUs() const {
            return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - m_t0).count();
        }

        bool tick(int64_t& ptsUs) {
            int64_t now = nowUs();
            int64_t slot = now / m_interval;
            if (slot <= m_lastSlot) return false;
            m_lastSlot = slot;
            ptsUs = now;
            return true;
        }

        int64_t intervalUs() const { return m_interval; }
        int64_t slotOf(int64_t ptsUs) const { return ptsUs / m_interval; }

    private:
        using Clock = std::chrono::steady_clock;
        Clock::time_point m_t0 = Clock::now();
        int64_t m_interval = 16'666;
        int64_t m_lastSlot = -1;
    };
}
