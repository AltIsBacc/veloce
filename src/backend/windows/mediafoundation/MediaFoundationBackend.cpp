#include "MediaFoundationBackend.hpp"
#include "../../../core/AudioCapture.hpp"
#include <Geode/Geode.hpp>
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <GL/gl.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>

using namespace geode::prelude;

namespace rec {

namespace {
    constexpr size_t kSlots = 3;
    constexpr size_t kAudioChunk = 1024;
    constexpr GLenum kWglAccessReadWrite = 0x0001;
    constexpr GLenum kGlTexture2D = 0x0DE1;

    using OpenInteropDeviceFn = HANDLE(WINAPI*)(void*);
    using CloseInteropDeviceFn = BOOL(WINAPI*)(HANDLE);
    using RegisterInteropObjectFn = HANDLE(WINAPI*)(HANDLE, void*, GLuint, GLenum, GLenum);
    using UnregisterInteropObjectFn = BOOL(WINAPI*)(HANDLE, HANDLE);
    using LockInteropObjectsFn = BOOL(WINAPI*)(HANDLE, GLint, HANDLE*);
    using UnlockInteropObjectsFn = BOOL(WINAPI*)(HANDLE, GLint, HANDLE*);
    using GetExtensionsStringFn = char const*(WINAPI*)(HDC);

    template <class T>
    class ComPtr {
    public:
        ComPtr() = default;
        ComPtr(ComPtr const&) = delete;
        ComPtr& operator=(ComPtr const&) = delete;
        ~ComPtr() { Reset(); }

        T* Get() const { return m_ptr; }
        T* operator->() const { return m_ptr; }
        explicit operator bool() const { return m_ptr != nullptr; }
        T** operator&() {
            Reset();
            return &m_ptr;
        }
        void Reset() {
            if (m_ptr) m_ptr->Release();
            m_ptr = nullptr;
        }

    private:
        T* m_ptr = nullptr;
    };

    template <class T>
    T getWglProc(char const* name) {
        auto proc = wglGetProcAddress(name);
        if (proc == nullptr || proc == (PROC)0x1 || proc == (PROC)0x2 || proc == (PROC)0x3 || proc == (PROC)-1) {
            return nullptr;
        }
        return reinterpret_cast<T>(proc);
    }

    bool hasExtension(char const* extensions, char const* extension) {
        if (!extensions || !extension || std::strchr(extension, ' ')) return false;
        auto length = std::strlen(extension);
        auto current = extensions;
        while ((current = std::strstr(current, extension))) {
            bool left = current == extensions || current[-1] == ' ';
            bool right = current[length] == '\0' || current[length] == ' ';
            if (left && right) return true;
            current += length;
        }
        return false;
    }
}

struct MediaFoundationBackend::State {
    struct Slot {
        ComPtr<ID3D11Texture2D> texture;
        HANDLE interopObject = nullptr;
        GLuint glTexture = 0;
    };

    ComPtr<ID3D11Device> device;
    ComPtr<IMFDXGIDeviceManager> deviceManager;
    ComPtr<IMFSinkWriter> writer;
    HANDLE interopDevice = nullptr;
    OpenInteropDeviceFn openInteropDevice = nullptr;
    CloseInteropDeviceFn closeInteropDevice = nullptr;
    RegisterInteropObjectFn registerObject = nullptr;
    UnregisterInteropObjectFn unregisterObject = nullptr;
    LockInteropObjectsFn lockObjects = nullptr;
    UnlockInteropObjectsFn unlockObjects = nullptr;
    std::array<Slot, kSlots> slots;
    UINT32 resetToken = 0;
    DWORD videoStream = 0;
    DWORD audioStream = 0;
    int width = 0;
    int height = 0;
    int fps = 60;
    int sampleRate = 48000;
    int64_t audioFrames = 0;
    bool audio = false;
    bool mfStarted = false;
    bool writing = false;
    bool comInitialized = false;
    size_t producer = 0;
    std::mutex writerMutex;

