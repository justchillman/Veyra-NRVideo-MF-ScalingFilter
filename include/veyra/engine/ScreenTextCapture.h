#pragma once
// Optional on-screen text source for live translation (game subtitles from a
// capture card, PS5 Remote Play, Xbox or PC streaming, or a video). While it is
// on, a region of the presented picture is copied into a small readback buffer a
// few times a second and read by Windows OCR on its own worker thread
// (ScreenText.h holds the reading logic, ported from VI Translator).
// With options.follow, small windows around the blocks found are also copied every frame and the blocks are
// followed from picture to picture (BlockFollow.h) on a second worker thread, so a box keeps up with moving text
// while the OCR is still reading. Like VirtualCamera it is a compatibility boundary that only runs while enabled:
// record() never waits on the GPU, the worker or a lock, at most one read is in
// flight per slot, and a frame is skipped while the previous one is still being
// read. Off, it records nothing.
// Engine thread: record/submitted/discarded. Any thread: start/stop/sessionEnded/status.
// Kept free of Qt-sensitive names: EngineController.h is included after Qt.
#include "veyra/engine/PresentCapture.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace veyra::engine {

struct ScreenTextOptions {
    // The region read, as fractions of the picture's width and height.
    float x=0.08f,y=0.70f,w=0.84f,h=0.27f;
    bool centeredOnly=true;      // subtitles: keep only the centred block of words
    std::wstring language=L"en"; // BCP-47 language of the text on screen
    uint32_t intervalMs=250;     // time between reads
    bool blocks=false;           // also group the words into positioned blocks (Overlay on source)
    uint32_t maxBlocks=12;       // blocks kept per read (the most worth translating first)
    // The widest picture the OCR reads as it is: wider crops (4K, SR output) are averaged down by a whole factor first. 1920 keeps the
    // read cheap; 2560 reads a 1440p picture as it is (small text is 12 px high after the halving a 2560 picture got at 1920: far more misreads).
    uint32_t maxOcrWidth=1920;
    bool follow=false;           // with blocks: between two reads, follow each block as it moves (BlockFollow.h)
    // How long a text must be read alike before it is shown (three times as long when the reading is unsure). 0: two reads that agree are
    // enough, for one picture that is read now and not followed for long (the capture translation).
    uint32_t settleMs=300;
    uint32_t loneLetters=4;    // blocks: a word by itself with fewer letters is left out (a HUD label)
    uint32_t requestBytes=480; // Japanese and Chinese: the longest text of one block, in UTF-8 bytes (a paragraph is not cut where the translator takes it whole)
    bool burst=false; // the looks of one read run at the same time (the capture translation: a second or two, not a stream)
    bool operator==(const ScreenTextOptions&) const=default;
};

// A block of text on screen with its box as fractions of the picture the OCR read
// (not of any window), so the caller can place it for any zoom, rotation or fullscreen.
struct ScreenTextBlock {
    uint64_t id=0;          // stable while the block is followed
    std::wstring text;      // settled text
    float u0=0,v0=0,u1=0,v1=0;
    uint32_t lines=1;
    float lineH=0;          // one line's height as a fraction of the picture's height
    bool hasColor=false;    // the colour of the letters, estimated from the picture (0xRRGGBB in rgb)
    uint32_t rgb=0;
    uint32_t missedReads=0; // consecutive reads that did not find it (0: seen in the latest read)
    int64_t unseenMs=0;     // time since it was last seen (0 while seen)
    // Overlay on source: a block that was moving and is no longer found where it went (the character walked off, the camera turned,
    // the bubble closed): how long it has been missing (ms); -1 when it is found, or was standing still.
    int64_t movingLostMs=-1;
    // Evidence that a block the OCR missed is really gone (not just a read that blinked): the picture where it was read changed a lot,
    // or the follower no longer finds it (ms missing; -1 while it is found).
    bool pictureChanged=false;
    int64_t followLostMs=-1;
    // The camera is turning (blocks slide together under a player standing still): the follower carries the blocks it cannot match along with
    // the scenery, and a block that is not found or whose picture changed is not taken for gone.
    bool panning=false;
    bool recentlyMoving=false; // it moved within the last couple of seconds (found or not): a bubble over a character, not a box standing still
    std::vector<std::wstring> passed; // see TrackedBlock
    uint64_t passedCount=0;
    uint32_t swaps=0;       // see TrackedBlock
    bool replaced=false;    // another text is read where it was: it has left the screen (the new one is not settled yet)
    bool followed=false;    // the box is where the block was found in the latest pictures, not where the last read put it
};

struct ScreenTextStatus {
    bool active=false;    // enabled
    bool ready=false;     // the OCR engine for the language is loaded
    bool failed=false;    // see error
    std::wstring text;    // the settled line on screen now; empty: none
    std::vector<std::wstring> passed; // lines that were there too short to settle, before `text` (LineTracker)
    uint64_t passedCount=0;
    uint64_t sequence=0;  // changes whenever text does
    uint64_t reads=0;     // OCR reads since enabled
    double readMs=0;      // duration of the last read (all passes)
    std::wstring language;// the recognizer's language tag
    std::wstring error;   // Chinese source text, translated by the UI catalog
    // The last read, for the settings preview (shown, never logged): the line it found
    // after cleanup (before it settles; empty: none) and how many words the OCR returned.
    std::wstring reading;
    uint32_t words=0;
    // options.blocks only: the settled text blocks and where they are, with `reads` telling
    // which OCR read they come from.
    std::vector<ScreenTextBlock> blocks;
};
// Diagnostics: with the environment variable VEYRA_SCREEN_TEXT_DEBUG set, every read's
// words and a few images of the read area go to logs/screen-text (opt-in only; the
// normal log carries counts and timing, never the text).

// Windows can read this language on screen (its OCR language is installed). Asks Windows every time.
bool screenTextLanguageInstalled(const std::wstring& tag);

class ScreenTextCapture final : public PresentCapture {
public:
    ScreenTextCapture();
    ~ScreenTextCapture() override;
    ScreenTextCapture(const ScreenTextCapture&)=delete;
    ScreenTextCapture& operator=(const ScreenTextCapture&)=delete;
    // Enables reading, or applies new options when already enabled.
    void start(const ScreenTextOptions& options);
    void stop();
    // The picture changed source: the shown line and any read in flight are dropped.
    void sessionEnded();
    ScreenTextStatus status() const;
    bool record(ID3D12GraphicsCommandList* list,const Frame& frame) override;
    void submitted(ID3D12Fence* fence,uint64_t value) override;
    void discarded() override;
private:
    bool recordRead(ID3D12GraphicsCommandList* list,const Frame& frame);
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace veyra::engine
