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
    auto mem=std::make_unique<Channel>();
    mem->width=384; mem->height=216; mem->frame=13;
    mem->command=55LL|(1LL<<36); mem->done=12; mem->state=Ready;
    if (mem->matches(13,mem->command)) return 4;
    mem->done=13;
    if (!mem->matches(13,mem->command) || mem->matches(13,5) || mem->matches(12,mem->command)) return 5;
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
