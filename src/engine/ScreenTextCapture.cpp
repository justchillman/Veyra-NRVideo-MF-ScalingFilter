// SPDX-License-Identifier: GPL-3.0-only
// On-screen text source for live translation (ScreenTextCapture.h). The reading
// logic in ScreenText.cpp is ported from VI Translator (MIT License).
#include "veyra/engine/ScreenTextCapture.h"
#include "veyra/engine/ScreenText.h"
#include "veyra/engine/BlockFollow.h"
#include "veyra/Log.h"
#include "veyra/RuntimePaths.h"

#include <wrl/client.h>
#include <spellcheck.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <atomic>
#include <bit>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace veyra::engine {
namespace {
using Microsoft::WRL::ComPtr;
constexpr unsigned kSlots=2;
constexpr float kWhiteNits=250.0f;    // HDR pictures: this brightness and above reads as white

int64_t nowMs(){
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string utf8(std::wstring_view text){
    if(text.empty())return {};
    const int n=WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),nullptr,0,nullptr,nullptr);
    std::string out(size_t(std::max(0,n)),'\0');
    if(n>0)WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),out.data(),n,nullptr,nullptr);
    return out;
}

std::wstring lowerAscii(std::wstring text){
    for(auto& c:text)if(c>=L'A'&&c<=L'Z')c=wchar_t(c+32);
    return text;
}

std::wstring primaryTag(const std::wstring& tag){
    const auto low=lowerAscii(tag);
    return low.substr(0,low.find(L'-'));
}

uint32_t bytesPerPixel(DXGI_FORMAT format){
    switch(format){
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        return 4;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        return 8;
    default:
        return 0;
    }
}

float halfToFloat(uint16_t h){
    const uint32_t sign=uint32_t(h>>15)<<31;
    uint32_t exponent=(h>>10)&0x1Fu,mantissa=h&0x3FFu,bits=0;
    if(exponent==0){
        if(mantissa==0)bits=sign;
        else{ // subnormal: normalise
            exponent=127-15+1;
            while(!(mantissa&0x400u)){mantissa<<=1;--exponent;}
            bits=sign|(exponent<<23)|((mantissa&0x3FFu)<<13);
        }
    }else if(exponent==31)bits=sign|0x7F800000u|(mantissa<<13);
    else bits=sign|((exponent+127-15)<<23)|(mantissa<<13);
    return std::bit_cast<float>(bits);
}

// Display values for OCR: linear light (as a fraction of kWhiteNits) and 10-bit PQ codes.
struct Tables {
    std::array<uint8_t,4096> gamma{};
    std::array<uint8_t,1024> pq{};
    Tables(){
        for(size_t i=0;i<gamma.size();++i)
            gamma[i]=uint8_t(std::lround(std::pow(double(i)/4095.0,1.0/2.2)*255.0));
        constexpr double m1=2610.0/16384.0,m2=2523.0/4096.0*128.0,c1=3424.0/4096.0,c2=2413.0/4096.0*32.0,c3=2392.0/4096.0*32.0;
        for(size_t i=0;i<pq.size();++i){
            const double p=std::pow(double(i)/1023.0,1.0/m2);
            const double nits=10000.0*std::pow(std::max(p-c1,0.0)/(c2-c3*p),1.0/m1);
            pq[i]=linear(float(nits));
        }
    }
    uint8_t linear(float nits)const{
        const float v=nits/kWhiteNits;
        if(!(v>0.0f))return 0;
        if(v>=1.0f)return 255;
        return gamma[size_t(v*4095.0f+0.5f)];
    }
};
const Tables& tables(){static const Tables t;return t;}

// The copied region as an RGBA8 crop, averaged down by an integer factor when wider than maxWidth.
screentext::Crop toCropAt(const uint8_t* data,uint32_t pitch,DXGI_FORMAT format,uint32_t hdrMode,
                          uint32_t width,uint32_t height,uint32_t factor){
    screentext::Crop crop;
    crop.w=width/factor;crop.h=height/factor;
    if(!crop.w||!crop.h)return {};
    crop.rgba.resize(size_t(crop.w)*crop.h*4);
    const auto& t=tables();
    const float samples=float(factor*factor);
    for(uint32_t oy=0;oy<crop.h;++oy){
        for(uint32_t ox=0;ox<crop.w;++ox){
            float r=0,g=0,b=0;
            for(uint32_t dy=0;dy<factor;++dy){
                const uint8_t* row=data+size_t(oy*factor+dy)*pitch;
                for(uint32_t dx=0;dx<factor;++dx){
                    const uint32_t x=ox*factor+dx;
                    switch(format){
                    case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:{
                        const uint8_t* p=row+size_t(x)*4;r+=p[2];g+=p[1];b+=p[0];break;
                    }
                    case DXGI_FORMAT_R10G10B10A2_UNORM:{
                        uint32_t v;std::memcpy(&v,row+size_t(x)*4,4);
                        r+=float(v&0x3FFu);g+=float((v>>10)&0x3FFu);b+=float((v>>20)&0x3FFu);break;
                    }
                    case DXGI_FORMAT_R16G16B16A16_FLOAT:{
                        uint16_t v[4];std::memcpy(v,row+size_t(x)*8,8);
                        r+=halfToFloat(v[0]);g+=halfToFloat(v[1]);b+=halfToFloat(v[2]);break;
                    }
                    default:{
                        const uint8_t* p=row+size_t(x)*4;r+=p[0];g+=p[1];b+=p[2];break;
                    }
                    }
                }
            }
            r/=samples;g/=samples;b/=samples;
            uint8_t* d=&crop.rgba[(size_t(oy)*crop.w+ox)*4];
            switch(format){
            case DXGI_FORMAT_R10G10B10A2_UNORM:
                if(hdrMode==2){ // HDR10: PQ BT.2020 (the primaries do not matter for reading text)
                    d[0]=t.pq[size_t(std::clamp(r+0.5f,0.0f,1023.0f))];
                    d[1]=t.pq[size_t(std::clamp(g+0.5f,0.0f,1023.0f))];
                    d[2]=t.pq[size_t(std::clamp(b+0.5f,0.0f,1023.0f))];
                }else{
                    d[0]=uint8_t(std::clamp(r*255.0f/1023.0f+0.5f,0.0f,255.0f));
                    d[1]=uint8_t(std::clamp(g*255.0f/1023.0f+0.5f,0.0f,255.0f));
                    d[2]=uint8_t(std::clamp(b*255.0f/1023.0f+0.5f,0.0f,255.0f));
                }
                break;
            case DXGI_FORMAT_R16G16B16A16_FLOAT:
                if(hdrMode==1){ // scRGB: linear BT.709, 1.0 = 80 nits
                    d[0]=t.linear(r*80.0f);d[1]=t.linear(g*80.0f);d[2]=t.linear(b*80.0f);
                }else{
                    d[0]=uint8_t(std::clamp(r,0.0f,1.0f)*255.0f+0.5f);
                    d[1]=uint8_t(std::clamp(g,0.0f,1.0f)*255.0f+0.5f);
                    d[2]=uint8_t(std::clamp(b,0.0f,1.0f)*255.0f+0.5f);
                }
                break;
            default:
                d[0]=uint8_t(r+0.5f);d[1]=uint8_t(g+0.5f);d[2]=uint8_t(b+0.5f);
                break;
            }
            d[3]=255;
        }
    }
    return crop;
}

screentext::Crop toCrop(const uint8_t* data,uint32_t pitch,DXGI_FORMAT format,uint32_t hdrMode,
                        uint32_t width,uint32_t height,uint32_t& factor,uint32_t maxWidth){
    factor=std::max(1u,(width+maxWidth-1)/maxWidth);
    return toCropAt(data,pitch,format,hdrMode,width,height,factor);
}

// Brightness of an RGBA8 pixel (what the follower correlates).
inline uint8_t lumaOf(const uint8_t* p){return uint8_t((p[0]*77u+p[1]*150u+p[2]*29u)>>8);}

// A window copied for the follower: one brightness cell per `factor` x `factor` pixels.
follow::Gray windowGray(const uint8_t* data,uint32_t pitch,DXGI_FORMAT format,uint32_t hdrMode,
                        uint32_t width,uint32_t height,uint32_t factor){
    const auto crop=toCropAt(data,pitch,format,hdrMode,width,height,factor);
    follow::Gray g;
    if(!crop.w||!crop.h)return g;
    g.w=int(crop.w);g.h=int(crop.h);
    g.px.resize(size_t(g.w)*size_t(g.h));
    for(size_t i=0;i<g.px.size();++i)g.px[i]=lumaOf(&crop.rgba[i*4]);
    return g;
}

