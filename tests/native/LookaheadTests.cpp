#include "Lookahead.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <fcntl.h>
#include <io.h>
#include <stdexcept>
#include <vector>

namespace la=pottrace::beauty::lookahead;
namespace {
void expect(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// An identifying strip moves independently of a textured, initially static
// subject. The frame number is never supplied to the matcher.
la::Frame sample(int number,int jaw=0,int legs=0,int translation=0) {
    la::Frame f{};
    f.epoch=7;
    f.mediaUs=1000000+number*33333;
    for (int y=0;y<72;++y) for (int x=0;x<128;++x) {
        int u=x;
        if (x<26) u+=number;
        if (x>=30 && x<98) {
            u-=translation;
            if (y>=27 && y<=36) u-=jaw;
            if (y>=55) u-=legs;
        }
        const unsigned hash=(unsigned(u+53)*197+unsigned(y)*83+unsigned((u+53)*y)*33);
        f.luma[y*128+x]=static_cast<unsigned char>(49+(hash^(hash>>4))%138);
    }
    return f;
}

la::Regions subject() {
    return {{53,15},{75,15},{64,23},{50,30},{78,30},
        {46,40},{82,40},{52,49},{76,49},{52,58},{76,58},{52,64},{76,64}};
}
using Frames=std::vector<la::Frame>;
Frames scene() {
    Frames frames;
    for (int i=-1;i<7;++i) frames.push_back(sample(i));
    return frames;
}
la::Result show(la::Matcher& matcher,const Frames& frames,int index,la::Clock clock={},la::Regions roi=subject()) {
    const auto shown=sample(index);
    if (!clock.epoch) clock={7,shown.mediaUs+7000,1.};
    std::array<unsigned char,128*72*3> rgb{};
    for (size_t i=0;i<shown.luma.size();++i)
        rgb[i*3]=rgb[i*3+1]=rgb[i*3+2]=shown.luma[i];
    return matcher.check(clock,128,72,rgb.data(),roi,frames);
}
la::Result warm(const Frames& frames,double rate=1.,la::Regions roi=subject()) {
    la::Matcher matcher;
    la::Result r{};
    for (int i=0;i<3;++i) {
        r=show(matcher,frames,i,{7,1007000+33333*i,rate},roi);
        if (i<2) expect(!r.matched,"used future frames before three unique matches");
    }
    return r;
}

void alignment() {
    auto frames=scene();
    expect(warm(frames).matched,"unique time and content lock never acquired");
    std::swap(frames[3],frames[4]);
    expect(!warm(frames).matched,"unordered PTS accepted");
    frames=scene();
    frames[4].luma=frames[3].luma;
    expect(!warm(frames).matched,"clock used to resolve a repeated frame");
    frames=scene();
    frames[3].luma=sample(15).luma;
    expect(!warm(frames).matched,"nearest timestamp accepted despite content mismatch");
    frames=scene();
    frames[3].epoch++;
    expect(!warm(frames).matched,"stale candidate contributed");
    frames=scene();
    la::Matcher matcher;
    show(matcher,frames,0);
    show(matcher,frames,1);
    expect(!show(matcher,frames,2,{7,1100000,1.}).matched,"unstable clock offset accepted");
    expect(!show(matcher,frames,2,{8,1066666,1.}).matched,"new grant inherited old matches");
    expect(!warm(frames,0.).matched,"paused frame accepted");
    expect(!warm(frames,-1.).matched,"backward frame accepted");
    expect(!warm(frames,NAN).matched,"invalid speed accepted");
    la::Matcher repeated;
    show(repeated,frames,0);
    show(repeated,frames,0,{7,1023666,1.});
    show(repeated,frames,1);
    show(repeated,frames,1,{7,1056999,1.});
    expect(show(repeated,frames,2).matched,"duplicate Present prevented a 30 fps video locking at 60 Hz");
    la::Matcher reordered;
    for (int i=0;i<3;++i) {
        auto result=show(reordered,frames,i,{7,916667+33333*i,1});
        expect(result.matched==(i==2),"stable two-frame 24 fps timestamp offset was not handled");
    }
    frames.assign(8,sample(1));
    for (size_t i=0;i<frames.size();++i) frames[i].mediaUs=966667+33333*i;
    expect(!warm(frames).matched,"static clip aligned by time alone");
}

void trends() {
    {
        // A wide obstruction advances in two steps. It has not yet
        // covered either landmark in the first observation.
        auto roi=subject();
        roi.leftEye={58,15};roi.rightEye={70,15};
        roi.leftJaw={59,30};roi.rightJaw={69,30};
        roi.leftShoulder={58,40};roi.rightShoulder={70,40};
        roi.leftHip={60,49};roi.rightHip={68,49};
        Frames next{sample(0),sample(0),sample(0)};
        auto trend=[&] {return la::decodedTrend(next,roi,128,72);};
        for(int i=0;i<3;++i) {
            next[i].mediaUs+=i*33333;
            for(int y=0;y<72;++y)std::fill_n(next[i].luma.data()+y*128,48+i*8,uint8_t(32));
        }
        auto approaching=trend();
        expect(approaching.jaw>0 && approaching.waist>0 && approaching.legs>0,
               "approaching occluder did not limit exposed contours");
        auto slower=next;
        for(int i=0;i<3;++i) {
            slower[i].luma=sample(0).luma;
            for(int y=0;y<72;++y)std::fill_n(slower[i].luma.data()+y*128,52+i*4,uint8_t(32));
        }
        expect(la::decodedTrend(slower,roi,128,72).jaw<approaching.jaw,
               "cover moving twice as fast gave no earlier warning");
        next[2].luma=next[1].luma;
        expect(!trend().jaw && !trend().waist,"static edge predicted continued movement");
        for(int i=0;i<3;++i) {
            next[i]=sample(0,0,0,-i);
            next[i].mediaUs+=i*33333;
        }
        expect(!trend().waist && !trend().legs,"single rigid translation limited the body");
        const auto last=next[2];
        for(int i=1;i<3;++i) {
            auto opposite=sample(0,0,0,i);
            for(int y=22;y<59;++y)for(int x=80;x<98;++x)
                next[i].luma[y*128+x]=opposite.luma[y*128+x];
        }
        const auto crossing=trend();
        expect(crossing.waist>0 && crossing.legs>0 && !crossing.jaw && !crossing.eyes,
               "two opposing groups did not independently protect body geometry");
        const auto moving=next[1];
        next[2].luma=moving.luma;
        expect(!trend().waist,"a held frame repeated a single opposing movement");
        next[2].luma=next[0].luma;
        expect(trend().matched && !trend().waist,"return to original predicted advancing motion");
        next[1].luma=next[0].luma;
        next[2]=last;
        expect(trend().matched && !trend().legs,"repeated anchor predicted a sustained leg movement");
        next[1]=moving;
        expect(!trend().waist,"isolated conflicting frame weakened the body");
    }
    {
        Frames covered{sample(0),sample(1),sample(2)};
        auto obscure=[&](int frame,int x,int y) {
            for(int j=-4;j<=4;++j)for(int i=-4;i<=4;++i)
                covered[frame].luma[(y+j)*la::columns+x+i]=50;
        };
        auto forecast=[&]{return la::decodedTrend(covered,subject(),128,72);};
        obscure(1,50,30);
        expect(!forecast().jaw,"one uncertain frame predicted sustained occlusion");
        obscure(2,50,30);
        auto f=forecast();
        expect(f.jaw>0 && f.jaw<1 && !f.eyes && !f.waist && !f.legs,
               "persistent cheek loss with visible eyes should soften only the jaw");
        for(int i:{1,2})obscure(i,52,49);
        expect(forecast().waist>0 && !forecast().eyes,"waist occlusion missed or crossed regions");
        covered[2].epoch++;
        expect(!forecast().matched,"occlusion crossed a seek");
        covered[2].epoch--;
        for(int i:{1,2})covered[i].luma.fill(50);
        expect(!forecast().jaw && !forecast().waist,"cut or missing reference acted like a local cover");
    }
    Frames ahead;
    for(int i=0;i<=18;++i){
        auto f=sample(0,i<14?0:i<17?2:3);
        f.mediaUs+=i*8333;
        ahead.push_back(f);
    }
    const auto end=la::decodedTrend(ahead,subject(),128,72);
    expect(end.matched && end.jaw>0,"missed sustained motion near 150 ms at 120 fps");
    for(auto& x:ahead[13].luma)x=255-x;
    expect(!la::decodedTrend(ahead,subject(),128,72).jaw,"cut within high cadence samples");
    auto frames=scene();
    frames[4]=sample(3,2);
    expect(!warm(frames).jaw,"one outlier reduced strength");
    frames[5]=sample(4,3);
    auto r=warm(frames);
    expect(r.matched && r.jaw>0 && r.jaw<=1,"sustained local jaw motion ignored");
    expect(!r.eyes && !r.waist && !r.legs,"jaw motion affected unrelated regions");
    expect(!warm(frames,.5).jaw,"exceeded playback-time horizon");
    expect(!warm(frames,1.,{}).jaw,"motion applied without a verified target");
    frames=scene();
    frames[4]=sample(3,0,2);
    frames[5]=sample(4,0,3);
    r=warm(frames);
    expect(r.legs>0 && !r.waist && !r.jaw,"independent leg protection failed");
    frames=scene();
    frames[4]=sample(3,0,0,2);
    frames[5]=sample(4,0,0,3);
    r=warm(frames);
    expect(r.matched && !r.jaw && !r.eyes && !r.waist && !r.legs,"rigid translation reduced strength");
    frames[4]=sample(3,2);
    frames[5]=sample(4,3);
    for (size_t i=4;i<frames.size();++i) for (auto& p:frames[i].luma) p=255-p;
    expect(!warm(frames).jaw,"an event across a hard cut influenced the prior shot");
    frames=scene();
    frames[4]=sample(3,0,2);
    frames[5]=sample(4,0,3);
    auto partial=subject();
    partial.nose={};
    expect(warm(frames,1.,partial).legs>0,"missing face anchor suppressed independent body protection");
}

#ifdef POTTRACE_LOOKAHEAD_TEST
// Opt-in, isolated matcher comparison. Every requested future sample is
// already decoded. The production queue, scheduler and renderer are absent.
enum class Motion { Turn, Pan, Cut, Covered };
constexpr std::array horizons{100,150,200,300,500};
int travel(int relative,int fps) {
    // Rigid rightward pan at six luma cells per second. The final measured
    // step is rightward just before the jaw reverses at relative frame 0.
    return int(std::floor((relative+1)*6./fps));
}
struct Trial {
    Frames frames;
    int event;
    Trial(int fps,Motion motion):event(4+fps/2) {
        // Two preceding candidates and two warmup presentations leave
        // exactly half a second of scored frames before the known event.
        frames.reserve(event+fps/2);
        for (int i=0;i<event+fps/2;++i) {
            const int relative=i-event;
            const int turn=relative<0 || motion==Motion::Pan ? 0 : relative==0 ? -2 : -3;
            auto f=sample(i,turn,0,travel(relative,fps));
            f.mediaUs=1000000+int64_t(i)*1000000/fps;
            if (relative>=0 && motion==Motion::Cut)
                for (auto& p:f.luma) p=255-p;
            if (relative>=0 && motion==Motion::Covered)
                for (int y=26;y<=36;++y) std::fill_n(f.luma.begin()+y*128+30,68,uint8_t{115});
            frames.push_back(f);
        }
    }
};
struct Outcome {
    int64_t leadUs{};
    int active{},pan{},cut{},covered{},other{};
    bool operator==(const Outcome&) const = default;
};

Outcome measure(const std::array<Trial,4>& trials,int fps,int ms,std::vector<double>& costs) {
    Outcome outcome{};
    int* counts[]={&outcome.active,&outcome.pan,&outcome.cut,&outcome.covered};
    std::vector<unsigned char> rgb(384*216*3);
    for (size_t k=0;k<trials.size();++k) {
        const auto& [frames,event]=trials[k];
        la::Matcher matcher;
        for (int i=2;i<event;++i) {
            // Render the pre-event pan separately, with one level of luma
            // rounding error and a fixed player clock offset of seven ms.
            auto current=sample(i,0,0,travel(i-event,fps));
            current.mediaUs=1000000+int64_t(i)*1000000/fps;
            for (int y=0;y<216;++y) for (int x=0;x<384;++x) {
                int value=current.luma[(y/3)*128+x/3]+(y/3+x/3+i)%3-1;
                std::fill_n(rgb.data()+3*(y*384+x),3,static_cast<unsigned char>(value));
            }
            // Supply the previous frame's landmarks in thumbnail pixels.
            auto r=subject();
            const auto shift=float(travel(i-1-event,fps));
            for (auto p:{&r.leftEye,&r.rightEye,&r.nose,&r.leftJaw,&r.rightJaw,
                    &r.leftShoulder,&r.rightShoulder,&r.leftHip,&r.rightHip,
                    &r.leftKnee,&r.rightKnee,&r.leftAnkle,&r.rightAnkle})
                *p={(p->x+shift)*3,p->y*3};
            auto queue=std::span<const la::Frame>(frames).subspan(i-2,3+ms*fps/1000);
            const auto start=std::chrono::steady_clock::now();
            const auto result=matcher.check({7,current.mediaUs+7000,1},384,216,rgb.data(),r,queue,ms);
            const auto elapsed=std::chrono::steady_clock::now()-start;
            if (i<4) {
                expect(!result.matched,"horizon experiment skipped alignment warmup");
                continue;
            }
            expect(result.matched && result.sampleUs==current.mediaUs,"horizon experiment lost frame alignment");
            costs.push_back(std::chrono::duration<double,std::micro>(elapsed).count());
            if (result.eyes || result.waist || result.legs) ++outcome.other;
            if (result.jaw>0) {
                ++*counts[k];
                if (!k && !outcome.leadUs) outcome.leadUs=frames[event].mediaUs-current.mediaUs;
            }
        }
    }
    return outcome;
}
void compareHorizons() {
    std::puts("fps  ms  future  lead_ms  jaw_on  scored_each  false_pan  false_cut  false_covered  other  p50_us  p95_us");
    for (int fps:{24,30,60}) {
        const std::array<Trial,4> trials{{{fps,Motion::Turn},{fps,Motion::Pan},
                                         {fps,Motion::Cut},{fps,Motion::Covered}}};
        std::array<Outcome,horizons.size()> outcomes{};
        std::array<std::vector<double>,horizons.size()> times;
        // Warm each path once, then rotate test order to distribute drift.
        for (size_t pass=0;pass<=2*horizons.size();++pass) for (size_t j=0;j<horizons.size();++j) {
            auto k=(pass+j)%horizons.size();
            auto result=measure(trials,fps,horizons[k],times[k]);
            if (!pass) {outcomes[k]=result;times[k].clear();}
            else expect(result==outcomes[k],"non-deterministic motion activation");
        }
        for (size_t k=0;k<horizons.size();++k) {
            const auto& o=outcomes[k];
            auto& t=times[k];
            std::sort(t.begin(),t.end());
            const int future=horizons[k]*fps/1000;
            std::printf("%3d %3d %7d %8.2f %7d %12d %10d %10d %14d %6d %7.1f %7.1f\n",
                fps,horizons[k],future,double(o.leadUs)/1000.,o.active,fps/2,o.pan,o.cut,o.covered,o.other,
                t[t.size()/2],t[(95*t.size()+99)/100-1]);
            // The first movement and the corroborating sample must both
            // fit. Allow one microsecond for rounding the two frame PTS.
            expect(o.active==future-1 && std::abs(o.leadUs-(future-1)*1000000/fps)<=1,
                "missing or out-of-window warning");
            expect(!o.pan && !o.cut && !o.covered && !o.other,"unexpected warning in a control region");
        }
    }
}
#endif

struct File {
    HANDLE handle;
    explicit File(const wchar_t* path):handle(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)) {}
    ~File() {if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle);}
};
void broker(const wchar_t* exe) {
    File input(exe);
    expect(input.handle!=INVALID_HANDLE_VALUE,"cannot open test binary");
    la::Broker stream;
    const la::Clock clock{3,1200000,1};
    expect(!stream.start(INVALID_HANDLE_VALUE,exe,clock),"invalid file accepted");
    expect(!stream.start(input.handle,exe,{}),"invalid grant accepted");
    expect(stream.start(input.handle,exe,clock),"private decoder launch failed");
    la::Broker other;
    expect(!other.start(input.handle,exe,clock),"two sessions acquired the decoder budget");
    expect(!stream.pump(clock,[]{return false;}),"revoked grant retained");
    expect(!stream.stats().bytes,"read before authorization");
    stream.stop();
    expect(other.start(input.handle,exe,clock),"decoder budget not released");
    expect(!other.pump({4,1200000,1},[]{return true;}),"changed grant accepted");
    expect(!other.stats().bytes,"stale epoch allowed a read");
    other.stop();
    expect(stream.start(input.handle,exe,clock),"failed to start drift test");
    expect(stream.pump({3,1180000,1},[]{return true;}),"minor clock correction tore down the stream");
    expect(!stream.pump({3,1100000,1},[]{return true;}),"backward discontinuity preserved a stream");
    expect(la::decodeWorker(L"bad")==2,"malformed handle accepted");
}

