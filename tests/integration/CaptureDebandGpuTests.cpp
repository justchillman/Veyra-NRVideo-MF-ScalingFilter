#include "veyra/pipeline/EnhanceGraph.h"
#include "veyra/gfx/D3D12DeviceContext.h"
#include "veyra/gfx/CommandSlotRing.h"
#include "CaptureFormatGpuCases.h"
#include <DirectXPackedVector.h>
#include <bit>
#include <cmath>
#include <iostream>
#include <vector>
#include <string_view>
extern "C" {
#include <libavutil/frame.h>
}
using namespace veyra;
using namespace veyra::pipeline;
namespace {
constexpr unsigned W=32,H=16;
using Pixel=std::array<float,4>;

bool shaderCase(gfx::D3D12DeviceContext& ctx,gfx::CommandSlotRing& ring,
                const std::vector<Pixel>& input,std::vector<float>& output,float strength=1.0f){
    auto* d=ctx.device();
    auto src=makeTexture(d,W,H,DXGI_FORMAT_R16G16B16A16_FLOAT,true);
    auto dst=makeTexture(d,W,H,DXGI_FORMAT_R16G16B16A16_FLOAT,true);
    if(!src||!dst)return false;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};UINT64 size=0;
    const auto desc=src->GetDesc();d->GetCopyableFootprints(&desc,0,1,0,&fp,nullptr,nullptr,&size);
    auto upload=makeUploadBuffer(d,size);if(!upload)return false;
    void* data=nullptr;D3D12_RANGE noRead{};if(FAILED(upload->Map(0,&noRead,&data)))return false;
    for(unsigned y=0;y<H;++y){auto* row=reinterpret_cast<uint16_t*>(static_cast<uint8_t*>(data)+fp.Offset+size_t(y)*fp.Footprint.RowPitch);
        for(unsigned x=0;x<W;++x)for(unsigned c=0;c<4;++c)row[x*4+c]=DirectX::PackedVector::XMConvertFloatToHalf(input[y*W+x][c]);}
    upload->Unmap(0,nullptr);
    ComputePass pass;std::vector<uint8_t> cs;
    if(!pass.loadShader("CaptureDeband.dxil",cs)||!pass.create(d,cs,2,1,1,4))return false;
    makeSrv(d,src.Get(),DXGI_FORMAT_R16G16B16A16_FLOAT,cpuHandleOf(pass,0));
    makeUav(d,dst.Get(),DXGI_FORMAT_R16G16B16A16_FLOAT,cpuHandleOf(pass,1));
    Status status;unsigned slot=0;auto* list=ring.acquireNext(slot,status);if(!list)return false;
    StateTracker tracker;tracker.transition(list,src.Get(),D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=upload.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;from.PlacedFootprint=fp;
    to.pResource=src.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
    tracker.transition(list,src.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    tracker.transition(list,dst.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const float constants[4]={std::bit_cast<float>(W),std::bit_cast<float>(H),strength,0};
    pass.bind(list,constants,gpuHandleOf(pass,0).ptr,gpuHandleOf(pass,1).ptr);list->Dispatch((W+7)/8,(H+7)/8,1);
    tracker.uavBarrier(list,dst.Get());tracker.transition(list,dst.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    return ring.submitAndSignal(slot)&&ring.waitIdle()&&captureReadFp16(ctx,ring,dst.Get(),output);
}

float srgbEncode(float v){return v<=0.0031308f?12.92f*v:1.055f*std::pow(v,1.0f/2.4f)-0.055f;}
float srgbDecode(float v){return v<=0.04045f?v/12.92f:std::pow((v+0.055f)/1.055f,2.4f);}
float halfRound(float v){return DirectX::PackedVector::XMConvertHalfToFloat(DirectX::PackedVector::XMConvertFloatToHalf(v));}

bool numericReference(gfx::D3D12DeviceContext& ctx,gfx::CommandSlotRing& ring){
    std::vector<Pixel> input(W*H);
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
        // Separate near-black, midtone and near-white bands, with 8-bit-like steps.
        float code=(y<5?0.001f:y<10?0.48f:0.965f)+float(x/4)*0.002f;
        input[y*W+x]={srgbDecode(code),srgbDecode(code*0.98f),srgbDecode(code*0.96f),0.37f};
    }
    const int dx[4]={4,-4,0,0},dy[4]={0,0,4,-4};
    double worst=0;bool ok=true;
    for(float strength:{0.0f,0.35f,1.0f,2.0f}){
        std::vector<float> gpu;if(!shaderCase(ctx,ring,input,gpu,strength)||gpu.size()!=W*H*4)return false;
        for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
            float center[3],sum[3];
            for(int c=0;c<3;++c)sum[c]=center[c]=srgbEncode(halfRound(input[y*W+x][c]));
            float weights=1.0f;
            for(int dir=0;dir<4;++dir){
                float maxDelta=0,endpoint[3]{};
                for(int step=1;step<=4;++step){
                    int sx=std::clamp(int(x)+dx[dir]*step/4,0,int(W)-1);
                    int sy=std::clamp(int(y)+dy[dir]*step/4,0,int(H)-1);
                    for(int c=0;c<3;++c){endpoint[c]=srgbEncode(halfRound(input[sy*W+sx][c]));maxDelta=std::max(maxDelta,std::abs(endpoint[c]-center[c]));}
                }
                float t=std::clamp((maxDelta-2.0f/255.0f)/(4.0f/255.0f),0.0f,1.0f);
                float w=1.0f-t*t*(3.0f-2.0f*t);weights+=w;
                for(int c=0;c<3;++c)sum[c]+=endpoint[c]*w;
            }
            uint32_t h=x*1973u+y*9277u+26699u;h^=h>>16;h*=0x7feb352du;h^=h>>15;h*=0x846ca68bu;h^=h>>16;
            float noise=(float(h&65535u)/65535.0f-0.5f)/255.0f;
            for(int c=0;c<3;++c){
                float filtered=std::clamp(sum[c]/weights+noise*std::clamp((weights-1.0f)/4.0f,0.0f,1.0f),0.0f,1.0f);
                float code=std::clamp(center[c]+strength*(filtered-center[c]),0.0f,1.0f);
                float expected=strength==0?halfRound(input[y*W+x][c]):halfRound(srgbDecode(code));
                double error=std::abs(double(gpu[(y*W+x)*4+c])-expected);worst=std::max(worst,error);
                ok &= error<=0.0010;
            }
            ok &= gpu[(y*W+x)*4+3]==halfRound(input[y*W+x][3]);
        }
    }
    std::cout<<"SHADER CPU code-space reference 0/35/100/200 near-black/mid/near-white max_error="<<worst<<" tolerance=0.001 "<<(ok?"PASS":"FAIL")<<'\n';return ok;
}

bool strengthTransitions(gfx::D3D12DeviceContext& ctx,gfx::CommandSlotRing& ring){
    AVFrame* f=av_frame_alloc(); if(!f)return false;
    f->format=AV_PIX_FMT_RGBA; f->width=W; f->height=H;
    f->color_range=AVCOL_RANGE_JPEG; f->color_trc=AVCOL_TRC_IEC61966_2_1; f->colorspace=AVCOL_SPC_RGB;
    if(av_frame_get_buffer(f,32)<0){av_frame_free(&f);return false;}
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){auto* p=f->data[0]+y*f->linesize[0]+4*x;p[0]=p[1]=p[2]=uint8_t(100+x/4);p[3]=255;}
    EnhanceGraphDesc desc;desc.sourceWidth=desc.workWidth=W;desc.sourceHeight=desc.workHeight=H;
    desc.rgbInput=true;desc.enableNr=desc.enableSr=desc.enableFg=false;desc.noFeatures=true;
    EnhanceGraph graph(ctx,ring);bool ok=graph.initialize(desc)&&graph.createViews();
    unsigned n=0;std::vector<float> original;
    auto run=[&](int strength,SourceKind kind,bool resetExpected){
        EnhanceGraph::FrameOutputs out;std::vector<float> source,base;
        bool pass=graph.process(f,n*33.333,n==0,out,n+1,nullptr,nullptr,true,{},0,false,{},nullptr,nullptr,true,true,kind,strength);
        pass=pass&&out.historyReset==resetExpected;
        auto* a=graph.sourceReference(n%2);auto* b=graph.baseReference(n%2);
        pass=pass&&a&&b&&captureReadFp16(ctx,ring,a,source,D3D12_RESOURCE_STATE_COMMON)&&captureReadFp16(ctx,ring,b,base,D3D12_RESOURCE_STATE_COMMON);
        if(n==0)original=source;
        pass=pass&&source==original&&((strength<=0||kind!=SourceKind::CaptureCard)?base==source:base!=source);
        ++n;out={};return ring.drainQueue()&&pass;
    };
    ok=ok&&run(0,SourceKind::CaptureCard,true)&&run(0,SourceKind::CaptureCard,false)
       &&run(35,SourceKind::CaptureCard,true)&&run(35,SourceKind::CaptureCard,false)
       &&run(100,SourceKind::CaptureCard,true)&&run(200,SourceKind::CaptureCard,true)
       &&run(0,SourceKind::CaptureCard,true)&&run(200,SourceKind::File,false);
    ring.drainQueue();graph.shutdown();av_frame_free(&f);
    std::cout<<"GRAPH strength transitions and gating "<<(ok?"PASS":"FAIL")<<'\n';return ok;
}

bool hdrBypass(gfx::D3D12DeviceContext& ctx,gfx::CommandSlotRing& ring){
    AVFrame* f=av_frame_alloc();if(!f)return false;
    f->format=AV_PIX_FMT_P010;f->width=W;f->height=H;
    if(av_frame_get_buffer(f,32)<0){av_frame_free(&f);return false;}
    for(unsigned plane=0;plane<2;++plane)for(unsigned y=0;y<(plane?H/2:H);++y){
        auto* row=reinterpret_cast<uint16_t*>(f->data[plane]+y*f->linesize[plane]);
        for(unsigned x=0;x<W;++x)row[x]=uint16_t((plane?512:400+x)*64);
    }
    ColorDescription color;color.range=ColorRange::Limited;color.matrix=YuvMatrix::BT2020NCL;
    color.primaries=ColorPrimaries::BT2020;color.transfer=TransferFunction::PQ;
    EnhanceGraphDesc desc;desc.sourceWidth=desc.workWidth=W;desc.sourceHeight=desc.workHeight=H;
    desc.hdrInput=desc.hdrOutput=true;desc.captureBitDepth=10;
    desc.enableNr=desc.enableSr=desc.enableFg=false;desc.noFeatures=true;
    EnhanceGraph graph(ctx,ring);bool ok=graph.initialize(desc)&&graph.createViews();
    std::vector<float> a,b;
    for(unsigned i=0;i<2&&ok;++i){
        EnhanceGraph::FrameOutputs out;
        ok=graph.process(f,i*33.333,true,out,i+1,&color,nullptr,false,{},0,false,{},nullptr,nullptr,true,i==1,SourceKind::CaptureCard)
            &&captureReadFp16(ctx,ring,graph.diagnosticLinearInput(),i?b:a);
        out={};ok=ring.drainQueue()&&ok;
    }
    ok=ok&&!a.empty()&&a==b;ring.drainQueue();graph.shutdown();av_frame_free(&f);
    std::cout<<"GRAPH HDR capture bypass "<<(ok?"PASS":"FAIL")<<'\n';return ok;
}

bool transitionRetry(gfx::D3D12DeviceContext& ctx,gfx::CommandSlotRing& ring){
    AVFrame* f=av_frame_alloc();if(!f)return false;
    f->format=AV_PIX_FMT_RGBA;f->width=W;f->height=H;
    f->color_range=AVCOL_RANGE_JPEG;f->color_trc=AVCOL_TRC_IEC61966_2_1;f->colorspace=AVCOL_SPC_RGB;
    if(av_frame_get_buffer(f,32)<0){av_frame_free(&f);return false;}
    for(unsigned y=0;y<H;++y)std::memset(f->data[0]+y*f->linesize[0],128,W*4);
    EnhanceGraphDesc desc;desc.sourceWidth=desc.workWidth=W;desc.sourceHeight=desc.workHeight=H;
    desc.rgbInput=true;desc.enableNr=desc.enableSr=desc.enableFg=false;desc.noFeatures=true;
    EnhanceGraph graph(ctx,ring);bool ok=graph.initialize(desc)&&graph.createViews();
    auto process=[&](unsigned n,bool enabled,EnhanceGraph::FrameOutputs& out){
        return graph.process(f,n*33.333,n==0,out,n+1,nullptr,nullptr,false,{},0,false,{},nullptr,nullptr,true,enabled,SourceKind::CaptureCard);
    };
    EnhanceGraph::FrameOutputs held,second,failed,retry,next;
    ok=ok&&process(0,false,held)&&held.historyReset;
    ok=ok&&process(1,false,second)&&!second.historyReset;
    second={};
    const auto initialResets=graph.metrics().resetCount;
    const bool refusedOn=ok&&!process(2,true,failed);
    held={};failed={};
    const bool retryOn=process(2,true,retry)&&retry.historyReset&&graph.metrics().resetCount==initialResets+1;
    const auto epochOn=retry.batch.identity.epoch;
    // Keep the successful new-state lease live to reject its slot after one frame.
    ok=ok&&process(3,true,next)&&!next.historyReset&&next.batch.identity.epoch==epochOn;
    next={};const auto resetsOn=graph.metrics().resetCount;
    const bool refusedOff=ok&&!process(4,false,failed);
    retry={};failed={};
    const bool retryOff=process(4,false,retry)&&retry.historyReset&&graph.metrics().resetCount==resetsOn+1&&retry.batch.identity.epoch==epochOn+1;
    retry={};const bool stable=process(5,false,next)&&!next.historyReset;
    next={};ring.drainQueue();graph.shutdown();av_frame_free(&f);
    ok=ok&&refusedOn&&retryOn&&refusedOff&&retryOff&&stable;
    std::cout<<"GRAPH transition lease failure retry on="<<retryOn<<" off="<<retryOff<<" refused="<<(refusedOn&&refusedOff)<<" stable="<<stable<<'\n';return ok;
}

bool requiredReferenceFailure(gfx::D3D12DeviceContext& ctx,gfx::CommandSlotRing& ring){
    AVFrame* f=av_frame_alloc();if(!f)return false;
    f->format=AV_PIX_FMT_RGBA;f->width=W;f->height=H;
    f->color_range=AVCOL_RANGE_JPEG;f->color_trc=AVCOL_TRC_IEC61966_2_1;f->colorspace=AVCOL_SPC_RGB;
    if(av_frame_get_buffer(f,32)<0){av_frame_free(&f);return false;}
    for(unsigned y=0;y<H;++y)std::memset(f->data[0]+y*f->linesize[0],128,W*4);
    bool inject=true;unsigned failures=0;
    EnhanceGraphDesc desc;desc.sourceWidth=desc.workWidth=W;desc.sourceHeight=desc.workHeight=H;
    desc.rgbInput=true;desc.enableNr=desc.enableSr=desc.enableFg=false;desc.noFeatures=true;
    desc.comparisonReferenceAllocationFailProbe=[&](unsigned index){if(inject&&index==2){++failures;return true;}return false;};
    EnhanceGraph graph(ctx,ring);bool ok=graph.initialize(desc)&&graph.createViews();
    EnhanceGraph::FrameOutputs failed;
    const bool refused=ok&&!graph.process(f,0,true,failed,1,nullptr,nullptr,true,{},0,false,{},nullptr,nullptr,true,true,SourceKind::CaptureCard);
    inject=false;EnhanceGraph::FrameOutputs recovered;
    const bool retry=graph.process(f,33.333,true,recovered,2,nullptr,nullptr,true,{},0,false,{},nullptr,nullptr,true,true,SourceKind::CaptureCard);
    failed={};recovered={};ring.drainQueue();graph.shutdown();av_frame_free(&f);
    ok=refused&&retry&&failures>0;
    std::cout<<"GRAPH required-reference allocation failure refused="<<refused<<" recovery="<<retry<<" attempts="<<failures<<'\n';return ok;
}

bool referenceAllocationFailure(gfx::D3D12DeviceContext& ctx,gfx::CommandSlotRing& ring){
    AVFrame* f=av_frame_alloc();if(!f)return false;
    f->format=AV_PIX_FMT_RGBA;f->width=W;f->height=H;
    f->color_range=AVCOL_RANGE_JPEG;f->color_trc=AVCOL_TRC_IEC61966_2_1;f->colorspace=AVCOL_SPC_RGB;
    if(av_frame_get_buffer(f,32)<0){av_frame_free(&f);return false;}
    auto fill=[&](uint8_t value){for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){
        auto* p=f->data[0]+y*f->linesize[0]+4*x;p[0]=p[1]=p[2]=value;p[3]=255;}};
    bool inject=false;unsigned probes=0;
    EnhanceGraphDesc desc;desc.sourceWidth=desc.workWidth=W;desc.sourceHeight=desc.workHeight=H;
    desc.rgbInput=true;desc.enableNr=desc.enableSr=desc.enableFg=false;desc.noFeatures=true;
    desc.exclusion.enabled=true;
    desc.comparisonReferenceAllocationFailProbe=[&](unsigned index){++probes;return inject&&index==1;};
    EnhanceGraph graph(ctx,ring);bool ok=graph.initialize(desc)&&graph.createViews();
    std::vector<float> before,source,base;
    auto frame=[&](unsigned n,bool enabled,std::vector<float>& a,std::vector<float>& b){
        EnhanceGraph::FrameOutputs out;
        bool pass=graph.process(f,n*33.333,true,out,n+1,nullptr,nullptr,true,{},0,false,{},nullptr,nullptr,true,enabled,SourceKind::CaptureCard);
        auto* src=graph.sourceReference(n%2);auto* dst=graph.baseReference(n%2);
        pass=pass&&src&&dst&&captureReadFp16(ctx,ring,src,a,D3D12_RESOURCE_STATE_COMMON)&&captureReadFp16(ctx,ring,dst,b,D3D12_RESOURCE_STATE_COMMON);
        out={};return ring.drainQueue()&&pass;
    };
    fill(70);ok=ok&&frame(0,false,before,base);
    fill(160);probes=0;inject=true;ok=ok&&frame(1,true,source,base);
    const bool bypass=ok&&probes==2&&source!=before&&source==base;
    inject=false;std::vector<float> recoveredSource,recoveredBase;
    const bool recovered=frame(2,true,recoveredSource,recoveredBase)&&recoveredSource==source&&recoveredBase!=source;
    ok=bypass&&recovered;ring.drainQueue();graph.shutdown();av_frame_free(&f);
    std::cout<<"GRAPH protected-reference allocation failure bypass="<<bypass<<" recovery="<<recovered<<" probes="<<probes<<'\n';return ok;
}

