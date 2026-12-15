#include "PersonSync.h"
#include "ModelWorker.h"
#include <chrono>
#include <fcntl.h>
#include <io.h>
#include <numeric>
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace pottrace::beauty;
namespace {
void check(bool ok,const char* reason) { if (!ok) throw std::runtime_error(reason); }
Observation sample(int track,float score) {
    Descriptor feature{};
    feature[0]=score;
    feature[1]=std::sqrt(1-score*score);
    return {track,feature};
}
}
int wmain(int argc,wchar_t** argv) try {
    PersonMemory sync;
    constexpr Target movie{12,1};
    PersonLabels labels;
    Descriptor third{};
    third[2]=1;
    labels.observe(movie,{sample(51,1),sample(20,0),Observation(7,third)});
    check(labels.letter(51)=='A' && labels.letter(20)=='B' && labels.letter(7)=='C',
          "letters must identify people, not track numbers");
    labels.observe(movie,{});
    check(!labels.letter(51),"letter survived an empty frame");
    labels.observe(movie,{Observation(8,third),sample(10,0),sample(91,1)});
    check(labels.letter(8)=='C' && labels.letter(10)=='B' && labels.letter(91)=='A',
          "letters changed after a cut or reorder");
    labels.observe(movie,{sample(11,.707f)});
    check(!labels.letter(11),"ambiguous person labeled");
    labels.observe(movie,{sample(4,1),sample(5,1)});
    check(!labels.letter(4) && !labels.letter(5),"duplicate label assigned to multiple faces");
    labels.observe({12,2},{Observation(9,third)});
    check(labels.letter(9)=='A',"letters crossed a movie boundary");
    labels.clear();
    check(!labels.letter(9),"label retained after disabling sync");
    labels.observe(movie,{sample(5,0)});
    check(labels.letter(5)=='A',"label index survived disabling sync");
    check(sync.resolve(movie,7,10,{sample(4,1)})==Unbound,"enrolled a bystander");
    check(sync.resolve(movie,7,11,{sample(4,0),sample(7,1)})==7,"failed to bind the selection");
    check(sync.resolve(movie,7,11,{})==Absent,"missing face retained");
    check(sync.resolve(movie,7,12,{sample(7,.2f)})==Absent,"same track, different face");
    check(sync.resolve(movie,7,13,{sample(9,.82f),sample(5,.79f)})==Absent,"ambiguous pair");
    check(sync.resolve(movie,7,14,{sample(9,.9f),sample(5,.2f)})==Confirming,"restored on first sight");
    check(sync.resolve(movie,7,14,{sample(9,.88f)})==Confirming,"restored before movie confirmation");
    check(sync.resolve(movie,7,15,{sample(9,.8f)})==9,"same person did not recover");
    check(sync.resolve(movie,7,15,{sample(9,.38f)})==Absent,"template drift");
    check(sync.resolve(movie,7,16,{sample(9,.81f)})==Confirming,"new confirmation required");
    check(sync.resolve(movie,7,17,{sample(10,.81f)})==Confirming,"mixed two tracks");
    check(sync.resolve({12,2},7,18,{sample(10,.92f)})==Unbound,"profile crossed a movie boundary");
    check(sync.resolve(movie,7,19,{sample(7,1)})==7,"new enrollment");
    sync.clear();
    check(sync.resolve(movie,7,20,{sample(9,1)})==Unbound,"clear did not erase profile");
    Descriptor zero{};
    check(sync.resolve(movie,7,20,{Observation(7,zero)})==Unbound,"zero descriptor accepted");
    std::cout<<"Person selection, reacquisition, uncertainty and session isolation passed\n";
    if (argc>1) {
        using namespace std::chrono_literals;
        _setmode(_fileno(stdin),_O_BINARY);
        PersonModel model(argv[1]);
        check(model.available(),"local SFace model unavailable");
        ModelWorker worker(argv[1],SkinMode::FaceOnly);
        std::vector<unsigned char> a(512*512*3),b(512*600*3);
        for(auto data:{&a,&b})
            check(bool(std::cin.read(reinterpret_cast<char*>(data->data()),data->size())),"missing portrait");
        Descriptor saved{};
        for (unsigned step=1;step<=3;++step) {
            FrameKey key{{22,step},step};
            AnalysisInput job{key,384,216,std::vector<unsigned char>(384*216*3),true,{},false,true};
            for(int y=0;y<216;++y) for(int x=0;x<384;++x) {
                int sx=step==1?x+32:step==2?x*4/5+32:(x-192)*2+256;
                int sy=step==1?y+12:step==2?y*4/5+30:y*2;
                if (sx<0 || sx>=512) continue;
                auto& source=step==3?b:a;
                std::copy_n(&source[3*(sy*512+sx)],3,&job.rgb[3*(y*384+x)]);
            }
            worker.reset();
            check(worker.submit(job),"portrait submission");
            auto map=worker.waitForResult(key,3s);
            check(map && map->pausedFaces.size()==1,"portrait detection failed");
            auto& f=map->pausedFaces[0];
            auto start=std::chrono::steady_clock::now();
            std::optional<Descriptor> feature;
            FaceSample sampleFace;
            check(PersonModel::prepare(f,384,216,job.rgb,sampleFace),"unusable portrait");
            for(int i=0;i<8;++i) feature=model.describe(sampleFace);
            check(feature.has_value(),"unusable face descriptor");
            auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/8;
            if (step==1) saved=*feature;
            auto similarity=std::inner_product(saved.begin(),saved.end(),feature->begin(),0.f);
            std::cout<<"Fixture "<<step<<" similarity="<<similarity<<" descriptor ms="<<elapsed<<std::endl;
            check(step<3 ? similarity>.58f : similarity<.49f,"same/different portrait mismatch");
        }
    }
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
