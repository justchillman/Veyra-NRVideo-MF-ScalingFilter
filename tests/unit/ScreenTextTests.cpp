// On-screen subtitle reading (ScreenText.h): the cases VI Translator's own tests cover
// (ocr.rs), plus the pass selection and line timing with a scripted OCR engine.
#include "veyra/engine/ScreenText.h"

#include <algorithm>
#include <clocale>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

using namespace veyra::engine::screentext;

namespace {
int failures = 0;
void check(bool passed, const char* name) {
    std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
    if (!passed) ++failures;
}
Word w(const wchar_t* text, uint32_t x, uint32_t y, uint32_t width, uint32_t line = 0) {
    return {text, {x, y, width, 24}, line};
}
std::wstring texts(const std::vector<Word>& words) {
    std::wstring out;
    for (const auto& word : words) { if (!out.empty()) out += L' '; out += word.text; }
    return out;
}

void contractions() {
    check(fixContractions(L"Cmon mister, were giving you everything you want.") ==
          L"C'mon mister, we're giving you everything you want.", "lost apostrophes put back");
    check(fixContractions(L"They were giving it away.") == L"They were giving it away.", "a real 'were' stays");
    check(fixContractions(L"Dont even think about it. Im serious, youre dead.") ==
          L"Don't even think about it. I'm serious, you're dead.", "several contractions in one line");
    check(fixContractions(L"Were going in!") == L"We're going in!", "line start without subject");
    check(fixContractions(L"Go there and you wilt fall.") == L"Go there and you will fall.", "a curled l read as t in 'will'");
    check(fixContractions(L"The flowers wilt quickly.") == L"The flowers wilt quickly.", "flowers may wilt");
    check(fixContractions(L"Go to the guard.") == L"Go to the guard.", "plain line untouched");
}

void words() {
    check(!looksLikeWords(L"bjlwg"), "Arabic menu misread as Latin is not words");
    check(!looksLikeWords(L"ulnJiJl hjluJ9"), "capitals inside lowercase are not words");
    check(looksLikeWords(L"Go to the guard."), "a sentence is words");
    check(looksLikeWords(L"Hmm."), "vowel-less interjection");
    check(looksLikeWords(L"LSPD"), "acronym");
    check(looksLikeWords(L"Strengths"), "long consonant run of a real word");
    check(looksLikeWords(L"$500"), "no words at all is left as it is");
    check(clean({w(L"my.leg", 0, 0, 60), w(L"hurts", 70, 0, 50)}) == L"my leg hurts", "glued words split at the dot");
    check(clean({w(L"e.g.", 0, 0, 40), w(L"this", 50, 0, 40)}) == L"e.g. this", "abbreviation kept");
    check(clean({w(L"|", 0, 0, 4), w(L"~", 10, 0, 4)}).empty(), "noise is dropped");
    check(clean({w(L"你好", 0, 0, 40)}, false) == L"你好", "non-English text kept with two letters");
}

void similarity() {
    check(similar(L"Go to the guard.", L"Go to the guard"), "missing full stop is the same line");
    check(similar(L"GO TO THE GUARD.", L"go to the guard."), "case-insensitive");
    check(!similar(L"Go to the guard.", L"Get in the car."), "different lines");
    check(!similar(L"", L"x"), "empty is never similar");
    check(agree(L"Do not move. Idiot.", L"Do not move."), "a missed grey line still agrees");
    check(agree(L"", L""), "nothing read by both agrees");
    check(!agree(L"", L"to aim uold"), "one read nothing");
}

void centred() {
    // A 1920 frame, the area from x 192: the subtitle in the middle, a stats panel at the right.
    const std::vector<Word> panel{w(L"STRENGTH", 1291, 10, 110), w(L"Joey:", 490, 95, 58), w(L"to", 900, 95, 20),
                                  w(L"the", 925, 95, 36), w(L"action", 966, 95, 80), w(L"RATING", 1291, 70, 76)};
    check(texts(centeredWords(panel, 192, 1920)) == L"Joey: to the action", "side panel left out of the subtitle");
    const std::vector<Word> both{w(L"ADE", 3, 41, 45), w(L"STAGE", 57, 41, 74), w(L"2", 140, 41, 14),
                                 w(L"STRENGTH", 1292, 28, 90), w(L"RATING", 1292, 93, 64), w(L"350", 1481, 93, 33)};
    check(centeredWords(both, 192, 1920).empty(), "panels on both sides are not a subtitle");
    const std::vector<Word> line{w(L"Come", 700, 10, 60), w(L"on,", 768, 10, 40), w(L"let's", 816, 10, 60), w(L"go.", 884, 10, 40)};
    check(centeredWords(line, 192, 1920).size() == 4, "a centred line is kept whole");
    check(centeredWords({w(L"Browse", 1400, 10, 90)}, 192, 1920).empty(), "text only at the side is not a subtitle");
    // Veyra: a long line with its last words missed (or a game that does not centre exactly)
    // is still the subtitle; a short line that stays on one side is not.
    std::vector<Word> partial;
    for (uint32_t i = 0; i < 9; ++i) partial.push_back(w(L"word", 500 + i * 90, 10, 80));
    check(centeredWords(partial, 192, 1920).size() == 9, "a line across the middle, a little off-centre, is kept whole");
    const std::vector<Word> left{w(L"Objective:", 40, 10, 120), w(L"reach", 170, 10, 70), w(L"the", 250, 10, 40),
                                 w(L"boat", 300, 10, 60)};
    check(centeredWords(left, 192, 1920).empty(), "a line on the left side is not a subtitle");
}

void quality_and_order() {
    const auto [good, bad] = quality({w(L"Hello,", 0, 0, 50), w(L"wOrld", 60, 0, 50)});
    check(good == 5 && bad == 5, "good and bad characters counted");
    check(wordsOutOfOrder({w(L"to", 200, 0, 20), w(L"aim", 230, 0, 30), w(L"uold", 10, 0, 40)}), "right-to-left reading detected");
    check(!wordsOutOfOrder({w(L"Hold", 10, 0, 40), w(L"to", 60, 0, 20)}), "left-to-right reading");
    check(dropJunk({w(L"\"c'", 0, 0, 10), w(L"Go", 20, 0, 20)}).size() == 1, "quote fragments dropped");
    std::vector<Word> blob{w(L"Don't", 455, 172, 116), w(L"move.", 590, 172, 111), w(L"now.", 720, 172, 71), w(L"a", 1179, 80, 172)};
    blob[3].rect.h = 154; // a lamp read as a letter, 2.5 times the text's height
    for (int i = 0; i < 3; ++i) blob[size_t(i)].rect.h = 61;
    check(texts(dropTallWords(blob)) == L"Don't move. now.", "scenery taller than the text dropped");
    check(dropTallWords({w(L"Go", 0, 0, 20), w(L"A", 30, 0, 300)}).size() == 2, "two words are left as they are");
}

// A dark picture with a white outlined bar: the OCR stand-in reports what each pass is shown.
Crop picture() {
    Crop c;
    c.w = 200; c.h = 80;
    c.rgba.assign(size_t(c.w) * c.h * 4, 0);
    for (uint32_t y = 0; y < c.h; ++y)
        for (uint32_t x = 0; x < c.w; ++x) {
            uint8_t v = 40;
            if (y >= 30 && y < 50 && x >= 40 && x < 160) v = 240;
            uint8_t* p = &c.rgba[(size_t(y) * c.w + x) * 4];
            p[0] = p[1] = p[2] = v; p[3] = 255;
        }
    return c;
}

void passes() {
    const auto crop = picture();
    const auto prepared = preprocess(crop, Prep::Brightest, 2600);
    check(prepared.w == crop.w && prepared.h == crop.h && prepared.back == 1.0, "no scaling for an 80-row crop");
    check(prepared.bgra[(size_t(40) * prepared.w + 100) * 4] == 15 && prepared.bgra[0] == 215, "bright text becomes dark on light");
    const auto small = preprocess(crop, Prep::Brightest, 100);
    check(small.w <= 100 && small.h <= 100 && small.back == 2.0, "large crops halved to the engine's limit");
    Crop tiny = crop; tiny.h = 40; tiny.rgba.resize(size_t(tiny.w) * tiny.h * 4);
    check(preprocess(tiny, Prep::Brightest, 2600).h == 80, "short crops upscaled twice");

    int calls = 0;
    // Both passes agree: two calls, sure.
    Engine same = [&](const uint8_t*, uint32_t, uint32_t) {
        ++calls;
        return std::vector<RawWord>{{0, L"Get", 40, 30, 30, 20}, {0, L"in.", 80, 30, 30, 20}};
    };
    auto reading = recognize(crop, same, 2600);
    check(calls == 2 && reading.sure && texts(reading.words) == L"Get in.", "agreeing passes read once each and are sure");
    // The passes disagree: the outlined pass runs and the reading is unsure.
    calls = 0;
    Engine differ = [&](const uint8_t*, uint32_t, uint32_t) {
        ++calls;
        if (calls == 1) return std::vector<RawWord>{{0, L"Get", 40, 30, 30, 20}, {0, L"in.", 80, 30, 30, 20}};
        if (calls == 2) return std::vector<RawWord>{{0, L"6et", 40, 30, 30, 20}};
        return std::vector<RawWord>{};
    };
    reading = recognize(crop, differ, 2600);
    check(calls == 3 && !reading.sure && texts(reading.words) == L"Get in.", "disagreeing passes take a third look");
}

void tracker() {
    LineTracker t;
    check(!t.feed(L"Get in the car.", true, 0), "first sight is not shown yet");
    check(!t.feed(L"Get in the car", true, 250), "still settling");
    check(t.feed(L"Get in the car.", true, 500) && t.shown() == L"Get in the car.", "settled line shown");
    check(!t.feed(L"Get in the car.", true, 750), "same line, no change");
    check(!t.feed(L"", true, 1000) && t.shown() == L"Get in the car.", "one empty read is a blink");
    check(t.feed(L"", true, 1600) && t.shown().empty(), "gone after the clear delay");
    check(!t.feed(L"Hold on.", false, 2000) && !t.feed(L"Hold on.", false, 2400), "unsure reading waits longer");
    check(t.feed(L"Hold on.", false, 2950) && t.shown() == L"Hold on.", "unsure reading shown after three times the wait");
    check(!t.feed(L"Watch out!", true, 3200) && t.shown() == L"Hold on.", "new line keeps the old one until it settles");
    check(t.feed(L"Watch out!", true, 3500) && t.shown() == L"Watch out!", "new line replaces the old one");
    t.feed(L"", true, 4000); t.feed(L"", true, 5000);
    t.feed(L"it is over. Let us go home, my fr\u00EEend", true, 6000);
    t.feed(L"It is over. Let us go home, my friend.", true, 6250);
    check(t.feed(L"It is over. Let us go home, my friend.", true, 6500) && t.shown() == L"It is over. Let us go home, my friend.", "a line that fades in: the cleanest read of it is shown");
    t.reset();
    check(t.shown().empty(), "reset clears");
}
Word wh(const wchar_t* text, uint32_t x, uint32_t y, uint32_t width, uint32_t line, uint32_t h) {
    return {text, {x, y, width, h}, line};
}
bool near(double a, double b, double eps = 1e-4) { return a - b < eps && b - a < eps; }

void blocks() {
    const FrameMap full{0, 0, 1, 1920, 1080};
    // two centred lines of one subtitle are one block
    auto subtitle = groupBlocks({w(L"Get in the", 800, 900, 200, 0), w(L"car now.", 840, 930, 120, 1)}, full);
    check(subtitle.size() == 1 && subtitle[0].lines == 2 && subtitle[0].text == L"Get in the car now.", "two stacked lines form one block");
    check(subtitle.size() == 1 && near(subtitle[0].u0, 800.0 / 1920) && near(subtitle[0].u1, 1000.0 / 1920) &&
          near(subtitle[0].v0, 900.0 / 1080) && near(subtitle[0].v1, 954.0 / 1080), "block box as fractions of the frame");
    // a menu entry far away is a block of its own
    auto two = groupBlocks({w(L"Go to the guard.", 700, 100, 300, 0), w(L"Press the button now.", 700, 700, 340, 1)}, full);
    check(two.size() == 2, "blocks far apart stay apart");
    // two columns the OCR put on one line
    auto columns = groupBlocks({w(L"Left panel text", 100, 300, 200, 0), w(L"right panel words", 1200, 300, 220, 0)}, full);
    check(columns.size() == 2, "a wide gap inside one OCR line splits the columns");
    // HUD numbers, scores and lone short labels are not translated
    check(groupBlocks({w(L"1250", 10, 10, 60, 0), w(L"HP", 10, 40, 30, 1)}, full).empty(), "numbers and tiny labels dropped");
    check(groupBlocks({w(L"MENU", 10, 10, 60, 0)}, full).empty(), "lone short word dropped");
    check(groupBlocks({w(L"Continue", 10, 10, 120, 0)}, full).size() == 1, "a longer single word is kept");
    // very different line heights are not one paragraph
    auto sizes = groupBlocks({wh(L"CHAPTER ONE TITLE", 100, 100, 600, 0, 80), w(L"small print follows here", 120, 185, 300, 1)}, full);
    check(sizes.size() == 2, "a headline and small print are two blocks");
    // mapping: crop offset and averaging scale
    const FrameMap sub{400, 540, 2, 1920, 1080};
    auto mapped = groupBlocks({w(L"Behind the door", 100, 50, 200, 0)}, sub);
    check(mapped.size() == 1 && near(mapped[0].u0, (400.0 + 200) / 1920) && near(mapped[0].u1, (400.0 + 600) / 1920) &&
          near(mapped[0].v0, (540.0 + 100) / 1080) && near(mapped[0].v1, (540.0 + 148) / 1080), "crop offset and scale map to the frame");
    // a tall misread word does not split a paragraph: the two lines stay one block
    auto tall = groupBlocks({::w(L"I look", 200, 800, 100, 0), ::w(L"after the", 310, 800, 140, 0), ::w(L"flowers all", 460, 800, 150, 0), ::w(L"around town,", 620, 800, 160, 0), wh(L"lamp", 790, 770, 60, 0, 100),
                             ::w(L"not just these beauties. Even Sir Gaul isn't shy.", 200, 840, 720, 1)}, full);
    check(tall.size() == 1 && tall[0].lines == 2, "one tall misread word does not split a paragraph in two");
    // a name tag above a dialogue box is its own block, not the first line of the dialogue
    auto tagged = groupBlocks({::w(L"Accessory", 270, 832, 120, 0), ::w(L"Lover", 400, 832, 80, 0),
                               ::w(L"Who made this tableware? It's all so enchanting,", 290, 905, 760, 1),
                               ::w(L"I may have to buy the whole set.", 290, 948, 560, 2)}, full);
    check(tagged.size() == 2, "a name tag and the dialogue under it are two blocks");
    // a menu: short labels one under the other are separate blocks, not one paragraph
    auto menu = groupBlocks({::w(L"Attack", 400, 100, 90, 0), ::w(L"Crit Rate", 380, 150, 140, 1), ::w(L"Wyvernfell", 380, 200, 150, 2),
                             ::w(L"Ab. Stat.", 390, 250, 120, 3), ::w(L"Defense", 395, 300, 110, 4)}, full);
    check(menu.size() >= 3 && menu[0].lines == 1, "a list of short labels is not one paragraph");
    auto paragraph = groupBlocks({::w(L"I look after the flowers all around town", 200, 800, 700, 0), ::w(L"beauties.", 200, 850, 150, 1)}, full);
    check(paragraph.size() == 1 && paragraph[0].lines == 2, "a paragraph with a short last line stays one block");
    // limit and priority: big and central first
    std::vector<Word> many;
    for (uint32_t i = 0; i < 8; ++i) many.push_back(w(L"Some text here", 100, 100 + i * 120, i == 3 ? 900 : 150, i));
    auto limited = groupBlocks(many, full, true, 3);
    check(limited.size() == 3 && limited[0].u1 > 0.4f, "limited to the blocks most worth translating");
    check(groupBlocks({}, full).empty() && groupBlocks({w(L"Some text here", 0, 0, 100, 0)}, FrameMap{}).empty(), "no frame, no blocks");
}

Block blk(const wchar_t* text, float u0, float v0, float u1, float v1) {
    Block b; b.text = text; b.u0 = u0; b.v0 = v0; b.u1 = u1; b.v1 = v1; return b;
}

// Two bubbles that say the same thing (two characters, one "Hello!") are told apart by where each is being followed.
// A read that caught only part of a line must not shrink or move the block, and one read with a line height a pixel or two off
// must not change the font size (seen in a real test: the translated box went from 0.17 to 0.06 wide and back, the font pulsed).
// The colour of the letters, estimated from the picture: the smaller of two brightness groups, the mean of its purest pixels.
Crop paint(int w, int h, uint32_t back, uint32_t letters, int blend = 0) {
    Crop c; c.w = uint32_t(w); c.h = uint32_t(h); c.rgba.resize(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        // letter strokes: 2 px wide vertical bars every 6 px over the middle rows (about a third of the box)
        const bool ink = y >= h / 4 && y < 3 * h / 4 && (x % 6) < 2;
        // `blend` > 0: the first pixel of every bar is only half letter (an antialiased edge)
        const bool edge = ink && (x % 6) == 0 && blend > 0;
        uint32_t px = ink ? letters : back;
        uint8_t* o = &c.rgba[(size_t(y) * size_t(w) + size_t(x)) * 4];
        for (int ch = 0; ch < 3; ++ch) {
            const int a = int((letters >> (16 - 8 * ch)) & 255), b = int((back >> (16 - 8 * ch)) & 255), v = int((px >> (16 - 8 * ch)) & 255);
            o[ch] = uint8_t(edge ? (a + b) / 2 : v);
        }
        o[3] = 255;
    }
    return c;
}
void textColors() {
    uint32_t rgb = 0;
    auto white = paint(120, 24, 0x202428, 0xF2F2F0);
    check(estimateTextColor(white, 0, 0, 120, 24, rgb) && colorDistance(rgb, 0xF2F2F0) <= 6 && colorBrightness(rgb) > 200, "white letters on a dark box are white");
    auto dark = paint(120, 24, 0xE8DCC8, 0x2D2417);
    check(estimateTextColor(dark, 0, 0, 120, 24, rgb) && colorDistance(rgb, 0x2D2417) <= 6 && colorBrightness(rgb) < 80, "dark brown letters on paper are dark brown");
    auto yellow = paint(120, 24, 0x101010, 0xFFD030);
    check(estimateTextColor(yellow, 0, 0, 120, 24, rgb) && colorDistance(rgb, 0xFFD030) <= 6, "a yellow caption keeps its colour");
    auto soft = paint(120, 24, 0x202428, 0xF2F2F0, 1);
    check(estimateTextColor(soft, 0, 0, 120, 24, rgb) && colorDistance(rgb, 0xF2F2F0) <= 12, "blended edge pixels do not wash the colour out");
    auto flat = paint(120, 24, 0x808080, 0x888888);
    check(!estimateTextColor(flat, 0, 0, 120, 24, rgb), "no contrast: no colour is claimed");
    check(!estimateTextColor(white, 0, 0, 4, 3, rgb), "a box too small to tell is not guessed");
    check(estimateTextColor(white, -50, -50, 400, 400, rgb) && colorBrightness(rgb) > 200, "a box partly outside the picture is cut to it");
    check(colorBrightness(0xFFFFFF) == 255 && colorBrightness(0x000000) == 0 && colorBrightness(0x00FF00) > colorBrightness(0xFF0000) && colorBrightness(0xFF0000) > colorBrightness(0x0000FF), "brightness weights green most, blue least");
    // the tracker keeps a settled colour through small differences between reads, and takes a clearly different one
    BlockTracker t;
    Block b = blk(L"Welcome to the shop!", .2f, .2f, .5f, .25f);
    b.hasColor = true; b.rgb = 0xF0F0F0;
    t.feed({b}, true, 0); t.feed({b}, true, 600);
    b.rgb = 0xE4E6E4; t.feed({b}, true, 1200);
    check(t.shown().size() == 1 && t.shown()[0].hasColor && t.shown()[0].rgb == 0xF0F0F0, "a slightly different colour in the next read does not change it");
    b.rgb = 0x303030; t.feed({b}, true, 1800);
    check(t.shown()[0].rgb == 0x303030, "a clearly different colour does");
    b.hasColor = false; t.feed({b}, true, 2400);
    check(t.shown()[0].hasColor && t.shown()[0].rgb == 0x303030, "a read that could not tell the colour keeps the last one");
}

void partialReads() {
    check(partialOf(L"This way for all you", L"This way for all your smithing needs!"), "part of a line");
    check(partialOf(L"for all your smithing", L"This way for all your smithing needs!"), "the middle of a line");
    check(!partialOf(L"This way for all your smithing needs", L"This way for all your smithing needs!"), "nearly the whole is not a part");
    check(!partialOf(L"Get in the car now", L"This way for all your smithing needs!"), "another text is not a part");
    check(!partialOf(L"Ok", L"This way for all your smithing needs!"), "too short to tell");
    BlockTracker t;
    const wchar_t* full = L"This way for all your smithing needs!";
    Block a = blk(full, .40f, .30f, .575f, .32f); a.lineH = .0167f;
    t.feed({a}, true, 0);
    t.feed({a}, true, 600);
    check(t.shown().size() == 1 && std::fabs(t.shown()[0].u1 - .575) < 1e-4, "settled block");
    const auto id = t.shown()[0].id;
    Block part = blk(L"This way for all you", .40f, .30f, .497f, .32f); part.lineH = .0194f;
    t.feed({part}, true, 1200);
    check(t.shown().size() == 1 && t.shown()[0].id == id && std::fabs(t.shown()[0].u1 - .575) < 1e-4 && t.shown()[0].text == full &&
          t.shown()[0].missedReads == 0 && t.shown()[0].lastSeenMs == 1200, "a partial read keeps the box and the text, and counts as seen");
    Block mid = blk(L"for all your smithing", .46f, .30f, .54f, .32f);
    t.feed({mid}, true, 1800);
    check(t.shown().size() == 1 && std::fabs(t.shown()[0].u0 - .40) < 1e-4 && std::fabs(t.shown()[0].u1 - .575) < 1e-4, "so does a read of the middle");
    // the OCR splits a long line in two blocks and misreads one of them (real log: "tis way for all" + "sr-ithng needs:")
    BlockTracker split;
    Block whole = blk(full, .40f, .30f, .575f, .32f); whole.lineH = .0167f;
    split.feed({whole}, true, 0);
    split.feed({whole}, true, 600);
    const auto sid = split.shown()[0].id;
    Block left = blk(L"tis way for all", .404f, .30f, .469f, .32f), right = blk(L"sr-ithng needs:", .498f, .30f, .571f, .32f);
    left.lineH = .0153f; right.lineH = .0194f;
    split.feed({right, left}, true, 1200);
    split.feed({left, right}, true, 1800);
    Block garbled = blk(L"thinc nccds!", .517f, .30f, .575f, .32f);
    split.feed({garbled, left}, true, 2400);
    check(split.shown().size() == 1 && split.shown()[0].id == sid && std::fabs(split.shown()[0].u0 - .40) < 1e-4 && std::fabs(split.shown()[0].u1 - .575) < 1e-4,
          "the pieces of a split, misread line neither move the box nor make blocks of their own");
    // A dialogue box that goes on to the next sentence (a real log): the new sentence shares a word with the old one ("imposter") but is another
    // text, not a piece of it. It must replace the old text (the old translation stayed on screen when it was taken for a fragment).
    {
        BlockTracker talk;
        Block first = blk(L"You are Lady Eleanor of Vermeil, without a doubt. No imposter could have shown such comportment at our peace talks.", .217f, .837f, .646f, .915f);
        first.lineH = .0241f;
        talk.feed({first}, true, 0); talk.feed({first}, true, 600);
        Block next = blk(L"With adequate preparation, even an imposter could put on such airs.", .217f, .862f, .684f, .885f);
        next.lineH = .0241f;
        check(!fragmentOf(next, first.text, first.u0, first.v0, first.u1, first.v1), "the next sentence of a dialogue is not a fragment of the one before, though they share a word");
        for (int i = 0; i < 6; ++i) talk.feed({next}, true, 1200 + 600 * i);
        bool hasNew = false, oldSeen = false;
        for (const auto& b : talk.shown()) {
            if (b.text == next.text) hasNew = b.missedReads == 0;
            if (b.text == first.text) oldSeen = b.missedReads == 0;
        }
        check(hasNew && !oldSeen, "the new sentence is a block that is seen (so it gets translated) and the old one is no longer seen");
    }
    // a piece that settled before the whole line was read goes when the whole line settles
    BlockTracker late;
    Block piece = blk(L"Th way for al your", .78f, .30f, .852f, .32f); piece.lineH = .0153f;
    late.feed({piece}, true, 0);
    late.feed({piece}, true, 600);
    check(late.shown().size() == 1, "a piece alone settles (nothing else is known)");
    Block all = blk(full, .758f, .30f, .932f, .32f); all.lineH = .0167f;
    late.feed({all, piece}, true, 1200);
    late.feed({all, piece}, true, 1800);
    check(late.shown().size() == 1 && late.shown()[0].text == full, "...and goes when the whole line has settled beside it");
    Block far = blk(L"Th way for al your", .10f, .60f, .172f, .62f); far.lineH = .0153f;
    BlockTracker two;
    two.feed({all, far}, true, 0); two.feed({all, far}, true, 600);
    check(two.shown().size() == 2, "the same words elsewhere on the screen are another block");
    // ...but new text inside the old box is not a fragment
    Block fresh = blk(L"Come back soon!", .45f, .30f, .55f, .32f); fresh.lineH = .0167f;
    check(!fragmentOf(fresh, full, .40f, .30f, .575f, .32f), "new text in the same place is not a fragment");
    // line height: the median of the latest reads
    float lh[] = {.0194f, .0153f, .0208f, .0167f, .0236f, .0181f, .0167f, .0194f, .0153f};
    float lo = 1, hi = 0;
    int64_t now = 2400;
    for (float h : lh) {
        Block b = blk(full, .40f, .30f, .575f, .32f); b.lineH = h;
        t.feed({b}, true, now); now += 600;
        lo = std::min(lo, t.shown()[0].lineH); hi = std::max(hi, t.shown()[0].lineH);
    }
    std::printf("  line height over noisy reads: %.4f .. %.4f\n", lo, hi);
    check(hi - lo < 0.0035f, "the line height follows the median of the reads, not each read");
    // a real change of text is still taken
    Block next = blk(L"Come back tomorrow, friend.", .40f, .30f, .60f, .32f); next.lineH = .0167f;
    t.feed({next}, true, now); now += 600;
    t.feed({next}, true, now);
    check(t.shown().size() == 1 && t.shown()[0].text == L"Come back tomorrow, friend." && t.shown()[0].id == id, "a new, shorter text is still taken");
}

void blockRelocate() {
    BlockTracker t;
    t.feed({blk(L"Hello there!", .20f, .30f, .30f, .33f), blk(L"Hello there!", .70f, .30f, .80f, .33f)}, true, 0);
    t.feed({blk(L"Hello there!", .20f, .30f, .30f, .33f), blk(L"Hello there!", .70f, .30f, .80f, .33f)}, true, 600);
    const auto shown = t.shown();
    check(shown.size() == 2, "two blocks with the same text");
    const auto left = shown[0].id, right = shown[1].id;
    // the left one ran to the right, the right one to the left: they swapped places between the reads
    t.relocate(left, .60f, .30f, .70f, .33f);
    t.relocate(right, .30f, .30f, .40f, .33f);
    t.feed({blk(L"Hello there!", .62f, .30f, .72f, .33f), blk(L"Hello there!", .28f, .30f, .38f, .33f)}, true, 1200);
    const auto after = t.shown();
    check(after.size() == 2 && after[0].id == left && after[0].u0 > .55f && after[1].id == right && after[1].u0 < .35f,
          "a block that was followed is matched where it is now, not where it was read");
    t.relocate(9999, .1f, .1f, .2f, .2f);
    check(t.shown().size() == 2, "relocating an unknown block does nothing");
}

void blockTracker() {
    BlockTracker t;
    check(!t.feed({blk(L"Go to the guard.", .2f, .2f, .5f, .25f)}, true, 0) && t.shown().empty(), "first sight is not shown yet");
    check(t.feed({blk(L"Go to the guard", .2f, .2f, .5f, .25f)}, true, 600) && t.shown().size() == 1, "settled block shown");
    const auto id = t.shown()[0].id;
    check(!t.feed({blk(L"Go to the guard.", .205f, .205f, .505f, .255f)}, true, 1200) && t.shown().size() == 1 &&
          t.shown()[0].id == id && near(t.shown()[0].u0, .20) && t.shown()[0].text == L"Go to the guard.", "a block that moved a little keeps its id, its box and its text");
    check(t.shown()[0].missedReads == 0, "seen in the latest read");
    check(!t.feed({}, true, 1800) && t.shown().size() == 1 && t.shown()[0].missedReads == 1 && t.shown()[0].lastSeenMs == 1200,
          "a missed read is counted, the block is kept");
    check(!t.feed({}, true, 2400) && t.shown()[0].missedReads == 2, "two missed reads");
    check(!t.feed({blk(L"Go to the guard.", .205f, .205f, .505f, .255f)}, true, 3000) && t.shown()[0].missedReads == 0 && t.shown()[0].id == id,
          "it comes back as the same block");
    // new text at the same place replaces the text after it settles
    check(!t.feed({blk(L"Get in the car.", .205f, .205f, .505f, .255f)}, true, 3600) && t.shown()[0].text == L"Go to the guard.", "new text waits to settle");
    check(t.feed({blk(L"Get in the car.", .205f, .205f, .505f, .255f)}, true, 4200) && t.shown()[0].text == L"Get in the car." && t.shown()[0].id == id,
          "new text at the same place keeps the id");
    // a second block elsewhere
    t.feed({blk(L"Get in the car.", .205f, .205f, .505f, .255f), blk(L"Press the button.", .4f, .7f, .7f, .75f)}, true, 4800);
    check(t.feed({blk(L"Get in the car.", .205f, .205f, .505f, .255f), blk(L"Press the button.", .4f, .7f, .7f, .75f)}, true, 5400) &&
          t.shown().size() == 2 && t.shown()[1].id != id, "a second block is tracked on its own");
    // gone for good
    for (int64_t now = 6000; now < 12600; now += 600) t.feed({blk(L"Press the button.", .4f, .7f, .7f, .75f)}, true, now);
    check(t.shown().size() == 1 && t.shown()[0].text == L"Press the button.", "a block unseen for long is dropped");
    BlockTracker u;
    u.feed({blk(L"Flicker text here", .1f, .1f, .4f, .15f)}, true, 0);
    u.feed({}, true, 600);
    u.feed({}, true, 1200);
    check(u.shown().empty() && !u.feed({}, true, 1800), "a block that was never settled is forgotten");
    // a scene change: the blocks that left give their places to the new ones
    BlockTracker w;
    w.maxBlocks = 2;
    w.feed({blk(L"First block here", .1f, .1f, .3f, .15f), blk(L"Second block here", .1f, .3f, .3f, .35f)}, true, 0);
    w.feed({blk(L"First block here", .1f, .1f, .3f, .15f), blk(L"Second block here", .1f, .3f, .3f, .35f)}, true, 600);
    check(w.shown().size() == 2, "two blocks settled");
    const Block first = blk(L"First block here", .1f, .1f, .3f, .15f), fresh = blk(L"Brand new words", .5f, .5f, .8f, .55f),
                third = blk(L"Another new line", .5f, .7f, .8f, .75f);
    w.feed({first, fresh}, true, 1200);   // the second block left: its place goes to the new one
    w.feed({first, fresh}, true, 1800);
    bool freshShown = false, secondShown = false;
    for (const auto& b : w.shown()) { freshShown |= b.text == L"Brand new words"; secondShown |= b.text == L"Second block here"; }
    check(freshShown && !secondShown && w.shown().size() == 2, "a block that left the picture gives its place to a new one");
    w.feed({first, fresh, third}, true, 2400);
    w.feed({first, fresh, third}, true, 3000);
    bool thirdShown = false;
    for (const auto& b : w.shown()) thirdShown |= b.text == L"Another new line";
    check(!thirdShown && w.shown().size() == 2, "blocks still on screen are never pushed out");
    // the line height follows real changes only
    BlockTracker lh;
    Block sized = blk(L"Kindly old man here", .10f, .40f, .40f, .44f);
    sized.lineH = 0.0250f;
    lh.feed({sized}, true, 0);
    lh.feed({sized}, true, 600);
    sized.lineH = 0.0264f;
    lh.feed({sized}, true, 1200);
    check(near(lh.shown()[0].lineH, 0.0250), "a small change of the line height is ignored");
    sized.lineH = 0.0340f;
    lh.feed({sized}, true, 1800);
    lh.feed({sized}, true, 2400); // two reads agree: taken at once
    check(near(lh.shown()[0].lineH, 0.0340), "a real change of the line height is taken");
    // a dialogue typed out letter by letter: the block settles with the whole text and the whole box
    BlockTracker typed;
    typed.feed({blk(L"Your patronage is always", .217f, .861f, .380f, .891f)}, true, 0);
    typed.feed({blk(L"Your patronage is always", .217f, .861f, .380f, .891f)}, true, 600);
    check(typed.shown().size() == 1 && typed.shown()[0].text == L"Your patronage is always", "the first part of a typed line settles");
    typed.feed({blk(L"Your patronage is always appre", .217f, .861f, .430f, .891f)}, true, 1200);
    typed.feed({blk(L"Your patronage is always appreciated!", .217f, .861f, .511f, .891f)}, true, 1800);
    typed.feed({blk(L"Your patronage is always appreciated!", .217f, .861f, .511f, .891f)}, true, 2400);
    check(typed.shown()[0].text == L"Your patronage is always appreciated!" && near(typed.shown()[0].u1, .511), "the whole line replaces the part, with its whole box");
    BlockTracker grown;
    Block narrow = blk(L"Your patronage is always appreciated!", .217f, .861f, .479f, .891f);
    narrow.lineH = 0.0287f;
    grown.feed({narrow}, true, 0);
    grown.feed({narrow}, true, 600);
    narrow.u1 = .511f;
    grown.feed({narrow}, true, 1200);
    check(near(grown.shown()[0].u1, .479), "a wider box is taken only when a second read agrees");
    grown.feed({narrow}, true, 1800);
    check(near(grown.shown()[0].u1, .511), "and then it is taken (a box that is a line height wider is a change)");
    // a still picture gives a still box: jitter of a few pixels (a word more or less at an end) does not move it
    BlockTracker j;
    Block still = blk(L"Kindly old man here", .10f, .40f, .40f, .44f);
    still.lineH = 0.01f;
    j.feed({still}, true, 0);
    j.feed({still}, true, 600);
    Block jitter = still;
    jitter.u1 = .41f; jitter.v0 = .395f; jitter.v1 = .445f;
    j.feed({jitter}, true, 1200);
    check(j.shown().size() == 1 && near(j.shown()[0].u1, .40) && near(j.shown()[0].v0, .40), "small jitter leaves the box where it was");
    // two boxes alternating read after read (the OCR sees a word at one end every other time) never move it
    Block wide = still;
    wide.u0 = .06f; wide.v1 = .46f;
    for (int i = 0; i < 6; ++i) j.feed({i % 2 ? still : wide}, true, 1800 + 600 * i);
    check(near(j.shown()[0].u0, .10) && near(j.shown()[0].v1, .44), "alternating boxes leave the box where it was");
    // a small change that two reads agree on is taken
    j.feed({wide}, true, 6000);
    j.feed({wide}, true, 6600);
    check(near(j.shown()[0].u0, .06), "a change seen twice in a row is taken");
    jitter.v0 = .60f; jitter.v1 = .64f;
    j.feed({jitter}, true, 7200);
    check(j.shown().size() == 1 && near(j.shown()[0].v0, .60), "a big move moves the box at once");
    // button icons read as letters are not part of a block
    auto icon = groupBlocks({::w(L"A", 10, 100, 20, 0), ::w(L"Open the door", 40, 100, 200, 0)}, FrameMap{0, 0, 1, 1920, 1080});
    check(icon.size() == 1 && icon[0].u0 > 30.0 / 1920 && icon[0].words == 1, "a lone letter (a button icon) does not stretch the block");
    // outlined HUD text the OCR reads differently every time is still one text, shown once and not replaced by its variants
    BlockTracker n;
    const wchar_t* reads[] = {L"Switch AL to F.layoac", L"Switot AL to Playoac", L"Switch AL to Flayoac", L"Switch to AL to Playbac", L"Switch AL to F.layoac", L"S.witct AL to F.layoac"};
    int64_t at = 0;
    for (const auto* r : reads) { n.feed({blk(r, .69f, .76f, .81f, .78f)}, true, at); at += 600; }
    check(n.shown().size() == 1 && n.shown()[0].missedReads == 0, "noisy reads of one HUD text settle as one block");
    const auto noisyId = n.shown().empty() ? 0 : n.shown()[0].id;
    auto noisyText = n.shown().empty() ? std::wstring() : n.shown()[0].text;
    int noisyChanges = 0;
    for (int round = 0; round < 5; ++round) for (const auto* r : reads) {
        n.feed({blk(r, .69f, .76f, .81f, .78f)}, true, at); at += 600;
        if (n.shown().size() == 1 && n.shown()[0].text != noisyText) { ++noisyChanges; noisyText = n.shown()[0].text; }
    }
    check(n.shown().size() == 1 && n.shown()[0].id == noisyId && noisyChanges <= 1, "later variants do not replace the block, and its text at most once (by the word read most often)");
    check(textScore(L"Switch AL to Playbac") > textScore(L"Switch AL to F.layoac") && textScore(L"Playbac") > textScore(L"Play\u00F6ac"), "cleaner readings score higher");
    // words read with a foreign letter in them are not sent to the translator
    auto garbled = groupBlocks({::w(L"Switch", 10, 100, 90, 0), ::w(L"to", 110, 100, 30, 0), ::w(L"Play\u00F6ac", 150, 100, 110, 0)}, FrameMap{0, 0, 1, 1920, 1080});
    check(garbled.size() == 1 && garbled[0].text == L"Switch to", "a word with a stray foreign letter is left out of the block");
    check(groupBlocks({::w(L"Play\u00F6ac", 10, 100, 110, 0), ::w(L"T\u00E4st", 130, 100, 90, 0)}, FrameMap{0, 0, 1, 1920, 1080}).empty(), "a block of only such words is dropped");
    // a block the OCR misses while its picture is unchanged stays (counted as seen); when the picture changed it is missed as usual
    BlockTracker held;
    held.feed({blk(L"Flower Fan name tag", .2f, .77f, .26f, .79f)}, true, 0);
    held.feed({blk(L"Flower Fan name tag", .2f, .77f, .26f, .79f)}, true, 600);
    bool unchanged = true;
    auto look = [&](const TrackedBlock&) { return unchanged; };
    held.feed({}, true, 1200, look);
    check(held.shown().size() == 1 && held.shown()[0].missedReads == 0 && held.shown()[0].lastSeenMs == 1200, "a missed block whose picture is unchanged counts as seen");
    held.feed({}, true, 1800, look);
    check(held.shown()[0].missedReads == 0, "and again");
    unchanged = false;
    held.feed({}, true, 2400, look);
    held.feed({}, true, 3000, look);
    check(held.shown()[0].missedReads == 2, "once the picture changed it is missed as usual");
    BlockTracker never;
    never.feed({blk(L"Unsettled words here", .2f, .5f, .5f, .55f)}, true, 0);
    never.feed({}, true, 600, [](const TrackedBlock&) { return true; });
    check(never.shown().empty(), "a block that was never settled is not kept alive by the picture");
    // the next line of a dialogue at the place of the last one (which was gone): the old text is reported as replaced until the new one settles
    BlockTracker talk;
    // Seen in a game: two sentences of one dialogue box that share words ("you", "fur", "your"), the second one shorter. It is no piece of the first.
    const wchar_t* hello = L"Hello! We're happy to look after your Monsties fur you!";
    check(!partialOf(L"Thank you fur your patronage!", hello) && partialOf(L"happy to look after your", hello) && partialOf(L"Hello! Wc're happy to", hello), "a piece of a text has its words in the text's order, side by side");
    check(!fragmentOf(blk(L"Thank you fur your", .25f, .87f, .38f, .90f), hello, .25f, .87f, .59f, .90f) &&
          fragmentOf(blk(L"after your Monsties fnr", .42f, .87f, .55f, .90f), hello, .25f, .87f, .59f, .90f), "nor is it one inside the box of the first");
    for (int variant = 0; variant < 3; ++variant) {
        // 0: the dialogue box closes in between; 1: the next sentence follows at once; 2: at once, typed out, short enough to be a block of its own
        BlockTracker box;
        const Block h = blk(hello, .25f, .87f, .59f, .90f), name = blk(L"Stable Paw", .24f, .77f, .30f, .79f);
        int64_t at = 0;
        for (int i = 0; i < 4; ++i, at += 250) box.feed({h, name}, true, at);
        // the box looks the same whatever is written in it: the picture is no proof that the first sentence is still there
        const auto same = [](const TrackedBlock&) { return true; };
        if (variant == 0) for (int i = 0; i < 8; ++i, at += 250) box.feed({}, true, at);
        if (variant == 2) for (const wchar_t* t : {L"Thank", L"Thank you fur"}) { box.feed({blk(t, .25f, .87f, .33f, .90f), name}, true, at, same); at += 250; }
        const Block thanks = blk(L"Thank you fur your patronage!", .25f, .87f, variant == 2 ? .34f : .44f, .90f);
        bool stale = false, there = false;
        for (int i = 0; i < 5; ++i, at += 250) {
            box.feed({thanks, name}, true, at, same);
            stale = false; there = false;
            for (const auto& b : box.shown()) { stale |= b.text == hello && !b.replaced && b.missedReads < 2; there |= b.text == thanks.text && !b.replaced; }
        }
        check(there && !stale, variant == 0 ? "dialogue box: the second sentence after a pause takes the place of the first" : variant == 1 ? "dialogue box: the second sentence at once" : "dialogue box: a much shorter second sentence, typed out");
    }
    BlockTracker tail;
    const Block t1 = blk(L"Send word to the captain.", .3f, .85f, .7f, .92f), t2 = blk(L"Then we fight them here.", .3f, .85f, .7f, .92f);
    tail.feed({t1}, true, 0); tail.feed({t1}, true, 400);
    tail.feed({t2}, true, 800);
    tail.feed({}, true, 1200); tail.feed({}, true, 1600);
    check(tail.shown().size() == 1 && tail.shown()[0].replaced && tail.shown()[0].passed == std::vector<std::wstring>{t2.text}, "dialogue: the last line, there for one read only, is reported when the dialogue is over");
    LineTracker lt;
    lt.feed(t1.text, true, 0); lt.feed(t1.text, true, 400);
    check(!lt.feed(t2.text, true, 800) && lt.feed(L"Where did you put the map?", true, 1200) && lt.shown() == t1.text && lt.passed() == std::vector<std::wstring>{t2.text}, "caption: a line that was there for one read only is passed on");
    check(lt.feed(L"Where did you put the map?", true, 1600) && lt.shown() == L"Where did you put the map?" && lt.passedCount() == 1, "caption: once");
    BlockTracker quick;
    const Block q1 = blk(L"Where did you put the map?", .3f, .85f, .7f, .92f), q2 = blk(L"I left it on the table.", .3f, .85f, .7f, .92f), q3 = blk(L"Then we fight them here.", .3f, .85f, .7f, .92f);
    quick.feed({q1}, true, 0); quick.feed({q1}, true, 400);
    quick.feed({q2}, true, 800);
    quick.feed({q3}, true, 1200); quick.feed({q3}, true, 1600);
    check(quick.shown().size() == 1 && quick.shown()[0].text == q3.text && quick.shown()[0].passed == std::vector<std::wstring>{q2.text} && quick.shown()[0].passedCount == 1,
          "dialogue: a line that was there for one read only is reported with the next one");
    const Block one = blk(L"I never would have made the cut without him.", .3f, .85f, .7f, .92f), two = blk(L"If we went into battle he could get hurt.", .3f, .85f, .7f, .92f);
    talk.feed({one}, true, 0);
    talk.feed({one}, true, 400);
    check(talk.shown().size() == 1 && !talk.shown()[0].replaced, "dialogue: the first line is there");
    talk.feed({}, true, 800);
    talk.feed({}, true, 1200);
    talk.feed({two}, false, 1600);
    check(talk.shown().size() == 1 && talk.shown()[0].replaced && talk.shown()[0].text == one.text, "dialogue: the next line at its place: the old one has left");
    talk.feed({two}, false, 1850);
    talk.feed({two}, false, 2100);
    check(!talk.shown()[0].replaced && talk.shown()[0].text == two.text, "dialogue: three reads alike settle the new line, sure or not");
    talk.feed({one}, true, 2500);
    check(!talk.shown()[0].replaced, "dialogue: one odd read of a line that is there is not believed");
    talk.feed({two}, true, 2750);
    check(!talk.shown()[0].replaced, "dialogue: and forgotten when the next read has it again");
    BlockTracker v;
    v.feed({blk(L"Unsure words here", .1f, .1f, .4f, .15f)}, false, 0);
    check(!v.feed({blk(L"Unsure words here", .1f, .1f, .4f, .15f)}, false, 600) && v.shown().empty(), "an unsure block waits longer");
    check(v.feed({blk(L"Unsure words here", .1f, .1f, .4f, .15f)}, false, 1200) && v.shown().size() == 1, "an unsure block is shown after three times the wait");
    v.reset();
    check(v.shown().empty(), "reset clears");
}
// A button's label at the edge of a moving picture, read a few times a second (a recorded game: "Hide (L)   Conversation Log (Y)"): the reads
// spell it differently, run it into the label beside it, or take a leaf for a letter. Its box, its line height and its text must hold still.
void steadyLabels() {
    const auto label = [](const wchar_t* text, float u0, float v0, float u1, float v1, float lh) { Block b = blk(text, u0, v0, u1, v1); b.lineH = lh; return b; };
    const Block hide = label(L"Hide", .767f, .961f, .796f, .981f, .0194f);
    const auto log = [&](const wchar_t* text) { return label(text, .846f, .958f, .954f, .988f, .0287f); };
    BlockTracker t;
    int64_t at = 0;
    const auto feed = [&](std::vector<Block> b) { t.feed(b, false, at); at += 400; };
    feed({log(L"Cpnversatiori Log"), hide}); feed({log(L"Conversation Log"), hide}); feed({log(L"Conversatiori Log"), hide}); feed({log(L"Cpnversatiori Log"), hide});
    check(t.shown().size() == 2, "labels: both settle");
    const auto start = t.shown();
    const auto steady = [&] {
        const auto now = t.shown();
        if (now.size() != start.size()) return false;
        for (size_t i = 0; i < now.size(); ++i)
            if (now[i].id != start[i].id || now[i].missedReads || now[i].replaced || now[i].lineH != start[i].lineH ||
                now[i].u0 != start[i].u0 || now[i].v0 != start[i].v0 || now[i].u1 != start[i].u1 || now[i].v1 != start[i].v1) return false;
        return true;
    };
    bool held = true;
    feed({label(L"\u00BBuSHidea\u2022 Nf:onversagioti Log", .727f, .952f, .959f, .991f, .0343f)}); held = held && steady();
    feed({label(L"Hide & qpnversationvog", .751f, .956f, .954f, .990f, .0315f)}); held = held && steady();
    check(held, "labels: two read as one line, twice in a row: neither moves, grows or goes");
    feed({log(L"Conversation Log"), hide});
    feed({log(L"Conversation Log"), label(L"Sy .,Hide,", .728f, .951f, .800f, .990f, .0315f)}); held = held && steady();
    check(held, "labels: a leaf read as letters beside one does not widen it");
    for (int i = 0; i < 4; ++i) feed({log(L"Conversation Log"), hide});
    const auto textOf = [&] { for (const auto& b : t.shown()) if (b.u0 > .8f) return b.text; return std::wstring(); };
    check(textOf() == L"Conversation Log" && steady(), "labels: the reading that comes most often takes the place of the first one");
    int changes = 0; std::wstring last = textOf();
    for (int i = 0; i < 40; ++i) { feed({log(i % 5 < 3 ? L"Cpnversatiori Log" : L"Conversation Log"), hide}); if (textOf() != last) { ++changes; last = textOf(); } }
    check(changes <= 1, "labels: two readings about as frequent do not take turns");
    {
        BlockTracker d; // with a dictionary: the reading that is a word is taken sooner, and never given up for one that is not
        d.isWord = [](const std::wstring& word) { return word == L"Conversation" || word == L"Log"; };
        for (int i = 0; i < 4; ++i) d.feed({log(L"Cpnversatiori Log")}, false, i * 400);
        check(d.shown().size() == 1 && d.shown()[0].text == L"Cpnversatiori Log", "dictionary: nothing better was read yet");
        d.feed({log(L"Conversation Log")}, false, 1600); d.feed({log(L"Conversation Log")}, false, 2000);
        check(d.shown()[0].text == L"Conversation Log", "dictionary: the word is taken when it was read twice");
        for (int i = 0; i < 40; ++i) d.feed({log(i % 5 ? L"Conyersatiori Log" : L"Conversation Log")}, false, 2400 + i * 400);
        check(d.shown()[0].text == L"Conversation Log", "dictionary: and kept, however often it is misread");
    }
    {
        BlockTracker d; // torn in two words at first; the later reads all have it whole, each with another letter off
        d.isWord = [](const std::wstring& word) { return word == L"Conversation" || word == L"Log" || word == L"ion"; };
        for (int i = 0; i < 4; ++i) d.feed({log(L"Conversa ion Log")}, false, i * 400);
        const wchar_t* later[] = {L"Conversation Cog", L"Conyersation Log", L"Conversation Sog", L"Conversatiori Log"};
        for (int i = 0; i < 4; ++i) d.feed({log(later[i])}, false, 1600 + i * 400);
        check(d.shown().size() == 1 && d.shown()[0].text == L"Conversation Log", "dictionary: a torn word is put together from reads that each have another letter off");
    }
    // two labels that really became one line are believed after a while
    const Block one = label(L"Hide Conversation Log", .767f, .958f, .954f, .988f, .0287f);
    for (int i = 0; i < 14; ++i) feed({one});
    bool whole = false;
    for (const auto& b : t.shown()) whole = whole || (b.u0 < .78f && b.u1 > .95f);
    check(whole, "labels: a line that stays one line is one in the end");
    // a sentence settled with scenery in it gets back to what is read from then on
    BlockTracker s;
    const Block good = label(L"You think the Great Deku Tree's child will be just like the Great Deku Tree when he grows up?", .286f, .784f, .714f, .871f, .0296f);
    const Block bad = label(L"child be just You think the Great Deku Tree's child will be just like the Great Deku Tree when he grows up? like the Great", .286f, .720f, .742f, .926f, .0296f);
    for (int i = 0; i < 3; ++i) s.feed({good}, false, i * 400);
    s.feed({bad}, false, 1200); s.feed({good}, false, 1600); s.feed({good}, false, 2000); s.feed({good}, false, 2400); s.feed({good}, false, 2800);
    check(s.shown().size() == 1 && s.shown()[0].text == good.text && near(s.shown()[0].v0, .784), "sentence: one read with scenery in it changes nothing");
    BlockTracker s2;
    for (int i = 0; i < 4; ++i) s2.feed({bad}, false, i * 400);
    for (int i = 4; i < 10; ++i) s2.feed({good}, false, i * 400);
    check(s2.shown().size() == 1 && s2.shown()[0].text == good.text && near(s2.shown()[0].v0, .784), "sentence: settled with scenery in it, it is put right");
    // misread as something else while its strokes are in the picture: the same text; without them it is another one
    for (const bool there : {true, false}) {
        BlockTracker m;
        for (int i = 0; i < 4; ++i) m.feed({log(L"Conversation Log")}, false, i * 400);
        const auto letters = [&](const TrackedBlock&) { return there; };
        for (int i = 4; i < 8; ++i) m.feed({log(L"Q#rsj-@4 xx")}, false, i * 400, {}, letters);
        check(m.shown().size() == 1 && (m.shown()[0].text == L"Conversation Log") == there, there ? "misread while its letters are there: still the text" : "another text when they are not");
    }
}

// Browsing a list of items (a recorded game): the description of each is much like the last one's and stands at the same place. It was taken
// for a misread of the first, whose translation stayed for good.
void similarItems() {
    const wchar_t* din = L"Din's power has been infused into this magic, creating a fiery dome around you when cast (uses 2 magic power).";
    const wchar_t* farore = L"Farore's power has been infused into this magic, creating a warp point when cast in a dungeon (uses 2 magic power).";
    const wchar_t* nayru = L"Nayru's power has been infused into this magic, granting temporary invulnerability when cast (uses 4 magic power).";
    const auto at = [](const wchar_t* t) { Block b = blk(t, .645f, .744f, .92f, .853f); b.lineH = .0222f; b.lines = 3; return b; };
    for (const bool picture : {true, false}) {
        BlockTracker t;
        bool lost = false;
        const auto letters = [&](const TrackedBlock&) { return lost; };
        int64_t now = 0;
        const auto feed = [&](const wchar_t* x) { t.feed({at(x)}, true, now, {}, {}, picture ? BlockTracker::StillThere(letters) : BlockTracker::StillThere{}); now += 400; };
        for (int i = 0; i < 4; ++i) feed(din);
        const auto id = t.shown().empty() ? 0 : t.shown()[0].id;
        bool followed = true, hidden = true;
        uint32_t swaps = 0;
        for (const wchar_t* next : {farore, nayru, farore, din}) {
            lost = true; feed(next);
            hidden = hidden && t.shown()[0].replaced;
            feed(next); lost = false;
            followed = followed && t.shown().size() == 1 && t.shown()[0].id == id && t.shown()[0].text == next && !t.shown()[0].replaced && t.shown()[0].swaps == ++swaps;
            feed(next); feed(next);
            followed = followed && t.shown()[0].text == next && t.shown()[0].swaps == swaps;
        }
        check(followed, picture ? "items: each description takes the place of the last by the second read" : "items: also when the picture tells nothing");
        if (picture) check(hidden, "items: the old one has left at the first read of another");
    }
    {
        BlockTracker n; // the beginning of a title is lost in every read but the first (leaves over it)
        const Block whole = blk(L"Din's Fire", .727f, .662f, .841f, .699f), cut = blk(L"n's Fire", .755f, .662f, .841f, .699f);
        n.feed({whole}, true, 0); n.feed({cut}, true, 400); n.feed({cut}, true, 800); n.feed({cut}, true, 1200);
        check(n.shown().size() == 1 && n.shown()[0].text == L"Din's Fire" && near(n.shown()[0].u0, .727), "items: a title settles with the box of its whole text");
    }
    // one digit is the only difference: only the picture can tell
    BlockTracker d;
    bool lost = false;
    const auto letters = [&](const TrackedBlock&) { return lost; };
    for (int i = 0; i < 4; ++i) d.feed({at(L"Restores 2 hearts when used.")}, true, i * 400, {}, {}, letters);
    for (int i = 4; i < 6; ++i) d.feed({at(L"Restores 4 hearts when used.")}, true, i * 400, {}, {}, letters);
    check(d.shown()[0].text == L"Restores 2 hearts when used.", "items: one letter read differently while the letters are the same is a misread");
    lost = true;
    for (int i = 6; i < 8; ++i) d.feed({at(L"Restores 4 hearts when used.")}, true, i * 400, {}, {}, letters);
    check(d.shown()[0].text == L"Restores 4 hearts when used.", "items: and another text when a letter of it changed");
    // a coloured part in a white sentence, which the look at the white letters alone does not have
    const std::vector<Word> all = {::w(L"when", 1713, 1185, 96, 0), ::w(L"cast", 1825, 1185, 68, 0), ::w(L"(uses", 1906, 1185, 88, 0), ::w(L"4", 2005, 1185, 26, 0), ::w(L"magic", 2044, 1185, 105, 0), ::w(L"power).", 2162, 1185, 133, 0)};
    const std::vector<Word> white = {::w(L"when", 1713, 1185, 96, 0), ::w(L"cast", 1825, 1185, 68, 0), ::w(L"(", 1907, 1185, 10, 0)};
    std::wstring line; uint32_t lines = 0;
    for (const auto& x : mergeReadings({all, all, white}, true, 2).words) { line += (line.empty() ? L"" : L" ") + x.text; lines = std::max(lines, x.line); }
    check(line == L"when cast (uses 4 magic power)." && lines == 0, "a coloured part of a white sentence is put back in its place");
}

// The strokes of a text over a picture that moves behind it.
void glyphs() {
    const auto picture = [](int shift, int text, bool flash = false) { // text 0: none, 1: one row of strokes, 2: another
        Crop c; c.w = 240; c.h = 60; c.rgba.assign(size_t(c.w) * c.h * 4, 255);
        for (uint32_t y = 0; y < c.h; ++y) for (uint32_t x = 0; x < c.w; ++x) {
            int v = flash ? 250 : 40 + int(((x + shift) / 7 * 37 + (y + shift) / 5 * 23) % 90);
            const uint32_t step = text == 2 ? 17 : 12, bar = text == 2 ? 5 : 3;
            if (text && y >= 16 && y < 44 && x >= 20 && x < 220 && (x % step < bar || (text == 1 ? y >= 28 && y < 31 && x % 24 < 12 : y < 19))) v = 240;
            uint8_t* p = &c.rgba[(size_t(y) * c.w + x) * 4];
            p[0] = p[1] = p[2] = uint8_t(v);
        }
        return c;
    };
    Glyphs g;
    check(g.learn(picture(0, 1), 16, 12, 224, 48), "glyphs: strokes found");
    bool held = true;
    for (int s = 1; s < 40; s += 3) held = held && g.present(picture(s, 1), 16, 12, true);
    check(held, "glyphs: the scenery behind the text moves: still there");
    {
        auto one = picture(40, 1); // one letter's worth of the text is another one
        for (uint32_t y = 16; y < 44; ++y) for (uint32_t x = 116; x < 140; ++x) for (int k = 0; k < 3; ++k) one.rgba[(size_t(y) * one.w + x) * 4 + k] = uint8_t((x + y) % 9 < 2 ? 240 : 50);
        check(!g.changed(picture(41, 1), 16, 12, 28) && !g.changed(picture(41, 1), 17, 13, 28), "glyphs: the same text has lost no letters");
        check(g.changed(one, 16, 12, 28) && g.changed(picture(5, 2), 16, 12, 28), "glyphs: one letter that changed is noticed");
    }
    check(!g.present(picture(5, 0), 16, 12, false), "glyphs: the text went: not there");
    check(!g.present(picture(5, 2), 16, 12, false), "glyphs: another text at the place: not there");
    check(!g.present(picture(5, 0, true), 16, 12, false), "glyphs: a white flash is no text");
    check(!g.present(picture(5, 1), 60, 40, false), "glyphs: past the edge of the picture: not there");
}

// Readings put together word by word, and paragraphs of games that set their lines far apart (measured on a capture card at 3840x2160:
// letters 33 px high, a line every 83 px).
void paragraphs() {
    const FrameMap full{0, 0, 1, 3840, 2160};
    auto l = [](const wchar_t* text, uint32_t x, uint32_t y, uint32_t line) {
        std::vector<Word> out;
        std::wstring t = text; size_t at = 0;
        while (at < t.size()) { // a monospaced font: 23.4 px a letter
            const size_t end = std::min(t.find(L' ', at), t.size());
            out.push_back({t.substr(at, end - at), {uint32_t(x + at * 23.4), y, uint32_t((end - at) * 23.4), 34}, line});
            at = end + 1;
        }
        return out;
    };
    auto all = [](std::initializer_list<std::vector<Word>> parts) { std::vector<Word> out; for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end()); return out; };
    const auto page = all({l(L"> To those who were sent here after me.", 2128, 758, 0), l(L"> If you have been tasked with finding a Target", 2128, 842, 1),
        l(L"that is located in A-0, or any sector in the", 2128, 924, 2), l(L"vicinity of the Unity Hospital - you will fall.", 2128, 1007, 3),
        l(L"> I am cutting off the path. The chances of", 2128, 1091, 4), l(L"traversing it are close to zero.", 2128, 1174, 5)});
    auto find = [](const std::vector<Block>& b, const wchar_t* text) { return std::find_if(b.begin(), b.end(), [&](const Block& x) { return x.text == text; }); };
    const auto read = groupBlocks(page, full);
    const auto second = find(read, L"If you have been tasked with finding a Target that is located in A-0, or any sector in the vicinity of the Unity Hospital - you will fall.");
    check(read.size() == 3 && second != read.end() && second->lines == 3, "lines set far apart: a sentence over three lines is one block, each list mark starts another");
    check(second != read.end() && near(second->u0, 2128.0 / 3840) && second->v0 <= 842.f / 2160 + 1e-5f && second->v1 >= 1041.f / 2160 - 1e-5f, "its box covers every line from the list mark on");
    check(find(read, L"I am cutting off the path. The chances of traversing it are close to zero.") != read.end(), "the last entry is whole");
    // the OCR reports the end of a line as a line of its own
    auto torn = page;
    for (auto& w : torn) if (w.line == 3 && w.rect.x > 2128 + 31 * 23) w.line = 9;
    check(groupBlocks(torn, full).size() == 3, "a line the OCR tore in two is put together again");
    const auto menu = groupBlocks(all({l(L"New Game", 400, 300, 0), l(L"Load Game", 400, 383, 1), l(L"Change Options", 400, 466, 2), l(L"Quit to Desktop", 400, 549, 3)}), full);
    check(menu.size() == 4, "menu entries set as far apart stay entries");
    // a scrolled list of a game (measured): titles over two lines, a line cut off by the edge, an icon read as 1
    auto cap = [](const wchar_t* text, uint32_t y, uint32_t line, uint32_t h = 35) { return Word{text, {1485, y, uint32_t(std::wcslen(text) * 28), h}, line}; };
    const auto list = groupBlocks({cap(L"GOVERNMENT", 417, 0), cap(L"ANNOUNCEMENT", 467, 1), cap(L"FLYERS OF", 552, 2), cap(L"FEAR", 618, 3), cap(L"SCHOOL'S OUT!", 704, 4),
        Word{L"1", {1876, 700, 17, 40}, 4}, cap(L"REMAIN CALM!", 790, 5), cap(L"CITY OF SOULS", 860, 6), cap(L"MT qqTNl(2", 935, 7, 25)}, full, true, 50, 4);
    for (const auto* title : {L"GOVERNMENT ANNOUNCEMENT", L"FLYERS OF FEAR", L"SCHOOL'S OUT!", L"REMAIN CALM!", L"CITY OF SOULS"})
        check(find(list, title) != list.end(), "a list with titles over two lines: every entry is one block");
    check(list.size() == 5, "and nothing else (a line cut off by the edge is no text)");
    {
        // the dash of a list entry is found in the picture
        Crop c; c.w = 400; c.h = 80; c.rgba.assign(size_t(c.w) * c.h * 4, 8);
        auto box = [&](uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) { for (uint32_t y = y0; y < y1; ++y) for (uint32_t x = x0; x < x1; ++x) for (int k = 0; k < 3; ++k) c.rgba[(size_t(y) * c.w + x) * 4 + k] = 235; };
        box(40, 41, 58, 46);
        for (uint32_t x = 90; x < 300; x += 14) box(x, 24, x + 5, 58);
        Engine dashless = [](const uint8_t*, uint32_t w, uint32_t) { const double k = w / 400.0; return std::vector<RawWord>{{0, L"Report", 90 * k, 24 * k, 90 * k, 34 * k}, {0, L"it", 200 * k, 24 * k, 30 * k, 34 * k}, {0, L"now!", 240 * k, 24 * k, 55 * k, 34 * k}}; };
        const auto found = recognize(c, dashless, 2600).words;
        check(found.size() == 4 && found[0].text == L"-" && found[0].rect.x == 40, "the dash of a list entry the OCR left out is found in the picture");
    }
    // a caption (Bottom, Bottom wide, Custom, Whole picture without the overlay) is made of the same blocks
    check(captionText(page, full, true, false) == L"To those who were sent here after me. If you have been tasked with finding a Target that is located in A-0, or any sector in the vicinity of the "
          L"Unity Hospital - you will fall. I am cutting off the path. The chances of traversing it are close to zero.", "caption: whole sentences in reading order, without the list marks");
    const auto columns = all({l(L"FLYERS OF", 400, 300, 0), l(L"Do not leave your homes at night", 1600, 310, 1), l(L"FEAR", 400, 340, 2), l(L"without a pressing need!", 1600, 390, 3), l(L"Turn Page", 2900, 1900, 4)});
    check(captionText(columns, full, true, false) == L"Do not leave your homes at night without a pressing need!", "caption: columns are not mixed, labels beside a sentence are left out");
    check(captionText(l(L"Turn Page", 1850, 1900, 0), full, true, true) == L"Turn Page", "caption: a label alone is the caption");
    check(captionText(all({l(L"Have you seen my husband? He went to the mill yesterday and has not", 540, 1700, 0), l(L"come back since.", 540, 1780, 1)}), full, true, true) ==
          L"Have you seen my husband? He went to the mill yesterday and has not come back since.", "caption, subtitles only: a dialogue box set from the left across the middle is read");
    check(captionText(l(L"Go to the old mill and wait there", 100, 1700, 0), full, true, true).empty(), "caption, subtitles only: a panel at the side is not");
    check(captionText(all({l(L"CITY OF MISSING SOULS", 1485, 1700, 0), {Word{L"MT", {1485, 1780, 50, 25}, 1}, Word{L"qqT", {1545, 1780, 70, 25}, 1}}}), full, true, false) == L"CITY OF MISSING SOULS",
          "caption: half a line at the edge of a list does not get in");
    {
        // a long word the OCR tears apart in the whole picture and reads whole by itself
        const auto wide = [] { Crop c; c.w = 600; c.h = 300; c.rgba.assign(size_t(c.w) * c.h * 4, 10); return c; }();
        Engine tears = [](const uint8_t*, uint32_t w, uint32_t h) {
            if (h < 200) return std::vector<RawWord>{{0, L"recommended", double(w) * 0.1, double(h) * 0.25, double(w) * 0.8, double(h) * 0.5}};
            const double k = w / 600.0;
            return std::vector<RawWord>{{0, L"recon)", 100 * k, 100 * k, 110 * k, 34 * k}, {0, L"n)", 215 * k, 100 * k, 40 * k, 34 * k}, {0, L"ended", 260 * k, 100 * k, 90 * k, 34 * k}};
        };
        check(texts(recognize(wide, tears, 2600).words) == L"recommended", "a torn word is read again by itself");
    }
    const auto noise = groupBlocks(all({l(L"A faint noise comes from the hall.", 400, 300, 0)}), full);
    check(noise.size() == 1 && noise[0].text == L"A faint noise comes from the hall.", "the word A at the start of a sentence is kept");
    std::vector<Word> book;
    for (uint32_t i = 0; i < 30; ++i) { const auto line = l(i % 4 == 3 ? L"and that was how it all ended there." : L"the river went on and on for many long", 400, 100 + i * 50, i); book.insert(book.end(), line.begin(), line.end()); }
    const auto cut = groupBlocks(book, full);
    check(cut.size() > 1 && std::all_of(cut.begin(), cut.end(), [](const Block& b) { return b.text.size() <= 480; }), "a page of text is cut into pieces a translator takes");

