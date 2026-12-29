#include "AnalysisCache.h"
#include "NextFit.h"
#include "MotionEnvelope.h"
#include "LiveContour.h"
#include <cstdio>
using namespace pottrace::beauty;
using namespace pottrace::beauty::preview;
#define CHECK(test) do { if(!(test)) { std::fprintf(stderr,"%d: %s\n",__LINE__,#test);return 1;} } while(false)

int main() {
    {
        // Two equal contours move in opposite directions. Only the
        // displacement may carry across a missed fit, never skin or eyes.
        MotionEnvelope envelope;
        constexpr int w=96,h=48;
        std::vector<unsigned char> rgb(3*w*h);
        auto frame=[&](unsigned n,float amount,int pan=0,bool cover=false,bool bridge=true) {
            FaceRegions m{{{7,1},n},w,h,std::vector<RegionPixel>(w*h)};
            for(int y=0;y<h;++y)for(int x=0;x<w;++x){
                const int local=x<w/2?x-pan:x+pan;
                int value=70+((local*53+y*37+local*y*11)&63);
                if(cover && x<w/2)value=18;
                std::fill_n(rgb.data()+3*(y*w+x),3,static_cast<uint8_t>(value));
                if(std::abs(local%48-24)<4 && std::abs(y-24)<7 && amount)
                    m.pixels[y*w+x]={.8f,1.f,amount,0};
            }
            envelope.apply(m,rgb.data(),1000+17*n,true,bridge);
            return m;
        };
        // A momentary weak fit on a matching edge should not notch the cheek.
        frame(101,.012f);
        auto dip=frame(102,.003f);
        CHECK(dip.at(24,24).dx>.0105f && dip.at(24,24).dx<.012f);
        CHECK(frame(103,-.003f).at(24,24).dx<0);
        envelope.clear();
        frame(1,.006f);
        auto pulse=frame(2,.012f);
        CHECK(pulse.at(24,24).dx>.006f && pulse.at(24,24).dx<.011f);
        auto gap=frame(3,0,3);
        CHECK(gap.at(27,24).dx>.004f && gap.at(69,24).dx>.004f && !gap.at(21,24).dx);
        CHECK(!gap.at(27,24).skin && gap.at(27,24).kind==1);
        auto cover=frame(4,0,3,true);
        CHECK(!cover.at(27,24).dx && cover.at(69,24).dx>0 && cover.at(69,24).dx<gap.at(69,24).dx);
        for(unsigned n=5;n<=9;++n)frame(n,0,3);
        CHECK(frame(10,0,3).at(69,24).dx>0);
        for(unsigned n=11;n<=32;++n)frame(n,0,3);
        CHECK(!frame(33,0,3).at(69,24).dx);
        envelope.clear();
        frame(11,.01f);
        CHECK(!frame(12,0,0,false,false).at(24,24).dx);
        frame(13,.01f);
        CHECK(!frame(15,0).at(24,24).dx);
        frame(16,.01f);
        envelope.clear();
        CHECK(!frame(17,0).at(24,24).dx);
    }
    {
        // Rounding a one-column ridge after block registration must not
        // spill into a hole or progressively erode the previous fit.
        constexpr unsigned w=48,h=48;
        MotionEnvelope envelope;
        std::vector<unsigned char> rgb(w*h*3,128);
        float first=0;
        for (unsigned n=1;n<=10;++n) {
            FaceRegions m{{{7,1},n},w,h,std::vector<RegionPixel>(w*h)};
            for(unsigned y=8;y<40;++y)for(unsigned x=9;x<38;++x)
                m.pixels[y*w+x]={.7f,0,(x==24?.8f:.4f)/w,0};
            m.pixels[15*w+13]={};
            envelope.apply(m,rgb.data(),1000+17*n,false,false,true);
            auto peak=m.at(24,24).dx*w;
            CHECK(peak>.45f && peak<=.61f);
            CHECK(!m.at(13,15).dx && !m.at(8,24).dx && m.at(24,24).skin==.7f);
            CHECK((m.at(12,15).dx+m.at(14,15).dx)*w<.48f);
            if(n==1) first=peak;
            else CHECK(std::abs(first-peak)<.001f);
        }
    }
    {
        // A timeout can use only verified geometry of this presentation.
        constexpr unsigned w=96,h=48;
        std::vector<unsigned char> rgb(3*w*h),cut(3*w*h,160);
        std::vector<uint32_t> field(w*h,0x80008080u);
        for(unsigned i=0;i<w*h;++i) {
            std::fill_n(rgb.data()+3*i,3,static_cast<unsigned char>(75+((53*i+i*i*13)&63)));
            if(i%w>24 && i%w<64 && i/w>12 && i/w<36)field[i]=pack({.7f,1,.005f,0});
        }
        LiveContour guard;
        auto observe=[&]{
            guard.capture({{3,8},1},100,w,h,rgb.data());
            guard.confirm(field.data());
        };
        observe();
        guard.capture({{3,8},2},117,w,h,rgb.data());
        auto checked=guard.recover();
        CHECK(checked && (checked[20*w+40]&255)>128 && !(checked[20*w+40]&0xff0000));
        guard.capture({{3,8},3},134,w,h,rgb.data());
        CHECK(!guard.recover()); // no chaining guesses
        for(auto id:{FrameKey{{3,9},2},FrameKey{{4,8},2},FrameKey{{3,8},4}}) {
            observe();guard.capture(id,117,w,h,rgb.data());CHECK(!guard.recover());
        }
        observe();guard.capture({{3,8},2},151,w,h,rgb.data());CHECK(!guard.recover());
        observe();guard.capture({{3,8},2},117,w,h,cut.data());CHECK(!guard.recover());
    }
    constexpr FitKey key{-8,415,13,32,18};
    constexpr LONG64 positive=(1LL<<revisionShift)+neutralLook+(70LL<<24);
    constexpr LONG64 negative=(2LL<<revisionShift)+neutralLook-(70LL<<24);
    FaceRegions neutral{{{7,2},13},key.w,key.h,std::vector<RegionPixel>(key.w*key.h)};
    for(auto& p:neutral.pixels)p={.75f,1.f,.004f,0};
    std::vector<unsigned char> input(key.w*key.h*3,100);
    auto capture=[&](FitKey id,bool compact=false,bool pose=true){
        return std::make_shared<Analysis>(id,neutral,std::vector<Face>{},Pose{},input.data(),
                                          BodyMotion{},MotionSample{},compact,pose);
    };
    {
        // Preserve a non-zero tail and tiny floating-point mask samples.
        std::vector<float> mask(1031);
        mask[0]=.91f;mask[583]=.000001f;mask.back()=.1234567f;
        SparseGrid<float> compact(mask);
        CHECK(compact.bytes()<mask.size()*sizeof(float) && compact.expand()==mask);
        std::fill(mask.begin(),mask.end(),.777f);
        SparseGrid<float> dense(mask);
        CHECK(dense.expand()==mask && dense.bytes()==mask.size()*sizeof(float));
        // Do not retain 1.27 MiB of blank background for every 384x216 fit.
        constexpr FitKey wide{-12,400,24,384,216};
        const unsigned count=wide.w*wide.h;
        std::vector<unsigned char> rgb(3*count,133);
        FaceRegions map{{{2,1},1},wide.w,wide.h,std::vector<RegionPixel>(count)};
        for(unsigned i:{0u,unsigned(wide.w-1),unsigned(wide.w*101+208),count-1})
            map.pixels[i]={.45f,i%2?1.f:-1.f,.004f,-.003f};
        Analysis sparse(wide,map,{},Pose{},rgb.data(),{}, {},false,false);
        CHECK(sparse.bytes()<rgb.size()+64*1024);
        std::vector<uint32_t> regions(count),reference(count);
        CHECK(packRegions(map,false,reference.data()));
        LONG state{};
        CHECK(sparse.compose(positive,{},regions.data(),state)==Ready && regions==reference);
        for(auto& p:map.pixels)p={};
        Analysis blank(wide,map,{},Pose{},rgb.data(),{}, {},false,false);
        CHECK(blank.bytes()<rgb.size()+32*1024);
        CHECK(blank.compose(positive,{},regions.data(),state)==Empty);
        CHECK(std::all_of(regions.begin(),regions.end(),[](uint32_t v){return v==0x80008080u;}));
        // The real builder used to turn zero body coverage into -0.0f.
        // A blank background then took as much storage as a dense fit.
        Segmentation background{wide.w,wide.h,std::vector<float>(count),std::vector<float>(count)};
        background.body[384]=.97f;
        auto actual=RegionBuilder{}.build(map.key,background,{});
        Analysis fromModel(wide,actual,{},Pose{},rgb.data(),{}, {},false,false);
        CHECK(fromModel.bytes()<rgb.size()+32*1024);
        CHECK(fromModel.compose(positive,{},regions.data(),state)==Ready);
        CHECK(regions[384]==pack(actual.pixels[384]) && actual.pixels[384].skin<0 &&
              regions.front()==0x80008080u && regions.back()==0x80008080u);
    }
    {
        constexpr FitKey bodyKey{-13,600,36,180,240};
        const auto count=bodyKey.w*bodyKey.h;
        std::vector<unsigned char> rgb(3*count,120);
        Pose body{};
        body.mask.resize(count);
        for(unsigned y=8;y<=218;++y)for(unsigned x=57;x<=123;++x)body.mask[y*bodyKey.w+x]=.98f;
        for(int side=0;side<2;++side) {
            float sign=side?1.f:-1.f;
            body.joints[11+side]={{90+27*sign,65},1};
            body.joints[23+side]={{90+16*sign,122},1};
        }
        FaceRegions m{{{7,2},36},bodyKey.w,bodyKey.h,std::vector<RegionPixel>(count)};
        MotionSample still{600,true};
        Analysis cached(bodyKey,m,{},body,rgb.data(),{},still,true,true);
        auto style=ShapeSettings{.waist=100};
        BodyMotion motion;
        CHECK(applyShape(m,style,{},body,rgb.data(),&motion,still)==ShapeStatus::Applied);
        std::vector<uint32_t> reference(count),replay(count);
        LONG state{};
        CHECK(packRegions(m,false,reference.data()));
        CHECK(cached.compose((1LL<<revisionShift)+neutralLook,style,replay.data(),state)==Ready);
        CHECK(replay==reference && state==LONG(ShapeStatus::Applied));
    }
    auto fit=capture(key);
    {
        // Recoloring cannot rerun a body or motion envelope without the
        // original neighboring frames. Preserve the final field verbatim.
        std::vector<uint32_t> stable(key.w*key.h,0x817e80a1u);
        const auto original=stable;
        LONG pose=3;
        MakeupLook shade;
        shade.layers[0]={-50,0xb45362};
        MakeupFrame paint;
        CHECK(fit->compose(positive,{},stable.data(),pose,shade,&paint,true)==Ready);
        CHECK(stable==original && pose==3 && paint.look==shade);
    }
    auto other=key;
    ++other.view;
    AnalysisCache one(fit->bytes());
    one.add(fit);
    CHECK(one.find(key,fit->created)==fit && !one.find(other,fit->created));
    CHECK(one.find(key,fit->created+4100)==fit && !one.find(key,fit->created+5001));
    AnalysisCache fourSeconds;
    fourSeconds.add(fit);
    for(int i=1;i<=246;++i) {
        auto later=key;
        later.view+=i;
        fourSeconds.add(capture(later));
    }
    CHECK(fourSeconds.find(key,fit->created+4050)==fit);
    one.add(capture(other));
    CHECK(!one.find(key,GetTickCount64()));
    CHECK(!capture(key,true)->supports(positive,ShapeSettings{.waist=60}));
    CHECK(!capture(key,false,false)->supports(positive,ShapeSettings{.waist=60}));
    CHECK(!fit->supports(positive,ShapeSettings{.pushX=2}));
    CHECK(!fit->supports(positive|meshFlag,{}));
    auto c=std::make_unique<Channel>();
    c->worker=LONG(GetCurrentProcessId());c->online=1;c->prerender=1;c->rendererApi=11;
    c->shape.smooth=5;
    const auto id=name(GetCurrentProcessId(),start(GetCurrentProcess()));
    Handle late(CreateEventW(nullptr,FALSE,TRUE,nullptr));
    c->frame=8;c->done=7;c->state=Busy;
    std::jthread complete([&]{
        Sleep(2);
        c->done=8;
        InterlockedExchange(&c->state,Ready);
        SetEvent(late.h);
    });
    CHECK(waitForFit(*c,late.h,8,200));
    CHECK(!waitForFit(*c,late.h,7,1));
    complete.join();
    NextLink sender(id,c->worker,true),receiver(id,c->worker);
    CHECK(sender.slot && receiver.slot);
    FitKey next=key;
    ++next.view;next.observed+=17;
    auto take=[&](FitKey current){
        return receiver.slot->take(current,[&](FitKey offered,const unsigned char* pixels) {
            return offered==next && std::equal(input.begin(),input.end(),pixels);
        });
    };
    CHECK(!take(key) && !sender.slot->offer(key,other,input.data()));
    CHECK(sender.slot->offer(key,next,input.data()) && !take(other));
    CHECK(sender.slot->offer(key,next,input.data()) && take(key) && !take(key));
    CHECK(!receiver.slot->pixels[1] && receiver.slot->state==Free);
    auto wrong=next;wrong.w++;
    CHECK(!sender.slot->offer(key,wrong,input.data()));
    wrong=next;wrong.timeline--;
    CHECK(!sender.slot->offer(key,wrong,input.data()));
    wrong=next;wrong.view++;
    CHECK(!sender.slot->offer(key,wrong,input.data()));
    sender.slot->state=Busy;
    CHECK(!sender.slot->offer(key,next,input.data()) && !take(key));
    sender.slot->state=Free;
    // Exercise both the prior and current sidecar revisions across the
    // secondary mailbox. A no-face fit still carries verified controls.
    c->panel=c->worker;
    Handle section(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,
        sizeof(MakeupChannel),(id+L".Makeup1").c_str()));
    CHECK(section.h);
    auto wire=static_cast<MakeupChannel*>(MapViewOfFile(section.h,FILE_MAP_WRITE,0,0,sizeof(MakeupChannel)));
    CHECK(wire);
    wire->magic=0x31554D50;wire->version=1;wire->length=256;
    wire->worker=c->worker;wire->panel=c->panel;
    wire->prior.revision=1;wire->prior.enabled=1;
    wire->prior.look.layers[0]={60,0xb45362,0,2,2,40,0};
    wire->current.revision=2;
    {
        MakeupLink probe(id,c->panel);
        CHECK(probe.data && probe.freeze(c->worker,1) && !probe.enabled(1));
        wire->renderer=1;
        CHECK(probe.freeze(c->worker,1) && probe.enabled(1));
        MakeupFrame test;
        test.look=wire->prior.look;
        test.lips[0]={0,0,1,1,1,1};
        test.pixels={123u};
        CHECK(wire->result.write(8,1,test));
        probe.receive(8,1,test);
        CHECK(!test.empty() && !wire->result.count && !wire->result.data[0]);
        CHECK(wire->result.write(9,1,test));
        probe.receive(10,1,test);
        CHECK(test.empty() && !wire->result.count);
        probe.skipped(1);
        CHECK(!wire->skippedRevision); // prior packet cannot override the current status
        probe.skipped(2);
        CHECK(wire->skippedRevision==2);
    }
    RecomposeServer service(*c,id);
    CHECK(service.active());
    service.cache.add(fit);
    // A different, newly submitted timeline must not evict a verified
    // picture still waiting for presentation on the previous timeline.
    auto later=key; --later.timeline; ++later.view;
    service.cache.add(capture(later));
    RecomposeLink client(id,c->worker);
    CHECK(client.slot);
    auto send=[&](LONG64 cmd,FitKey request=FitKey{-8,415,13,32,18}){
        c->command=cmd;
        c->control.revision=LONG(cmd>>revisionShift);
        RecomposeLink::Read result;
        if(client.get(request,cmd,500,result)!=Ready)return -1;
        MakeupFrame paint;
        if(!result.slot->makeup.read(request.view,LONG(cmd>>revisionShift),paint) ||
           paint.look!=(cmd==positive?wire->prior.look:wire->current.look))return -1;
        return int(result.slot->regions[200]&255);
    };
    // Changing a gain must always start from the same unbaked field.
    client.slot->state=Busy;
    RecomposeLink::Read occupied;
    CHECK(client.get(key,positive,1,occupied)==Expired && client.slot->state==Busy && !occupied.slot);
    client.slot->makeup.count=1;
    client.slot->makeup.data[0]=23;
    client.slot->abandon();
    CHECK(client.slot->state==RecomposeSlot::abandoned);
    client.slot->complete(Ready);
    CHECK(client.slot->state==Free && !client.slot->makeup.data[0]);
    client.slot->state=Ready;
    client.slot->regions[0]=12;
    client.slot->abandon();
    CHECK(client.slot->state==Free && !client.slot->regions[0]);
    const auto a=send(positive),b=send(negative);
    CHECK(a>128 && b>0 && b<128 && a+b==256 && send(positive)==a);
    CHECK(client.slot->state==Free && !client.slot->regions[200] && !client.slot->makeup.revision);
    // Break the current makeup packet while its Face8 command remains
    // valid. A successful, neutral makeup reply retains the original warp.
    std::swap(wire->prior,wire->current);
    wire->current.enabled=2;
    wire->skippedRevision=0;
    {
        RecomposeLink::Read fallback;
        CHECK(client.get(key,positive,500,fallback)==Ready);
        CHECK(int(fallback.slot->regions[200]&255)==a && wire->skippedRevision==1);
        MakeupFrame paint;
        CHECK(fallback.slot->makeup.read(key.view,1,paint) && paint.empty() && !paint.look.active());
    }
    wire->current.enabled=1;
    std::swap(wire->prior,wire->current);
    CHECK(send(negative,other)<0);
    other=key;++other.observed;
    CHECK(send(negative,other)<0);
    other=key;++other.timeline;
    CHECK(send(negative,other)<0);
    other=key;++other.h;
    CHECK(send(negative,other)<0);
    c->clear=1;
    CHECK(send(negative)<0);
    c->clear=0;c->control.compare=1;
    CHECK(send(negative)<0);
    c->control.compare=0;
    CHECK(send(negative)==b);
    service.cache.clear();
    CHECK(send(negative)<0);
    UnmapViewOfFile(wire);
    return 0;
}
