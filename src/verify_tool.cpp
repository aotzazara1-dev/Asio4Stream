#include "asio_abi.h"
#include "wasapi_tap.h"
#include <windows.h>
#include <objbase.h>
#include <cstdio>

typedef HRESULT(STDAPICALLTYPE* FnDllGetClassObject)(REFCLSID, REFIID, LPVOID*);

int wmain(int argc, wchar_t** argv) {
    const wchar_t* dllPath = (argc > 1) ? argv[1] : L"StreamASIO_x64.dll";
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    HMODULE hMod = LoadLibraryW(dllPath);
    if (!hMod) {
        std::printf("[FAIL] LoadLibrary failed (err=%lu)\n", GetLastError());
        return 1;
    }

    auto fnGetObj = reinterpret_cast<FnDllGetClassObject>(GetProcAddress(hMod, "DllGetClassObject"));
    if (!fnGetObj) {
        std::printf("[FAIL] DllGetClassObject not exported\n");
        return 1;
    }

    IClassFactory* factory = nullptr;
    HRESULT hr = fnGetObj(CLSID_StreamASIO, IID_IClassFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) {
        std::printf("[FAIL] DllGetClassObject returned 0x%08lX\n", hr);
        return 1;
    }

    IASIO* drv = nullptr;
    hr = factory->CreateInstance(nullptr, CLSID_StreamASIO, reinterpret_cast<void**>(&drv));
    factory->Release();
    if (FAILED(hr) || !drv) {
        std::printf("[FAIL] CreateInstance returned 0x%08lX\n", hr);
        return 1;
    }

    char name[64] = {};
    drv->getDriverName(name);
    std::printf("[OK] Loaded COM driver: %s (v%ld)\n", name, drv->getDriverVersion());

    ASIOBool ok = drv->init(nullptr);
    if (ok == ASIOTrue) {
        long inCh = 0, outCh = 0, minSz = 0, maxSz = 0, prefSz = 0, gran = 0;
        long inLat = 0, outLat = 0;
        double sr = 0.0;
        drv->getChannels(&inCh, &outCh);
        drv->getBufferSize(&minSz, &maxSz, &prefSz, &gran);
        drv->getSampleRate(&sr);
        drv->getLatencies(&inLat, &outLat);
        std::printf("[OK] Target Hardware ASIO Passthrough Initialized!\n");
        std::printf("     Channels   : %ld in / %ld out\n", inCh, outCh);
        std::printf("     SampleRate : %.0f Hz\n", sr);
        std::printf("     BufferSize : min=%ld, max=%ld, pref=%ld, gran=%ld\n", minSz, maxSz, prefSz, gran);
        std::printf("     Latencies  : in=%ld smp, out=%ld smp\n", inLat, outLat);
    } else {
        char err[256] = {};
        drv->getErrorMessage(err);
        std::printf("[WARN] init() returned ASIOFalse (interface may be unplugged/off): %s\n", err);
    }

    drv->Release();
    FreeLibrary(hMod);

    auto autoSink = ResolveAutoSilentEndpoint();
    if (autoSink.foundSafe) {
        std::wprintf(L"[OK] Auto Zero-Echo Sink: %s (%s)\n", autoSink.deviceName.c_str(), autoSink.reason.c_str());
    } else {
        std::wprintf(L"[INFO] Echo Guard Active: no non-default silent sink found on this PC.\n");
    }

    CoUninitialize();
    return 0;
}