// The OCR's picture (crop: frame pixels from (left,top), `cropFactor` frame pixels per crop pixel) as brightness cells of
// `cell` frame pixels (a multiple of cropFactor), the cells gx0.. gy0.. of the frame's grid. Empty when they leave the crop.
follow::Gray cellsFromCrop(const screentext::Crop& crop,uint32_t left,uint32_t top,uint32_t cropFactor,uint32_t cell,
                           int gx0,int gy0,int gw,int gh){
    follow::Gray g;
    if(crop.rgba.empty()||gw<=0||gh<=0||cropFactor==0||cell%cropFactor!=0)return g;
    const int k=int(cell/cropFactor);
    g.w=gw;g.h=gh;g.px.resize(size_t(gw)*size_t(gh));
    for(int cy=0;cy<gh;++cy)for(int cx=0;cx<gw;++cx){
        const int64_t fx=int64_t(gx0+cx)*cell-left,fy=int64_t(gy0+cy)*cell-top;
        if(fx<0||fy<0)return {};
        if(fx%int64_t(cropFactor)||fy%int64_t(cropFactor))return {}; // a template cut from a misaligned crop would be a pixel off: none rather than wrong
        const int64_t x0=fx/int64_t(cropFactor),y0=fy/int64_t(cropFactor);
        if(x0+k>int64_t(crop.w)||y0+k>int64_t(crop.h))return {};
        unsigned sum=0;
        for(int dy=0;dy<k;++dy)for(int dx=0;dx<k;++dx)sum+=lumaOf(&crop.rgba[(size_t(y0+dy)*crop.w+size_t(x0+dx))*4]);
        g.px[size_t(cy)*size_t(gw)+size_t(cx)]=uint8_t(sum/unsigned(k*k));
    }
    return g;
}

bool debugEnabled(){
    static const bool on=[]{wchar_t value[8]{};return GetEnvironmentVariableW(L"VEYRA_SCREEN_TEXT_DEBUG",value,8)>0;}();
    return on;
}

std::string joined(const std::vector<screentext::Word>& words){
    std::wstring text;
    for(const auto& w:words){if(!text.empty())text+=L' ';text+=w.text;}
    return utf8(text);
}

// The read area as a 24-bit BMP (diagnostics only).
void saveBmp(const screentext::Crop& crop,const std::filesystem::path& path){
    const uint32_t row=(crop.w*3+3)&~3u,size=54+row*crop.h;
    std::vector<uint8_t> file(size,0);
    auto put32=[&](size_t at,uint32_t v){for(int i=0;i<4;++i)file[at+size_t(i)]=uint8_t(v>>(8*i));};
    file[0]='B';file[1]='M';put32(2,size);put32(10,54);put32(14,40);put32(18,crop.w);put32(22,crop.h);
    file[26]=1;file[28]=24;put32(34,row*crop.h);
    for(uint32_t y=0;y<crop.h;++y){
        uint8_t* out=&file[54+size_t(crop.h-1-y)*row];
        for(uint32_t x=0;x<crop.w;++x){
            const uint8_t* p=&crop.rgba[(size_t(y)*crop.w+x)*4];
            out[x*3]=p[2];out[x*3+1]=p[1];out[x*3+2]=p[0];
        }
    }
    std::ofstream(path,std::ios::binary).write(reinterpret_cast<const char*>(file.data()),std::streamsize(file.size()));
}

// Is this a word of English? (Windows' own spelling dictionary; no answer, always false, when it is not installed.) Worker thread only.
class Dictionary {
public:
    bool knows(const std::wstring& word){
        if(!tried_){
            tried_=true;
            ComPtr<ISpellCheckerFactory> factory;
            BOOL supported=FALSE;
            if(SUCCEEDED(CoCreateInstance(__uuidof(SpellCheckerFactory),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))&&
               SUCCEEDED(factory->IsSupported(L"en-US",&supported))&&supported)(void)factory->CreateSpellChecker(L"en-US",&checker_);
            log::info("screen-text",std::format("English dictionary available={}",checker_!=nullptr));
        }
        if(!checker_||word.size()<2||word.size()>40)return false;
        if(const auto at=known_.find(word);at!=known_.end())return at->second;
        ComPtr<IEnumSpellingError> errors;
        ComPtr<ISpellingError> error;
        const bool ok=SUCCEEDED(checker_->Check(word.c_str(),&errors))&&errors&&errors->Next(&error)==S_FALSE;
        if(known_.size()>4000)known_.clear();
        return known_[word]=ok;
    }
private:
    bool tried_=false;
    ComPtr<ISpellChecker> checker_;
    std::unordered_map<std::wstring,bool> known_;
};

// Windows.Media.Ocr for one language. Worker thread only (an MTA thread: RecognizeAsync().get() blocks).
class OcrReader {
public:
    bool open(const std::wstring& tag,std::wstring& error){
        using winrt::Windows::Media::Ocr::OcrEngine;
        close();
        const std::wstring want=lowerAscii(tag.empty()?std::wstring(L"en"):tag);
        const std::wstring primary=primaryTag(want);
        // Chinese recognizers are per script: zh-Hans-CN, zh-Hant-TW.
        std::wstring script;
        if(primary==L"zh")
            script=want.find(L"tw")!=std::wstring::npos||want.find(L"hk")!=std::wstring::npos||
                   want.find(L"mo")!=std::wstring::npos||want.find(L"hant")!=std::wstring::npos?L"hant":L"hans";
        try{
            winrt::Windows::Globalization::Language pick{nullptr};
            int best=-1;
            for(const auto& language:OcrEngine::AvailableRecognizerLanguages()){
                const auto name=language.LanguageTag();
                const std::wstring t=lowerAscii(std::wstring(name.c_str(),name.size()));
                if(primaryTag(t)!=primary)continue;
                int score=1;
                if(t==want)score=4;
                else if(!script.empty()&&t.find(script)!=std::wstring::npos)score=3;
                else if(primary==L"en"&&t==L"en-us")score=2;
                if(score>best){best=score;pick=language;}
            }
            if(!pick){
                error=std::format(L"Windows 未安装“{}”的文字识别（OCR）语言，请在 设置 → 时间和语言 → 语言和区域 中添加该语言",
                                  tag.empty()?std::wstring(L"en"):tag);
                return false;
            }
            engine_=OcrEngine::TryCreateFromLanguage(pick);
            if(!engine_){error=L"无法启动 Windows 文字识别（OCR）";return false;}
            const auto name=pick.LanguageTag();
            language_.assign(name.c_str(),name.size());
            maxDim_=std::max(64u,OcrEngine::MaxImageDimension());
            return true;
        }catch(const winrt::hresult_error& e){
            log::warn("screen-text",std::format("OCR engine hr=0x{:08X} {}",uint32_t(e.code()),winrt::to_string(e.message())));
        }catch(const std::exception& e){
            log::warn("screen-text",std::string("OCR engine ")+e.what());
        }
        engine_=nullptr;
        error=L"无法启动 Windows 文字识别（OCR）";
        return false;
    }
    void close(){
        engine_=nullptr;language_.clear();
        std::lock_guard lock(idleMutex_);
        idle_.clear();
    }
    bool ready()const{return static_cast<bool>(engine_);}
    const std::wstring& language()const{return language_;}
    uint32_t maxDim()const{return maxDim_;}
    // May be called from several threads at once: an OcrEngine refuses a second read while one is running, so each has its own.
    std::vector<screentext::RawWord> read(const uint8_t* bgra,uint32_t w,uint32_t h)const{
        using namespace winrt::Windows::Graphics::Imaging;
        using winrt::Windows::Storage::Streams::DataWriter;
        std::vector<screentext::RawWord> out;
        if(!engine_||!w||!h)return out;
        DataWriter writer;
        writer.WriteBytes(winrt::array_view<const uint8_t>(bgra,bgra+size_t(w)*h*4));
        const auto bitmap=SoftwareBitmap::CreateCopyFromBuffer(writer.DetachBuffer(),BitmapPixelFormat::Bgra8,int32_t(w),int32_t(h));
        winrt::Windows::Media::Ocr::OcrEngine engine{nullptr};
        {
            std::lock_guard lock(idleMutex_);
            if(!idle_.empty()){engine=std::move(idle_.back());idle_.pop_back();}
        }
        if(!engine)engine=winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(engine_.RecognizerLanguage());
        if(!engine)return out;
        const auto result=engine.RecognizeAsync(bitmap).get(); // (one that throws is not used again)
        {
            std::lock_guard lock(idleMutex_);
            idle_.push_back(std::move(engine));
        }
        uint32_t line=0;
        // When the engine finds the text tilted (a few degrees is enough: a round minimap, a diagonal edge) it reports the
        // words' boxes in the straightened picture, not in ours. Turn each box's centre back about the picture's centre
        // (measured: a label found at 4.4 degrees was 24 px and 40 px away from where it is).
        double sine=0,cosine=1;
        if(const auto angle=result.TextAngle();angle&&std::abs(angle.Value())>0.05){
            const double radians=angle.Value()*3.14159265358979323846/180.0;
            sine=std::sin(radians);cosine=std::cos(radians);
        }
        const double centreX=double(w)/2,centreY=double(h)/2;
        for(const auto& ocrLine:result.Lines()){
            for(const auto& word:ocrLine.Words()){
                const auto box=word.BoundingRect();
                const auto text=word.Text();
                screentext::RawWord raw;
                raw.line=line;
                raw.text.assign(text.c_str(),text.size());
                raw.x=box.X;raw.y=box.Y;raw.w=box.Width;raw.h=box.Height;
                if(sine!=0){
                    const double dx=double(box.X)+box.Width/2-centreX,dy=double(box.Y)+box.Height/2-centreY;
                    raw.x=centreX+dx*cosine-dy*sine-box.Width/2;
                    raw.y=centreY+dx*sine+dy*cosine-box.Height/2;
                }
                out.push_back(std::move(raw));
            }
            ++line;
        }
        return out;
    }
private:
    mutable std::mutex idleMutex_;
    mutable std::vector<winrt::Windows::Media::Ocr::OcrEngine> idle_;
    winrt::Windows::Media::Ocr::OcrEngine engine_{nullptr};
    std::wstring language_;
    uint32_t maxDim_=2600;
};
} // namespace

