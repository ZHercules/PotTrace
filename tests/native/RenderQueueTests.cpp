#include "RenderQueue.h"
#include "LateFrame.h"
#include "WarpContinuity.h"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace pottrace::beauty::prerender;
void expect(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void alignedWarp() {
    using namespace pottrace::beauty::warp;
    constexpr unsigned w=256,h=144;
    constexpr uint32_t neutral=0x80008080u;
    auto image=[](unsigned offset,bool cut=false) {
        std::vector<uint8_t> raw(w*h);
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
            unsigned v=(x-offset)*2654435761u+y*805459861u;
            raw[y*w+x]=cut?0:uint8_t((v^(v>>11)^(v*y))>>20);
        }
        Guide g;
        g.capture(raw.data(),w,h,w);
        return g;
    };
    auto field=[](int step,int delta) {
        std::vector<uint32_t> m(w*h,neutral);
        for(int y=31;y<110;++y)for(int x=50;x<196;++x)
            m[y*w+x+step]=0x80378080u+delta+(x-50)%24;
        return m;
    };
    const auto a=image(0),b=image(2);
    Guide ahead[]{image(4),image(6)};
    const unsigned i=63*w+103;
    State s;
    auto step=[&](const Guide& g,auto& m,uint64_t n,std::span<const Guide> next={}) {
        return s.apply(g,next,m,w,h,n,n*16);
    };
    auto seed=field(0,10);
    expect(!step(a,seed,1),"first frame must be independent");
    auto moved=field(2,14);
    auto raw=moved;
    moved[i+1]=neutral;
    moved[i+2]=0x80000190u;
    moved[i+3]=0x80008060u;
    expect(step(b,moved,2,ahead)>0 && moved[i]==raw[i]-2,
           "aligned three-frame forecast must damp jitter in subject coordinates");
    expect(moved[i+1]==neutral && moved[i+2]==0x80000190u && moved[i+3]==0x80008060u,
           "no resurrection, cross-region transfer or direction reversal");
    expect((moved[i]&0xffff00u)==(raw[i]&0xffff00u),"mask changed");
    {
        State body;
        std::vector<uint32_t> old(w*h,neutral+28),current(w*h,neutral+18);
        current[i+w]=neutral+12;
        body.apply(a,{},old,w,h,1,16,false,{},1);
        body.apply(b,ahead,current,w,h,2,32,false,{},1);
        expect(int(current[i]&255)-int(current[i+w]&255)<=6,
               "motion correction sharpened a body contour across scanlines");
    }
    {
        State pipelined;
        pipelined.apply(a,{},seed,w,h,1,16);
        const auto motion=pipelined.measure(b,ahead);
        auto expected=raw,actual=raw;
        State baseline;
        baseline.apply(a,{},seed,w,h,1,16);
        baseline.apply(b,ahead,expected,w,h,2,32);
        pipelined.apply(b,ahead,actual,w,h,2,32,false,{},0,&motion);
        expect(actual==expected && actual!=raw,"overlap must preserve the exact stabilized field");
        actual=raw;
        pipelined.apply(b,ahead,actual,w,h,3,48,false,{},2,&motion);
        expect(actual==raw,"prepared motion must not bypass a support change");
    }
    auto distinct=field(4,14);
    auto ref=distinct;
    step(ahead[0],distinct,3);
    expect(distinct[i+2]==ref[i+2],"do not feed compensated output back into history");
    s.clear();
    step(a,seed,1);
    auto after=field(4,18);
    after[i+3]=neutral;
    auto middle=raw;
    s.apply(b,ahead,middle,w,h,2,32,false,after);
    expect(middle[i]==raw[i],"a genuine linear geometry trend must not lag");
    expect(middle[i+1]==raw[i+1],"lost future support");
    s.clear();
    step(a,seed,1);
    after=field(4,10);
    middle=raw;
    s.apply(b,ahead,middle,w,h,2,32,false,after);
    expect(middle[i]==raw[i]-2,"symmetric local impulse rejection");
    // Subpixel detector noise can alternate forever if a fractional
    // correction is rounded separately in each direction.
    for(bool decoded60:{false,true})for(int delta=1;delta<=(decoded60?6:3);++delta) {
        s.clear();
        step(a,seed,1);
        auto high=field(2,10+delta),low=field(4,10);
        s.apply(b,ahead,high,w,h,2,32,false,{},0,nullptr,decoded60);
        Guide tail[]{image(6),image(8)};
        s.apply(ahead[0],tail,low,w,h,3,48,false,{},0,nullptr,decoded60);
        expect(high[i]==low[i+2],"alternating displacement on a verified pan");
        auto steady=field(6,10);
        step(ahead[1],steady,4);
        expect(steady[i+4]==seed[i-2],"stable geometry must settle without a trailing bias");
    }
    s.clear();
    step(a,seed,1);
    middle=raw;
    // The number of queued future guides may change every frame at
    // 59.94/60 Hz. It must not change the rounded midpoint on a clean pan.
    auto high=field(2,15),low=field(4,10);
    s.apply(b,{},high,w,h,2,33,false,{},0,nullptr,true);
    s.apply(ahead[0],{ahead+1,1},low,w,h,3,49,false,{},0,nullptr,true);
    expect(high[i]==low[i+2],"60 Hz guide starvation changed the contour");
    s.clear();
    step(a,seed,1);
    Guide repeated[]{b,ahead[0]};
    expect(!s.apply(b,repeated,middle,w,h,2,32,true) && middle==raw && s.history==raw,
           "a repeated input at reversal must be able to start with its independent field");
    auto bounded=field(0,14);
    s.clear();
    step(a,seed,1);
    bounded[i-1]=neutral+25;
    bounded[i]=neutral+13;
    step(a,bounded,2);
    expect((bounded[i-1]&255)<=(bounded[i]&255)+12,"preserve the sampling gradient");
    auto test=[&](std::span<const Guide> next,uint64_t n) {
        s.clear();
        step(a,seed,1);
        auto m=raw;
        step(b,m,n,next);
        return m[i];
    };
    expect(test({},2)>moved[i] && test({},2)<raw[i],"bounded live smoothing");
    expect(test(ahead,3)==raw[i],"frame gap");
    s.clear();
    step(a,seed,1);
    auto changedSupport=raw;
    s.apply(b,ahead,changedSupport,w,h,2,32,false,{},2);
    expect(changedSupport==raw,"support change inherited a prior field");
    auto delayed=raw;
    s.clear();
    step(a,seed,1);
    s.apply(b,ahead,delayed,w,h,2,150);
    expect(delayed==raw,"stale time despite adjacent serials");
    auto reset=raw;
    s.clear();
    step(b,reset,2,ahead);
    expect(reset==raw,"epoch or command reset");
    auto still=raw;
    step(a,seed,1);
    s.apply(b,ahead,still,w,h,2,32,true);
    expect(still==raw,"verified equivalent input must not be smoothed twice");
    ahead[1]=image(0,true);
    expect(test(ahead,2)==raw[i],"future cut must veto the trajectory");
    s.clear();
    step(a,seed,1);
    auto beforeCut=raw;
    s.apply(b,ahead,beforeCut,w,h,2,33,false,{},0,nullptr,true);
    expect(beforeCut==raw,"60 Hz midpoint must not carry through a cut");
    ahead[1]=image(2);
    expect(test(ahead,2)>moved[i],"reversal must ease off");
    auto cut=raw;
    step(image(0,true),cut,3);
    expect(cut==raw,"scene cut");
}

