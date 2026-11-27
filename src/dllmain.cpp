#include "asio_abi.h"
#include "stream_asio.h"
#include <windows.h>
#include <objbase.h>
#include <olectl.h>
#include <atomic>
#include <string>

HINSTANCE g_hInstance = nullptr;
static std::atomic<long> g_serverLocks{0};

class StreamAsioClassFactory : public IClassFactory {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG c = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (c == 0) delete this;
        return c;
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;

        auto* obj = new (std::nothrow) StreamASIO();
        if (!obj) return E_OUTOFMEMORY;

        HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override {
        if (fLock) g_serverLocks.fetch_add(1, std::memory_order_relaxed);
        else g_serverLocks.fetch_sub(1, std::memory_order_relaxed);
        return S_OK;
    }

private:
    std::atomic<ULONG> refCount_{1};
};

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInstance = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    if (!IsEqualCLSID(rclsid, CLSID_StreamASIO)) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    auto* factory = new (std::nothrow) StreamAsioClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return (g_serverLocks.load(std::memory_order_relaxed) == 0) ? S_OK : S_FALSE;
}

static bool SetRegSz(HKEY root, const wchar_t* subKey, const wchar_t* valueName, const wchar_t* data) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG res = RegSetValueExW(hKey, valueName, 0, REG_SZ,
                              reinterpret_cast<const BYTE*>(data),
                              static_cast<DWORD>((wcslen(data) + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

STDAPI DllRegisterServer() {
    wchar_t modulePath[MAX_PATH] = {};
    if (GetModuleFileNameW(g_hInstance, modulePath, MAX_PATH) == 0) {
        return E_FAIL;
    }

    std::wstring clsidKey = std::wstring(L"CLSID\\") + STREAM_ASIO_CLSID_STR;
    std::wstring inprocKey = clsidKey + L"\\InprocServer32";
    std::wstring asioKey = std::wstring(L"SOFTWARE\\ASIO\\") + STREAM_ASIO_NAME_W;

    if (!SetRegSz(HKEY_CLASSES_ROOT, clsidKey.c_str(), nullptr, STREAM_ASIO_NAME_W)) return SELFREG_E_CLASS;
    if (!SetRegSz(HKEY_CLASSES_ROOT, inprocKey.c_str(), nullptr, modulePath)) return SELFREG_E_CLASS;
    if (!SetRegSz(HKEY_CLASSES_ROOT, inprocKey.c_str(), L"ThreadingModel", L"Apartment")) return SELFREG_E_CLASS;

    if (!SetRegSz(HKEY_LOCAL_MACHINE, asioKey.c_str(), L"CLSID", STREAM_ASIO_CLSID_STR)) return SELFREG_E_CLASS;
    if (!SetRegSz(HKEY_LOCAL_MACHINE, asioKey.c_str(), L"Description", L"StreamASIO (Native Passthrough + Stream Tap)")) return SELFREG_E_CLASS;

    return S_OK;
}

STDAPI DllUnregisterServer() {
    std::wstring clsidKey = std::wstring(L"CLSID\\") + STREAM_ASIO_CLSID_STR;
    std::wstring asioKey = std::wstring(L"SOFTWARE\\ASIO\\") + STREAM_ASIO_NAME_W;

    RegDeleteTreeW(HKEY_CLASSES_ROOT, clsidKey.c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, asioKey.c_str());
    return S_OK;
}
