#include "FrameGrabber.hpp"
#include <Geode/Geode.hpp>
#include <cstring>

using namespace geode::prelude;

namespace rec {

bool FrameGrabber::init(int w, int h) {
    m_w = w; m_h = h; m_idx = 0; m_primed = false;
    glGenBuffers(2, m_pbo);
    for (auto b : m_pbo) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, b);
        glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)w * h * 4, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    return m_pbo[0] && m_pbo[1];
}

void FrameGrabber::shutdown() {
    if (m_pbo[0]) glDeleteBuffers(2, m_pbo);
    m_pbo[0] = m_pbo[1] = 0;
}

bool FrameGrabber::grab(std::vector<uint8_t>& out, int64_t ptsUs, int64_t& outPtsUs) {
    int cur = m_idx, prev = m_idx ^ 1;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[cur]);
    glReadPixels(0, 0, m_w, m_h, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    m_pts[cur] = ptsUs;

    bool got = false;
    if (m_primed) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[prev]);
        if (auto* p = (uint8_t*)glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY)) {
            out.resize((size_t)m_w * m_h * 4);
            std::memcpy(out.data(), p, out.size());
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            outPtsUs = m_pts[prev];
            got = true;
        }
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    m_idx ^= 1; m_primed = true;
    return got;
}

}
