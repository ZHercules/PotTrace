#pragma once

#include <streams.h>
#include "../../PotTrace.Beauty/PotReserve.h"
#include <dvdmedia.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <wrl/client.h>

namespace pottrace::studio {
inline constexpr CLSID feedClass = {0xd2b62792,0x14f3,0x408c,{0x82,0xd0,0xb4,0xf4,0x7d,0x40,0x03,0x46}};
inline constexpr int64_t noClock = INT64_MIN;

// The presentation deadline uses graph time as elapsed wall time. Some
// players scale IReferenceClock without changing NewSegment's rate.
// Both inputs are in 100 ns units. Never adjust either clock.
class PlaybackClock {
    int64_t reference_{}, wall_{};
    bool anchored_{}, allowed_{true}, recovering_{};
    struct Point { int64_t reference, wall; };
    std::array<Point, 4> history_{};
    size_t next_{}, used_{}, withinTick_{};
    double speed_{1};
public:
    void rebase() noexcept { anchored_ = recovering_ = false; next_ = used_ = withinTick_ = 0; }
    bool allowed() const noexcept { return allowed_; }
    double speed() const noexcept { return speed_; }
    bool observe(int64_t reference, int64_t wall) noexcept {
        if (anchored_) {
            const auto elapsed = wall - wall_;
            // Decode bursts give noisy slopes. Allow one 10 ms audio
            // clock tick, but still detect a 0.1x step at 150 ms.
            if (elapsed >= 0 && elapsed < 1500000) return allowed_;
            const double slope = elapsed > 0 ? double(reference - reference_) / elapsed : 0;
            const bool withinTick = std::abs(double(reference-reference_)-elapsed)<=105000;
            if (std::abs(slope-1.)>.05 && !withinTick)
                allowed_ = false;
            const bool stable = slope >= .97 && slope <= 1.03;
            if (allowed_ || slope < 0 || slope > 5 || elapsed > 10000000) {
                next_ = used_ = withinTick_ = 0;
                speed_ = 1;
                recovering_ = false;
            } else {
                // Leave pre-render immediately, but budget live work over
                // four windows. The audio clock advances in uneven steps.
                history_[next_] = {reference_, wall_};
                next_ = (next_ + 1) % history_.size();
                if (used_ < history_.size()) ++used_;
                const auto first = history_[used_ == history_.size() ? next_ : 0];
                const auto average = double(reference - first.reference) / (wall - first.wall);
                // Two short windows can both look normal at 0.9x.
                // Require agreement with the entire recent clock span.
                // If every interval is within one audio tick, use the
                // complete window to disambiguate alternating quantization.
                withinTick_ = withinTick ? std::min(history_.size(),withinTick_+1) : 0;
                const bool normal = (recovering_ && stable) || withinTick_==history_.size();
                if (normal && used_==history_.size() && std::abs(average-1)<.02) {
                    allowed_ = true;
                    speed_ = 1;
                    next_ = used_ = withinTick_ = 0;
                } else if (std::abs(average - speed_) > .06)
                    speed_ = average >= .2 && average <= 4 ? std::round(average*10)/10 : 1.;
                recovering_ = !allowed_ && stable;
            }
        }
        anchored_ = true;
        reference_ = reference;
        wall_ = wall;
        return allowed_;
    }
};

// Feed and Collector are separate filters in the same graph. Share only
// the current clock multiplier, never a COM reference or a media position.
class ClockHint {
    std::mutex mutex_;
    const void* graph_{};
    uint64_t at_{};
    double speed_{1};
public:
    void update(const void* graph, double speed, uint64_t now) {
        if (!graph) return;
        std::lock_guard lock(mutex_);
        if (speed == 1 && graph != graph_) return;
        graph_ = graph;
        at_ = now;
        speed_ = speed;
    }
    double read(const void* graph, uint64_t now) {
        std::lock_guard lock(mutex_);
        return graph && graph == graph_ && now - at_ < 500 ? speed_ : 1.;
    }
};
inline ClockHint liveClock;

struct Layout {
    unsigned width{}, height{}, stride{};
    int matrix{};
    bool requireWeave{};
    bool whole(DWORD flags) const noexcept {
        return width && (!requireWeave || (flags & AM_VIDEO_FLAG_WEAVE)) &&
               !(flags & (AM_VIDEO_FLAG_FIELD_MASK | AM_VIDEO_FLAG_REPEAT_FIELD));
    }
    explicit operator bool() const noexcept { return width != 0; }
    unsigned bytes() const noexcept { return stride * height * 3 / 2; }
    bool operator==(const Layout&) const = default;
};

// A video connection can renegotiate its stride, visible rectangle or colour
// information in-band. Only accept a contiguous system-memory NV12 layout.
inline Layout layout(const AM_MEDIA_TYPE& type) noexcept {
    if (type.majortype != MEDIATYPE_Video || type.subtype != MEDIASUBTYPE_NV12 ||
        !type.pbFormat || type.bTemporalCompression) return {};
    BITMAPINFOHEADER header{};
    RECT visible{};
    DWORD colour{};
    bool mixed{};
    REFERENCE_TIME duration{};
    if (type.formattype == FORMAT_VideoInfo2 && type.cbFormat >= sizeof(VIDEOINFOHEADER2)) {
        VIDEOINFOHEADER2 video{};
        std::memcpy(&video, type.pbFormat, sizeof(video));
        // PotPlayer negotiates BobOrWeave even for progressive H.264.
        // Only accept complete samples that explicitly request weaving.
        if (video.dwInterlaceFlags & AMINTERLACE_IsInterlaced) {
            if ((video.dwInterlaceFlags & AMINTERLACE_1FieldPerSample) ||
                (video.dwInterlaceFlags & AMINTERLACE_DisplayModeMask)!=AMINTERLACE_DisplayModeBobOrWeave)return {};
            mixed=true;
        }
        if (video.dwControlFlags & AMCONTROL_COLORINFO_PRESENT) colour = video.dwControlFlags;
        header = video.bmiHeader;
        duration = video.AvgTimePerFrame;
        visible = video.rcSource;
    } else if (type.formattype == FORMAT_VideoInfo && type.cbFormat >= sizeof(VIDEOINFOHEADER)) {
        VIDEOINFOHEADER video{};
        std::memcpy(&video, type.pbFormat, sizeof(video));
        header = video.bmiHeader;
        duration = video.AvgTimePerFrame;
        visible = video.rcSource;
    } else return {};
    if (header.biSize < sizeof(header) || header.biCompression != MEDIASUBTYPE_NV12.Data1 ||
        header.biBitCount != 12 || header.biWidth <= 0 || header.biWidth > 2048 ||
        header.biHeight <= 0 || header.biHeight > 1080 || (header.biWidth | header.biHeight) & 1 ||
        (duration && (duration < 83333 || duration > 666667))) return {};
    if (visible.left || visible.top || (visible.right && visible.bottom != header.biHeight) ||
        (!visible.right && visible.bottom)) return {};
    const LONG width = visible.right ? visible.right : header.biWidth;
    if (width <= 0 || width > 1920 || width > header.biWidth || (width & 1)) return {};
    // VIDEOINFOHEADER2 carries the DXVA_ExtendedFormat bit fields above bit 7.
    const unsigned range = (colour >> 12) & 7, matrix = (colour >> 15) & 7;
    const unsigned primaries = (colour >> 22) & 31, transfer = colour >> 27;
    if ((range && range != 2) || matrix > 2 || primaries > 8 || transfer > 8) return {};
    Layout result{unsigned(width), unsigned(header.biHeight), unsigned(header.biWidth),
                  matrix ? (matrix == 1 ? 1 : 6) : (header.biHeight > 576 ? 1 : 6)};
    result.requireWeave=mixed;
    if (header.biSizeImage && header.biSizeImage != result.bytes()) return {};
    return result;
}

// The decoder retains ownership of the allocator. Queue only references to
// its original IMediaSamples, including all timing and side data. The worker
// delivers immediately, never waits for a target depth, clock or effect.
class Delivery {
    using Sample = Microsoft::WRL::ComPtr<IMediaSample>;
    static constexpr unsigned capacity = pottrace::beauty::potqueue::graphDepth;
    std::array<Sample, capacity> pending{};
    std::mutex lock;
    std::condition_variable changed;
    unsigned head{}, count{};
    bool busy{}, direct{}, cancelled{}, exiting{}, disabled{};
    HRESULT status{S_OK};
    Microsoft::WRL::ComPtr<IMemInputPin> peer;
    std::thread worker;

