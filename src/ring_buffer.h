#pragma once
#include <atomic>
#include <cstddef>
#include <cstring>
#include <algorithm>
#include <vector>

// Wait-free Single-Producer Single-Consumer (SPSC) stereo float ring buffer.
// Producer: Real-time ASIO audio thread (zero locks, zero allocations).
// Consumer: Background WASAPI stream thread.
class StereoRingBuffer {
public:
    explicit StereoRingBuffer(size_t capacityFramesPowerOf2 = 16384)
        : capacity_(nextPow2(capacityFramesPowerOf2)),
          mask_(capacity_ - 1),
          data_(capacity_ * 2, 0.0f) {}

    void reset() noexcept {
        readIdx_.store(0, std::memory_order_release);
        writeIdx_.store(0, std::memory_order_release);
    }

    size_t capacity() const noexcept { return capacity_; }

    size_t availableToRead() const noexcept {
        const size_t w = writeIdx_.load(std::memory_order_acquire);
        const size_t r = readIdx_.load(std::memory_order_relaxed);
        return w - r;
    }

    size_t availableToWrite() const noexcept {
        const size_t w = writeIdx_.load(std::memory_order_relaxed);
        const size_t r = readIdx_.load(std::memory_order_acquire);
        return capacity_ - (w - r);
    }

    // Push interleaved stereo float frames [L0, R0, L1, R1, ...].
    // Returns number of frames actually written. Never blocks.
    size_t push(const float* interleavedStereo, size_t frames) noexcept {
        const size_t w = writeIdx_.load(std::memory_order_relaxed);
        const size_t r = readIdx_.load(std::memory_order_acquire);
        const size_t freeFrames = capacity_ - (w - r);
        const size_t toWrite = (frames < freeFrames) ? frames : freeFrames;
        if (toWrite == 0) return 0;

        const size_t start = w & mask_;
        const size_t firstPart = (std::min)(toWrite, capacity_ - start);
        const size_t secondPart = toWrite - firstPart;

        std::memcpy(&data_[start * 2], interleavedStereo, firstPart * 2 * sizeof(float));
        if (secondPart > 0) {
            std::memcpy(&data_[0], interleavedStereo + firstPart * 2, secondPart * 2 * sizeof(float));
        }

        writeIdx_.store(w + toWrite, std::memory_order_release);
        return toWrite;
    }

    // Pop interleaved stereo float frames. Returns number of frames read.
    size_t pop(float* outInterleavedStereo, size_t frames) noexcept {
        const size_t r = readIdx_.load(std::memory_order_relaxed);
        const size_t w = writeIdx_.load(std::memory_order_acquire);
        const size_t avail = w - r;
        const size_t toRead = (frames < avail) ? frames : avail;
        if (toRead == 0) return 0;

        const size_t start = r & mask_;
        const size_t firstPart = (std::min)(toRead, capacity_ - start);
        const size_t secondPart = toRead - firstPart;

        std::memcpy(outInterleavedStereo, &data_[start * 2], firstPart * 2 * sizeof(float));
        if (secondPart > 0) {
            std::memcpy(outInterleavedStereo + firstPart * 2, &data_[0], secondPart * 2 * sizeof(float));
        }

        readIdx_.store(r + toRead, std::memory_order_release);
        return toRead;
    }

    // Discard oldest frames (called ONLY by consumer thread to bound drift/latency).
    void drop(size_t frames) noexcept {
        const size_t r = readIdx_.load(std::memory_order_relaxed);
        const size_t w = writeIdx_.load(std::memory_order_acquire);
        const size_t avail = w - r;
        const size_t toDrop = (frames < avail) ? frames : avail;
        readIdx_.store(r + toDrop, std::memory_order_release);
    }

private:
    static size_t nextPow2(size_t v) {
        size_t p = 1;
        while (p < v) p <<= 1;
        return p;
    }

    size_t capacity_;
    size_t mask_;
    std::vector<float> data_;
    alignas(64) std::atomic<size_t> writeIdx_{0};
    alignas(64) std::atomic<size_t> readIdx_{0};
};
