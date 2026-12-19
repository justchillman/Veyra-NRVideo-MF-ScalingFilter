#include "veyra/engine/BlockFollow.h"

#include <algorithm>
#include <cmath>

namespace veyra::engine::follow {

namespace {
constexpr size_t kMaxTemplateCells=30000; // keeps the int32 sums of a correlation exact
constexpr double kMinTemplateDeviation=3.0; // a template flatter than this (brightness units) cannot be followed
constexpr int64_t kHistoryMs=2000;
constexpr int kLostFrames=15;
constexpr int64_t kStaleMs=1500;
}

int factorFor(int frameWidth){return std::max(1,(frameWidth+1279)/1280);}

bool Follower::prepare(Track& t){
    const auto& g=t.tmpl;
    if(g.empty()||g.px.size()>kMaxTemplateCells)return false;
    const size_t n=g.px.size();
    uint64_t sum=0;
    for(uint8_t v:g.px)sum+=v;
    const int mean=int((sum+n/2)/n);
    t.tq.resize(n);
    t.sumTq=0;
    int64_t sq=0;
    for(size_t i=0;i<n;++i){
        const int v=int(g.px[i])-mean;
        t.tq[i]=int16_t(v);
        t.sumTq+=v;
        sq+=int64_t(v)*v;
    }
    const double var=double(sq)-double(t.sumTq)*double(t.sumTq)/double(n);
    if(var<double(n)*kMinTemplateDeviation*kMinTemplateDeviation)return false;
    t.tnorm=std::sqrt(var);
    return true;
}

Follower::Match Follower::correlateImpl(const Track& t,const Gray& win,int step){
    Match best;
    const int tw=t.tmpl.w,th=t.tmpl.h;
    if(t.tq.empty()||win.empty()||win.w<tw||win.h<th)return best;
    const int ww=win.w,wh=win.h;
    const int maxX=ww-tw,maxY=wh-th;
    // A wide search (right after a read) first looks at half the resolution, where a position costs a sixteenth,
    // then settles the position at full resolution. A stride over full-resolution positions would step over the narrow
    // peak of small text.
    int i0=0,i1=maxX,j0=0,j1=maxY;
    if(step>1&&tw>=8&&th>=4&&ww>=4&&wh>=4){
        auto half=[](const Gray& g){
            Gray h;h.w=g.w/2;h.h=g.h/2;h.px.resize(size_t(h.w)*size_t(h.h));
            for(int y=0;y<h.h;++y)for(int x=0;x<h.w;++x){
                const size_t a=size_t(2*y)*size_t(g.w)+size_t(2*x);
                h.px[size_t(y)*size_t(h.w)+size_t(x)]=uint8_t((g.px[a]+g.px[a+1]+g.px[a+size_t(g.w)]+g.px[a+size_t(g.w)+1]+2)/4);
            }
            return h;
        };
        Track coarse;
        coarse.tmpl=half(t.tmpl);
        const Gray coarseWin=half(win);
        if(prepare(coarse)){
            const Match c=correlateImpl(coarse,coarseWin,1);
            if(c.ok){
                i0=std::max(0,2*c.x-3);i1=std::min(maxX,2*c.x+3);
                j0=std::max(0,2*c.y-3);j1=std::min(maxY,2*c.y+3);
            }
        }
    }
    // (the coarse stage is done: it used the same scratch buffers as the full-resolution integral images below)
    const size_t stride=size_t(ww)+1;
    thread_local std::vector<uint32_t> sum;
    thread_local std::vector<uint64_t> sq;
    sum.assign(stride*(size_t(wh)+1),0);
    sq.assign(stride*(size_t(wh)+1),0);
    for(int y=0;y<wh;++y){
        uint32_t rs=0;uint64_t rq=0;
        for(int x=0;x<ww;++x){
            const uint32_t v=win.px[size_t(y)*size_t(ww)+size_t(x)];
            rs+=v;rq+=uint64_t(v)*v;
            sum[size_t(y+1)*stride+size_t(x+1)]=sum[size_t(y)*stride+size_t(x+1)]+rs;
            sq[size_t(y+1)*stride+size_t(x+1)]=sq[size_t(y)*stride+size_t(x+1)]+rq;
        }
    }
    const double n=double(tw)*double(th);
    auto score=[&](int i,int j)->double{
        auto box=[&](const auto& a)->double{
            return double(a[size_t(j+th)*stride+size_t(i+tw)])-double(a[size_t(j)*stride+size_t(i+tw)])
                  -double(a[size_t(j+th)*stride+size_t(i)])+double(a[size_t(j)*stride+size_t(i)]);
        };
        const double sw=box(sum),qw=box(sq);
        const double var=qw-sw*sw/n;
        if(var<n*kMinTemplateDeviation*kMinTemplateDeviation*0.25)return 0.0;
        int32_t dot=0;
        for(int y=0;y<th;++y){
            const uint8_t* w=&win.px[size_t(j+y)*size_t(ww)+size_t(i)];
            const int16_t* q=&t.tq[size_t(y)*size_t(tw)];
            int32_t acc=0;
            for(int x=0;x<tw;++x)acc+=int32_t(q[x])*int32_t(w[x]);
            dot+=acc;
        }
        const double cov=double(dot)-sw*double(t.sumTq)/n;
        return cov/(std::sqrt(var)*t.tnorm);
    };
    int bi=i0,bj=j0;double bs=-2;
    for(int j=j0;j<=j1;++j)for(int i=i0;i<=i1;++i){
        const double s=score(i,j);
        if(s>bs){bs=s;bi=i;bj=j;}
    }
    best.x=bi;best.y=bj;best.score=bs;best.fx=bi;best.fy=bj;best.ok=bs>-2;
    // sub-cell position from the peak's neighbours (a parabola through three scores)
    auto refine=[&](double a,double b,double c)->double{
        const double d=a-2*b+c;
        if(d>=-1e-9)return 0.0;
        return std::clamp(0.5*(a-c)/d,-0.5,0.5);
    };
    if(bi>0&&bi<maxX)best.fx=bi+refine(score(bi-1,bj),bs,score(bi+1,bj));
    if(bj>0&&bj<maxY)best.fy=bj+refine(score(bi,bj-1),bs,score(bi,bj+1));
    return best;
}

Follower::Match Follower::correlate(const Gray& tmpl,const Gray& win,int step){
    Track t;
    t.tmpl=tmpl;
    if(!prepare(t))return {};
    return correlateImpl(t,win,step);
}

void Follower::setFrame(int width,int height,int factor){
    const int f=factor>0?factor:factorFor(width);
    if(width==frameW_&&height==frameH_&&f==factor_)return;
    frameW_=width;frameH_=height;factor_=f;
    tracks_.clear();
}

void Follower::reset(){tracks_.clear();}

Follower::Track* Follower::find(uint64_t id){
    for(auto& t:tracks_)if(t.id==id)return &t;
    return nullptr;
}
const Follower::Track* Follower::find(uint64_t id)const{
    for(const auto& t:tracks_)if(t.id==id)return &t;
    return nullptr;
}

bool Follower::positionAt(const Track& t,int64_t at,double& x,double& y){
    if(t.hist.empty()){x=t.x;y=t.y;return true;}
    if(at<=t.hist.front().t){x=t.hist.front().x;y=t.hist.front().y;return true;}
    if(at>=t.hist.back().t){x=t.hist.back().x;y=t.hist.back().y;return true;}
    for(size_t i=1;i<t.hist.size();++i){
        const auto& a=t.hist[i-1];const auto& b=t.hist[i];
        if(at<=b.t){
            const double f=b.t>a.t?double(at-a.t)/double(b.t-a.t):1.0;
            x=a.x+(b.x-a.x)*f;y=a.y+(b.y-a.y)*f;
            return true;
        }
    }
    x=t.x;y=t.y;
    return true;
}

void Follower::seed(int64_t t0,const std::vector<Seed>& seeds,const std::vector<uint64_t>& keep){
    std::erase_if(tracks_,[&](const Track& t){
        for(const auto& s:seeds)if(s.id==t.id)return false;
        for(uint64_t id:keep)if(id==t.id)return false;
        return true;
    });
    for(const auto& s:seeds){
        Track fresh;
        fresh.id=s.id;fresh.tmpl=s.tmpl;
        if(!prepare(fresh)){
            std::erase_if(tracks_,[&](const Track& t){return t.id==s.id;});
            continue;
        }
        Track* old=find(s.id);
        if(old&&old->lost<kLostFrames){
            double ox=0,oy=0;
            positionAt(*old,t0,ox,oy);
            const double ocx=(s.box.x0+s.box.x1)/2,ocy=(s.box.y0+s.box.y1)/2;
            const double kcx=ox+old->relX+old->boxW/2,kcy=oy+old->relY+old->boxH/2;
            const double tolX=std::max(4.0*factor_,1.5*s.box.h()),tolY=std::max(3.0*factor_,1.0*s.box.h());
            if(std::fabs(ocx-kcx)<=tolX&&std::fabs(ocy-kcy)<=tolY){
                // Still the block that was followed: where it is now is where the new template is, plus what it moved since the read.
                const double nx=double(s.tx)+(old->x-ox),ny=double(s.ty)+(old->y-oy);
                const double sizeChange=std::fabs(s.box.w()-old->boxW)/std::max(1.0,old->boxW);
                if(sizeChange>0.2||std::fabs(s.box.h()-old->boxH)>0.3*std::max(1.0,old->boxH)){
                    old->boxW=s.box.w();old->boxH=s.box.h();
                    old->relX=s.box.x0-double(s.tx);old->relY=s.box.y0-double(s.ty);
                }else{
                    old->relX=old->x+old->relX-nx;old->relY=old->y+old->relY-ny;
                }
                const double dx=nx-old->x,dy=ny-old->y;
                for(auto& h:old->hist){h.x+=dx;h.y+=dy;}
                old->x=nx;old->y=ny;
                old->tmpl=std::move(fresh.tmpl);old->tq=std::move(fresh.tq);old->sumTq=fresh.sumTq;old->tnorm=fresh.tnorm;
                continue;
            }
        }
        fresh.x=double(s.tx);fresh.y=double(s.ty);fresh.tPos=t0;
        fresh.relX=s.box.x0-double(s.tx);fresh.relY=s.box.y0-double(s.ty);
        fresh.boxW=s.box.w();fresh.boxH=s.box.h();
        fresh.acquire=true;fresh.lastGoodMs=t0;
        fresh.hist.push_back({t0,fresh.x,fresh.y});
        if(old)*old=std::move(fresh);
        else tracks_.push_back(std::move(fresh));
    }
}

std::vector<Window> Follower::windows(int64_t now)const{
    std::vector<Window> out;
    if(frameW_<=0||frameH_<=0)return out;
    struct Item {Window w;bool acquire;};
    std::vector<Item> items;
    const int F=factor_;
    const int maxX=frameW_/F*F,maxY=frameH_/F*F;
    for(const auto& t:tracks_){
        const double dt=std::clamp(double(now-t.tPos)/1000.0,0.0,0.5);
        const double px=t.x+t.vx*dt,py=t.y+t.vy*dt;
        const double tw=double(t.tmpl.w)*F,th=double(t.tmpl.h)*F;
        double mx,my;
        if(t.acquire){mx=0.15*frameW_+0.1*std::fabs(t.vx);my=0.08*frameH_+0.1*std::fabs(t.vy);}
        else{
            const double widen=1.0+std::min(t.lost,6);
            mx=std::min(0.15*frameW_,(std::max(6.0*F,0.012*frameW_)+0.1*std::fabs(t.vx))*widen);
            my=std::min(0.08*frameH_,(std::max(4.0*F,0.008*frameH_)+0.1*std::fabs(t.vy))*widen);
        }
        const int x0=std::max(0,int(std::floor((px-mx)/F))*F),y0=std::max(0,int(std::floor((py-my)/F))*F);
        const int x1=std::min(maxX,int(std::ceil((px+tw+mx)/F))*F),y1=std::min(maxY,int(std::ceil((py+th+my)/F))*F);
        if(x1-x0<int(tw)+F||y1-y0<int(th)+F)continue;
        items.push_back({{t.id,x0,y0,x1-x0,y1-y0},t.acquire});
    }
    std::stable_sort(items.begin(),items.end(),[](const Item& a,const Item& b){
        if(a.acquire!=b.acquire)return a.acquire;
        return int64_t(a.w.w)*a.w.h<int64_t(b.w.w)*b.w.h;
    });
    uint64_t pixels=0;
    for(const auto& item:items){
        if(out.size()>=maxWindows)break;
        const uint64_t area=uint64_t(item.w.w)*uint64_t(item.w.h);
        if(pixels+area>maxWindowPixels)continue;
        pixels+=area;
        out.push_back(item.w);
    }
    return out;
}

bool Follower::feed(const Window& window,const Gray& pixels,int64_t at){
    Track* t=find(window.id);
    if(!t||pixels.empty())return false;
    if(at<=t->tPos)return false; // an older frame than the last measurement
    const int step=(t->acquire&&int64_t(pixels.w-t->tmpl.w+1)*int64_t(pixels.h-t->tmpl.h+1)>3000)?2:1;
    const Match m=correlateImpl(*t,pixels,step);
    const double need=t->acquire?minAcquireScore:minScore;
    if(!m.ok||m.score<need){if(t->lost==0)t->lostSinceMs=at;++t->lost;return false;}
    const double nx=double(window.x)+m.fx*factor_,ny=double(window.y)+m.fy*factor_;
    const double dt=double(at-t->tPos)/1000.0;
    // Speed: over the last ~200 ms (a game at 30 fps shows every picture twice: a single step is 0 or double)
    // and, right after a read, over the time since the picture the read took.
    const Hist* base=nullptr;
    for(const auto& h:t->hist)if(at-h.t<=200&&at-h.t>=60){base=&h;break;}
    if(dt>1.0){t->vx=t->vy=0;}
    else if(base){
        const double span=double(at-base->t)/1000.0;
        t->vx=std::clamp((nx-base->x)/span,-6000.0,6000.0);t->vy=std::clamp((ny-base->y)/span,-6000.0,6000.0);
    }else if(dt>0.002){
        const double ix=std::clamp((nx-t->x)/dt,-6000.0,6000.0),iy=std::clamp((ny-t->y)/dt,-6000.0,6000.0);
        if(t->acquire){t->vx=ix;t->vy=iy;}
        else{t->vx=0.5*t->vx+0.5*ix;t->vy=0.5*t->vy+0.5*iy;}
    }
    if(std::hypot(t->vx,t->vy)>=moveThresholdPx)t->lastMovingMs=at;
    t->x=nx;t->y=ny;t->tPos=at;t->lost=0;t->acquire=false;t->lastGoodMs=at;
    t->hist.push_back({at,nx,ny});
    // The block's look changes as it moves (a see-through bubble over passing scenery, perspective): while it is found
    // well, the template is taken anew from where it was found, so it does not wear out between two reads. The box does
    // not jump: only which pixels count as the template's origin changes (by under a cell).
    if(m.score>=0.75&&at-t->refreshedMs>=250){
        const int ri=int(std::lround(m.fx)),rj=int(std::lround(m.fy));
        if(ri>=0&&rj>=0&&ri+t->tmpl.w<=pixels.w&&rj+t->tmpl.h<=pixels.h){
            Track fresh;
            fresh.tmpl.w=t->tmpl.w;fresh.tmpl.h=t->tmpl.h;fresh.tmpl.px.resize(size_t(fresh.tmpl.w)*size_t(fresh.tmpl.h));
            for(int y=0;y<fresh.tmpl.h;++y)
                for(int x=0;x<fresh.tmpl.w;++x)
                    fresh.tmpl.px[size_t(y)*size_t(fresh.tmpl.w)+size_t(x)]=pixels.px[size_t(rj+y)*size_t(pixels.w)+size_t(ri+x)];
            if(prepare(fresh)){
                const double rx=double(window.x)+double(ri)*factor_,ry=double(window.y)+double(rj)*factor_;
                t->relX+=nx-rx;t->relY+=ny-ry;
                for(auto& h:t->hist){h.x+=rx-nx;h.y+=ry-ny;}
                t->x=rx;t->y=ry;
                t->tmpl=std::move(fresh.tmpl);t->tq=std::move(fresh.tq);t->sumTq=fresh.sumTq;t->tnorm=fresh.tnorm;
            }
        }
        t->refreshedMs=at;
    }
    while(t->hist.size()>2&&at-t->hist.front().t>kHistoryMs)t->hist.pop_front();
    return true;
}

std::vector<Follower::Placed> Follower::placed(int64_t nowMs){
    std::vector<Placed> out;
    for(auto& t:tracks_){
        double bx=t.x+t.relX,by=t.y+t.relY;
        const double speed=std::hypot(t.vx,t.vy);
        const bool moving=speed>=moveThresholdPx&&t.lost==0;
        // the lead fades in with the speed (a block that slows down must not jump back by the whole lead)
        const double lead=t.lost==0?std::clamp((speed-moveThresholdPx*0.5)/moveThresholdPx,0.0,1.0):0.0;
        bx+=t.vx*leadSeconds*lead;by+=t.vy*leadSeconds*lead;
        if(!t.pubValid||std::fabs(bx-t.pubX)>=1.0||std::fabs(by-t.pubY)>=1.0){t.pubX=bx;t.pubY=by;t.pubValid=true;}
        Placed p;
        p.id=t.id;
        p.box={t.pubX,t.pubY,t.pubX+t.boxW,t.pubY+t.boxH};
        p.moving=moving;
        // two pictures in a row without it (one noisy picture does not take a translation down)
        p.lostForMs=t.lost>=2?std::max<int64_t>(1,nowMs-t.lostSinceMs):0;
        p.recentlyMoving=t.lastMovingMs>0&&nowMs-t.lastMovingMs<=recentlyMovingMs;
        // not found for a while, or no picture has reached it for a while (its window is off the picture, the copies stopped)
        p.lost=t.lost>=kLostFrames||nowMs-t.lastGoodMs>kStaleMs;
        out.push_back(p);
    }
    return out;
}

} // namespace veyra::engine::follow
