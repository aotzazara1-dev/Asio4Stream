#pragma once
#include "asio_abi.h"
#include "config.h"
#include "wasapi_tap.h"
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

struct StreamAsioLiveInfo {
    std::wstring targetDriverName;
    bool targetLoaded = false;
    bool streaming = false;
    double sampleRate = 0.0;
    long bufferSize = 0;
    long inputLatency = 0;
    long outputLatency = 0;
    long numOutputChannels = 2;
    WasapiTapStats tapStats;
};

class StreamASIO : public IASIO {
public:
    StreamASIO();
    virtual ~StreamASIO();

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IASIO
    ASIOBool init(void* sysHandle) override;
    void getDriverName(char* name) override;
    long getDriverVersion() override;
    void getErrorMessage(char* string) override;
    ASIOError start() override;
    ASIOError stop() override;
    ASIOError getChannels(long* numInputChannels, long* numOutputChannels) override;
    ASIOError getLatencies(long* inputLatency, long* outputLatency) override;
    ASIOError getBufferSize(long* minSize, long* maxSize, long* preferredSize, long* granularity) override;
    ASIOError canSampleRate(ASIOSampleRate sampleRate) override;
    ASIOError getSampleRate(ASIOSampleRate* sampleRate) override;
    ASIOError setSampleRate(ASIOSampleRate sampleRate) override;
    ASIOError getClockSources(ASIOClockSource* clocks, long* numSources) override;
    ASIOError setClockSource(long reference) override;
    ASIOError getSamplePosition(ASIOSamples* sPos, ASIOTimeStamp* tStamp) override;
    ASIOError getChannelInfo(ASIOChannelInfo* info) override;
    ASIOError createBuffers(ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize, ASIOCallbacks* callbacks) override;
    ASIOError disposeBuffers() override;
    ASIOError controlPanel() override;
    ASIOError future(long selector, void* opt) override;
    ASIOError outputReady() override;

    // Control panel helpers
    StreamAsioConfig getConfig();
    void applyConfig(const StreamAsioConfig& newCfg, bool requestResetIfTargetChanged);
    void openHardwareControlPanel();
    StreamAsioLiveInfo getLiveInfo();

private:
    bool loadTargetDriver();
    void unloadTargetDriver();
    void tapCurrentBuffers(long doubleBufferIndex) noexcept;
    void refreshTapChannelPointers();

    // Static ASIO callback trampolines (ASIO C callbacks have no user-data pointer)
    static void hookBufferSwitch(long doubleBufferIndex, ASIOBool directProcess);
    static void hookSampleRateDidChange(ASIOSampleRate sRate);
    static long hookAsioMessage(long selector, long value, void* message, double* opt);
    static ASIOTime* hookBufferSwitchTimeInfo(ASIOTime* params, long doubleBufferIndex, ASIOBool directProcess);

    static std::atomic<StreamASIO*> s_activeInstance;

    std::atomic<ULONG> refCount_{1};
    std::recursive_mutex stateMutex_;

    void* sysHandle_ = nullptr;
    IASIO* target_ = nullptr;
    StreamAsioConfig config_;
    std::string lastError_;

    ASIOCallbacks hostCallbacks_{};
    ASIOCallbacks proxyCallbacks_{};

    struct TrackedOutputBuffer {
        long channelNum = 0;
        void* buffers[2] = {nullptr, nullptr};
        ASIOSampleType sampleType = ASIOSTInt32LSB;
    };

    std::vector<TrackedOutputBuffer> outputBuffers_;
    long bufferSize_ = 0;
    double sampleRate_ = 48000.0;
    bool buffersCreated_ = false;
    std::atomic<bool> buffersReady_{false};
    std::atomic<bool> started_{false};

    // Fast-path atomic pointers/indices for real-time audio thread
    std::atomic<int> tapIdxL_{-1};
    std::atomic<int> tapIdxR_{-1};
    std::atomic<long> lastActiveDoubleBuf_{-1};
    std::atomic<bool> tappedThisSwitch_{false};
    std::vector<float> convertScratch_; // Pre-allocated in createBuffers()

    WasapiTapEngine tapEngine_;
};
