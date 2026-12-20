#include <chrono>
#include <windows.h>
#include <vector>
#include <iostream>
#include <fstream>
static std::vector<unsigned long> pixels;
static int imageWidth=0,imageHeight=0,updates=0;
static BOOL captureLayer(HWND,HDC,POINT*,SIZE* size,HDC source,POINT*,COLORREF,BLENDFUNCTION*,DWORD){
    DIBSECTION bitmap{};
    GetObjectW(GetCurrentObject(source,OBJ_BITMAP),sizeof(bitmap),&bitmap);
    imageWidth=size->cx;imageHeight=size->cy;++updates;
    auto* data=static_cast<unsigned long*>(bitmap.dsBm.bmBits);
    pixels.assign(data,data+size_t(imageWidth)*imageHeight);
    return TRUE;
}
#define UpdateLayeredWindow captureLayer
#include "../../apps/veyra/ui/SubtitleOverlay.cpp"
#undef UpdateLayeredWindow

int wmain(int argc,wchar_t** argv){
    using namespace veyra::ui;
    Gdiplus::GdiplusStartupInput input;ULONG_PTR token=0;
    if(Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok)return 1;
    HWND parent=CreateWindowExW(0,L"STATIC",L"overlay test",WS_OVERLAPPEDWINDOW,0,0,800,600,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    // Test executables do not carry the app's Windows 8+ manifest, which is
    // required for layered child windows. Use the same renderer in a popup.
    HWND registered=createSubtitleOverlay(parent);if(registered)DestroyWindow(registered);
    HWND overlay=CreateWindowExW(WS_EX_LAYERED,L"VeyraSubtitleOverlay",L"",WS_POPUP,0,0,640,480,parent,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!overlay)return 2;
    int failures=0;
    auto check=[&](bool ok,const char* name){std::cout<<(ok?"PASS ":"FAIL ")<<name<<'\n';failures+=!ok;};
    SubtitleView view;view.outline=false;view.targetLines=0;
    SubtitleLine red,green;red.text=L"First subtitle";green.text=L"Second subtitle";
    red.style.size=green.style.size=28;red.style.primary=0xFFFF0000;green.style.primary=0xFF00FF00;
    for(int alignment:{2,5,8}){
        red.style.alignment=green.style.alignment=alignment;
        updateSubtitleOverlay(overlay,{red,green},view);
        int r0=480,r1=-1,g0=480,g1=-1;
        for(int y=0;y<imageHeight;++y)for(int x=0;x<imageWidth;++x){auto c=pixels[size_t(y)*imageWidth+x];int r=(c>>16)&255,g=(c>>8)&255;
            if(r>30&&r>2*g){r0=std::min(r0,y);r1=std::max(r1,y);}
            if(g>30&&g>2*r){g0=std::min(g0,y);g1=std::max(g1,y);}}
        check(r1>=r0&&g1>=g0&&(r1<g0||g1<r0),"top/middle/bottom cues do not overlap");
        std::cout<<"alignment="<<alignment<<" extent="<<imageWidth<<'x'<<imageHeight<<" red="<<r0<<','<<r1<<" green="<<g0<<','<<g1<<'\n';
        if(alignment==5)check(std::abs((std::min(r0,g0)+std::max(r1,g1))/2-240)<12,"middle group is centered");
    }
    // Compare real glyph raster heights, not just the setting used by the renderer.
    SubtitleLine stable;stable.text=L"HHHH";stable.style.size=28;stable.style.shadow=0;
    view.targetLines=1;
    auto inkBands=[&](){std::vector<int> heights;int run=0;for(int y=0;y<imageHeight;++y){bool ink=false;for(int x=0;x<imageWidth;++x)ink|=(pixels[size_t(y)*imageWidth+x]>>24)>30;if(ink)++run;else if(run){heights.push_back(run);run=0;}}if(run)heights.push_back(run);return heights;};
    updateSubtitleOverlay(overlay,{stable},view);const auto one=inkBands();
    stable.text=L"HHHH\nHHHH";updateSubtitleOverlay(overlay,{stable},view);const auto two=inkBands();
    check(one.size()==1&&two.size()==2&&std::abs(one[0]-two[0])<=1&&std::abs(one[0]-two[1])<=1,"two-line cue preserves one-line glyph size even with target one");
    stable.text=L"HHHH, HHHH\nHHHH, HHHH\nHHHH, HHHH";
    updateSubtitleOverlay(overlay,{stable},view);
    check(inkBands().size()==3,"three authored lines with commas survive the real glyph renderer");
    stable.text=L"HHHH\nHHHH";
    view.fitToLines=true;updateSubtitleOverlay(overlay,{stable},view);const auto fitted=inkBands();
    check(fitted.size()==2&&fitted[0]<two[0],"explicit fit-to-lines still shrinks text");
    view.fitToLines=false;
    stable.text.assign(280, L'H');
    stable.maximumLines=1;
    updateSubtitleOverlay(overlay,{stable},view);
    const auto capped=inkBands();
    check(capped.size()==1&&std::abs(capped[0]-one[0])<=1, "live long caption is clipped to one line at the same glyph size");
    stable.maximumLines=2;
    updateSubtitleOverlay(overlay,{stable},view);
    check(inkBands().size()==2, "live line limit changes the measured raster");
    SubtitleLine live;
    live.text=L"HHHH";
    live.scaleOverride=2.0;
    live.shadowOffset=0.0;
    live.style.primary=0xff32dafa;
    live.maximumLines=1;
    updateSubtitleOverlay(overlay,{live},view);
    const auto large=inkBands();
    check(large.size()==1 && large.front()>one.front(), "live font-size override changes native glyph size");
    check(std::ranges::find(pixels,0xff32daFAul)!=pixels.end(), "custom live colour reaches native glyphs");
    const auto withoutShadow=pixels;
    const int beforeShadow=updates;
    live.shadowOffset=6.0;
    updateSubtitleOverlay(overlay,{live},view);
    check(updates==beforeShadow+1 && std::ranges::any_of(pixels,[](auto px){
        return (px & 0xffffffu)==0 && (px >> 24)>80;
    }), "live shadow changes the overlay with unchanged subtitle text");
    live.shadowOffset=0.0;
    updateSubtitleOverlay(overlay,{live},view);
    check(pixels==withoutShadow,"zero shadow returns to the same native raster");
    {
        // The outline option: white letters get an opaque black border of the chosen thickness; 0 draws none; the border grows with the thickness.
        auto count=[&](auto pred){size_t n=0;for(auto px:pixels)if(pred(px))++n;return n;};
        auto black=[](auto px){return (px>>24)>=250&&(px&0xffffffu)==0;};
        live.style.primary=0xffffffffu;live.shadowOffset=0.0;
        live.outlineThickness=0.0;
        updateSubtitleOverlay(overlay,{live},view);
        const size_t none=count(black);
        live.outlineThickness=2.0;
        updateSubtitleOverlay(overlay,{live},view);
        const size_t thin=count(black);
        live.outlineThickness=5.0;
        updateSubtitleOverlay(overlay,{live},view);
        const size_t thick=count(black);
        std::cout<<"outline: opaque black pixels 0 px="<<none<<" 2 px="<<thin<<" 5 px="<<thick<<'\n';
        check(none==0,"outline 0: no black border");
        check(thin>200&&thick>thin*1.5,"an outline adds an opaque black border that grows with its thickness");
        check(count([](auto px){return (px>>24)>=250&&(px&0xffffffu)==0xffffffu;})>200,"the white letters are still there on top of the border");
        // the border colour: white on request (dark letters get a white border), black by default
        live.style.primary=0xff202020u;live.outlineThickness=4.0;
        auto whitePx=[](auto px){return (px>>24)>=250&&(px&0xffffffu)==0xffffffu;};
        live.outlineRgb.reset();
        updateSubtitleOverlay(overlay,{live},view);
        const size_t whiteDefault=count(whitePx),blackDefault=count(black);
        live.outlineRgb=0xFFFFFFu;
        updateSubtitleOverlay(overlay,{live},view);
        const size_t whiteBorder=count(whitePx);
        std::cout<<"outline colour: white pixels default="<<whiteDefault<<" white border="<<whiteBorder<<" (black default="<<blackDefault<<")\n";
        check(whiteDefault==0&&whiteBorder>200,"outline colour: a white border can be chosen (dark letters stay readable on a dark picture)");
        live.outlineRgb.reset();live.outlineThickness=0.0;live.style.primary=0xffffffffu;
        live.outlineThickness.reset();
        updateSubtitleOverlay(overlay,{live},view);
        check(count(black)==0,"unset: the usual thin translucent border (not opaque black)");
        live.style.primary=0xff32dafa;
    }
    {
        // The 16:9 picture occupies y=60..419 in our 640x480 overlay.
        SubtitleView gs; gs.gameSub=GameSubAppearance{2,GameSubPosition::BelowOfficial}; gs.liveX=.5; gs.liveY=1;
        gs.videoWidth=1920; gs.videoHeight=1080;
        SubtitleLine main,source;
        main.liveCaption=source.liveCaption=true; source.secondary=true;
        main.text=L"First caption line\nSecond caption line"; source.text=L"Bilingual source";
        const auto within=[&](int first,int end) {
            bool painted=false;
            for(int y=0;y<imageHeight;++y)for(int x=0;x<imageWidth;++x)
                if(pixels[size_t(y)*imageWidth+x]>>24) {
                    if(y<first||y>=end)return false;
                    painted=true;
                }
            return painted;
        };
        updateSubtitleOverlay(overlay,{main,source},gs);
        check(within(373,402),"lower bilingual GameSub stays below the native subtitle band");
        gs.gameSub->position=GameSubPosition::AboveOfficial;
        updateSubtitleOverlay(overlay,{main,source},gs);
        check(within(228,330),"middle position stays above the native subtitle band");
        const auto sourceAndBodyColors=[&]() {
            int labelY=-1,bodyY=-1;
            for(int y=0;y<imageHeight;++y)for(int x=0;x<imageWidth;++x){
                const auto c=pixels[size_t(y)*imageWidth+x];
                if((c>>24)<128)continue;
                const int r=(c>>16)&255,g=(c>>8)&255,b=c&255;
                if(r>g+25&&b>g+12)labelY=y;
                if(r>175&&std::abs(r-g)<5&&std::abs(g-b)<5)bodyY=y;
            }
            return std::pair(labelY,bodyY);
        };
        check(sourceAndBodyColors().first<0,"GameSub without a radio source stays unlabelled");
        main.gameSubSource=GameSubSource::Radio;
        updateSubtitleOverlay(overlay,{main,source},gs);
        const auto [labelY,bodyY]=sourceAndBodyColors();
        check(labelY>=0&&bodyY>labelY+2,"radio label is pink on the first line; wrapped body and second language stay white");
        const auto radioPixels=pixels;
        main.gameSubSourceLabelOverride=L"\u96fb\u53f0:\u00a0";
        updateSubtitleOverlay(overlay,{main,source},gs);
        const auto [tradY,tradBodyY]=sourceAndBodyColors();
        check(tradY>=0&&tradBodyY>tradY+2&&pixels!=radioPixels,"localized radio label override repaints pink prefix");
        main.gameSubSourceLabelOverride.clear();
        main.gameSubSource=GameSubSource::Podcast;
        updateSubtitleOverlay(overlay,{main,source},gs);
        const auto [podcastY,podcastBodyY]=sourceAndBodyColors();
        check(podcastY>=0&&podcastBodyY>podcastY+2&&pixels!=radioPixels,"podcast label has its own pink text");
        const auto onlyGameSub=pixels;
        gs.outline=false; gs.background=true; gs.fontOverride=L"Courier New"; gs.scale=2; gs.bottomMargin=150;
        updateSubtitleOverlay(overlay,{main,source},gs);
        check(pixels==onlyGameSub,"ordinary text styling does not change the GameSub raster");
        gs.gameSub->position=GameSubPosition::Top; gs.liveY=0;
        updateSubtitleOverlay(overlay,{main,source},gs);
        check(within(88,190),"upper bilingual GameSub stays inside the letterboxed picture");
    }
    RECT rect{0,0,640,480};
    const auto original=signatureOf({red},view,rect);
    auto changes=[&](auto change){auto copy=red;change(copy.style);check(signatureOf({copy},view,rect)!=original,"style mutation invalidates cache");};
    changes([](auto& s){s.bold=true;});changes([](auto& s){s.italic=true;});
    changes([](auto& s){s.marginL=10;});changes([](auto& s){s.marginR=10;});changes([](auto& s){s.marginV=10;});
    changes([](auto& s){s.back=0xFF112233;});changes([](auto& s){s.background=true;});
    changes([](auto& s){s.outlineWidth=3;});changes([](auto& s){s.shadow=3;});changes([](auto& s){s.size+=.001;});
    updateSubtitleOverlay(overlay,{red},view);auto before=pixels;int count=updates;
    updateSubtitleOverlay(overlay,{red},view);check(updates==count,"unchanged cues reuse cache");
    red.style.bold=true;updateSubtitleOverlay(overlay,{red},view);
    check(updates==count+1&&pixels!=before,"bold change repaints actual raster");
    if(argc>1){
        const auto track=veyra::engine::loadSubtitleFile(argv[1]);
        check(track.cues.size()==2&&track.cues[0].bitmap,"real decoded SUP feeds the production overlay");
        if(track.cues.size()==2&&track.cues[0].bitmap){
            SubtitleLine image;image.bitmap=track.cues[0].bitmap;
            view.videoWidth=1280;view.videoHeight=720;view.scale=1;
            updateSubtitleOverlay(overlay,{image},view);
            auto pixel=[&](int x,int y){return pixels[size_t(y)*imageWidth+x];};
            check((pixel(56,366)>>24)==255&&(pixel(456,116)>>24)==255,"authored lower and upper rectangles map into letterboxed video");
            check((pixel(72,366)>>24)==128&&((pixel(72,366)>>16)&255)<=128,"partial alpha survives the real GDI raster");
            check(pixel(320,240)==0,"transparent bitmap gap remains transparent");
            before=pixels;view.scale=3;view.fontOverride=L"Arial";
            updateSubtitleOverlay(overlay,{image},view);
            check(pixels==before,"text size and font do not distort bitmap subtitles");
            image.bitmap=track.cues[1].bitmap;updateSubtitleOverlay(overlay,{image},view);
            check(pixel(56,366)!=before[size_t(366)*imageWidth+56],"new palette repaints immutable bitmap snapshot");
            updateSubtitleOverlay(overlay,{},view);
            check(!IsWindowVisible(overlay),"clear display hides the native subtitle layer");
            image.bitmap=track.cues[0].bitmap;updateSubtitleOverlay(overlay,{image},view);
            check(IsWindowVisible(overlay)&&pixels==before,"backward seek restores original bitmap pixels");
            SetWindowPos(overlay,nullptr,0,0,960,540,SWP_NOZORDER|SWP_NOACTIVATE);
            updateSubtitleOverlay(overlay,{image},view);
            check(imageWidth==960&&imageHeight==540&&(pixel(84,459)>>24)==255&&(pixel(684,84)>>24)==255,"resize/fullscreen aspect maps both authored rectangles");
        }
    }
    SetWindowPos(overlay,nullptr,0,0,640,480,SWP_NOACTIVATE|SWP_NOZORDER);
    view=SubtitleView{};
    red.liveCaption=green.liveCaption=true;
    red.style.alignment=green.style.alignment=2;
    red.style.primary=0xffff0000;green.style.primary=0xff00ff00;
    const auto captionBounds=[&](bool wantRed){
        RECT result{imageWidth,imageHeight,0,0};
        for(int y=0;y<imageHeight;++y)for(int x=0;x<imageWidth;++x){
            const auto pixel=pixels[size_t(y)*imageWidth+x];
            int r=(pixel>>16)&255,g=(pixel>>8)&255;
            if(wantRed?(r>40&&r>2*g):(g>40&&g>2*r)){
                result.left=std::min<LONG>(result.left,x);result.right=std::max<LONG>(result.right,x);
                result.top=std::min<LONG>(result.top,y);result.bottom=std::max<LONG>(result.bottom,y);
            }
        }
        return result;
    };
    for(double position:{0.,1.}){
        view.liveX=view.liveY=position;
        updateSubtitleOverlay(overlay,{red,green},view);
        auto first=captionBounds(true),second=captionBounds(false);
        check(first.bottom>first.top&&second.bottom>second.top&&first.bottom<second.top,"custom bilingual captions stay visible in order");
        check(position==0?(first.left<40&&first.top<40):(second.right>600&&second.bottom>440),"both custom coordinates reach the selected screen corner");
    }
    {
        // Overlay on source: the translation lands on its source box (fractions of the picture) however the
        // picture is shown: window size, fullscreen, zoom, pan, rotation, letterbox/pillarbox, native pixels.
        const auto anchored=[&](const wchar_t* text,uint32_t rgb,double u0,double v0,double u1,double v1,unsigned lines=1){
            SubtitleLine l;l.text=text;l.liveCaption=true;l.style.alignment=2;l.style.primary=0xff000000u|rgb;l.style.size=24;
            l.shadowOffset=0.0;l.maximumLines=2;l.anchor=SubtitleAnchor{u0,v0,u1,v1,lines};return l;
        };
        const auto redInk=[&](){
            RECT r{imageWidth,imageHeight,-1,-1};
            for(int y=0;y<imageHeight;++y)for(int x=0;x<imageWidth;++x){
                const auto p=pixels[size_t(y)*imageWidth+x];const int rr=(p>>16)&255,gg=(p>>8)&255;
                if(rr>60&&rr>2*gg){r.left=std::min<LONG>(r.left,x);r.right=std::max<LONG>(r.right,x);r.top=std::min<LONG>(r.top,y);r.bottom=std::max<LONG>(r.bottom,y);}
            }
            return r;
        };
        const auto centreIs=[&](float cx,float cy,const char* name){
            const auto r=redInk();
            const bool found=r.right>=r.left&&r.bottom>=r.top;
            const float x=float(r.left),y=float(r.top);   // pinned to the top-left corner of the source box
            std::cout<<name<<" expected="<<cx<<','<<cy<<" got="<<x<<','<<y<<'\n';
            check(found&&std::abs(x-cx)<=14&&std::abs(y-cy)<=14,name);
        };
        SubtitleView ov;ov.outline=false;ov.targetLines=2;ov.videoWidth=1920;ov.videoHeight=1080;
        const auto resize=[&](int w,int h){SetWindowPos(overlay,nullptr,0,0,w,h,SWP_NOZORDER|SWP_NOACTIVATE);};
        const auto expectedCentre=[&](int w,int h,double u0,double v0,double u1,double v1){
            const auto r=veyra::ui::overlayDisplayRect(ov.preview,{float(u0),float(v0),float(u1),float(v1)},float(w),float(h),1920,1080);
            return std::pair<float,float>{std::max(r.x,0.f),std::max(r.y,0.f)};   // a box partly out of view is kept on the canvas
        };
        const auto line=anchored(L"HHHH HHHH",0xff0000,.30,.50,.70,.60);
        const double cu=.5,cv=.55;
        resize(640,480);
        updateSubtitleOverlay(overlay,{line},ov);
        auto c=expectedCentre(640,480,.30,.50,.70,.60);
        centreIs(c.first,c.second,"overlay: windowed 16:9 canvas centred on the source box");
        check(std::abs(c.second-(60+.50f*360))<.1f&&std::abs(c.first-.30f*640)<.1f,"overlay: expected corner works out by hand");
        resize(1280,720);
        updateSubtitleOverlay(overlay,{line},ov);
        c=expectedCentre(1280,720,.30,.50,.70,.60);
        centreIs(c.first,c.second,"overlay: fullscreen keeps the same picture position");
        const auto fullscreenPixels=pixels;
        resize(640,480);
        updateSubtitleOverlay(overlay,{line},ov);
        resize(1280,720);
        updateSubtitleOverlay(overlay,{line},ov);
        check(pixels==fullscreenPixels,"overlay: windowed -> fullscreen -> windowed -> fullscreen is repeatable");
        resize(960,400);   // pillarbox: the picture is 711 px wide
        updateSubtitleOverlay(overlay,{line},ov);
        c=expectedCentre(960,400,.30,.50,.70,.60);
        centreIs(c.first,c.second,"overlay: pillarbox on a wide canvas");
        resize(640,480);
        const auto before=signatureOf({line},ov,RECT{0,0,640,480});
        {
            auto copy=ov;copy.preview.mode=2;check(signatureOf({line},copy,RECT{0,0,640,480})!=before,"overlay: signature follows the display mode");
            copy=ov;copy.preview.displayAspect=2.0;check(signatureOf({line},copy,RECT{0,0,640,480})!=before,"overlay: signature follows the display aspect");
            copy=ov;copy.preview.userQuarterTurns=1;check(signatureOf({line},copy,RECT{0,0,640,480})!=before,"overlay: signature follows rotation");
            copy=ov;copy.preview.rotationDegrees=180;check(signatureOf({line},copy,RECT{0,0,640,480})!=before,"overlay: signature follows container rotation");
            copy=ov;copy.preview.adaptiveZoom=10;check(signatureOf({line},copy,RECT{0,0,640,480})!=before,"overlay: signature follows adaptive zoom");
            copy=ov;copy.preview.adaptivePreservation=50;check(signatureOf({line},copy,RECT{0,0,640,480})!=before,"overlay: signature follows adaptive preservation");
            auto moved=line;moved.anchor->u0=.31;check(signatureOf({moved},ov,RECT{0,0,640,480})!=before,"overlay: signature follows the box");
            copy=ov;copy.overlayBackground=2;check(signatureOf({line},copy,RECT{0,0,640,480})!=before,"overlay: signature follows the background");
        }
        // zoom, pan
        ov.preview.zoom=2;
        updateSubtitleOverlay(overlay,{line},ov);
        c=expectedCentre(640,480,.30,.50,.70,.60);
        centreIs(c.first,c.second,"overlay: zoom");
        ov.preview.centerX=.6f;ov.preview.centerY=.45f;
        updateSubtitleOverlay(overlay,{line},ov);
        c=expectedCentre(640,480,.30,.50,.70,.60);
        centreIs(c.first,c.second,"overlay: zoom and pan");
        // the picture panned so far that the box is off the canvas: nothing is drawn
        ov.preview.centerX=1.4f;
        updateSubtitleOverlay(overlay,{line},ov);
        check(redInk().right<redInk().left,"overlay: a box outside the view is not drawn");
        ov.preview=veyra::engine::PreviewView{};
        // rotation by the user and by the container
        for(const auto& [turns,degrees]:{std::pair{1u,0},std::pair{2u,0},std::pair{3u,0},std::pair{0u,90},std::pair{0u,180}}){
            ov.preview=veyra::engine::PreviewView{};ov.preview.userQuarterTurns=turns;ov.preview.rotationDegrees=degrees;
            const auto lineAt=anchored(L"HHHH HHHH",0xff0000,.15,.45,.35,.55);   // off-centre along u, centred along v: stays inside a rotated (narrow) picture
            updateSubtitleOverlay(overlay,{lineAt},ov);
            c=expectedCentre(640,480,.15,.45,.35,.55);
            centreIs(c.first,c.second,"overlay: rotated picture");
        }
        // other display modes
        for(int mode:{1,2,3,4,5,6,veyra::engine::PreviewView::kAdaptiveWideMode}){
            ov.preview=veyra::engine::PreviewView{};ov.preview.mode=mode;
            updateSubtitleOverlay(overlay,{line},ov);
            c=expectedCentre(640,480,.30,.50,.70,.60);
            centreIs(c.first,c.second,"overlay: display mode (native, fill, stretch, ratios, adaptive wide)");
        }
        ov.preview=veyra::engine::PreviewView{};
        // background: text only is transparent around the glyphs, the black box covers the source
        const auto src=ov.preview.displayPoint(.70f,.60f,640,480,1920,1080);
        const int px=int(src.first)-4,py=int(src.second)-4;
        updateSubtitleOverlay(overlay,{line},ov);
        check((pixels[size_t(py)*imageWidth+px]>>24)==0,"overlay: text only draws nothing behind the text");
        ov.overlayBackground=2;ov.overlayOpacity=85;
        updateSubtitleOverlay(overlay,{line},ov);
        {
            const auto p=pixels[size_t(py)*imageWidth+px];
            check(std::abs(int(p>>24)-217)<=3&&(p&0xffffff)==0,"overlay: black box at 85% covers the source box");
            const auto denser=std::vector<unsigned long>(pixels);
            ov.overlayOpacity=40;updateSubtitleOverlay(overlay,{line},ov);
            check(std::abs(int(pixels[size_t(py)*imageWidth+px]>>24)-102)<=3&&pixels!=denser,"overlay: the box opacity follows the setting");
            ov.overlayBackground=1;ov.overlayOpacity=40;ov.overlayBlurAvailable=false;updateSubtitleOverlay(overlay,{line},ov);ov.overlayBlurAvailable=true;
            check(std::abs(int(pixels[size_t(py)*imageWidth+px]>>24)-230)<=3,"overlay: blur falls back to a mostly opaque box when the compositor cannot blur");
        }
        // blur: no box in the image, the picture under the box is blurred by the compositor (blurRects), only a faint tint is drawn
        {
            SubtitleRasterizer raster;
            std::shared_ptr<const veyra::engine::GpuOverlayImage> image;
            bool same=false;
            ov.overlayBackground=1;ov.overlayBlurAvailable=true;ov.overlayBlurStrength=50;
            raster.rasterize(640,480,96,{line},ov,image,same);
            const auto sourceRect=veyra::ui::overlayDisplayRect(ov.preview,{.30f,.50f,.70f,.60f},640,480,1920,1080);
            check(image&&image->blurRects.size()==1,"overlay: blur asks the compositor for one rectangle per block");
            if(image&&image->blurRects.size()==1){
                const auto& r=image->blurRects[0];
                check(r.x<=sourceRect.x+.5f&&r.y<=sourceRect.y+.5f&&r.x+r.w>=sourceRect.right()-.5f&&r.y+r.h>=sourceRect.bottom()-.5f,"overlay: the blurred rectangle covers the source box");
                check(r.radius>=2.f&&r.radius<=sourceRect.h*2,"overlay: blur radius follows the source text height");
                const size_t at=(size_t(int(sourceRect.bottom())-4-int(image->rectY))*image->rectW+size_t(int(sourceRect.right())-4-int(image->rectX)))*4;
                check(image->rectW*image->rectH*4>at&&image->pixels[at+3]>12&&image->pixels[at+3]<60,"overlay: blur draws only a faint tint (no opaque box)");
            }
            auto stronger=ov;stronger.overlayBlurStrength=100;
            std::shared_ptr<const veyra::engine::GpuOverlayImage> image2;
            raster.rasterize(640,480,96,{line},stronger,image2,same);
            check(image&&image2&&!image2->blurRects.empty()&&image2->blurRects[0].radius>image->blurRects[0].radius,"overlay: a higher blur strength reaches further");
            {
                // a line of the capture translation carries its own background: Smudge at 100% blur on a view that asks for none
                // (the live translation's), and a plain line beside it keeps the view's
                SubtitleRasterizer mixed;
                std::shared_ptr<const veyra::engine::GpuOverlayImage> mixedImage;
                bool mixedSame=false;
                auto plainView=ov;plainView.overlayBackground=0;plainView.overlayBlurStrength=10;
                auto snap=line;snap.snapshot=true;snap.overlayBackground=3;snap.overlayBlurStrength=100;snap.overlayFontMode=0;
                mixed.rasterize(640,480,96,{snap},plainView,mixedImage,mixedSame);
                check(mixedImage&&mixedImage->blurRects.size()==1&&mixedImage->blurRects[0].mode==1,"capture line: its own Smudge shows on a view with no background");
                const float own=mixedImage&&!mixedImage->blurRects.empty()?mixedImage->blurRects[0].radius:0.f;
                std::shared_ptr<const veyra::engine::GpuOverlayImage> plainImage;
                bool plainSame=false;
                SubtitleRasterizer plain;
                plain.rasterize(640,480,96,{line},plainView,plainImage,plainSame);
                check(plainImage&&plainImage->blurRects.empty(),"capture line: a live line beside it keeps the view's own background");
                auto weak=snap;weak.overlayBlurStrength=10;
                std::shared_ptr<const veyra::engine::GpuOverlayImage> weakImage;
                bool weakSame=false;
                SubtitleRasterizer weakRaster;
                weakRaster.rasterize(640,480,96,{weak},plainView,weakImage,weakSame);
                check(weakImage&&!weakImage->blurRects.empty()&&own>weakImage->blurRects[0].radius,"capture line: its own blur strength reaches further than the view's");
            }
            auto smudge=ov;smudge.overlayBackground=3;
            std::shared_ptr<const veyra::engine::GpuOverlayImage> image4;
            raster.rasterize(640,480,96,{line},smudge,image4,same);
            check(image4&&image4->blurRects.size()==1&&image4->blurRects[0].mode==1,"overlay: smudge asks the compositor for a smudge rectangle");
            auto fallback=ov;fallback.overlayBlurAvailable=false;
            std::shared_ptr<const veyra::engine::GpuOverlayImage> image3;
            raster.rasterize(640,480,96,{line},fallback,image3,same);
            check(image3&&image3->blurRects.empty(),"overlay: with no blur available the compositor is asked for none");
            auto smudgeFallback=fallback;smudgeFallback.overlayBackground=3;
            std::shared_ptr<const veyra::engine::GpuOverlayImage> image5;
            raster.rasterize(640,480,96,{line},smudgeFallback,image5,same);
            check(image5&&image5->blurRects.empty(),"overlay: with no blur available smudge asks for nothing either");
            if(image3){
                const size_t at=(size_t(int(sourceRect.bottom())-4-int(image3->rectY))*image3->rectW+size_t(int(sourceRect.right())-4-int(image3->rectX)))*4;
                check(image3->rectW*image3->rectH*4>at&&image3->pixels[at+3]>=225,"overlay: with no blur available a mostly opaque box takes its place");
            }
            ov.overlayBlurAvailable=true;
        }
        ov.overlayBackground=0;
        // font: follows the source height or the Font size
        {
            const auto tall=anchored(L"HHHH",0xff0000,.30,.40,.70,.46);   // ~22 px high per line on screen
            const auto big=anchored(L"HHHH",0xff0000,.30,.40,.70,.70);    // ~108 px
            ov.overlayFontMode=0;
            updateSubtitleOverlay(overlay,{tall},ov);const auto a=redInk();
            updateSubtitleOverlay(overlay,{big},ov);const auto b=redInk();
            check(std::abs((a.bottom-a.top)-(b.bottom-b.top))<=2,"overlay: Font size mode ignores the source height");
            ov.overlayFontMode=1;
            updateSubtitleOverlay(overlay,{tall},ov);const auto d=redInk();
            updateSubtitleOverlay(overlay,{big},ov);const auto e=redInk();
            check((e.bottom-e.top)>(d.bottom-d.top)+10,"overlay: Match source mode follows the source height");
            // the capture translation (the C key) sizes its letters like Match source text whatever the live setting is (here: Font size)
            static_assert(veyra::ui::CaptureTranslationStyle::fontMode==1,"the capture translation matches the source text");
            ov.overlayFontMode=0;
            auto snapTall=tall;snapTall.snapshot=true;snapTall.overlayFontMode=veyra::ui::CaptureTranslationStyle::fontMode;
            auto snapBig=big;snapBig.snapshot=true;snapBig.overlayFontMode=veyra::ui::CaptureTranslationStyle::fontMode;
            updateSubtitleOverlay(overlay,{snapTall},ov);const auto f=redInk();
            updateSubtitleOverlay(overlay,{snapBig},ov);const auto g=redInk();
            check((g.bottom-g.top)>(f.bottom-f.top)+10,"capture line: letters follow the source height although the live setting is Font size");
            check(std::abs((f.bottom-f.top)-(d.bottom-d.top))<=2&&std::abs((g.bottom-g.top)-(e.bottom-e.top))<=2,"capture line: same size as the live Match source text");
            // and a live line beside it keeps the live setting
            updateSubtitleOverlay(overlay,{tall},ov);const auto h=redInk();
            updateSubtitleOverlay(overlay,{big},ov);const auto k=redInk();
            check(std::abs((h.bottom-h.top)-(k.bottom-k.top))<=2,"capture line: the live line keeps its own Font size setting");
            ov.overlayFontMode=0;
        }
        // the translation does not run wider than its source box (a long text wraps and grows downwards)
        {
            const auto longText=anchored(L"HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH HHHH",0xff0000,.30,.50,.50,.56);
            ov.overlayFontMode=0;
            updateSubtitleOverlay(overlay,{longText},ov);
            const auto r=redInk();
            const auto box=veyra::ui::overlayDisplayRect(ov.preview,{.30f,.50f,.50f,.56f},640,480,1920,1080);
            check(r.right>=r.left&&float(r.right)<=box.right()+box.w*0.06f+4,"overlay: a long translation stays inside the width of its source box");
            check(r.bottom-r.top>(r.right-r.left)/40,"overlay: and wraps to more lines instead");
        }
        // overlapping blocks are kept apart
        {
            const auto upper=anchored(L"HHHH HHHH",0xff0000,.30,.50,.70,.56);
            auto lower=anchored(L"HHHH HHHH",0x00ff00,.30,.52,.70,.58);
            updateSubtitleOverlay(overlay,{upper,lower},ov);
            RECT r{imageWidth,imageHeight,-1,-1},g{imageWidth,imageHeight,-1,-1};
            for(int y=0;y<imageHeight;++y)for(int x=0;x<imageWidth;++x){
                const auto p=pixels[size_t(y)*imageWidth+x];const int rr=(p>>16)&255,gg=(p>>8)&255;
                if(rr>60&&rr>2*gg){r.top=std::min<LONG>(r.top,y);r.bottom=std::max<LONG>(r.bottom,y);}
                if(gg>60&&gg>2*rr){g.top=std::min<LONG>(g.top,y);g.bottom=std::max<LONG>(g.bottom,y);}
            }
            check(r.bottom>=r.top&&g.bottom>=g.top&&r.bottom<g.top,"overlay: blocks that would overlap are moved apart");
        }
        // Boxes that follow moving text are drawn again every frame they move: six blocks on a 1080p canvas must cost
        // far less than a frame.
        {
            resize(1920,1080);
            SubtitleView moving=ov;moving.overlayBackground=2;moving.overlayOpacity=85;
            const int rounds=120;
            const auto begin=std::chrono::steady_clock::now();
            for(int i=0;i<rounds;++i){
                std::vector<SubtitleLine> lines;
                for(int k=0;k<6;++k)lines.push_back(anchored(L"HHHH HHHH HHHH",0xff0000,.05+.14*k+.0004*i,.2+.1*k,.17+.14*k+.0004*i,.25+.1*k,1));
                updateSubtitleOverlay(overlay,lines,moving);
            }
            const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count()/rounds;
            std::cout<<"overlay: six moving boxes at 1080p: "<<ms<<" ms per redraw\n";
            check(ms<12.0,"overlay: redrawing six moving boxes costs well under a 60 Hz frame");
        }
        // an ordinary caption next to an overlay one is untouched by the anchor pass
        {
            SubtitleLine plain=red;plain.liveCaption=false;
            updateSubtitleOverlay(overlay,{plain},ov);const auto alone=pixels;
            auto both=anchored(L"HHHH",0x0000ff,.30,.10,.70,.16);
            updateSubtitleOverlay(overlay,{plain,both},ov);
            bool bottomSame=true;
            for(int y=imageHeight/2;y<imageHeight;++y)for(int x=0;x<imageWidth;++x)
                if(pixels[size_t(y)*imageWidth+x]!=alone[size_t(y)*imageWidth+x])bottomSame=false;
            check(bottomSame,"overlay: an ordinary bottom caption is placed as before");
        }
    }
    {
        // The outline of the area that is read, shown while the settings are open: drawn with no subtitle at all, on the right place for any
        // picture shape, and gone again when switched off.
        SubtitleView fv;fv.videoWidth=1920;fv.videoHeight=1080;
        SetWindowPos(overlay,nullptr,0,0,640,480,SWP_NOZORDER|SWP_NOACTIVATE);
        fv.regionFrame=std::array<double,4>{0.25,0.5,0.75,0.75};
        updateSubtitleOverlay(overlay,{},fv);
        // updateSubtitleOverlay hides the layered window when there are no lines: use the rasterizer path through a caption line that is empty
        SubtitleLine none;none.text=L"";none.liveCaption=true;
        updateSubtitleOverlay(overlay,{none},fv);
        RECT ink{imageWidth,imageHeight,-1,-1};size_t white=0;
        for(int y=0;y<imageHeight;++y)for(int x=0;x<imageWidth;++x){
            const auto px=pixels[size_t(y)*imageWidth+x];
            if((px>>24)>0){ink.left=std::min<LONG>(ink.left,x);ink.right=std::max<LONG>(ink.right,x);ink.top=std::min<LONG>(ink.top,y);ink.bottom=std::max<LONG>(ink.bottom,y);}
            if((px>>24)>=250&&(px&0xffffffu)==0xffffffu)++white;
        }
        // 16:9 picture in 640x480: y 60..419 (360 high), x 0..639: the area is x 160..480, y 60+180..60+270
        const bool placed=ink.right>=ink.left&&std::abs(ink.left-160)<=4&&std::abs(ink.right-480)<=4&&std::abs(ink.top-240)<=4&&std::abs(ink.bottom-330)<=4;
        std::cout<<"read-area outline: ink "<<ink.left<<','<<ink.top<<" - "<<ink.right<<','<<ink.bottom<<" white pixels "<<white<<'\n';
        check(placed,"read-area outline: drawn on the area's place with no subtitle");
        check(white>200,"read-area outline: has a white dashed line");
        fv.regionFrame.reset();
        updateSubtitleOverlay(overlay,{none},fv);
        check(std::ranges::none_of(pixels,[](auto px){return (px>>24)>0;}),"read-area outline: gone when switched off");
        // the capture translation is working: a ring turns at the top centre of the picture (nothing else drawn), a step later it is elsewhere, and it is gone when done
        SubtitleView sv;sv.videoWidth=1920;sv.videoHeight=1080;
        sv.captureSpinner=0;sv.captureSpinnerTop=true;
        updateSubtitleOverlay(overlay,{none},sv);
        RECT ring{imageWidth,imageHeight,-1,-1};size_t bright=0;
        for(int y=0;y<imageHeight;++y)for(int x=0;x<imageWidth;++x){
            const auto px=pixels[size_t(y)*imageWidth+x];
            if((px>>24)>0){ring.left=std::min<LONG>(ring.left,x);ring.right=std::max<LONG>(ring.right,x);ring.top=std::min<LONG>(ring.top,y);ring.bottom=std::max<LONG>(ring.bottom,y);}
            if((px>>24)>=250&&(px&0xffffffu)==0xffffffu)++bright;
        }
        const int midX=(ring.left+ring.right)/2;
        std::cout<<"capture ring: ink "<<ring.left<<','<<ring.top<<" - "<<ring.right<<','<<ring.bottom<<" bright pixels "<<bright<<'\n';
        check(ring.right>=ring.left&&std::abs(midX-320)<=3&&ring.top>=60&&ring.bottom<60+120&&ring.right-ring.left>30&&ring.right-ring.left<90,"capture ring: a small ring at the top centre of the picture");
        check(bright>12,"capture ring: it has a bright head");
        if(const char* dump=std::getenv("VEYRA_TEST_DUMP_RING")){ // (by hand: a look at the ring)
            std::ofstream f(dump,std::ios::binary);const int x0=std::max<LONG>(0,ring.left-4),y0=std::max<LONG>(0,ring.top-4);
            const int w=ring.right-ring.left+9,h=ring.bottom-ring.top+9;f<<w<<' '<<h<<'\n';
            for(int y=y0;y<y0+h;++y)for(int x=x0;x<x0+w;++x){const auto px=pixels[size_t(y)*imageWidth+x];f.write(reinterpret_cast<const char*>(&px),4);}
        }
        const auto first=pixels;
        sv.captureSpinner=4;
        updateSubtitleOverlay(overlay,{none},sv);
        check(pixels!=first,"capture ring: it turns from step to step");
        // once text was found: a ring on each text (no ring at the top any more), centred on its box, each at its own step
        sv.captureSpinner=0;sv.captureSpinnerTop=false;
        sv.captureSpinnerBoxes={{0.20,0.50,0.50,0.56},{0.60,0.75,0.90,0.81}};
        updateSubtitleOverlay(overlay,{none},sv);
        auto inkIn=[&](double u0,double v0,double u1,double v1){
            // 16:9 picture in 640x480: x 0..639, y 60..419
            const int x0=int(u0*640),x1=int(u1*640),y0=60+int(v0*360),y1=60+int(v1*360);size_t n=0;
            for(int y=std::max(0,y0);y<std::min(imageHeight,y1);++y)for(int x=std::max(0,x0);x<std::min(imageWidth,x1);++x)if((pixels[size_t(y)*imageWidth+x]>>24)>0)++n;
            return n;
        };
        const size_t inFirst=inkIn(0.20,0.50,0.50,0.56),inSecond=inkIn(0.60,0.75,0.90,0.81),atTop=inkIn(0.30,0.0,0.70,0.30);
        check(inFirst>40&&inSecond>40&&atTop==0,"capture dots: a wave of dots on each text found, no ring at the top then");
        const auto both=pixels;
        sv.captureSpinnerBoxes={{0.60,0.75,0.90,0.81},{0.20,0.50,0.50,0.56}}; // (the same two places, swapped: each gets the other's step)
        updateSubtitleOverlay(overlay,{none},sv);
        check(pixels!=both,"capture dots: each text has its own step of the wave");
        // what it costs on a 4K canvas with a screenful of rings (the canvas is drawn whole every step): measured, printed
        {
            SubtitleRasterizer raster;
            SubtitleView big;big.videoWidth=3840;big.videoHeight=2160;big.captureSpinner=0;
            for(int k=0;k<30;++k)big.captureSpinnerBoxes.push_back({0.05+0.03*(k%10),0.1+0.08*(k/10)*3,0.07+0.03*(k%10)+0.1,0.14+0.08*(k/10)*3});
            std::vector<double> ms;
            for(int k=0;k<24;++k){
                big.captureSpinner=k%12;
                std::shared_ptr<const veyra::engine::GpuOverlayImage> image;bool same=false;
                const auto t0=std::chrono::steady_clock::now();
                raster.rasterize(3840,2160,96,{},big,image,same);
                ms.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count());
            }
            std::sort(ms.begin(),ms.end());
            std::cout<<"capture dots: 30 boxes on a 3840x2160 canvas, rasterize median "<<ms[ms.size()/2]<<" ms, worst "<<ms.back()<<" ms\n";
            { // the same with one box: what is the cost of the canvas itself
                SubtitleRasterizer one;SubtitleView v1=big;v1.captureSpinnerBoxes.resize(1);std::vector<double> m1;
                for(int k=0;k<24;++k){v1.captureSpinner=k%12;std::shared_ptr<const veyra::engine::GpuOverlayImage> image;bool same=false;const auto t0=std::chrono::steady_clock::now();
                    one.rasterize(3840,2160,96,{},v1,image,same);m1.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count());}
                std::sort(m1.begin(),m1.end());std::cout<<"capture dots: 1 box on the same canvas, median "<<m1[m1.size()/2]<<" ms\n";
            }
            check(ms[ms.size()/2]<40.0,"capture dots: 30 boxes on a 4K canvas rasterize in under 40 ms (median)");
        }
        sv.captureSpinner=-1;
        updateSubtitleOverlay(overlay,{none},sv);
        check(std::ranges::none_of(pixels,[](auto px){return (px>>24)>0;}),"capture ring: gone when the work is done");
    }
    DestroyWindow(overlay);DestroyWindow(parent);Gdiplus::GdiplusShutdown(token);
    return failures?1:0;
}
