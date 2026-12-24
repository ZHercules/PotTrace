#pragma once
#include <windows.h>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>

namespace pottrace::beauty::lookahead {
// Change epoch on any change of grant, source, track, seek or display geometry.
// Times are media microseconds. Invalid clocks never authorize work.
struct Clock {
    uint64_t epoch{};
    int64_t mediaUs{};
    double rate{};
    bool valid() const;
};
struct Point { float x{},y{}; };
// Last confirmed single subject, in displayed RGB thumbnail pixels.
// Missing landmarks or ambiguous subjects must be zeroed by the caller.
struct Regions {
    Point leftEye,rightEye,nose,leftJaw,rightJaw;
    Point leftShoulder,rightShoulder,leftHip,rightHip,leftKnee,rightKnee,leftAnkle,rightAnkle;
};
struct Result {
    bool matched{};
    float jaw{},eyes{},waist{},legs{}; // risks in [0,1], never positions
    int64_t sampleUs{}; // aligned decoder PTS, for local scheduling only
};
constexpr int columns=128,rows=72;
constexpr unsigned maxFrames=16;
constexpr unsigned maxDecodedFrames=19; // Current plus 150 ms at 120 fps. No shared ABI change.
struct Frame {
    uint64_t epoch{};
    int64_t mediaUs{};
    std::array<unsigned char,columns*rows> luma{};
};
// Already in exact display order on a single decoded segment. No matching
// by clock or visual similarity is necessary at this boundary.
Result decodedTrend(std::span<const Frame> frames,const Regions& regions,unsigned width,unsigned height);
class Matcher {
    Clock previous_{};
    int64_t previousPts_{};
    double offset_{};
    unsigned matches_{};
public:
    Result check(Clock clock,unsigned width,unsigned height,const unsigned char* rgb,
                 const Regions& regions,std::span<const Frame> frames,int horizonMs=100);
};

class Broker {
    struct State;
    std::unique_ptr<State> state_;
public:
    Broker();
    ~Broker();
    // Dedicated source thread. The caller keeps the verified synchronous,
    // independent read-only handle alive through stop(). No filename crosses
    // the decoder boundary. Call pump regularly while the grant is live.
    bool start(HANDLE file,const wchar_t* exe,Clock clock);
    bool pump(Clock clock,const std::function<bool()>& authorized);
    void stop();
    struct Stats {
        uint64_t bytes{};
        unsigned frames{};
        DWORD status{};
        size_t peakPrivate{};
        unsigned cpuPermille{};
        bool reduced{},pressureStopped{};
    };
    Stats stats() const; // Diagnostics for isolated tests, source thread only.
    // One render thread. Never waits for the source thread or decoder.
    Result check(Clock clock,unsigned width,unsigned height,const unsigned char* rgb,const Regions& regions);
};

// Offline test worker only. The Studio host has no file decoder.
int decodeWorker(const wchar_t* mapping);
}
