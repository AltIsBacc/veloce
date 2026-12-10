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

using namespace geode::prelude;

namespace {
    constexpr int kAvcProfileHigh = 8;
    constexpr int kColorFormatSurface = 0x7F000789;
    constexpr int kBitrateModeVbr = 1;
    constexpr int kBufferFlagCodecConfig = 2;
    constexpr int kBufferFlagEndOfStream = 4;
    constexpr int kAacProfileLc = 2;
    constexpr int kAudioBitrate = 192'000;
    constexpr size_t kAudioChunk = 1024;

    using CreateInputSurfaceFn = media_status_t (*)(AMediaCodec*, ANativeWindow**);
    using SignalEosFn = media_status_t (*)(AMediaCodec*);

    PFNEGLPRESENTATIONTIMEANDROIDPROC s_presentationTime = nullptr;
    PFNEGLCREATESYNCKHRPROC s_createSync = nullptr;
    PFNEGLDESTROYSYNCKHRPROC s_destroySync = nullptr;
    PFNEGLWAITSYNCKHRPROC s_waitSync = nullptr;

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

    m_fd = open(outFile.c_str(), O_CREAT | O_TRUNC | O_RDWR, 0644);
    if (m_fd < 0) {
        log::error("Cannot open {}", outFile.string());
        release();
        return false;
    }
    m_muxer = AMediaMuxer_new(m_fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4);
    if (!m_muxer || !openGl()) {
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
    m_track = -1;
    m_audioTrack = -1;
    m_muxStarted = false;
    m_pending.clear();
    m_drain = std::thread([this] { drainLoop(); });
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
    m_hasFence = ext.find("EGL_KHR_fence_sync") != std::string::npos
        && ext.find("EGL_KHR_wait_sync") != std::string::npos;
    if (m_hasFence) {
        s_createSync = (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
        s_destroySync = (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
        s_waitSync = (PFNEGLWAITSYNCKHRPROC)eglGetProcAddress("eglWaitSyncKHR");
        m_hasFence = s_createSync && s_destroySync && s_waitSync;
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
        glGenTextures(1, &m_tex);
        glBindTexture(GL_TEXTURE_2D, m_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, m_srcW, m_srcH, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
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
    auto curCtx = eglGetCurrentContext();
    auto curDraw = eglGetCurrentSurface(EGL_DRAW);
    auto curRead = eglGetCurrentSurface(EGL_READ);
    if (curCtx != (EGLContext)m_gameCtx || curDraw == EGL_NO_SURFACE) {
        log::error("Game EGL context changed");
        m_failed = true;
        return;
    }

    EGLint sw = 0, sh = 0;
    eglQuerySurface(dpy, curDraw, EGL_WIDTH, &sw);
    eglQuerySurface(dpy, curDraw, EGL_HEIGHT, &sh);
    if (sw != m_srcW || sh != m_srcH) return;

    GLint prevTex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glBindTexture(GL_TEXTURE_2D, m_tex);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, m_srcW, m_srcH);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex);

    EGLSyncKHR sync = EGL_NO_SYNC_KHR;
    if (m_hasFence) {
        sync = s_createSync(dpy, EGL_SYNC_FENCE_KHR, nullptr);
        glFlush();
    } else {
        glFinish();
    }

    if (!eglMakeCurrent(dpy, (EGLSurface)m_surf, (EGLSurface)m_surf, (EGLContext)m_ctx)) {
        if (sync != EGL_NO_SYNC_KHR) s_destroySync(dpy, sync);
        m_failed = true;
        return;
    }
    if (sync != EGL_NO_SYNC_KHR) {
        s_waitSync(dpy, sync, 0);
        s_destroySync(dpy, sync);
    }

    glViewport(0, 0, m_encW, m_encH);
    glUseProgram(m_program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_tex);
    glUniform1i(m_texLoc, 0);
    glEnableVertexAttribArray(m_posLoc);
    glVertexAttribPointer(m_posLoc, 2, GL_FLOAT, GL_FALSE, 0, kQuad);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (s_presentationTime) s_presentationTime(dpy, (EGLSurface)m_surf, ptsUs * 1000);
    eglSwapBuffers(dpy, (EGLSurface)m_surf);

    eglMakeCurrent(dpy, curDraw, curRead, curCtx);
}

void MediaCodecBackend::drainLoop() {
    while (true) {
        AMediaCodecBufferInfo info;
        ssize_t i = AMediaCodec_dequeueOutputBuffer(m_codec, &info, 10'000);

        if (i >= 0) {
            bool eos = info.flags & kBufferFlagEndOfStream;
            if (!(info.flags & kBufferFlagCodecConfig) && info.size > 0 && m_track >= 0) {
                size_t cap = 0;
                if (uint8_t* buf = AMediaCodec_getOutputBuffer(m_codec, i, &cap))
                    writeSample(m_track, buf, info.offset, info.size, info.presentationTimeUs, info.flags);
            }
            AMediaCodec_releaseOutputBuffer(m_codec, i, false);
            if (eos) break;
        } else if (i == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* f = AMediaCodec_getOutputFormat(m_codec);
            bool added = addTrack(f, m_track);
            AMediaFormat_delete(f);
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

bool MediaCodecBackend::addTrack(AMediaFormat* format, int& track) {
    std::lock_guard l(m_muxMtx);
    track = AMediaMuxer_addTrack(m_muxer, format);
    if (track < 0) return false;
    startMuxerIfReady();
    return true;
}

void MediaCodecBackend::startMuxerIfReady() {
    if (m_muxStarted || m_track < 0 || (m_audioOn && m_audioTrack < 0)) return;
    if (AMediaMuxer_start(m_muxer) != AMEDIA_OK) {
        m_failed = true;
        return;
    }
    m_muxStarted = true;
    for (auto& p : m_pending) {
        AMediaCodecBufferInfo info{0, (int32_t)p.data.size(), p.ptsUs, p.flags};
        AMediaMuxer_writeSampleData(m_muxer, p.track, p.data.data(), &info);
    }
    m_pending.clear();
}

void MediaCodecBackend::writeSample(int track, uint8_t const* data, int32_t offset, int32_t size, int64_t ptsUs, uint32_t flags) {
    std::lock_guard l(m_muxMtx);
    if (m_muxStarted) {
        AMediaCodecBufferInfo info{offset, size, ptsUs, flags};
        AMediaMuxer_writeSampleData(m_muxer, track, data, &info);
        return;
    }
    PendingSample p;
    p.track = track;
    p.data.assign(data + offset, data + offset + size);
    p.ptsUs = ptsUs;
    p.flags = flags;
    m_pending.push_back(std::move(p));
}

void MediaCodecBackend::disableAudio() {
    std::lock_guard l(m_muxMtx);
    m_audioOn = false;
    startMuxerIfReady();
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
    std::vector<float> pcm(kAudioChunk * AudioCapture::kChannels);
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
                if (!(info.flags & kBufferFlagCodecConfig) && info.size > 0 && m_audioTrack >= 0) {
                    size_t cap = 0;
                    if (uint8_t* buf = AMediaCodec_getOutputBuffer(m_audioCodec, o, &cap))
                        writeSample(m_audioTrack, buf, info.offset, info.size, info.presentationTimeUs, info.flags);
                }
                AMediaCodec_releaseOutputBuffer(m_audioCodec, o, false);
                if (eos) {
                    outputDone = true;
                    return;
                }
            } else if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat* f = AMediaCodec_getOutputFormat(m_audioCodec);
                bool added = addTrack(f, m_audioTrack);
                AMediaFormat_delete(f);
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
            if (avail > 0 || ending) {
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
                        size_t n = in ? capture.read(pcm.data(), std::min(kAudioChunk, cap / frameBytes)) : 0;
                        auto* out = reinterpret_cast<int16_t*>(in);
                        for (size_t i = 0; i < n * AudioCapture::kChannels; i++)
                            out[i] = (int16_t)(std::clamp(pcm[i], -1.f, 1.f) * 32767.f);
                        AMediaCodec_queueInputBuffer(m_audioCodec, ib, 0, n * frameBytes, pts, 0);
                        framesIn += n;
                    }
                    progressed = true;
                }
            }
        }

        drainOutput();
        if (!progressed && !outputDone && !error) std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }

    if (error) log::error("Audio encoder failed, continuing without audio");
    disableAudio();
}

void MediaCodecBackend::stop(int64_t) {
    if (!m_codec) return;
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
        if (m_tex) glDeleteTextures(1, &m_tex);
        eglMakeCurrent(dpy, prevDraw, prevRead, prevCtx);
    }
    m_program = 0;
    m_tex = 0;
    if (m_surf) eglDestroySurface(dpy, (EGLSurface)m_surf);
    if (m_ctx) eglDestroyContext(dpy, (EGLContext)m_ctx);
    m_surf = nullptr;
    m_ctx = nullptr;
}

void MediaCodecBackend::release() {
    if (m_drain.joinable() || m_audioThread.joinable()) {
        m_stopping = true;
        m_deadlineMs = nowMs();
    }
    if (m_drain.joinable()) m_drain.join();
    if (m_audioThread.joinable()) m_audioThread.join();
    closeGl();
    if (m_muxer) {
        if (m_muxStarted) AMediaMuxer_stop(m_muxer);
        AMediaMuxer_delete(m_muxer);
        m_muxer = nullptr;
    }
    if (m_audioCodec) {
        AMediaCodec_stop(m_audioCodec);
        AMediaCodec_delete(m_audioCodec);
        m_audioCodec = nullptr;
    }
    m_muxStarted = false;
    m_pending.clear();
    m_audioTrack = -1;
    if (m_codec) {
        AMediaCodec_stop(m_codec);
        AMediaCodec_delete(m_codec);
        m_codec = nullptr;
    }
    if (m_window) {
        ANativeWindow_release(m_window);
        m_window = nullptr;
    }
    if (m_fd >= 0) {
        close(m_fd);
        m_fd = -1;
    }
    m_track = -1;
}

}