    void run() noexcept {
        const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::unique_lock guard(lock);
        for (;;) {
            changed.wait(guard, [&] { return count || exiting; });
            if (!count) break;
            auto sample = std::move(pending[head]);
            head = (head + 1) % capacity;
            --count;
            busy = true;
            const bool send = !cancelled && status == S_OK;
            guard.unlock();
            const HRESULT result = send ? peer->Receive(sample.Get()) : S_OK;
            sample.Reset();
            guard.lock();
            if (!cancelled && result != S_OK) status = result;
            busy = false;
            changed.notify_all();
        }
        guard.unlock();
        if (SUCCEEDED(init)) CoUninitialize();
    }
public:
    ~Delivery() { stop(); }

    // S_OK with queued == 0 means use ordinary DirectShow delivery on the
    // calling thread. Bypass and EOS must never overtake queued originals.
    HRESULT submit(IMemInputPin* pin, IMediaSample* sample, unsigned depth, unsigned& queued) {
        queued = 0;
        std::unique_lock guard(lock);
        depth = std::min(depth, capacity);
        if (depth && pin && !disabled && !cancelled && !worker.joinable()) {
            peer = pin;
            try { worker = std::thread(&Delivery::run, this); }
            catch (...) { peer.Reset(); disabled = true; }
        }
        if (!worker.joinable() || peer.Get() != pin) depth = 0;
        // Only the downstream pin can apply backpressure. Stop/flush wakes
        // this producer before trying to acquire the SDK receive lock.
        changed.wait(guard, [&] {
            return cancelled || status != S_OK || count + unsigned(busy) < std::max(depth, 1u);
        });
        if (cancelled) return S_FALSE;
        if (status != S_OK) return status;
        if (!depth) {
            direct = sample != nullptr;
            return S_OK;
        }
        pending[(head + count) % capacity] = sample;
        queued = ++count + unsigned(busy);
        changed.notify_all();
        return S_OK;
    }
    void delivered() {
        std::lock_guard guard(lock);
        direct = false;
    }
    HRESULT drain() {
        unsigned ignored{};
        return submit(nullptr, nullptr, 0, ignored);
    }
    bool cancel() {
        std::lock_guard guard(lock);
        cancelled = true;
        changed.notify_all();
        return busy || direct;
    }
    void reset() {
        std::unique_lock guard(lock);
        changed.wait(guard, [&] { return !busy && !count; });
        cancelled = false;
        status = S_OK;
    }
    void stop() {
        {
            std::lock_guard guard(lock);
            exiting = cancelled = true;
            changed.notify_all();
        }
        if (worker.joinable()) worker.join();
        peer.Reset();
        exiting = disabled = false;
    }
};

CUnknown* WINAPI create(LPUNKNOWN outer, HRESULT* hr);
}
