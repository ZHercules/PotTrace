#include "PersonSync.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <chrono>

namespace pottrace::beauty {
namespace {
float cosine(const Descriptor& a,const Descriptor& b) {
    return std::inner_product(a.begin(),a.end(),b.begin(),0.f);
}
bool valid(const Observation& face) {
    return face.track>0 && std::abs(cosine(face.feature,face.feature)-1.f)<.002f;
}
}

void PersonLabels::clear() {
    SecureZeroMemory(profiles.data(),sizeof(profiles));
    tracks={};
    count=0;
    movie={};
}
char PersonLabels::letter(int track) const {
    if (track>0) for (size_t i=0;i<count;++i)
        if (tracks[i]==track) return char('A'+i);
    return 0;
}
void PersonLabels::observe(Target current,const std::vector<Observation>& faces) {
    if (current!=movie) clear();
    movie=current;
    const auto prior=tracks;
    tracks={};
    if (!movie.instance || !movie.epoch || faces.size()>maxFaces) return;
    for (const auto& face:faces) {
        if (!valid(face)) continue;
        size_t index=0;
        float best=-2,second=-2;
        for (size_t i=0;i<count;++i) {
            float similarity=cosine(profiles[i],face.feature);
            if (similarity>best) {second=best;best=similarity;index=i;}
            else second=std::max(second,similarity);
        }
        if (best<.35f) {
            // Don't allocate another letter to an uncertain continuation.
            if (count==profiles.size() || std::find(prior.begin(),prior.end(),face.track)!=prior.end()) continue;
            index=count++;
            profiles[index]=face.feature;
        } else if (best<(prior[index]==face.track?.49f:.58f) || best-second<.12f) continue;
        // Two competing detections must not display the same letter.
        tracks[index]=tracks[index]?-1:face.track;
    }
}

void PersonMemory::clear() {
    SecureZeroMemory(reference.data(),sizeof(reference));
    movie={};
    owner=active=pending=0;
    pulse=0;
    bound=false;
}
int PersonMemory::resolve(Target current,int selected,uint64_t checkedAt,const std::vector<Observation>& faces) {
    if (current!=movie || owner!=selected) clear();
    if (!current.instance || !current.epoch || selected<=0 || !checkedAt) {
        clear();return Inactive;
    }
    movie=current;
    owner=selected;
    if (!bound) {
        // Only an explicit edit may enroll a face. Never replace the reference
        // with a best guess, even after several successful reacquisitions.
        for (const auto& f:faces) if (f.track==selected && valid(f)) {
            reference=f.feature;
            bound=true;
            active=selected;
            break;
        }
        if (!bound) return Unbound;
    }
    float best=-1,runner=-1;
    int id=0;
    for (const auto& f:faces) {
        if (!valid(f)) continue;
        float similarity=cosine(reference,f.feature);
        if (similarity>best) {runner=best;best=similarity;id=f.track;}
        else runner=std::max(runner,similarity);
    }
    // Conservative cosine thresholds for small video thumbnails. A weaker
    // continuation threshold is only allowed on an unbroken verified track.
    if (!id || best<(id==active?.49f:.58f) || best-runner<.12f) {
        active=pending=0;return Absent;
    }
    if (id==active) return id;
    active=0;
    if (pending!=id) {
        pending=id;pulse=checkedAt;
        return Confirming;
    }
    // A second observation AND another successful player/session check.
    if (checkedAt<=pulse) return Confirming;
    pending=0;
    return active=id;
}

void PersonSession::clear() {
    memory.clear();
    labels.clear();
    selectedLetter=0;
    owner=0; movie={}; state=Inactive; visible.clear();
    // Invalidate in-flight work without waiting inside the video callback.
    obsolete=true;
    if (job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready) job={};
}

int PersonSession::update(Target current,int selected,uint64_t checkedAt,const std::vector<Face>& faces,
                          unsigned w,unsigned h,const std::vector<unsigned char>& rgb) try {
    if (current!=movie) {clear();movie=current;}
    if (selected!=owner) {
        // Clearing a brush releases the binding but keeps the film's legend.
        memory.clear();
        selectedLetter=0;
        owner=selected;
        state=Inactive;
        started=0;
        obsolete=true;
    }
    std::vector<int> ids;
    if (faces.size()<=maxFaces) for (const auto& face:faces)
        if (face.track>0 && face.usable(w,h)) ids.push_back(face.track);
    std::sort(ids.begin(),ids.end());
    if (visible!=ids) {
        visible=ids;
        labels.observe(current,{});
        obsolete=true;
        state=memory.resolve(current,selected,checkedAt,{});
        started=0;
    }
    const auto now=GetTickCount64();
    bool completed=false;
    if (job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        auto samples=job.get();
        if (!obsolete && now-started<600) {
            labels.observe(current,samples);
            // A small or obscured bystander must not erase other letters.
            // Keep the all-faces check for applying the actual strokes.
            state=samples.size()==visible.size()?memory.resolve(current,selected,checkedAt,samples)
                                                :memory.resolve(current,selected,checkedAt,{});
            if (state>0 && !selectedLetter) selectedLetter=labels.letter(state);
            completed=true;
        } else started=0;
    }
    if (visible.empty()) return selected?Absent:Inactive;
    if (job.valid() && obsolete) return Confirming;
    if (!job.valid() && !model.available()) return ModelUnavailable;
    // At most one aligned batch, with no queued images. Track continuity is
    // still checked on every frame. Never reuse a result for another set.
    if (!job.valid() && (!started || state==Confirming || (!completed && now-started>=120))) {
        std::vector<FaceSample> samples;
        samples.reserve(visible.size());
        std::vector<int> prepared;
        for (int id:visible) {
            auto f=std::find_if(faces.begin(),faces.end(),[&](const Face& a){return a.track==id;});
            if (PersonModel::prepare(*f,w,h,rgb,samples.emplace_back())) prepared.push_back(id);
            else samples.pop_back();
        }
        if (prepared.empty()) {
            labels.observe(current,{});
            return state=memory.resolve(current,selected,checkedAt,{});
        }
        if (!started) state=Confirming;
        started=now;
        obsolete=false;
        job=std::async(std::launch::async,[this,ids=std::move(prepared),batch=std::move(samples)]() mutable {
            std::vector<Observation> result;
            for (size_t i=0;i<ids.size();++i) {
                auto descriptor=model.describe(batch[i]);
                if (!descriptor) {result.clear();break;}
                result.push_back({ids[i],*descriptor});
                SecureZeroMemory(descriptor->data(),sizeof(Descriptor));
            }
            return result;
        });
    }
    return state;
} catch (const std::exception&) {
    clear();
    return ModelUnavailable;
}
}