    const auto right = l(L"sent here after me. A-0, or", 100, 100, 0);
    auto wrong = right;
    wrong[1].text = L"hepe"; wrong[3].text = L"Ille";
    check(texts(mergeReadings({right, wrong, right}).words) == texts(right), "a word two readings have alike stays");
    check(texts(mergeReadings({wrong, right, right}).words) == texts(right), "a word the others read alike replaces the first reading's");
    auto missing = right;
    missing.erase(missing.begin() + 2, missing.begin() + 4);
    const auto below = l(L"another line under it", 100, 150, 1);
    check(texts(mergeReadings({all({missing, below}), all({right, below})}).words) == texts(right) + L" another line under it",
          "words the first reading lost are put back although another line has words at that place across");
    auto capitals = right;
    capitals[0].text = L"SENT";
    check(texts(mergeReadings({right, capitals, capitals}).words) == texts(right) && texts(mergeReadings({capitals, right}).words) == texts(right),
          "a word in capitals in a line of small letters follows the reading that has it small");
    auto split = right;
    split[2].text = L"r"; split[2].rect.w = 20;
    split.insert(split.begin() + 3, Word{L"after", {split[2].rect.x + 25, 100, 90, 34}, 0});
    auto whole = right;
    whole[2].text = L"rafter";
    check(texts(mergeReadings({split, whole}).words) == texts(whole), "a word the first reading tore apart is put together");
    {
        const auto crop = picture();
        Engine same = [](const uint8_t*, uint32_t w, uint32_t) {
            const double k = w / 200.0; // (also called with the smaller picture, from other threads)
            return std::vector<RawWord>{{0, L"Get", 40 * k, 30 * k, 30 * k, 24 * k}, {0, L"in", 80 * k, 30 * k, 20 * k, 24 * k}, {0, L"now.", 110 * k, 30 * k, 40 * k, 24 * k}};
        };
        const auto together = recognize(crop, same, 2600, true, true);
        check(together.sure && texts(together.words) == L"Get in now." && texts(recognize(crop, same, 2600).words) == L"Get in now.", "the looks at the same time read what they read one after the other");
    }
    {
        // "tt" drawn as stems only, between small letters: they are l; with a bar at the height of the small letters they are t
        auto draw = [](bool bars) {
            Crop c; c.w = 140; c.h = 60; c.rgba.assign(size_t(c.w) * c.h * 4, 10);
            auto box = [&](uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) { for (uint32_t y = y0; y < y1; ++y) for (uint32_t x = x0; x < x1; ++x) for (int k = 0; k < 3; ++k) c.rgba[(size_t(y) * c.w + x) * 4 + k] = 240; };
            for (uint32_t x : {10u, 100u}) { box(x, 22, x + 16, 26); box(x, 22, x + 4, 46); box(x + 12, 22, x + 16, 46); }
            for (uint32_t x : {40u, 70u}) { box(x, 12, x + 4, 46); box(x, 42, x + 14, 46); if (bars) box(x - 5, 22, x + 12, 26); }
            return c;
        };
        std::vector<Word> word{{L"atta", {10, 12, 106, 34}, 0}};
        fixBarlessT(draw(true), word);
        check(word[0].text == L"atta", "a t with its bar stays");
        fixBarlessT(draw(false), word);
        check(word[0].text == L"alla", "a letter read as t that has no bar is an l");
    }
    const auto merged = mergeReadings({below, all({right, below})});
    check(merged.words.front().text == L"sent", "a line only another reading saw takes its place from the top");
    check(mergeReadings({right, right}).agreement == 1.0 && !mergeReadings({right, right}).unsupported && mergeReadings({right, wrong}).unsupported, "agreement of the readings");
}