struct ScreenTextCapture::State {
    struct Region {float x=0,y=0,w=1,h=1;};
    struct Slot {
        // free(0) -> recording(1, engine thread) -> submitted(2) -> free. The worker frees a
        // submitted slot only once its copy has completed on the GPU (or the device is gone).
        std::atomic<int> state{0};
        ComPtr<ID3D12Resource> buffer;
        ComPtr<ID3D12Device> device;
        uint64_t capacity=0;
        ComPtr<ID3D12Fence> fence; // the last copy's fence point, kept until the buffer goes
        uint64_t value=0,order=0,epoch=0;
        DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
        uint32_t width=0,height=0,pitch=0,hdrMode=0,frameWidth=0,frameHeight=0,left=0,top=0;
        int64_t capturedMs=0;
    };
    // Copies of small windows of the picture for the follower (BlockFollow.h): several per read, every frame.
    static constexpr unsigned kFollowSlots=3;
    struct FollowSlot {
        struct Piece {follow::Window window;uint64_t offset=0;uint32_t pitch=0;};
        std::atomic<int> state{0}; // as Slot
        ComPtr<ID3D12Resource> buffer;
        ComPtr<ID3D12Device> device;
        uint64_t capacity=0,used=0;
        ComPtr<ID3D12Fence> fence;
        uint64_t value=0,order=0,epoch=0;
        DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
        uint32_t hdrMode=0,frameWidth=0,frameHeight=0;
        int64_t capturedMs=0;
        std::vector<Piece> pieces;
    };
    // What the OCR thread hands the follower thread after a read.
    struct SeedBatch {
        bool valid=false;
        uint64_t epoch=0;
        int64_t t0=0;
        int frameW=0,frameH=0,factor=1;
        std::vector<follow::Seed> seeds;
        std::vector<uint64_t> keep;
    };
    // What the follower thread wants copied next.
    struct FollowPlan {
        uint64_t epoch=0;
        int frameW=0,frameH=0;
        std::vector<follow::Window> windows;
    };
    std::atomic<bool> armed{false},shutdown{false},busy{false};
    std::atomic<uint64_t> epoch{1};
    std::atomic<uint32_t> intervalMs{250};
    std::array<Slot,kSlots> slots;
    HANDLE wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE gpuDone=CreateEventW(nullptr,FALSE,FALSE,nullptr); // set by the GPU when a copy lands
    HANDLE done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    mutable std::mutex mutex; // options, region, published, worker
    ScreenTextOptions options;
    Region region;
    ScreenTextStatus published;
    std::vector<screentext::TrackedBlock> publishedBlocks; // with `published.blocks` (unseenMs is worked out in status())
    std::unordered_set<uint64_t> publishedChanged;          // blocks missed by the latest read whose picture changed a lot
    std::thread worker;
    // The follower (options.follow): its own thread, because a read of the OCR takes longer than a frame.
    std::atomic<bool> followOn{false};
    std::array<FollowSlot,kFollowSlots> followSlots;
    HANDLE followWake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE followGpuDone=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE followDone=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    std::mutex followMutex; // pendingSeeds, plan
    SeedBatch pendingSeeds;
    FollowPlan plan;
    std::unordered_map<uint64_t,std::array<float,4>> followBoxes; // under `mutex`: where each followed block is now (u0,v0,u1,v1)
    std::unordered_map<uint64_t,int64_t> followMovingLost;        // under `mutex`: blocks that were moving and are not found now -> ms missing
    std::unordered_set<uint64_t> followMoved;                      // under `mutex`: blocks that moved recently
    bool followPanning=false;                                      // under `mutex`: the camera is turning
    std::unordered_map<uint64_t,int64_t> followLostAny;            // under `mutex`: any followed block that is not found now -> ms missing
    std::thread followWorker;
    // Engine thread only.
    int followPending=-1;
    int64_t lastFollowMs=INT64_MIN/2;
    uint64_t followOrder=0;
    int pending=-1;
    int64_t lastRecordMs=INT64_MIN/2;
    uint64_t nextOrder=0;
    bool formatLogged=false,allocationLogged=false;

    ~State(){
        for(HANDLE h:{wake,gpuDone,done,followWake,followGpuDone,followDone})if(h)CloseHandle(h);
    }
    void run();
    void runFollow();
    bool recordFollow(ID3D12GraphicsCommandList* list,const PresentCapture::Frame& frame);
};

