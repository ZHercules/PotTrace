#pragma once
#include "BeautyFrame.h"
#include <optional>

namespace pottrace::beauty {
enum class Preset { Natural, Clear, Soft };

// Called serially on the control thread. Each bind uses a fresh graph epoch.
// Only the renderer can decide which frame is actually being presented.
class BeautyControls {
public:
    void bind(Target target, bool newMovie = true) {
        if (!target.instance || !target.epoch) return disconnect();
        if (target_.instance != target.instance) {
            enabled_ = carry_ = false;
        } else if (newMovie && !carry_) {
            enabled_ = false;
        }
        target_ = target;
        comparing_ = false;
        frame_ = 0;
        immediate_ = true;
    }
    void disconnect() {
        target_ = {};
        frame_ = 0;
        enabled_ = carry_ = comparing_ = false;
    }
    void carry(bool value) { carry_ = value && target_.instance; }
    void enable(bool value) {
        enabled_ = value && target_.instance;
        comparing_ = false;
        immediate_ = true;
    }
    void compare(bool value) {
        comparing_ = value && enabled_;
        immediate_ = true;
    }
    void select(Preset preset) {
        Settings tone{};
        switch (preset) {
        case Preset::Natural: tone = natural; break;
        case Preset::Clear: tone = {12,18,3}; break;
        case Preset::Soft: tone = {35,10,5}; break;
        }
        settings_.smooth = tone.smooth;
        settings_.brighten = tone.brighten;
        settings_.warmth = tone.warmth;
        immediate_ = true;
    }
    bool adjust(Settings candidate) {
        if (!candidate.valid()) return false;
        settings_ = candidate;
        return true;
    }
    Settings settings() const { return settings_; }

    // On playback reuse the last complete settings until the next update is
    // due. Bypass, original comparison and the end of a drag take priority.
    std::optional<Command> take(uint64_t frame, uint64_t nowUs, bool final = false) {
        if (!target_.instance || !frame || frame < frame_) return {};
        const Settings desired = enabled_ && !comparing_ ? settings_ : Settings{};
        const bool due = nowUs >= lastChangeUs_ && nowUs - lastChangeUs_ >= 16667;
        const bool update = immediate_ || final || (desired != sent_ && due);
        if (!update && frame == frame_) return {};
        if (update) {
            sent_ = desired;
            lastChangeUs_ = nowUs;
            immediate_ = false;
        }
        frame_ = frame;
        return Command{target_,frame,++revision_,sent_};
    }

private:
    static constexpr Settings natural{20,8,0};
    Settings settings_ = natural, sent_{};
    Target target_{};
    uint64_t frame_ = 0, revision_ = 0, lastChangeUs_ = 0;
    bool enabled_ = false, comparing_ = false, carry_ = false, immediate_ = false;
};
}
