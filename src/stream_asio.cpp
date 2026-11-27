#include "stream_asio.h"
#include "control_panel.h"
#include <cmath>
#include <cstring>
#include <algorithm>

std::atomic<StreamASIO*> StreamASIO::s_activeInstance{nullptr};

// Convert a single ASIO channel buffer into interleaved float32 (stride = 2, offset = 0 for L or 1 for R)
static void ConvertAsioChannelToFloat(const void* src, ASIOSampleType type, float* dstInterleaved, size_t offset, long frames) noexcept {
    if (!src || frames <= 0) {
        for (long i = 0; i < frames; ++i) dstInterleaved[i * 2 + offset] = 0.0f;
        return;
    }

    switch (type) {
        case ASIOSTInt32LSB: {
            const auto* p = static_cast<const int32_t*>(src);
            constexpr float scale = 1.0f / 2147483648.0f;
            for (long i = 0; i < frames; ++i) {
                dstInterleaved[i * 2 + offset] = static_cast<float>(p[i]) * scale;
            }
            break;
        }
        case ASIOSTInt32LSB24: {
            const auto* p = static_cast<const int32_t*>(src);
            constexpr float scale = 1.0f / 8388608.0f;
            for (long i = 0; i < frames; ++i) {
                // Sign-extend 24-bit in 32-bit container
                int32_t v = (p[i] << 8) >> 8;
                dstInterleaved[i * 2 + offset] = static_cast<float>(v) * scale;
            }
            break;
        }
        case ASIOSTInt32LSB20: {
            const auto* p = static_cast<const int32_t*>(src);
            constexpr float scale = 1.0f / 524288.0f;
            for (long i = 0; i < frames; ++i) {
                int32_t v = (p[i] << 12) >> 12;
                dstInterleaved[i * 2 + offset] = static_cast<float>(v) * scale;
            }
            break;
        }
        case ASIOSTInt32LSB18: {
            const auto* p = static_cast<const int32_t*>(src);
            constexpr float scale = 1.0f / 131072.0f;
            for (long i = 0; i < frames; ++i) {
                int32_t v = (p[i] << 14) >> 14;
                dstInterleaved[i * 2 + offset] = static_cast<float>(v) * scale;
            }
            break;
        }
        case ASIOSTInt32LSB16: {
            const auto* p = static_cast<const int32_t*>(src);
            constexpr float scale = 1.0f / 32768.0f;
            for (long i = 0; i < frames; ++i) {
                int32_t v = (p[i] << 16) >> 16;
                dstInterleaved[i * 2 + offset] = static_cast<float>(v) * scale;
            }
            break;
        }
        case ASIOSTInt24LSB: {
            const auto* p = static_cast<const uint8_t*>(src);
            constexpr float scale = 1.0f / 8388608.0f;
            for (long i = 0; i < frames; ++i) {
                int32_t b0 = p[i * 3 + 0];
                int32_t b1 = p[i * 3 + 1];
                int32_t b2 = static_cast<int8_t>(p[i * 3 + 2]);
                int32_t v = (b2 << 16) | (b1 << 8) | b0;
                dstInterleaved[i * 2 + offset] = static_cast<float>(v) * scale;
            }
            break;
        }
        case ASIOSTInt16LSB: {
            const auto* p = static_cast<const int16_t*>(src);
            constexpr float scale = 1.0f / 32768.0f;
            for (long i = 0; i < frames; ++i) {
                dstInterleaved[i * 2 + offset] = static_cast<float>(p[i]) * scale;
            }
            break;
        }
        case ASIOSTFloat32LSB: {
            const auto* p = static_cast<const float*>(src);
            for (long i = 0; i < frames; ++i) {
                dstInterleaved[i * 2 + offset] = p[i];
            }
            break;
        }
        case ASIOSTFloat64LSB: {
            const auto* p = static_cast<const double*>(src);
            for (long i = 0; i < frames; ++i) {
                dstInterleaved[i * 2 + offset] = static_cast<float>(p[i]);
            }
            break;
        }
        default: {
            for (long i = 0; i < frames; ++i) {
                dstInterleaved[i * 2 + offset] = 0.0f;
            }
            break;
        }
    }
}

StreamASIO::StreamASIO() {
    config_ = LoadStreamAsioConfig();
    tapEngine_.setEnabled(config_.tapEnabled);
    tapEngine_.setSoftLimiter(config_.softLimiter);
    tapEngine_.setGainLinear(std::pow(10.0f, config_.tapGainDb / 20.0f));
}