    bool initializeInterop() {
        auto getExtensions = getWglProc<GetExtensionsStringFn>("wglGetExtensionsStringARB");
        auto extensions = getExtensions ? getExtensions(wglGetCurrentDC()) : nullptr;
        if (!hasExtension(extensions, "WGL_NV_DX_interop") ||
            !hasExtension(extensions, "WGL_NV_DX_interop2")) {
            log::warn("OpenGL/D3D11 interop extensions are unavailable");
            return false;
        }

        openInteropDevice = getWglProc<OpenInteropDeviceFn>("wglDXOpenDeviceNV");
        closeInteropDevice = getWglProc<CloseInteropDeviceFn>("wglDXCloseDeviceNV");
        registerObject = getWglProc<RegisterInteropObjectFn>("wglDXRegisterObjectNV");
        unregisterObject = getWglProc<UnregisterInteropObjectFn>("wglDXUnregisterObjectNV");
        lockObjects = getWglProc<LockInteropObjectsFn>("wglDXLockObjectsNV");
        unlockObjects = getWglProc<UnlockInteropObjectsFn>("wglDXUnlockObjectsNV");
        if (!openInteropDevice || !closeInteropDevice || !registerObject ||
            !unregisterObject || !lockObjects || !unlockObjects) {
            log::warn("OpenGL/D3D11 interop entry points are unavailable");
            return false;
        }

        D3D_FEATURE_LEVEL featureLevel{};
        auto hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &device, &featureLevel, nullptr
        );
        if (FAILED(hr)) {
            log::warn("Cannot create D3D11 device: {:#x}", (uint32_t)hr);
            return false;
        }

        interopDevice = openInteropDevice(device.Get());
        if (!interopDevice) {
            log::warn("The active OpenGL driver cannot interoperate with the D3D11 device");
            return false;
        }

        for (auto& slot : slots) {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

            hr = device->CreateTexture2D(&desc, nullptr, &slot.texture);
            if (FAILED(hr)) {
                log::warn("Cannot allocate D3D11 frame texture: {:#x}", (uint32_t)hr);
                return false;
            }

            glGenTextures(1, &slot.glTexture);
            glBindTexture(GL_TEXTURE_2D, slot.glTexture);
            slot.interopObject = registerObject(
                interopDevice, slot.texture.Get(), slot.glTexture,
                kGlTexture2D, kWglAccessReadWrite
            );
            if (!slot.interopObject) {
                log::warn("Cannot register a D3D11 frame texture with OpenGL");
                return false;
            }
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        return true;
    }