void ScreenTextCapture::State::run(){
    try{winrt::init_apartment(winrt::apartment_type::multi_threaded);}catch(...){}
    OcrReader reader;
    screentext::LineTracker tracker;
    screentext::BlockTracker blockTracker;
    Dictionary dictionary;
    // What the picture under each followed block looked like when the OCR last read it (a coarse grid of brightness):
    // a block the OCR misses once while its picture is unchanged is still there; nothing is read or translated again.
    std::unordered_map<uint64_t,std::vector<uint8_t>> blockLooks;
    std::unordered_map<uint64_t,screentext::Glyphs> blockGlyphs; // the strokes of its letters: they stay when the scenery behind them moves
    std::unordered_map<uint64_t,std::array<float,4>> blockHome;  // the box it had when those strokes were taken
    std::unordered_set<uint64_t> changedIds;
    uint64_t trackerEpoch=0;
    std::wstring openedLanguage,lastOpenError;
    bool opened=false;
    int64_t retryAt=0,summaryAt=nowMs();
    uint64_t summaryReads=0;double summaryMs=0;
    bool readFailureLogged=false;
    int64_t debugImageAt=0;uint32_t debugImages=0;
    std::filesystem::path debugDir;
    if(debugEnabled()){
        std::error_code ec;
        debugDir=runtime::logsDirectory()/L"screen-text";
        std::filesystem::create_directories(debugDir,ec);
        log::info("screen-text",std::format("diagnostics on: words of every read and area images in {}",veyra::runtime::pathUtf8(debugDir)));
    }
    while(!shutdown.load()){
        HANDLE events[2]={wake,gpuDone};
        WaitForMultipleObjects(2,events,FALSE,100);
        if(shutdown.load())break;
        const uint64_t generation=epoch.load();
        const bool on=armed.load();
        ScreenTextOptions o;
        {std::lock_guard lock(mutex);o=options;}
        // Landed copies: the newest one of this generation is read, the others are let go.
        int take=-1;
        for(unsigned i=0;i<kSlots;++i){
            auto& slot=slots[i];
            if(slot.state.load(std::memory_order_acquire)!=2)continue;
            const uint64_t completed=slot.fence?slot.fence->GetCompletedValue():UINT64_MAX;
            if(completed!=UINT64_MAX&&completed<slot.value)continue; // still on the GPU
            if(completed==UINT64_MAX||!on||slot.epoch!=generation){slot.state.store(0,std::memory_order_release);continue;}
            if(take>=0&&slots[size_t(take)].order>slot.order){slot.state.store(0,std::memory_order_release);continue;}
            if(take>=0)slots[size_t(take)].state.store(0,std::memory_order_release);
            take=int(i);
        }
        screentext::Crop crop;
        uint32_t factor=1,left=0,top=0,frameWidth=0,frameHeight=0;
        int64_t capturedMs=0;
        if(take>=0){
            auto& slot=slots[size_t(take)];
            void* mapped=nullptr;
            const D3D12_RANGE readRange{0,size_t(slot.pitch)*slot.height};
            const HRESULT hr=slot.buffer->Map(0,&readRange,&mapped);
            if(SUCCEEDED(hr)&&mapped){
                crop=toCrop(static_cast<const uint8_t*>(mapped),slot.pitch,slot.format,slot.hdrMode,slot.width,slot.height,factor,std::clamp(o.maxOcrWidth,1280u,3840u));
                const D3D12_RANGE none{0,0};
                slot.buffer->Unmap(0,&none);
            }else log::warn("screen-text",std::format("readback Map hr=0x{:08X}",unsigned(hr)));
            left=slot.left;top=slot.top;frameWidth=slot.frameWidth;frameHeight=slot.frameHeight;capturedMs=slot.capturedMs;
            slot.state.store(0,std::memory_order_release);
        }
        if(!on){tracker.reset();blockTracker.reset();blockLooks.clear();blockGlyphs.clear();blockHome.clear();continue;}
        // The recognizer for the language on screen; a missing language is retried now and then
        // (the user may be installing it in Windows Settings meanwhile).
        if(!opened||o.language!=openedLanguage||(!reader.ready()&&nowMs()>=retryAt)){
            std::wstring error;
            const bool ok=reader.open(o.language,error);
            opened=true;openedLanguage=o.language;retryAt=nowMs()+5000;
            {
                std::lock_guard lock(mutex);
                published.ready=ok;published.failed=!ok;published.error=ok?std::wstring{}:error;
                published.language=reader.language();
            }
            if(ok)log::info("screen-text",std::format("OCR ready language={} maxDim={}",utf8(reader.language()),reader.maxDim()));
            else if(error!=lastOpenError)log::warn("screen-text",std::format("OCR unavailable for language={}",utf8(o.language)));
            lastOpenError=ok?std::wstring{}:error;
        }
        if(crop.rgba.empty()||!reader.ready())continue;
        busy.store(true);
        const bool english=primaryTag(o.language)==L"en";
        const auto begin=std::chrono::steady_clock::now();
        screentext::Reading reading;
        try{
            reading=screentext::recognize(crop,[&](const uint8_t* bgra,uint32_t w,uint32_t h){return reader.read(bgra,w,h);},
                                          reader.maxDim(),english,o.burst);
        }catch(const winrt::hresult_error& e){
            if(!readFailureLogged){readFailureLogged=true;log::warn("screen-text",std::format("OCR read hr=0x{:08X}",uint32_t(e.code())));}
            reading={};
        }catch(const std::exception& e){
            if(!readFailureLogged){readFailureLogged=true;log::warn("screen-text",std::string("OCR read ")+e.what());}
            reading={};
        }
        const uint32_t rawWords=uint32_t(reading.words.size());
        const std::string rawText=debugDir.empty()?std::string{}:joined(reading.words);
        auto words=screentext::dropTallWords(std::move(reading.words));
        std::vector<screentext::Block> blocks;
        if(o.blocks&&frameWidth&&frameHeight)
            blocks=screentext::groupBlocks(words,screentext::FrameMap{double(left),double(top),double(factor),double(frameWidth),double(frameHeight)},english,o.maxBlocks,o.loneLetters,o.requestBytes);
        // the colour of each block's letters, from the picture the OCR read
        for(auto& b:blocks){
            bool lighter=false;
            const double sx=double(frameWidth)/std::max(1u,factor),sy=double(frameHeight)/std::max(1u,factor);
            const double ox=double(left)/std::max(1u,factor),oy=double(top)/std::max(1u,factor);
            b.hasColor=screentext::estimateTextColor(crop,int(std::floor(b.u0*sx-ox)),int(std::floor(b.v0*sy-oy)),int(std::ceil(b.u1*sx-ox)),int(std::ceil(b.v1*sy-oy)),b.rgb,&lighter);
            // The translation is drawn in white or black by this colour's brightness: what counts is the text against its background (grey
            // letters on black, a menu's entry that is not selected, are light text).
            if(b.hasColor&&lighter&&screentext::colorBrightness(b.rgb)<128)b.rgb=0xC0C0C0;
            else if(b.hasColor&&!lighter&&screentext::colorBrightness(b.rgb)>=128)b.rgb=0x404040;
        }
        // the caption's text: made of the same blocks as the overlay on the source (whole sentences, one column after the other)
        std::wstring text;
        if(!o.blocks&&frameWidth&&frameHeight)
            text=screentext::captionText(words,screentext::FrameMap{double(left),double(top),double(factor),double(frameWidth),double(frameHeight)},english,o.centeredOnly,o.requestBytes);
        else if(o.blocks)
            for(const auto& b:blocks){if(!text.empty())text+=L' ';text+=b.text;if(text.size()>300)break;} // (the settings' preview only)
        if(trackerEpoch!=generation){tracker.reset();blockTracker.reset();blockLooks.clear();blockGlyphs.clear();blockHome.clear();trackerEpoch=generation;}
        const int64_t readAt=nowMs();
        const bool changed=tracker.feed(text,reading.sure,readAt);
        blockTracker.maxBlocks=size_t(o.maxBlocks)+4;
        blockTracker.stableMs=int64_t(o.settleMs);
        if(!english)blockTracker.isWord={};
        else if(!blockTracker.isWord)blockTracker.isWord=[&dictionary](const std::wstring& word){return dictionary.knows(word);};
        if(o.blocks){
            constexpr int gridW=32,gridH=8;
            // brightness grid of the picture where a block is (crop pixels); empty when the box is too small or outside the crop
            auto look=[&](const screentext::TrackedBlock& b){
                std::vector<uint8_t> grid;
                const double sx=double(frameWidth)/std::max(1u,factor),sy=double(frameHeight)/std::max(1u,factor);
                const double ox=double(left)/std::max(1u,factor),oy=double(top)/std::max(1u,factor);
                const int x0=int(std::floor(b.u0*sx-ox)),x1=int(std::ceil(b.u1*sx-ox)),y0=int(std::floor(b.v0*sy-oy)),y1=int(std::ceil(b.v1*sy-oy));
                if(crop.rgba.empty()||x1-x0<gridW/2||y1-y0<gridH/2||x0<0||y0<0||x1>int(crop.w)||y1>int(crop.h))return grid;
                grid.resize(size_t(gridW)*gridH);
                for(int gy=0;gy<gridH;++gy)for(int gx=0;gx<gridW;++gx){
                    const int ax=x0+(x1-x0)*gx/gridW,bx=std::max(ax+1,x0+(x1-x0)*(gx+1)/gridW);
                    const int ay=y0+(y1-y0)*gy/gridH,by=std::max(ay+1,y0+(y1-y0)*(gy+1)/gridH);
                    unsigned sum=0,n=0;
                    for(int y=ay;y<by;++y)for(int x=ax;x<bx;++x){
                        const uint8_t* p=&crop.rgba[(size_t(y)*crop.w+size_t(x))*4];
                        sum+=(p[0]*77u+p[1]*150u+p[2]*29u)>>8;++n;
                    }
                    grid[size_t(gy)*gridW+size_t(gx)]=uint8_t(n?sum/n:0);
                }
                return grid;
            };
            auto corner=[&](const screentext::TrackedBlock& b){
                const double f=std::max(1u,factor);
                return std::array<int,4>{int(std::lround((b.u0*frameWidth-left)/f)),int(std::lround((b.v0*frameHeight-top)/f)),
                                         int(std::lround((b.u1*frameWidth-left)/f)),int(std::lround((b.v1*frameHeight-top)/f))};
            };
            auto lettersThere=[&](const screentext::TrackedBlock& b){
                if(const auto g=blockGlyphs.find(b.id);g!=blockGlyphs.end()){
                    const auto at=corner(b);
                    for(const int dy:{0,-1,1,-2,2})for(const int dx:{0,-1,1,-2,2})
                        if(g->second.present(crop,at[0]+dx,at[1]+dy,dx==0&&dy==0))return true;
                }
                return false;
            };
            auto stillThere=[&](const screentext::TrackedBlock& b){
                if(lettersThere(b))return true;
                const auto saved=blockLooks.find(b.id);
                if(saved==blockLooks.end())return false;
                const auto now=look(b);
                if(now.size()!=saved->second.size())return false;
                unsigned diff=0;
                for(size_t i=0;i<now.size();++i)diff+=unsigned(std::abs(int(now[i])-int(saved->second[i])));
                const double change=double(diff)/double(now.size());
                if(change>=10.0)changedIds.insert(b.id); // a window closed, a page turned: not an OCR blink
                return change<5.0; // text that went away changes the brightness of its box far more
            };
            if(o.follow){
                // blocks that were followed are matched where they are now, not where they were last read
                std::unordered_map<uint64_t,std::array<float,4>> now;
                {std::lock_guard lock(mutex);now=followBoxes;}
                for(const auto& [id,box]:now)blockTracker.relocate(id,box[0],box[1],box[2],box[3]);
            }
            // The blocks that lost letters since their strokes were learned: looked at before anything takes those strokes out.
            std::unordered_set<uint64_t> lostLetters;
            for(const auto& b:blockTracker.shown()){
                const auto g=blockGlyphs.find(b.id);
                if(g==blockGlyphs.end())continue;
                const auto at=corner(b);
                const int cell=int(std::lround(b.lineH*float(frameHeight)/float(std::max(1u,factor))));
                if(g->second.changed(crop,at[0],at[1],cell)&&((at[0]==g->second.x&&at[1]==g->second.y)||g->second.changed(crop,g->second.x,g->second.y,cell)))lostLetters.insert(b.id);
            }
            auto lettersChanged=[&](const screentext::TrackedBlock& b){return lostLetters.count(b.id)>0;};
            // A block whose strokes are exactly where they were learned has not moved. The follower creeps along by a pixel now and then with what
            // moves behind a see-through box, and nothing else would ever bring it back.
            std::unordered_set<uint64_t> broughtBack;
            for(const auto& b:blockTracker.shown()){
                const auto home=blockHome.find(b.id);
                const auto g=blockGlyphs.find(b.id);
                if(home==blockHome.end()||g==blockGlyphs.end()||lostLetters.count(b.id))continue;
                const auto& h=home->second;
                const float du=std::fabs(b.u0-h[0]),dv=std::fabs(b.v0-h[1]);
                if((du==0&&dv==0)||du>b.lineH||dv>b.lineH||!g->second.present(crop,g->second.x,g->second.y,true))continue;
                blockTracker.relocate(b.id,h[0],h[1],h[2],h[3]);
                if(du*float(frameWidth)>=1.0f||dv*float(frameHeight)>=1.0f)broughtBack.insert(b.id);
            }
            changedIds.clear();
            blockTracker.feed(blocks,reading.sure,readAt,stillThere,lettersThere,lettersChanged);
            // remember the look of every block that was read now, forget the ones no longer followed
            const auto followed=blockTracker.shown();
            std::unordered_map<uint64_t,std::vector<uint8_t>> kept;
            for(const auto& b:followed){
                if(b.missedReads==0&&b.lastSeenMs==readAt){
                    // read (or confirmed) now: a block only confirmed keeps the look it was read with
                    const bool confirmed=blockLooks.count(b.id)&&std::none_of(blocks.begin(),blocks.end(),[&](const screentext::Block& x){return screentext::blockIou(x,screentext::Block{L"",b.u0,b.v0,b.u1,b.v1})>0.3f;});
                    auto g=confirmed?blockLooks[b.id]:look(b);
                    if(!g.empty())kept[b.id]=std::move(g);
                }else if(const auto old=blockLooks.find(b.id);old!=blockLooks.end())kept[b.id]=old->second;
            }
            blockLooks=std::move(kept);
            const auto forgotten=[&](const auto& g){return std::none_of(followed.begin(),followed.end(),[&](const auto& b){return b.id==g.first;});};
            std::erase_if(blockGlyphs,forgotten);std::erase_if(blockHome,forgotten);
            for(const auto& b:followed){
                if(!b.readNow)continue; // (a dialogue that went on: the strokes there now are those of the next line)
                const auto at=corner(b);
                auto& g=blockGlyphs[b.id];
                if(!b.resized&&g.present(crop,at[0],at[1],true))continue; // the strokes it has are good
                if(g.learn(crop,at[0],at[1],at[2],at[3]))blockHome[b.id]={b.u0,b.v0,b.u1,b.v1};
                else{blockGlyphs.erase(b.id);blockHome.erase(b.id);}
            }
            if(o.follow&&frameWidth&&frameHeight&&!crop.rgba.empty()&&capturedMs){
                // The blocks seen in this read give the follower their look (a template cut from the picture the OCR read)
                // and their box; the ones not seen now are followed on from the pictures that come.
                SeedBatch batch;
                batch.valid=true;batch.epoch=generation;batch.t0=capturedMs;
                batch.frameW=int(frameWidth);batch.frameH=int(frameHeight);
                const uint32_t cell=factor*uint32_t(std::max(1.0,std::ceil(double(frameWidth)/double(factor)/1280.0)));
                batch.factor=int(cell);
                std::unordered_map<uint64_t,std::array<float,4>> now;
                {std::lock_guard lock(mutex);now=followBoxes;}
                for(const auto& b:followed){
                    batch.keep.push_back(b.id);
                    if(!b.readNow)continue; // only a read of this very text says where it is (not "JJSF-lid" for "Hide", 60 px off)
                    // this block's box in the read: the block of the read with its text that is nearest to where it is followed now
                    float cu=(b.u0+b.u1)/2,cv=(b.v0+b.v1)/2;
                    if(const auto at=now.find(b.id);at!=now.end()){cu=(at->second[0]+at->second[2])/2;cv=(at->second[1]+at->second[3])/2;}
                    const screentext::Block* best=nullptr;float bestDist=1e9f;
                    for(const auto& x:blocks){
                        if(!screentext::similarAtLeast(x.text,b.text,0.6))continue;
                        const float d=std::hypot((x.u0+x.u1)/2-cu,((x.v0+x.v1)/2-cv)*float(frameHeight)/float(frameWidth));
                        if(d<bestDist){bestDist=d;best=&x;}
                    }
                    if(!best)for(const auto& x:blocks){
                        const float iou=screentext::blockIou(x,screentext::Block{L"",b.u0,b.v0,b.u1,b.v1});
                        if(iou>=0.3f&&(!best||1.0f-iou<bestDist)){bestDist=1.0f-iou;best=&x;}
                    }
                    if(!best)continue;
                    if(!screentext::sameExtent(*best,b))continue; // part of the line, or one that ran into the scenery or the text beside it: its box is not the block's (the follower goes on with the template it has)
                    // (a block that did not move keeps the box it has: the read's is a few pixels off, another few every time. One that is not
                    // followed now has the box the tracker gave it, which knows more reads than this one.)
                    const float restU=0.5625f*b.lineH,restV=0.8f*b.lineH;
                    const bool rests=!now.count(b.id)||(std::fabs((best->u0+best->u1)-(b.u0+b.u1))<=2*restU&&std::fabs((best->v0+best->v1)-(b.v0+b.v1))<=2*restV);
                    const float su=rests?0.0f:((best->u0+best->u1)-(b.u0+b.u1))/2,sv=rests?0.0f:((best->v0+best->v1)-(b.v0+b.v1))/2; // (it moved: the box, not its size)
                    const float su0=b.u0+su,sv0=b.v0+sv,su1=b.u1+su,sv1=b.v1+sv;
                    const double bx0=double(su0)*frameWidth,by0=double(sv0)*frameHeight,bx1=double(su1)*frameWidth,by1=double(sv1)*frameHeight;
                    const double h=by1-by0;
                    const double padX=std::max(3.0*cell,0.4*h),padY=std::max(2.0*cell,0.3*h);
                    const int gxMin=int((left+cell-1)/cell),gyMin=int((top+cell-1)/cell);
                    const int gxMax=int((uint64_t(left)+uint64_t(crop.w)*factor)/cell),gyMax=int((uint64_t(top)+uint64_t(crop.h)*factor)/cell);
                    const int gx0=std::max(gxMin,int(std::floor((bx0-padX)/cell))),gy0=std::max(gyMin,int(std::floor((by0-padY)/cell)));
                    const int gx1=std::min(gxMax,int(std::ceil((bx1+padX)/cell)));
                    int gy1=std::min(gyMax,int(std::ceil((by1+padY)/cell)));
                    // a large paragraph is followed by its first lines (matching all of it would cost too much)
                    if(gx1>gx0)gy1=std::min(gy1,gy0+30000/(gx1-gx0));
                    if(gx1-gx0<4||gy1-gy0<2)continue;
                    follow::Seed seed;
                    seed.id=b.id;seed.tx=gx0*int(cell);seed.ty=gy0*int(cell);seed.box={bx0,by0,bx1,by1};seed.resized=b.resized||broughtBack.count(b.id);
                    seed.tmpl=cellsFromCrop(crop,left,top,factor,cell,gx0,gy0,gx1-gx0,gy1-gy0);
                    if(seed.tmpl.empty())continue;
                    batch.seeds.push_back(std::move(seed));
                }
                {std::lock_guard lock(followMutex);pendingSeeds=std::move(batch);}
                if(followWake)SetEvent(followWake);
            }
        }else{blockTracker.reset();blockLooks.clear();blockGlyphs.clear();blockHome.clear();}
        if(o.blocks&&!debugDir.empty()){
            std::string dump;
            for(const auto& b:blocks)dump+=std::format(" [{:.3f},{:.3f},{:.3f},{:.3f} lines={} lh={:.4f} \"{}\"]",b.u0,b.v0,b.u1,b.v1,b.lines,b.lineH,utf8(b.text));
            log::info("screen-text-debug",std::format("blocks={} frame={}x{} crop={}x{}@{},{} factor={}{}",blocks.size(),frameWidth,frameHeight,crop.w,crop.h,left,top,factor,dump));
        }
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        if(!debugDir.empty()){
            log::info("screen-text-debug",std::format("words={} sure={} ms={:.1f} raw=\"{}\" kept=\"{}\" text=\"{}\" shown=\"{}\"",
                rawWords,reading.sure,ms,rawText,joined(words),utf8(text),utf8(tracker.shown())));
            if(debugImages<40&&nowMs()-debugImageAt>=2000){
                debugImageAt=nowMs();
                saveBmp(crop,debugDir/std::format("area-{:02}.bmp",debugImages++));
            }
        }
        {
            std::lock_guard lock(mutex);
            ++published.reads;published.readMs=ms;published.reading=text;published.words=rawWords;
            // stop() or a new source in the meantime: that line is not this picture's
            if(changed&&epoch.load()==generation){published.text=tracker.shown();published.passed=tracker.passed();published.passedCount=tracker.passedCount();++published.sequence;}
            if(epoch.load()==generation){publishedBlocks=blockTracker.shown();publishedChanged=changedIds;}
        }
        busy.store(false);
        ++summaryReads;summaryMs+=ms;
        if(nowMs()-summaryAt>=60000){
            // Diagnostics carry timing only, never the text read from the picture.
            log::info("screen-text",std::format("reads={} avgMs={:.1f} crop={}x{} factor={}",summaryReads,
                summaryReads?summaryMs/double(summaryReads):0.0,crop.w,crop.h,factor));
            summaryAt=nowMs();summaryReads=0;summaryMs=0;
        }
    }
    reader.close();
    SetEvent(done);
}


