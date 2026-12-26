#pragma once
// On-screen subtitle reading for live translation: how a crop of the picture is
// prepared for OCR, how the readings are cleaned up, and when a line counts as
// settled or gone. Portable C++ (no Windows, no D3D12): the OCR engine itself is
// passed in, so the logic is testable without one.
//
// Ported from VI Translator (https://github.com/vi-translator/vi-translator-desktop,
// src-tauri/src/ocr.rs and the area loop in src-tauri/src/main.rs, v1.2.3), MIT License,
// Copyright (c) 2026 Fouad Almalki. See THIRD_PARTY_NOTICES.md. The GTA VI specific
// parts (speaker names, button icons, highlight colours, game screens) are left out.
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace veyra::engine::screentext {

// RGBA8 crop of the picture (display-referred, 8 bits per channel).
struct Crop {
    uint32_t w=0,h=0;
    std::vector<uint8_t> rgba;
};

struct Rect { uint32_t x=0,y=0,w=0,h=0; };

// A word in crop pixels, with the OCR's line number (0 = first line).
struct Word {
    std::wstring text;
    Rect rect;
    uint32_t line=0;
};

// A word as an OCR engine reports it, in the prepared image's pixels.
struct RawWord {
    uint32_t line=0;
    std::wstring text;
    double x=0,y=0,w=0,h=0;
};

// How pixels become the black-on-white picture the OCR reads.
enum class Prep {
    Brightest,     // brightest channel: white and coloured letters both stay bright (outlined subtitles)
    WhiteOrColour, // only near-white or strongly coloured pixels: drops scenery behind see-through boxes
    White,         // only near-white pixels without a colour: white subtitles over a colourful, moving picture
    Outlined,      // only bright pixels inside a dark outline: letters over a bright floor or sky
};

struct Prepared {
    std::vector<uint8_t> bgra; // dark text on white, BGRA8
    uint32_t w=0,h=0;
    double back=1;             // prepared pixels -> crop pixels
};

// Reads a prepared BGRA8 picture; may throw (the caller treats that as nothing read).
using Engine=std::function<std::vector<RawWord>(const uint8_t* bgra,uint32_t w,uint32_t h)>;

struct Reading {
    std::vector<Word> words;
    bool sure=true; // the passes agree; unsure readings wait longer before they are shown
};

Prepared preprocess(const Crop& crop,Prep mode,uint32_t maxDim);
std::vector<Word> recognizeWith(const Crop& crop,Prep mode,const Engine& engine,uint32_t maxDim,bool strokedZeros=false); // strokedZeros: "\u00D8" is a 0 (English text)
// Several readings of one crop put together word by word: the first one leads; a word the others read alike, but differently from it, is
// replaced; words only the others found are added.
struct Merged {
    std::vector<Word> words;
    double agreement=1;     // share of the letters that at least two readings have alike
    bool unsupported=false; // some word was read that way only once
};
Merged mergeReadings(const std::vector<std::vector<Word>>& readings,bool english=true,size_t lead=SIZE_MAX); // lead: the reading to start from, when known
void fixBarlessT(const Crop& crop,std::vector<Word>& words); // letters read as t that have no bar in the picture are l
// Reads the crop twice (Brightest, then again at three quarters of the size, or WhiteOrColour when the text is small), a third time when the
// two disagree on a word, and puts the readings together (mergeReadings).
// english: the heuristics that only hold for English text (plain ASCII letters,
// lost apostrophes) apply.
// together: the looks run at the same time on threads of their own (the engine must allow that): sooner done, more of the CPU at once.
Reading recognize(const Crop& crop,const Engine& engine,uint32_t maxDim,bool english=true,bool together=false);

// Subtitles are centred: words in a block off to the side (a menu entry, a HUD
// panel) are dropped; nothing is left when even the centred block is off-centre.
// cropX: where the crop starts in the frame; frameW: the frame's width (crop pixels' scale).
std::vector<Word> centeredWords(const std::vector<Word>& words,double cropX,double frameW);
// Words joined into one line, OCR noise dropped (empty when it is mostly not letters).
std::wstring clean(const std::vector<Word>& words,bool english=true);
// Apostrophes the OCR drops in subtitle fonts ("dont" -> "don't", "were going" -> "we're going").
std::wstring fixContractions(const std::wstring& text);
// False when the words could not be English (another script misread as Latin letters, icons, a map).
bool looksLikeWords(const std::wstring& text);
// Same line, allowing for OCR differences (edit distance, case-insensitive, > 85% alike).
bool similar(const std::wstring& a,const std::wstring& b);
bool similarAtLeast(const std::wstring& a,const std::wstring& b,double threshold);
int textScore(const std::wstring& text);
bool agree(const std::wstring& a,const std::wstring& b);
std::pair<int,int> quality(const std::vector<Word>& words,bool english=true); // (good, bad) characters
std::vector<Word> dropJunk(std::vector<Word> words);
// Veyra addition: with three or more words, a "word" more than twice the median height
// is scenery read as a letter (a lamp, a sign); it would pull the line off-centre.
std::vector<Word> dropTallWords(std::vector<Word> words);
bool wordsOutOfOrder(const std::vector<Word>& words);
std::vector<bool> outlinedLetters(const Crop& crop);

// When a reading is a new line to show, and when the shown line is gone.
// A line is shown once it has been read alike for stableMs (three times as long
// when the reading is unsure: text still fading in); it is cleared once no text
// was read for clearAfterMs (not just one blink of the OCR).
class LineTracker {
public:
    int64_t stableMs=300,clearAfterMs=800;
    // One reading of the area at nowMs (empty text: nothing read). True when shown() changed.
    bool feed(const std::wstring& text,bool sure,int64_t nowMs);
    const std::wstring& shown()const{return current_;}
    // Lines that were there for one good read only, too short to settle, before shown(); the oldest first, and how many there were so far.
    const std::vector<std::wstring>& passed()const{return passed_;}
    uint64_t passedCount()const{return passedCount_;}
    void reset();
private:
    std::wstring candidate_,current_;
    int64_t candidateSince_=-1,lastSeen_=-1;
    int alike_=0;
    bool good_=false;
    std::vector<std::wstring> passed_;
    uint64_t passedCount_=0;
    bool pass(const std::wstring& next);
};

// ---- Text blocks (Live translation "Overlay on source") ----
// Where a crop sits in the frame the OCR read from: frame px = crop offset + crop px * scale.
struct FrameMap {
    double cropX=0,cropY=0; // the crop's top-left corner, in frame pixels
    double scale=1;         // frame pixels per crop pixel (the integer averaging factor)
    double frameW=0,frameH=0;
};
// A block of text on screen (one or more lines that belong together) with its box as
// fractions of the frame the OCR read: independent of the window, zoom and fullscreen.
struct Block {
    std::wstring text;
    float u0=0,v0=0,u1=0,v1=0;
    uint32_t lines=1;
    uint32_t words=0;
    float lineH=0; // height of one line of text, as a fraction of the frame's height (median word height)
    bool hasColor=false; // the colour of the letters, estimated from the picture (the OCR does not report one)
    uint32_t rgb=0;      // 0xRRGGBB
};
// The colour of the letters inside a box of the crop (crop pixels, x1/y1 exclusive): the pixels of the box are split into two groups by brightness
// (Otsu); the letters are the smaller group (a box is mostly background) and the colour is the mean of its purest pixels (not the blended
// edges). False when the two groups are not clearly apart (no contrast, a photo) or the box is too small.
bool estimateTextColor(const Crop& crop,int x0,int y0,int x1,int y1,uint32_t& rgb,bool* lighter=nullptr); // lighter: than their background
// The strokes of a text as they were in the picture when it was read. Whether the text is still there is asked of those pixels alone: they are
// still as bright as the letters, and the ones right beside them are not. What moves behind the letters (water, leaves, a character) does not
// count, whereas the brightness of the whole box changes with it.
struct Glyphs {
    int x=0,y=0,w=0,h=0; // the box, in crop pixels
    int level=0;         // brightness between the background and the letters
    bool lighter=true;   // letters lighter than their background
    std::vector<uint8_t> ink;
    size_t learned=0;    // pixels of ink when it was learned
    bool learn(const Crop& crop,int left,int top,int right,int bottom);
    // The same strokes with the box's corner at (left,top). refine: pixels that are lit no more are taken out of the strokes (scenery that
    // was as bright as the letters when the text was read).
    bool present(const Crop& crop,int left,int top,bool refine);
    // Some letters are no longer there, although others may be: another text that shares words with this one ("Din's power has been infused..."
    // / "Nayru's power has been infused..."), or one other digit. cell: about the height of a letter. Only once the strokes were seen again
    // after they were learned (what moved since then is not one of them any more).
    bool changed(const Crop& crop,int left,int top,int cell)const;
    int seen=0; // how many later reads found the strokes in place
private:
    bool inked(const Crop& crop,int px,int py)const;
};
// Relative brightness 0..255 of 0xRRGGBB (Rec. 709 weights on the encoded values).
int colorBrightness(uint32_t rgb);
int colorDistance(uint32_t a,uint32_t b); // largest difference of one channel
// Words -> blocks. Lines are the OCR's lines (split where a wide gap separates two columns);
// lines stacked closely, of alike height and overlapping horizontally, form one block; lines set further apart do when the sentence goes on
// from one to the next. A list mark (">", a bullet) starts a new block.
// Blocks with no real text (numbers, scores, noise, scripts misread as Latin) are dropped.
// At most maxBlocks are returned, the ones most worth translating (big, near the centre) first.
std::vector<Block> groupBlocks(const std::vector<Word>& words,const FrameMap& map,bool english=true,size_t maxBlocks=12,
                               size_t loneLetters=6, // a word by itself with fewer letters is a HUD label, not translated
                               size_t requestBytes=480); // Japanese and Chinese (three bytes a character): the longest text of one block
// Japanese and Chinese (a reading with such characters, english false) have rules of their own in mergeReadings and groupBlocks: the OCR
// reports every character as a word, there are no spaces, and furigana stand above the lines.
// The text of a caption (a live translation that is not drawn over its source): the same blocks, put together in reading order. Sentences
// when there are any (no button labels, no names beside them), as many of the most important ones as one request takes.
// centredOnly: subtitles: the centred block of words, or a dialogue box that goes across the middle.
std::wstring captionText(const std::vector<Word>& words,const FrameMap& map,bool english,bool centredOnly,size_t requestBytes=480);
// Larger and nearer the middle of the picture first.
double blockPriority(const Block& block);
float blockIou(const Block& a,const Block& b);
// A read that caught only part of a line ("This way for all you" of "This way for all your smithing needs!"): clearly shorter than
// the whole, and its words are words of the whole. Its box is that of the part, not of the text, so it must not move or resize the block.
bool partialOf(const std::wstring& part,const std::wstring& whole);
// A block of the read that is one piece of a followed block: partialOf by its text, or lying inside the followed block's box with a word
// of it (the OCR splits a long line in two and misreads half of one: "sr-ithng needs:" for "smithing needs!").
bool fragmentOf(const Block& part,const std::wstring& wholeText,float u0,float v0,float u1,float v1);

// One block followed over time: it is shown once its text was read alike for stableMs
// (three times as long when unsure), may move without being read anew, and is kept for
// retainMs after it was last seen (the caller decides when to hide it: see missedReads).
struct TrackedBlock {
    uint64_t id=0;
    std::wstring text; // the settled text
    float u0=0,v0=0,u1=0,v1=0;
    uint32_t lines=1;
    float lineH=0;
    bool hasColor=false;
    uint32_t rgb=0;
    std::vector<std::wstring> passed; // texts that were here for one good read only, before the settled one: too short to settle, the oldest first
    uint64_t passedCount=0;           // how many there were so far (each is reported until the next one settles)
    bool replaced=false; // another text is where it was (it is not settled yet): this one has left, although something is still read there
    uint32_t missedReads=0; // consecutive reads without it; 0: seen in the latest read
    int64_t lastSeenMs=0;
    bool readNow=false; // the latest read has this text (not only a part of it, something else at its place, or nothing)
    uint32_t swaps=0;   // counts the times another text with much the same words took this one's place (the next item of a list, not the next line of a dialogue)
    bool resized=false; // the latest read changed the box (its size, or a jump), not only confirmed it
};
// The read box of a block is about as large as the followed one: it can say where the block is. A read that ran into the scenery or into
// the text beside it (or lost an end of the line) cannot.
bool sameExtent(const Block& read,const TrackedBlock& block);
class BlockTracker {
public:
    int64_t stableMs=300,retainMs=6000,dropUnsettledMs=800;
    size_t maxBlocks=16;
    // Set by the owner: true for a word of the language on screen (letters only). Of two readings of one word the one that is a word is taken
    // sooner ("Conversation" for "Cpnversatiori"), and never the other way round.
    std::function<bool(const std::wstring&)> isWord;
    // One reading at nowMs (an empty list: nothing read). True when a block appeared, left or changed its text.
    // stillThere: asked about a settled block this reading did not find; true when the picture where it is still looks
    // as it did when the block was last read (the OCR missed it: it is counted as seen, nothing is read again).
    // lettersThere: true only when the very strokes of the block's letters are still in the picture (Glyphs): what is read there as another
    // text is then a misread. (stillThere may be true for an empty dialogue box.)
    // lettersChanged: true when some of its letters have left the picture (Glyphs::changed): a read that is much like the text, but not the
    // same, is then another text and not a misread.
    using StillThere=std::function<bool(const TrackedBlock&)>;
    bool feed(const std::vector<Block>& blocks,bool sure,int64_t nowMs,const StillThere& stillThere={},const StillThere& lettersThere={},const StillThere& lettersChanged={});
    // Settled blocks only, in the order they appeared.
    std::vector<TrackedBlock> shown()const;
    // Where a followed block is now (it moved since it was read): the next read is matched against this box.
    void relocate(uint64_t id,float u0,float v0,float u1,float v1);
    void reset();
private:
    struct Entry {
        TrackedBlock block;
        std::wstring candidate;
        std::vector<float> lineHs; // the line heights of the latest reads: the block's line height is their median
        int64_t candidateSince=-1;
        bool good=false; // the candidate was read by looks that agree
        std::vector<std::pair<std::wstring,int64_t>> passed; // (with the time) candidates that were replaced by another text before they settled
        int alike=0; // reads in a row that said nearly the same as the candidate
        int other=0; // reads in a row that found another text here than the settled one
        bool settled=false;
        struct Extent{float u0=0,v0=0,u1=0,v1=0;};
        Extent whole; // the box of the candidate, from a read that has all of it
        std::vector<Extent> extents; // the boxes of the latest reads of this text, the newest last: the block's box is the one most of them have
        std::vector<std::pair<std::wstring,int>> tally; // how often this text was read which way: the reading most of them have is the text
        int corrected=0;    // how often a more frequent reading took the place of the text
        std::wstring piece; // the latest read, when it was only a part of the text...
        int pieces=0;       // ...and how many reads in a row said just that
        std::wstring fresh; // the latest read, when it seems to be another text with much the same words...
        int freshReads=0;   // ...how many reads in a row said so alike...
        int suspected=0;    // ...and how many in a row at all
        int glued=0;        // reads in a row that ran this block and the one beside it together
        uint64_t order=0;
    };
    int novelWords(const std::wstring& text,const std::wstring& before)const;
    static void takeExtent(Entry& entry,const Block& read);
    bool takeReading(Entry& entry,const std::wstring& text)const;
    int strangeIn(const std::wstring& text)const; // letters in what is no word of the dictionary (0 without one)
    std::vector<Entry> entries_;
    uint64_t nextId_=1,orderCounter_=0;
};

} // namespace veyra::engine::screentext
