#include "MediaCodecBackend.hpp"
#include "../../core/AudioCapture.hpp"
#include <Geode/Geode.hpp>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <android/native_window.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>

#include <algorithm>
#include <chrono>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <utility>

using namespace geode::prelude;

namespace {
    constexpr int kAvcProfileHigh = 8;
    constexpr int kColorFormatSurface = 0x7F000789;
    constexpr int kBitrateModeVbr = 1;
    constexpr int kBufferFlagCodecConfig = 2;
    constexpr int kBufferFlagKeyFrame = 1;
    constexpr int kBufferFlagEndOfStream = 4;
    constexpr int kAacProfileLc = 2;
    constexpr int kAudioBitrate = 192'000;
    constexpr size_t kAudioChunk = 1024;
    constexpr uint32_t kSizeCheckMask = 63;

    using CreateInputSurfaceFn = media_status_t (*)(AMediaCodec*, ANativeWindow**);
    using SignalEosFn = media_status_t (*)(AMediaCodec*);
    using SetParametersFn = media_status_t (*)(AMediaCodec*, AMediaFormat const*);

    PFNEGLPRESENTATIONTIMEANDROIDPROC s_presentationTime = nullptr;
    PFNEGLCREATESYNCKHRPROC s_createSync = nullptr;
    PFNEGLDESTROYSYNCKHRPROC s_destroySync = nullptr;
    PFNEGLWAITSYNCKHRPROC s_waitSync = nullptr;
    PFNEGLCLIENTWAITSYNCKHRPROC s_clientWaitSync = nullptr;

    int64_t nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    GLuint compile(GLenum type, char const* src) {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            glDeleteShader(s);
            return 0;
        }
        return s;
    }

    GLuint buildProgram(char const* vs, char const* fs) {
        GLuint v = compile(GL_VERTEX_SHADER, vs);
        GLuint f = compile(GL_FRAGMENT_SHADER, fs);
        if (!v || !f) {
            if (v) glDeleteShader(v);
            if (f) glDeleteShader(f);
            return 0;
        }
        GLuint p = glCreateProgram();
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        glDeleteShader(v);
        glDeleteShader(f);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            glDeleteProgram(p);
            return 0;
        }
        return p;
    }

    constexpr char const* kVertex =
        "attribute vec2 p;\n"
        "varying vec2 uv;\n"
        "void main() { uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";

    constexpr char const* kFragment =
        "precision mediump float;\n"
        "varying vec2 uv;\n"
        "uniform sampler2D t;\n"
        "void main() { gl_FragColor = vec4(texture2D(t, uv).rgb, 1.0); }\n";

    constexpr GLfloat kQuad[8] = {-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, 1.f};

    void fitLongSide(int& w, int& h, int limit) {
        int longSide = std::max(w, h);
        if (limit <= 0 || longSide <= limit) return;
        double k = (double)limit / longSide;
        w = std::max(2, (int)(w * k) & ~1);
        h = std::max(2, (int)(h * k) & ~1);
    }
}

