#include "PotReserve.h"
#include "OriginalFrame.h"
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <vector>
using namespace pottrace::beauty::potqueue;
void require(bool ok,std::source_location site=std::source_location::current()) {
    if(!ok){std::fprintf(stderr,"PotPlayer queue invariant at line %u\n",site.line());std::exit(1);}
}
int main(){
    {
        // D3D readback can have row padding, and video widths need not
        // be multiples of a vector. Check the last pixel and alpha too.
        OriginalFrame original;
        for(unsigned width:{160u,162u,174u,1920u}) {
            constexpr unsigned height=6;
            const auto pitch=4*width+36;
            std::vector<unsigned char> pixels(pitch*height,79),line(width*4);
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
                auto pixel=pixels.data()+y*pitch+4*x;
                pixel[0]=uint8_t(21*y+x*71);
                pixel[1]=uint8_t(x*y*13);
                pixel[2]=uint8_t(255-x);
                pixel[3]=width==162?0:width==174?137:255;
            }
            original.capture(pixels.data(),pitch,width,height);
            require(original.bytes()<=3*width*height);
            pixels[pitch-1]^=1;
            require(original.matches(pixels.data(),pitch,width,height));
            require(!original.matches(pixels.data(),pitch,width-2,height));
            require(!original.matches(pixels.data(),4*width-1,width,height));
            OriginalFrame other;
            original.swap(other);
            require(original.empty() && other.matches(pixels.data(),pitch,width,height));
            original.swap(other);
            for(unsigned y=0;y<height;++y)
                require(!std::memcmp(original.row(y,line.data()),pixels.data()+y*pitch,width*4));
            for(unsigned x:{0u,3u,5u,8u,11u,12u,15u,16u,width-1})for(unsigned c=0;c<4;++c){
                auto& b=pixels[(height-1)*pitch+4*x+c];
                b^=1;
                require(!original.matches(pixels.data(),pitch,width,height));
                b^=1;
            }
            pixels[4*width-1]^=1;
            original.capture(pixels.data(),pitch,width,height);
            require(original.matches(pixels.data(),pitch,width,height));
            require(!std::memcmp(original.row(0,line.data()),pixels.data(),width*4));
            pixels[4*width-1]^=1;
            require(!original.matches(pixels.data(),pitch,width,height));
        }
    }
    {
        std::vector<uint8_t> nv12;
        constexpr unsigned w=160,h=90,stride=w+12;
        std::vector<uint8_t> padded(stride*(h+h/2),0xcd),tight(w*(h+h/2));
        for(unsigned y=0;y<h+h/2;++y)for(unsigned x=0;x<w;++x)
            padded[y*stride+x]=tight[y*w+x]=uint8_t(x*11+y*7);
        copyInput(nv12,padded.data(),w,h,stride);
        require(nv12==tight);
        auto* previous=nv12.data();
        std::fill(nv12.begin(),nv12.end(),uint8_t{});
        copyInput(nv12,tight.data(),w,h,w);
        require(nv12==tight && previous==nv12.data());
    }
    Prefetch next{42,288};
    require(next.matches(42,288) && !next.matches(42,384) && !next.matches(43,288));
    require(!Prefetch{}.matches(0,0));
    require(Prefetch::eligible(59.94,41,42,false) && Prefetch::eligible(60,41,42,false));
    require(Prefetch::eligible(30,41,42,false) && !Prefetch::eligible(120,41,42,false));
    require(!Prefetch::eligible(60,41,43,false) && !Prefetch::eligible(60,41,42,true));
    require(!Prefetch::eligible(60,41,0,false));
    auto hd=layout(1920,1080,60);
    // The decoder pool is already charged by Windows at activation.
    const auto post=availableForReserve(14000*MiB,10454*MiB,true);
    require(layout(1920,1080,60,post).goal==120 && post<=4096*MiB);
    require(layout(1920,1080,60,availableForReserve(5000*MiB,5000*MiB,true)).goal<120);
    // Input expansion must follow completed fits. Slow startup cannot
    // request four seconds of raw frames while still waiting to split.
    require(growDepth(hd,60,18,0)==18 && growDepth(hd,60,18,10)==20);
    require(growDepth(hd,60,241,240)==243 && growDepth(hd,60,243,90)==243);
    require(milliseconds(39999840)==4000 && milliseconds(19999920)==2000);
    // If the next result is near due, do not wait for a future fit.
    require(needsDraw(hd,60,2,1,40) && needsDraw(hd,60,14,13,250));
    require(!needsDraw(hd,60,121,120,2000) && !needsDraw(hd,60,20,2,350));
    Horizon filled{1};
    for(unsigned i=2;i<=121;++i)filled.add(i,166667,true,true);
    for(unsigned i=122;i<=241;++i)filled.add(i,166667,false,false);
    require(filled.rendered==120 && filled.ready/10000==2000 && filled.analyzed/10000==4000);
    filled.add(243,166667,true,true);
    filled.add(244,166667,true,true);
    require(filled.analyzed/10000==4000);
    Horizon revised{1};
    revised.add(2,166667,false,true);
    revised.add(3,166667,true,true);
    require(revised.ready==0 && revised.rendered==0 && revised.analyzed==333334);
    // An isolated extended frame at a join retains its real PTS. A
    // sustained change still renegotiates the queue.
    unsigned irregular=0;
    require(acceptInterval(60,380208,irregular));
    require(acceptInterval(60,166667,irregular) && !irregular);
    require(acceptInterval(60,333333,irregular) && !acceptInterval(60,333333,irregular));
    require(!acceptInterval(60,0,irregular));
    auto burst=layout(1920,1080,120);
    require(fits(burst,0,37) && fits(burst,9,37) && fits(burst,30,4));
    require(!fits(burst,burst.ceiling+2,1) && !fits(burst,0,80));
    require(!fits({},0,1));
    require(rate(83333)==120 && rate(666667)==15 && !rate(83332));
    require(rate(166667)==60 && rate(166833)<60 && rate(166833)>59.9);
    // The four seconds include (rather than follow) two seconds of rendered frames.
    require(hd.goal==120 && hd.bytes<=4096*MiB && hd.overlap);
    auto exact=layout(1920,1080,60,hd.requiredBytes());
    auto lower=layout(1920,1080,60,hd.requiredBytes()-1);
    require(exact.people==240 && exact.paintPool==Budget::basePaintPool);
    require(lower.people==120 && lower.requiredBytes()<hd.requiredBytes());
    require(!layout(1920,1080,60,lower.requiredBytes()-1).people);
    require(deliveryDepth(hd,hd.goal)==243 && poolSlots(hd,60)==246);
    require(fits(hd,120,126) && !fits(hd,120,150));
    require(layout(1920,1080,59.94).goal==120);
    require(layout(1920,1080,50).goal==100);
    require(layout(1920,1080,24).goal==48);
    require(layout(1920,1080,59.94).overlap && !burst.overlap);
    auto normal=layout(1920,1080,30);
    require(normal.overlap && normal.goal==60 && normal.bytes<=2304*MiB && deliveryDepth(normal,normal.goal)==123);
    require(poolSlots(normal,30)==126 && layout(1920,1080,23.976).overlap);
    require(!layout(1920,1080,30,240*MiB).overlap);
    require(!Prefetch::eligible(50,41,42,false));
    auto small=layout(640,360,30);
    require(small.ceiling>=30 && poolSlots(small,30)>=small.goal+workSlots+graphSlots);
    auto limited=layout(1920,1080,60,240*MiB);
    require(!limited.overlap && limited.bytes<=240*MiB && limited.goal>=11 && limited.goal<hd.goal);
    require(deliveryDepth(limited,limited.goal)<=limited.ceiling);
    for (auto fps:{72.,90.,119.88,120.}) {
        auto high=layout(1920,1080,fps);
        require(high.goal==unsigned(std::ceil(fps*.25)) && high.ceiling>=high.goal+3);
        require(high.bytes<=544*MiB);
        require(poolSlots(high,fps)>=high.goal+6);
        require(deliveryDepth(high,high.goal)==high.goal+3);
        auto tight=layout(1920,1080,fps,240*MiB);
        require(tight.bytes<=240*MiB && tight.goal==limited.goal);
        require(deliveryDepth(tight,tight.goal)<=tight.ceiling);
    }
    unsigned char left[512]{},right[512]{};
    require(!changed(left,right,32,4).bytes());
    right[128+4]=1;right[384+124]=2;
    require(changed(left,right,32,4)==Crop{1,1,32,4});
    right[0]=1;
    require(changed(left,right,32,4).bytes()==512);
    uint32_t mask[64];
    std::fill_n(mask,64,0x80008080u);
    require(!bounds(mask,8,8,256,128).bytes());
    mask[27]^=1;
    auto region=bounds(mask,8,8,256,128);
    require(region.left<96 && region.right>128 && region.top<48 && region.bottom>64);
    mask[0]^=0x10000;
    mask[63]^=0x100;
    require(bounds(mask,8,8,256,128)==Crop{0,0,256,128});
    // A restored reserve can start ten frames ahead of the live playhead.
    // Only the last live frame releases the shared detector to the queue.
    const Stamp first{1352,34};
    // After unpausing the live detector may be acquiring the first
    // subject. A future-due decoded frame cannot cover that interval.
    require(Stamp{1352,17}.waitForLive(1000,false,false,60));
    require(!Stamp{1352,17}.waitForLive(1347,false,false,60));
    require(!first.waitForLive(1000,false,false,30) && first.waitForLive(1000,true,true,30));
    require(first.needsLive(1000,false) && first.needsLive(1340,true));
    require(!first.needsLive(1340,false) && !Stamp{}.needsLive(1000,true));
    require(first.handoff(1000)==Handoff::Live);
    require(first.handoff(1280)==Handoff::Live);
    require(first.handoff(1314)==Handoff::LastLive);
    require(first.handoff(1347)==Handoff::Decoded);
    require(first.handoff(1363)==Handoff::Decoded);
    require(Stamp{1352,17}.handoff(1330)==Handoff::LastLive);
    require(Stamp{1352,9}.handoff(1339)==Handoff::LastLive);
    require(Stamp{1352,9}.handoff(1347)==Handoff::Decoded);
    // A brief overload mid-playback must not restart a working tracker.
    Refill refill;
    require(!refill.protect(60,1000,995,984,1400));
    for(unsigned n=0;n<12;++n)refill.presented(8);
    require(!refill.protect(30,1000,995,984,1400));
    require(!refill.protect(60,1000,995,900,1400));
    require(!refill.protect(60,1000,995,984,1040));
    require(!refill.protect(60,1000,800,984,1400));
    require(!refill.protect(60,1000,995,984,1400,false));
    require(refill.protect(59.94,1000,995,984,1400));
    require(refill.protect(60,1030,995,1020,1400,false));
    require(refill.protect(60,1099,995,1080,1400));
    require(!refill.protect(60,1120,1110,1100,1400));
    for(unsigned n=0;n<40;++n)refill.presented(2);
    require(!refill.protect(60,1500,1490,1495,1950));
    for(unsigned n=0;n<12;++n)refill.presented(6);
    require(refill.protect(60,1900,1880,1890,2230));
    // Keep one chance to regain the lead after a confirmed handoff,
    // even if the mixed workload is initially too slow to save 6 frames.
    Refill warm;
    for(unsigned n=0;n<11;++n)warm.presented(0,true);
    require(!warm.protect(60,1000,995,984,1400));
    warm.presented(1,true);
    require(warm.protect(60,1017,1012,1001,1417));
    for(unsigned n=0;n<24;++n)warm.presented(1,true);
    require(!warm.protect(60,1450,1445,1434,1850));
    // Unsuccessful live work or empty shots cannot postpone recovery forever.
    require(extendPause(12800,13000,2500)==13550);
    require(extendPause(15800,16000,2500)==16000);
    require(extendPause(16001,16000,2500)==16000);
    Phase prior{};
    // Decoder creation can precede the first display by 550 ms. A run
    // of late pictures at handoff must not cancel an imminent recovery.
    for(int i=0;i<4;++i){
        auto now=1550+17*i;
        require(prior.protectHandoff(1550,now-16,now,now+500,60));
    }
    require(!prior.protectHandoff(1550,1590,1600,1620,60));
    require(!prior.protectHandoff(1550,1450,1600,2160,60));
    require(!prior.protectHandoff(1550,1750,1760,2310,60));
    require(!prior.protectHandoff(1550,1390,1400,1900,60));
    require(!prior.protectHandoff(1550,1590,1600,2160,120));
    require(prior.protectHandoff(1550,1570,1600,2150,30));
    require(!prior.protectHandoff(0,1570,1600,2150,30));
    require(deferRetry(2000,2500,1000));
    require(!deferRetry(2000,2500,awaitingRun));
    require(deferRetry(1010,2500,awaitingRun));
    require(!deferRetry(2500,2500,1000));
    // A completed rate transition can deliver the next segment after
    // Run, without an awaitingRun notice. Scope cooldown to its owner.
    require(!deferRetry(2000,2500,1000,22,23));
    require(deferRetry(2000,2500,1000,22,22));
    require(deferRetry(1010,2500,1000,22,23));
    require(deferRetry(2000,2500,1000,0,23));
    require(prior.rebuilding(1000,1080,1100));
    // Three failed current-picture matches with no full frame in
    // reserve must yield to live, not keep reclaiming the detector.
    require(leadExhausted(60,3,0) && leadExhausted(59.94,3,-16));
    require(!leadExhausted(60,2,0) && !leadExhausted(60,3,17));
    require(leadExhausted(30,4,5) && !leadExhausted(30,4,34));
    require(!leadExhausted(30,3,0) && !leadExhausted(120,3,0));
    require(deferRetry(5500,2500,1000,22,22,13000));
    require(!deferRetry(5500,2500,1000,22,23,13000));
    require(!deferRetry(5500,2500,awaitingRun,22,22,13000));
    require(!deferRetry(13000,2500,1000,22,22,13000));
    LiveHeadroom live;
    for (unsigned i=1;i<=60;++i)
        require(!live.ready(i*17,60,11000,true));
    for (unsigned i=61;i<=90;++i)
        require(live.ready(i*17,60,8300,true)==(i==90));
    require(!live.ready(1547,60,7000,false));
    require(!live.ready(1564,60,7000,true));
    require(!live.ready(1900,60,7000,true));
    require(!live.ready(1917,30,3000,true));
    require(!prior.behind(1100,1103,120) && !prior.behind(1100,1118,120));
    require(!prior.behind(1100,1098,120) && prior.behind(1100,1089,120));
    // The presentation thread is still waiting during the first few
    // frames. A just-due job can finish in its remaining budget.
    require(!prior.behind(1100,1107,120,true) && !prior.behind(1100,1099,120,true));
    require(prior.behind(1100,1095,120,true));
    require(prior.preview(true,1,1000,1039) && !prior.preview(true,2,1000,1001));
    require(!prior.preview(false,1,1000,1020) && !prior.preview(true,1,1000,1040));
    require(!prior.preview(true,1,1000,999));
    require(!prior.behind(1100,1103,30));
    // During high-rate re-entry the decoder can already have enough
    // work queued to resume with a full inference period in hand.
    require(prior.recoveryLead(1100,1097,1125,120,3,0,true)==1124);
    require(prior.recoveryLead(1100,1097,1116,120,3,0,true)==1112);
    require(!prior.recoveryLead(1100,1097,1105,120,3,0,true));
    require(!prior.recoveryLead(1100,1097,1125,120,1,0,true));
    require(!prior.recoveryLead(1100,1097,1125,60,3,2,true));
    // A 60 Hz mixed job can take longer than a period. Recover only
    // after a failed match, with two periods already decoded.
    require(prior.recoveryLead(1100,1097,1140,60,3,2,true)==1134);
    require(prior.recoveryLead(1100,1105,1140,59.94,3,1,false)==1134);
    require(!prior.recoveryLead(1100,1097,1140,60,3,0,true));
    // With the first decoded picture already committed, one delayed
    // callback must not discard the next two on-time originals.
    Phase opening;
    opening.confirm(1,0);
    require(!opening.recoveryLead(1100,1105,1200,60,2,1,false));
    require(opening.recoveryLead(1100,1080,1200,60,2,1,false)==1134);
    require(opening.recoveryLead(1100,1105,1200,60,2,2,false)==1134);
    opening.confirm(12,0);
    require(!opening.recoveryLead(1100,1102,1200,60,14,1,false));
    require(opening.recoveryLead(1100,1102,1200,60,15,1,false)==1134);
    unsigned attempts=0;
    require(opening.refillUntil(1000,1450,1460,60,15,0,0,attempts)==1475);
    require(opening.refillUntil(1000,1450,1460,60,13,0,0,attempts)==1469);
    attempts=4;
    require(opening.refillUntil(1000,1450,1460,60,15,0,0,attempts)==1469);
    opening.confirm(16,0);
    require(opening.recoveryLead(1100,1102,1200,60,17,1,false)==1134);
    require(!prior.recoveryLead(1100,1097,1140,60,1,2,true));
    require(!prior.recoveryLead(1100,1110,1140,60,3,2,true));
    require(!prior.recoveryLead(1100,1097,1140,30,3,2,true));
    require(prior.recoveryLead(1100,1097,1170,30,3,2,true)==1168);
    require(!prior.recoveryLead(1100,1108,1125,120,3,0,true));
    require(!prior.rebuilding(1000,1150,1160));
    require(!prior.rebuilding(1000,1000,1110));
    require(!prior.rebuilding(1000,1100,999));
    require(!prior.adjacent(2,-8,17));
    require(!prior.repaint(1,0,17));
    prior.confirm(1,-8);
    require(prior.repaint(1,0,17) && prior.repaint(1,16,17));
    require(!prior.repaint(1,-1,17) && !prior.repaint(1,17,17));
    require(!prior.repaint(2,4,17) && !prior.repaint(0,4,17));
    require(!prior.recoveryLead(1100,1097,1125,120,3,0,false));
    require(prior.recoveryLead(1100,1097,1125,120,3,2,false)==1124);
    require(prior.recoveryLead(1100,1104,1125,120,3,2,false)==1124);
    require(!prior.recoveryLead(1100,1104,1125,120,3,0,false));
    require(prior.refilling(1000,1450,1460,120,2,0));
    // After a miss a nonempty queue can consist entirely of old samples.
    // Never wait on an already-complete queue or on a sufficiently early lead.
    unsigned waits=0;
    require(prior.refillUntil(1000,1450,1460,120,4,1454,3,waits)>1460 && waits==1);
    require(!prior.refillUntil(1000,1450,1460,120,4,1454,4,waits) && waits==1);
    require(!prior.refillUntil(1000,1450,1460,120,4,1472,3,waits) && waits==1);
    require(!prior.refillUntil(1000,1450,1460,120,4,1200,3,waits) && waits==1);
    require(prior.refillUntil(1000,1450,1460,120,2,0,0,waits)<=1469 && waits==2);
    waits=12;
    require(!prior.refillUntil(1000,1450,1460,120,4,1454,3,waits) && waits==12);
    require(!prior.refilling(1000,1450,1460,120,1,0));
    require(!prior.refilling(1000,1450,1460,120,2,12));
    require(prior.refilling(1000,1450,1460,60,2,0));
    require(prior.refilling(1000,1450,1460,59.94,2,0));
    require(prior.refilling(1000,1450,1460,30,2,0));
    require(!prior.refilling(1000,1450,1460,30,1,0));
    require(!prior.refilling(1000,1450,1460,30,2,12));
    require(!prior.refilling(1000,1450,1460,20,2,0));
    require(!prior.refilling(1000,1450,1460,60,1,0));
    require(!prior.refilling(1000,1450,1550,120,2,0));
    require(!prior.refilling(1000,1990,2000,120,2,0));
    require(prior.refilling(1000,4988,5000,60,2,0));
    waits=0;
    require(prior.refillUntil(1000,4988,5000,30,4,4997,3,waits)==5016);
    require(!prior.refillUntil(1000,4988,5000,30,4,4997,4,waits));
    require(!prior.refilling(1000,4988,5000,60,2,12));
    require(!prior.refilling(1000,4800,5000,60,2,0));
    require(!prior.preview(true,1,1000,1005));
    require(!prior.behind(1100,1089,120));
    // Once a display match has failed, do not spend another detector
    // interval on a picture already past due when later inputs exist.
    require(prior.behind(1100,1095,120,false,1));
    require(!prior.behind(1100,1100,120,false,1));
    require(!prior.behind(1100,1104,120,false,3));
    require(!prior.behind(1100,1095,60,false,3));
    require(!prior.rebuilding(1000,1080,1100));
    require(prior.starting(1000,1080,1100) && !prior.starting(1000,1100,1160));
    require(!prior.behind(1100,1104,120,true) && !prior.behind(1100,1101,60,true));
    require(!prior.behind(1100,1102,120,true) && prior.behind(1100,1094,120,true));
    require(prior.adjacent(2,-7,17) && !prior.adjacent(3,-7,17) && !prior.adjacent(2,2,17));
    // Rounding -2.75 to -2 after every observation used to leave the
    // estimate permanently pinned to the first early presentation.
    Phase cadence{};
    cadence.confirm(1,-2);
    for(unsigned n=2;n<=10;++n)cadence.confirm(n,-5);
    require(cadence.adjacent(11,-6,9) && !cadence.adjacent(11,-1,9));
    require(!cadence.adjacent(12,-5,9));
    cadence.confirm(13,2);
    require(!cadence.repaint(10,3,9) && cadence.repaint(13,3,9));
    require(cadence.adjacent(14,2,9) && !cadence.adjacent(14,-5,9));
    require(layout(640,360,60).goal>=15 && layout(640,360,120).goal>=30);
    require(!layout(640,360,60,524288).goal);
    require(!layout(641,360,60).goal && !layout(3840,2160,60).goal);
    auto s=stamp(10000000,200000,8000000,1000);
    require(s.due==1200 && s.safe(1190) && !s.safe(970) && !s.safe(1510));
    require(!stamp(0,200000,INT64_MIN,2000).due);
    require(!stamp(INT64_MAX,200000,8000000,2000).due);
    require(stamp(40500000,166667,0,2000).due==6050);
    require(!stamp(500000,200000,9000000,2000).due);
    // Run can put the segment origin in the near future after a seek.
    auto future=stamp(500000,200000,-1000000,2000);
    require(future.due==2150 && !future.safe(2000) && future.safe(2150));
    require(!stamp(500000,200000,-2500001,2000).due);
    require(!stamp(INT64_MAX,200000,-1,2000).due);
    require(!stamp(50000001,200000,-1,2000).due && !stamp(40500000,166667,0,INT64_MAX-4000).due);
    require(!stamp(400000,0,400000,1000).due);
    require(sequential(100000,166667,266665) && !sequential(100000,166667,1));
    require(!sequential(100000,166667,5000000));
    bool splice=false;
    require(acceptSpacing(100000,166667,480208,60,splice) && splice);
    require(!acceptSpacing(480208,166667,860416,60,splice));
    require(acceptSpacing(480208,166667,646875,60,splice) && !splice);
    require(!acceptSpacing(100000,166667,5000000,60,splice));
    require(!acceptSpacing(100000,166667,90000,60,splice));
    require(!acceptSpacing(100000,83333,266666,120,splice));
}
