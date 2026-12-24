#pragma once
#include "FaceRegions.h"
#include <filesystem>
#include <memory>
#include <future>

namespace pottrace::beauty {
using Descriptor=std::array<float,128>;
struct Observation {
    int track;
    Descriptor feature;
    Observation(int id,const Descriptor& vector):track(id),feature(vector) {}
    ~Observation() {SecureZeroMemory(feature.data(),sizeof(feature));}
};
// Positive values identify a verified physical track. The UI keeps its
// original logical selection even when the tracker has allocated a new ID.
enum PersonState : int { Inactive=0, Absent=-1, ModelUnavailable=-2, Unbound=-3, Confirming=-4 };

// Presentation only. A letter is never a credential for applying edits.
// Keep immutable references in place and wipe them at the movie boundary.
class PersonLabels {
    std::array<Descriptor,26> profiles{};
    std::array<int,26> tracks{};
    size_t count=0;
    Target movie{};
public:
    ~PersonLabels() {clear();}
    void clear();
    void observe(Target current,const std::vector<Observation>& faces);
    char letter(int track) const;
};

class PersonMemory {
    Descriptor reference{};
    Target movie{};
    int owner=0,active=0,pending=0;
    uint64_t pulse=0;
    bool bound=false;
public:
    void clear();
    bool enrolled() const {return bound;}
    ~PersonMemory() {clear();}
    int resolve(Target current,int selected,uint64_t checkedAt,const std::vector<Observation>& faces);
};
struct FaceSample {
    std::vector<float> input;
    ~FaceSample(){SecureZeroMemory(input.data(),sizeof(float)*input.size());}
};

class PersonModel {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    explicit PersonModel(const std::filesystem::path& folder);
    ~PersonModel();
    bool available() const {return bool(impl);}
    static bool prepare(const Face& face,unsigned w,unsigned h,
                        const std::vector<unsigned char>& rgb,FaceSample& sample);
    std::optional<Descriptor> describe(FaceSample& sample);
};

class PersonSession {
    PersonModel model;
    PersonMemory memory;
    PersonLabels labels;
    char selectedLetter=0;
    std::future<std::vector<Observation>> job;
    std::vector<int> visible;
    Target movie{};
    int owner=0,state=Inactive;
    uint64_t started=0;
    bool obsolete=false;
    // Async descriptors may complete while a render is cancelled. Keep
    // only the confirmed identity state and never promote that batch.
    struct Snapshot {
        PersonMemory memory;
        PersonLabels labels;
        char selected;
        std::vector<int> visible;
        Target movie;
        int owner,state;
    };
    std::optional<Snapshot> checkpoint;
public:
    void stage() {
        checkpoint.emplace(Snapshot{memory,labels,selectedLetter,visible,movie,owner,state});
    }
    void settle(bool confirmed) {
        if (!checkpoint) return;
        if (!confirmed) {
            memory=checkpoint->memory;
            labels=checkpoint->labels;
            selectedLetter=checkpoint->selected;
            visible=std::move(checkpoint->visible);
            movie=checkpoint->movie;
            owner=checkpoint->owner;
            state=checkpoint->state;
            obsolete=true;
            started=0;
        }
        checkpoint.reset();
    }
    explicit PersonSession(const std::filesystem::path& folder):model(folder) {}
    void clear();
    bool enrolled() const {return memory.enrolled();}
    char targetLetter() const {return selectedLetter;}
    char letter(int track) const {
        if (state>0 && track==state && selectedLetter) return selectedLetter;
        auto value=labels.letter(track);
        return value==selectedLetter?0:value;
    }
    int update(Target current,int selected,uint64_t checkedAt,const std::vector<Face>& faces,
               unsigned w,unsigned h,const std::vector<unsigned char>& rgb);
};
}