void capacity() {
    Budget hd{3110400,8294400,0,2048*MiB};
    auto p=plan(60,1.,hd);
    expect(p.originals==27 && p.renders==18 && p.targetFrames==15 &&
           p.targetUs==250000 && p.horizonUs==150000 && p.bytes==233280000,"60 fps pool sizes");
    hd.windowBytes=512*MiB;
    p=plan(120,1.,hd);
    expect(p.originals==53 && p.renders==33 && p.targetFrames==30,"120 fps pool sizes");
    expect(plan(60,2.,hd).targetFrames==30,"speed not applied");
    expect(plan(30000./1001,1.,hd).targetFrames==8,"fractional cadence rounded down");
    hd.windowBytes=1024*MiB;
    hd.freeBytes=4096*MiB;
    expect(plan(120,1.,hd,30000,true).targetFrames==36,"extended reserve");
    hd.originalBytes*=4;
    hd.renderBytes*=4;
    p=plan(120,1.,hd);
    expect(p.targetUs==100000 && p.originals==29 && p.renders==15,"4K 120 must fit headroom");
    hd.workingBytes=120*MiB;
    expect(plan(120,1.,hd).targetUs==50000,"workspace ignored");
    hd.deviceUsedBytes=850*MiB;
    expect(!plan(120,1.,hd).targetUs,"device quota exceeded");
    hd.deviceUsedBytes=0;
    hd.freeBytes=0;
    expect(!plan(60,1.,hd).targetUs,"unknown budget");
    hd.freeBytes=4096*MiB;
    expect(!plan(0,1.,hd).targetUs && !plan(60,NAN,hd).targetUs &&
           !plan(INFINITY,2.,hd).targetUs && !plan(60,1.,hd,-1).targetUs,"invalid cadence");
    hd.cpuBytes=90*MiB;
    hd.otherCpuBytes=110*MiB;
    expect(!plan(60,1.,hd).targetUs,"shared CPU quota");
    hd.otherCpuBytes=0;
    hd.cpuBytes=97*MiB;
    expect(!plan(60,1.,hd).targetUs,"window CPU quota");
    hd.cpuBytes=0;
    hd.renderBytes=UINT64_MAX;
    expect(!plan(60,1.,hd).targetUs,"surface size overflow");
    Budget tiny{1,1,0,2048*MiB};
    expect(plan(300,1.,tiny,30000,true).targetFrames==75 && !plan(2000,1.,tiny).targetUs,
           "unbounded frame slots");
}