void ScreenTextCapture::State::runFollow(){
    follow::Follower follower;
    uint64_t followEpoch=0;
    uint64_t steps=0,fed=0,found=0;double stepMs=0;
    int64_t summaryAt=nowMs();
    while(!shutdown.load()){
        HANDLE events[2]={followWake,followGpuDone};
        WaitForMultipleObjects(2,events,FALSE,50);
        if(shutdown.load())break;
        const uint64_t generation=epoch.load();
        const bool on=armed.load()&&followOn.load();
        if(!on||followEpoch!=generation){
            // stopped, or another picture: nothing followed any more
            if(follower.size()){follower.reset();}
            followEpoch=generation;
            {
                // a read of the new generation may already have handed over its blocks: only older ones are dropped
                std::lock_guard lock(followMutex);
                if(pendingSeeds.epoch!=generation)pendingSeeds=SeedBatch{};
                plan=FollowPlan{};
            }
            {std::lock_guard lock(mutex);followBoxes.clear();followMovingLost.clear();followMoved.clear();followLostAny.clear();}
        }
        // copies that landed: oldest first (frames in order); with the follower off they are only let go
        std::array<int,kFollowSlots> landed{};
        unsigned count=0;
        for(unsigned i=0;i<kFollowSlots;++i){
            auto& slot=followSlots[i];
            if(slot.state.load(std::memory_order_acquire)!=2)continue;
            const uint64_t completed=slot.fence?slot.fence->GetCompletedValue():UINT64_MAX;
            if(completed!=UINT64_MAX&&completed<slot.value)continue;
            landed[count++]=int(i);
        }
        std::sort(landed.begin(),landed.begin()+count,[&](int a,int b){return followSlots[size_t(a)].order<followSlots[size_t(b)].order;});
        if(!on){
            for(unsigned k=0;k<count;++k)followSlots[size_t(landed[k])].state.store(0,std::memory_order_release);
            continue;
        }
        const auto begin=std::chrono::steady_clock::now();
        SeedBatch batch;
        {std::lock_guard lock(followMutex);if(pendingSeeds.valid){batch=std::move(pendingSeeds);pendingSeeds=SeedBatch{};}}
        if(batch.valid&&batch.epoch==generation){
            follower.setFrame(batch.frameW,batch.frameH,batch.factor);
            follower.seed(batch.t0,batch.seeds,batch.keep);
        }
        for(unsigned k=0;k<count;++k){
            auto& slot=followSlots[size_t(landed[k])];
            const bool usable=slot.epoch==generation&&slot.fence&&int(slot.frameWidth)==follower.frameWidth()&&int(slot.frameHeight)==follower.frameHeight()&&follower.size()>0;
            void* mapped=nullptr;
            if(usable){
                const D3D12_RANGE readRange{0,size_t(slot.used)};
                if(FAILED(slot.buffer->Map(0,&readRange,&mapped)))mapped=nullptr;
            }
            if(mapped){
                for(const auto& piece:slot.pieces){
                    const auto gray=windowGray(static_cast<const uint8_t*>(mapped)+piece.offset,piece.pitch,slot.format,slot.hdrMode,
                                               uint32_t(piece.window.w),uint32_t(piece.window.h),uint32_t(follower.factor()));
                    ++fed;
                    if(follower.feed(piece.window,gray,slot.capturedMs))++found;
                }
                const D3D12_RANGE none{0,0};
                slot.buffer->Unmap(0,&none);
                follower.endFrame(slot.capturedMs);
            }
            slot.state.store(0,std::memory_order_release);
        }
        // publish: where the blocks are now, and what to copy next
        const auto placed=follower.placed(nowMs());
        if(debugEnabled()&&steps%3==0&&!placed.empty()){
            std::string line;
            for(const auto& p:placed)line+=std::format(" [id{} x={:.0f} y={:.0f} lostFor={} lost={} pin={} pan={}]",p.id,p.box.x0,p.box.y0,p.lostForMs,int(p.lost),int(p.pinned),int(p.panning));
            log::info("follow-debug",std::format("step={} windows={}{}",steps,follower.windows(nowMs()).size(),line));
        }
        {
            std::lock_guard lock(mutex);
            followBoxes.clear();followMovingLost.clear();followMoved.clear();followLostAny.clear();
            followPanning=false;
            const double fw=std::max(1,follower.frameWidth()),fh=std::max(1,follower.frameHeight());
            if(epoch.load()==generation)
                for(const auto& p:placed){
                    if(p.panning)followPanning=true;
                    if(p.lostForMs>0)followLostAny[p.id]=p.lostForMs;
                    if(p.recentlyMoving)followMoved.insert(p.id);
                    if(p.lostForMs>0&&p.recentlyMoving)followMovingLost[p.id]=p.lostForMs;
                }
            if(epoch.load()==generation)
                for(const auto& p:placed)if(!p.lost)followBoxes[p.id]={float(p.box.x0/fw),float(p.box.y0/fh),float(p.box.x1/fw),float(p.box.y1/fh)};
        }
        {
            auto windows=follower.windows(nowMs());
            std::lock_guard lock(followMutex);
            plan.epoch=generation;plan.frameW=follower.frameWidth();plan.frameH=follower.frameHeight();plan.windows=std::move(windows);
        }
        stepMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        ++steps;
        if(nowMs()-summaryAt>=60000){
            // timing and counts only, never the text
            const auto c=follower.takeCounters();
            if(fed)log::info("screen-text",std::format("follow windows={} found={} avgStepMs={:.2f} followed={} lookalike={} onNeighbour={} carried={} cameraTurns={}",fed,found,steps?stepMs/double(steps):0.0,follower.size(),c.lookalike,c.neighbour,c.carried,c.pans));
            summaryAt=nowMs();steps=fed=found=0;stepMs=0;
        }
    }
    SetEvent(followDone);
}

