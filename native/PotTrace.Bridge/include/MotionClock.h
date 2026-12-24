#pragma once
#include "MotionSource.h"
#include "../../PotTrace.Mpv/Surface.h"
#include <cmath>

namespace pottrace::motion {
// No title, source name, history token or position queue. The source and
// the presentation may observe a seek in different threads. A late sample
// must never be stamped with the *new* segment just because it arrived late.
class PlaybackClock {
    std::atomic<uint64_t> serial{1};
    // Coarse Time callbacks can first report the old position after a
    // DirectShow seek. They can invalidate the live tracker, but a decoded
    // queue already received NewSegment and verifies every sample's PTS.
    std::atomic<uint64_t> graphSerial{1};
    std::atomic<double> speed{1};
    std::atomic<double> presentationFps{};
    std::atomic<double> presentationRate{};
    SRWLOCK gate=SRWLOCK_INIT;
    Clock last{};
    LONG film{};
    double callbackLead{};
public:
    void setFps(double nominal,double rate) noexcept {
        const double result=nominal*rate;
        const bool valid=nominal>0 && rate>0 && std::isfinite(result);
        presentationRate.store(valid && rate>=.2 && rate<=4 ? rate : 0);
        presentationFps.store(valid?result:0);
    }
    double fps(const mpv::Surface* screen,LONG token) const noexcept {
        const auto value=presentationFps.load();
        return screen && screen->matches(token)?value:0;
    }
    void change(double rate=1) noexcept {
        presentationRate.store(0);
        speed.store(rate);
        graphSerial.fetch_add(1);
        serial.fetch_add(1);
    }
    uint64_t graphSegment(const mpv::Surface* screen,LONG token) const noexcept {
        auto value=graphSerial.load();
        return screen && screen->matches(token)?value:0;
    }
    uint64_t segment(const mpv::Surface* screen,LONG token) const noexcept {
        auto value=serial.load();
        return screen && screen->matches(token) ? value : 0;
    }
    void sample(const mpv::Surface* screen,LONG token,uint64_t ticket,int64_t positionMs,
                uint64_t at,double rate,bool potCallback=false) noexcept {
        if(!ticket || ticket!=segment(screen,token) || positionMs<0 || !std::isfinite(rate) ||
           rate<=0 || !TryAcquireSRWLockExclusive(&gate))return;
        if(ticket==segment(screen,token)){
            double lead=0;
            if(last.segment==ticket && film==token){
                // A sample can arrive after a newer observation from another
                // thread. Only media time, never the sampling clock, can seek.
                if(at<last.sampledAt){ReleaseSRWLockExclusive(&gate);return;}
                // Also catch missing seek notifications, loops and a clock
                // advancing while paused. The time is never a frame ID.
                const auto dt=at-last.sampledAt;
                const auto delta=positionMs-last.positionMs;
                // PotPlayer reports a position quantized to about 0.5 s in
                // callbacks spaced ~1.1 s apart. A +1.5 s step can be normal.
                // Bound cumulative lead too, so repeated jumps cannot hide
                // behind the tolerance. DirectShow NewSegment always wins.
                // PotPlayer can scale IReferenceClock while NewSegment
                // continues to report 1x. Use the measured multiplier only
                // to predict callback progress. Small measurement variations
                // are not new segments and never modify the media clock.
                const auto observed=potCallback && rate==1 ? presentationRate.load() : 0.;
                const auto expected=observed>0 ? observed : rate;
                const double excess=double(delta)-double(dt)*expected;
                const bool coarse=potCallback && !last.paused && screen->current>0 && dt>=900;
                if(coarse && callbackLead+excess>0)lead=callbackLead+excess;
                const bool jumped=coarse ? lead>550*expected : excess>250;
                if(rate!=last.rate || delta<0 || jumped ||
                   (last.paused && screen->current<0 && delta!=0)){
                    lead=0;
                    if(serial.compare_exchange_strong(ticket,ticket+1))++ticket;
                    else {ReleaseSRWLockExclusive(&gate);return;}
                }
            }
            callbackLead=lead;
            last={ticket,at,positionMs,rate,screen->current<0};
            film=token;
        }
        ReleaseSRWLockExclusive(&gate);
    }
    void sample(const mpv::Surface* screen,LONG token,int64_t positionMs,
                uint64_t at=GetTickCount64()) noexcept {
        auto ticket=segment(screen,token);
        if(ticket)sample(screen,token,ticket,positionMs,at,speed.load(),true);
    }
    bool read(const mpv::Surface* screen,LONG token,Clock* out) noexcept {
        if(!out)return false;
        *out={};
        if(!TryAcquireSRWLockShared(&gate))return false;
        const bool ok=film==token && last.segment && last.segment==segment(screen,token)
                      && last.paused==(screen->current<0);
        if(ok)*out=last;
        ReleaseSRWLockShared(&gate);
        return ok;
    }
};
}
