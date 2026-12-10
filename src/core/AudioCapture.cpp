#include "AudioCapture.hpp"
#include <Geode/Geode.hpp>
#include <fmod_dsp.h>
#include <algorithm>
#include <cstring>

using namespace geode::prelude;

namespace rec {

namespace {
    constexpr size_t kRingFrames = size_t(1) << 19;
    constexpr size_t kMask = kRingFrames - 1;

    FMOD_RESULT F_CALL onRead(FMOD_DSP_STATE*, float* in, float* out, unsigned int length, int inChannels, int* outChannels) {
        *outChannels = inChannels;
        size_t samples = (size_t)length * inChannels;
        if (!in) std::memset(out, 0, samples * sizeof(float));
        else if (out != in) std::memcpy(out, in, samples * sizeof(float));
        AudioCapture::get().push(in, length, inChannels);
        return FMOD_OK;
    }

    int16_t toS16(float v) {
        return (int16_t)(std::clamp(v, -1.f, 1.f) * 32767.f);
    }

    FMOD_RESULT F_CALL onShouldProcess(FMOD_DSP_STATE*, FMOD_BOOL, unsigned int, FMOD_CHANNELMASK, int, FMOD_SPEAKERMODE) {
        return FMOD_OK;
    }
}

AudioCapture& AudioCapture::get() {
    static AudioCapture a;
    return a;
}

bool AudioCapture::start() {
    if (m_active) return true;

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) return false;
    auto system = engine->m_system;

    int rate = 0, raw = 0;
    FMOD_SPEAKERMODE mode{};
    if (system->getSoftwareFormat(&rate, &mode, &raw) != FMOD_OK || rate <= 0) return false;

    FMOD::ChannelGroup* group = nullptr;
    if (system->getMasterChannelGroup(&group) != FMOD_OK || !group) return false;

    FMOD_DSP_DESCRIPTION desc{};
    desc.pluginsdkversion = FMOD_PLUGIN_SDK_VERSION;
    std::strncpy(desc.name, "veloce capture", sizeof(desc.name) - 1);
    desc.version = 0x00010000;
    desc.numinputbuffers = 1;
    desc.numoutputbuffers = 1;
    desc.read = onRead;
    desc.shouldiprocess = onShouldProcess;

    FMOD::DSP* dsp = nullptr;
    if (system->createDSP(&desc, &dsp) != FMOD_OK || !dsp) return false;

    if (m_ring.empty()) m_ring.assign(kRingFrames * kChannels, 0.f);
    m_written = 0;
    m_read = 0;
    m_sync = 0;
    m_dropped = 0;
    m_sampleRate = rate;

    if (group->addDSP(FMOD_CHANNELCONTROL_DSP_HEAD, dsp) != FMOD_OK) {
        dsp->release();
        return false;
    }
    m_dsp = dsp;
    m_group = group;
    m_active = true;
    return true;
}

void AudioCapture::stop() {
    if (!m_active) return;
    if (m_group && m_dsp) m_group->removeDSP(m_dsp);
    if (m_dsp) m_dsp->release();
    m_dsp = nullptr;
    m_group = nullptr;
    m_active = false;
    if (m_dropped) log::warn("Audio capture dropped {} frames", m_dropped.load());
}

void AudioCapture::markSync() {
    m_sync = m_written.load(std::memory_order_acquire);
}

size_t AudioCapture::available() const {
    uint64_t r = std::max(m_read.load(std::memory_order_relaxed), m_sync.load(std::memory_order_acquire));
    uint64_t w = m_written.load(std::memory_order_acquire);
    return w > r ? (size_t)(w - r) : 0;
}

size_t AudioCapture::read(float* dst, size_t maxFrames) {
    uint64_t r = std::max(m_read.load(std::memory_order_relaxed), m_sync.load(std::memory_order_acquire));
    uint64_t w = m_written.load(std::memory_order_acquire);
    size_t n = w > r ? (size_t)std::min<uint64_t>(w - r, maxFrames) : 0;
    for (size_t i = 0; i < n; i++) {
        size_t idx = (size_t)((r + i) & kMask) * kChannels;
        dst[i * kChannels] = m_ring[idx];
        dst[i * kChannels + 1] = m_ring[idx + 1];
    }
    m_read.store(r + n, std::memory_order_release);
    return n;
}

size_t AudioCapture::readS16(int16_t* dst, size_t maxFrames) {
    uint64_t r = std::max(m_read.load(std::memory_order_relaxed), m_sync.load(std::memory_order_acquire));
    uint64_t w = m_written.load(std::memory_order_acquire);
    size_t n = w > r ? (size_t)std::min<uint64_t>(w - r, maxFrames) : 0;
    size_t first = std::min(n, kRingFrames - (size_t)(r & kMask));
    float const* src = m_ring.data() + (size_t)(r & kMask) * kChannels;
    for (size_t i = 0; i < first * kChannels; i++) dst[i] = toS16(src[i]);
    src = m_ring.data();
    dst += first * kChannels;
    for (size_t i = 0; i < (n - first) * kChannels; i++) dst[i] = toS16(src[i]);
    m_read.store(r + n, std::memory_order_release);
    return n;
}

void AudioCapture::push(float const* in, unsigned int frames, int channels) {
    uint64_t w = m_written.load(std::memory_order_relaxed);
    uint64_t r = m_read.load(std::memory_order_acquire);
    if (frames > kRingFrames - (w - r)) {
        m_dropped += frames;
        return;
    }
    if (in && channels == kChannels) {
        size_t start = (size_t)(w & kMask);
        size_t first = std::min<size_t>(frames, kRingFrames - start);
        std::memcpy(m_ring.data() + start * kChannels, in, first * kChannels * sizeof(float));
        std::memcpy(m_ring.data(), in + first * kChannels, (frames - first) * kChannels * sizeof(float));
        m_written.store(w + frames, std::memory_order_release);
        return;
    }
    for (unsigned int i = 0; i < frames; i++) {
        size_t idx = (size_t)((w + i) & kMask) * kChannels;
        float l = 0.f, rr = 0.f;
        if (in) {
            l = in[(size_t)i * channels];
            rr = channels > 1 ? in[(size_t)i * channels + 1] : l;
        }
        m_ring[idx] = l;
        m_ring[idx + 1] = rr;
    }
    m_written.store(w + frames, std::memory_order_release);
}

}
