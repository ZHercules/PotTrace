#include "LookaheadWire.h"
#include <d3d11.h>
#include <d3d10.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wrl.h>
#include <algorithm>
#include <mutex>

// FaceHost also runs the independent current-frame path on Windows N. Keep
// its startup free of Media Foundation imports until this worker is invoked.
#pragma comment(lib,"delayimp.lib")

namespace pottrace::beauty::lookahead {
namespace {
using namespace Microsoft::WRL;
bool stopped(Wire& wire) {return InterlockedCompareExchange(&wire.stopped,0,0)!=0;}
int64_t position(Wire& wire) {return InterlockedCompareExchange64(&wire.mediaUs,0,0);}

// MF may seek and read from its own work queue. Serialize those operations
// without ever involving a player thread other than the source broker.
class Stream final:public RuntimeClass<RuntimeClassFlags<ClassicCom>,IStream> {
    Wire& wire_;
    std::mutex mutex_;
    int64_t cursor_{};
public:
    explicit Stream(Wire& wire):wire_(wire) {}
    STDMETHODIMP Read(void* data,ULONG size,ULONG* actual) override {
        if (!data && size) return STG_E_INVALIDPOINTER;
        std::lock_guard lock(mutex_);
        DWORD read=0;
        if (actual) *actual=0;
        while (read<size && cursor_<wire_.size) {
            if (stopped(wire_)) return E_ABORT;
            const auto amount=unsigned(std::min<int64_t>({wire_.size-cursor_,size-read,Wire::chunk}));
            wire_.offset=cursor_;
            wire_.count=amount;
            InterlockedExchange(&wire_.requested,1);
            if (WaitForSingleObject(wire_.readDone,3000)!=WAIT_OBJECT_0 || stopped(wire_)) return STG_E_READFAULT;
            memcpy(static_cast<unsigned char*>(data)+read,wire_.bytes,amount);
            cursor_+=amount;
            read+=amount;
            if (actual) *actual=read;
        }
        return read==size?S_OK:S_FALSE;
    }
    STDMETHODIMP Seek(LARGE_INTEGER delta,DWORD origin,ULARGE_INTEGER* out) override {
        std::lock_guard lock(mutex_);
        if (origin>STREAM_SEEK_END) return STG_E_INVALIDFUNCTION;
        const auto start=origin==STREAM_SEEK_SET?0:origin==STREAM_SEEK_END?wire_.size:cursor_;
        if (delta.QuadPart < -start || delta.QuadPart>wire_.size-start) return STG_E_SEEKERROR;
        cursor_=start+delta.QuadPart;
        if (out) out->QuadPart=cursor_;
        return S_OK;
    }
    STDMETHODIMP Stat(STATSTG* info,DWORD) override {
        if (!info) return STG_E_INVALIDPOINTER;
        *info={};
        info->type=STGTY_STREAM;
        info->grfMode=STGM_READ;
        info->cbSize.QuadPart=wire_.size;
        return S_OK;
    }
    STDMETHODIMP Write(const void*,ULONG,ULONG*) override {return STG_E_ACCESSDENIED;}
    STDMETHODIMP SetSize(ULARGE_INTEGER) override {return STG_E_ACCESSDENIED;}
    STDMETHODIMP CopyTo(IStream*,ULARGE_INTEGER,ULARGE_INTEGER*,ULARGE_INTEGER*) override {return E_NOTIMPL;}
    STDMETHODIMP Commit(DWORD) override {return STG_E_ACCESSDENIED;}
    STDMETHODIMP Revert() override {return E_NOTIMPL;}
    STDMETHODIMP LockRegion(ULARGE_INTEGER,ULARGE_INTEGER,DWORD) override {return E_NOTIMPL;}
    STDMETHODIMP UnlockRegion(ULARGE_INTEGER,ULARGE_INTEGER,DWORD) override {return E_NOTIMPL;}
    STDMETHODIMP Clone(IStream**) override {return E_NOTIMPL;}
};

bool readAt(IStream* stream,int64_t offset,unsigned char* out,DWORD size) {
    LARGE_INTEGER pos{};
    pos.QuadPart=offset;
    DWORD read=0;
    return SUCCEEDED(stream->Seek(pos,STREAM_SEEK_SET,nullptr)) &&
        SUCCEEDED(stream->Read(out,size,&read)) && read==size;
}
uint32_t be32(const unsigned char* v) {
    return (uint32_t(v[0])<<24)|(uint32_t(v[1])<<16)|(uint32_t(v[2])<<8)|v[3];
}
// Reject playlists, encrypted/fragmented variants and external media data
// references before handing the byte stream to the system MP4 resolver.
bool localMovie(IStream* stream,int64_t begin,int64_t end,int level,unsigned& budget) {
    constexpr const char* nested[]={"moov","trak","mdia","minf","dinf","dref"};
    bool found=false;
    while (begin<end) {
        unsigned char header[16]{};
        if (!budget || end-begin<8 || !readAt(stream,begin,header,DWORD(std::min<int64_t>(16,end-begin)))) return false;
        --budget;
        auto type=[&](const char* name){return memcmp(header+4,name,4)==0;};
        int64_t size=be32(header),skip=8;
        if (size==1) {
            if (be32(header+8)>INT32_MAX) return false;
            size=(int64_t(be32(header+8))<<32)|be32(header+12);
            skip=16;
        }
        if (size<skip || size>end-begin || (!begin && !type("ftyp")) ||
            type("pssh") || type("mvex") || type("moof") || type("cmov")) return false;
        if (type(nested[level])) {
            if (found && level!=1) return false;
            if (level==5) {
                unsigned char ref[20]{};
                if (size-skip!=20 || !readAt(stream,begin+skip,ref,20) ||
                    be32(ref+4)!=1 || be32(ref+8)!=12 || memcmp(ref+12,"url ",4)!=0 || be32(ref+16)!=1)
                    return false;
            } else if (!localMovie(stream,begin+skip,begin+size,level+1,budget)) return false;
            found=true;
        }
        begin+=size;
    }
    return found;
}

struct Video {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IMFDXGIDeviceManager> manager;
    ComPtr<ID3D11VideoDevice> video;
    ComPtr<ID3D11VideoContext> commands;
    ComPtr<ID3D11VideoProcessorEnumerator> formats;
    ComPtr<ID3D11VideoProcessor> processor;
    ComPtr<ID3D11VideoProcessorOutputView> output;
    ComPtr<ID3D11Texture2D> thumbnail,staging;
    bool init() {
        UINT token=0;
        ComPtr<ID3D10Multithread> threads;
        if (FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
                D3D11_CREATE_DEVICE_VIDEO_SUPPORT|D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)) ||
            FAILED(device.As(&video)) || FAILED(context.As(&commands)) || FAILED(context.As(&threads))) return false;
        threads->SetMultithreadProtected(TRUE);
        return SUCCEEDED(MFCreateDXGIDeviceManager(&token,&manager)) &&
            SUCCEEDED(manager->ResetDevice(device.Get(),token));
    }
    bool setup(UINT width,UINT height,UINT fps,UINT divisor) {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{};
        desc.InputFrameFormat=D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        desc.InputFrameRate=desc.OutputFrameRate={fps,divisor};
        desc.InputWidth=width;
        desc.InputHeight=height;
        desc.OutputWidth=columns;
        desc.OutputHeight=rows;
        desc.Usage=D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        if (FAILED(video->CreateVideoProcessorEnumerator(&desc,&formats)) ||
            FAILED(video->CreateVideoProcessor(formats.Get(),0,&processor))) return false;
        D3D11_TEXTURE2D_DESC texture{columns,rows,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,
            D3D11_BIND_RENDER_TARGET,0,0};
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC view{};
        view.ViewDimension=D3D11_VPOV_DIMENSION_TEXTURE2D;
        if (FAILED(device->CreateTexture2D(&texture,nullptr,&thumbnail)) ||
            FAILED(video->CreateVideoProcessorOutputView(thumbnail.Get(),formats.Get(),&view,&output))) return false;
        texture.Usage=D3D11_USAGE_STAGING;
        texture.BindFlags=0;
        texture.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&texture,nullptr,&staging))) return false;
        RECT source{0,0,LONG(width),LONG(height)};
        commands->VideoProcessorSetStreamSourceRect(processor.Get(),0,TRUE,&source);
        commands->VideoProcessorSetStreamFrameFormat(processor.Get(),0,D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        commands->VideoProcessorSetStreamAutoProcessingMode(processor.Get(),0,FALSE);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE color{};
        color.YCbCr_Matrix=1;
        commands->VideoProcessorSetStreamColorSpace(processor.Get(),0,&color);
        return true;
    }
    bool shrink(IMFSample* sample,Frame& frame) {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFDXGIBuffer> dxgi;
        ComPtr<ID3D11Texture2D> decoded;
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC view{};
        view.ViewDimension=D3D11_VPIV_DIMENSION_TEXTURE2D;
        if (FAILED(sample->GetBufferByIndex(0,&buffer)) || FAILED(buffer.As(&dxgi)) ||
            FAILED(dxgi->GetResource(IID_PPV_ARGS(&decoded))) ||
            FAILED(dxgi->GetSubresourceIndex(&view.Texture2D.ArraySlice))) return false;
        D3D11_TEXTURE2D_DESC texture{};
        decoded->GetDesc(&texture);
        // D3D surface allocation alone is insufficient evidence. Require an
        // NV12 decoder target, rejecting software/system-memory output.
        if (texture.Format!=DXGI_FORMAT_NV12 || !(texture.BindFlags&D3D11_BIND_DECODER) ||
            texture.MipLevels!=1 || (texture.MiscFlags&D3D11_RESOURCE_MISC_RESTRICTED_CONTENT)) return false;
        ComPtr<ID3D11VideoProcessorInputView> input;
        if (FAILED(video->CreateVideoProcessorInputView(decoded.Get(),formats.Get(),&view,&input))) return false;
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable=TRUE;
        stream.pInputSurface=input.Get();
        if (FAILED(commands->VideoProcessorBlt(processor.Get(),output.Get(),0,1,&stream))) return false;
        context->CopyResource(staging.Get(),thumbnail.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&map))) return false;
        for (int y=0;y<rows;++y) {
            auto p=static_cast<unsigned char*>(map.pData)+y*map.RowPitch;
            for (int x=0;x<columns;++x,p+=4)
                frame.luma[y*columns+x]=static_cast<unsigned char>((54*p[2]+183*p[1]+19*p[0]+128)>>8);
        }
        context->Unmap(staging.Get(),0);
        return true;
    }
};

