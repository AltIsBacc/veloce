#pragma once
#include <Windows.h>
#include <mfobjects.h>
#include <atomic>
#include <functional>
#include <utility>

namespace rec {
    class SlotReleaser final : public IMFAsyncCallback {
    public:
        explicit SlotReleaser(std::function<void()> release) : m_release(std::move(release)) {}
        ~SlotReleaser() = default;

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
            if (!object) return E_POINTER;
            *object = nullptr;
            if (iid == __uuidof(IUnknown) || iid == __uuidof(IMFAsyncCallback)) {
                *object = static_cast<IMFAsyncCallback*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return ++m_refs;
        }

        ULONG STDMETHODCALLTYPE Release() override {
            ULONG refs = --m_refs;
            if (!refs) delete this;
            return refs;
        }

        HRESULT STDMETHODCALLTYPE GetParameters(DWORD*, DWORD*) override {
            return E_NOTIMPL;
        }

        HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult*) override {
            if (!m_released.exchange(true)) m_release();
            return S_OK;
        }

    private:
        std::atomic<ULONG> m_refs = 1;
        std::atomic_bool m_released = false;
        std::function<void()> m_release;
    };
}
