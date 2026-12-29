#pragma once
#include "PoseInterval.h"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace pottrace::beauty {
// Ownership never crosses back into the player's thumbnail. A slow pose
// can only make the next submission fail, not overwrite a newer frame.
class PoseWorker {
    PoseModel& model;
    std::mutex gate;
    std::condition_variable changed;
    std::vector<unsigned char> input;
    unsigned width{},height{};
    bool running{},closing{};
    uint64_t anchorMs{};
    std::unique_ptr<PoseInterval> proposals;
    std::optional<Pose> output;
    std::thread worker;
    void run() {
        std::unique_lock lock(gate);
        for (;;) {
            changed.wait(lock,[&]{return closing || running;});
            if (closing) return;
            lock.unlock();
            std::optional<Pose> current;
            std::unique_ptr<PoseInterval> proof;
            try {
                current=model.detect(width,height,input.data());
                if (anchorMs) {
                    proof=std::make_unique<PoseInterval>();
                    proof->remember(width,height,input.data(),*current,anchorMs);
                }
            } catch (const std::exception&) { current.emplace(); proof.reset(); }
            SecureZeroMemory(input.data(),input.size());
            lock.lock();
            running=false;
            output=std::move(current);
            proposals=std::move(proof);
            changed.notify_all();
        }
    }
public:
    explicit PoseWorker(PoseModel& pose):model(pose),worker([this]{run();}) {}
    ~PoseWorker() {
        { std::lock_guard lock(gate); closing=true; }
        changed.notify_all();
        worker.join();
        SecureZeroMemory(input.data(),input.size());
    }
    bool submit(unsigned w,unsigned h,const unsigned char* rgb,uint64_t stamp=0,
                std::chrono::milliseconds retire={}) {
        std::unique_lock lock(gate);
        // A renderer switch can leave one old inference in flight.
        // Retire it before starting the new frame, without using its pose.
        if (running && (!retire.count() || !changed.wait_for(lock,retire,[&]{return !running;}))) return false;
        input.assign(rgb,rgb+3*w*h);
        width=w; height=h; anchorMs=stamp;
        proposals.reset();
        output.reset();
        running=true;
        changed.notify_one();
        return true;
    }
    bool poll(std::unique_ptr<PoseInterval>& result,std::chrono::milliseconds budget={}) {
        std::unique_lock lock(gate);
        if(running && anchorMs && budget.count()>0)
            changed.wait_for(lock,budget,[&]{return !running;});
        if (running || !anchorMs) return false;
        result=std::move(proposals);
        output.reset(); anchorMs=0;
        return true;
    }
    std::optional<Pose> take(std::chrono::steady_clock::time_point deadline) {
        std::unique_lock lock(gate);
        if (!changed.wait_until(lock,deadline,[&]{return !running;})) return {};
        return std::exchange(output,{});
    }
};
}