int selectTrack(IMFSourceReader* reader,Video& video,DWORD& stream) {
    stream=DWORD(MF_SOURCE_READER_INVALID_STREAM_INDEX);
    if (FAILED(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS),FALSE))) return 30;
    for (DWORD i=0;;++i) {
        ComPtr<IMFMediaType> type;
        const auto hr=reader->GetNativeMediaType(i,0,&type);
        if (hr==MF_E_INVALIDSTREAMNUMBER) break;
        GUID major{},codec{};
        if (i>=16 || FAILED(hr) || FAILED(type->GetMajorType(&major))) return 31;
        if (major!=MFMediaType_Video) continue;
        UINT w=0,h=0,n=0,d=0,px=0,py=0;
        const auto tf=MFGetAttributeUINT32(type.Get(),MF_MT_TRANSFER_FUNCTION,MFVideoTransFunc_Unknown);
        const auto interlace=MFGetAttributeUINT32(type.Get(),MF_MT_INTERLACE_MODE,MFVideoInterlace_Unknown);
        if (stream!=MF_SOURCE_READER_INVALID_STREAM_INDEX || FAILED(type->GetGUID(MF_MT_SUBTYPE,&codec)) ||
            codec!=MFVideoFormat_H264) return 32;
        if (FAILED(MFGetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,&w,&h)) || w!=1920 || h!=1080) return 33;
        if (FAILED(MFGetAttributeRatio(type.Get(),MF_MT_FRAME_RATE,&n,&d)) || !d) return 34;
        if (MFGetAttributeUINT32(type.Get(),MF_MT_VIDEO_ROTATION,0) ||
            (SUCCEEDED(MFGetAttributeRatio(type.Get(),MF_MT_PIXEL_ASPECT_RATIO,&px,&py)) && px!=py)) return 35;
        // The MP4 source reports mixed mode even for progressive H.264.
        // Decoded fields are rejected individually before video processing.
        if (interlace!=MFVideoInterlace_Unknown && interlace!=MFVideoInterlace_Progressive &&
            interlace!=MFVideoInterlace_MixedInterlaceOrProgressive) return 36;
        if (tf!=MFVideoTransFunc_Unknown && tf!=MFVideoTransFunc_709 && tf!=MFVideoTransFunc_sRGB) return 37;
        const double fps=double(n)/d;
        if (std::abs(fps-24)>.1 && std::abs(fps-30)>.1 && std::abs(fps-60)>.1) return 38;
        if (!video.setup(w,h,n,d)) return 39;
        stream=i;
    }
    ComPtr<IMFMediaType> format;
    if (stream==MF_SOURCE_READER_INVALID_STREAM_INDEX ||
        FAILED(reader->SetStreamSelection(stream,TRUE)) || FAILED(MFCreateMediaType(&format)) ||
        FAILED(format->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video)) ||
        FAILED(format->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12))) return 40;
    if (FAILED(reader->SetCurrentMediaType(stream,nullptr,format.Get()))) return 41;
    return 0;
}

