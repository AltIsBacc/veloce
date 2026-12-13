#include "MediaFoundationBackend.hpp"
#include "../../../core/AudioCapture.hpp"
#include "../../../core/TaskQueue.hpp"
#include <Geode/Geode.hpp>
#include <Windows.h>
#include <d3d10_1.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <strmif.h>
#include <GL/gl.h>
#include <codecapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

using namespace geode::prelude;

namespace rec {

namespace {
    constexpr size_t kMaxPending = 2;
    constexpr size_t kSlots = kMaxPending + 1;
    constexpr size_t kMinPooledFrames = 8;
    constexpr size_t kMaxPooledFrames = 32;
    constexpr size_t kPoolBudgetBytes = 256ull * 1024 * 1024;
    constexpr int64_t kGpuWaitUs = 200'000;
    constexpr size_t kAudioChunk = 1024;
    constexpr size_t kMaxClosing = 2;
    constexpr GLenum kGlFramebuffer = 0x8D40;
    constexpr GLenum kGlReadFramebuffer = 0x8CA8;
    constexpr GLenum kGlDrawFramebuffer = 0x8CA9;
    constexpr GLenum kGlReadFramebufferBinding = 0x8CAA;
    constexpr GLenum kGlDrawFramebufferBinding = 0x8CA6;
    constexpr GLenum kGlColorAttachment0 = 0x8CE0;
    constexpr GLenum kGlFramebufferComplete = 0x8CD5;
    constexpr GLenum kGlSampleBuffers = 0x80A8;
    constexpr GLenum kGlBack = 0x0405;
    constexpr GLenum kWglAccessReadWrite = 0x0001;
    constexpr GLenum kGlTexture2D = 0x0DE1;