// Japanese as Windows OCR reports it: every character a word of its own, no spaces.
void japanese() {
    const FrameMap full{0, 0, 1, 2560, 1440};
    auto line = [](const wchar_t* text, uint32_t x, uint32_t y, uint32_t number, uint32_t size = 32) {
        std::vector<Word> out;
        for (; *text; ++text, x += size) {
            const bool flat = *text == L'ー', dot = *text == L'、' || *text == L'。';
            if (*text == L'　') continue;
            out.push_back({std::wstring(1, *text), flat ? Rect{x + 1, y + size / 2, size - 2, 4} : dot ? Rect{x + 2, y + size - 12, 11, 11} : Rect{x + 1, y + 1, size - 2, size - 2}, number});
        }
        return out;
    };
    auto all = [](std::initializer_list<std::vector<Word>> parts) { std::vector<Word> out; for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end()); return out; };
    auto blocksOf = [&](const std::vector<Word>& words) { return groupBlocks(words, full, false, 32, 4, 900); };

    const auto talk = all({line(L"この先に進むには、鍵が必要だ。", 400, 800, 0), line(L"村の長老に話を聞いてみよう。", 400, 850, 1)});
    auto found = blocksOf(talk);
    check(found.size() == 1 && found[0].lines == 2 && found[0].text == L"この先に進むには、鍵が必要だ。村の長老に話を聞いてみよう。", "japanese: a dialogue with punctuation is kept, without spaces");
    check(captionText(talk, full, false, false) == L"この先に進むには、鍵が必要だ。村の長老に話を聞いてみよう。", "japanese: the caption has the same text");
    found = blocksOf(all({line(L"昨日の夜から何も食べていないので、とても", 400, 800, 0), line(L"お腹が空いている。", 400, 850, 1)}));
    check(found.size() == 1 && found[0].lines == 2, "japanese: a sentence goes on in the next line");
    check(blocksOf(all({line(L"はじめから", 800, 500, 0), line(L"つづきから", 800, 550, 1), line(L"オプション", 800, 600, 2)})).size() == 3, "japanese: the entries of a menu stay apart");
    check(blocksOf(all({line(L"アイテムを使う", 800, 500, 0), line(L"セーブデータ", 800, 545, 1), line(L"ゲームを終了する", 800, 590, 2)})).size() == 3, "japanese: entries set closely too");
    found = blocksOf(all({line(L"漢字", 400, 800, 0), line(L"かんじ", 404, 784, 1, 14), line(L"を読んでください。", 464, 800, 0)}));
    check(found.size() == 1 && found[0].text == L"漢字を読んでください。", "japanese: furigana are left out");
    found = blocksOf(all({line(L"漢字を読んでください、", 400, 800, 0), line(L"はや", 404, 834, 1, 14), line(L"早くしないと間に合わない。", 400, 850, 2)}));
    check(found.size() == 1 && found[0].lines == 2 && found[0].text == L"漢字を読んでください、早くしないと間に合わない。", "japanese: furigana between two lines do not part them");
    found = blocksOf(all({line(L"約", 400, 800, 0), line(L"２０", 432, 800, 0), {Word{L"HP", {500, 801, 50, 30}, 0}}, line(L"を回復する", 552, 800, 0)}));
    check(found.size() == 1 && found[0].text == L"約２０HPを回復する", "japanese: Latin letters in a sentence without spaces");
    found = blocksOf(all({{Word{L"2", {400, 801, 14, 30}, 0}, Word{L"0", {432, 801, 16, 30}, 0}, Word{L"0", {464, 801, 16, 30}, 0}}, line(L"年前の話", 496, 800, 0)}));
    check(found.size() == 1 && found[0].text == L"200年前の話", "japanese: a number whose digits are reported one by one");
    found = blocksOf(all({line(L"用語確認", 400, 800, 0), {Word{L"②", {540, 799, 34, 34}, 0}}, line(L"戻る", 580, 800, 0)}));
    check(found.size() == 2, "japanese: a button's icon parts two labels");
    found = blocksOf(all({line(L"用語確認", 400, 800, 0), {Word{L"3", {540, 798, 35, 35}, 0}}, line(L"戻る", 580, 800, 0)}));
    check(found.size() == 2, "japanese: also one that was read as a digit");
    found = blocksOf(all({line(L"謁見", 400, 500, 0), line(L"凶異", 400, 640, 0), line(L"足音", 400, 780, 0)}));
    check(found.size() == 3, "japanese: labels the OCR took for one line are apart");
    found = blocksOf(all({line(L"石化現象が起きた。それは", 400, 500, 0), {Word{L"ZR", {2000, 500, 26, 19}, 1}}}));
    check(found.size() == 1, "japanese: a button's letters are no text");
    std::vector<Word> page;
    for (uint32_t i = 0; i < 8; ++i) { const auto l = line(L"石化の地で調査に没頭するのは王子である、そして次の行へと続く", 400, 300 + i * 50, i); page.insert(page.end(), l.begin(), l.end()); }
    const auto cut = groupBlocks(page, full, false, 32, 4, 480);
    check(cut.size() == 2 && std::all_of(cut.begin(), cut.end(), [](const Block& b) { return b.text.size() * 3 <= 480; }), "japanese: a long page is cut to what one request takes");

    // readings
    const auto soft = line(L"選んでください", 400, 800, 0), hard = line(L"選んでくたさい", 400, 800, 0);
    auto joined = [](const Merged& m) { std::wstring t; for (const auto& x : m.words) t += x.text; return t; };
    check(joined(mergeReadings({hard, hard, soft}, false)) == L"選んでください", "japanese: a lost voicing mark is put back");
    check(joined(mergeReadings({soft, hard, hard}, false)) == L"選んでください", "japanese: and not taken away by the others");
    const auto wrong = line(L"アズラルの匪子", 400, 800, 0), right = line(L"アズラルの王子", 400, 800, 0);
    check(joined(mergeReadings({wrong, right, right}, false)) == L"アズラルの王子", "japanese: a character two others read alike");
    check(joined(mergeReadings({talk, all({talk, line(L"足音", 900, 400, 5)}), all({talk, line(L"足音", 901, 400, 7)})}, false)).find(L"足音") != std::wstring::npos, "japanese: a label only the other readings have");
    std::vector<Word> torn = line(L"シモン", 400, 800, 0), whole = line(L"シモンに", 400, 800, 0);
    torn.push_back({L"!", {497, 801, 7, 30}, 0}); torn.push_back({L"こ", {506, 803, 20, 25}, 0});
    check(joined(mergeReadings({torn, whole}, false)) == L"シモンに", "japanese: a character read in two pieces");

    // over time
    auto block = [](const wchar_t* text, float v = 0.5f) { Block b; b.text = text; b.u0 = 0.2f; b.v0 = v; b.u1 = 0.8f; b.v1 = v + 0.1f; b.lineH = 0.03f; return b; };
    BlockTracker t;
    const auto one = L"国王は、隣国が戦の備えを整えつつあると告げる。", two = L"聖域への帰還を唯一の解決策とする会談は物別れに終わった。";
    for (int i = 0; i < 4; ++i) t.feed({block(one)}, true, i * 400);
    check(t.shown().size() == 1 && t.shown()[0].text == one, "japanese: settled");
    t.feed({block(L"国王は、隣国が戦の備えを整えつつあると告ける。")}, true, 1600);
    check(t.shown()[0].text == one, "japanese: one misread changes nothing");
    BlockTracker soften;
    for (int i = 0; i < 4; ++i) soften.feed({block(L"ストーリーを選んでくたさい")}, true, i * 400);
    for (int i = 4; i < 12; ++i) soften.feed({block(i % 3 ? L"ストーリーを選んでくたさい" : L"ストーリーを選んでください")}, true, i * 400);
    check(soften.shown().size() == 1 && soften.shown()[0].text == L"ストーリーを選んでください", "japanese: a voicing mark seen twice is there");
    for (int i = 5; i < 9; ++i) t.feed({block(two)}, true, i * 400);
    check(t.shown().size() == 1 && t.shown()[0].text == two, "japanese: the next line of the dialogue takes its place");
    check(partialOf(L"隣国が戦の備えを", one) && !partialOf(L"会談は物別れに", one), "japanese: a part of a line");
    check(textScore(L"選んでください") > textScore(L"選んで"), "japanese: the whole line is the better reading");
}
} // namespace

int main() {
    std::setlocale(LC_ALL, "C.UTF-8"); // non-Windows builds classify non-ASCII letters through the C library
    contractions();
    words();
    similarity();
    centred();
    quality_and_order();
    passes();
    tracker();
    blocks();
    blockTracker();
    steadyLabels();
    glyphs();
    similarItems();
    blockRelocate();
    partialReads();
    textColors();
    paragraphs();
    japanese();
    return failures ? 1 : 0;
}
