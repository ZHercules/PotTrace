#pragma once
#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>

namespace pottrace::mpv {
struct Sample {
    long long at, position;
    double rate;
    std::string_view kind, state;
    bool gap=false;
};

// Position comes from mpv, elapsed time from the monotonic clock.
// Never extrapolate a seek, a stall or the tail past the last frame.
class Sampler {
    std::optional<Sample> last;
public:
    Sample open(long long at, long long pos, double rate, bool paused) {
        last=Sample{at,pos,rate,"MediaOpened",paused?"Paused":"Playing"};
        return *last;
    }
    std::optional<Sample> tick(long long at, long long pos, double rate,
                               bool paused, bool buffering, bool seek=false) {
        if (!last) return {};
        const auto dt=at-last->at;
        Sample s{at,pos,rate,"Snapshot",paused?"Paused":buffering?"Buffering":"Playing"};
        const double expected=dt*last->rate;
        if (seek) s.kind="Seeked";
        else if (s.state!=last->state) {
            if (paused) s.kind="Paused";
            else if (buffering) s.kind="BufferingStarted";
            else s.kind=last->state=="Paused"?"Resumed":"BufferingEnded";
        } else if (rate!=last->rate) s.kind="RateChanged";
        else if (!paused && !buffering && (pos<last->position ||
            std::abs(pos-last->position-expected)>std::max(500.,expected*.20)))
            s.kind="PositionDiscontinuity";
        // Do not cut a low-FPS clip on repeated reads of the same frame.
        if ((s.kind=="Snapshot" || s.kind=="RateChanged") && !paused && !buffering && pos==last->position && dt<450) return {};
        s.gap=dt>1500 || dt<0;
        last=s;
        return last;
    }
    std::optional<Sample> close(long long at,bool eof) {
        if (!last) return {};
        Sample s{at,last->position,last->rate,eof?"Completed":"MediaClosed","Stopped",at-last->at>1500};
        last.reset();
        return s;
    }
};
}
