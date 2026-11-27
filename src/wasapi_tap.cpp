#include "wasapi_tap.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cmath>
#include <cwctype>
#include <algorithm>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

static std::wstring ToLowerW(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

static bool ContainsCI(const std::wstring& hay, const wchar_t* needle) {
    return ToLowerW(hay).find(ToLowerW(needle)) != std::wstring::npos;
}

static std::wstring GetDeviceFriendlyName(IMMDevice* dev) {
    IPropertyStore* props = nullptr;
    std::wstring result = L"Unknown Audio Device";
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
        PROPVARIANT varName;
        PropVariantInit(&varName);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR && varName.pwszVal) {
            result = varName.pwszVal;
        }
        PropVariantClear(&varName);
        props->Release();
    }
    return result;
}

// Score how suitable a non-default endpoint is as a silent zero-echo sink
static int ScoreSilentEndpoint(const std::wstring& name) {
    // Tier 1: Dedicated Virtual Audio Sinks (always silent, zero hardware side-effects)
    if (ContainsCI(name, L"cable input") ||
        ContainsCI(name, L"vb-audio") ||
        ContainsCI(name, L"voicemeeter") ||
        ContainsCI(name, L"steam streaming speakers") ||
        ContainsCI(name, L"virtual audio") ||
        ContainsCI(name, L"oculus virtual") ||
        ContainsCI(name, L"blackhole")) {
        return 100;
    }
    // Tier 2: Optical / S/PDIF Digital Outputs (almost never plugged into headphones)
    if (ContainsCI(name, L"digital output") ||
        ContainsCI(name, L"s/pdif") ||
        ContainsCI(name, L"spdif") ||
        ContainsCI(name, L"optical")) {
        return 85;
    }
    // Tier 3: Extra multi-channel WDM playback channels (e.g., Playback 7/8, 5/6, 3/4)
    if (ContainsCI(name, L"playback 7/8") ||
        ContainsCI(name, L"playback 5/6") ||
        ContainsCI(name, L"playback 3/4") ||
        ContainsCI(name, L"line out 3/4") ||
        ContainsCI(name, L"aux")) {
        return 75;
    }
    // Tier 4: Monitor HDMI / DisplayPort audio
    if (ContainsCI(name, L"nvidia high definition") ||
        ContainsCI(name, L"amd high definition") ||
        ContainsCI(name, L"display audio") ||
        ContainsCI(name, L"monitor")) {
        return 50;
    }
    // Tier 5: Any other non-default active playback endpoint
    return 25;
}

std::vector<WasapiEndpointInfo> EnumerateWasapiPlaybackEndpoints() {
    std::vector<WasapiEndpointInfo> list;
    list.push_back({L"AUTO", L"Auto (Zero-Echo Recommended)", false, true});

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool shouldUninit = SUCCEEDED(hrInit);

    IMMDeviceEnumerator* enumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) && enumerator) {
        std::wstring defaultId;
        IMMDevice* defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
            LPWSTR defStr = nullptr;
            if (SUCCEEDED(defDev->GetId(&defStr)) && defStr) {
                defaultId = defStr;
                CoTaskMemFree(defStr);
            }
            defDev->Release();
        }

        IMMDeviceCollection* collection = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) && collection) {
            UINT count = 0;
            collection->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (SUCCEEDED(collection->Item(i, &dev)) && dev) {
                    LPWSTR idStr = nullptr;
                    if (SUCCEEDED(dev->GetId(&idStr)) && idStr) {
                        std::wstring id(idStr);
                        std::wstring friendly = GetDeviceFriendlyName(dev);
                        bool isDef = (!defaultId.empty() && id == defaultId);
                        bool isSilent = (!isDef && ScoreSilentEndpoint(friendly) >= 50);
                        std::wstring label = friendly;
                        if (isDef) {
                            label += L"  [Windows Default - May Echo!]";
                        } else if (isSilent) {
                            label += L"  [Silent / Safe]";
                        }
                        list.push_back({id, label, isDef, isSilent});
                        CoTaskMemFree(idStr);
                    }
                    dev->Release();
                }
            }
            collection->Release();
        }
        enumerator->Release();
    }

    if (shouldUninit) CoUninitialize();
    return list;
}