bool ScreenTextCapture::State::recordFollow(ID3D12GraphicsCommandList* list,const PresentCapture::Frame& frame){
    if(!followOn.load(std::memory_order_relaxed)||!armed.load(std::memory_order_relaxed)||!list||!frame.texture||frame.generated||followPending>=0)return false;
    const int64_t now=nowMs();
    if(now-lastFollowMs<8)return false; // at most ~120 copies a second
    const uint32_t bpp=bytesPerPixel(frame.format);
    if(!bpp)return false;
    std::vector<follow::Window> windows;
    {
        std::unique_lock lock(followMutex,std::try_to_lock);
        if(!lock)return false; // never wait on the follower here
        if(plan.epoch!=epoch.load()||plan.frameW!=int(frame.width)||plan.frameH!=int(frame.height)||plan.windows.empty())return false;
        windows=plan.windows;
    }
    unsigned index=kFollowSlots;
    for(unsigned i=0;i<kFollowSlots;++i){
        int expected=0;
        if(followSlots[i].state.compare_exchange_strong(expected,1,std::memory_order_acquire)){index=i;break;}
    }
    if(index==kFollowSlots)return false;
    auto& slot=followSlots[index];
    auto release=[&]{slot.state.store(0,std::memory_order_release);return false;};
    slot.pieces.clear();
    uint64_t bytes=0;
    for(const auto& w:windows){
        if(w.w<=0||w.h<=0||w.x<0||w.y<0||uint32_t(w.x+w.w)>frame.width||uint32_t(w.y+w.h)>frame.height)continue;
        FollowSlot::Piece piece;
        piece.window=w;
        piece.pitch=(uint32_t(w.w)*bpp+D3D12_TEXTURE_DATA_PITCH_ALIGNMENT-1)&~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT-1);
        piece.offset=(bytes+D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT-1)&~uint64_t(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT-1);
        bytes=piece.offset+uint64_t(piece.pitch)*uint64_t(w.h);
        slot.pieces.push_back(piece);
    }
    if(slot.pieces.empty())return release();
    ComPtr<ID3D12Device> device;
    if(FAILED(frame.texture->GetDevice(IID_PPV_ARGS(&device))))return release();
    if(!slot.buffer||slot.device.Get()!=device.Get()||slot.capacity<bytes){
        if(slot.buffer&&slot.fence&&slot.fence->GetCompletedValue()<slot.value)return release();
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=(bytes+65535)&~uint64_t(65535);desc.Height=1;desc.DepthOrArraySize=1;desc.MipLevels=1;
        desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> buffer;
        if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&buffer))))return release();
        slot.buffer=std::move(buffer);slot.device=device;slot.capacity=desc.Width;slot.fence.Reset();slot.value=0;
    }
    D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=frame.texture;barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COMMON;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1,&barrier);
    for(const auto& piece:slot.pieces){
        D3D12_TEXTURE_COPY_LOCATION target{},source{};
        target.pResource=slot.buffer.Get();target.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        target.PlacedFootprint.Offset=piece.offset;
        target.PlacedFootprint.Footprint={frame.format,UINT(piece.window.w),UINT(piece.window.h),1,piece.pitch};
        source.pResource=frame.texture;source.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;source.SubresourceIndex=0;
        const D3D12_BOX box{UINT(piece.window.x),UINT(piece.window.y),0,UINT(piece.window.x+piece.window.w),UINT(piece.window.y+piece.window.h),1};
        list->CopyTextureRegion(&target,0,0,0,&source,&box);
    }
    std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);
    list->ResourceBarrier(1,&barrier);
    slot.used=bytes;slot.format=frame.format;slot.hdrMode=frame.hdrMode;
    slot.frameWidth=frame.width;slot.frameHeight=frame.height;slot.capturedMs=now;slot.epoch=epoch.load();
    followPending=int(index);lastFollowMs=now;
    return true;
}