int run(Wire& wire) {
    Video video;
    if (!video.init()) return 10;
    auto input=Make<Stream>(wire);
    unsigned budget=256;
    if (!input || !localMovie(input.Get(),0,wire.size,0,budget) ||
        FAILED(input->Seek({},STREAM_SEEK_SET,nullptr))) return 11;
    ComPtr<IMFByteStream> bytes;
    ComPtr<IMFAttributes> options,metadata;
    if (FAILED(MFCreateMFByteStreamOnStream(input.Get(),&bytes)) ||
        FAILED(MFCreateAttributes(&options,5)) ||
        FAILED(options->SetUINT32(MF_LOW_LATENCY,TRUE)) ||
        FAILED(options->SetUnknown(MF_SOURCE_READER_D3D_MANAGER,video.manager.Get())) ||
        FAILED(options->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,TRUE)) ||
        FAILED(options->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA,FALSE)) ||
        FAILED(options->SetUINT32(MF_READWRITE_D3D_OPTIONAL,FALSE))) return 12;
    if (SUCCEEDED(bytes.As(&metadata))) metadata->SetString(MF_BYTESTREAM_CONTENT_TYPE,L"video/mp4");
    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromByteStream(bytes.Get(),options.Get(),&reader))) return 13;
    DWORD stream=0;
    if (int error=selectTrack(reader.Get(),video,stream)) return error;
    PROPVARIANT value{};
    bool duration=SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE),MF_PD_DURATION,&value))
        && value.vt==VT_UI8 && value.uhVal.QuadPart>=10;
    if (duration) InterlockedExchange64(&wire.durationUs,LONG64(value.uhVal.QuadPart/10));
    PropVariantClear(&value);
    if (!duration) return 15;
    const auto start=position(wire);
    if (start>100000) {
        value.vt=VT_I8;
        value.hVal.QuadPart=(start-100000)*10;
        if (FAILED(reader->SetCurrentPosition(GUID_NULL,value))) return 16;
    }
    int64_t last=-1;
    unsigned preroll=0;
    while (!stopped(wire)) {
        const auto lead=InterlockedCompareExchange64(&wire.leadUs,0,0);
        if (last>=position(wire)+lead) {Sleep(3);continue;}
        ComPtr<IMFSample> sample;
        DWORD flags=0;
        LONGLONG pts=0;
        const auto hr=reader->ReadSample(stream,0,nullptr,&flags,nullptr,&sample);
        if (FAILED(hr)) return int(hr);
        if (flags&MF_SOURCE_READERF_ENDOFSTREAM) return 0;
        if ((flags&~MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) || !sample ||
            FAILED(sample->GetSampleTime(&pts)) || pts<0 ||
            MFGetAttributeUINT32(sample.Get(),MFSampleExtension_Interlaced,FALSE)) return 18;
        pts/=10;
        if (pts<=last || (last>=0 && pts-last>45000)) return 19;
        last=pts;
        if (pts<position(wire)-100000) {
            if (++preroll>180) return 20;
            continue;
        }
        Frame frame{};
        frame.mediaUs=pts;
        if (!video.shrink(sample.Get(),frame)) return 21;
        sample.Reset();
        while (pts>position(wire)+InterlockedCompareExchange64(&wire.leadUs,0,0))
            if (stopped(wire)) return 0; else Sleep(3);
        wire.frame=frame;
        InterlockedExchange(&wire.ready,1);
        if (WaitForSingleObject(wire.frameDone,1000)!=WAIT_OBJECT_0) return 22;
    }
    return 0;
}
}
int decodeWorker(const wchar_t* mapping) {
    if (!mapping || !*mapping) return 2;
    wchar_t* end=nullptr;
    const auto id=wcstoull(mapping,&end,10);
    if (!id || *end || id>UINTPTR_MAX) return 2;
    auto file=HANDLE(uintptr_t(id));
    auto wire=static_cast<Wire*>(MapViewOfFile(file,FILE_MAP_WRITE,0,0,sizeof(Wire)));
    if (!wire || wire->magic!=Wire::signature || wire->size<8 || !wire->readDone || !wire->frameDone) return 2;
    // These system modules stay resident only for the decoder process lifetime.
    if (!LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32) ||
        !LoadLibraryExW(L"mfreadwrite.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)) return 3;
    if (FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return 3;
    if (FAILED(MFStartup(MF_VERSION,MFSTARTUP_NOSOCKET))) {CoUninitialize();return 4;}
    int result=5;
    try {result=run(*wire);} catch (...) {}
    MFShutdown();
    CoUninitialize();
    UnmapViewOfFile(wire);
    CloseHandle(file);
    return result;
}
}