constexpr Version v{5,3,1};
Frame sample(unsigned n) {
    const auto pts=1000000LL*n/60;
    return {n,pts,1000000LL*(n+1)/60-pts};
}

void continuousDepth() {
    Queue q(27,18);
    q.reset(v);
    for (unsigned i=0;i<=15;++i) expect(q.push(sample(i)).has_value(),"push");
    auto slow=q.begin(sample(6),v).value();
    for (unsigned i=0;i<=15;++i) if (i!=6) {
        const auto job=q.begin(sample(i),v).value();
        expect(!q.begin(sample(6),v),"duplicated work");
        if (!i) expect(!q.begin(sample(1),v),"third simultaneous GPU write");
        expect(q.complete(job),"unexpected render rejection");
    }
    auto d=q.depth();
    expect(d.currentReady && d.frames==5 && d.rendered==5 && d.readyUs==83334 &&
           d.renderedUs==d.readyUs,"crossed in-flight sixth frame");
    expect(q.complete(slow) && !q.complete(slow),"duplicate completion");
    expect(q.depth().readyUs==250000 && q.depth().rendered==15,"gap closed");
    expect(!q.select(sample(1),v),"advanced past outstanding first frame");
    auto output=q.select(sample(0),v).value();
    expect(output.render && q.submit(output) && !q.submit(output),"submit once");
    expect(q.depth().frames==15 && q.stats().submitted==1,"future depth after first frame");
    expect(q.release(output) && !q.release(output),"output lifetime");
}

void identityAndTime() {
    Queue q(6,3);
    q.reset(v,0);
    expect(!q.push(sample(0)),"invalid speed");
    q.reset(v,2.);
    const Frame a{100,1000,30000},b{101,31000,10000},c{102,41000,80000},d{103,121000,20000};
    expect(!q.push({100,-1,1}) && !q.push({100,0,0}) && !q.push({100,INT64_MAX,3}),"invalid PTS");
    expect(q.push(a) && !q.push(a) && !q.push(c) && !q.push({101,999,1}),"wrong display order");
    expect(q.push(b) && q.push(c) && q.push(d),"VFR");
    expect(!q.push({104,1001+2*maxLeadUs,10}),"time cap exceeded");
    expect(q.direct(a,v) && q.direct(b,v) && q.complete(q.begin(c,v).value()) && q.direct(d,v),"mixed output");
    auto depth=q.depth();
    expect(depth.readyUs==55000 && depth.directUs==15000 && depth.renderedUs==40000 &&
           depth.direct==2 && depth.rendered==1,"VFR at double speed");
    expect(!q.select({100,1001,30000},v) && !q.select({100,1000,30001},v),"nearest time substituted");
    expect(!q.select(a,{6,3,1}),"other segment selected");
    q.end();
    for (auto f:{a,b,c,d}) {
        expect(!q.drained() && !q.push({104,141000,20000}),"EOS truncated or extended");
        const auto out=q.select(f,v).value();
        expect(out.frame==f && q.submit(out) && q.release(out),"tail lost");
    }
    expect(q.drained() && q.stats().direct==3 && q.stats().rendered==1,"EOS not drained");
    q.reset(v);
    expect(q.push(a) && q.push({101,1000,30000}),"duplicate PTS are distinct frames");
}

void versionsAndLifetime() {
    Queue q(2,1);
    q.reset(v);
    const auto a=sample(0),b=sample(1);
    expect(q.push(a) && q.push(b) && !q.push(sample(2)),"overwrote an original");
    const auto old=q.begin(a,v).value();
    const Version edit{5,3,2},off{5,4,2};
    q.update(edit);
    expect(!q.begin(a,v) && !q.begin(a,edit),"stale version or reused in-flight surface");
    expect(!q.complete(old),"stale result published");
    const auto revised=q.begin(a,edit).value();
    expect(q.complete(revised),"edited frame");
    const auto chosen=q.select(a,edit).value();
    q.update(off,false);
    expect(!q.submit(chosen) && !q.begin(b,off) && !q.depth().currentReady,"old selection survived update");
    const auto out=q.select(a,off).value();
    expect(!out.render && out.original==old.original && q.submit(out),"same original unavailable");
    expect(!q.push(sample(2)) && q.release(out) && q.push(sample(2)),"overwrote a borrowed output");
    q.update({5,5,2});
    const auto running=q.begin(b,{5,5,2}).value();
    q.reset({7,1,1});
    auto fresh=q.push(b).value();
    expect(fresh!=running.original && !q.begin(b,{7,1,1}) && !q.complete(running),"seek reused live slot");
    const auto again=q.begin(b,{7,1,1}).value();
    expect(!q.complete(running) && q.complete(again),"old completion displaced new job");
    const auto ready=q.select(b,{7,1,1}).value();
    expect(q.submit(ready) && q.push(sample(2)) && !q.begin(sample(2),{7,1,1}),"downstream held surface reused");
    expect(q.release(ready) && q.begin(sample(2),{7,1,1}),"surface was never returned");
}