    bool configureWriter(Config const& cfg) {
        auto outputType = ComPtr<IMFMediaType>();
        auto inputType = ComPtr<IMFMediaType>();
        HRESULT hr = MFCreateMediaType(&outputType);
        if (FAILED(hr)) return false;

        GUID videoSubtype = cfg.codec == "hevc" ? MFVideoFormat_HEVC : MFVideoFormat_H264;
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outputType->SetGUID(MF_MT_SUBTYPE, videoSubtype);
        outputType->SetUINT32(MF_MT_AVG_BITRATE, (UINT32)cfg.bitrateMbps * 1'000'000);
        MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(outputType.Get(), MF_MT_FRAME_RATE, fps, 1);
        MFSetAttributeRatio(outputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        outputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        hr = writer->AddStream(outputType.Get(), &videoStream);
        if (FAILED(hr)) {
            log::warn("Media Foundation does not support the requested video output: {:#x}", (uint32_t)hr);
            return false;
        }

        hr = MFCreateMediaType(&inputType);
        if (FAILED(hr)) return false;
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(inputType.Get(), MF_MT_FRAME_RATE, fps, 1);
        MFSetAttributeRatio(inputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        hr = writer->SetInputMediaType(videoStream, inputType.Get(), nullptr);
        if (FAILED(hr)) {
            log::warn("Media Foundation rejected D3D11 RGB video input: {:#x}", (uint32_t)hr);
            return false;
        }

        if (!audio) return true;

        outputType.Reset();
        inputType.Reset();
        hr = MFCreateMediaType(&outputType);
        if (FAILED(hr)) return false;
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        outputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, AudioCapture::kChannels);
        outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate);
        outputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        outputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24'000);
        outputType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        outputType->SetUINT32(MF_MT_AUDIO_PREFER_WAVEFORMATEX, TRUE);
        hr = writer->AddStream(outputType.Get(), &audioStream);
        if (FAILED(hr)) {
            log::warn("Media Foundation AAC output is unavailable: {:#x}", (uint32_t)hr);
            return false;
        }

        hr = MFCreateMediaType(&inputType);
        if (FAILED(hr)) return false;
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, AudioCapture::kChannels);
        inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate);
        inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
        inputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, AudioCapture::kChannels * sizeof(float));
        inputType->SetUINT32(
            MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
            sampleRate * AudioCapture::kChannels * sizeof(float)
        );
        hr = writer->SetInputMediaType(audioStream, inputType.Get(), nullptr);
        if (FAILED(hr)) {
            log::warn("Media Foundation rejected float PCM audio input: {:#x}", (uint32_t)hr);
            return false;
        }
        return true;
    }

    bool initialize(Config const& cfg, std::filesystem::path const& file) {
        auto cohr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        comInitialized = SUCCEEDED(cohr);

        HRESULT hr = MFStartup(MF_VERSION);
        if (FAILED(hr)) {
            log::warn("Media Foundation startup failed: {:#x}", (uint32_t)hr);
            return false;
        }
        mfStarted = true;

        auto size = CCDirector::get()->getOpenGLView()->getFrameSize();
        width = (int)size.width & ~1;
        height = (int)size.height & ~1;
        fps = std::max(1, cfg.fps);
        audio = cfg.audio;
        sampleRate = cfg.audioRate;
        if (width <= 0 || height <= 0 || !wglGetCurrentContext()) {
            log::warn("A current OpenGL context and valid frame size are required");
            return false;
        }
        if (!initializeInterop()) return false;

        hr = MFCreateDXGIDeviceManager(&resetToken, &deviceManager);
        if (FAILED(hr)) {
            log::warn("Cannot create Media Foundation D3D11 device manager: {:#x}", (uint32_t)hr);
            return false;
        }
        hr = deviceManager->ResetDevice(device.Get(), resetToken);
        if (FAILED(hr)) {
            log::warn("Cannot bind D3D11 device to Media Foundation: {:#x}", (uint32_t)hr);
            return false;
        }

        ComPtr<IMFAttributes> attributes;
        hr = MFCreateAttributes(&attributes, 3);
        if (FAILED(hr)) return false;
        hr = attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_READWRITE_USE_ONLY_HARDWARE_TRANSFORMS, TRUE);
        if (SUCCEEDED(hr)) hr = attributes->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, deviceManager.Get());
        if (FAILED(hr)) {
            log::warn("Cannot configure the hardware-only Media Foundation path: {:#x}", (uint32_t)hr);
            return false;
        }

        writer.Reset();
        hr = MFCreateSinkWriterFromURL(file.c_str(), nullptr, attributes.Get(), &writer);
        if (FAILED(hr)) {
            log::warn("Cannot create Media Foundation sink writer: {:#x}", (uint32_t)hr);
            return false;
        }
        if (!configureWriter(cfg)) return false;
        hr = writer->BeginWriting();
        if (FAILED(hr)) {
            log::warn("Cannot begin Media Foundation writing: {:#x}", (uint32_t)hr);
            return false;
        }
        writing = true;
        return true;
    }

    bool writeAudio() {
        auto& capture = AudioCapture::get();
        std::array<float, kAudioChunk * AudioCapture::kChannels> pcm{};
        while (true) {
            size_t frames = capture.read(pcm.data(), kAudioChunk);
            if (frames == 0) return true;

            ComPtr<IMFMediaBuffer> buffer;
            ComPtr<IMFSample> sample;
            DWORD bytes = (DWORD)(frames * AudioCapture::kChannels * sizeof(float));
            HRESULT hr = MFCreateMemoryBuffer(bytes, &buffer);
            if (FAILED(hr)) return false;
            BYTE* dst = nullptr;
            DWORD maxLength = 0;
            DWORD currentLength = 0;
            hr = buffer->Lock(&dst, &maxLength, &currentLength);
            if (FAILED(hr)) return false;
            std::memcpy(dst, pcm.data(), bytes);
            buffer->Unlock();
            hr = buffer->SetCurrentLength(bytes);
            if (FAILED(hr)) return false;
            hr = MFCreateSample(&sample);
            if (FAILED(hr)) return false;
            hr = sample->AddBuffer(buffer.Get());
            if (FAILED(hr)) return false;
            LONGLONG sampleTime = audioFrames * 10'000'000LL / sampleRate;
            LONGLONG duration = (LONGLONG)frames * 10'000'000LL / sampleRate;
            hr = sample->SetSampleTime(sampleTime);
            if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(duration);
            if (FAILED(hr)) return false;
            hr = writer->WriteSample(audioStream, sample.Get());
            if (FAILED(hr)) return false;
            audioFrames += frames;
        }
    }

    void shutdown(bool finalize) {
        if (writer && writing && finalize) {
            std::lock_guard lock(writerMutex);
            if (audio && !writeAudio()) {
                log::error("Media Foundation audio drain failed");
            }
            HRESULT hr = writer->Finalize();
            if (FAILED(hr)) log::error("Media Foundation finalization failed: {:#x}", (uint32_t)hr);
        }
        writing = false;
        writer.Reset();
        for (auto& slot : slots) {
            if (slot.interopObject && unregisterObject && interopDevice) {
                unregisterObject(interopDevice, slot.interopObject);
                slot.interopObject = nullptr;
            }
            if (slot.glTexture) {
                glDeleteTextures(1, &slot.glTexture);
                slot.glTexture = 0;
            }
            slot.texture.Reset();
        }
        if (interopDevice && closeInteropDevice) {
            closeInteropDevice(interopDevice);
            interopDevice = nullptr;
        }
        deviceManager.Reset();
        device.Reset();
        if (mfStarted) {
            MFShutdown();
            mfStarted = false;
        }
        if (comInitialized) {
            CoUninitialize();
            comInitialized = false;
        }
    }
};

