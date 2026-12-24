#include "PotReserve.h"
#include <stdexcept>
using namespace pottrace::beauty::potqueue;
void require(bool ok) { if(!ok)throw std::runtime_error("PotPlayer queue invariant"); }
int main(){
    auto hd=layout(1920,1080,60);
    auto burst=layout(1920,1080,120);
    require(fits(burst,0,37) && fits(burst,9,37) && fits(burst,30,4));
    require(!fits(burst,burst.ceiling+2,1) && !fits(burst,0,80));
    require(!fits({},0,1));
    require(rate(83333)==120 && rate(666667)==15 && !rate(83332));
    require(rate(166667)==60 && rate(166833)<60 && rate(166833)>59.9);
    require(hd.goal>=11 && hd.bytes<=240ull*1024*1024);
    for (auto fps:{72.,90.,119.88,120.}) {
        auto high=layout(1920,1080,fps);
        require(high.goal==unsigned(std::ceil(fps*.25)) && high.ceiling>=high.goal+3);
        require(high.bytes<=544*MiB);
        require(poolSlots(high,fps)>=high.goal+6);
        require(deliveryDepth(high,high.goal,fps)==high.goal+3);
        auto tight=layout(1920,1080,fps,240*MiB);
        require(tight.bytes<=240*MiB && tight.goal==hd.goal);
        require(deliveryDepth(tight,tight.goal,fps)<=tight.ceiling);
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
    Phase prior{};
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
    require(!prior.recoveryLead(1100,1108,1125,120,3,0,true));
    require(!prior.rebuilding(1000,1150,1160));
    require(!prior.rebuilding(1000,1000,1110));
    require(!prior.rebuilding(1000,1100,999));
    require(!prior.adjacent(2,-8,17));
    prior.confirm(1,-8);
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
    require(!prior.refilling(1000,1450,1460,60,2,0));
    require(!prior.refilling(1000,1450,1550,120,2,0));
    require(!prior.refilling(1000,1990,2000,120,2,0));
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
    require(cadence.adjacent(14,2,9) && !cadence.adjacent(14,-5,9));
    require(layout(640,360,60).goal>=15 && layout(640,360,120).goal>=30);
    require(!layout(640,360,60,524288).goal);
    require(!layout(641,360,60).goal && !layout(3840,2160,60).goal);
    auto s=stamp(10000000,200000,8000000,1000);
    require(s.due==1200 && s.safe(1190) && !s.safe(970) && !s.safe(1510));
    require(!stamp(0,200000,INT64_MIN,2000).due);
    require(!stamp(INT64_MAX,200000,8000000,2000).due);
    require(!stamp(10000000,200000,0,2000).due);
    require(!stamp(500000,200000,9000000,2000).due);
    // Run can put the segment origin in the near future after a seek.
    auto future=stamp(500000,200000,-1000000,2000);
    require(future.due==2150 && !future.safe(2000) && future.safe(2150));
    require(!stamp(500000,200000,-2500001,2000).due);
    require(!stamp(INT64_MAX,200000,-1,2000).due);
    require(!stamp(9500001,200000,-1,2000).due);
    require(!stamp(400000,0,400000,1000).due);
    require(sequential(100000,166667,266665) && !sequential(100000,166667,1));
    require(!sequential(100000,166667,5000000));
}
