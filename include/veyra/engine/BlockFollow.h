#pragma once
// Following text blocks between OCR reads (Live translation "Overlay on source").
//
// The OCR reads the picture a couple of times a second and takes a few hundred
// milliseconds to answer, so a box taken from it alone lags behind text that moves
// (a speech bubble above a running character). The Follower keeps the look of each
// block (a small brightness template cut from the picture the OCR read) and finds it
// again in every newer frame by normalised cross-correlation inside a small window
// around where it was, which costs far less than a read. Each OCR read re-seeds the
// templates and corrects the box, so drift cannot build up.
//
// Portable C++ (no Windows, no D3D12): the capture code copies the windows of the
// picture and converts them to brightness; this file decides which windows are wanted
// and where the block went. Used from one thread only (ScreenTextCapture's follower
// thread); the caller passes the clock.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace veyra::engine::follow {

// 8-bit brightness cells: one cell is `factor` x `factor` pixels of the picture.
struct Gray {
    int w=0,h=0;
    std::vector<uint8_t> px;
    bool empty()const{return w<=0||h<=0||px.size()!=size_t(w)*size_t(h);}
};

// Pixels of the picture the OCR read (the picture's own pixels, not fractions).
struct Box {
    double x0=0,y0=0,x1=0,y1=0;
    double w()const{return x1-x0;}
    double h()const{return y1-y0;}
};

// A rectangle of the picture to copy for the next step (picture pixels, aligned to the factor).
struct Window {
    uint64_t id=0;
    int x=0,y=0,w=0,h=0;
};

// A block seen by an OCR read: its template (cut at the picture's cell grid, origin tx,ty in
// picture pixels) and the box the OCR gave.
struct Seed {
    uint64_t id=0;
    Gray tmpl;
    int tx=0,ty=0;
    Box box;
    bool resized=false; // the box is another one than before (not the scatter of the reads): it is taken as it is
};

// Picture pixels per brightness cell: keeps the picture at most ~1280 cells wide.
int factorFor(int frameWidth);

class Follower {
public:
    // Tunables (the defaults are what the engine uses).
    double maxLeadPx=0;            // the box is pinned to the text as last measured: no look-ahead (0).           // the lead is never longer than this
    double leadSeconds=0.0; // no look-ahead: the box is where the text was found in the newest picture, never where it is guessed to be
    double leadSecondsUnused=0.06;       // the box is drawn this far ahead of the last measurement (capture to screen delay)
    double panSpeedPx=300;         // px/s: a slide this fast, shared by two or more blocks, is the camera turning
    int64_t maxPinMs=0;            // 0: a block that is not found is not moved at all (it stays where the text was last seen).          // a block is carried along with the scenery for at most this long without being found again
    double minCandScore=0.3;       // a match this good, far from the block, is kept to see whether the other blocks moved the same way
    double minPanScore=0.55;       // only blocks matched this well tell how the scenery slides
    int64_t panHoldMs=700;         // the camera counts as turning this long after the last slide
    int64_t recentlyMovingMs=2500; // a block that moved within this time counts as a moving one
    double moveThresholdPx=40;     // below this speed (px/s) a block counts as still
    double minScore=0.4;           // correlation needed to accept a move while following
    double minAcquireScore=0.6;    // ... right after a read (the block may have moved far)
    size_t maxWindows=8;
    uint64_t maxWindowPixels=3'000'000; // all windows of one step together