AutoEndpointResult ResolveAutoSilentEndpoint() {
    AutoEndpointResult res;

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool shouldUninit = SUCCEEDED(hrInit);

    IMMDeviceEnumerator* enumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) && enumerator) {
        std::wstring defaultId;
        IMMDevice* defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
            LPWSTR defStr = nullptr;
            if (SUCCEEDED(defDev->GetId(&defStr)) && defStr) {
                defaultId = defStr;
                CoTaskMemFree(defStr);
            }
            defDev->Release();
        }

        int bestScore = -1;
        IMMDeviceCollection* collection = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) && collection) {
            UINT count = 0;
            collection->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (SUCCEEDED(collection->Item(i, &dev)) && dev) {
                    LPWSTR idStr = nullptr;
                    if (SUCCEEDED(dev->GetId(&idStr)) && idStr) {
                        std::wstring id(idStr);
                        std::wstring friendly = GetDeviceFriendlyName(dev);
                        bool isDef = (!defaultId.empty() && id == defaultId);
                        if (!isDef) {
                            int sc = ScoreSilentEndpoint(friendly);
                            if (sc > bestScore) {
                                bestScore = sc;
                                res.foundSafe = true;
                                res.deviceId = id;
                                res.deviceName = friendly;
                                if (sc >= 100) res.reason = L"Virtual Sink";
                                else if (sc >= 85) res.reason = L"Digital S/PDIF";
                                else if (sc >= 75) res.reason = L"Spare WDM Channel";
                                else if (sc >= 50) res.reason = L"Monitor Output";
                                else res.reason = L"Non-Default Output";
                            }
                        }
                        CoTaskMemFree(idStr);
                    }
                    dev->Release();
                }
            }
            collection->Release();
        }
        enumerator->Release();
    }

    if (shouldUninit) CoUninitialize();
    return res;
}

WasapiTapEngine::WasapiTapEngine() {
    wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

WasapiTapEngine::~WasapiTapEngine() {
    stop();
    if (wakeEvent_) {
        CloseHandle(wakeEvent_);
        wakeEvent_ = nullptr;
    }
}

bool WasapiTapEngine::start(double asioSampleRate, const std::wstring& deviceId) {
    stop();
    if (asioSampleRate < 8000.0 || asioSampleRate > 384000.0) {
        asioSampleRate = 48000.0;
    }

    ring_.reset();
    underruns_.store(0, std::memory_order_relaxed);
    overruns_.store(0, std::memory_order_relaxed);
    peakL_.store(0.0f, std::memory_order_relaxed);
    peakR_.store(0.0f, std::memory_order_relaxed);
    echoGuardBlocked_.store(false, std::memory_order_release);
    stopFlag_.store(false, std::memory_order_release);
    activeSampleRate_.store(asioSampleRate, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(infoMutex_);
        activeEndpointName_.clear();
        lastError_.clear();
    }

    worker_ = std::thread(&WasapiTapEngine::workerLoop, this, asioSampleRate, deviceId);
    return true;
}

void WasapiTapEngine::stop() {
    stopFlag_.store(true, std::memory_order_release);
    if (wakeEvent_) SetEvent(wakeEvent_);
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_release);
}

void WasapiTapEngine::pushStereoFrames(const float* interleavedStereo, size_t frames) noexcept {
    if (!running_.load(std::memory_order_relaxed) || !enabled_.load(std::memory_order_relaxed)) {
        return;
    }
    size_t written = ring_.push(interleavedStereo, frames);
    if (written < frames) {
        overruns_.fetch_add(1, std::memory_order_relaxed);
    }
}

WasapiTapStats WasapiTapEngine::getStats() const {
    WasapiTapStats s;
    s.running = running_.load(std::memory_order_acquire);
    s.echoGuardBlocked = echoGuardBlocked_.load(std::memory_order_acquire);
    s.sampleRate = activeSampleRate_.load(std::memory_order_acquire);
    s.bufferedFrames = ring_.availableToRead();
    s.underruns = underruns_.load(std::memory_order_relaxed);
    s.overruns = overruns_.load(std::memory_order_relaxed);
    s.peakL = peakL_.load(std::memory_order_relaxed);
    s.peakR = peakR_.load(std::memory_order_relaxed);
    s.activeAudio = (s.peakL > 0.0005f || s.peakR > 0.0005f);
    std::wstring errCopy;
    {
        std::lock_guard<std::mutex> lk(infoMutex_);
        s.activeEndpointName = activeEndpointName_;
        errCopy = lastError_;
    }
    if (s.echoGuardBlocked) {
        s.statusText = L"ECHO GUARD: No silent output found (install VB-Cable)";
    } else if (!errCopy.empty()) {
        s.statusText = errCopy;
    } else if (!enabled_.load(std::memory_order_relaxed)) {
        s.statusText = L"Stream Tap Paused (Disabled)";
    } else if (s.running) {
        s.statusText = L"Streaming -> " + s.activeEndpointName;
    } else {
        s.statusText = L"Idle (Waiting for DAW Playback)";
    }
    return s;
}

