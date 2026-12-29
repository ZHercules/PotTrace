#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pottrace::beauty {
// The host samples the monotonic clock once per thumbnail. Hints are
// independently confirmed limits, never candidate coordinates.
inline bool measureFirstFit(bool decoded,bool fast,bool changed,int view,int fps) {
    // On a high-rate restart, the first analyzable picture can follow
    // expired jobs. Run the same direct detector on this actual picture.
    return decoded && fast && changed && view>0 && (view==1 || (fps>=100 && view<=fps/4));
}
// A long sample splits the decoded timeline without restarting its
// serial numbers. Retire any pending job and measure the new frame.
inline bool decodedSplice(bool decoded,bool fast,bool changed,int view,int fps,int previousDecodedView) {
    return decoded && fast && changed && fps>=55 && fps<=60 &&
        previousDecodedView>0 && view>1 && view-1==previousDecodedView;
}
struct MotionSample {
    uint64_t ms{};
    bool paused{},adjusted{};
    float faceRisk{},bodyRisk{};
    float eyeRisk{},waistRisk{},legRisk{};
    bool skipped{};
    bool opening{};
    bool measuredOpening{};
    bool handoff{};
    bool automaticPortrait{};
    bool follows(uint64_t previous) const {return ms>=previous && ms-previous<=100;}
};
inline float trendLimit(float risk) {
    return std::isfinite(risk) ? 1-.8f*std::clamp(risk,0.f,1.f) : 1.f;
}
inline float residualLimit(float residual,float low=.03f,float high=.10f) {
    // Valid but inconsistent geometry stays light. Hard vetoes are
    // independent of motion and always win, including during recovery.
    float t=std::clamp((residual-low)/(high-low),0.f,1.f);
    return 1-.84f*t*t*(3-2*t);
}

class MotionStrength {
    uint64_t last{};
    float value{};
    unsigned stable{};
    bool observed{};
    unsigned confident{};
public:
    bool active() const { return observed; }
    bool confirming() const { return observed && stable<50 && !value; }
    // Only smooth measurement uncertainty. Visibility and ownership are
    // applied separately as hard caps on this same observation.
    float limitChange(float cap,unsigned elapsed) const {
        if (!observed || !elapsed || elapsed>45 || cap<=0 || cap>=value) return cap;
        return cap+(value-cap)*(54.f/(54.f+elapsed));
    }
    // At a verified cut the new face can have a valid gain below one
    // because of scale or angle. The normal update still caps it.
    void startMeasured(uint64_t ms,float gain) {
        last=ms;
        value=gain;
        stable=50;
        observed=true;
        confident=0;
    }
    float update(MotionSample sample,float limit,bool canStart=true,bool skin=false) {
        if (!sample.follows(last)) *this={};
        if (!(limit>0) || (!canStart && stable<50)) {
            *this={};
            return 0;
        }
        unsigned elapsed=observed && !sample.skipped?unsigned(std::min<uint64_t>(40,sample.ms-last)):0;
        // A renderer switch changes clocks and invalidates the tracker.
        // Use a fresh, confident fit without fading from zero a second time.
        if (sample.handoff && !observed && !sample.skipped && canStart && limit>=.9f) {
            value=limit;
            stable=50;
        } else if (sample.paused) {
            if (!observed || sample.adjusted) {value=limit;stable=50;}
        } else if (skin) {
            if (!observed) value=.25f;
            value+=elapsed/120.f;
        } else {
            // An exact, single-frame detector result is available only
            // on the first decoded sample. Start lightly on strong fits.
            if(sample.measuredOpening && !observed && !sample.skipped && canStart && limit>=.9f){
                value=.16f;
                stable=50;
            }
            // Otherwise at a decoded segment boundary two uninterrupted,
            // high-confidence intervals may start a light ramp earlier.
            // Occlusion, non-rigid movement and uncertain fits still use
            // the normal recovery window. No previous geometry is involved.
            confident=sample.opening && elapsed && canStart && limit>=.9f ?
                std::min(2u,confident+1):0;
            if(confident>=2 && stable+elapsed<50)stable=50;
            unsigned confirmed=stable+elapsed;
            if (confirmed>50) value+=(confirmed-50)/125.f;
            stable=std::min(50u,confirmed);
        }
        last=sample.ms;
        observed=true;
        value=std::min(value,limit);
        return value;
    }
};
}