bool graphCases(gfx::D3D12DeviceContext& ctx,gfx::CommandSlotRing& ring,bool shaderAvailable=true){
    AVFrame* f=av_frame_alloc();if(!f)return false;
    f->format=AV_PIX_FMT_RGBA;f->width=W;f->height=H;f->color_range=AVCOL_RANGE_JPEG;
    f->color_trc=AVCOL_TRC_IEC61966_2_1;f->colorspace=AVCOL_SPC_RGB;
    if(av_frame_get_buffer(f,32)<0){av_frame_free(&f);return false;}
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x){auto* p=f->data[0]+y*f->linesize[0]+4*x; p[0]=p[1]=p[2]=uint8_t(100+x/4);p[3]=255;}
    EnhanceGraphDesc desc;desc.sourceWidth=desc.workWidth=W;desc.sourceHeight=desc.workHeight=H;
    desc.rgbInput=true;desc.enableNr=desc.enableSr=desc.enableFg=false;desc.noFeatures=true;
    EnhanceGraph graph(ctx,ring);bool ok=graph.initialize(desc)&&graph.createViews();
    std::vector<float> original,base,processed,off;ID3D12Resource* initialBase=nullptr;
    auto run=[&](unsigned n,bool enabled,SourceKind kind,std::vector<float>& source,std::vector<float>& result){
        EnhanceGraph::FrameOutputs out;
        bool pass=graph.process(f,n*33.333,n==0,out,n+1,nullptr,nullptr,true,{},0,false,{},nullptr,nullptr,true,enabled,kind);
        auto* a=graph.sourceReference(n%2);auto* b=graph.baseReference(n%2);
        if(n==0)initialBase=b;
        if(n==1&&shaderAvailable)pass=pass&&a!=b&&b!=initialBase;
        pass=pass&&a&&b&&captureReadFp16(ctx,ring,a,source,D3D12_RESOURCE_STATE_COMMON)&&captureReadFp16(ctx,ring,b,result,D3D12_RESOURCE_STATE_COMMON);
        out={};return pass&&ring.drainQueue();
    };
    ok=ok&&run(0,false,SourceKind::CaptureCard,original,base)&&original==base;
    std::vector<float> input1;
    ok=ok&&run(1,true,SourceKind::CaptureCard,input1,processed)&&input1==original&&(shaderAvailable?processed!=original:processed==original);
    std::vector<float> input2;
    ok=ok&&run(2,false,SourceKind::CaptureCard,input2,off)&&input2==original&&off==original;
    for(auto kind:{SourceKind::File,SourceKind::RemotePlay,SourceKind::ScreenCapture,SourceKind::Moonlight,SourceKind::Xbox}){
        std::vector<float> src,result;ok=ok&&run(3,true,kind,src,result)&&src==original&&result==original;
    }
    ring.drainQueue();graph.shutdown();av_frame_free(&f);
    std::cout<<"GRAPH references/toggle/non-capture bypass "<<(ok?"PASS":"FAIL")<<'\n';return ok;
}
}
int main(int argc,char** argv){
    gfx::D3D12DeviceContext ctx;gfx::CommandSlotRing ring;Status status;
    if(!ctx.initialize({},status)||!ring.initialize(ctx.device(),ctx.directQueue(),ctx.fence(),ctx.fenceEvent(),4,status))return 2;
    if(argc==2&&std::string_view(argv[1])=="--missing-shader") return graphCases(ctx,ring,false)?0:1;
    bool ok=true;std::vector<Pixel> fixture(W*H,Pixel{0.2f,0.2f,0.2f,0.37f});
    std::vector<float> a,b;
    std::vector<float> zero, low, high, twice;
    bool strengths=shaderCase(ctx,ring,fixture,zero,0.0f)&&shaderCase(ctx,ring,fixture,low,0.35f)
        &&shaderCase(ctx,ring,fixture,high,1.0f)&&shaderCase(ctx,ring,fixture,twice,2.0f);
    bool exact=strengths, bounded=strengths, responsive=false, strengthAlpha=strengths;
    for(size_t i=0;strengths&&i<fixture.size();++i){
        const float original=DirectX::PackedVector::XMConvertHalfToFloat(DirectX::PackedVector::XMConvertFloatToHalf(fixture[i][0]));
        exact &= zero[i*4]==original;
        bounded &= twice[i*4]>=0.0f&&twice[i*4]<=1.0f;
        responsive |= low[i*4]!=high[i*4] && high[i*4]!=twice[i*4];
        strengthAlpha &= zero[i*4+3]==low[i*4+3]&&low[i*4+3]==high[i*4+3]&&high[i*4+3]==twice[i*4+3];
    }
    std::cout<<"SHADER strength zero="<<exact<<" responsive="<<responsive<<" bounded="<<bounded<<" alpha="<<strengthAlpha<<'\n';
    ok &= strengths&&exact&&bounded&&responsive&&strengthAlpha;
    bool ran=shaderCase(ctx,ring,fixture,a);ok&=ran;
    bool changed=false,alpha=true;for(size_t i=0;i<a.size();i+=4){changed|=std::abs(a[i]-0.2f)>0.0001f;alpha&=std::abs(a[i+3]-0.37f)<0.001f;}
    std::cout<<"SHADER flat dither="<<changed<<" alpha="<<alpha<<'\n';ok&=changed&&alpha;
    for(unsigned y=0;y<H;++y)for(unsigned x=0;x<W;++x)fixture[y*W+x]={0.16f+float(x/4)*0.001f,0.16f+float(x/4)*0.001f,0.16f+float(x/4)*0.001f,0.37f};
    ran=shaderCase(ctx,ring,fixture,a);ok&=ran;
    bool gradientChanged=false;for(size_t i=0;i<fixture.size()&&i*4<a.size();++i)gradientChanged|=std::abs(a[i*4]-fixture[i][0])>0.0002f;
    std::cout<<"SHADER stepped gradient changed="<<gradientChanged<<'\n';ok&=gradientChanged;
    // At x=10, a one-pixel barrier at x=12 must prevent the x=14 tap.
    fixture.assign(W*H,Pixel{0.2f,0.2f,0.2f,0.37f});
    for(unsigned y=0;y<H;++y)fixture[y*W+12]=Pixel{0.8f,0.8f,0.8f,0.37f};
    ran=shaderCase(ctx,ring,fixture,a);ok&=ran;
    for(unsigned y=0;y<H;++y)fixture[y*W+14]=Pixel{0.202f,0.202f,0.202f,0.37f};
    ran=shaderCase(ctx,ring,fixture,b);ok&=ran;
    bool barrier=a.size()==b.size()&&!a.empty();for(unsigned y=0;y<H&&barrier;++y)for(unsigned c=0;c<4;++c)barrier&=a[(y*W+10)*4+c]==b[(y*W+10)*4+c];
    std::cout<<"SHADER thin-line continuity="<<barrier<<'\n';ok&=barrier;
    // A slightly negative intermediate is close enough in code values that
    // clipping it to zero would otherwise leave this distant tap eligible.
    fixture.assign(W*H,Pixel{0.0002f,0.0002f,0.0002f,0.37f});
    for(unsigned y=0;y<H;++y)fixture[y*W+12]=Pixel{-0.0001f,0.0002f,0.0002f,0.37f};
    ran=shaderCase(ctx,ring,fixture,a);ok&=ran;
    for(unsigned y=0;y<H;++y)fixture[y*W+14]=Pixel{0.0004f,0.0004f,0.0004f,0.37f};
    ran=shaderCase(ctx,ring,fixture,b);ok&=ran;
    bool extended=a.size()==b.size()&&!a.empty();for(unsigned y=0;y<H&&extended;++y){for(unsigned c=0;c<4;++c)extended&=a[(y*W+10)*4+c]==b[(y*W+10)*4+c];extended&=a[(y*W+12)*4]<0;}
    std::cout<<"SHADER extended neighbour/center="<<extended<<'\n';ok&=extended;
    ok=numericReference(ctx,ring)&&ok;
    ok=strengthTransitions(ctx,ring)&&ok;
    ok=graphCases(ctx,ring)&&ok;
    ok=hdrBypass(ctx,ring)&&ok;
    ok=referenceAllocationFailure(ctx,ring)&&ok;
    ok=requiredReferenceFailure(ctx,ring)&&ok;
    ok=transitionRetry(ctx,ring)&&ok;
    return ok?0:1;
}
