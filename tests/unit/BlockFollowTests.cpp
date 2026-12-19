// Following text blocks between OCR reads: the template is found again in later frames, a block
// that moved while the OCR was reading is caught up with, and a still block does not wobble.
#include "veyra/engine/BlockFollow.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>

using namespace veyra::engine::follow;

namespace {
int failures=0;
void check(bool passed,const char* name){
    std::printf("%s %s\n",passed?"PASS":"FAIL",name);
    if(!passed)++failures;
}

constexpr int W=1920,H=1080;

uint32_t hash(uint32_t a,uint32_t b,uint32_t c=0){
    uint32_t h=a*374761393u+b*668265263u+c*2147483647u;
    h=(h^(h>>13))*1274126177u;
    return h^(h>>16);
}

// A picture: scenery (blocks of noise), and a speech bubble at (bx,by) 200x30 with glyph-like strokes
// that sees the scenery through it. `noise` adds per-frame noise (capture noise, compression).
struct Scene {
    double bx=0,by=0;
    bool bubble=true;
    uint32_t seed=0;
    int noise=0;
    int shade=0;     // a one-sided shadow beside the bubble: neighbouring positions fit unequally well (the sub-cell estimate gets a bias)
    uint8_t pixel(int x,int y)const{
        int v=60+int(hash(uint32_t(x/6),uint32_t(y/6))%120); // scenery
        if(bubble&&x>=int(bx)&&x<int(bx)+200&&y>=int(by)&&y<int(by)+30){
            const int gx=(x-int(bx))/3,gy=(y-int(by))/3;
            const bool stroke=(hash(uint32_t(gx),uint32_t(gy),7)%100)<45;
            v=stroke?235:(v/4+10); // dark see-through bubble, white strokes
        }
        if(shade&&x<int(bx)&&x>=int(bx)-14)v=std::clamp(v-shade*(14-(int(bx)-x))/14,0,255);
        if(noise)v+=int(hash(uint32_t(x),uint32_t(y),seed)%uint32_t(2*noise+1))-noise;
        return uint8_t(std::clamp(v,0,255));
    }
};

Gray cut(const Scene& s,int x,int y,int w,int h,int F){
    Gray g;g.w=w/F;g.h=h/F;g.px.resize(size_t(g.w)*size_t(g.h));
    for(int cy=0;cy<g.h;++cy)for(int cx=0;cx<g.w;++cx){
        int sum=0;
        for(int dy=0;dy<F;++dy)for(int dx=0;dx<F;++dx)sum+=s.pixel(x+cx*F+dx,y+cy*F+dy);
        g.px[size_t(cy)*size_t(g.w)+size_t(cx)]=uint8_t(sum/(F*F));
    }
    return g;
}

// What the OCR thread hands over for a block it read in `s`: template on the cell grid + its box.
Seed seedFor(uint64_t id,const Scene& s,int F){
    Seed seed;
    seed.id=id;
    seed.box={s.bx,s.by,s.bx+200,s.by+30};
    seed.tx=int(std::floor((s.bx-4)/F))*F;seed.ty=int(std::floor((s.by-4)/F))*F;
    const int w=int(std::ceil((s.bx+204-seed.tx)/F))*F,h=int(std::ceil((s.by+34-seed.ty)/F))*F;
    seed.tmpl=cut(s,seed.tx,seed.ty,w,h,F);
    return seed;
}

// One frame at time t: copies what the follower wants and feeds it back. Returns the windows' pixel count.
uint64_t step(Follower& f,const Scene& s,int64_t t){
    uint64_t pixels=0;
    for(const auto& w:f.windows(t)){
        pixels+=uint64_t(w.w)*uint64_t(w.h);
        f.feed(w,cut(s,w.x,w.y,w.w,w.h,f.factor()),t);
    }
    return pixels;
}

void findsShift(){
    Scene a;a.bx=500;a.by=300;
    const Seed seed=seedFor(1,a,2);
    Scene b=a;b.bx=537;b.by=306;
    const Gray win=cut(b,seed.tx-100,seed.ty-60,seed.tmpl.w*2+260,seed.tmpl.h*2+120,2);
    const auto m=Follower::correlate(seed.tmpl,win,1);
    std::printf("  found at %.2f,%.2f (want %d,%d) score %.3f\n",seed.tx-100+m.fx*2,seed.ty-60+m.fy*2,seed.tx+37,seed.ty+6,m.score);
    check(m.ok&&m.score>0.6&&std::fabs((seed.tx-100+m.fx*2)-(seed.tx+37))<=1.0&&std::fabs((seed.ty-60+m.fy*2)-(seed.ty+6))<=1.0,"the template is found where the bubble moved to");
    const auto coarse=Follower::correlate(seed.tmpl,win,3);
    check(coarse.ok&&std::fabs(coarse.fx-m.fx)<=0.5&&std::fabs(coarse.fy-m.fy)<=0.5,"the coarse search finds the same place");
    // the wide search (coarse stage first) lands exactly where the full search does, wherever the bubble went
    bool same=true;
    for(int k=0;k<12;++k){
        Scene c=a;c.bx=500+double(k*53%211)-100;c.by=300+double(k*29%97)-40;
        const Gray w2=cut(c,seed.tx-120,seed.ty-70,seed.tmpl.w*2+300,seed.tmpl.h*2+140,2);
        const auto full=Follower::correlate(seed.tmpl,w2,1),wide=Follower::correlate(seed.tmpl,w2,2);
        if(!full.ok||!wide.ok||std::fabs(full.fx-wide.fx)>0.01||std::fabs(full.fy-wide.fy)>0.01||std::fabs(full.score-wide.score)>1e-9)same=false;
    }
    check(same,"the wide search finds exactly the full search's position at twelve places");
    Gray flat;flat.w=40;flat.h=8;flat.px.assign(320,100);
    check(!Follower::correlate(flat,win,1).ok,"a flat template cannot be followed");
}

void followsMotion(){
    Follower f;
    f.setFrame(W,H);
    const int F=f.factor();
    check(F==2,"1920 px wide: two pixels per cell");
    Scene s;s.bx=900;s.by=400;
    const double vx=-450,vy=-25; // px/s: a running character's bubble
    f.seed(0,{seedFor(1,s,F)},{});
    check(f.size()==1,"a block is followed after the read");
    // the OCR answered 300 ms after its picture: first frame we see is already 300 ms later
    int64_t t=300;
    double worst=0;
    for(int i=0;i<90;++i,t+=16){
        s.bx=900+vx*double(t)/1000.0;s.by=400+vy*double(t)/1000.0;
        step(f,s,t);
        if(i>=3){
            const auto p=f.placed(t);
            // the box is drawn lead seconds ahead of the measurement: compare with where the bubble is at t+lead
            const double ex=900+vx*(double(t)/1000.0+f.leadSeconds),ey=400+vy*(double(t)/1000.0+f.leadSeconds);
            worst=std::max(worst,std::max(std::fabs(p[0].box.x0-ex),std::fabs(p[0].box.y0-ey)));
        }
    }
    std::printf("  worst error while following: %.2f px\n",worst);
    check(worst<=4.0,"the box stays within 4 px of the bubble while it runs");
    const auto p=f.placed(t);
    check(p.size()==1&&p[0].moving&&!p[0].lost,"moving, not lost");
    check(std::fabs(p[0].box.w()-200)<1&&std::fabs(p[0].box.h()-30)<1,"the box keeps the OCR's size");
}

void catchesUpAfterAFarMove(){
    Follower f;f.setFrame(W,H);
    Scene s;s.bx=1200;s.by=500;
    f.seed(0,{seedFor(1,s,f.factor())},{});
    s.bx=1200-260;s.by=500+20; // 0.6 s of running before the first frame arrives
    int64_t t=600;
    step(f,s,t);
    const auto p=f.placed(t);
    // it moved 260 px in 600 ms: the box is drawn a lead ahead of where it was found
    const double ahead=-260.0/0.6*f.leadSeconds,aheadY=20.0/0.6*f.leadSeconds;
    check(p.size()==1&&std::fabs(p[0].box.x0-(s.bx+ahead))<=3&&std::fabs(p[0].box.y0-(s.by+aheadY))<=3,"a bubble that moved 260 px while the OCR was reading is found at once");
}

void stillBlockDoesNotWobble(){
    Follower f;f.setFrame(W,H);
    Scene s;s.bx=700;s.by=800;s.noise=6;
    f.seed(0,{seedFor(1,s,f.factor())},{});
    int64_t t=100;
    std::optional<Box> first;
    int changes=0;
    for(int i=0;i<120;++i,t+=16){
        s.seed=uint32_t(i);
        step(f,s,t);
        const auto p=f.placed(t);
        if(!first)first=p[0].box;
        else if(p[0].box.x0!=first->x0||p[0].box.y0!=first->y0){++changes;first=p[0].box;}
    }
    check(changes==0,"a still block's box does not change from frame to frame (no overlay redraw)");
    const auto p=f.placed(t);
    check(std::fabs(p[0].box.x0-700)<1.5&&std::fabs(p[0].box.y0-800)<1.5&&!p[0].moving,"and it is where the OCR put it");
}

void readsCorrectWithoutJumping(){
    Follower f;f.setFrame(W,H);
    Scene s;s.bx=640;s.by=360;
    f.seed(0,{seedFor(1,s,f.factor())},{});
    int64_t t=16;
    for(int i=0;i<30;++i,t+=16){step(f,s,t);}
    const Box before=f.placed(t)[0].box;
    // the next read: the OCR's box is a few pixels different (a word more at the end), same place on screen
    Seed again=seedFor(1,s,f.factor());
    again.box.x0-=3;again.box.x1+=17;again.box.y0+=2;
    f.seed(t,{again},{});
    const Box after=f.placed(t)[0].box;
    check(std::fabs(after.x0-before.x0)<=1.0&&std::fabs(after.y0-before.y0)<=1.0&&std::fabs(after.w()-before.w())<=1.0,"a read whose box jitters a little does not move the box");
    for(int i=0;i<30;++i,t+=16)step(f,s,t);
    const Box later=f.placed(t)[0].box;
    check(std::fabs(later.x0-before.x0)<=1.5&&std::fabs(later.y0-before.y0)<=1.5,"and following goes on from the new template");
}

void readsMovingBlockKeepsFollowing(){
    Follower f;f.setFrame(W,H);
    Scene s;s.bx=1400;s.by=300;
    const double vx=-380;
    f.seed(0,{seedFor(1,s,f.factor())},{});
    int64_t t=0;
    double worst=0;
    for(int i=0;i<220;++i,t+=16){
        s.bx=1400+vx*double(t)/1000.0;
        // an OCR read every 600 ms, answered 250 ms after its picture
        if(i>0&&i%38==0){
            Scene at=s;at.bx=1400+vx*double(t-250)/1000.0;
            f.seed(t-250,{seedFor(1,at,f.factor())},{});
        }
        step(f,s,t);
        if(i>=5){
            const auto p=f.placed(t);
            const double ex=1400+vx*(double(t)/1000.0+f.leadSeconds);
            worst=std::max(worst,std::fabs(p[0].box.x0-ex));
        }
    }
    std::printf("  worst error with re-seeding: %.2f px\n",worst);
    check(worst<=5.0,"re-seeding every 600 ms while the bubble runs does not disturb the following");
}

void lostAndGone(){
    Follower f;f.setFrame(W,H);
    Scene s;s.bx=800;s.by=500;
    f.seed(0,{seedFor(1,s,f.factor())},{});
    int64_t t=16;
    for(int i=0;i<10;++i,t+=16)step(f,s,t);
    const Box at=f.placed(t)[0].box;
    s.bubble=false; // the dialogue closed
    for(int i=0;i<30;++i,t+=16)step(f,s,t);
    const auto p=f.placed(t);
    check(p.size()==1&&p[0].lost,"a bubble that is not found any more is marked lost");
    check(std::fabs(p[0].box.x0-at.x0)<1&&std::fabs(p[0].box.y0-at.y0)<1,"and its box stays where it was last found");
    s.bubble=true;
    for(int i=0;i<40;++i,t+=16)step(f,s,t);
    check(!f.placed(t)[0].lost,"a bubble that is back is found again (the window widened while lost)");
    f.seed(t,{},{}); // the reader no longer follows it
    check(f.size()==0,"a block not in the latest read is forgotten");
}

void movingThenMissing(){
    Follower f;f.setFrame(W,H);
    Scene s;s.bx=1300;s.by=500;
    f.seed(0,{seedFor(1,s,f.factor())},{});
    int64_t t=16;
    for(int i=0;i<40;++i,t+=16){s.bx=1300-400.0*double(t)/1000.0;step(f,s,t);}
    auto p=f.placed(t);
    check(p[0].recentlyMoving&&p[0].lostForMs==0,"a running bubble: recently moving, found");
    s.bubble=false; // it walked out of sight
    const int64_t gone=t;
    for(int i=0;i<12;++i,t+=16)step(f,s,t);
    p=f.placed(t);
    check(p[0].lostForMs>=150&&p[0].lostForMs<=t-gone+16&&p[0].recentlyMoving,"missing time is counted from the first picture without it");
    // a bubble that stood still is not "moving" when it goes
    Follower g;g.setFrame(W,H);
    Scene d;d.bx=700;d.by=800;
    g.seed(0,{seedFor(1,d,g.factor())},{});
    int64_t u=16;
    for(int i=0;i<40;++i,u+=16)step(g,d,u);
    d.bubble=false;
    for(int i=0;i<12;++i,u+=16)step(g,d,u);
    const auto q=g.placed(u);
    check(q[0].lostForMs>0&&!q[0].recentlyMoving,"a standing bubble that goes is not a moving one");
    // found again: the count restarts
    d.bubble=true;
    for(int i=0;i<30;++i,u+=16)step(g,d,u);
    check(g.placed(u)[0].lostForMs==0,"found again: not missing");
}

// Two bubbles slide together at 2600 px/s (the camera turns under a player standing still): the pictures are blurred and the templates
// are not matched. The blocks are carried along with the scenery and keep their place; and they are not missing.
void cameraFlick(){
    Follower f;f.setFrame(W,H);
    Scene a;a.bx=500;a.by=300;
    Scene b;b.bx=1100;b.by=380;
    auto both=[&](double dx){
        Scene sa=a,sb=b;sa.bx-=dx;sb.bx-=dx;
        return std::pair<Scene,Scene>{sa,sb};
    };
    // the scene is drawn with two bubbles: a Scene holds one, so feed each block its own picture
    f.seed(0,{seedFor(1,a,f.factor()),seedFor(2,b,f.factor())},{});
    int64_t t=16;
    for(int i=0;i<30;++i,t+=16){
        for(const auto& w:f.windows(t)){
            const Scene& s=w.id==1?a:b;
            f.feed(w,cut(s,w.x,w.y,w.w,w.h,f.factor()),t);
        }
        f.endFrame(t);
    }
    check(f.placed(t)[0].lostForMs==0&&!f.placed(t)[0].panning,"standing blocks: found, the camera is not turning");
    // the flick: 6 pictures that slide 44 px each (2600 px/s); the pictures cannot be matched (a blurred smear)
    double slid=0;
    Scene smear=a;smear.bubble=false;
    for(int i=0;i<6;++i,t+=16){
        slid+=44;
        const bool seen=i<2; // the first two pictures are still sharp enough: the blocks are found, sliding
        for(const auto& w:f.windows(t)){
            Scene sa=w.id==1?a:b;sa.bx-=slid;
            f.feed(w,cut(seen?sa:smear,w.x,w.y,w.w,w.h,f.factor()),t);
        }
        f.endFrame(t);
    }
    const auto p=f.placed(t);
    check(p.size()==2&&p[0].panning,"two blocks that slid together: the camera is turning");
    check(p[0].panning,"(the camera is still judged to be turning, so the presenter does not hide them)");
    check(!p[0].pinned&&p[0].box.x0>a.bx-140&&p[1].box.x0>b.bx-140,"a block that is not found is not moved by a guess: it stays where its text was last seen");
}

// A block that stands still, with a bias in the sub-cell estimate (one-sided shading next to it): every new template (a refresh while found,
// a re-seed with every OCR read) used to add the bias again, and the box crept sideways (a real test: 0.6 px/s at 4K, a block box 20 px off
// after 100 s while the OCR said the text had not moved).
void stillBlockDoesNotCreep(){
    Follower f;f.setFrame(W,H);
    Scene s;s.bx=700.0;s.by=800;s.shade=90;s.noise=3;
    f.seed(0,{seedFor(1,s,f.factor())},{});
    int64_t t=16;
    double first=-1;
    for(int i=0;i<900;++i,t+=16){   // 14 seconds
        s.seed=uint32_t(i);
        if(i>0&&i%38==0)f.seed(t-16,{seedFor(1,s,f.factor())},{}); // an OCR read every 600 ms
        step(f,s,t);f.endFrame(t);
        const auto p=f.placed(t);
        if(i==60)first=p[0].box.x0;
        if(i==899){
            std::printf("  still block: box x %.2f after 1 s, %.2f after 14 s (the text is at %.0f)\n",first,p[0].box.x0,s.bx);
            check(std::fabs(p[0].box.x0-first)<1.5&&std::fabs(p[0].box.x0-s.bx)<4.0,"a still block does not creep sideways over 14 s of refreshes and re-seeds");
        }
    }
}

void limitsAndReset(){
    Follower f;f.setFrame(W,H);
    Scene s;s.bx=800;s.by=500;
    std::vector<Seed> seeds;
    for(uint64_t id=1;id<=12;++id){
        Scene a=s;a.bx=100+double(id)*120;a.by=100+double(id)*60;
        auto sd=seedFor(id,a,f.factor());
        seeds.push_back(sd);
    }
    f.seed(0,seeds,{});
    check(f.windows(10).size()<=f.maxWindows,"at most maxWindows windows are asked for");
    f.setFrame(W,H);
    check(f.size()>0,"the same frame size keeps the blocks");
    f.setFrame(1280,720);
    check(f.size()==0&&f.factor()==1,"a new frame size forgets them");
    check(factorFor(3840)==3&&factorFor(1920)==2&&factorFor(1280)==1,"the cell size follows the width");
}
} // namespace

int main(){
    findsShift();
    followsMotion();
    catchesUpAfterAFarMove();
    stillBlockDoesNotWobble();
    readsCorrectWithoutJumping();
    readsMovingBlockKeepsFollowing();
    lostAndGone();
    movingThenMissing();
    stillBlockDoesNotCreep();
    cameraFlick();
    limitsAndReset();
    std::printf("%s\n",failures?"FAILED":"OK");
    return failures?1:0;
}