ScreenTextCapture::ScreenTextCapture():state_(std::make_shared<State>()){}

ScreenTextCapture::~ScreenTextCapture(){
    auto& s=*state_;
    s.armed=false;s.shutdown=true;
    if(s.wake)SetEvent(s.wake);
    if(s.followWake)SetEvent(s.followWake);
    if(s.followWorker.joinable()){
        if(s.followDone&&WaitForSingleObject(s.followDone,3000)==WAIT_OBJECT_0)s.followWorker.join();
        else{
            s.followWorker.detach(); // the worker keeps the state alive until it returns
            log::error("screen-text","follower still busy at shutdown; worker detached");
            if(s.worker.joinable())s.worker.detach();
            return;
        }
    }
    if(s.worker.joinable()){
        if(s.done&&WaitForSingleObject(s.done,8000)==WAIT_OBJECT_0)s.worker.join();
        else{
            // A read still running in Windows OCR: the worker keeps the state alive until it returns.
            s.worker.detach();
            log::error("screen-text","OCR still busy at shutdown; worker detached");
            return;
        }
    }
    // Buffers go only once their last copy is done on the GPU.
    HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    for(auto& slot:s.slots){
        if(!slot.fence||!slot.buffer)continue;
        const uint64_t completed=slot.fence->GetCompletedValue();
        if(completed==UINT64_MAX||completed>=slot.value)continue;
        if(event&&SUCCEEDED(slot.fence->SetEventOnCompletion(slot.value,event))&&WaitForSingleObject(event,2000)==WAIT_OBJECT_0)continue;
        slot.buffer.Detach(); // never released under a copy still in flight
        log::error("screen-text","readback still pending at shutdown; buffer retained");
    }
    for(auto& slot:s.followSlots){
        if(!slot.fence||!slot.buffer)continue;
        const uint64_t completed=slot.fence->GetCompletedValue();
        if(completed==UINT64_MAX||completed>=slot.value)continue;
        if(event&&SUCCEEDED(slot.fence->SetEventOnCompletion(slot.value,event))&&WaitForSingleObject(event,2000)==WAIT_OBJECT_0)continue;
        slot.buffer.Detach();
        log::error("screen-text","follow readback still pending at shutdown; buffer retained");
    }
    if(event)CloseHandle(event);
}