namespace rec {

bool MediaCodecBackend::start(Config const& cfg, std::filesystem::path const& outFile) {
    EGLDisplay dpy = eglGetCurrentDisplay();
    EGLContext ctx = eglGetCurrentContext();
    EGLSurface draw = eglGetCurrentSurface(EGL_DRAW);
    if (dpy == EGL_NO_DISPLAY || ctx == EGL_NO_CONTEXT || draw == EGL_NO_SURFACE) {
        log::error("No current EGL context");
        return false;
    }
    m_dpy = dpy;
    m_gameCtx = ctx;

    EGLint sw = 0, sh = 0;
    eglQuerySurface(dpy, draw, EGL_WIDTH, &sw);
    eglQuerySurface(dpy, draw, EGL_HEIGHT, &sh);
    m_srcW = sw;
    m_srcH = sh;

    bool opened = false;
    int prevW = 0, prevH = 0;
    for (int limit : {0, 1920, 1280}) {
        int w = sw & ~1, h = sh & ~1;
        fitLongSide(w, h, limit);
        if (w == prevW && h == prevH) continue;
        prevW = w;
        prevH = h;
        for (bool high : {true, false}) {
            if (high && cfg.codec == "hevc") continue;
            if (openCodec(cfg, w, h, high)) {
                m_encW = w;
                m_encH = h;
                opened = true;
                break;
            }
        }
        if (opened) break;
    }
    if (!opened) {
        log::error("MediaCodec encoder could not be configured");
        release();
        return false;
    }

    m_cur = std::make_unique<Segment>();
    if (!openSegment(*m_cur, outFile) || !openGl()) {
        release();
        return false;
    }

    m_audioOn = false;
    if (cfg.audio) {
        m_audioRate = cfg.audioRate;
        m_audioOn = openAudio(m_audioRate);
        if (!m_audioOn) log::warn("AAC encoder unavailable, recording video only");
    }

    log::info("MediaCodec encoding {}x{} (source {}x{})", m_encW, m_encH, m_srcW, m_srcH);
    m_stopping = false;
    m_failed = false;
    m_next.reset();
    m_old.reset();
    m_hold.clear();
    m_closeQuit = false;
    m_prod = 0;
    m_frameNo = 0;
    m_sizeOk = true;
    m_dropped = 0;
    m_renderStop = false;
    for (auto& s : m_slots) {
        s.acquire = nullptr;
        s.release = nullptr;
        s.filled = false;
    }
    m_render = std::thread([this] { renderLoop(); });
    m_drain = std::thread([this] { drainLoop(); });
    m_closer = std::thread([this] { closeLoop(); });
    if (m_audioOn) m_audioThread = std::thread([this] { audioLoop(); });
    return true;
}

bool MediaCodecBackend::openCodec(Config const& cfg, int w, int h, bool highProfile) {
    char const* mime = cfg.codec == "hevc" ? "video/hevc" : "video/avc";
    m_codec = AMediaCodec_createEncoderByType(mime);
    if (!m_codec) return false;

    AMediaFormat* f = AMediaFormat_new();
    AMediaFormat_setString(f, "mime", mime);
    AMediaFormat_setInt32(f, "width", w);
    AMediaFormat_setInt32(f, "height", h);
    AMediaFormat_setInt32(f, "color-format", kColorFormatSurface);
    AMediaFormat_setInt32(f, "bitrate", cfg.bitrateMbps * 1'000'000);
    AMediaFormat_setInt32(f, "bitrate-mode", kBitrateModeVbr);
    AMediaFormat_setInt32(f, "frame-rate", cfg.fps);
    AMediaFormat_setInt32(f, "i-frame-interval", 1);
    AMediaFormat_setInt32(f, "priority", 0);
    AMediaFormat_setInt32(f, "operating-rate", cfg.fps);
    if (highProfile) AMediaFormat_setInt32(f, "profile", kAvcProfileHigh);

    media_status_t st = AMediaCodec_configure(m_codec, f, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(f);

    auto createSurface = (CreateInputSurfaceFn)dlsym(RTLD_DEFAULT, "AMediaCodec_createInputSurface");
    m_signalEos = dlsym(RTLD_DEFAULT, "AMediaCodec_signalEndOfInputStream");
    m_setParams = dlsym(RTLD_DEFAULT, "AMediaCodec_setParameters");

    bool good = st == AMEDIA_OK && createSurface && m_signalEos
        && createSurface(m_codec, &m_window) == AMEDIA_OK
        && AMediaCodec_start(m_codec) == AMEDIA_OK;
    if (good) return true;

    if (m_window) {
        ANativeWindow_release(m_window);
        m_window = nullptr;
    }
    AMediaCodec_delete(m_codec);
    m_codec = nullptr;
    return false;
}

bool MediaCodecBackend::openGl() {
    auto dpy = (EGLDisplay)m_dpy;
    auto gameCtx = (EGLContext)m_gameCtx;

    EGLint version = 2;
    eglQueryContext(dpy, gameCtx, EGL_CONTEXT_CLIENT_VERSION, &version);

    EGLint cfgAttrs[] = {
        EGL_RENDERABLE_TYPE, version >= 3 ? EGL_OPENGL_ES3_BIT_KHR : EGL_OPENGL_ES2_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_RECORDABLE_ANDROID, 1,
        EGL_NONE
    };
    EGLConfig config = nullptr;
    EGLint count = 0;
    if (!eglChooseConfig(dpy, cfgAttrs, &config, 1, &count) || count < 1) {
        log::error("No recordable EGL config");
        return false;
    }

    EGLint ctxAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, version, EGL_NONE};
    auto ctx = eglCreateContext(dpy, config, gameCtx, ctxAttrs);
    if (ctx == EGL_NO_CONTEXT) {
        log::error("Cannot create shared EGL context");
        return false;
    }
    m_ctx = ctx;

    auto surf = eglCreateWindowSurface(dpy, config, (EGLNativeWindowType)m_window, nullptr);
    if (surf == EGL_NO_SURFACE) {
        log::error("Cannot create encoder EGL surface");
        return false;
    }
    m_surf = surf;

    s_presentationTime = (PFNEGLPRESENTATIONTIMEANDROIDPROC)eglGetProcAddress("eglPresentationTimeANDROID");
    std::string ext = eglQueryString(dpy, EGL_EXTENSIONS) ? eglQueryString(dpy, EGL_EXTENSIONS) : "";
    m_hasFence = ext.find("EGL_KHR_fence_sync") != std::string::npos;
    m_hasWait = false;
    if (m_hasFence) {
        s_createSync = (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
        s_destroySync = (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
        s_clientWaitSync = (PFNEGLCLIENTWAITSYNCKHRPROC)eglGetProcAddress("eglClientWaitSyncKHR");
        m_hasFence = s_createSync && s_destroySync && s_clientWaitSync;
    }
    if (m_hasFence && ext.find("EGL_KHR_wait_sync") != std::string::npos) {
        s_waitSync = (PFNEGLWAITSYNCKHRPROC)eglGetProcAddress("eglWaitSyncKHR");
        m_hasWait = s_waitSync != nullptr;
    }

    auto prevCtx = eglGetCurrentContext();
    auto prevDraw = eglGetCurrentSurface(EGL_DRAW);
    auto prevRead = eglGetCurrentSurface(EGL_READ);
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) {
        log::error("Cannot bind encoder EGL context");
        return false;
    }

    m_program = buildProgram(kVertex, kFragment);
    bool good = m_program != 0;
    if (good) {
        m_posLoc = glGetAttribLocation(m_program, "p");
        m_texLoc = glGetUniformLocation(m_program, "t");
        glGenBuffers(1, &m_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
        for (auto& slot : m_slots) {
            glGenTextures(1, &slot.tex);
            glBindTexture(GL_TEXTURE_2D, slot.tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, m_srcW, m_srcH, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glFinish();
    } else {
        log::error("Blit shader failed to build");
    }
    eglSwapInterval(dpy, 0);
    eglMakeCurrent(dpy, prevDraw, prevRead, prevCtx);
    return good;
}

void MediaCodecBackend::submit(int64_t ptsUs) {
    if (m_failed || !m_ctx) return;

    auto dpy = (EGLDisplay)m_dpy;
    auto draw = eglGetCurrentSurface(EGL_DRAW);
    if (draw == EGL_NO_SURFACE || eglGetCurrentContext() != (EGLContext)m_gameCtx) {
        log::error("Game EGL context changed");
        m_failed = true;
        return;
    }

    if (!m_sizeOk || (m_frameNo++ & kSizeCheckMask) == 0) {
        EGLint sw = 0, sh = 0;
        eglQuerySurface(dpy, draw, EGL_WIDTH, &sw);
        eglQuerySurface(dpy, draw, EGL_HEIGHT, &sh);
        m_sizeOk = sw == m_srcW && sh == m_srcH;
    }
    if (!m_sizeOk) return;

    Slot& slot = m_slots[m_prod];
    void* release = nullptr;
    {
        std::lock_guard l(m_frameMtx);
        if (slot.filled) {
            m_dropped++;
            return;
        }
        release = std::exchange(slot.release, nullptr);
    }
    if (release) {
        s_waitSync(dpy, release, 0);
        s_destroySync(dpy, release);
    }

    GLint prevTex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glBindTexture(GL_TEXTURE_2D, slot.tex);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, m_srcW, m_srcH);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex);

    EGLSyncKHR sync = m_hasFence ? s_createSync(dpy, EGL_SYNC_FENCE_KHR, nullptr) : EGL_NO_SYNC_KHR;
    if (sync != EGL_NO_SYNC_KHR) glFlush();
    else glFinish();

    {
        std::lock_guard l(m_frameMtx);
        slot.acquire = sync;
        slot.ptsUs = ptsUs;
        slot.filled = true;
    }
    m_frameCv.notify_one();
    m_prod = (m_prod + 1) % kSlots;
}

void MediaCodecBackend::renderLoop() {
    auto dpy = (EGLDisplay)m_dpy;
    auto surf = (EGLSurface)m_surf;
    if (!eglMakeCurrent(dpy, surf, surf, (EGLContext)m_ctx)) {
        log::error("Cannot bind encoder EGL context");
        m_failed = true;
        return;
    }

    glDisable(GL_DITHER);
    glUseProgram(m_program);
    glUniform1i(m_texLoc, 0);
    glViewport(0, 0, m_encW, m_encH);
    glEnableVertexAttribArray(m_posLoc);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glVertexAttribPointer(m_posLoc, 2, GL_FLOAT, GL_FALSE, 0, nullptr);

    size_t next = 0;
    while (true) {
        Slot& slot = m_slots[next];
        void* acquire = nullptr;
        int64_t ptsUs = 0;
        {
            std::unique_lock l(m_frameMtx);
            m_frameCv.wait(l, [&] { return slot.filled || m_renderStop; });
            if (!slot.filled) break;
            acquire = std::exchange(slot.acquire, nullptr);
            ptsUs = slot.ptsUs;
        }
        if (acquire) {
            if (m_hasWait) s_waitSync(dpy, acquire, 0);
            else s_clientWaitSync(dpy, acquire, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, EGL_FOREVER_KHR);
            s_destroySync(dpy, acquire);
        }

        glBindTexture(GL_TEXTURE_2D, slot.tex);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        EGLSyncKHR release = m_hasWait ? s_createSync(dpy, EGL_SYNC_FENCE_KHR, nullptr) : EGL_NO_SYNC_KHR;
        if (release == EGL_NO_SYNC_KHR) glFinish();

        if (s_presentationTime) s_presentationTime(dpy, surf, ptsUs * 1000);
        bool swapped = eglSwapBuffers(dpy, surf);

        {
            std::lock_guard l(m_frameMtx);
            slot.release = release;
            slot.filled = false;
        }
        if (!swapped) {
            log::error("Encoder surface swap failed");
            m_failed = true;
            break;
        }
        next = (next + 1) % kSlots;
    }

    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

void MediaCodecBackend::stopRender() {
    {
        std::lock_guard l(m_frameMtx);
        m_renderStop = true;
    }
    m_frameCv.notify_one();
    if (m_render.joinable()) m_render.join();
}

void MediaCodecBackend::drainLoop() {
    while (true) {
        AMediaCodecBufferInfo info;
        ssize_t i = AMediaCodec_dequeueOutputBuffer(m_codec, &info, 10'000);

        if (i >= 0) {
            bool eos = info.flags & kBufferFlagEndOfStream;
            if (!(info.flags & kBufferFlagCodecConfig) && info.size > 0) {
                size_t cap = 0;
                if (uint8_t* buf = AMediaCodec_getOutputBuffer(m_codec, i, &cap))
                    writeSample(false, buf, info.offset, info.size, info.presentationTimeUs, info.flags);
            }
            AMediaCodec_releaseOutputBuffer(m_codec, i, false);
            if (eos) break;
        } else if (i == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            bool added;
            {
                std::lock_guard l(m_muxMtx);
                added = m_cur && ensureTrackLocked(*m_cur, false);
            }
            if (!added || m_failed) {
                log::error("Muxer failed to start");
                m_failed = true;
                break;
            }
        } else if (i == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            if (m_stopping && nowMs() > m_deadlineMs) {
                log::warn("Encoder did not finish in time");
                break;
            }
        } else if (i != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            log::error("Encoder error {}", (long)i);
            m_failed = true;
            break;
        }
    }
}

bool MediaCodecBackend::openSegment(Segment& seg, std::filesystem::path const& file) {
    seg.fd = open(file.c_str(), O_CREAT | O_TRUNC | O_RDWR, 0644);
    if (seg.fd < 0) {
        log::error("Cannot open {}", file.string());
        return false;
    }
    seg.muxer = AMediaMuxer_new(seg.fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4);
    return seg.muxer != nullptr;
}

void MediaCodecBackend::closeSegment(Segment& seg) {
    if (seg.muxer) {
        if (seg.started) AMediaMuxer_stop(seg.muxer);
        AMediaMuxer_delete(seg.muxer);
        seg.muxer = nullptr;
    }
    if (seg.fd >= 0) {
        close(seg.fd);
        seg.fd = -1;
    }
    if (seg.closed) std::exchange(seg.closed, nullptr)();
}

void MediaCodecBackend::retire(std::unique_ptr<Segment> seg) {
    {
        std::lock_guard l(m_closeMtx);
        m_closeQueue.push_back(std::move(seg));
    }
    m_closeCv.notify_one();
}

void MediaCodecBackend::closeLoop() {
    while (true) {
        std::unique_ptr<Segment> seg;
        {
            std::unique_lock l(m_closeMtx);
            m_closeCv.wait(l, [&] { return !m_closeQueue.empty() || m_closeQuit; });
            if (m_closeQueue.empty()) return;
            seg = std::move(m_closeQueue.front());
            m_closeQueue.pop_front();
        }
        closeSegment(*seg);
    }
}

bool MediaCodecBackend::ensureTrackLocked(Segment& seg, bool audio) {
    int& track = audio ? seg.audioTrack : seg.videoTrack;
    if (track >= 0) return true;
    AMediaFormat* f = AMediaCodec_getOutputFormat(audio ? m_audioCodec : m_codec);
    if (!f) return false;
    track = AMediaMuxer_addTrack(seg.muxer, f);
    AMediaFormat_delete(f);
    if (track < 0) return false;
    startIfReadyLocked(seg);
    return true;
}

void MediaCodecBackend::startIfReadyLocked(Segment& seg) {
    if (seg.started || seg.videoTrack < 0 || (m_audioOn && seg.audioTrack < 0)) return;
    if (AMediaMuxer_start(seg.muxer) != AMEDIA_OK) {
        m_failed = true;
        return;
    }
    seg.started = true;
    for (auto& p : seg.pending) {
        AMediaCodecBufferInfo info{0, (int32_t)p.data.size(), p.ptsUs, p.flags};
        AMediaMuxer_writeSampleData(seg.muxer, p.track, p.data.data(), &info);
    }
    seg.pending.clear();
}

void MediaCodecBackend::emitLocked(Segment& seg, bool audio, uint8_t const* data, int32_t size, int64_t ptsUs, uint32_t flags) {
    int track = audio ? seg.audioTrack : seg.videoTrack;
    if (track < 0) return;
    int64_t t = std::max<int64_t>(0, ptsUs - seg.baseUs);
    if (seg.started) {
        AMediaCodecBufferInfo info{0, size, t, flags};
        AMediaMuxer_writeSampleData(seg.muxer, track, data, &info);
        return;
    }
    PendingSample p;
    p.track = track;
    p.data.assign(data, data + size);
    p.ptsUs = t;
    p.flags = flags;
    seg.pending.push_back(std::move(p));
}

void MediaCodecBackend::routeAudioLocked(uint8_t const* data, int32_t size, int64_t ptsUs, uint32_t flags) {
    if (m_old) {
        if (ptsUs < m_switchUs) {
            emitLocked(*m_old, true, data, size, ptsUs, flags);
            return;
        }
        retire(std::move(m_old));
    }
    if (m_cur) emitLocked(*m_cur, true, data, size, ptsUs, flags);
}

void MediaCodecBackend::flushHoldLocked() {
    auto held = std::move(m_hold);
    m_hold.clear();
    for (auto& p : held) routeAudioLocked(p.data.data(), (int32_t)p.data.size(), p.ptsUs, p.flags);
}

bool MediaCodecBackend::switchLocked(int64_t ptsUs) {
    m_next->baseUs = ptsUs;
    if (!ensureTrackLocked(*m_next, false) || (m_audioOn && !ensureTrackLocked(*m_next, true))) {
        log::error("Cannot prepare next segment");
        m_failed = true;
        return false;
    }
    m_switchUs = ptsUs;
    m_old = std::move(m_cur);
    m_cur = std::move(m_next);
    if (!m_audioOn) {
        flushHoldLocked();
        if (m_old) retire(std::move(m_old));
    }
    return true;
}

void MediaCodecBackend::writeSample(bool audio, uint8_t const* data, int32_t offset, int32_t size, int64_t ptsUs, uint32_t flags) {
    std::lock_guard l(m_muxMtx);
    if (audio) {
        if (m_next) {
            PendingSample p;
            p.data.assign(data + offset, data + offset + size);
            p.ptsUs = ptsUs;
            p.flags = flags;
            m_hold.push_back(std::move(p));
            return;
        }
        flushHoldLocked();
        routeAudioLocked(data + offset, size, ptsUs, flags);
        return;
    }
    if (m_next && (flags & kBufferFlagKeyFrame) && !switchLocked(ptsUs)) return;
    if (m_cur) emitLocked(*m_cur, false, data + offset, size, ptsUs, flags);
}

void MediaCodecBackend::requestSync() {
    if (!m_setParams) return;
    AMediaFormat* f = AMediaFormat_new();
    AMediaFormat_setInt32(f, "request-sync-frame", 0);
    ((SetParametersFn)m_setParams)(m_codec, f);
    AMediaFormat_delete(f);
}

bool MediaCodecBackend::roll(std::filesystem::path const& next, std::function<void()> const& onClosed) {
    if (!m_codec || m_failed || m_stopping) return false;
    {
        std::lock_guard l(m_muxMtx);
        if (m_next || m_old || !m_cur || !m_cur->started) return false;
    }
    auto seg = std::make_unique<Segment>();
    if (!openSegment(*seg, next)) {
        closeSegment(*seg);
        return false;
    }
    {
        std::lock_guard l(m_muxMtx);
        m_cur->closed = onClosed;
        m_next = std::move(seg);
    }
    requestSync();
    return true;
}

void MediaCodecBackend::disableAudio() {
    std::lock_guard l(m_muxMtx);
    m_audioOn = false;
    if (!m_next) {
        flushHoldLocked();
        if (m_old) retire(std::move(m_old));
    }
    if (m_cur) startIfReadyLocked(*m_cur);
    if (m_next) startIfReadyLocked(*m_next);
}

bool MediaCodecBackend::openAudio(int sampleRate) {
    m_audioCodec = AMediaCodec_createEncoderByType("audio/mp4a-latm");
    if (!m_audioCodec) return false;

    AMediaFormat* f = AMediaFormat_new();
    AMediaFormat_setString(f, "mime", "audio/mp4a-latm");
    AMediaFormat_setInt32(f, "sample-rate", sampleRate);
    AMediaFormat_setInt32(f, "channel-count", AudioCapture::kChannels);
    AMediaFormat_setInt32(f, "bitrate", kAudioBitrate);
    AMediaFormat_setInt32(f, "aac-profile", kAacProfileLc);
    AMediaFormat_setInt32(f, "max-input-size", (int)(kAudioChunk * AudioCapture::kChannels * sizeof(int16_t) * 4));

    media_status_t st = AMediaCodec_configure(m_audioCodec, f, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(f);
    if (st == AMEDIA_OK && AMediaCodec_start(m_audioCodec) == AMEDIA_OK) return true;

    AMediaCodec_delete(m_audioCodec);
    m_audioCodec = nullptr;
    return false;
}

void MediaCodecBackend::audioLoop() {
    auto& capture = AudioCapture::get();
    int64_t framesIn = 0;
    bool inputDone = false;
    bool outputDone = false;
    bool error = false;

    auto drainOutput = [&] {
        while (true) {
            AMediaCodecBufferInfo info;
            ssize_t o = AMediaCodec_dequeueOutputBuffer(m_audioCodec, &info, 0);
            if (o >= 0) {
                bool eos = info.flags & kBufferFlagEndOfStream;
                if (!(info.flags & kBufferFlagCodecConfig) && info.size > 0) {
                    size_t cap = 0;
                    if (uint8_t* buf = AMediaCodec_getOutputBuffer(m_audioCodec, o, &cap))
                        writeSample(true, buf, info.offset, info.size, info.presentationTimeUs, info.flags);
                }
                AMediaCodec_releaseOutputBuffer(m_audioCodec, o, false);
                if (eos) {
                    outputDone = true;
                    return;
                }
            } else if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                bool added;
                {
                    std::lock_guard l(m_muxMtx);
                    added = m_cur && ensureTrackLocked(*m_cur, true);
                }
                if (!added) {
                    error = true;
                    return;
                }
            } else if (o != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
                if (o != AMEDIACODEC_INFO_TRY_AGAIN_LATER) error = true;
                return;
            }
        }
    };

    while (!outputDone && !error) {
        if (m_stopping && nowMs() > m_deadlineMs) {
            log::warn("Audio encoder did not finish in time");
            break;
        }

        bool progressed = false;
        if (!inputDone) {
            bool live = capture.active();
            size_t avail = capture.available();
            bool ending = !live && avail == 0;
            if (avail >= kAudioChunk || !live) {
                ssize_t ib = AMediaCodec_dequeueInputBuffer(m_audioCodec, 2000);
                if (ib >= 0) {
                    int64_t pts = framesIn * 1'000'000 / m_audioRate;
                    if (ending) {
                        AMediaCodec_queueInputBuffer(m_audioCodec, ib, 0, 0, pts, kBufferFlagEndOfStream);
                        inputDone = true;
                    } else {
                        size_t cap = 0;
                        uint8_t* in = AMediaCodec_getInputBuffer(m_audioCodec, ib, &cap);
                        size_t frameBytes = AudioCapture::kChannels * sizeof(int16_t);
                        size_t n = in ? capture.readS16(reinterpret_cast<int16_t*>(in), std::min(kAudioChunk * 4, cap / frameBytes)) : 0;
                        AMediaCodec_queueInputBuffer(m_audioCodec, ib, 0, n * frameBytes, pts, 0);
                        framesIn += n;
                    }
                    progressed = true;
                }
            }
        }

        drainOutput();
        if (!progressed && !outputDone && !error)
            std::this_thread::sleep_for(std::chrono::milliseconds(inputDone ? 2 : 8));
    }

    if (error) log::error("Audio encoder failed, continuing without audio");
    disableAudio();
}

void MediaCodecBackend::stop(int64_t) {
    if (!m_codec) return;
    stopRender();
    m_deadlineMs = nowMs() + 3000;
    m_stopping = true;
    if (m_signalEos) ((SignalEosFn)m_signalEos)(m_codec);
    if (m_drain.joinable()) m_drain.join();
    if (m_audioThread.joinable()) m_audioThread.join();
    release();
}

void MediaCodecBackend::closeGl() {
    if (!m_ctx && !m_surf) return;
    auto dpy = (EGLDisplay)m_dpy;
    auto prevCtx = eglGetCurrentContext();
    auto prevDraw = eglGetCurrentSurface(EGL_DRAW);
    auto prevRead = eglGetCurrentSurface(EGL_READ);

    if (m_ctx && m_surf && eglMakeCurrent(dpy, (EGLSurface)m_surf, (EGLSurface)m_surf, (EGLContext)m_ctx)) {
        if (m_program) glDeleteProgram(m_program);
        if (m_vbo) glDeleteBuffers(1, &m_vbo);
        for (auto& slot : m_slots)
            if (slot.tex) glDeleteTextures(1, &slot.tex);
        eglMakeCurrent(dpy, prevDraw, prevRead, prevCtx);
    }
    m_program = 0;
    m_vbo = 0;
    for (auto& slot : m_slots) {
        slot.tex = 0;
        if (s_destroySync) {
            if (slot.acquire) s_destroySync(dpy, slot.acquire);
            if (slot.release) s_destroySync(dpy, slot.release);
        }
        slot.acquire = nullptr;
        slot.release = nullptr;
        slot.filled = false;
    }
    if (m_surf) eglDestroySurface(dpy, (EGLSurface)m_surf);
    if (m_ctx) eglDestroyContext(dpy, (EGLContext)m_ctx);
    m_surf = nullptr;
    m_ctx = nullptr;
}

void MediaCodecBackend::release() {
    stopRender();
    if (m_drain.joinable() || m_audioThread.joinable()) {
        m_stopping = true;
        m_deadlineMs = nowMs();
    }
    if (m_drain.joinable()) m_drain.join();
    if (m_audioThread.joinable()) m_audioThread.join();
    closeGl();
    {
        std::lock_guard l(m_closeMtx);
        m_closeQuit = true;
    }
    m_closeCv.notify_one();
    if (m_closer.joinable()) m_closer.join();
    {
        std::lock_guard l(m_muxMtx);
        if (m_next) closeSegment(*m_next);
        m_next.reset();
        flushHoldLocked();
        if (m_old) closeSegment(*m_old);
        m_old.reset();
        if (m_cur) closeSegment(*m_cur);
        m_cur.reset();
    }
    for (auto& seg : m_closeQueue) closeSegment(*seg);
    m_closeQueue.clear();
    if (m_audioCodec) {
        AMediaCodec_stop(m_audioCodec);
        AMediaCodec_delete(m_audioCodec);
        m_audioCodec = nullptr;
    }
    if (m_codec) {
        AMediaCodec_stop(m_codec);
        AMediaCodec_delete(m_codec);
        m_codec = nullptr;
    }
    if (m_window) {
        ANativeWindow_release(m_window);
        m_window = nullptr;
    }
}

}