    using GenFramebuffersFn = void(APIENTRY*)(GLsizei, GLuint*);
    using DeleteFramebuffersFn = void(APIENTRY*)(GLsizei, GLuint const*);
    using BindFramebufferFn = void(APIENTRY*)(GLenum, GLuint);
    using FramebufferTexture2DFn = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint);
    using CheckFramebufferStatusFn = GLenum(APIENTRY*)(GLenum);
    using BlitFramebufferFn = void(APIENTRY*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
    using OpenInteropDeviceFn = HANDLE(WINAPI*)(void*);
    using CloseInteropDeviceFn = BOOL(WINAPI*)(HANDLE);
    using RegisterInteropObjectFn = HANDLE(WINAPI*)(HANDLE, void*, GLuint, GLenum, GLenum);
    using UnregisterInteropObjectFn = BOOL(WINAPI*)(HANDLE, HANDLE);
    using LockInteropObjectsFn = BOOL(WINAPI*)(HANDLE, GLint, HANDLE*);
    using UnlockInteropObjectsFn = BOOL(WINAPI*)(HANDLE, GLint, HANDLE*);
    using GetExtensionsStringFn = char const*(WINAPI*)(HDC);

    struct ComScope {
        bool initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        ~ComScope() {
            if (initialized) CoUninitialize();
        }
    };

    template <class T>
    T getWglProc(char const* name);

    struct GLFunctions {
        GenFramebuffersFn genFramebuffers = nullptr;
        DeleteFramebuffersFn deleteFramebuffers = nullptr;
        BindFramebufferFn bindFramebuffer = nullptr;
        FramebufferTexture2DFn framebufferTexture2D = nullptr;
        CheckFramebufferStatusFn checkFramebufferStatus = nullptr;
        BlitFramebufferFn blitFramebuffer = nullptr;

        bool load() {
            genFramebuffers = getWglProc<GenFramebuffersFn>("glGenFramebuffers");
            deleteFramebuffers = getWglProc<DeleteFramebuffersFn>("glDeleteFramebuffers");
            bindFramebuffer = getWglProc<BindFramebufferFn>("glBindFramebuffer");
            framebufferTexture2D = getWglProc<FramebufferTexture2DFn>("glFramebufferTexture2D");
            checkFramebufferStatus = getWglProc<CheckFramebufferStatusFn>("glCheckFramebufferStatus");
            blitFramebuffer = getWglProc<BlitFramebufferFn>("glBlitFramebuffer");
            return genFramebuffers && deleteFramebuffers && bindFramebuffer &&
                framebufferTexture2D && checkFramebufferStatus && blitFramebuffer;
        }
    };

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

    void setColorInfo(IMFMediaType* type) {
        type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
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
    struct StageTime {
        int64_t total = 0;
        int64_t worst = 0;

        void add(int64_t ticks) {
            total += ticks;
            worst = std::max(worst, ticks);
        }
    };

    struct Segment {
        ComPtr<IMFSinkWriter> writer;
        DWORD videoStream = 0;
        DWORD audioStream = 0;
        int64_t baseUs = 0;
        int64_t audioFrames = 0;
        std::filesystem::path file;
        std::function<void()> closed;
    };

    struct Slot {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11VideoProcessorInputView> inputView;
        ComPtr<ID3D11Query> converted;
        ComPtr<IMFSample> sample;
        HANDLE interopObject = nullptr;
        GLuint glTexture = 0;
    };

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> deviceContext;
    ComPtr<ID3D11VideoDevice> videoDevice;
    ComPtr<ID3D11VideoContext> videoContext;
    ComPtr<ID3D11VideoProcessorEnumerator> processorEnumerator;
    ComPtr<ID3D11VideoProcessor> processor;
    ComPtr<IMFDXGIDeviceManager> deviceManager;
    std::unique_ptr<Segment> current;
    std::unique_ptr<Segment> upcoming;
    std::mutex upcomingMutex;
    std::atomic_bool upcomingReady = false;
    std::atomic_bool upcomingFailed = false;
    bool rolling = false;
    Config config;
    GLFunctions gl;
    HANDLE interopDevice = nullptr;
    OpenInteropDeviceFn openInteropDevice = nullptr;
    CloseInteropDeviceFn closeInteropDevice = nullptr;
    RegisterInteropObjectFn registerObject = nullptr;
    UnregisterInteropObjectFn unregisterObject = nullptr;
    LockInteropObjectsFn lockObjects = nullptr;
    UnlockInteropObjectsFn unlockObjects = nullptr;
    std::array<Slot, kSlots> slots;
    size_t nextSlot = 0;
    size_t pendingFrames = 0;
    ComPtr<IMFVideoSampleAllocatorEx> frameAllocator;
    std::map<std::pair<ID3D11Texture2D*, UINT>, ComPtr<ID3D11VideoProcessorOutputView>> outputViews;
    DWORD maxPooledFrames = kMinPooledFrames;
    bool poolEmptyLogged = false;
    std::atomic<uint64_t>* dropped = nullptr;
    StageTime glStage;
    StageTime convertStage;
    StageTime writeStage;
    unsigned timedFrames = 0;
    int64_t frequency = 1;
    UINT32 resetToken = 0;
    int width = 0;
    int height = 0;
    int fps = 60;
    int sampleRate = 48000;
    UINT32 frameLength = 0;
    UINT frameNumber = 0;
    bool audio = false;
    bool resolveMultisample = false;
    bool mfStarted = false;
    bool comInitialized = false;
    bool sizeMismatchLogged = false;
    bool glErrorLogged = false;
    unsigned glErrorStreak = 0;
    GLuint captureFramebuffer = 0;
    GLuint resolveFramebuffer = 0;
    GLuint resolveTexture = 0;
    LUID adapterLuid{};
    std::mutex writerMutex;
    TaskQueue preparer;
    TaskQueue closer;

    static int64_t ticks() {
        LARGE_INTEGER value;
        QueryPerformanceCounter(&value);
        return value.QuadPart;
    }

    int64_t micros(int64_t value) const {
        return value * 1'000'000 / frequency;
    }

    void finishFrame(uint64_t dropped) {
        if (++timedFrames < 300) return;
        log::debug(
            "Frame timing over {} frames (avg/max us): capture {}/{}, convert {}/{}, write {}/{}, dropped {}",
            timedFrames,
            micros(glStage.total / timedFrames), micros(glStage.worst),
            micros(convertStage.total / timedFrames), micros(convertStage.worst),
            micros(writeStage.total / timedFrames), micros(writeStage.worst),
            dropped
        );
        glStage = convertStage = writeStage = StageTime{};
        timedFrames = 0;
    }

    bool initializeDevice() {
        ComPtr<IDXGIFactory1> factory;
        HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory);
        if (FAILED(hr)) {
            log::warn("Cannot create DXGI factory: {:#x}", (uint32_t)hr);
            return false;
        }

        for (UINT index = 0;; ++index) {
            ComPtr<IDXGIAdapter1> adapter;
            hr = factory->EnumAdapters1(index, &adapter);
            if (hr == DXGI_ERROR_NOT_FOUND) break;
            if (FAILED(hr)) {
                log::warn("Cannot enumerate DXGI adapters: {:#x}", (uint32_t)hr);
                return false;
            }

            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;

            D3D_FEATURE_LEVEL featureLevel{};
            hr = D3D11CreateDevice(
                adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                nullptr, 0, D3D11_SDK_VERSION, &device, &featureLevel, nullptr
            );
            if (FAILED(hr)) continue;

            interopDevice = openInteropDevice(device.Get());
            if (interopDevice) {
                adapterLuid = desc.AdapterLuid;
                break;
            }
            device.Reset();
        }
        if (!interopDevice) {
            log::warn("No DXGI adapter matches the current OpenGL device");
            return false;
        }
        log::info(
            "Using OpenGL-compatible DXGI adapter LUID {:#x}:{:#x}",
            (uint32_t)adapterLuid.HighPart, adapterLuid.LowPart
        );

        ComPtr<ID3D10Multithread> multithread;
        hr = device->QueryInterface(__uuidof(ID3D10Multithread), (void**)&multithread);
        if (FAILED(hr)) {
            log::warn("D3D11 multithread protection is unavailable: {:#x}", (uint32_t)hr);
            return false;
        }
        multithread->SetMultithreadProtected(TRUE);

        device->GetImmediateContext(&deviceContext);
        if (!deviceContext) return false;
        hr = device->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&videoDevice);
        if (FAILED(hr)) {
            log::warn("D3D11 video processing is unavailable: {:#x}", (uint32_t)hr);
            return false;
        }
        hr = deviceContext->QueryInterface(__uuidof(ID3D11VideoContext), (void**)&videoContext);
        if (FAILED(hr)) {
            log::warn("D3D11 video context is unavailable: {:#x}", (uint32_t)hr);
            return false;
        }
        return true;
    }