static inline float ApplySoftClip(float x) noexcept {
    constexpr float threshold = 0.85f;
    float ax = std::fabs(x);
    if (ax <= threshold) return x;
    float excess = (ax - threshold) / (1.0f - threshold);
    float shaped = threshold + (1.0f - threshold) * std::tanh(excess);
    return (x >= 0.0f) ? shaped : -shaped;
}

void WasapiTapEngine::workerLoop(double sampleRate, std::wstring deviceId) {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool comOwned = SUCCEEDED(hrCom);

    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Audio", &taskIndex);

    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* audioClient = nullptr;
    IAudioRenderClient* renderClient = nullptr;
    HANDLE audioEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    auto cleanup = [&]() {
        running_.store(false, std::memory_order_release);
        if (audioClient) audioClient->Stop();
        if (renderClient) renderClient->Release();
        if (audioClient) audioClient->Release();
        if (device) device->Release();
        if (enumerator) enumerator->Release();
        if (audioEvent) CloseHandle(audioEvent);
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        if (comOwned) CoUninitialize();
    };

    // Resolve "AUTO" mode with Echo Guard!
    std::wstring resolvedId = deviceId;
    if (resolvedId.empty() || resolvedId == L"AUTO") {
        auto autoRes = ResolveAutoSilentEndpoint();
        if (!autoRes.foundSafe) {
            // ECHO GUARD: Refuse to blast double audio into the user's primary headphones!
            echoGuardBlocked_.store(true, std::memory_order_release);
            cleanup();
            return;
        }
        resolvedId = autoRes.deviceId;
    }

    auto setErr = [&](const wchar_t* msg) {
        std::lock_guard<std::mutex> lk(infoMutex_);
        lastError_ = msg;
    };

    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || !enumerator) {
        setErr(L"Failed to create MMDeviceEnumerator");
        cleanup();
        return;
    }

    hr = enumerator->GetDevice(resolvedId.c_str(), &device);
    if (FAILED(hr) || !device) {
        // Selected device disappeared (e.g., unplugged monitor); retry Auto Zero-Echo before failing!
        auto fallback = ResolveAutoSilentEndpoint();
        if (fallback.foundSafe) {
            hr = enumerator->GetDevice(fallback.deviceId.c_str(), &device);
        } else {
            echoGuardBlocked_.store(true, std::memory_order_release);
            cleanup();
            return;
        }
    }

    if (FAILED(hr) || !device) {
        setErr(L"WASAPI output device unavailable");
        cleanup();
        return;
    }

    {
        std::wstring epName = GetDeviceFriendlyName(device);
        std::lock_guard<std::mutex> lk(infoMutex_);
        activeEndpointName_ = std::move(epName);
    }

    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&audioClient));
    if (FAILED(hr) || !audioClient) {
        setErr(L"Failed to activate IAudioClient");
        cleanup();
        return;
    }

    WAVEFORMATEXTENSIBLE wfex{};
    wfex.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wfex.Format.nChannels = 2;
    wfex.Format.nSamplesPerSec = static_cast<DWORD>(std::llround(sampleRate));
    wfex.Format.wBitsPerSample = 32;
    wfex.Format.nBlockAlign = 8;
    wfex.Format.nAvgBytesPerSec = wfex.Format.nSamplesPerSec * 8;
    wfex.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfex.Samples.wValidBitsPerSample = 32;
    wfex.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    wfex.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

    REFERENCE_TIME hnsBufferDuration = 300000; // 30 ms
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                  AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                  AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

    hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, hnsBufferDuration, 0,
                                 reinterpret_cast<WAVEFORMATEX*>(&wfex), nullptr);
    if (FAILED(hr)) {
        setErr(L"WASAPI Initialize failed (format/device error)");
        cleanup();
        return;
    }

    hr = audioClient->SetEventHandle(audioEvent);
    if (FAILED(hr)) {
        setErr(L"WASAPI SetEventHandle failed");
        cleanup();
        return;
    }

    UINT32 bufferFrameCount = 0;
    audioClient->GetBufferSize(&bufferFrameCount);

    hr = audioClient->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&renderClient));
    if (FAILED(hr) || !renderClient) {
        setErr(L"Failed to get IAudioRenderClient");
        cleanup();
        return;
    }

    BYTE* initData = nullptr;
    if (SUCCEEDED(renderClient->GetBuffer(bufferFrameCount, &initData)) && initData) {
        std::memset(initData, 0, bufferFrameCount * 2 * sizeof(float));
        renderClient->ReleaseBuffer(bufferFrameCount, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    hr = audioClient->Start();
    if (FAILED(hr)) {
        setErr(L"WASAPI Start failed");
        cleanup();
        return;
    }

    running_.store(true, std::memory_order_release);

    const size_t maxDriftFrames = static_cast<size_t>(sampleRate * 0.080);
    const size_t targetFillFrames = static_cast<size_t>(sampleRate * 0.025);
    std::vector<float> tempBuf(bufferFrameCount * 2, 0.0f);

    HANDLE waitHandles[2] = {audioEvent, wakeEvent_};

    while (!stopFlag_.load(std::memory_order_acquire)) {
        DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, 50);
        if (stopFlag_.load(std::memory_order_acquire)) break;
        if (waitRes == WAIT_OBJECT_0 + 1) continue;

        UINT32 padding = 0;
        if (FAILED(audioClient->GetCurrentPadding(&padding))) break;
        UINT32 framesAvail = bufferFrameCount - padding;
        if (framesAvail == 0) continue;

        size_t buffered = ring_.availableToRead();
        if (buffered > maxDriftFrames) {
            ring_.drop(buffered - targetFillFrames);
        }

        BYTE* dstBytes = nullptr;
        if (FAILED(renderClient->GetBuffer(framesAvail, &dstBytes)) || !dstBytes) {
            continue;
        }

        float* dst = reinterpret_cast<float*>(dstBytes);
        const bool isEnabled = enabled_.load(std::memory_order_relaxed);
        const float gain = gainLinear_.load(std::memory_order_relaxed);
        const bool useLimiter = softLimiter_.load(std::memory_order_relaxed);

        if (!isEnabled) {
            std::memset(dst, 0, framesAvail * 2 * sizeof(float));
            ring_.drop(ring_.availableToRead());
            peakL_.store(0.0f, std::memory_order_relaxed);
            peakR_.store(0.0f, std::memory_order_relaxed);
            renderClient->ReleaseBuffer(framesAvail, AUDCLNT_BUFFERFLAGS_SILENT);
            continue;
        }

        size_t got = ring_.pop(tempBuf.data(), framesAvail);
        if (got < framesAvail) {
            std::memset(tempBuf.data() + got * 2, 0, (framesAvail - got) * 2 * sizeof(float));
            if (got > 0) {
                underruns_.fetch_add(1, std::memory_order_relaxed);
            }
        }

        float pL = 0.0f;
        float pR = 0.0f;
        for (UINT32 i = 0; i < framesAvail; ++i) {
            float l = tempBuf[i * 2] * gain;
            float r = tempBuf[i * 2 + 1] * gain;
            if (useLimiter) {
                l = ApplySoftClip(l);
                r = ApplySoftClip(r);
            } else {
                l = (std::max)(-1.0f, (std::min)(1.0f, l));
                r = (std::max)(-1.0f, (std::min)(1.0f, r));
            }
            dst[i * 2] = l;
            dst[i * 2 + 1] = r;
            float al = std::fabs(l);
            float ar = std::fabs(r);
            if (al > pL) pL = al;
            if (ar > pR) pR = ar;
        }

        float prevL = peakL_.load(std::memory_order_relaxed) * 0.85f;
        float prevR = peakR_.load(std::memory_order_relaxed) * 0.85f;
        peakL_.store((std::max)(pL, prevL), std::memory_order_relaxed);
        peakR_.store((std::max)(pR, prevR), std::memory_order_relaxed);

        renderClient->ReleaseBuffer(framesAvail, 0);
    }

    cleanup();
}
