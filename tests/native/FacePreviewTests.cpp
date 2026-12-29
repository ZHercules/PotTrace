#include "FaceMesh.h"
#include "../../native/PotTrace.Mpv/Surface.h"
#include <iostream>
using namespace pottrace::beauty::preview;
int main() {
    LiveAllowance margin;
    if(margin.opening(true,60,100000)!=28 || margin.opening(false,60,116667)!=20 ||
       margin.opening(false,60,133334)!=17 || margin.opening(false,60,150000))return 130;
    if(margin.opening(true,60,170000)!=28 || margin.opening(false,60,255000) ||
       margin.opening(true,120,264000) || margin.opening(false,60,281000))return 131;
    {
        LiveAllowance startup;
        startup.extra(5,60);
        startup.opening(true,60,100000);
        if(!startup.transition(60,250000) || startup.transition(120,250000))return 133;
        for(int i=0;i<12;++i) {
            startup.transition(60,250000+i*20000);
            startup.finish(20200,false);
        }
        if(startup.transition(60,500000))return 134;
        startup.opening(true,60,600000);
        if(!startup.transition(60,700000) || startup.transition(60,1400000))return 135;
    }
    if(margin.extra(5,60))return 111;
    margin.finish(7200,true);
    if(margin.extra(5,60)!=6000)return 112;
    margin.finish(17500,true);
    if(margin.extra(5,60)!=3000)return 113;
    margin.finish(17500,true);
    if(margin.extra(5,60))return 114;
    margin.finish(6000,true);
    if(margin.extra(6,60))return 115;
    margin.finish(6000,true);
    if(margin.extra(6,30))return 116;
    margin.finish(22000,true);
    if(margin.extra(6,30)!=6000)return 117;
    margin.finish(35000,true);
    if(margin.extra(6,30)!=1000)return 118;
    margin.finish(8000,false);
    if(margin.extra(6,30))return 119;
    pottrace::mpv::Surface media{7,7,0,1};
    if (!media.matches(7)) return 13;
    media.current=-7;
    if (!media.matches(7)) return 14;
    media.current=8;
    if (media.matches(7) || media.matches(8)) return 15;
    media.bound=8;
    if (media.matches(7) || !media.matches(8)) return 16;
    media.current=0;
    if (media.matches(8) || media.matches(0)) return 17;
    // Values are the wire representation sent by the WPF panel.
    auto command = decode(156LL | 107LL<<8 | 89LL<<16 | 145LL<<24 | 181LL<<32 | 17LL<<41);
    if (!command || command->smooth!=55 || command->brighten!=6 || command->warmth!=-12 ||
        command->slim!=44 || command->eyes!=80 || !command->precise) return 1;
    if (decode(18LL<<41) || decode((neutralLook & ~255LL) | 202 | (3LL<<41)) || decode(1LL)) return 2;
    auto negative=decode(0x0101010101LL | (4LL<<revisionShift));
    if (!negative || *negative!=pottrace::beauty::Settings{-100,-100,-100,true,false,-100,-100}) return 90;
    if (pack({})!=0x80008080 || pack({1,-1,.035f,-.035f})!=0x01ff01ff ||
        pack({.5f,1,-.035f,.035f})!=0xff80ff01) return 3;
    {
        using namespace pottrace::beauty;
        ShapeSettings body{};
        body.waist=40;
        Receipt receipt{};
        if(receipt.supportsWarp(body,LONG(ShapeStatus::NoLegs)))return 81;
        if(!Receipt::supportsWarp(body,LONG(ShapeStatus::NoPose),true) ||
            Receipt::supportsWarp(body,LONG(ShapeStatus::NoPose),false))return 85;
        receipt.subject.leftEye.x=45;
        if(receipt.supportsWarp(body,LONG(ShapeStatus::NoPose)))return 82;
        receipt.subject.rightEye.x=75;
        if(!receipt.supportsWarp(body,LONG(ShapeStatus::NoPose)) ||
           !receipt.supportsWarp(body,LONG(ShapeStatus::NoLegs)))return 83;
        receipt.subject={};
        if(!receipt.supportsWarp(body,LONG(ShapeStatus::Applied)) ||
           receipt.supportsWarp({},LONG(ShapeStatus::Applied)))return 84;
        if(!receipt.supportsWarp({.smallHead=100},LONG(ShapeStatus::Applied)) ||
           receipt.supportsWarp({.smallHead=100},LONG(ShapeStatus::NoPose)))return 132;
        const LONG64 neutral=neutralLook;
        // A very short Map timeout can starve analysis for the whole movie.
        // Afford one longer read on repeat failures, not a wait on every frame.
        ReadbackRecovery recovery;
        if (recovery.budget(60,1)<6000 || recovery.budget(60,1)>7000 ||
            recovery.budget(61,1)!=recovery.budget(60,1)) return 93;
        if (recovery.budget(180,1)!=1810) return 86;
        recovery.observe(Late);
        recovery.observe(Late);
        if (recovery.budget(180,1)<6500 || recovery.budget(180,2)!=1810) return 87;
        recovery.observe(Rendered);
        if (recovery.budget(180,2)!=1810) return 88;
        recovery.observe(Late);
        recovery.observe(Late);
        recovery.observe(Rendered,true);
        if (recovery.budget(180,2)<6500) return 89;
        for (int i=0;i<12;++i) recovery.observe(Rendered);
        if (recovery.budget(180,2)!=1810) return 90;
        if (bodyExtent(120,960,900)!=320 || bodyExtent(120,900,960)!=320 ||
            bodyExtent(120,1920,1080)!=edge || bodyExtent(60,960,900)!=edge) return 59;
        // The panel starts with smoothing and lift enabled. On wide HD
        // video these must not shrink a distant pair below ten pixels.
        for (int slim:{-100,0,100}) {
            if (faceExtent(60,false,{.slim=slim},{.globalSkin=1},1920,1080)!=edge ||
                faceExtent(60,false,{.slim=slim},{.thinArm=75,.globalSkin=1},1920,1080)!=edge)
                return 120;
        }
        ShapeSettings portrait{.jaw=60,.thinArm=70,.globalSkin=1};
        if (faceExtent(60,false,{},portrait,1920,1080)!=edge ||
            faceExtent(60,false,{},portrait,960,540)!=288 ||
            faceExtent(60,false,{},portrait,1080,1920)!=edge ||
            faceExtent(60,false,{},portrait,1620,1080)!=edge ||
            faceExtent(60,false,{},portrait)!=edge ||
            faceExtent(30,false,{},portrait,1920,1080)!=edge ||
            faceExtent(0,false,{},portrait,1920,1080)!=edge ||
            faceExtent(60,true,{},portrait,1920,1080)!=edge ||
            faceExtent(60,false,{.target=2},portrait,1920,1080)!=edge) return 105;
        portrait.thinArm=0;
        if (faceExtent(60,false,{},portrait,1920,1080)!=edge ||
            faceExtent(60,false,{},portrait,960,540)!=288) return 106;
        portrait.waist=70;
        if (faceExtent(60,false,{},portrait,1920,1080)!=edge) return 107;
        ShapeSettings automatic{.smallFace=65};
        if (faceExtent(60,false,{},automatic)!=288 || faceExtent(61,false,{},{})!=288 ||
            faceExtent(30,false,{},automatic)!=edge || faceExtent(120,false,{},automatic)!=256 ||
            faceExtent(60,true,{},automatic)!=edge || faceExtent(60,false,{.target=1},automatic)!=edge ||
            faceExtent(60,false,{.count=1},automatic)!=edge || faceExtent(60,false,{},body)!=edge ||
            faceExtent(60,false,{},{.smallHead=60})!=edge || faceExtent(60,false,{},{.globalSkin=1})!=edge)
            return 91;
        if (!bodyGeometryOnly(neutral,body) || bodyGeometryOnly(neutral+1,body) ||
            bodyGeometryOnly(neutral+(40LL<<24),body) ||
            bodyGeometryOnly(neutral,ShapeSettings{.smallFace=5,.waist=40}) ||
            bodyGeometryOnly(neutral,ShapeSettings{.smallHead=5,.waist=40}) ||
            bodyGeometryOnly(neutral,ShapeSettings{.smooth=30})) return 58;
        if (!canTrackBetweenDetections(false,{},body) || canTrackBetweenDetections(true,{},body) ||
            canTrackBetweenDetections(false,Edits{.target=1},body) ||
            canTrackBetweenDetections(false,{},ShapeSettings{.smooth=30}) ||
            canTrackBetweenDetections(false,{},ShapeSettings{.white=30}) ||
            canTrackBetweenDetections(false,{},ShapeSettings{.smallHead=30})) return 48;
    }
    // Hold faster frames until a common presentation phase. Keep one
    // frame of work at most, even when the callback itself arrived late.
    PresentationDelay delay;
    const auto first=delay.target(1,30.,100000);
    const auto second=delay.target(1,30.,136000);
    if (first<118000 || first>125000 || second-first!=33333) return 52;
    if (delay.target(1,30.,900000)!=first+800000) return 53;
    if (delay.target(2,30.,931000)!=first+831000) return 54;
    if (delay.target(2,0.,958000)!=958000 || delay.target(2,120.,970000)>976000) return 55;
    if (delay.target(0,30.,980000)!=980000 || delay.target(2,NAN,990000)!=990000) return 56;
    if (delay.target(2,24.,1000000)>1025000 || delay.target(2,60.,1100000)>1112000) return 57;
    // Keep the initial live hold below half a frame at 45 and 60 Hz.
    if (delay.target(3,45.,1200000)>1211100 || delay.target(3,60.,1300000)>1308300 ||
        delay.target(3,90.,1400000)>1403900 || delay.target(3,120.,1500000)>1502900) return 80;
    // A 19 ms decoded job can still yield the detector within the normal
    // 30 Hz live hold. Do not add this allowance to short frame periods.
    if (PresentationDelay::handoffBudget(30.)<19000 || PresentationDelay::handoffBudget(30.)>first-100000 ||
        PresentationDelay::handoffBudget(15.)>24000 || PresentationDelay::handoffBudget(60.)>8333 ||
        PresentationDelay::handoffBudget(120.)>4166 || PresentationDelay::handoffBudget(NAN)!=4000) return 91;
    // Preparing the first decoded pose needs a fresh measurement. The
    // decoder can use a one-time wait, ordinary presentation cannot.
    if (PresentationDelay::decodedBudget(60.,0)<28000 ||
        PresentationDelay::decodedBudget(60.,0)>34000 ||
        PresentationDelay::decodedBudget(50.,0)!=26000 ||
        PresentationDelay::decodedBudget(60.,1)<17000 ||
        PresentationDelay::decodedBudget(60.,3)>19000 ||
        PresentationDelay::decodedBudget(60.,5)>16666 ||
        PresentationDelay::decodedBudget(120.,0)!=PresentationDelay::handoffBudget(120.) ||
        PresentationDelay::decodedBudget(30.,0)!=PresentationDelay::handoffBudget(30.)) return 92;
    // After the fourth live-to-decoded callback a single slow fit
    // should still have time to finish inside one frame interval.
    if (PresentationDelay::decodedBudget(60.,4)<14500 ||
        PresentationDelay::decodedBudget(60.,9)>16666 ||
        PresentationDelay::decodedBudget(60.,10)!=PresentationDelay::handoffBudget(60.) ||
        PresentationDelay::decodedBudget(50.,4)!=PresentationDelay::handoffBudget(50.)) return 93;
    Cadence cadence;
    if (cadence.rate(1,120.,false,1000)!=120 || cadence.rate(1,120.,true,1500)) return 44;
    for (int i=0;i<12;++i) cadence.rate(1,0,false,2000+8333*i);
    if (cadence.rate(1,0,false,102000)<110 || cadence.rate(2,0,false,120000)) return 45;
    if (cadence.rate(2,30.,false,153333) || cadence.rate(2,60.,false,170000)!=60) return 46;
    // 166666 DirectShow ticks still mean a 60 Hz source. Preserve
    // fractional rates that actually exceed the nominal cadence.
    if (cadence.rate(3,1e7/166666,false,181000)!=60 ||
        cadence.rate(3,60.5,false,199000)!=61) return 118;
    if (faceExtent(60,false,{},{},1920,1080)!=edge ||
        faceExtent(60,false,{},{},720,1280)!=288) return 119;
    // During a handoff there is no padding target to restore a known slow
    // rate. The last live frame still needs the source's inference budget.
    if (cadence.rate(2,30.01,false,203333,true)!=31 ||
        cadence.rate(2,29.97,false,236666,true)!=30 ||
        cadence.rate(2,29.97,true,270000,true)!=0 ||
        cadence.rate(2,0,false,303333,true)!=0 ||
        cadence.rate(2,60,false,320000,true)!=60) return 96;
    if (presentationBudget(120,false)>6800 || presentationBudget(60,false)>12000 ||
        presentationBudget(30,false)!=28333 || presentationBudget(24,false)!=33000 ||
        presentationBudget(0,false)!=24000 || presentationBudget(120,true)!=75000) return 47;
    // At 30 Hz the full pose can consume 26 ms after a 3 ms readback.
    // Allow the current job to finish even when the clock rounds to 31.
    if (presentationBudget(31,false,true)<29000 || presentationBudget(30,false,true)>30000 ||
        presentationBudget(31,false,true)>900000/31) return 94;
    // Combined live rendering must allow for readback plus the current
    // measurement. Leave at least 12% of a frame to the renderer.
    for (LONG fps:{55L,59L,60L,61L,65L}) {
        auto budget=presentationBudget(fps,false,true);
        if (budget<=12000 || budget>14500 || budget>880000/fps ||
            presentationBudget(fps,true,true)!=75000) return 108;
    }
    for (LONG fps:{0L,24L,40L,54L,66L,120L})
        if (presentationBudget(fps,false,true)!=presentationBudget(fps,false) ||
            presentationBudget(fps,true,true)!=presentationBudget(fps,true)) return 95;
    auto mem=std::make_unique<Channel>();
    mem->width=384; mem->height=216; mem->frame=13;
    mem->command=55LL|(1LL<<41); mem->done=12; mem->state=Ready;
    if (mem->matches(13,mem->command)) return 4;
    mem->done=13;
    if (!mem->matches(13,mem->command) || mem->matches(13,5) || mem->matches(12,mem->command)) return 5;
    mem->control.revision=-2;
    mem->prior.revision=1;
    mem->priorShape.waist=43;
    mem->priorShape.light={100,-100,-10};
    unsigned packed=0;
    memcpy(&packed,&mem->priorShape.globalSkin,sizeof packed);
    if (packed!=0xf69c6400U || !mem->priorShape.valid()) return 98;
    if (!mem->freeze(mem->command) || mem->jobShape.waist!=43 || mem->jobShape.light.enabled()) return 36;
    EditControl controls{};
    pottrace::beauty::ShapeSettings displayed{};
    if (!mem->snapshot(mem->command,controls,displayed) || displayed.light!=mem->priorShape.light ||
        mem->jobShape.light.enabled() || mem->snapshot(mem->command+1,controls,displayed)) return 99;
    // A drag can publish the next command during inference. Always use
    // its complete screen settings, but do not grade a compare or clear.
    auto initialCommand=mem->command;
    mem->command=neutralLook|(1LL<<revisionShift);
    if (portraitCommand(*mem,controls,displayed)!=mem->command || displayed.light.fill!=100) return 100;
    mem->control.revision=2;
    mem->command=neutralLook|(2LL<<revisionShift);
    mem->shape.light={-45,20,0};
    if (portraitCommand(*mem,controls,displayed)!=mem->command || displayed.light.fill!=-45) return 101;
    mem->control.compare=1;
    if (portraitCommand(*mem,controls,displayed)) return 102;
    mem->control.compare=0;
    mem->clear=1;
    if (portraitCommand(*mem,controls,displayed)) return 103;
    mem->clear=0;
    mem->command=2LL<<revisionShift;
    if (portraitCommand(*mem,controls,displayed)) return 104;
    mem->command=initialCommand;
    mem->control.revision=-2;
    mem->shape={};
    mem->prior.revision=2;
    if (mem->freeze(mem->command)) return 37;
    if (mem->prerender || mem->buffer.tick || mem->buffer.mode) return 38;
    {
        Handle idle(CreateEventW(nullptr,TRUE,TRUE,nullptr));
        if (!idle.h) return 63;
        {
            RenderLease a(*mem,idle.h);
            { RenderLease b(*mem,idle.h); if (!a.held || b.held) return 60; }
            if (WaitForSingleObject(idle.h,0)!=WAIT_TIMEOUT) return 64;
        }
        if (WaitForSingleObject(idle.h,0)!=WAIT_OBJECT_0) return 65;
    }
    if (mem->renderWriter!=0) return 61;
    mem->prerender=1;
    mem->buffer.publish(mem->command,2,50,3,100);
    if (!mem->buffer.tick || mem->buffer.command!=mem->command || mem->buffer.reserveMs!=50 ||
        mem->buffer.renderedFrames!=3 || mem->buffer.analysisMs!=100 || mem->buffer.mode!=2) return 39;
    mem->buffer.unsupported(mem->command);
    if (mem->buffer.mode!=4 || !mem->buffer.tick || mem->buffer.command!=mem->command ||
        mem->buffer.reserveMs || mem->buffer.renderedFrames || mem->buffer.analysisMs) return 62;
    if (missingResult(false)!=Expired || missingResult(true)!=Failed) return 40;
    {
        Receipt sample{};
        sample.fps=30;
        sample.segment=1;
        if (sample.workMs()!=26) return 96;
        sample.observed=1000;
        if (!sample.samePresentation(975) || sample.samePresentation(960) ||
            sample.samePresentation(0) || sample.samePresentation(1001)) return 99;
        sample.segment=-1;
        if (sample.samePresentation(975)) return 100;
        if (sample.workMs()<=26 || sample.workMs()>32) return 97;
        sample.fps=60;
        if (sample.workMs()!=22) return 98;
    }
    mem->ticket={};
    mem->ticket.offered=13;
    mem->ticket.view=9;
    if (mem->ticket.accepted(13)) return 32;
    mem->ticket.confirm(12);
    if (mem->ticket.accepted(13)) return 33;
    mem->ticket.confirm(13);
    if (!mem->ticket.accepted(13) || mem->ticket.accepted(12)) return 34;
    mem->ticket.offered=14;
    if (mem->ticket.accepted(13)) return 35;
    mem->state=Busy;
    if (mem->matches(13,mem->command)) return 6;
    if (!validSize(384,216) || validSize(385,384) || validSize(0,30)) return 7;
    auto onlyMesh=decode((9LL<<41)|meshFlag|(neutralLook));
    if (!onlyMesh || *onlyMesh!=pottrace::beauty::Settings{0,0,0,true} || decode(meshFlag)) return 8;
    mem->meshCount=1;
    mem->letters.visible[0]='B';
    mem->letters.selected='A';
    mem->meshes[0][467]={40,110};
    mem->clearMeshes();
    if (mem->meshCount || mem->meshes[0][467].x || mem->letters.visible[0] || mem->letters.selected) return 9;
    // Invert the actual packed shader sample, including the texel center
    // convention, the green selector and non-square analysis dimensions.
    std::fill_n(mem->regions,384*216,pack({1,1,.035f,-.035f}));
    auto jaw=displayPoint({192,108},*mem,384,216,{0,0,0,true,false,50,0});
    if (std::abs(jaw.x-185.28f)>.001f || std::abs(jaw.y-111.78f)>.001f) return 10;
    auto unchanged=displayPoint({192,108},*mem,384,216,{0,0,0,true,false,0,100});
    if (unchanged.x!=192 || unchanged.y!=108) return 11;
    std::fill_n(mem->regions,384*216,pack({1,-1,0,0}));
    for (int y=0;y<216;++y)
        mem->regions[y*384+192]=pack({1,-1,.035f/127,0});
    auto eye=displayPoint({192,108},*mem,384,216,{0,0,0,true,false,0,100});
    if (std::abs(eye.x+(eye.x-191.5f)*384*.035f/127-192)>.001f || eye.y!=108) return 12;
    std::cout << "Face channel bounds, packing, late reply and command supersession passed\n";
}
