#pragma once
#include <Windows.h>
#include <mfobjects.h>
#include <atomic>
#include <functional>
#include <utility>

namespace rec {
    class SlotBuffer final : public IMFMediaBuffer, public IMFDXGIBuffer {
    public:
        static HRESULT create(IMFMediaBuffer* inner, std::function<void()> onRelease, IMFMediaBuffer** out) {
            if (!inner || !out) return E_POINTER;
            *out = nullptr;
            IMFDXGIBuffer* dxgi = nullptr;
            HRESULT hr = inner->QueryInterface(__uuidof(IMFDXGIBuffer), (void**)&dxgi);
            if (FAILED(hr)) return hr;
            *out = static_cast<IMFMediaBuffer*>(new SlotBuffer(inner, dxgi, std::move(onRelease)));
            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
            if (!object) return E_POINTER;
            *object = nullptr;
            if (iid == __uuidof(IUnknown) || iid == __uuidof(IMFMediaBuffer)) {
                *object = static_cast<IMFMediaBuffer*>(this);
            } else if (iid == __uuidof(IMFDXGIBuffer)) {
                *object = static_cast<IMFDXGIBuffer*>(this);
            } else {
                return E_NOINTERFACE;
            }
            AddRef();
            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return ++m_refs;
        }

        ULONG STDMETHODCALLTYPE Release() override {
            ULONG refs = --m_refs;
            if (!refs) delete this;
            return refs;
        }

        HRESULT STDMETHODCALLTYPE Lock(BYTE** buffer, DWORD* maxLength, DWORD* currentLength) override {
            return m_buffer->Lock(buffer, maxLength, currentLength);
        }

        HRESULT STDMETHODCALLTYPE Unlock() override {
            return m_buffer->Unlock();
        }

        HRESULT STDMETHODCALLTYPE GetCurrentLength(DWORD* length) override {
            return m_buffer->GetCurrentLength(length);
        }

        HRESULT STDMETHODCALLTYPE SetCurrentLength(DWORD length) override {
            return m_buffer->SetCurrentLength(length);
        }

        HRESULT STDMETHODCALLTYPE GetMaxLength(DWORD* length) override {
            return m_buffer->GetMaxLength(length);
        }

        HRESULT STDMETHODCALLTYPE GetResource(REFIID iid, void** object) override {
            return m_dxgi->GetResource(iid, object);
        }

        HRESULT STDMETHODCALLTYPE GetSubresourceIndex(UINT* index) override {
            return m_dxgi->GetSubresourceIndex(index);
        }

        HRESULT STDMETHODCALLTYPE GetUnknown(REFGUID guid, REFIID iid, void** object) override {
            return m_dxgi->GetUnknown(guid, iid, object);
        }

        HRESULT STDMETHODCALLTYPE SetUnknown(REFGUID guid, IUnknown* unknown) override {
            return m_dxgi->SetUnknown(guid, unknown);
        }

    private:
        SlotBuffer(IMFMediaBuffer* buffer, IMFDXGIBuffer* dxgi, std::function<void()> onRelease) :
            m_buffer(buffer), m_dxgi(dxgi), m_onRelease(std::move(onRelease)) {
            m_buffer->AddRef();
        }

        ~SlotBuffer() {
            m_dxgi->Release();
            m_buffer->Release();
            if (m_onRelease) m_onRelease();
        }

        std::atomic<ULONG> m_refs = 1;
        IMFMediaBuffer* m_buffer;
        IMFDXGIBuffer* m_dxgi;
        std::function<void()> m_onRelease;
    };
}
