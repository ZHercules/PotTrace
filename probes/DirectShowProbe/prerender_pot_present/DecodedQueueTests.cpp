#include "Deliver.h"
#include <memory>
#include <vector>
#include <cstdio>

using namespace decoded;
int main() {
    auto q=std::make_unique<Queue>();
    auto source=std::make_unique<BYTE[]>(nvSize);
    source[100]=51;
    // A disabled command or a stale segment must not even offer an input.
    q->generation=8;
    q->offer(8,0,source.get(),nullptr);
    q->enabled=1;
    q->offer(7,0,source.get(),nullptr);
    if (q->serial || q->submitted) return 1;
    // A cold model must not leave a backlog of expired pictures. Keep
    // the original stream serial, including every unmodified startup frame.
    for(unsigned i=0;i<2*slots;++i) q->offer(8,i,source.get(),nullptr);
    if(q->submitted || q->overflow || q->serial!=2*slots)return 6;
    q->started=1;
    q->offer(8,17,source.get(),nullptr);
    source[100]=45;
    auto& first=q->frames[1];
    if (q->submitted!=1 || first.state!=Pending || first.nv12[100]!=51 ||
        first.serial!=2*slots+1 || first.pts!=17 || first.command!=1 || first.generation!=8) return 2;
    // A full worker queue cannot block the graph or replace a held sample.
    for (unsigned i=0;i<slots;++i) q->offer(8,18+i,source.get(),nullptr);
    if (q->overflow!=1 || first.pts!=17 || first.nv12[100]!=51) return 3;
    if (q->successor(first)!=&q->frames[2]) return 7;
    if(q->canWait(first))return 13;
    q->presented=first.serial-6;
    if(!q->canWait(first))return 14;
    q->presented=first.serial-3;
    if(q->canWait(first))return 15;
    q->observeReserve(1);
    q->presented=first.serial-5;
    if(q->canWait(first))return 16;
    for(int i=0;i<40;++i)q->observeReserve(6);
    if(!q->canWait(first))return 17;
    auto& other=q->frames[2];
    other.state=Filling;
    if(q->successor(first))return 8;
    other.state=Pending; ++other.command;
    if(q->successor(first))return 9;
    --other.command; ++other.generation;
    if(q->successor(first))return 10;
    --other.generation; other.pts=first.pts;
    if(q->successor(first))return 11;
    other.pts+=10000000;
    if(q->successor(first))return 12;
    // Compare every byte including the final alpha, irrespective of pitch.
    constexpr UINT pitch=width*4+64;
    std::vector<BYTE> pitched(height*pitch);
    D3D11_MAPPED_SUBRESOURCE pixels{pitched.data(),pitch,0};
    pitched[width*4]=255;
    if (!matches(pixels,first.original)) return 4;
    pitched[(height-1)*pitch+width*4-1]=1;
    if (matches(pixels,first.original)) return 5;
    puts("Decoded queue, full-frame identity and pitch checks passed");
    return 0;
}