void missedDependency() {
    Queue q(6,5);
    q.reset(v);
    for (unsigned i=0;i<=4;++i) expect(q.push(sample(i)).has_value(),"dependency input");
    const auto head=q.begin(sample(0),v,0,1).value();
    expect(!q.begin(sample(1),v,5,6),"dependency mismatch");
    expect(q.complete(q.begin(sample(1),v,1,2).value()) && q.direct(sample(2),v,2,3),"speculative order");
    const auto late=q.begin(sample(3),v,3,4).value();
    expect(q.direct(sample(4),v,0,5),"independent boundary");
    const auto o=q.select(sample(0),v).value();
    expect(!o.render && q.submit(o) && q.release(o) && !q.complete(head) && !q.complete(late),"late result");
    expect(!q.depth().frames && !q.select(sample(1),v)->render,"invalid dependent survived fallback");
    for (unsigned i=1;i<=4;++i) {
        auto out=q.select(sample(i),v).value();
        expect(!out.render && out.direct==(i==4) && q.submit(out) && q.release(out),"invalidated across cut");
    }
    expect(q.stats().missed==4,"emergency originals misreported");
}

void startup() {
    StartGate g(1000000,20000,17000,30000,true);
    expect(g.remainingUs(1000000)==946000,"missing spent time or refresh allowance");
    expect(g.wait(1945999,{},250000,true) && !g.wait(1946000,{},250000,true),"one second deadline");
    expect(!StartGate(0,970000,8000,0,true).wait(0,{},250000,true),"prior delay consumes entire budget");
    expect(!g.wait(1000001,{},250000,true),"released gate restarted");
    StartGate early(0,0,8000,70000,true);
    expect(early.remainingUs(0)==930000,"measured output delay ignored");
    Depth d{};
    d.readyUs=250000;
    expect(early.wait(1,d,250000,true),"first frame unavailable");
    d.currentReady=true;
    expect(!early.wait(2,d,250000,true),"target satisfied");
    expect(!StartGate(0,0,8000,1000,true).wait(5,{},250000,false),"upstream blocked");
    expect(!StartGate(0,0,8000,1000,false).wait(5,{},250000,true),"natural playback waited");
    expect(!StartGate(0,0,0,0,true).wait(5,{},250000,true),"unknown refresh");
    StartGate back(1,0,8000,30000,true);
    expect(back.wait(10,{},50000,true) && !back.wait(9,{},50000,true),"clock reversal allowed more delay");
    StartGate rising(1,0,8000,30000,true);
    expect(rising.wait(10,{},50000,true) && !rising.wait(11,d,300000,true),"target increased during wait");
}

void pauseAndReceipts() {
    Queue q(8,4);
    q.reset(v);
    for (unsigned i=0;i<=4;++i) expect(q.push(sample(i)).has_value(),"paused input");
    expect(q.complete(q.begin(sample(0),v,0,1).value()) && q.direct(sample(1),v,1,2),"predictions");
    const auto first=q.select(sample(0),v).value();
    expect(!q.submit(first,false) && q.submit(first) && !q.stats().displayed,"submission counted as display");
    q.pause(1000);
    expect(!q.begin(sample(2),v) && !q.direct(sample(2),v) && !q.push(sample(5)),"produced during pause");
    expect(!q.submit(q.select(sample(1),v).value()),"pause advanced");
    expect(q.confirm(first,true) && !q.confirm(first,true) && q.stats().displayed==1,"duplicate display");
    expect(q.release(first) && !q.confirm(first,false),"expired receipt");
    q.resume(5000999);
    const auto second=q.select(sample(1),v).value();
    expect(second.direct && q.direct(sample(2),v,2,3) && q.submit(second),"short pause lost reserve");
    expect(q.confirm(second,false) && q.stats().dropped==1 && q.stats().displayed==1 &&
           !q.depth().frames && q.release(second),"drop retained dependent state");
    expect(q.complete(q.begin(sample(2),v).value()),"redraw");
    const auto late=q.begin(sample(3),v).value();
    q.pause(6000000);
    q.pause(11000000);
    expect(!q.complete(late) && !q.depth().frames,"long pause revived cached output");
    const auto step=q.select(sample(2),v).value();
    expect(!step.render && q.submit(step,true,true) && q.release(step),"single step");
    expect(!q.submit(q.select(sample(3),v).value()),"step resumed playback");
    q.resume(12000000);
    expect(q.begin(sample(3),v).has_value(),"resume blocked");
}

