#pragma once
#include <vector>
#include <cstdint>

namespace rec {
    // Async GL readback using 2 PBOs (1-frame latency, no pipeline stall).
    // Must be called from the GL thread, after the frame is rendered, before swapBuffers.
    class FrameGrabber {
    public:
        bool init(int w, int h);
        void shutdown();
        // Starts the read of the current frame. When the previous frame is ready, fills `out`
        // (RGBA, bottom-up, w*h*4) and `outPtsUs` with it and returns true.
        bool grab(std::vector<uint8_t>& out, int64_t ptsUs, int64_t& outPtsUs);
        int width() const { return m_w; }
        int height() const { return m_h; }
    private:
        unsigned m_pbo[2] = {0, 0};
        int64_t m_pts[2] = {0, 0};
        int m_idx = 0, m_w = 0, m_h = 0;
        bool m_primed = false;
    };
}
