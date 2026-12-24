#include "veyra/engine/BlockFollow.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>

namespace veyra::engine::follow {

namespace {
constexpr size_t kMaxTemplateCells=30000; // keeps the int32 sums of a correlation exact
constexpr double kMinTemplateDeviation=3.0; // a template flatter than this (brightness units) cannot be followed
constexpr int64_t kHistoryMs=2000;
constexpr int kLostFrames=15;
constexpr int kWideAfterLost=6;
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
    const int rw=i1-i0+1;
    thread_local std::vector<float> all;
    all.assign(size_t(rw)*size_t(j1-j0+1),-2.0f);
    for(int j=j0;j<=j1;++j)for(int i=i0;i<=i1;++i){
        const double s=score(i,j);
        all[size_t(j-j0)*size_t(rw)+size_t(i-i0)]=float(s);
        if(s>bs){bs=s;bi=i;bj=j;}
    }
    {
        const int sepx=std::max(tw/2,4),sepy=std::max(th/2,3);
        double s2=-2;int x2=0,y2=0;
        for(int j=j0;j<=j1;++j)for(int i=i0;i<=i1;++i){
            if(std::abs(i-bi)<sepx&&std::abs(j-bj)<sepy)continue;
            const double s=all[size_t(j-j0)*size_t(rw)+size_t(i-i0)];
            if(s>s2){s2=s;x2=i;y2=j;}
        }
        best.score2=s2;best.x2=x2;best.y2=y2;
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
    // A picture taken while the scenery slid is blurred: what the OCR made of it says little about where the text is, and a template cut from
    // it would not match the sharp pictures that follow. The blocks already followed keep what they have.
    const bool blurred=panStartMs_>0&&t0>=panStartMs_-100&&t0<=panLastMs_+250;
    for(const auto& s:seeds){
        Track fresh;
        fresh.id=s.id;fresh.tmpl=s.tmpl;
        if(!prepare(fresh)){
            std::erase_if(tracks_,[&](const Track& t){return t.id==s.id;});
            continue;
        }
        Track* old=find(s.id);
        // (another text at its place, or another box: nothing of how the last one moved holds for it)
        if(old&&!s.resized&&old->lost<kLostFrames){
            double ox=0,oy=0;
            positionAt(*old,t0,ox,oy);
            const double ocx=(s.box.x0+s.box.x1)/2,ocy=(s.box.y0+s.box.y1)/2;
            const double kcx=ox+old->relX+old->boxW/2,kcy=oy+old->relY+old->boxH/2;
            const double tolX=std::max(4.0*factor_,1.5*s.box.h()),tolY=std::max(3.0*factor_,1.0*s.box.h());
            if(std::fabs(ocx-kcx)<=tolX&&std::fabs(ocy-kcy)<=tolY){
                if(blurred)continue; // the follower is where the read says: keep its sharp template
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
        fresh.acquire=true;fresh.lastGoodMs=t0;fresh.goodX=fresh.x;fresh.goodY=fresh.y;fresh.goodMs=t0;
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
        // not found for a tenth of a second (a camera flick took it further than the window reaches): look over a wide area until it is found
        const bool wide=t.lost>=kWideAfterLost;
        if(wide){mx=0.28*frameW_;my=0.14*frameH_;}
        else if(t.acquire){mx=0.15*frameW_+0.1*std::fabs(t.vx);my=0.08*frameH_+0.1*std::fabs(t.vy);}
        else{
            const double widen=1.0+std::min(t.lost,6);
            mx=std::min(0.15*frameW_,(std::max(6.0*F,0.012*frameW_)+0.1*std::fabs(t.vx))*widen);
            my=std::min(0.08*frameH_,(std::max(4.0*F,0.008*frameH_)+0.1*std::fabs(t.vy))*widen);
            // the camera is turning: the scenery may slide further between two pictures than a still block ever moves
            if(now<panUntilMs_){mx=std::min(0.15*frameW_,mx+0.04*frameW_+0.06*std::fabs(groupVx_));my=std::min(0.08*frameH_,my+0.02*frameH_+0.06*std::fabs(groupVy_));}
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

void Follower::commitFound(Track& t,double nx,double ny,double score,int64_t at){
    const double dt=double(at-t.tPos)/1000.0;
    t.lastScore=score;t.pinStartMs=0;
    if(t.goodMs>0){t.frameDx=nx-t.goodX;t.frameDy=ny-t.goodY;t.frameDt=double(at-t.goodMs)/1000.0;}
    else t.frameDt=0;
    t.goodX=nx;t.goodY=ny;t.goodMs=at;t.foundAt=at;
    // Speed: over the last ~200 ms (a game at 30 fps shows every picture twice: a single step is 0 or double)
    // and, right after a read, over the time since the picture the read took.
    const Hist* base=nullptr;
    for(const auto& h:t.hist)if(at-h.t<=200&&at-h.t>=60){base=&h;break;}
    if(dt>1.0){t.vx=t.vy=0;}
    else if(base){
        const double span=double(at-base->t)/1000.0;
        t.vx=std::clamp((nx-base->x)/span,-6000.0,6000.0);t.vy=std::clamp((ny-base->y)/span,-6000.0,6000.0);
    }else if(dt>0.002){
        const double ix=std::clamp((nx-t.x)/dt,-6000.0,6000.0),iy=std::clamp((ny-t.y)/dt,-6000.0,6000.0);
        if(t.acquire){t.vx=ix;t.vy=iy;}
        else{t.vx=0.5*t.vx+0.5*ix;t.vy=0.5*t.vy+0.5*iy;}
    }
    if(std::hypot(t.vx,t.vy)>=moveThresholdPx)t.lastMovingMs=at;
    t.x=nx;t.y=ny;t.tPos=at;t.lost=0;t.acquire=false;t.lastGoodMs=at;
    t.hist.push_back({at,nx,ny});
}

bool Follower::onAnotherBlock(const Track& t,double nx,double ny,int64_t at)const{
    const double bw=std::max(1.0,t.boxW),bh=std::max(1.0,t.boxH);
    const double ax0=nx+t.relX,ay0=ny+t.relY,ax1=ax0+bw,ay1=ay0+bh;
    for(const auto& o:tracks_){
        if(o.id==t.id||o.lost>0||at-o.foundAt>100||o.foundAt==0)continue;
        const double bx0=o.x+o.relX,by0=o.y+o.relY,bx1=bx0+std::max(1.0,o.boxW),by1=by0+std::max(1.0,o.boxH);
        const double ix=std::min(ax1,bx1)-std::max(ax0,bx0),iy=std::min(ay1,by1)-std::max(ay0,by0);
        if(ix<=0||iy<=0)continue;
        const double inter=ix*iy,uni=bw*bh+(bx1-bx0)*(by1-by0)-inter;
        if(uni>0&&inter/uni>0.3)return true;
    }
    return false;
}

bool Follower::feed(const Window& window,const Gray& pixels,int64_t at){
    Track* t=find(window.id);
    if(!t||pixels.empty())return false;
    if(at<=t->tPos)return false; // an older frame than the last measurement
    const int step=((t->acquire||t->lost>=kWideAfterLost)&&int64_t(pixels.w-t->tmpl.w+1)*int64_t(pixels.h-t->tmpl.h+1)>3000)?2:1;
    Match m=correlateImpl(*t,pixels,step);
    const bool wide=t->lost>=kWideAfterLost;
    const double need=(t->acquire||wide)?minAcquireScore:minScore;
    const double dt=double(at-t->tPos)/1000.0;
    // Where the block should be by its own speed: of two matches that fit about as well, the one near it is the block, the other is a bubble that looks alike.
    const double predX=t->x+t->vx*std::clamp(dt,0.0,0.5),predY=t->y+t->vy*std::clamp(dt,0.0,0.5);
    if(!t->acquire&&m.ok&&m.score2>=need&&m.score-m.score2<0.25){
        const double d1=std::hypot(double(window.x)+m.fx*factor_-predX,double(window.y)+m.fy*factor_-predY);
        const double d2=std::hypot(double(window.x)+m.x2*factor_-predX,double(window.y)+m.y2*factor_-predY);
        if(d1>0.06*frameW_&&d2<0.5*d1){m.x=m.x2;m.y=m.y2;m.fx=m.x2;m.fy=m.y2;m.score=m.score2;}
    }
    const double nx=double(window.x)+m.fx*factor_,ny=double(window.y)+m.fy*factor_;
    // A match far from where the block must be, and not a very good one, may be another bubble that looks alike (a dark box with white letters in
    // it). It is not taken now: it waits (endFrame) for another block to have moved by the same amount, as every block does when the camera turns.
    const double jump=std::hypot(nx-(t->x+t->vx*std::clamp(dt,0.0,0.5)),ny-(t->y+t->vy*std::clamp(dt,0.0,0.5)));
    const bool lookalike=!t->acquire&&!wide&&jump>0.12*frameW_&&m.score<0.8;
    // A far match waits for the other blocks even when it is weak (a blurred picture): it is believed only if they moved the same way.
    const bool farMatch=!t->acquire&&!wide&&jump>0.12*frameW_;
    if(m.ok&&farMatch&&m.score>=minCandScore){
        t->nCands=0;t->candAt=at;
        t->cands[t->nCands++]={nx,ny,m.score};
        if(m.score2>=minCandScore)t->cands[t->nCands++]={double(window.x)+m.x2*factor_,double(window.y)+m.y2*factor_,m.score2};
    }
    // On another block that is followed well: it has matched the bubble next to it, not itself.
    const bool onNeighbour=m.ok&&m.score>=need&&!lookalike&&!t->acquire&&onAnotherBlock(*t,nx,ny,at);
    if(m.ok&&m.score>=need){if(lookalike)++counters_.lookalike;else if(onNeighbour)++counters_.neighbour;}
    if(!m.ok||m.score<need||lookalike||onNeighbour){if(t->lost==0)t->lostSinceMs=at;++t->lost;t->failedAt=at;return false;}
    commitFound(*t,nx,ny,m.score,at);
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

void Follower::endFrame(int64_t at){
    const double dtFrame=lastEndMs_>0?std::clamp(double(at-lastEndMs_)/1000.0,0.001,0.1):0.016;
    lastEndMs_=at;
    // Blocks whose matches were far from where they were: believed only when two or more moved by the same amount (the whole picture slid).
    // Each block brings its two best matches (one may be a bubble that looks alike); the amount most blocks agree on is the slide.
    {
        std::vector<Track*> far;
        for(auto& t:tracks_)if(t.candAt==at&&t.failedAt==at&&t.nCands>0)far.push_back(&t);
        if(far.size()>=2){
            auto disp=[](const Track& t,int k){return std::pair<double,double>{t.cands[k].x-t.x,t.cands[k].y-t.y};};
            auto near=[](std::pair<double,double> a,std::pair<double,double> b){
                return std::hypot(a.first-b.first,a.second-b.second)<=std::max(30.0,0.15*std::hypot(a.first,a.second));
            };
            int bestCount=0;std::pair<double,double> centre{0,0};
            for(size_t i=0;i<far.size();++i)for(int a=0;a<far[i]->nCands;++a){
                int count=0;
                for(size_t j=0;j<far.size();++j){
                    if(i==j)continue;
                    for(int b2=0;b2<far[j]->nCands;++b2)if(near(disp(*far[i],a),disp(*far[j],b2))){++count;break;}
                }
                if(count>bestCount){bestCount=count;centre=disp(*far[i],a);}
            }
            if(bestCount>=1){
                for(auto* tp:far){
                    Track& t=*tp;
                    int pick=-1;double pd=1e18;
                    for(int k=0;k<t.nCands;++k){
                        const auto d=disp(t,k);
                        if(!near(centre,d))continue;
                        const double dd=std::hypot(d.first-centre.first,d.second-centre.second);
                        if(dd<pd){pd=dd;pick=k;}
                    }
                    if(pick<0)continue;
                    if(onAnotherBlock(t,t.cands[pick].x,t.cands[pick].y,at))continue;
                    t.failedAt=0;
                    commitFound(t,t.cands[pick].x,t.cands[pick].y,t.cands[pick].score,at);
                    if(at>=panUntilMs_)panStartMs_=at;
                    const double sp=std::hypot(t.frameDx,t.frameDy)/std::max(0.001,t.frameDt),cap=8000.0;
                    const double k=sp>cap?cap/sp:1.0;
                    groupVx_=t.frameDx/std::max(0.001,t.frameDt)*k;groupVy_=t.frameDy/std::max(0.001,t.frameDt)*k;
                    panUntilMs_=at+panHoldMs;panLastMs_=at;
                }
            }
        }
    }
    std::vector<double> vx,vy,sx,sy;
    for(const auto& t:tracks_){
        if(t.foundAt!=at||t.frameDt<=0.002||t.frameDt>0.2||t.lastScore<minPanScore)continue;
        vx.push_back(t.frameDx/t.frameDt);vy.push_back(t.frameDy/t.frameDt);
        // the step of one picture (not of a block that was found again after a while): what the scenery slid between two pictures
        if(t.frameDt<=2.5*dtFrame){sx.push_back(t.frameDx);sy.push_back(t.frameDy);}
    }
    auto median=[](std::vector<double> v){std::sort(v.begin(),v.end());return v[v.size()/2];};
    bool fresh=false;
    if(vx.size()>=2){
        const double mx=median(vx),my=median(vy);
        // blocks that slid together: how many are within a third (or 100 px/s) of the median
        size_t agree=0;
        for(size_t i=0;i<vx.size();++i)
            if(std::hypot(vx[i]-mx,vy[i]-my)<=std::max(100.0,0.33*std::hypot(mx,my)))++agree;
        if(agree>=2&&std::hypot(mx,my)>=panSpeedPx){
            if(at>=panUntilMs_){panStartMs_=at;++counters_.pans;} // a new slide, not the tail of the last
            const double cap=8000.0,sp=std::hypot(mx,my);
            groupVx_=sp>cap?mx*cap/sp:mx;groupVy_=sp>cap?my*cap/sp:my;panUntilMs_=at+panHoldMs;panLastMs_=at;fresh=true;
            if(sx.size()>=2){stepX_=median(sx);stepY_=median(sy);}else{stepX_=groupVx_*dtFrame;stepY_=groupVy_*dtFrame;}
        }
    }
    // Several blocks that were found a moment ago are all missing now, at once: the scenery slid so fast that the pictures are blurred and the
    // blocks are further away than a window reaches. It is a camera turning (or a scene change): look further, and do not take them for gone.
    if(!fresh){
        size_t missing=0,wereThere=0;
        for(const auto& t:tracks_){
            if(t.goodMs<=0)continue;
            if(t.failedAt==at&&at-t.goodMs<=250){++missing;}
            if(at-t.goodMs<=250)++wereThere;
        }
        if(missing>=2&&missing*2>=wereThere){
            if(at>=panUntilMs_)panStartMs_=at;
            panUntilMs_=std::max(panUntilMs_,at+400);panLastMs_=at;
        }
    }
    if(at>=panUntilMs_)return;
    // the blocks not found in this picture go with the scenery: the speed it was found to slide at, kept (and fading) when none was found now
    if(!fresh){groupVx_*=0.9;groupVy_*=0.9;stepX_*=0.9;stepY_*=0.9;}
    for(auto& t:tracks_){
        if(t.failedAt!=at)continue;
        const double dt=std::min(0.1,double(at-std::max(t.tPos,t.pinnedAt))/1000.0);
        if(dt<=0)continue;
        if(maxPinMs<=0)continue; // pinned to the text: a block that is not found is not moved by a guess
        if(t.pinStartMs==0)t.pinStartMs=at;
        if(at-t.pinStartMs>maxPinMs)continue; // carried along long enough without being found: it is lost
        // by the slide of the last picture (not by a speed times a time: the pictures' times jitter by milliseconds); never far from where it was found
        const double nxp=t.x+stepX_,nyp=t.y+stepY_;
        if(std::hypot(nxp-t.goodX,nyp-t.goodY)>0.18*frameW_)continue;
        t.x=nxp;t.y=nyp;++counters_.carried;
        t.pinnedAt=at;t.tPos=at;
        t.hist.push_back({at,t.x,t.y});
        while(t.hist.size()>2&&at-t.hist.front().t>kHistoryMs)t.hist.pop_front();
    }
    (void)dtFrame;
}

std::vector<Follower::Placed> Follower::placed(int64_t nowMs){
    std::vector<Placed> out;
    for(auto& t:tracks_){
        double bx=t.x+t.relX,by=t.y+t.relY;
        const double speed=std::hypot(t.vx,t.vy);
        const bool moving=speed>=moveThresholdPx&&t.lost==0;
        // the lead fades in with the speed (a block that slows down must not jump back by the whole lead)
        const double lead=t.lost==0?std::clamp((speed-moveThresholdPx*0.5)/moveThresholdPx,0.0,1.0):0.0;
        // (never further than a block's own few pixels: the speed is an average of the last 200 ms, and a camera flick that stops in a tenth
        // of a second would otherwise throw the box hundreds of pixels past its text)
        double lx=t.vx*leadSeconds*lead,ly=t.vy*leadSeconds*lead;
        const double leadLen=std::hypot(lx,ly);
        if(leadLen>maxLeadPx){lx*=maxLeadPx/leadLen;ly*=maxLeadPx/leadLen;}
        bx+=lx;by+=ly;
        if(!t.pubValid||std::fabs(bx-t.pubX)>=1.0||std::fabs(by-t.pubY)>=1.0){t.pubX=bx;t.pubY=by;t.pubValid=true;}
        Placed p;
        p.id=t.id;
        p.box={t.pubX,t.pubY,t.pubX+t.boxW,t.pubY+t.boxH};
        p.moving=moving;
        const bool pinned=t.pinnedAt>0&&nowMs-t.pinnedAt<=400&&nowMs<panUntilMs_+400;
        // two pictures in a row without it (one noisy picture does not take a translation down)
        // carried along with the scenery while the camera turns: not missing, whatever the template says
        p.lostForMs=(t.lost>=2&&!pinned)?std::max<int64_t>(1,nowMs-t.lostSinceMs):0;
        p.recentlyMoving=t.lastMovingMs>0&&nowMs-t.lastMovingMs<=recentlyMovingMs;
        // not found for a while, or no picture has reached it for a while (its window is off the picture, the copies stopped)
        p.pinned=pinned;
        p.panning=nowMs<panUntilMs_;
        p.lost=(t.lost>=kLostFrames||nowMs-t.lastGoodMs>kStaleMs)&&!pinned;
        out.push_back(p);
    }
    return out;
}

} // namespace veyra::engine::follow