void loadAndRecovery() {
    Queue q(40,10);
    q.reset(v);
    for (unsigned i=0;i<=20;++i) expect(q.push(sample(i)).has_value(),"reserve");
    expect(q.pressure(0,250000,16667)==Pressure::critical,"empty reserve");
    for (unsigned i=0;i<=6;++i) expect(q.direct(sample(i),v),"fill");
    expect(q.pressure(1,250000,16667)==Pressure::critical &&
           q.pressure(500001,250000,16667)==Pressure::low,"low water recovery");
    for (unsigned i=7;i<=12;++i) expect(q.direct(sample(i),v),"refill");
    expect(q.pressure(510000,250000,16667)==Pressure::low &&
           q.pressure(1010000,250000,16667)==Pressure::normal,"normal water recovery");
    for (unsigned i=13;i<=15;++i) expect(q.direct(sample(i),v),"full");
    expect(q.pressure(1020000,250000,16667)==Pressure::full,"filled reserve");
    q.reset(v);
    for (unsigned i=0;i<2000;++i) {
        const auto f=sample(i);
        expect(q.push(f).has_value(),"ring exhausted");
        if (i!=0 && i!=7) expect(q.direct(f,v),"ring leaked state");
        auto out=q.select(f,v).value();
        expect(q.submit(out) && q.release(out),"ring output");
        if (i==7) expect(q.overloaded(),"two of eight misses ignored");
        if (i==8) expect(!q.overloaded(),"miss history not bounded");
    }
    expect(q.stats().submitted==2000 && q.stats().missed==2,"ring totals");
}

void startupGap() {
    Queue q(32,1);
    q.reset(v,1.5);
    const Frame head{0,0,10000};
    expect(q.push(head).has_value(),"current frame input");
    for (unsigned i=1;i<=30;++i) {
        Frame f{i,i*10000,10000};
        expect(q.push(f) && q.direct(f,v),"future input");
    }
    expect(q.pressure(0,150000,6667)==Pressure::critical,"future depth concealed missing first frame");
    const auto failed=q.begin(head,v).value();
    expect(!q.complete(failed,false) && q.stats().rejected==1 && !q.depth().currentReady,"failed GPU work used");
    expect(q.complete(q.begin(head,v).value()),"failed surface was not reusable");
    expect(q.depth().readyUs==200000 && q.pressure(1,200000,6667)==Pressure::full,
           "per-frame scaling lost time at fractional rate");
}

void sync() {
    SyncGuard s;
    expect(s.sample(0,std::nullopt)==Sync::unknown,"missing baseline counted as success");
    expect(s.sample(1,-30001)==Sync::normal && s.sample(2,30000)==Sync::normal,"single spike");
    expect(s.sample(3,30001)==Sync::normal && s.sample(4,-30001)==Sync::stop,"repeated spikes");
    expect(s.sample(5,0)==Sync::stop,"stopped path resumed without a new clock");
    s={};
    expect(s.sample(0,-10001)==Sync::normal && s.sample(500000,-10001)==Sync::normal &&
           s.sample(1000000,20000)==Sync::normal && s.sample(1500000,20000)==Sync::normal &&
           s.sample(2000000,0)==Sync::reduce,"two high medians ignored");
    expect(s.sample(1000000,0)==Sync::stop,"backwards monotonic time");
}
}