// Optional, explicit local fixture. No player process is involved.
void fixture(const wchar_t* exe,const wchar_t* path,unsigned fps=0) {
    File input(path);
    la::Broker stream;
    la::Clock clock{5,0,1};
    unsigned matched=0,shown=0,wrong=0;
    std::vector<unsigned char> rgb(384*216*3);
    if (fps) _setmode(_fileno(stdin),_O_BINARY);
    expect(stream.start(input.handle,exe,clock),"fixture launch failed");
    using namespace std::chrono;
    auto start=steady_clock::now();
    auto playback=start;
    while (steady_clock::now()-start<seconds(12) && clock.mediaUs<6500000) {
        if (!stream.stats().frames) playback=steady_clock::now();
        clock.mediaUs=duration_cast<microseconds>(steady_clock::now()-playback).count();
        if (!stream.pump(clock,[]{return true;})) break;
        if (fps && stream.stats().frames && clock.mediaUs>=int64_t(shown)*1000000/fps) {
            expect(std::fread(rgb.data(),1,rgb.size(),stdin)==rgb.size(),"missing independent RGB fixture frame");
            auto result=stream.check({5,int64_t(shown)*1000000/fps,1},384,216,rgb.data(),{});
            if (result.matched) {
                ++matched;
                // FFmpeg -bf 3 creates two reorder intervals at the head
                // of these fixtures. Allow only sub-millisecond rounding.
                const auto expected=int64_t(shown+2)*1000000/fps;
                if (std::abs(expected-result.sampleUs)>1000) ++wrong;
            }
            ++shown;
        }
        Sleep(2);
    }
    auto stats=stream.stats();
    if (fps) while (std::fread(rgb.data(),1,rgb.size(),stdin)==rgb.size()) {}
    std::printf("Read %llu bytes, received %u frames, worker status %lu, peak private %zu KiB, CPU %u per mille\n",
        stats.bytes,stats.frames,stats.status,stats.peakPrivate/1024,stats.cpuPermille);
    if (fps) {
        std::printf("Matched %u of %u shown frames, %u incorrect\n",matched,shown,wrong);
        expect(matched>5,"independently rendered video never aligned");
        expect(!wrong,"adopted a different frame");
    }
    expect(stats.bytes && stats.frames>=24 && (stats.frames>=154 ||
        (stats.reduced && stats.pressureStopped)),"decoder stopped outside the resource guard");
    expect(!stream.pump(clock,[]{return false;}),"in-flight stream survived revocation");
    stream.stop();
}
}
int wmain(int argc,wchar_t** argv) {
    if (argc==3 && wcscmp(argv[1],L"--decode")==0) return la::decodeWorker(argv[2]);
    try {
#ifdef POTTRACE_LOOKAHEAD_TEST
        if (argc==2 && wcscmp(argv[1],L"--horizon")==0) {compareHorizons();return 0;}
#endif
        expect(!GetModuleHandleW(L"mfplat.dll") && !GetModuleHandleW(L"mfreadwrite.dll"),
            "Media Foundation eagerly loaded before decoding was requested");
        alignment();
        trends();
        wchar_t exe[MAX_PATH]{};
        expect(GetModuleFileNameW(nullptr,exe,MAX_PATH)>0,"unknown test executable");
        broker(exe);
        if (argc==2 || argc==3) fixture(exe,argv[1],argc==3?unsigned(wcstoul(argv[2],nullptr,10)):0);
        std::puts("Lookahead tests passed");
        return 0;
    } catch (const std::exception& e) {
        std::puts(e.what());
        return 1;
    }
}