MediaFoundationBackend::MediaFoundationBackend() = default;

MediaFoundationBackend::~MediaFoundationBackend() {
    release(true);
}

bool MediaFoundationBackend::start(Config const& cfg, std::filesystem::path const& outFile) {
    m_failed = false;
    m_dropped = 0;
    m_state = std::make_unique<State>();
    if (m_state->initialize(cfg, outFile)) return true;
    release(false);
    return false;
}

void MediaFoundationBackend::submit(int64_t ptsUs) {
    if (!m_state || m_failed) return;
    auto& state = *m_state;
    auto& slot = state.slots[state.producer];
    if (!state.lockObjects(state.interopDevice, 1, &slot.interopObject)) {
        ++m_dropped;
        return;
    }

    GLint previousTexture = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glBindTexture(GL_TEXTURE_2D, slot.glTexture);
    glCopyTexSubImage2D(
        GL_TEXTURE_2D, 0, 0, 0, 0, 0, state.width, state.height
    );
    glFlush();
    glBindTexture(GL_TEXTURE_2D, (GLuint)previousTexture);
    if (!state.unlockObjects(state.interopDevice, 1, &slot.interopObject)) {
        log::error("Cannot unlock OpenGL/D3D11 frame texture");
        m_failed = true;
        return;
    }

    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    HRESULT hr = MFCreateDXGISurfaceBuffer(
        __uuidof(ID3D11Texture2D), slot.texture.Get(), 0, FALSE, &buffer
    );
    if (SUCCEEDED(hr)) hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr)) hr = sample->SetSampleTime(ptsUs * 10);
    if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(10'000'000LL / state.fps);
    if (SUCCEEDED(hr)) {
        std::lock_guard lock(state.writerMutex);
        hr = state.writer->WriteSample(state.videoStream, sample.Get());
        if (SUCCEEDED(hr) && state.audio) {
            if (!state.writeAudio()) hr = E_FAIL;
        }
    }
    if (FAILED(hr)) {
        log::error("Media Foundation frame submission failed: {:#x}", (uint32_t)hr);
        m_failed = true;
        return;
    }
    state.producer = (state.producer + 1) % kSlots;
}

void MediaFoundationBackend::stop(int64_t) {
    if (!m_state) return;
    release(true);
}

void MediaFoundationBackend::release(bool finalize) {
    if (!m_state) return;
    m_state->shutdown(finalize);
    m_state.reset();
}

}