int main() try {
    {
        Version a{1,2,3},b{1,2,4};
        LateFrame frame;
        std::vector<unsigned char> src(48,23),fx=src;
        src[36]=fx[36]=25;
        fx[47]=202;
        fx[4]=33;
        auto input=PlaneSet::packed(src.data(),8,4);
        FramePatch patch;
        expect(patch.encode(input,fx,8,4),"lossless patch");
        expect(frame.assign(a,10,8,4,input,&patch),"capture immutable pair");
        fx[4]=12;
        expect(frame.original[4]==23 && src[4]==23,"originals stay original");
        expect(!frame.ready(a,11,{7,8,9}),"unseen frame");
        frame.observe(7,8,4,src.data(),8);
        frame.observe(8,4,2,src.data()+32,8);
        expect(!frame.ready(a,11,{7,8,9}),"missing V plane");
        frame.observe(9,4,2,src.data()+36,8);
        expect(frame.ready(a,11,{7,8,9}),"three exact planes");
        auto waiting=frame,common=frame;
        waiting.order=1;common.order=2;
        common.created=17;
        common.changes.bytes.back()^=1;
        expect(!waiting.refine(common),"independent predictions remain ambiguous");
        waiting.fit={2,7};common.fit={3,7};
        expect(!waiting.refine(common),"decoder restart cannot share a group");
        common.fit={2,8};
        expect(!waiting.refine(common),"different measurements must not converge at handoff");
        common.fit=waiting.fit;common.version=b;
        expect(!waiting.refine(common),"command boundary ends a fit");
        common.version=a;common.original.back()^=1;
        expect(!waiting.refine(common),"same luma with different chroma is a different image");
        common.original=waiting.original;common.effect=false;
        expect(!waiting.refine(common),"cannot replace a rejected detection");
        common.effect=true;
        expect(!common.refine(waiting),"only refine toward the later fit");
        expect(waiting.refine(common) && waiting.changes.bytes==common.changes.bytes &&
               waiting.ready(a,11,{7,8,9}) && waiting.order==1 && waiting.created==10,
               "new common fit keeps its own original, upload and expiry evidence");
        waiting.version={};
        expect(!waiting.refine(common),"no changes after consumption");
        Repaint repeat;
        repeat.remember(frame,30);
        expect(!repeat.take(a,31,{7,8,9},false),"no repaint without a new upload");
        auto again=[&](Version command,uint64_t now,bool conflict,bool change) {
            repeat.remember(frame,30);
            repeat.confirm(30,a,11);
            auto& candidate=repeat.frame;
            candidate.observe(7,8,4,src.data(),8);
            candidate.observe(8,4,2,src.data()+32,8);
            if(change)src.back()^=1;
            candidate.observe(9,4,2,src.data()+36,8);
            if(change)src.back()^=1;
            return repeat.take(command,now,{7,8,9},conflict);
        };
        expect(!again(b,13,false,false) && !again(a,100,false,false) &&
               !again(a,12,true,false) && !again(a,12,false,true),
               "no repaint after withdrawal, TTL, conflicting fits or changed chroma");
        auto duplicate=again(a,12,false,false);
        expect(duplicate && !repeat.take(a,13,{7,8,9},false),"another paint needs fresh evidence");
        auto paintAgain=[&](uint64_t now) {
            repeat.confirm(30,a,now);
            repeat.frame.observe(7,8,4,src.data(),8);
            repeat.frame.observe(8,4,2,src.data()+32,8);
            repeat.frame.observe(9,4,2,src.data()+36,8);
            return repeat.take(a,now,{7,8,9},false);
        };
        expect(again(a,12,false,false) && paintAgain(28) && !paintAgain(29),"two consecutive verified repaints maximum");
        expect(again(a,41,false,false) && !paintAgain(65),"repainting does not renew the 50 ms limit");
        frame.forget(8);
        expect(!frame.ready(a,11,{7,8,9}),"destroyed or overwritten input due to another command");
        frame.observe(8,4,2,src.data()+32,8);
        expect(!frame.ready(b,11,{7,8,9}) && !frame.ready({2,2,3},11,{7,8,9}) &&
               !frame.ready({1,5,3},11,{7,8,9}) && !frame.ready({},11,{7,8,9}),"cancel queued command");
        expect(!frame.ready(a,511,{7,8,9}) && !frame.ready(a,11,{7,9,8}),"old or reordered");
        src[47]^=1;
        frame.observe(9,4,2,src.data()+36,8);
        expect(!frame.ready(a,11,{7,8,9}),"recycled texture different at final byte");
        expect(frame.resolve() && frame.original[4]==33 && frame.original[47]==202 &&
               src[4]==23 && !frame.ready(a,11,{7,8,9}),"single private draw restores precise changed bytes");
        std::vector<uint8_t> gray(48,128);
        expect(frame.assign(a,20,8,4,PlaneSet::packed(gray.data(),8,4),nullptr),"neutral chroma");
        frame.observe(11,8,4,gray.data(),8);
        frame.observe(12,4,2,gray.data(),4);
        expect(!frame.ready(a,21,{11,12,13}),"one upload is never two planes");
        frame.observe(13,4,2,gray.data(),4);
        expect(frame.ready(a,21,{11,12,13}),"identical U and V textures");
        frame.forget(12);
        expect(!frame.ready(a,21,{11,12,13}),"retire identical plane");
        expect(firstRenderLead(30)==2 && firstRenderLead(60)==3 && firstRenderLead(120)==5,
               "seed a future job while preserving first-frame presentation");
        DeliveryHealth health;
        for(unsigned i=0;i<30;i++)expect(!health.bypass(false,1),"allow startup");
        for(unsigned i=0;i<12;i++)expect(!health.bypass(true,10),"healthy reserve");
        for(unsigned i=0;i<8;i++)expect(!health.bypass(false,270),"ignore initialization pressure");
        expect(!health.bypass(false,500) && !health.bypass(false,500),"tolerate two isolated misses");
        for(unsigned i=0;i<10;i++)expect(!health.bypass(true,500),"old misses expire");
        expect(!health.bypass(false,500) && !health.bypass(true,500) && !health.bypass(false,500) &&
               health.bypass(false,500),"sustained late work returns to live rendering");
        for(unsigned warm=0;warm<8;++warm){
            DeliveryHealth starved;
            for(unsigned i=0;i<16;++i)expect(!starved.bypass(i<warm,100+i*10),"bounded startup grace");
            expect(!starved.bypass(false,510) && !starved.bypass(false,520) &&
                   starved.bypass(false,530),"a stalled startup must release the writer");
        }
        Handoff start;
        start.request(a,50);
        expect(start.active(a,51) && !start.active(b,51),"handoff is specific to one command");
        start.request(a,180);
        expect(!start.active(a,210) && !start.active({},51),"handoff cannot extend itself");
        std::array<LateFrame,stagedCount> backlog;
        for(unsigned i=0;i<backlog.size();++i) {
            backlog[i].created=10+i;
            backlog[i].version=a;
        }
        backlog[0].matched[0]=51;
        backlog[2].version={};
        expect(nextSlot(backlog,a,30)==2u,"reuse a released slot before displacing queued frames");
        backlog[2].version=a;
        expect(nextSlot(backlog,a,30)==1u,"preserve a texture being uploaded");
        for(auto& item:backlog)item.matched[0]=51;
        expect(!nextSlot(backlog,a,30),"never displace an in-flight upload");
        expect(nextSlot(backlog,a,550)==0u,"release stale draws");
        for(auto& f:backlog){
            f.matched={1,2,3};
            f.version=a;
        }
        bool conflict{};
        auto hit=matchDraw(backlog,a,31,{1,2,3},conflict);
        expect(!conflict && hit==&backlog[0],"retire oldest equivalent match first");
        // Several uploads may share a Windows timer tick at high cadence.
        auto pending=backlog;
        for(auto& f:pending){f.created=29;f.order=9;}
        pending[1].order=5;
        pending[2].order=3;
        pending[2].resetUploads();
        auto picked=matchDraw(pending,a,31,{1,2,3},conflict);
        expect(picked==&pending[1] && !conflict,"break tick ties in actual submission order");
        retireEarlier(pending,*picked);
        expect(!pending[2].version.segment && pending[0].version==a && pending[1].version==a,
               "an undrawn older upload cannot poison a future turn");
        expect(stableCount>=stagedCount,"matching inputs must cover the full handoff ring");
        backlog[2].effect=true;
        auto alternating=backlog;
        for(unsigned i=0;i<alternating.size();++i) {
            alternating[i].order=i+1;
            if(i>2)alternating[i].version={};
        }
        alternating[1].matched={4,5,6};
        alternating[1].original={1};
        expect(!matchDraw(alternating,a,31,{1,2,3},conflict) && conflict,"reject ambiguous A in A-B-A");
        expect(!matchDraw(alternating,a,31,{1,2,3},conflict),"an upload cannot be replayed");
        alternating[0].matched=alternating[2].matched={1,2,3};
        expect(!matchDraw(alternating,a,32,{1,2,3},conflict) && conflict,"no second attempt before B");
        auto middle=matchDraw(alternating,a,33,{4,5,6},conflict);
        expect(middle==&alternating[1] && !conflict,"independent B is still available");
        retireEarlier(alternating,*middle);
        middle->version={};
        alternating[2].matched={1,2,3};
        expect(matchDraw(alternating,a,34,{1,2,3},conflict)==&alternating[2] && !conflict,
               "confirmed B isolates the later A without skipping to a future cycle");
        expect(!matchDraw(backlog,a,31,{1,2,3},conflict) && conflict,"do not pick differing results");
        for(auto& f:backlog)expect(!f.version.segment,"stale conflict must not poison following frames");
        // The same pixels can be detected while a valid effect is still
        // ramping up. Holding that weak map until motion causes a flash.
        std::array<uint32_t,3> weak{0x80008084,0x80008084,0x80008080};
        std::array<uint32_t,3> fullGain{0x80008098,0x80008099,0x80008080};
        auto current=fullGain;
        stabilizeStillWarp(weak,current);
        expect(current==fullGain,"static input must not pin the first weak detection");
        current=weak;
        stabilizeStillWarp(fullGain,current);
        expect(current==weak,"current reduction wins");
        current=fullGain;
        current[1]--;
        stabilizeStillWarp(fullGain,current);
        expect(current==fullGain,"suppress a quantization step on a stable field");
        current[0]=0x80008080;
        stabilizeStillWarp(fullGain,current);
        expect(current[0]==0x80008080,"never restore missing support");
        auto skinGone=fullGain;
        skinGone[0]|=0x00ff0000u;
        current=fullGain;
        stabilizeStillWarp(skinGone,current);
        expect(current==fullGain,"a steady warp must not restore a rejected skin pass");
        current[1]--;
        stabilizeStillWarp(skinGone,current);
        expect(current==fullGain,"skin noise must not destabilize an independent static warp");
        auto entering=fullGain;
        entering[0]-=2;
        entering[1]--;
        expect(!settledWarp(fullGain,entering,2) && settledWarp(fullGain,entering),
               "leave room for detection noise on the first of two identical frames");
        entering=fullGain;
        entering[1]--;
        expect(settledWarp(fullGain,entering,2),"minor correction survives a repeated input");
        current=fullGain;
        expect(!commonFit(weak,current) && current==fullGain,"keep a real gain change independent");
        auto skinA=fullGain,skinB=fullGain;
        skinA[0]|=0x00fc0000u;
        skinB[0]|=0x00ff0000u;
        skinA[1]|=0x00010000u;
        skinB[1]--;
        expect(commonFit(skinA,skinB) && skinB[0]==skinA[0] && skinB[1]==fullGain[1]-1,
               "agree only on supported skin and the smaller displacement");
        auto reverse=skinA;
        expect(commonFit(skinB,reverse) && reverse==skinB,"repeat evidence can only reduce local support");
        current=fullGain;
        expect(!commonFit(skinA,current) && current==fullGain,"no common fit after skin loss");
        auto edgeA=fullGain,edgeB=fullGain;
        edgeA[2]=0x80000181u;
        edgeB[2]=0x80008081u;
        expect(commonFit(edgeA,edgeB) && edgeB[2]==0x80008080u,"neutralize uncertain eye and jaw boundary");
        Queue group(4,4);
        group.reset(a);
        expect(group.push(sample(1)).has_value(),"repeat input");
        const Job first=*group.begin(sample(1),a);
        expect(!group.queued(first) && group.complete(first) && group.queued(first),"only completed jobs can refine earlier fits");
        auto issued=*group.select(sample(1),a);
        expect(group.submit(issued) && !group.queued(first) && group.release(issued),"never revise a submitted draw");
        group.reset(a);
        group.push(sample(1));
        auto replacement=*group.begin(sample(1),a);
        expect(group.complete(replacement) && !group.queued(first),"reject stale slot reuse after seek");
        StableInput still;
        auto same=PlaneSet::packed(src.data(),8,4);
        expect(!still.next(1,1,8,4,same,src),"first independent observation");
        expect(still.next(1,2,8,4,same,src),"byte-identical adjacent input");
        expect(!still.next(1,4,8,4,same,src),"skipped frame breaks hold");
        expect(!still.next(2,5,8,4,same,src),"new timeline breaks hold");
        fx=src;
        fx.back()^=1;
        expect(!still.next(2,6,8,4,same,fx),"chroma change breaks hold");
        expect(!still.next(2,7,8,4,same,{}),"released scratch");
        std::vector<uint8_t> full(1920*1080*3/2,0), different(full.size(),255);
        expect(!patch.encode(PlaneSet::packed(full.data(),1920,1080),different,1920,1080)
               && patch.bytes.empty(),"never publish a partial image");
        auto p=filterCapacity(1920,1080,120);
        expect(p.targetFrames>=30 && p.originals>=50 && p.horizonUs>=100000 &&
               p.bytes<=240*MiB,"1080p high cadence reserve");
        expect(filterCapacity(1920,1080,60).targetFrames>=24 &&
               filterCapacity(1920,1080,30).targetFrames>=12,"allow room to expand the reserve");
        for(unsigned rate=15;rate<=120;++rate){
            auto f=filterCapacity(1920,1080,rate);
            expect(f.targetFrames && f.originals<=62 && (f.originals-2)*1000<=rate*750,"bounded host lead");
        }
        AdaptiveReserve dynamic(60,30);
        expect(dynamic.target()==15,"initial reserve");
        for(int i=0;i<65;++i)dynamic.observe(15,5000);
        expect(dynamic.target()==15,"do not grow for a stable queue");
        dynamic.observe(5,141000);
        expect(dynamic.target()>15 && dynamic.target()<=30,"cover measured rendering stalls");
        for(int i=0;i<400;++i)dynamic.observe(30,5000);
        expect(dynamic.target()==15,"recover memory after a quiet period");
        AdaptiveReserve limited(120,18);
        limited.observe(0,180000);
        expect(limited.target()==18,"memory ceiling");
        RetryWindow cooldown;
        cooldown.pause(a,100);
        expect(cooldown.active(a,220) && !cooldown.active(a,1100),"transient outage must expire");
        expect(!cooldown.active(b,150),"different command must not inherit outage");
        RetiredDraw retired;
        retired.stop(a);
        expect(retired.blocks(a) && !retired.blocks({a.segment,a.grant,a.command+(1ull<<41)}) &&
               !retired.blocks({a.segment,a.grant+1,a.command}),"retire only the stopped command and its predecessors");
        auto small=filterCapacity(1920,1080,120,140*MiB);
        expect(small.targetFrames && small.targetFrames<30 && small.bytes<=140*MiB,"reduce reserve under pressure");
        expect(!filterCapacity(1920,1080,120,32*MiB).targetFrames,"avoid allocating under pressure");
        const auto data=full.data();
        PlaneSet padded{data,1920,data+1920*1080,960,data+1920*1080+960*540,960};
        expect(fitsStride(p,1920,1080,padded),"host 4:2:0 stride");
        padded.ys=4096;
        expect(!fitsStride(p,1920,1080,padded),"account for host pitch");
        expect(!filterCapacity(3840,2160,120).targetFrames,"unbounded filter memory");
    }
    alignedWarp();
    capacity();
    startup();
    continuousDepth();
    identityAndTime();
    versionsAndLifetime();
    missedDependency();
    pauseAndReceipts();
    loadAndRecovery();
    startupGap();
    sync();
    return 0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