void ScreenTextCapture::start(const ScreenTextOptions& requested){
    auto& s=*state_;
    ScreenTextOptions o=requested;
    // The region stays inside the picture and large enough to hold a line of text.
    o.x=std::clamp(std::isfinite(o.x)?o.x:0.0f,0.0f,0.95f);
    o.y=std::clamp(std::isfinite(o.y)?o.y:0.0f,0.0f,0.95f);
    o.w=std::clamp(std::isfinite(o.w)?o.w:1.0f,0.05f,1.0f-o.x);
    o.h=std::clamp(std::isfinite(o.h)?o.h:1.0f,0.05f,1.0f-o.y);
    o.intervalMs=std::clamp(o.intervalMs,100u,2000u);
    o.maxBlocks=std::clamp(o.maxBlocks,1u,256u);
    o.maxOcrWidth=std::clamp(o.maxOcrWidth,1280u,3840u);
    o.settleMs=std::min(o.settleMs,3000u);
    if(o.language.size()>35||o.language.empty()||!std::all_of(o.language.begin(),o.language.end(),[](wchar_t c){
        return (c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||c==L'-';}))o.language=L"en";
    std::lock_guard lock(s.mutex);
    if(!s.worker.joinable()){
        if(!s.wake||!s.gpuDone||!s.done){s.published.failed=true;s.published.error=L"无法启动画面文字识别";return;}
        try{s.worker=std::thread([state=state_]{state->run();});}
        catch(const std::exception&){s.published.failed=true;s.published.error=L"无法启动画面文字识别";return;}
    }
    s.followOn=o.blocks&&o.follow;
    if(s.followOn.load()&&!s.followWorker.joinable()&&s.followWake&&s.followGpuDone&&s.followDone){
        try{s.followWorker=std::thread([state=state_]{state->runFollow();});}
        catch(const std::exception&){s.followOn=false;log::warn("screen-text","cannot start the follower thread");}
    }
    const bool changed=!(o==s.options);
    // (a dragged custom region changes on every slider step: only language/filter changes are logged)
    const bool noted=o.language!=s.options.language||o.centeredOnly!=s.options.centeredOnly||o.intervalMs!=s.options.intervalMs;
    s.options=o;
    s.region={o.x,o.y,o.w,o.h};
    s.intervalMs=o.intervalMs;
    const bool wasArmed=s.armed.exchange(true);
    if(!wasArmed||changed){
        ++s.epoch;
        if(!s.published.text.empty()){s.published.text.clear();++s.published.sequence;}
        s.publishedBlocks.clear();s.publishedChanged.clear();
        s.followBoxes.clear();s.followMovingLost.clear();s.followMoved.clear();s.followLostAny.clear();
        if(s.followWake)SetEvent(s.followWake);
    }
    if(!wasArmed){
        s.published.reads=0;
        log::info("screen-text",std::format("enabled region={:.3f},{:.3f},{:.3f},{:.3f} centred={} language={} intervalMs={} slots={}",
            o.x,o.y,o.w,o.h,o.centeredOnly,utf8(o.language),o.intervalMs,kSlots));
    }else if(noted){
        log::info("screen-text",std::format("options region={:.3f},{:.3f},{:.3f},{:.3f} centred={} language={}",
            o.x,o.y,o.w,o.h,o.centeredOnly,utf8(o.language)));
    }
    s.published.active=true;
    SetEvent(s.wake);
}

void ScreenTextCapture::stop(){
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    if(!s.armed.exchange(false))return;
    ++s.epoch;
    if(s.followWake)SetEvent(s.followWake);
    s.published.active=false;
    s.publishedBlocks.clear();s.publishedChanged.clear();
    s.followBoxes.clear();s.followMovingLost.clear();s.followMoved.clear();s.followLostAny.clear();
    if(!s.published.text.empty()){s.published.text.clear();++s.published.sequence;}
    log::info("screen-text",std::format("disabled reads={}",s.published.reads));
    if(s.wake)SetEvent(s.wake);
}

void ScreenTextCapture::sessionEnded(){
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    ++s.epoch;
    s.publishedBlocks.clear();s.publishedChanged.clear();
    s.followBoxes.clear();s.followMovingLost.clear();s.followMoved.clear();s.followLostAny.clear();
    if(!s.published.text.empty()){s.published.text.clear();++s.published.sequence;}
    if(s.wake)SetEvent(s.wake);
    if(s.followWake)SetEvent(s.followWake);
}

ScreenTextStatus ScreenTextCapture::status()const{
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    ScreenTextStatus out=s.published;
    out.active=s.armed.load();
    const int64_t now=nowMs();
    out.blocks.reserve(s.publishedBlocks.size());
    for(const auto& b:s.publishedBlocks){
        ScreenTextBlock block;
        block.id=b.id;block.text=b.text;block.u0=b.u0;block.v0=b.v0;block.u1=b.u1;block.v1=b.v1;
        block.lines=b.lines;block.lineH=b.lineH;block.missedReads=b.missedReads;block.replaced=b.replaced;block.swaps=b.swaps;block.passed=b.passed;block.passedCount=b.passedCount;block.hasColor=b.hasColor;block.rgb=b.rgb;
        block.recentlyMoving=s.followMoved.count(b.id)>0;
        block.panning=s.followPanning;
        block.pictureChanged=s.publishedChanged.count(b.id)>0;
        if(const auto any=s.followLostAny.find(b.id);any!=s.followLostAny.end())block.followLostMs=any->second;
        if(const auto lost=s.followMovingLost.find(b.id);lost!=s.followMovingLost.end())block.movingLostMs=lost->second;
        if(const auto at=s.followBoxes.find(b.id);at!=s.followBoxes.end()){
            block.u0=at->second[0];block.v0=at->second[1];block.u1=at->second[2];block.v1=at->second[3];
            block.followed=true;
        }
        // A reader that stopped (source lost, GPU stall) must not keep a block on screen for ever:
        // when no read has come for a few intervals, the block counts as missed.
        const int64_t age=std::max<int64_t>(0,now-b.lastSeenMs);
        if(b.missedReads||age>int64_t(s.intervalMs.load())*3+1500){
            block.missedReads=std::max<uint32_t>(b.missedReads,2);
            block.unseenMs=age;
        }
        out.blocks.push_back(std::move(block));
    }
    return out;
}

bool ScreenTextCapture::record(ID3D12GraphicsCommandList* list,const Frame& frame){
    const bool read=recordRead(list,frame);
    const bool follow=state_->recordFollow(list,frame);
    return read||follow;
}

bool ScreenTextCapture::recordRead(ID3D12GraphicsCommandList* list,const Frame& frame){
    auto& s=*state_;
    // Off, a generated (interpolated) frame, a read still in flight or not yet due: nothing.
    if(!s.armed.load(std::memory_order_relaxed)||!list||!frame.texture||frame.generated||s.pending>=0||s.busy.load())return false;
    const int64_t now=nowMs();
    if(now-s.lastRecordMs<int64_t(s.intervalMs.load()))return false;
    const uint32_t bpp=bytesPerPixel(frame.format);
    if(!bpp){
        if(!s.formatLogged){s.formatLogged=true;log::warn("screen-text",std::format("unsupported output format {}",unsigned(frame.format)));}
        return false;
    }
    if(frame.width<32||frame.height<32)return false;
    State::Region r;
    {
        std::unique_lock lock(s.mutex,std::try_to_lock);
        if(!lock)return false; // never wait on the UI or the worker here
        r=s.region;
    }
    const uint64_t generation=s.epoch.load();
    auto edge=[](float f,uint32_t size){return uint32_t(std::lround(std::clamp(f,0.0f,1.0f)*float(size)));};
    // The read area starts on a multiple of 8 pixels (the OCR crop is averaged down by a whole factor and the follower cuts its templates on a
    // grid of cells of up to 8 pixels): from an odd start the templates were cut one pixel off and the boxes crept sideways with every read.
    const uint32_t x0=edge(r.x,frame.width)&~7u,y0=edge(r.y,frame.height)&~7u;
    const uint32_t x1=std::min(frame.width,edge(r.x+r.w,frame.width)),y1=std::min(frame.height,edge(r.y+r.h,frame.height));
    if(x1<x0+16||y1<y0+8)return false;
    const uint32_t width=x1-x0,height=y1-y0;
    const uint32_t pitch=(width*bpp+D3D12_TEXTURE_DATA_PITCH_ALIGNMENT-1)&~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT-1);
    const uint64_t bytes=uint64_t(pitch)*height;
    unsigned index=kSlots;
    for(unsigned i=0;i<kSlots;++i){
        int expected=0;
        if(s.slots[i].state.compare_exchange_strong(expected,1,std::memory_order_acquire)){index=i;break;}
    }
    if(index==kSlots)return false;
    auto& slot=s.slots[index];
    auto release=[&]{slot.state.store(0,std::memory_order_release);return false;};
    ComPtr<ID3D12Device> device;
    if(FAILED(frame.texture->GetDevice(IID_PPV_ARGS(&device))))return release();
    if(!slot.buffer||slot.device.Get()!=device.Get()||slot.capacity<bytes){
        // the old buffer may only go once its last copy is done
        if(slot.buffer&&slot.fence&&slot.fence->GetCompletedValue()<slot.value)return release();
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=(bytes+65535)&~uint64_t(65535);desc.Height=1;desc.DepthOrArraySize=1;desc.MipLevels=1;
        desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> buffer;
        const HRESULT hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&buffer));
        if(FAILED(hr)){
            if(!s.allocationLogged){s.allocationLogged=true;log::error("screen-text",std::format("readback {}x{} hr=0x{:08X}",width,height,unsigned(hr)));}
            return release();
        }
        slot.buffer=std::move(buffer);slot.device=device;slot.capacity=desc.Width;slot.fence.Reset();slot.value=0;
    }
    D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=frame.texture;barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COMMON;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
    list->ResourceBarrier(1,&barrier);
    D3D12_TEXTURE_COPY_LOCATION target{},source{};
    target.pResource=slot.buffer.Get();target.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    target.PlacedFootprint.Offset=0;target.PlacedFootprint.Footprint={frame.format,width,height,1,pitch};
    source.pResource=frame.texture;source.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;source.SubresourceIndex=0;
    const D3D12_BOX box{x0,y0,0,x1,y1,1};
    list->CopyTextureRegion(&target,0,0,0,&source,&box);
    std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);
    list->ResourceBarrier(1,&barrier); // back in COMMON, as the presenter hands it over
    slot.format=frame.format;slot.width=width;slot.height=height;slot.pitch=pitch;slot.hdrMode=frame.hdrMode;
    slot.frameWidth=frame.width;slot.frameHeight=frame.height;slot.left=x0;slot.top=y0;slot.epoch=generation;slot.capturedMs=now;
    s.pending=int(index);s.lastRecordMs=now;
    return true;
}

void ScreenTextCapture::submitted(ID3D12Fence* fence,uint64_t value){
    auto& s=*state_;
    if(s.followPending>=0){
        auto& slot=s.followSlots[size_t(s.followPending)];
        s.followPending=-1;
        if(!fence||!value)slot.state.store(0,std::memory_order_release);
        else{
            slot.fence=fence;slot.value=value;slot.order=++s.followOrder;
            slot.state.store(2,std::memory_order_release);
            if(s.followGpuDone)fence->SetEventOnCompletion(value,s.followGpuDone); // wakes the follower when the copy lands
        }
    }
    if(s.pending<0)return;
    auto& slot=s.slots[size_t(s.pending)];
    s.pending=-1;
    if(!fence||!value){slot.state.store(0,std::memory_order_release);return;}
    slot.fence=fence;slot.value=value;slot.order=++s.nextOrder;
    slot.state.store(2,std::memory_order_release);
    if(s.gpuDone)fence->SetEventOnCompletion(value,s.gpuDone); // wakes the worker when the copy lands
    if(s.wake)SetEvent(s.wake);
}

void ScreenTextCapture::discarded(){
    auto& s=*state_;
    if(s.followPending>=0){
        s.followSlots[size_t(s.followPending)].state.store(0,std::memory_order_release);
        s.followPending=-1;
    }
    if(s.pending<0)return;
    s.slots[size_t(s.pending)].state.store(0,std::memory_order_release);
    s.pending=-1;
}

bool screenTextLanguageInstalled(const std::wstring& tag){
    const auto primary=primaryTag(tag.empty()?std::wstring(L"en"):tag);
    try{
        for(const auto& language:winrt::Windows::Media::Ocr::OcrEngine::AvailableRecognizerLanguages()){
            const auto name=language.LanguageTag();
            if(primaryTag(std::wstring(name.c_str(),name.size()))==primary)return true;
        }
    }catch(const winrt::hresult_error& e){
        log::warn("screen-text",std::format("OCR languages hr=0x{:08X}",uint32_t(e.code())));
    }
    return false;
}

} // namespace veyra::engine