StreamASIO::~StreamASIO() {
    buffersReady_.store(false, std::memory_order_release);
    tapEngine_.stop();
    unloadTargetDriver();
    StreamASIO* expected = this;
    s_activeInstance.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

HRESULT STDMETHODCALLTYPE StreamASIO::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, CLSID_StreamASIO)) {
        *ppvObject = static_cast<IASIO*>(this);
        AddRef();
        return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE StreamASIO::AddRef() {
    return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
}

ULONG STDMETHODCALLTYPE StreamASIO::Release() {
    ULONG count = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (count == 0) {
        delete this;
    }
    return count;
}

bool StreamASIO::loadTargetDriver() {
    unloadTargetDriver();

    if (config_.targetAsioClsid.empty()) {
        lastError_ = "No target hardware ASIO driver configured.";
        return false;
    }

    GUID targetClsid{};
    if (FAILED(CLSIDFromString(config_.targetAsioClsid.c_str(), &targetClsid))) {
        lastError_ = "Invalid target ASIO CLSID in configuration.";
        return false;
    }

    if (IsEqualGUID(targetClsid, CLSID_StreamASIO)) {
        lastError_ = "StreamASIO cannot wrap itself.";
        return false;
    }

    // Standard Steinberg ASIO convention: IID == driver's own CLSID
    IASIO* drv = nullptr;
    HRESULT hr = CoCreateInstance(targetClsid, nullptr, CLSCTX_INPROC_SERVER, targetClsid, reinterpret_cast<void**>(&drv));
    if (FAILED(hr) || !drv) {
        // Fallback to IID_IUnknown
        hr = CoCreateInstance(targetClsid, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, reinterpret_cast<void**>(&drv));
    }

    if (FAILED(hr) || !drv) {
        lastError_ = "Failed to instantiate target hardware ASIO driver via COM.";
        return false;
    }

    if (drv->init(sysHandle_) != ASIOTrue) {
        char errBuf[256] = {};
        drv->getErrorMessage(errBuf);
        lastError_ = errBuf[0] ? errBuf : "Target hardware ASIO driver init() failed.";
        drv->Release();
        return false;
    }

    target_ = drv;
    ASIOSampleRate sr = 48000.0;
    if (target_->getSampleRate(&sr) == ASE_OK && sr > 0.0) {
        sampleRate_ = sr;
    }
    return true;
}

void StreamASIO::unloadTargetDriver() {
    buffersReady_.store(false, std::memory_order_release);
    if (target_) {
        if (started_.load(std::memory_order_acquire)) {
            target_->stop();
            started_.store(false, std::memory_order_release);
        }
        if (buffersCreated_) {
            target_->disposeBuffers();
            buffersCreated_ = false;
        }
        target_->Release();
        target_ = nullptr;
    }
    outputBuffers_.clear();
    tapIdxL_.store(-1, std::memory_order_release);
    tapIdxR_.store(-1, std::memory_order_release);
}

ASIOBool StreamASIO::init(void* sysHandle) {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    sysHandle_ = sysHandle;
    config_ = LoadStreamAsioConfig();
    tapEngine_.setEnabled(config_.tapEnabled);
    tapEngine_.setSoftLimiter(config_.softLimiter);
    tapEngine_.setGainLinear(std::pow(10.0f, config_.tapGainDb / 20.0f));
    if (loadTargetDriver()) {
        s_activeInstance.store(this, std::memory_order_release);
        return ASIOTrue;
    }
    return ASIOFalse;
}

void StreamASIO::getDriverName(char* name) {
    if (name) {
        std::strncpy(name, STREAM_ASIO_NAME_A, 31);
        name[31] = '\0';
    }
}

long StreamASIO::getDriverVersion() {
    return 120; // v1.2.0 (Bug-audited: safe Control Panel loop, thread-safe telemetry, lifecycle guards)
}

void StreamASIO::getErrorMessage(char* string) {
    if (!string) return;
    if (!lastError_.empty()) {
        std::strncpy(string, lastError_.c_str(), 123);
        string[123] = '\0';
    } else if (target_) {
        target_->getErrorMessage(string);
    } else {
        string[0] = '\0';
    }
}

ASIOError StreamASIO::start() {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    if (!target_) return ASE_NotPresent;

    ASIOSampleRate sr = 48000.0;
    if (target_->getSampleRate(&sr) == ASE_OK && sr > 0.0) {
        sampleRate_ = sr;
    }

    if (config_.tapEnabled) {
        tapEngine_.start(sampleRate_, config_.wasapiDeviceId);
    }

    ASIOError err = target_->start();
    if (err == ASE_OK) {
        started_.store(true, std::memory_order_release);
    } else {
        tapEngine_.stop();
    }
    return err;
}

ASIOError StreamASIO::stop() {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    started_.store(false, std::memory_order_release);
    ASIOError err = target_ ? target_->stop() : ASE_OK;
    tapEngine_.stop();
    return err;
}

ASIOError StreamASIO::getChannels(long* numInputChannels, long* numOutputChannels) {
    if (!target_) return ASE_NotPresent;
    return target_->getChannels(numInputChannels, numOutputChannels);
}

ASIOError StreamASIO::getLatencies(long* inputLatency, long* outputLatency) {
    if (!target_) return ASE_NotPresent;
    return target_->getLatencies(inputLatency, outputLatency);
}

ASIOError StreamASIO::getBufferSize(long* minSize, long* maxSize, long* preferredSize, long* granularity) {
    if (!target_) return ASE_NotPresent;
    return target_->getBufferSize(minSize, maxSize, preferredSize, granularity);
}

ASIOError StreamASIO::canSampleRate(ASIOSampleRate sampleRate) {
    if (!target_) return ASE_NotPresent;
    return target_->canSampleRate(sampleRate);
}

ASIOError StreamASIO::getSampleRate(ASIOSampleRate* sampleRate) {
    if (!target_) return ASE_NotPresent;
    ASIOError err = target_->getSampleRate(sampleRate);
    if (err == ASE_OK && sampleRate) {
        sampleRate_ = *sampleRate;
    }
    return err;
}

ASIOError StreamASIO::setSampleRate(ASIOSampleRate sampleRate) {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    if (!target_) return ASE_NotPresent;
    ASIOError err = target_->setSampleRate(sampleRate);
    if (err == ASE_OK) {
        sampleRate_ = sampleRate;
        if (started_.load(std::memory_order_acquire) && config_.tapEnabled) {
            tapEngine_.start(sampleRate_, config_.wasapiDeviceId);
        }
    }
    return err;
}

ASIOError StreamASIO::getClockSources(ASIOClockSource* clocks, long* numSources) {
    if (!target_) return ASE_NotPresent;
    return target_->getClockSources(clocks, numSources);
}

ASIOError StreamASIO::setClockSource(long reference) {
    if (!target_) return ASE_NotPresent;
    return target_->setClockSource(reference);
}

ASIOError StreamASIO::getSamplePosition(ASIOSamples* sPos, ASIOTimeStamp* tStamp) {
    if (!target_) return ASE_NotPresent;
    return target_->getSamplePosition(sPos, tStamp);
}

ASIOError StreamASIO::getChannelInfo(ASIOChannelInfo* info) {
    if (!target_) return ASE_NotPresent;
    return target_->getChannelInfo(info);
}

void StreamASIO::refreshTapChannelPointers() {
    int idxL = -1;
    int idxR = -1;
    const long wantL = config_.tapChannelStart;
    const long wantR = config_.tapChannelStart + 1;

    for (size_t i = 0; i < outputBuffers_.size(); ++i) {
        if (outputBuffers_[i].channelNum == wantL) idxL = static_cast<int>(i);
        if (outputBuffers_[i].channelNum == wantR) idxR = static_cast<int>(i);
    }

    // Fallback to first 2 active output channels if configured pair isn't active in the DAW
    if (idxL < 0 && !outputBuffers_.empty()) idxL = 0;
    if (idxR < 0 && outputBuffers_.size() >= 2) idxR = 1;
    else if (idxR < 0) idxR = idxL;

    tapIdxL_.store(idxL, std::memory_order_release);
    tapIdxR_.store(idxR, std::memory_order_release);
}

ASIOError StreamASIO::createBuffers(ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize, ASIOCallbacks* callbacks) {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    if (!target_) return ASE_NotPresent;
    if (!bufferInfos || !callbacks || bufferSize <= 0) return ASE_InvalidParameter;

    buffersReady_.store(false, std::memory_order_release);
    s_activeInstance.store(this, std::memory_order_release);

    hostCallbacks_ = *callbacks;
    proxyCallbacks_.bufferSwitch = &StreamASIO::hookBufferSwitch;
    proxyCallbacks_.sampleRateDidChange = &StreamASIO::hookSampleRateDidChange;
    proxyCallbacks_.asioMessage = &StreamASIO::hookAsioMessage;
    proxyCallbacks_.bufferSwitchTimeInfo = callbacks->bufferSwitchTimeInfo ? &StreamASIO::hookBufferSwitchTimeInfo : nullptr;

    ASIOError err = target_->createBuffers(bufferInfos, numChannels, bufferSize, &proxyCallbacks_);
    if (err != ASE_OK) {
        return err;
    }

    bufferSize_ = bufferSize;
    buffersCreated_ = true;
    convertScratch_.assign(static_cast<size_t>(bufferSize) * 2, 0.0f);

    outputBuffers_.clear();
    for (long i = 0; i < numChannels; ++i) {
        if (bufferInfos[i].isInput == ASIOFalse) {
            TrackedOutputBuffer tb;
            tb.channelNum = bufferInfos[i].channelNum;
            tb.buffers[0] = bufferInfos[i].buffers[0];
            tb.buffers[1] = bufferInfos[i].buffers[1];

            ASIOChannelInfo ci{};
            ci.channel = tb.channelNum;
            ci.isInput = ASIOFalse;
            if (target_->getChannelInfo(&ci) == ASE_OK) {
                tb.sampleType = ci.type;
            }
            outputBuffers_.push_back(tb);
        }
    }

    refreshTapChannelPointers();
    buffersReady_.store(true, std::memory_order_release);
    return ASE_OK;
}

ASIOError StreamASIO::disposeBuffers() {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    buffersReady_.store(false, std::memory_order_release);
    tapEngine_.stop();
    buffersCreated_ = false;
    outputBuffers_.clear();
    tapIdxL_.store(-1, std::memory_order_release);
    tapIdxR_.store(-1, std::memory_order_release);
    if (!target_) return ASE_OK;
    return target_->disposeBuffers();
}

ASIOError StreamASIO::controlPanel() {
    ShowStreamAsioControlPanel(this, static_cast<HWND>(sysHandle_));
    return ASE_OK;
}

ASIOError StreamASIO::future(long selector, void* opt) {
    if (!target_) return ASE_NotPresent;
    return target_->future(selector, opt);
}

ASIOError StreamASIO::outputReady() {
    // If DAW calls outputReady() during bufferSwitch, tap the freshly rendered buffers right now!
    long idx = lastActiveDoubleBuf_.load(std::memory_order_acquire);
    if (idx >= 0 && !tappedThisSwitch_.exchange(true, std::memory_order_acq_rel)) {
        tapCurrentBuffers(idx);
    }
    if (!target_) return ASE_NotPresent;
    return target_->outputReady();
}

void StreamASIO::tapCurrentBuffers(long doubleBufferIndex) noexcept {
    if (doubleBufferIndex < 0 || doubleBufferIndex > 1) return;
    if (!buffersReady_.load(std::memory_order_acquire)) return;
    if (!tapEngine_.isRunning()) return;

    const int iL = tapIdxL_.load(std::memory_order_acquire);
    const int iR = tapIdxR_.load(std::memory_order_acquire);
    if (iL < 0 || iL >= static_cast<int>(outputBuffers_.size())) return;

    const long frames = bufferSize_;
    if (frames <= 0 || convertScratch_.size() < static_cast<size_t>(frames) * 2) return;

    const auto& bufL = outputBuffers_[iL];
    ConvertAsioChannelToFloat(bufL.buffers[doubleBufferIndex], bufL.sampleType, convertScratch_.data(), 0, frames);

    if (iR >= 0 && iR < static_cast<int>(outputBuffers_.size())) {
        const auto& bufR = outputBuffers_[iR];
        ConvertAsioChannelToFloat(bufR.buffers[doubleBufferIndex], bufR.sampleType, convertScratch_.data(), 1, frames);
    } else {
        for (long i = 0; i < frames; ++i) {
            convertScratch_[i * 2 + 1] = convertScratch_[i * 2];
        }
    }

    tapEngine_.pushStereoFrames(convertScratch_.data(), static_cast<size_t>(frames));
}

void StreamASIO::hookBufferSwitch(long doubleBufferIndex, ASIOBool directProcess) {
    auto* self = s_activeInstance.load(std::memory_order_acquire);
    if (!self) return;

    self->lastActiveDoubleBuf_.store(doubleBufferIndex, std::memory_order_release);
    self->tappedThisSwitch_.store(false, std::memory_order_release);

    if (self->hostCallbacks_.bufferSwitch) {
        self->hostCallbacks_.bufferSwitch(doubleBufferIndex, directProcess);
    }

    if (!self->tappedThisSwitch_.exchange(true, std::memory_order_acq_rel)) {
        self->tapCurrentBuffers(doubleBufferIndex);
    }
}

ASIOTime* StreamASIO::hookBufferSwitchTimeInfo(ASIOTime* params, long doubleBufferIndex, ASIOBool directProcess) {
    auto* self = s_activeInstance.load(std::memory_order_acquire);
    if (!self) return params;

    self->lastActiveDoubleBuf_.store(doubleBufferIndex, std::memory_order_release);
    self->tappedThisSwitch_.store(false, std::memory_order_release);

    ASIOTime* ret = params;
    if (self->hostCallbacks_.bufferSwitchTimeInfo) {
        ret = self->hostCallbacks_.bufferSwitchTimeInfo(params, doubleBufferIndex, directProcess);
    }

    if (!self->tappedThisSwitch_.exchange(true, std::memory_order_acq_rel)) {
        self->tapCurrentBuffers(doubleBufferIndex);
    }
    return ret;
}

void StreamASIO::hookSampleRateDidChange(ASIOSampleRate sRate) {
    auto* self = s_activeInstance.load(std::memory_order_acquire);
    if (!self) return;
    self->sampleRate_ = sRate;
    if (self->started_.load(std::memory_order_acquire) && self->config_.tapEnabled) {
        self->tapEngine_.start(sRate, self->config_.wasapiDeviceId);
    }
    if (self->hostCallbacks_.sampleRateDidChange) {
        self->hostCallbacks_.sampleRateDidChange(sRate);
    }
}

long StreamASIO::hookAsioMessage(long selector, long value, void* message, double* opt) {
    auto* self = s_activeInstance.load(std::memory_order_acquire);
    if (!self || !self->hostCallbacks_.asioMessage) return 0;
    return self->hostCallbacks_.asioMessage(selector, value, message, opt);
}

StreamAsioConfig StreamASIO::getConfig() {
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    return config_;
}

void StreamASIO::applyConfig(const StreamAsioConfig& newCfg, bool requestResetIfTargetChanged) {
    bool targetChanged = false;
    bool endpointChanged = false;
    bool wasStarted = started_.load(std::memory_order_acquire);

    {
        std::lock_guard<std::recursive_mutex> lock(stateMutex_);
        targetChanged = (config_.targetAsioClsid != newCfg.targetAsioClsid);
        endpointChanged = (config_.wasapiDeviceId != newCfg.wasapiDeviceId) ||
                          (config_.tapEnabled != newCfg.tapEnabled);
        config_ = newCfg;
        SaveStreamAsioConfig(config_);

        tapEngine_.setEnabled(config_.tapEnabled);
        tapEngine_.setSoftLimiter(config_.softLimiter);
        tapEngine_.setGainLinear(std::pow(10.0f, config_.tapGainDb / 20.0f));
        refreshTapChannelPointers();

        if (endpointChanged && wasStarted) {
            if (config_.tapEnabled) {
                tapEngine_.start(sampleRate_, config_.wasapiDeviceId);
            } else {
                tapEngine_.stop();
            }
        }
    }

    if (targetChanged && requestResetIfTargetChanged && hostCallbacks_.asioMessage) {
        // Ask the DAW to cleanly reset & re-initialize StreamASIO with the newly chosen hardware ASIO driver
        hostCallbacks_.asioMessage(kAsioResetRequest, 0, nullptr, nullptr);
    }
}

void StreamASIO::openHardwareControlPanel() {
    IASIO* drv = nullptr;
    {
        std::lock_guard<std::recursive_mutex> lock(stateMutex_);
        drv = target_;
    }
    if (drv) {
        drv->controlPanel();
    }
}

StreamAsioLiveInfo StreamASIO::getLiveInfo() {
    StreamAsioLiveInfo info;
    std::lock_guard<std::recursive_mutex> lock(stateMutex_);
    info.targetDriverName = config_.targetAsioName;
    info.targetLoaded = (target_ != nullptr);
    info.streaming = started_.load(std::memory_order_acquire);
    info.sampleRate = sampleRate_;
    info.bufferSize = bufferSize_;
    if (target_) {
        long inCh = 0, outCh = 0;
        if (target_->getChannels(&inCh, &outCh) == ASE_OK) {
            info.numOutputChannels = outCh;
        }
        target_->getLatencies(&info.inputLatency, &info.outputLatency);
    }
    info.tapStats = tapEngine_.getStats();
    return info;
}
