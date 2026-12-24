#include "Samples.h"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"failed line %d\n",__LINE__); return 1; } } while(0)
int main() {
    using namespace pottrace::mpv;
    SnapshotGate gate;
    int count=0;
    auto offer=[&](Sample point){gate.offer(point,[&](Sample){++count;});};
    offer({0,0,1,"MediaOpened","Playing"});
    for(int i=1;i<=19;i++)offer({i*100,i*100,1,"Snapshot","Playing"});
    long long beforeSeek=0;
    gate.offer({2000,20000,1,"Seeked","Playing"},[&](Sample p){if(p.kind=="Snapshot")beforeSeek=p.position;});
    CHECK(beforeSeek==1900 && count<=10);
    offer({2100,20100,1,"Paused","Paused"});
    count=0;
    for(int i=1;i<=31;i++)offer({2100+i*100,20100,1,"Snapshot","Paused"});
    CHECK(count==3);
    gate=SnapshotGate{};
    offer({5300,0,1,"MediaOpened","Playing"});
    CHECK(count==4);
    Sampler s;
    // A queue entry alone must not create any session.
    CHECK(!s.tick(10, 0, 1, false, false));
    CHECK(s.open(100,0,1,true).kind=="MediaOpened");
    CHECK(s.tick(300,0,1,true,false)->state=="Paused");
    CHECK(s.tick(500,0,1,false,false)->kind=="Resumed");
    CHECK(s.tick(700,200,2,false,false)->kind=="RateChanged");
    CHECK(s.tick(900,600,2,false,false)->state=="Playing");
    CHECK(s.tick(1100,600,2,false,true)->kind=="BufferingStarted");
    CHECK(s.tick(1300,600,2,false,false)->kind=="BufferingEnded");
    CHECK(s.tick(1350,0,2,false,false,true)->kind=="Seeked");
    CHECK(s.tick(1550,400,2,false,false)->state=="Playing");
    CHECK(s.tick(3650,4500,2,false,false)->gap);
    CHECK(s.close(3700,false)->kind=="MediaClosed");
    CHECK(!s.close(3701,true));
    CHECK(s.open(4000,100,1,false).state=="Playing");
    CHECK(s.tick(4300,8000,1,false,false)->kind=="PositionDiscontinuity");
    CHECK(s.tick(4500,8100,1,true,false)->kind=="Paused");
    CHECK(s.close(4600,true)->kind=="Completed");
}