    // The picture's size and the cell size (0: factorFor(width)). A change forgets everything followed.
    void setFrame(int width,int height,int factor=0);
    int factor()const{return factor_;}
    int frameWidth()const{return frameW_;}
    int frameHeight()const{return frameH_;}
    // An OCR read, taken at t0Ms (when its picture was copied): the blocks it found that are followed
    // and the ones that are not followed any more (every id not in `seeds` and not in `keep` is forgotten).
    void seed(int64_t t0Ms,const std::vector<Seed>& seeds,const std::vector<uint64_t>& keep);
    // One picture's windows have all been fed (they share the time `atMs`): the blocks that were found tell whether the camera is turning
    // (two or more slid the same way: the scenery is sliding under the player), and the blocks that were not found (the picture is blurred by
    // the slide, the template cannot be matched) are carried along with the scenery instead of staying where they were.
    void endFrame(int64_t atMs);
    // What to copy for a frame taken now (empty: nothing is followed).
    std::vector<Window> windows(int64_t nowMs)const;
    // The window's brightness, taken at tMs. True when the block was found there.
    bool feed(const Window& window,const Gray& pixels,int64_t tMs);
    struct Placed {
        uint64_t id=0;
        Box box;            // where to draw now
        bool moving=false;
        bool lost=false;    // not found for a while: the box stays where it was last found
        int64_t lostForMs=0;        // 0: found in the latest picture; else how long it has not been found
        bool recentlyMoving=false;  // it was moving a moment ago (a bubble over a running character, not a dialogue box standing still)
        bool pinned=false;          // not found in the latest pictures but carried along with the scene while the camera turns (its box is a guess)
        bool panning=false;         // the camera is turning: several followed blocks slid the same way a moment ago
    };
    // The followed blocks' boxes. A box moves only by a pixel or more, so a still block's overlay is not redrawn.
    // nowMs: the same clock as the frames' times
    std::vector<Placed> placed(int64_t nowMs);
    size_t size()const{return tracks_.size();}
    // Counts for the diagnostics line (since the last call): matches thrown out as lookalikes / as lying on a neighbour, blocks carried along, camera turns seen.
    struct Counters{unsigned lookalike=0,neighbour=0,carried=0,pans=0;};
    Counters takeCounters(){auto c=counters_;counters_={};return c;}
    void reset();

    // Normalised cross-correlation of the template over `win` (exposed for tests): best offset in cells, score.
    // The best match, and the best one somewhere else (more than half a template away): a bubble that looks alike can fit better than the block
    // when the picture is blurred.
    struct Match {int x=0,y=0;double fx=0,fy=0,score=-1;bool ok=false;int x2=0,y2=0;double score2=-2;};
    static Match correlate(const Gray& tmpl,const Gray& win,int step=1);

private:
    struct Hist {int64_t t=0;double x=0,y=0;};
    struct Track {
        uint64_t id=0;
        Gray tmpl;
        std::vector<int16_t> tq;  // template minus its mean (rounded)
        int sumTq=0;
        double tnorm=0;
        double x=0,y=0;           // template's top-left in picture pixels at tPos
        int64_t tPos=0;
        double relX=0,relY=0,boxW=0,boxH=0; // the box = (x+relX, y+relY, boxW, boxH)
        double vx=0,vy=0;
        bool acquire=true;
        int lost=0;
        int64_t lastGoodMs=0,refreshedMs=0,lostSinceMs=0,lastMovingMs=0;
        struct Cand{double x=0,y=0,score=0;};
        Cand cands[2];int nCands=0;int64_t candAt=0;         // matches far from where it must be, waiting for another block to agree
        double lastScore=0;                      // how well the latest match fitted
        int64_t pinStartMs=0;                    // when it began to be carried along (0: not carried)
        int64_t foundAt=0,failedAt=0,pinnedAt=0; // the time of the picture the block was last found / not found in / last carried along
        double frameDx=0,frameDy=0,frameDt=0;    // the latest step it was found to take (px, seconds since it was last found)
        double goodX=0,goodY=0;int64_t goodMs=0; // where and when it was last found (a block carried along is not 'found' there)
        std::deque<Hist> hist;
        double pubX=0,pubY=0;     // published top-left of the box
        bool pubValid=false;
    };
    static bool prepare(Track& track);
    void commitFound(Track& track,double nx,double ny,double score,int64_t atMs);
    // True when `track` placed at (nx,ny) would lie on another block that is being followed well: it has matched the neighbour's bubble.
    bool onAnotherBlock(const Track& track,double nx,double ny,int64_t atMs)const;
    static Match correlateImpl(const Track& track,const Gray& win,int step);
    static bool positionAt(const Track& track,int64_t t,double& x,double& y);
    Track* find(uint64_t id);
    const Track* find(uint64_t id)const;
    int frameW_=0,frameH_=0,factor_=1;
    Counters counters_;
    double stepX_=0,stepY_=0;     // px: how far the scenery slid between the last two pictures (what a block that is not found is moved by)
    double groupVx_=0,groupVy_=0; // px/s: how the scenery slides (median of the blocks that were found), kept while the camera is judged to turn
    int64_t panUntilMs_=0,lastEndMs_=0,panStartMs_=0,panLastMs_=0; // panStartMs_..panLastMs_: when the camera was last seen to slide
    std::vector<Track> tracks_;
};

} // namespace veyra::engine::follow