    bool initializeVideoProcessor() {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
        content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        content.InputFrameRate = {(UINT)fps, 1};
        content.InputWidth = width;
        content.InputHeight = height;
        content.OutputFrameRate = {(UINT)fps, 1};
        content.OutputWidth = width;
        content.OutputHeight = height;
        content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        HRESULT hr = videoDevice->CreateVideoProcessorEnumerator(&content, &processorEnumerator);
        if (FAILED(hr)) return false;

        UINT support = 0;
        hr = processorEnumerator->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &support);
        if (FAILED(hr) || !(support & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT)) {
            log::warn("D3D11 video processor cannot consume BGRA textures");
            return false;
        }
        hr = processorEnumerator->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &support);
        if (FAILED(hr) || !(support & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT)) {
            log::warn("D3D11 video processor cannot produce NV12 textures");
            return false;
        }

        hr = videoDevice->CreateVideoProcessor(processorEnumerator.Get(), 0, &processor);
        if (FAILED(hr)) return false;
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE source{};
        source.RGB_Range = 0;
        source.YCbCr_Matrix = 1;
        source.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        videoContext->VideoProcessorSetStreamColorSpace(processor.Get(), 0, &source);

        D3D11_VIDEO_PROCESSOR_COLOR_SPACE target{};
        target.RGB_Range = 0;
        target.YCbCr_Matrix = 1;
        target.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        videoContext->VideoProcessorSetOutputColorSpace(processor.Get(), &target);

        videoContext->VideoProcessorSetStreamFrameFormat(
            processor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE
        );
        videoContext->VideoProcessorSetStreamAutoProcessingMode(processor.Get(), 0, FALSE);
        videoContext->VideoProcessorSetStreamAlpha(processor.Get(), 0, FALSE, 1.0f);

        RECT full{0, 0, width, height};
        videoContext->VideoProcessorSetStreamSourceRect(processor.Get(), 0, TRUE, &full);
        videoContext->VideoProcessorSetStreamDestRect(processor.Get(), 0, TRUE, &full);
        videoContext->VideoProcessorSetOutputTargetRect(processor.Get(), TRUE, &full);
        return true;
    }

    bool initializeCaptureFbos() {
        if (!gl.load()) {
            log::warn("OpenGL framebuffer blit entry points are unavailable");
            return false;
        }

        GLint previousReadFramebuffer = 0;
        GLint previousDrawFramebuffer = 0;
        GLint previousReadBuffer = 0;
        GLint previousDrawBuffer = 0;
        GLint previousTexture = 0;
        glGetIntegerv(kGlReadFramebufferBinding, &previousReadFramebuffer);
        glGetIntegerv(kGlDrawFramebufferBinding, &previousDrawFramebuffer);
        glGetIntegerv(GL_READ_BUFFER, &previousReadBuffer);
        glGetIntegerv(GL_DRAW_BUFFER, &previousDrawBuffer);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);

        gl.genFramebuffers(1, &captureFramebuffer);
        gl.bindFramebuffer(kGlFramebuffer, 0);
        GLint sampleBuffers = 0;
        glGetIntegerv(kGlSampleBuffers, &sampleBuffers);
        resolveMultisample = sampleBuffers > 0;

        bool good = captureFramebuffer != 0;
        if (good && resolveMultisample) {
            gl.genFramebuffers(1, &resolveFramebuffer);
            glGenTextures(1, &resolveTexture);
            glBindTexture(GL_TEXTURE_2D, resolveTexture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexImage2D(
                GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                GL_RGBA, GL_UNSIGNED_BYTE, nullptr
            );
            gl.bindFramebuffer(kGlFramebuffer, resolveFramebuffer);
            gl.framebufferTexture2D(
                kGlFramebuffer, kGlColorAttachment0, GL_TEXTURE_2D, resolveTexture, 0
            );
            good = resolveFramebuffer != 0 &&
                gl.checkFramebufferStatus(kGlFramebuffer) == kGlFramebufferComplete;
        }

        gl.bindFramebuffer(kGlReadFramebuffer, (GLuint)previousReadFramebuffer);
        gl.bindFramebuffer(kGlDrawFramebuffer, (GLuint)previousDrawFramebuffer);
        glReadBuffer((GLenum)previousReadBuffer);
        glDrawBuffer((GLenum)previousDrawBuffer);
        glBindTexture(GL_TEXTURE_2D, (GLuint)previousTexture);

        if (!good) log::warn("Cannot initialize OpenGL frame capture framebuffer");
        return good;
    }

    bool initializeSlot(Slot& slot) {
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

        HRESULT hr = device->CreateTexture2D(&desc, nullptr, &slot.texture);
        if (FAILED(hr)) return false;

        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDesc{};
        inputDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        inputDesc.Texture2D.MipSlice = 0;
        inputDesc.Texture2D.ArraySlice = 0;
        hr = videoDevice->CreateVideoProcessorInputView(
            slot.texture.Get(), processorEnumerator.Get(), &inputDesc, &slot.inputView
        );
        if (FAILED(hr)) return false;

        D3D11_QUERY_DESC queryDesc{};
        queryDesc.Query = D3D11_QUERY_EVENT;
        return SUCCEEDED(device->CreateQuery(&queryDesc, &slot.converted));
    }

    HRESULT createInputType(ComPtr<IMFMediaType>& type) {
        HRESULT hr = MFCreateMediaType(&type);
        if (FAILED(hr)) return hr;
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, fps, 1);
        MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        setColorInfo(type.Get());
        return S_OK;
    }

    HRESULT createFrameAllocator(UINT bindFlags) {
        ComPtr<IMFAttributes> attributes;
        ComPtr<IMFMediaType> type;
        HRESULT hr = MFCreateVideoSampleAllocatorEx(__uuidof(IMFVideoSampleAllocatorEx), (void**)&frameAllocator);
        if (SUCCEEDED(hr)) hr = frameAllocator->SetDirectXManager(deviceManager.Get());
        if (SUCCEEDED(hr)) hr = MFCreateAttributes(&attributes, 2);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_SA_D3D11_USAGE, D3D11_USAGE_DEFAULT);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_SA_D3D11_BINDFLAGS, bindFlags);
        if (SUCCEEDED(hr)) hr = createInputType(type);
        if (SUCCEEDED(hr)) {
            hr = frameAllocator->InitializeSampleAllocatorEx(
                kMinPooledFrames, maxPooledFrames, attributes.Get(), type.Get()
            );
        }
        return hr;
    }

    HRESULT prepareFrame(IMFSample* sample, ID3D11VideoProcessorOutputView*& view) {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFDXGIBuffer> surface;
        ComPtr<ID3D11Texture2D> texture;
        UINT subresource = 0;
        HRESULT hr = sample->GetBufferByIndex(0, &buffer);
        if (SUCCEEDED(hr)) hr = buffer->SetCurrentLength(frameLength);
        if (SUCCEEDED(hr)) hr = buffer->QueryInterface(__uuidof(IMFDXGIBuffer), (void**)&surface);
        if (SUCCEEDED(hr)) hr = surface->GetResource(__uuidof(ID3D11Texture2D), (void**)&texture);
        if (SUCCEEDED(hr)) hr = surface->GetSubresourceIndex(&subresource);
        if (FAILED(hr)) return hr;

        auto& cached = outputViews[{texture.Get(), subresource}];
        if (!cached) {
            D3D11_TEXTURE2D_DESC textureDesc{};
            texture->GetDesc(&textureDesc);
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDesc{};
            if (textureDesc.ArraySize > 1) {
                outputDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2DARRAY;
                outputDesc.Texture2DArray.FirstArraySlice = subresource;
                outputDesc.Texture2DArray.ArraySize = 1;
            } else {
                outputDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            }
            hr = videoDevice->CreateVideoProcessorOutputView(
                texture.Get(), processorEnumerator.Get(), &outputDesc, &cached
            );
        }
        view = cached.Get();
        return hr;
    }

    bool initializeFramePool() {
        if (FAILED(MFCalculateImageSize(MFVideoFormat_NV12, width, height, &frameLength))) return false;
        maxPooledFrames = (DWORD)std::clamp<size_t>(kPoolBudgetBytes / frameLength, kMinPooledFrames, kMaxPooledFrames);
        HRESULT hr = createFrameAllocator(D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        if (FAILED(hr)) hr = createFrameAllocator(D3D11_BIND_RENDER_TARGET);
        ComPtr<IMFSample> sample;
        ID3D11VideoProcessorOutputView* view = nullptr;
        if (SUCCEEDED(hr)) hr = frameAllocator->AllocateSample(&sample);
        if (SUCCEEDED(hr)) hr = prepareFrame(sample.Get(), view);
        if (FAILED(hr)) log::warn("Cannot create the encoder texture pool: {:#x}", (uint32_t)hr);
        return SUCCEEDED(hr);
    }

    bool initializeInterop() {
        if (!gl.load()) {
            log::warn("OpenGL framebuffer blit entry points are unavailable");
            return false;
        }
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

        if (!initializeDevice() || !initializeVideoProcessor()) return false;
        GLint previousTexture = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
        bool good = true;
        for (auto& slot : slots) {
            if (!createSlot(slot)) {
                good = false;
                break;
            }
        }
        glBindTexture(GL_TEXTURE_2D, (GLuint)previousTexture);
        return good && initializeCaptureFbos();
    }

    bool createSlot(Slot& slot) {
        if (!initializeSlot(slot)) return false;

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
        return true;
    }

    GLenum captureFrame(Slot& slot) {
        GLint previousReadFramebuffer = 0;
        GLint previousDrawFramebuffer = 0;
        GLint previousReadBuffer = 0;
        glGetIntegerv(kGlReadFramebufferBinding, &previousReadFramebuffer);
        glGetIntegerv(kGlDrawFramebufferBinding, &previousDrawFramebuffer);
        GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
        GLboolean colorMask[4];
        GLfloat clearColor[4];
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        while (glGetError() != GL_NO_ERROR) {}

        gl.bindFramebuffer(kGlReadFramebuffer, 0);
        glGetIntegerv(GL_READ_BUFFER, &previousReadBuffer);
        glReadBuffer(kGlBack);
        if (resolveMultisample) {
            gl.bindFramebuffer(kGlDrawFramebuffer, resolveFramebuffer);
            gl.blitFramebuffer(
                0, 0, width, height, 0, 0, width, height,
                GL_COLOR_BUFFER_BIT, GL_NEAREST
            );
            gl.bindFramebuffer(kGlReadFramebuffer, resolveFramebuffer);
        }

        gl.bindFramebuffer(kGlDrawFramebuffer, captureFramebuffer);
        gl.framebufferTexture2D(
            kGlDrawFramebuffer, kGlColorAttachment0, GL_TEXTURE_2D, slot.glTexture, 0
        );
        bool complete = gl.checkFramebufferStatus(kGlDrawFramebuffer) == kGlFramebufferComplete;
        if (complete) {
            gl.blitFramebuffer(
                0, 0, width, height, 0, height, width, 0,
                GL_COLOR_BUFFER_BIT, GL_NEAREST
            );
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
            glClearColor(0.f, 0.f, 0.f, 1.f);
            glClear(GL_COLOR_BUFFER_BIT);
            glFlush();
        }

        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
        if (scissor) glEnable(GL_SCISSOR_TEST);

        gl.bindFramebuffer(kGlReadFramebuffer, 0);
        glReadBuffer((GLenum)previousReadBuffer);
        gl.bindFramebuffer(kGlReadFramebuffer, (GLuint)previousReadFramebuffer);
        gl.bindFramebuffer(kGlDrawFramebuffer, (GLuint)previousDrawFramebuffer);

        GLenum error = GL_NO_ERROR;
        for (int i = 0; i < 16; ++i) {
            GLenum next = glGetError();
            if (next == GL_NO_ERROR) break;
            if (error == GL_NO_ERROR) error = next;
        }
        if (error != GL_NO_ERROR) return error;
        return complete ? GL_NO_ERROR : 0x0506;
    }

    HRESULT convertFrame(Slot& slot, ID3D11VideoProcessorOutputView* output) {
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = slot.inputView.Get();
        HRESULT hr = videoContext->VideoProcessorBlt(
            processor.Get(), output, frameNumber++, 1, &stream
        );
        if (SUCCEEDED(hr)) {
            deviceContext->End(slot.converted.Get());
            deviceContext->Flush();
        }
        return hr;
    }

    bool handOff(size_t maxPending) {
        while (pendingFrames > 0) {
            auto& slot = slots[(nextSlot + kSlots - pendingFrames) % kSlots];
            bool block = pendingFrames > maxPending;
            int64_t waitStart = ticks();
            BOOL done = FALSE;
            HRESULT hr;
            while ((hr = deviceContext->GetData(slot.converted.Get(), &done, sizeof(done), 0)) == S_FALSE) {
                if (!block) return true;
                if (micros(ticks() - waitStart) > kGpuWaitUs) break;
                std::this_thread::yield();
            }
            if (FAILED(hr)) {
                log::error("Cannot query the D3D11 frame conversion: {:#x}", (uint32_t)hr);
                return false;
            }
            if (hr == S_OK) {
                std::lock_guard lock(writerMutex);
                hr = current->writer->WriteSample(current->videoStream, slot.sample.Get());
                if (FAILED(hr)) {
                    log::error("Media Foundation frame submission failed in WriteSample: {:#x}", (uint32_t)hr);
                    return false;
                }
            } else {
                ++*dropped;
                log::warn("Dropping a frame because the GPU did not finish converting it in time");
            }
            slot.sample.Reset();
            --pendingFrames;
        }
        return true;
    }

    bool hasHardwareEncoder(GUID inputSubtype, GUID outputSubtype) {
        MFT_REGISTER_TYPE_INFO inputType{MFMediaType_Video, inputSubtype};
        MFT_REGISTER_TYPE_INFO outputType{MFMediaType_Video, outputSubtype};
        IMFActivate** activations = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFTEnumEx(
            MFT_CATEGORY_VIDEO_ENCODER,
            MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
            &inputType, &outputType, &activations, &count
        );
        if (activations) {
            for (UINT32 i = 0; i < count; ++i) activations[i]->Release();
        }
        CoTaskMemFree(activations);
        return SUCCEEDED(hr) && count > 0;
    }

    void configureLowLatency(Segment& seg) {
        ComPtr<ICodecAPI> codecApi;
        HRESULT hr = seg.writer->GetServiceForStream(seg.videoStream, GUID_NULL, __uuidof(ICodecAPI), (void**)&codecApi);
        if (FAILED(hr) || !codecApi) {
            log::debug("Video encoder does not expose ICodecAPI: {:#x}", (uint32_t)hr);
            return;
        }

        VARIANT lowLatency{};
        lowLatency.vt = VT_BOOL;
        lowLatency.boolVal = VARIANT_TRUE;
        hr = codecApi->SetValue(&CODECAPI_AVLowLatencyMode, &lowLatency);
        if (FAILED(hr)) log::debug("Video encoder rejected low latency mode: {:#x}", (uint32_t)hr);

        VARIANT bFrames{};
        bFrames.vt = VT_UI4;
        bFrames.ulVal = 0;
        hr = codecApi->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &bFrames);
        if (FAILED(hr)) log::debug("Video encoder rejected B-frame count: {:#x}", (uint32_t)hr);
    }

    bool configureWriter(Segment& seg) {
        auto outputType = ComPtr<IMFMediaType>();
        auto inputType = ComPtr<IMFMediaType>();
        HRESULT hr = MFCreateMediaType(&outputType);
        if (FAILED(hr)) return false;

        GUID videoSubtype = config.codec == "hevc" ? MFVideoFormat_HEVC : MFVideoFormat_H264;
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outputType->SetGUID(MF_MT_SUBTYPE, videoSubtype);
        outputType->SetUINT32(MF_MT_AVG_BITRATE, (UINT32)config.bitrateMbps * 1'000'000);
        MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(outputType.Get(), MF_MT_FRAME_RATE, fps, 1);
        MFSetAttributeRatio(outputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        outputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (videoSubtype == MFVideoFormat_HEVC) {
            outputType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH265VProfile_Main_420_8);
        } else {
            outputType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        }
        setColorInfo(outputType.Get());
        hr = seg.writer->AddStream(outputType.Get(), &seg.videoStream);
        if (FAILED(hr)) {
            log::warn("Media Foundation does not support the requested video output: {:#x}", (uint32_t)hr);
            return false;
        }

        hr = createInputType(inputType);
        if (FAILED(hr)) return false;
        if (!hasHardwareEncoder(MFVideoFormat_NV12, videoSubtype)) {
            log::warn("No hardware Media Foundation encoder supports the requested format");
            return false;
        }
        hr = seg.writer->SetInputMediaType(seg.videoStream, inputType.Get(), nullptr);
        if (FAILED(hr)) {
            log::warn("Media Foundation rejected D3D11 NV12 video input: {:#x}", (uint32_t)hr);
            return false;
        }
        configureLowLatency(seg);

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
        hr = seg.writer->AddStream(outputType.Get(), &seg.audioStream);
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
        hr = seg.writer->SetInputMediaType(seg.audioStream, inputType.Get(), nullptr);
        if (FAILED(hr)) {
            log::warn("Media Foundation rejected float PCM audio input: {:#x}", (uint32_t)hr);
            return false;
        }
        return true;
    }

    std::unique_ptr<Segment> createSegment(std::filesystem::path const& file) {
        ComPtr<IMFAttributes> attributes;
        HRESULT hr = MFCreateAttributes(&attributes, 4);
        if (FAILED(hr)) return nullptr;
        hr = attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        if (SUCCEEDED(hr)) hr = attributes->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, deviceManager.Get());
        if (FAILED(hr)) {
            log::warn("Cannot configure the Media Foundation D3D11 path: {:#x}", (uint32_t)hr);
            return nullptr;
        }

        auto seg = std::make_unique<Segment>();
        seg->file = file;
        hr = MFCreateSinkWriterFromURL(file.c_str(), nullptr, attributes.Get(), &seg->writer);
        if (FAILED(hr)) {
            log::warn("Cannot create Media Foundation sink writer: {:#x}", (uint32_t)hr);
            return nullptr;
        }
        if (!configureWriter(*seg)) return nullptr;
        hr = seg->writer->BeginWriting();
        if (FAILED(hr)) {
            log::warn("Cannot begin Media Foundation writing: {:#x}", (uint32_t)hr);
            return nullptr;
        }
        return seg;
    }

    void finalizeSegment(Segment& seg) {
        if (seg.writer) {
            HRESULT hr = seg.writer->Finalize();
            if (FAILED(hr)) log::error("Media Foundation finalization failed: {:#x}", (uint32_t)hr);
            seg.writer.Reset();
        }
        if (seg.closed) std::exchange(seg.closed, nullptr)();
    }

    void retire(std::unique_ptr<Segment> seg) {
        closer.post([this, owned = std::shared_ptr<Segment>(std::move(seg))] {
            ComScope com;
            finalizeSegment(*owned);
        });
    }

    bool beginRoll(std::filesystem::path const& file, std::function<void()> const& onClosed) {
        if (!current || rolling || closer.outstanding() >= kMaxClosing) return false;
        rolling = true;
        current->closed = onClosed;
        preparer.post([this, file] {
            ComScope com;
            auto seg = createSegment(file);
            if (!seg) {
                std::error_code ec;
                std::filesystem::remove(file, ec);
            }
            std::lock_guard lock(upcomingMutex);
            if (seg) {
                upcoming = std::move(seg);
                upcomingReady = true;
            } else {
                upcomingFailed = true;
            }
        });
        return true;
    }

    bool advance(int64_t ptsUs) {
        if (upcomingFailed) return false;
        if (!upcomingReady) return true;
        if (!handOff(0)) return false;
        std::unique_ptr<Segment> fresh;
        {
            std::lock_guard lock(upcomingMutex);
            fresh = std::move(upcoming);
            upcomingReady = false;
        }
        rolling = false;
        fresh->baseUs = ptsUs;
        std::lock_guard lock(writerMutex);
        retire(std::move(current));
        current = std::move(fresh);
        return true;
    }

    bool initialize(Config const& cfg, std::filesystem::path const& file) {
        LARGE_INTEGER counterFrequency;
        QueryPerformanceFrequency(&counterFrequency);
        frequency = std::max<int64_t>(1, counterFrequency.QuadPart);

        auto cohr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        comInitialized = SUCCEEDED(cohr);

        HRESULT hr = MFStartup(MF_VERSION);
        if (FAILED(hr)) {
            log::warn("Media Foundation startup failed: {:#x}", (uint32_t)hr);
            return false;
        }
        mfStarted = true;

        auto director = CCDirector::get();
        auto view = director ? director->getOpenGLView() : nullptr;
        if (!view) {
            log::warn("OpenGL view is unavailable");
            return false;
        }
        auto size = view->getFrameSize();
        width = (int)size.width & ~1;
        height = (int)size.height & ~1;
        config = cfg;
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
        if (!initializeFramePool()) return false;

        current = createSegment(file);
        return current != nullptr;
    }

    bool writeAudio(Segment& seg) {
        auto& capture = AudioCapture::get();
        std::array<float, kAudioChunk * AudioCapture::kChannels> pcm;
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
            LONGLONG sampleTime = seg.audioFrames * 10'000'000LL / sampleRate;
            LONGLONG duration = (LONGLONG)frames * 10'000'000LL / sampleRate;
            hr = sample->SetSampleTime(sampleTime);
            if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(duration);
            if (FAILED(hr)) return false;
            hr = seg.writer->WriteSample(seg.audioStream, sample.Get());
            if (FAILED(hr)) return false;
            seg.audioFrames += frames;
        }
    }

    void shutdown(bool finalize) {
        preparer.drain();
        {
            std::lock_guard lock(upcomingMutex);
            if (upcoming) {
                auto file = upcoming->file;
                upcoming.reset();
                std::error_code ec;
                std::filesystem::remove(file, ec);
            }
        }
        closer.drain();
        if (current && finalize) {
            handOff(0);
            std::lock_guard lock(writerMutex);
            if (audio && !writeAudio(*current)) {
                log::error("Media Foundation audio drain failed");
            }
            finalizeSegment(*current);
        }
        current.reset();
        if (gl.deleteFramebuffers) {
            if (captureFramebuffer) gl.deleteFramebuffers(1, &captureFramebuffer);
            if (resolveFramebuffer) gl.deleteFramebuffers(1, &resolveFramebuffer);
        }
        captureFramebuffer = 0;
        resolveFramebuffer = 0;
        if (resolveTexture) {
            glDeleteTextures(1, &resolveTexture);
            resolveTexture = 0;
        }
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
            slot.inputView.Reset();
            slot.converted.Reset();
            slot.sample.Reset();
        }
        outputViews.clear();
        if (frameAllocator) frameAllocator->UninitializeSampleAllocator();
        frameAllocator.Reset();
        processor.Reset();
        processorEnumerator.Reset();
        videoContext.Reset();
        videoDevice.Reset();
        deviceContext.Reset();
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
    m_state->dropped = &m_dropped;
    if (m_state->initialize(cfg, outFile)) return true;
    release(false);
    return false;
}

