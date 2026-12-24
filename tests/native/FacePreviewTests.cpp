#include "FaceMesh.h"
#include "../../native/PotTrace.Mpv/Surface.h"
#include <iostream>
using namespace pottrace::beauty::preview;
int main() {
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
    auto command = decode(55LL | 6LL<<7 | 38LL<<14 | 44LL<<21 | 80LL<<28 | 17LL<<36);
    if (!command || command->smooth!=55 || command->brighten!=6 || command->warmth!=-12 ||
        command->slim!=44 || command->eyes!=80 || !command->precise) return 1;
    if (decode(18LL<<36) || decode(127LL | (3LL<<36)) || decode(1LL)) return 2;
    if (pack({})!=0x80008080 || pack({1,-1,.035f,-.035f})!=0x01ff01ff ||
        pack({.5f,1,-.035f,.035f})!=0xff80ff01) return 3;
    {
        using namespace pottrace::beauty;
        ShapeSettings body{};
        body.waist=40;
        Receipt receipt{};
        if(receipt.supportsWarp(body,LONG(ShapeStatus::NoLegs)))return 81;
        receipt.subject.leftEye.x=45;
        if(receipt.supportsWarp(body,LONG(ShapeStatus::NoPose)))return 82;
        receipt.subject.rightEye.x=75;
        if(!receipt.supportsWarp(body,LONG(ShapeStatus::NoPose)) ||
           !receipt.supportsWarp(body,LONG(ShapeStatus::NoLegs)))return 83;
        receipt.subject={};
        if(!receipt.supportsWarp(body,LONG(ShapeStatus::Applied)) ||
           receipt.supportsWarp({},LONG(ShapeStatus::Applied)))return 84;
        const LONG64 neutral=50LL<<14;
        // A very short Map timeout can starve analysis for the whole movie.
        // Afford one longer read on repeat failures, not a wait on every frame.
        ReadbackRecovery recovery;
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
        if (!bodyGeometryOnly(neutral,body) || bodyGeometryOnly(neutral|1,body) ||
            bodyGeometryOnly(neutral|(40LL<<21),body) ||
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
    Cadence cadence;
    if (cadence.rate(1,120.,false,1000)!=120 || cadence.rate(1,120.,true,1500)) return 44;
    for (int i=0;i<12;++i) cadence.rate(1,0,false,2000+8333*i);
    if (cadence.rate(1,0,false,102000)<110 || cadence.rate(2,0,false,120000)) return 45;
    if (cadence.rate(2,30.,false,153333) || cadence.rate(2,60.,false,170000)!=60) return 46;
    if (presentationBudget(120,false)>6800 || presentationBudget(60,false)>12000 ||
        presentationBudget(30,false)!=28333 || presentationBudget(24,false)!=33000 ||
        presentationBudget(0,false)!=24000 || presentationBudget(120,true)!=75000) return 47;
    auto mem=std::make_unique<Channel>();
    mem->width=384; mem->height=216; mem->frame=13;
    mem->command=55LL|(1LL<<36); mem->done=12; mem->state=Ready;
    if (mem->matches(13,mem->command)) return 4;
    mem->done=13;
    if (!mem->matches(13,mem->command) || mem->matches(13,5) || mem->matches(12,mem->command)) return 5;
    mem->control.revision=-2;
    mem->prior.revision=1;
    mem->priorShape.waist=43;
    if (!mem->freeze(mem->command) || mem->jobShape.waist!=43) return 36;
    mem->prior.revision=2;
    if (mem->freeze(mem->command)) return 37;
    if (mem->prerender || mem->buffer.tick || mem->buffer.mode) return 38;
    {
        RenderLease a(*mem);
        RenderLease b(*mem);
        if (!a.held || b.held) return 60;
    }
    if (mem->renderWriter!=0) return 61;
    mem->prerender=1;
    mem->buffer.publish(mem->command,2,50,3,100);
    if (!mem->buffer.tick || mem->buffer.command!=mem->command || mem->buffer.reserveMs!=50 ||
        mem->buffer.renderedFrames!=3 || mem->buffer.analysisMs!=100 || mem->buffer.mode!=2) return 39;
    if (missingResult(false)!=Expired || missingResult(true)!=Failed) return 40;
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
    auto onlyMesh=decode((9LL<<36)|meshFlag|(50LL<<14));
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
