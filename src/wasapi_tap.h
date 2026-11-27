#pragma once
#include "ring_buffer.h"
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct WasapiEndpointInfo {
    std::wstring id;       // "AUTO" for Auto Zero-Echo, "" for Default, or MMDevice ID
    std::wstring name;
    bool isDefault = false;
    bool isSilentRecommended = false;
};

struct AutoEndpointResult {
    bool foundSafe = false;
    std::wstring deviceId;
    std::wstring deviceName;
    std::wstring reason;
};

struct WasapiTapStats {
    bool running = false;
    bool activeAudio = false;
    bool echoGuardBlocked = false;
    double sampleRate = 0.0;
    size_t bufferedFrames = 0;
    uint64_t underruns = 0;
    uint64_t overruns = 0;
    float peakL = 0.0f;
    float peakR = 0.0f;
    std::wstring activeEndpointName;
    std::wstring statusText;
};

std::vector<WasapiEndpointInfo> EnumerateWasapiPlaybackEndpoints();
AutoEndpointResult ResolveAutoSilentEndpoint();

class WasapiTapEngine {
public:
    WasapiTapEngine();
    ~WasapiTapEngine();

    bool start(double asioSampleRate, const std::wstring& deviceId);
    void stop();
    bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }

    // Called from real-time ASIO thread (wait-free, zero allocations)
    void pushStereoFrames(const float* interleavedStereo, size_t frames) noexcept;

    void setEnabled(bool enabled) noexcept { enabled_.store(enabled, std::memory_order_relaxed); }
    void setGainLinear(float gain) noexcept { gainLinear_.store(gain, std::memory_order_relaxed); }
    void setSoftLimiter(bool enabled) noexcept { softLimiter_.store(enabled, std::memory_order_relaxed); }

    WasapiTapStats getStats() const;

private:
    void workerLoop(double sampleRate, std::wstring deviceId);

    StereoRingBuffer ring_{32768};
    std::thread worker_;
    std::atomic<bool> stopFlag_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> enabled_{true};
    std::atomic<bool> softLimiter_{true};
    std::atomic<float> gainLinear_{1.0f};

    std::atomic<double> activeSampleRate_{0.0};
    std::atomic<uint64_t> underruns_{0};
    std::atomic<uint64_t> overruns_{0};
    std::atomic<float> peakL_{0.0f};
    std::atomic<float> peakR_{0.0f};

    HANDLE wakeEvent_ = nullptr;
    mutable std::mutex infoMutex_;
    std::wstring activeEndpointName_;
    std::wstring lastError_;
    std::atomic<bool> echoGuardBlocked_{false};
};