void MediaFoundationBackend::submit(int64_t ptsUs) {
    if (!m_state || m_failed) return;
    auto& state = *m_state;
    if (state.audio) {
        std::lock_guard lock(state.writerMutex);
        if (!state.writeAudio(*state.current)) {
            m_failed = true;
            log::error("Media Foundation audio write failed");
            return;
        }
    }
    if (!state.advance(ptsUs)) {
        m_failed = true;
        log::error("Cannot prepare the next Media Foundation recording segment");
        return;
    }
    int64_t handOffStart = State::ticks();
    if (!state.handOff(kMaxPending)) {
        m_failed = true;
        return;
    }
    int64_t handOffTime = State::ticks() - handOffStart;

    auto view = CCDirector::get() ? CCDirector::get()->getOpenGLView() : nullptr;
    if (!view) {
        m_failed = true;
        log::error("OpenGL view disappeared during Media Foundation recording");
        return;
    }
    auto size = view->getFrameSize();
    int currentWidth = (int)size.width & ~1;
    int currentHeight = (int)size.height & ~1;
    if (currentWidth != state.width || currentHeight != state.height) {
        state.glErrorStreak = 0;
        ++m_dropped;
        if (!state.sizeMismatchLogged) {
            log::warn("Dropping frames because the window size changed during recording");
            state.sizeMismatchLogged = true;
        }
        return;
    }
    state.sizeMismatchLogged = false;

    auto& slot = state.slots[state.nextSlot];
    ID3D11VideoProcessorOutputView* outputView = nullptr;
    HRESULT hr = state.frameAllocator->AllocateSample(&slot.sample);
    if (hr == MF_E_SAMPLEALLOCATOR_EMPTY) {
        state.glErrorStreak = 0;
        ++m_dropped;
        if (!state.poolEmptyLogged) {
            log::warn("Dropping frames because the encoder is holding all {} pooled frames", state.maxPooledFrames);
            state.poolEmptyLogged = true;
        }
        return;
    }
    if (SUCCEEDED(hr)) hr = state.prepareFrame(slot.sample.Get(), outputView);
    if (FAILED(hr)) {
        log::error("Cannot get an encoder frame from the pool: {:#x}", (uint32_t)hr);
        m_failed = true;
        return;
    }
    state.poolEmptyLogged = false;

    int64_t frameStart = State::ticks();
    if (!state.lockObjects(state.interopDevice, 1, &slot.interopObject)) {
        state.glErrorStreak = 0;
        slot.sample.Reset();
        ++m_dropped;
        return;
    }

    GLenum glError = state.captureFrame(slot);
    if (!state.unlockObjects(state.interopDevice, 1, &slot.interopObject)) {
        log::error("Cannot unlock OpenGL/D3D11 frame texture");
        m_failed = true;
        return;
    }
    if (glError != GL_NO_ERROR) {
        slot.sample.Reset();
        ++m_dropped;
        ++state.glErrorStreak;
        if (!state.glErrorLogged) {
            log::warn("OpenGL frame capture failed with error {:#x}", glError);
            state.glErrorLogged = true;
        }
        if (state.glErrorStreak >= 30) {
            log::error("OpenGL frame capture failed 30 consecutive times");
            m_failed = true;
        }
        return;
    }
    state.glErrorStreak = 0;
    int64_t captured = State::ticks();
    state.glStage.add(captured - frameStart);

    hr = state.convertFrame(slot, outputView);
    int64_t converted = State::ticks();
    state.convertStage.add(converted - captured);
    if (FAILED(hr)) {
        log::error("D3D11 video processor failed: {:#x}", (uint32_t)hr);
        m_failed = true;
        return;
    }

    hr = slot.sample->SetSampleTime(std::max<int64_t>(0, ptsUs - state.current->baseUs) * 10);
    if (SUCCEEDED(hr)) hr = slot.sample->SetSampleDuration(10'000'000LL / state.fps);
    if (FAILED(hr)) {
        log::error("Media Foundation frame timestamping failed: {:#x}", (uint32_t)hr);
        m_failed = true;
        return;
    }
    state.nextSlot = (state.nextSlot + 1) % kSlots;
    ++state.pendingFrames;
    if (!state.handOff(kMaxPending)) {
        m_failed = true;
        return;
    }
    state.writeStage.add(handOffTime + State::ticks() - converted);
    state.finishFrame(m_dropped);
}

bool MediaFoundationBackend::roll(std::filesystem::path const& next, std::function<void()> const& onClosed) {
    if (!m_state || m_failed) return false;
    return m_state->beginRoll(next, onClosed);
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
