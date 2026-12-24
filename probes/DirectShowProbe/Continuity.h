#pragma once
// Passive observer for two synthetic translation fixtures. No feedback to
// detection, frame selection or delivery. Only aggregates leave this process.
#include <windows.h>
#include <cstdint>
#include <vector>
#include <string>

namespace continuity {
struct Trace {
    struct Row {
        int64_t epoch, number, left, energy, variation, raw, mx, my, samples, future, stabilized, symmetric;
    };
    struct Data { LONG count, body; Row rows[4096]; };
    struct Point { int16_t input, effect; };
    Data* data{};
    std::vector<Point> previous;
    Trace(const Trace&)=delete;
    Trace& operator=(const Trace&)=delete;
    Trace() {
        wchar_t key[34]{};
        if (GetEnvironmentVariableW(L"POTTRACE_CONTINUITY",key,34)!=32 ||
            wcsspn(key,L"0123456789abcdef")!=32) return;
        auto name=std::wstring(L"Local\\PotTrace.Continuity.")+key;
        if (auto handle=OpenFileMappingW(FILE_MAP_WRITE,FALSE,name.c_str())) {
            data=static_cast<Data*>(MapViewOfFile(handle,FILE_MAP_WRITE,0,0,sizeof(Data)));
            CloseHandle(handle);
        }
    }
    ~Trace() {
        if (data) UnmapViewOfFile(data);
        if (!previous.empty()) SecureZeroMemory(previous.data(),previous.size()*sizeof(Point));
    }
    // Stride and crop are relative to the marker, independent of the model.
    // Reject even a single different input sample after integer translation.
    void observe(int64_t epoch,int64_t number,const uint8_t* in,const uint8_t* out,bool rgb,
                 unsigned future,unsigned stabilized,bool symmetric=false) {
        if (!data) return;
        const auto index=InterlockedCompareExchange(&data->count,0,0);
        if (index<0 || index>=4096) return;
        const bool body=data->body!=0;
        const int w=rgb?640:1920, h=rgb?360:1080;
        int left=-1;
        if (rgb) {
            for (int x=0;x<148;++x) {
                auto p=in+(12*w+x)*4;
                if (p[1]>210 && p[0]<40 && p[2]<40) { left=x; break; }
            }
        } else {
            auto uv=in+w*h+w*(body?96:76);
            for (int x=0;x<240;++x) {
                if (uv[x]<70 && uv[x+w/2]<55 && uv[x+14]<70 && uv[x+w/2+14]<55) {left=x*2;break;}
            }
        }
        Row r{epoch,number,left};
        r.future=future;
        r.stabilized=stabilized;
        r.symmetric=symmetric;
        const int step=rgb?1:4, offset=rgb?0:110;
        const int width=rgb?480:(body?1120:1280), height=rgb?320:(body?784:864);
        const int top=rgb?20:(body?148:108);
        if (left>=0 && left+offset+width<=w) {
            previous.resize(width/step*(height/step));
            for (int y=0;y<height;y+=step) {
                int at=(y+top)*w+left+offset;
                for (int x=0;x<width;x+=step) {
                    int k=rgb?(at+x)*4+1:at+x;
                    int raw=in[k], change=int(out[k])-raw, a=std::abs(change);
                    auto& old=previous[size_t(r.samples++)];
                    r.energy+=a;
                    r.mx+=x*a;
                    r.my+=y*a;
                    r.variation+=std::abs(change-old.effect);
                    r.raw+=std::abs(raw-old.input);
                    old={int16_t(raw),int16_t(change)};
                }
            }
        } else r.left=-1;
        data->rows[index]=r;
        InterlockedIncrement(&data->count);
    }
};
}
